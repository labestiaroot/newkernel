"""Wave 3 forensic black-box and boundary fuzzing tests for Zero-UART diagnostics.

Covers W3-01 (fb_postcode & sp16-fb-postcode), W3-02 (WDOG1 MMIO timeout & WCR),
W3-03 (ramoops probe ABI, CRC32 integrity & sp16-ramoops-probe CLI), W3-04
(sp16_fb_paddr cmdline handoff), launch-kernel.sh Stage-2 flags, and
out/kexec_ram.ko parameter/symvers ABI verification when present on disk.

Supports both native POSIX (Linux/CI) and Windows hosts via WSL2 without skips.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest
from pathlib import Path
from typing import Iterator

from test_wave2_loader import board_image

REPO_ROOT = Path(__file__).resolve().parent.parent
LOADER_DIR = REPO_ROOT / "loader"
FB_POSTCODE_DIR = REPO_ROOT / "initramfs" / "fb_postcode"
RAMOOPS_DIR = REPO_ROOT / "initramfs" / "ramoops"
INIT_SCRIPT = REPO_ROOT / "initramfs" / "init"
LAUNCH_SCRIPT = REPO_ROOT / "bootmenu-app" / "launch-kernel.sh"
STOCK_KBUILD_DIR = REPO_ROOT / "stock-kbuild"
EXTRACT_SYMVERS = STOCK_KBUILD_DIR / "extract_symvers.py"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    """Create a temp directory with retry cleanup for transient Windows/WSL file locks."""
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave3_"))
    try:
        yield tmp_path
    finally:
        for attempt in range(10):
            try:
                shutil.rmtree(tmp_path)
                break
            except OSError:
                if attempt == 9:
                    shutil.rmtree(tmp_path, ignore_errors=True)
                else:
                    time.sleep(0.05)


def snapshot_tree(root: Path) -> dict[str, str]:
    """Return a deterministic relative-path -> SHA-256 digest map for all files."""
    digests: dict[str, str] = {}
    if not root.exists():
        return digests
    for path in sorted(root.rglob("*")):
        if path.is_file():
            rel = path.relative_to(root).as_posix()
            digests[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return digests


class PosixRunner:
    """Run POSIX commands (gcc, sh, modinfo, CLI binaries) natively or via wsl.exe."""

    def __init__(self) -> None:
        self.use_wsl = False
        self.wsl_exe: str | None = None
        if os.name == "nt":
            wsl_path = shutil.which("wsl.exe") or shutil.which("wsl")
            if wsl_path:
                self.use_wsl = True
                self.wsl_exe = wsl_path

    def to_posix(self, path: Path) -> str:
        resolved = path.resolve()
        if not self.use_wsl:
            return str(resolved)
        assert self.wsl_exe is not None
        proc = subprocess.run(
            [self.wsl_exe, "--exec", "wslpath", "-u", str(resolved)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        if proc.returncode == 0 and proc.stdout.strip():
            return proc.stdout.strip()
        win_str = str(resolved)
        if len(win_str) >= 2 and win_str[1] == ":":
            drive = win_str[0].lower()
            rest = win_str[2:].replace("\\", "/")
            return f"/mnt/{drive}{rest}"
        return win_str.replace("\\", "/")

    def run(
        self,
        argv: list[str],
        *,
        env_vars: dict[str, str] | None = None,
        cwd: Path | None = None,
    ) -> subprocess.CompletedProcess[str]:
        if env_vars:
            cmd = ["env", *(f"{k}={v}" for k, v in env_vars.items()), *argv]
        else:
            cmd = list(argv)

        if self.use_wsl:
            assert self.wsl_exe is not None
            full_cmd = [self.wsl_exe, "--exec", *cmd]
        else:
            full_cmd = cmd

        return subprocess.run(
            full_cmd,
            cwd=str(cwd) if cwd is not None else None,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )


POSIX = PosixRunner()


FB_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <stdlib.h>
    #include <string.h>

    #include "fb_postcode.h"

    static int g_checks = 0;
    static int g_failures = 0;

    static void check_eq_u32(uint32_t actual, uint32_t expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got 0x%x expected 0x%x\\n",
                    line, lbl, (unsigned int)actual, (unsigned int)expected);
            g_failures++;
        }
    }

    static void check_eq_int(int actual, int expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n",
                    line, lbl, actual, expected);
            g_failures++;
        }
    }

    static void check_true(int cond, const char *lbl, int line)
    {
        g_checks++;
        if (!cond) {
            fprintf(stderr, "FAIL line %d (%s): false\\n", line, lbl);
            g_failures++;
        }
    }

    #define CHK_U32(a, e, l) check_eq_u32((uint32_t)(a), (uint32_t)(e), (l), __LINE__)
    #define CHK_INT(a, e, l) check_eq_int((a), (e), (l), __LINE__)
    #define CHK_TRUE(c, l) check_true((c) ? 1 : 0, (l), __LINE__)

    int main(void)
    {
        static const struct {
            enum sp16_fb_band band;
            const char *name;
            uint16_t color;
            size_t off;
            size_t len;
        } specs[7] = {
            { SP16_FB_BAND_0,   "0",   0xFC00U, 0x00000U, 128000U },
            { SP16_FB_BAND_1,   "1",   0x07FFU, 0x1F400U, 128000U },
            { SP16_FB_BAND_2,   "2",   0x001FU, 0x3E800U, 128000U },
            { SP16_FB_BAND_3,   "3",   0xF81FU, 0x5DC00U, 128000U },
            { SP16_FB_BAND_4,   "4",   0xFFE0U, 0x7D000U, 128000U },
            { SP16_FB_BAND_5,   "5",   0x07E0U, 0x9C400U, 128000U },
            { SP16_FB_BAND_ERR, "err", 0xF800U, 0x9C400U, 128000U }
        };
        uint8_t *canary_fb;
        uint8_t *trunc_fb;
        char cmd_buf[64];
        char small_buf[24];
        char sentinel_small[24];
        enum sp16_fb_band parsed;
        size_t off;
        size_t len;
        size_t i;
        size_t j;

        CHK_U32(SP16_FB_WIDTH, 800U, "width");
        CHK_U32(SP16_FB_HEIGHT, 480U, "height");
        CHK_U32(SP16_FB_BPP, 16U, "bpp");
        CHK_U32(SP16_FB_STRIDE, 1600U, "stride");
        CHK_U32(SP16_FB_SMEM_LEN, 768000U, "smem_len");

        canary_fb = (uint8_t *)malloc(768000U + 4096U);
        trunc_fb = (uint8_t *)malloc(767999U);
        CHK_TRUE(canary_fb != NULL && trunc_fb != NULL, "alloc buffers");
        if (canary_fb == NULL || trunc_fb == NULL) {
            return 1;
        }

        for (i = 0U; i < 7U; i++) {
            uint8_t lo = (uint8_t)(specs[i].color & 0xFFU);
            uint8_t hi = (uint8_t)((specs[i].color >> 8) & 0xFFU);
            size_t mid = specs[i].off + (specs[i].len / 2U);
            size_t last = specs[i].off + specs[i].len - 2U;

            CHK_U32(sp16_fb_band_color(specs[i].band), specs[i].color, specs[i].name);
            CHK_INT(sp16_fb_band_bounds(specs[i].band, &off, &len), 0, "bounds rc");
            CHK_U32(off, specs[i].off, "band offset");
            CHK_U32(len, specs[i].len, "band len");
            CHK_U32(off + len - 1U, specs[i].off + 0x1F3FFU, "band inclusive end");

            CHK_INT(sp16_fb_parse_band_name(specs[i].name, &parsed), 0, "parse name");
            CHK_INT((int)parsed, (int)specs[i].band, "parsed enum");

            memset(canary_fb, 0xA5, 768000U + 4096U);
            CHK_INT(sp16_fb_paint_band(canary_fb, 768000U, specs[i].band), 0, "paint band");

            CHK_TRUE(canary_fb[specs[i].off] == lo && canary_fb[specs[i].off + 1U] == hi,
                     "first pixel");
            CHK_TRUE(canary_fb[mid] == lo && canary_fb[mid + 1U] == hi, "middle pixel");
            CHK_TRUE(canary_fb[last] == lo && canary_fb[last + 1U] == hi, "last pixel");

            for (j = 0U; j < specs[i].off; j++) {
                if (canary_fb[j] != 0xA5U) {
                    CHK_TRUE(0, "pre-band sentinel corrupted");
                    break;
                }
            }
            for (j = specs[i].off + specs[i].len; j < 768000U + 4096U; j++) {
                if (canary_fb[j] != 0xA5U) {
                    CHK_TRUE(0, "post-band or canary sentinel corrupted");
                    break;
                }
            }
        }

        CHK_INT(sp16_fb_parse_band_name("6", &parsed), 0, "parse 6");
        CHK_INT((int)parsed, (int)SP16_FB_BAND_ERR, "6 -> ERR");
        CHK_INT(sp16_fb_parse_band_name("ERR", &parsed), 0, "parse ERR");
        CHK_INT((int)parsed, (int)SP16_FB_BAND_ERR, "ERR -> ERR");
        CHK_INT(sp16_fb_parse_band_name("7", &parsed), -EINVAL, "invalid band 7");
        CHK_INT(sp16_fb_parse_band_name(NULL, &parsed), -EINVAL, "NULL band");
        CHK_U32(sp16_fb_band_color((enum sp16_fb_band)99), 0U, "invalid color");

        memset(trunc_fb, 0xA5, 767999U);
        CHK_INT(sp16_fb_paint_band(trunc_fb, 767999U, SP16_FB_BAND_0), -EINVAL, "truncated 767999B");
        for (j = 0U; j < 767999U; j++) {
            if (trunc_fb[j] != 0xA5U) {
                CHK_TRUE(0, "truncated buffer mutated");
                break;
            }
        }
        CHK_INT(sp16_fb_paint_band(NULL, 768000U, SP16_FB_BAND_0), -EINVAL, "NULL buf");

        memset(cmd_buf, 0x5A, sizeof(cmd_buf));
        CHK_INT(sp16_fb_format_paddr_cmdline(0x18800000U, cmd_buf, sizeof(cmd_buf)),
                0, "format 0x18800000");
        CHK_TRUE(strcmp(cmd_buf, "sp16_fb_paddr=0x18800000") == 0, "cmdline string");

        CHK_INT(sp16_fb_format_paddr_cmdline(0x10000000U, cmd_buf, sizeof(cmd_buf)),
                0, "format min 0x10000000");
        CHK_INT(sp16_fb_format_paddr_cmdline(0x4FEFF000U, cmd_buf, sizeof(cmd_buf)),
                0, "format max 0x4FEFF000");

        memcpy(cmd_buf, "KEEP_ME_SAFE", 13U);
        CHK_INT(sp16_fb_format_paddr_cmdline(0x18800001U, cmd_buf, sizeof(cmd_buf)),
                -EINVAL, "unaligned paddr");
        CHK_TRUE(strcmp(cmd_buf, "KEEP_ME_SAFE") == 0, "unaligned keeps buf");

        CHK_INT(sp16_fb_format_paddr_cmdline(0x0FFFF000U, cmd_buf, sizeof(cmd_buf)),
                -EINVAL, "below DDR3");
        CHK_TRUE(strcmp(cmd_buf, "KEEP_ME_SAFE") == 0, "below DDR3 keeps buf");

        CHK_INT(sp16_fb_format_paddr_cmdline(0x4FF00000U, cmd_buf, sizeof(cmd_buf)),
                -EINVAL, "ramoops zone");
        CHK_TRUE(strcmp(cmd_buf, "KEEP_ME_SAFE") == 0, "ramoops keeps buf");

        memset(sentinel_small, 0x3C, sizeof(sentinel_small));
        memcpy(small_buf, sentinel_small, sizeof(small_buf));
        CHK_INT(sp16_fb_format_paddr_cmdline(0x18800000U, small_buf, sizeof(small_buf)),
                -EINVAL, "small out_len=24");
        CHK_TRUE(memcmp(small_buf, sentinel_small, sizeof(small_buf)) == 0,
                 "small out_len keeps buf");
        CHK_INT(sp16_fb_format_paddr_cmdline(0x18800000U, NULL, 32U), -EINVAL, "NULL out");

        free(canary_fb);
        free(trunc_fb);

        if (g_failures > 0) {
            return 1;
        }
        printf("FB_HARNESS_PASSED checks=%d\\n", g_checks);
        return 0;
    }
    """
)


RAMOOPS_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>

    #include "sp16_ramoops.h"

    static int g_checks = 0;
    static int g_failures = 0;

    static void chk_int(int actual, int expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n",
                    line, lbl, actual, expected);
            g_failures++;
        }
    }

    #define CHK_INT(a, e, l) chk_int((a), (e), (l), __LINE__)

    int main(void)
    {
        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 0x00100000U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                0, "valid 1MiB ramoops");
        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 4096U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                0, "valid 4KiB ramoops");

        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 0x00100000U,
                                             0x4FE00000U, 0x00200000U,
                                             0x18800000U),
                -EINVAL, "kernel payload overlap");
        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 0x00100000U,
                                             0x12000000U, 0x02000000U,
                                             0x4F000000U),
                -EINVAL, "gpu 16MiB pool overlap");
        CHK_INT(sp16_ramoops_validate_region(0x4FEFF000U, 0x00100000U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                -EINVAL, "wrong phys_base below");
        CHK_INT(sp16_ramoops_validate_region(0x4FF01000U, 4096U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                -EINVAL, "wrong phys_base above");
        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 0x00100001U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                -EINVAL, "size > 1MiB");
        CHK_INT(sp16_ramoops_validate_region(0x4FF00000U, 4095U,
                                             0x12000000U, 0x02000000U,
                                             0x18800000U),
                -EINVAL, "size < 4KiB");

        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/mtd0"), 1, "forbid mtd0");
        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/ubi0"), 1, "forbid ubi0");
        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/mmcblk0p1"), 1, "forbid mmcblk0p1");
        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/subucom_spi0.0"), 1, "forbid subucom_spi0.0");
        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/ttymxc1"), 1, "forbid ttymxc1");
        CHK_INT(sp16_ramoops_is_forbidden_path("/./dev/mtd0"), 1, "forbid obfuscated mtd0");
        CHK_INT(sp16_ramoops_is_forbidden_path("/tmp/../etc/passwd"), 1, "forbid traversal");
        CHK_INT(sp16_ramoops_is_forbidden_path(""), 1, "forbid empty");
        CHK_INT(sp16_ramoops_is_forbidden_path(NULL), 1, "forbid NULL");
        CHK_INT(sp16_ramoops_is_forbidden_path("/dev/mem"), 0, "allow /dev/mem");
        CHK_INT(sp16_ramoops_is_forbidden_path("/tmp/ramoops.bin"), 0, "allow /tmp/ramoops.bin");

        if (g_failures > 0) {
            return 1;
        }
        printf("RAMOOPS_HARNESS_PASSED checks=%d\\n", g_checks);
        return 0;
    }
    """
)


WDT_FB_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>

    #include "kexec_validate.h"

    static int g_checks = 0;
    static int g_failures = 0;

    static void chk_int(int actual, int expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n",
                    line, lbl, actual, expected);
            g_failures++;
        }
    }

    static void chk_u16(uint16_t actual, uint16_t expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got 0x%04x expected 0x%04x\\n",
                    line, lbl, (unsigned int)actual, (unsigned int)expected);
            g_failures++;
        }
    }

    static void chk_true(int cond, const char *lbl, int line)
    {
        g_checks++;
        if (!cond) {
            fprintf(stderr, "FAIL line %d (%s): false\\n", line, lbl);
            g_failures++;
        }
    }

    #define CHK_INT(a, e, l) chk_int((a), (e), (l), __LINE__)
    #define CHK_U16(a, e, l) chk_u16((a), (e), (l), __LINE__)
    #define CHK_TRUE(c, l) chk_true((c) ? 1 : 0, (l), __LINE__)

    int main(void)
    {
        char cmdline[1024];
        char sentinel[1024];
        char long_cmd[1024];
        char small_cmd[20];
        char small_sentinel[20];

        CHK_INT(sp16_kexec_validate_wdt_timeout(0U), 0, "wdt 0");
        CHK_INT(sp16_kexec_validate_wdt_timeout(1U), -22, "wdt 1");
        CHK_INT(sp16_kexec_validate_wdt_timeout(9U), -22, "wdt 9");
        CHK_INT(sp16_kexec_validate_wdt_timeout(10U), 0, "wdt 10");
        CHK_INT(sp16_kexec_validate_wdt_timeout(60U), 0, "wdt 60");
        CHK_INT(sp16_kexec_validate_wdt_timeout(128U), 0, "wdt 128");
        CHK_INT(sp16_kexec_validate_wdt_timeout(129U), -22, "wdt 129");
        CHK_INT(sp16_kexec_validate_wdt_timeout(UINT32_MAX), -22, "wdt UINT32_MAX");

        CHK_U16(sp16_kexec_wdt_wcr_value(0x0038U, 60U), 0x7734U, "wcr (0x0038, 60) == 0x7734");
        CHK_U16(sp16_kexec_wdt_wcr_value(0x0008U, 10U), 0x1304U, "wcr (0x0008, 10) == 0x1304");
        CHK_U16(sp16_kexec_wdt_wcr_value(0xFFFFU, 128U), 0xFFF7U, "wcr (0xFFFF, 128) == 0xFFF7");

        memset(cmdline, 0, sizeof(cmdline));
        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x18800000U),
                0, "append to empty");
        CHK_TRUE(strcmp(cmdline, "sp16_fb_paddr=0x18800000") == 0, "empty result");

        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x19000000U),
                0, "idempotent at start");
        CHK_TRUE(strcmp(cmdline, "sp16_fb_paddr=0x18800000") == 0, "idempotent unchanged");

        snprintf(cmdline, sizeof(cmdline), "console=ttymxc0");
        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x18800000U),
                0, "append to non-empty");
        CHK_TRUE(strcmp(cmdline, "console=ttymxc0 sp16_fb_paddr=0x18800000") == 0,
                 "non-empty result");

        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x1A000000U),
                0, "idempotent after space");
        CHK_TRUE(strcmp(cmdline, "console=ttymxc0 sp16_fb_paddr=0x18800000") == 0,
                 "idempotent after space unchanged");

        memset(sentinel, 0x5A, sizeof(sentinel));
        snprintf(sentinel, sizeof(sentinel), "root=/dev/ram0");
        memcpy(cmdline, sentinel, sizeof(cmdline));

        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x0U), -22, "reject 0x0");
        CHK_TRUE(memcmp(cmdline, sentinel, sizeof(cmdline)) == 0, "0x0 keeps cmdline");

        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x18800001U),
                -22, "reject unaligned");
        CHK_TRUE(memcmp(cmdline, sentinel, sizeof(cmdline)) == 0, "unaligned keeps cmdline");

        CHK_INT(sp16_kexec_append_fb_paddr(cmdline, sizeof(cmdline), 0x4FF00000U),
                -22, "reject ramoops");
        CHK_TRUE(memcmp(cmdline, sentinel, sizeof(cmdline)) == 0, "ramoops keeps cmdline");

        memset(long_cmd, 'x', 1005U);
        long_cmd[1005] = '\\0';
        memcpy(sentinel, long_cmd, sizeof(sentinel));
        CHK_INT(sp16_kexec_append_fb_paddr(long_cmd, sizeof(long_cmd), 0x18800000U),
                -22, "reject SP16_CMDLINE_MAX_LEN overflow");
        CHK_TRUE(memcmp(long_cmd, sentinel, sizeof(long_cmd)) == 0, "overflow keeps cmdline");

        memset(small_sentinel, 0x41, sizeof(small_sentinel));
        small_sentinel[4] = '\\0';
        memcpy(small_cmd, small_sentinel, sizeof(small_cmd));
        CHK_INT(sp16_kexec_append_fb_paddr(small_cmd, sizeof(small_cmd), 0x18800000U),
                -22, "reject small cap");
        CHK_TRUE(memcmp(small_cmd, small_sentinel, sizeof(small_cmd)) == 0,
                 "small cap keeps cmdline");

        if (g_failures > 0) {
            return 1;
        }
        printf("WDT_FB_HARNESS_PASSED checks=%d\\n", g_checks);
        return 0;
    }
    """
)


class TestWave3FbPostcodeCompiledC(unittest.TestCase):
    """W3-01 / M-12: Compiled C99 library + sp16-fb-postcode CLI tests."""

    def test_fb_postcode_library_and_canary_bounds(self) -> None:
        with robust_tempdir() as sandbox:
            harness_c = sandbox / "fb_harness.c"
            harness_c.write_text(FB_HARNESS_C, encoding="utf-8", newline="\n")
            bin_path = sandbox / "fb_harness"

            before_src = snapshot_tree(FB_POSTCODE_DIR)
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(FB_POSTCODE_DIR)}",
                    POSIX.to_posix(FB_POSTCODE_DIR / "fb_postcode.c"),
                    POSIX.to_posix(harness_c),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(bin_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("FB_HARNESS_PASSED", run_proc.stdout)
            self.assertEqual(before_src, snapshot_tree(FB_POSTCODE_DIR))

    def test_sp16_fb_postcode_cli_paints_real_files_and_rejects_truncated(self) -> None:
        with robust_tempdir() as sandbox:
            cli_bin = sandbox / "sp16-fb-postcode"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(FB_POSTCODE_DIR)}",
                    POSIX.to_posix(FB_POSTCODE_DIR / "sp16-fb-postcode.c"),
                    POSIX.to_posix(FB_POSTCODE_DIR / "fb_postcode.c"),
                    "-o",
                    POSIX.to_posix(cli_bin),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            bands = [
                ("0", 0x00000, 128000, 0xFC00),
                ("1", 0x1F400, 128000, 0x07FF),
                ("2", 0x3E800, 128000, 0x001F),
                ("3", 0x5DC00, 128000, 0xF81F),
                ("4", 0x7D000, 128000, 0xFFE0),
                ("5", 0x9C400, 128000, 0x07E0),
                ("err", 0x9C400, 128000, 0xF800),
            ]
            fb_file = sandbox / "fb0.bin"
            for b_name, expected_off, expected_len, color in bands:
                with self.subTest(band=b_name):
                    fb_file.write_bytes(b"\x00" * 768000)
                    proc = POSIX.run(
                        [
                            POSIX.to_posix(cli_bin),
                            "--file",
                            POSIX.to_posix(fb_file),
                            "--band",
                            b_name,
                        ],
                        cwd=sandbox,
                    )
                    self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                    data = fb_file.read_bytes()
                    self.assertEqual(len(data), 768000)
                    pixel_bytes = bytes([color & 0xFF, (color >> 8) & 0xFF])
                    self.assertEqual(
                        data[expected_off : expected_off + expected_len],
                        pixel_bytes * (expected_len // 2),
                    )
                    self.assertEqual(data[:expected_off], b"\x00" * expected_off)
                    self.assertEqual(
                        data[expected_off + expected_len :],
                        b"\x00" * (768000 - expected_off - expected_len),
                    )

            trunc_file = sandbox / "trunc_fb0.bin"
            trunc_file.write_bytes(b"\x5A" * 767999)
            before_sha = hashlib.sha256(trunc_file.read_bytes()).hexdigest()
            trunc_proc = POSIX.run(
                [
                    POSIX.to_posix(cli_bin),
                    "--file",
                    POSIX.to_posix(trunc_file),
                    "--band",
                    "0",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(trunc_proc.returncode, 0)
            self.assertEqual(hashlib.sha256(trunc_file.read_bytes()).hexdigest(), before_sha)

            forb_proc = POSIX.run(
                [
                    POSIX.to_posix(cli_bin),
                    "--file",
                    "/dev/mtd0",
                    "--band",
                    "0",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(forb_proc.returncode, 0)

    def test_sp16_fb_postcode_rejects_forbidden_and_symlink_targets(self) -> None:
        with robust_tempdir() as sandbox:
            cli_bin = sandbox / "sp16-fb-postcode"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(FB_POSTCODE_DIR)}",
                    POSIX.to_posix(FB_POSTCODE_DIR / "sp16-fb-postcode.c"),
                    POSIX.to_posix(FB_POSTCODE_DIR / "fb_postcode.c"),
                    "-o",
                    POSIX.to_posix(cli_bin),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)

            for forbidden in (
                "/dev/mtd0",
                "/dev/gpiodrv",
                "/dev/watchdog",
                "/sys/class/backlight/backlight",
            ):
                with self.subTest(forbidden=forbidden):
                    fb_file = sandbox / "fb.bin"
                    fb_file.write_bytes(b"\x00" * 768000)
                    before_sha = hashlib.sha256(fb_file.read_bytes()).hexdigest()
                    proc = POSIX.run(
                        [
                            POSIX.to_posix(cli_bin),
                            "--file",
                            forbidden,
                            "--band",
                            "0",
                        ],
                        cwd=sandbox,
                    )
                    self.assertNotEqual(proc.returncode, 0)
                    self.assertEqual(hashlib.sha256(fb_file.read_bytes()).hexdigest(), before_sha)

            fb_file = sandbox / "real_fb.bin"
            fb_file.write_bytes(b"\x00" * 768000)
            before_sha = hashlib.sha256(fb_file.read_bytes()).hexdigest()
            link_path = sandbox / "fb_link.bin"
            ln_proc = POSIX.run(
                ["ln", "-s", "real_fb.bin", "fb_link.bin"],
                cwd=sandbox,
            )
            self.assertEqual(ln_proc.returncode, 0, msg=ln_proc.stdout + ln_proc.stderr)
            sym_proc = POSIX.run(
                [
                    POSIX.to_posix(cli_bin),
                    "--file",
                    "fb_link.bin",
                    "--band",
                    "0",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(sym_proc.returncode, 0)
            self.assertEqual(hashlib.sha256(fb_file.read_bytes()).hexdigest(), before_sha)


class TestWave3RamoopsCompiledC(unittest.TestCase):
    """W3-03 / M-09: Compiled C99 ramoops region validator + sp16-ramoops-probe CLI."""

    def test_ramoops_region_and_forbidden_paths_c99(self) -> None:
        with robust_tempdir() as sandbox:
            harness_c = sandbox / "ramoops_harness.c"
            harness_c.write_text(RAMOOPS_HARNESS_C, encoding="utf-8", newline="\n")
            bin_path = sandbox / "ramoops_harness"

            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(RAMOOPS_DIR)}",
                    POSIX.to_posix(RAMOOPS_DIR / "sp16_ramoops.c"),
                    POSIX.to_posix(harness_c),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(bin_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("RAMOOPS_HARNESS_PASSED", run_proc.stdout)

    def test_ramoops_probe_cli_write_read_verify_crc_and_forbidden_paths(self) -> None:
        with robust_tempdir() as sandbox:
            probe_bin = sandbox / "sp16-ramoops-probe"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(RAMOOPS_DIR)}",
                    POSIX.to_posix(RAMOOPS_DIR / "sp16-ramoops-probe.c"),
                    POSIX.to_posix(RAMOOPS_DIR / "sp16_ramoops.c"),
                    "-o",
                    POSIX.to_posix(probe_bin),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            rec_file = sandbox / "ramoops_probe.bin"
            write_proc = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--write",
                    "--file",
                    POSIX.to_posix(rec_file),
                    "--stage",
                    "2",
                    "--band",
                    "0",
                    "--seq",
                    "42",
                    "--wdt-armed",
                    "60",
                    "--fb-paddr",
                    "0x18800000",
                    "--msg",
                    "stage2-hang-probe",
                ],
                cwd=sandbox,
            )
            self.assertEqual(write_proc.returncode, 0, msg=write_proc.stdout + write_proc.stderr)

            read_proc = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--read",
                    "--file",
                    POSIX.to_posix(rec_file),
                    "--json",
                ],
                cwd=sandbox,
            )
            self.assertEqual(read_proc.returncode, 0, msg=read_proc.stdout + read_proc.stderr)
            parsed = json.loads(read_proc.stdout)
            self.assertEqual(parsed.get("magic"), "0x53503136")
            self.assertEqual(parsed.get("version"), 1)
            self.assertEqual(parsed.get("stage"), 2)
            self.assertEqual(parsed.get("band"), 0)
            self.assertEqual(parsed.get("seq"), 42)
            self.assertEqual(parsed.get("wdt_armed"), 60)
            self.assertEqual(parsed.get("fb_paddr"), "0x18800000")
            self.assertEqual(parsed.get("payload"), "stage2-hang-probe")

            ver_ok = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--verify",
                    "--file",
                    POSIX.to_posix(rec_file),
                    "--expect-seq",
                    "42",
                ],
                cwd=sandbox,
            )
            self.assertEqual(ver_ok.returncode, 0, msg=ver_ok.stdout + ver_ok.stderr)

            ver_bad_seq = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--verify",
                    "--file",
                    POSIX.to_posix(rec_file),
                    "--expect-seq",
                    "43",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(ver_bad_seq.returncode, 0)

            orig_bytes = bytearray(rec_file.read_bytes())

            hdr_flipped = bytearray(orig_bytes)
            hdr_flipped[8] ^= 0x01
            rec_file.write_bytes(bytes(hdr_flipped))
            ver_hdr_corrupt = POSIX.run(
                [POSIX.to_posix(probe_bin), "--verify", "--file", POSIX.to_posix(rec_file)],
                cwd=sandbox,
            )
            self.assertNotEqual(ver_hdr_corrupt.returncode, 0)

            pay_flipped = bytearray(orig_bytes)
            pay_flipped[32] ^= 0x01
            rec_file.write_bytes(bytes(pay_flipped))
            ver_pay_corrupt = POSIX.run(
                [POSIX.to_posix(probe_bin), "--verify", "--file", POSIX.to_posix(rec_file)],
                cwd=sandbox,
            )
            self.assertNotEqual(ver_pay_corrupt.returncode, 0)

            for forbidden in (
                "/dev/mtd0",
                "/dev/ubi0",
                "/dev/mmcblk0p1",
                "/dev/subucom_spi0.0",
                "/dev/ttymxc1",
            ):
                with self.subTest(forbidden=forbidden):
                    proc = POSIX.run(
                        [
                            POSIX.to_posix(probe_bin),
                            "--read",
                            "--file",
                            forbidden,
                        ],
                        cwd=sandbox,
                    )
                    self.assertNotEqual(proc.returncode, 0)

    def test_ramoops_probe_rejects_forbidden_symlink_wraparound_and_escapes(self) -> None:
        with robust_tempdir() as sandbox:
            probe_bin = sandbox / "sp16-ramoops-probe"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(RAMOOPS_DIR)}",
                    POSIX.to_posix(RAMOOPS_DIR / "sp16-ramoops-probe.c"),
                    POSIX.to_posix(RAMOOPS_DIR / "sp16_ramoops.c"),
                    "-o",
                    POSIX.to_posix(probe_bin),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)

            for forbidden in (
                "/dev/mtd0",
                "/dev/gpiodrv",
                "/dev/watchdog",
                "/sys/class/backlight/backlight",
            ):
                with self.subTest(forbidden=forbidden):
                    proc = POSIX.run(
                        [
                            POSIX.to_posix(probe_bin),
                            "--read",
                            "--file",
                            forbidden,
                        ],
                        cwd=sandbox,
                    )
                    self.assertNotEqual(proc.returncode, 0)

            rec_file = sandbox / "ramoops_probe.bin"
            write_proc = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--write",
                    "--file",
                    POSIX.to_posix(rec_file),
                    "--stage",
                    "2",
                    "--band",
                    "0",
                    "--seq",
                    "7",
                    "--msg",
                    "stage2-probe",
                ],
                cwd=sandbox,
            )
            self.assertEqual(write_proc.returncode, 0, msg=write_proc.stdout + write_proc.stderr)

            link_path = sandbox / "ramoops_link.bin"
            ln_proc = POSIX.run(
                ["ln", "-s", "ramoops.bin", "ramoops_link.bin"],
                cwd=sandbox,
            )
            self.assertEqual(ln_proc.returncode, 0, msg=ln_proc.stdout + ln_proc.stderr)
            sym_proc = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--read",
                    "--file",
                    "ramoops_link.bin",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(sym_proc.returncode, 0)

            wrap_proc = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--read",
                    "--file",
                    "/dev/mem",
                    "--offset",
                    "0xFFFFFFFFFFFFFFF0",
                ],
                cwd=sandbox,
            )
            self.assertNotEqual(wrap_proc.returncode, 0)

            esc_rec = sandbox / "esc_probe.bin"
            esc_write = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--write",
                    "--file",
                    POSIX.to_posix(esc_rec),
                    "--stage",
                    "2",
                    "--band",
                    "0",
                    "--seq",
                    "9",
                    "--msg",
                    "\x01\x1f",
                ],
                cwd=sandbox,
            )
            self.assertEqual(esc_write.returncode, 0, msg=esc_write.stdout + esc_write.stderr)
            esc_read = POSIX.run(
                [
                    POSIX.to_posix(probe_bin),
                    "--read",
                    "--file",
                    POSIX.to_posix(esc_rec),
                ],
                cwd=sandbox,
            )
            self.assertEqual(esc_read.returncode, 0, msg=esc_read.stdout + esc_read.stderr)
            self.assertIn("\\x01", esc_read.stdout)
            self.assertIn("\\x1f", esc_read.stdout)
            self.assertNotIn("\x01", esc_read.stdout)
            self.assertNotIn("\x1f", esc_read.stdout)


class TestWave3LoaderWdtAndFbValidateCompiledC(unittest.TestCase):
    """W3-02 / W3-04: Compiled C99 tests for WDT & sp16_fb_paddr helpers in kexec_validate.c."""

    def test_wdt_and_fb_paddr_helpers_c99(self) -> None:
        with robust_tempdir() as sandbox:
            harness_c = sandbox / "wdt_fb_harness.c"
            harness_c.write_text(WDT_FB_HARNESS_C, encoding="utf-8", newline="\n")
            bin_path = sandbox / "wdt_fb_harness"

            before_loader = snapshot_tree(LOADER_DIR)
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(LOADER_DIR)}",
                    POSIX.to_posix(LOADER_DIR / "kexec_validate.c"),
                    POSIX.to_posix(harness_c),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(bin_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("WDT_FB_HARNESS_PASSED", run_proc.stdout)
            self.assertEqual(before_loader, snapshot_tree(LOADER_DIR))


class TestWave3LaunchKernelStage2Flags(unittest.TestCase):
    """W3-02 / W3-03: Black-box POSIX sh sandbox tests for launch-kernel.sh Stage-2 flags."""

    def _create_sandbox(self, root: Path) -> dict[str, Path]:
        bin_dir = root / "bin"
        app_dir = root / "app"
        stick_dir = root / "stick"
        emmc_dir = root / "emmc"
        stage_dir = root / "stage"
        proc_dir = root / "proc"
        sys_cpu_dir = root / "sys_cpu"
        sys_block_dir = root / "sys_block"
        log_file = root / "shim_calls.log"
        console_file = root / "console.log"
        fb_tool = bin_dir / "sp16-fb-postcode"

        for d in (bin_dir, app_dir, stick_dir, emmc_dir, proc_dir, sys_cpu_dir, sys_block_dir):
            d.mkdir(parents=True, exist_ok=True)
        (proc_dir / "101" / "fd").mkdir(parents=True, exist_ok=True)
        (proc_dir / "101" / "stat").write_bytes(b"101 (init) S 1 101 101 0\n")
        (proc_dir / "swaps").write_bytes(b"Filename Type Size Used Priority\n")
        # Two attached devices, a volume of one and the class attribute file.
        sys_ubi_dir = root / "sys_ubi"
        for name in ("ubi7", "ubi11", "ubi7_0"):
            (sys_ubi_dir / name).mkdir(parents=True, exist_ok=True)
        (sys_ubi_dir / "version").write_bytes(b"1\n")
        for cpu in (1, 2, 3):
            cpu_dir = sys_cpu_dir / f"cpu{cpu}"
            cpu_dir.mkdir(parents=True, exist_ok=True)
            (cpu_dir / "online").write_text("1\n", encoding="utf-8", newline="\n")

        log_file.write_text("", encoding="utf-8", newline="\n")
        console_file.write_text("", encoding="utf-8", newline="\n")

        mounts_text = (
            f"/dev/mmcblk0p1 {POSIX.to_posix(emmc_dir)} vfat rw 0 0\n"
            f"/dev/sda1 {POSIX.to_posix(stick_dir)} vfat rw 0 0\n"
        )
        (proc_dir / "mounts").write_text(mounts_text, encoding="utf-8", newline="\n")

        ko_bytes = b"\x7fELF" + b"\x00" * 124
        img_bytes = board_image("pioneer,toraiz-sp16")
        (app_dir / "kexec_ram.ko").write_bytes(ko_bytes)
        (app_dir / "zImage-sp16-dtb").write_bytes(img_bytes)
        ko_sha = hashlib.sha256(ko_bytes).hexdigest()
        img_sha = hashlib.sha256(img_bytes).hexdigest()
        (app_dir / "SHA256SUMS.txt").write_text(
            f"{ko_sha}  kexec_ram.ko\n{img_sha}  zImage-sp16-dtb\n",
            encoding="utf-8",
            newline="\n",
        )

        shims = {
            "mount": textwrap.dedent(
                """\
                #!/bin/sh
                echo "mount $*" >> "$SHIM_LOG"
                case " $* " in
                    *" remount,ro "*)
                        if [ "${SHIM_KEEP_RW:-0}" != "1" ] && [ -n "${SP16_PROC_ROOT:-}" ] && [ -w "$SP16_PROC_ROOT/mounts" ]; then
                            mp=""
                            for a in "$@"; do mp="$a"; done
                            awk -v mp="$mp" '{
                                if ($2 == mp) {
                                    n = split($4, o, ",")
                                    out = ""
                                    for (i = 1; i <= n; i++) {
                                        val = (o[i] == "rw") ? "ro" : o[i]
                                        out = (i == 1) ? val : (out "," val)
                                    }
                                    $4 = out
                                }
                                print
                            }' "$SP16_PROC_ROOT/mounts" > "$SP16_PROC_ROOT/mounts.new" && mv "$SP16_PROC_ROOT/mounts.new" "$SP16_PROC_ROOT/mounts"
                        fi
                        ;;
                esac
                exit 0
                """
            ),
            "umount": "#!/bin/sh\necho \"umount $*\" >> \"$SHIM_LOG\"\nexit 0\n",
            "sync": "#!/bin/sh\necho \"sync\" >> \"$SHIM_LOG\"\nexit 0\n",
            "killall": "#!/bin/sh\necho \"killall $*\" >> \"$SHIM_LOG\"\nexit 0\n",
            "sleep": "#!/bin/sh\necho \"sleep $*\" >> \"$SHIM_LOG\"\nexit 0\n",
            "insmod": "#!/bin/sh\necho \"insmod $*\" >> \"$SHIM_LOG\"\nexit 0\n",
            "uname": (
                "#!/bin/sh\n"
                "echo \"uname $*\" >> \"$SHIM_LOG\"\n"
                "if [ \"${1:-}\" = \"-r\" ]; then\n"
                "    printf '3.0.101-2790-gc248ed7\\n'\n"
                "    exit 0\n"
                "fi\n"
                "printf 'Linux\\n'\n"
                "exit 0\n"
            ),
            "sp16-fb-postcode": (
                "#!/bin/sh\n"
                "echo \"sp16-fb-postcode $*\" >> \"$SHIM_LOG\"\n"
                "printf 'sp16_fb_paddr=0x18800000\\n'\n"
                "exit 0\n"
            ),
        }
        for name, body in shims.items():
            shim_path = bin_dir / name
            shim_path.write_text(body, encoding="utf-8", newline="\n")
            os.chmod(shim_path, 0o755)

        return {
            "bin": bin_dir,
            "app": app_dir,
            "stick": stick_dir,
            "emmc": emmc_dir,
            "stage": stage_dir,
            "proc": proc_dir,
            "sys_cpu": sys_cpu_dir,
            "sys_block": sys_block_dir,
            "sys_ubi": sys_ubi_dir,
            "log": log_file,
            "console": console_file,
            "fb_tool": fb_tool,
        }

    def _run_launch(
        self,
        paths: dict[str, Path],
        *,
        wdt_timeout_sec: str,
        ramoops_probe: str,
    ) -> tuple[subprocess.CompletedProcess[str], list[str]]:
        base_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
        env_vars = {
            "PATH": f"{POSIX.to_posix(paths['bin'])}:{base_path}",
            "BOOTMENU_UNIT": "sp16",
            "BOOTMENU_APP_DIR": POSIX.to_posix(paths["app"]),
            "BOOTMENU_STICK": POSIX.to_posix(paths["stick"]),
            "SP16_STAGE_DIR": POSIX.to_posix(paths["stage"]),
            "SP16_PROC_ROOT": POSIX.to_posix(paths["proc"]),
            "SP16_SYS_CPU_ROOT": POSIX.to_posix(paths["sys_cpu"]),
            "SP16_SYS_BLOCK_ROOT": POSIX.to_posix(paths["sys_block"]),
            "SP16_SYS_UBI_ROOT": POSIX.to_posix(paths["sys_ubi"]),
            "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
            "SP16_SKIP_UNAME_CHECK": "0",
            "SP16_UNAME_R": "",
            "SP16_WDT_TIMEOUT_SEC": wdt_timeout_sec,
            "SP16_RAMOOPS_PROBE": ramoops_probe,
            "SP16_FB_TOOL": POSIX.to_posix(paths["fb_tool"]),
            "SHIM_LOG": POSIX.to_posix(paths["log"]),
        }
        proc = POSIX.run(
            ["sh", POSIX.to_posix(LAUNCH_SCRIPT)],
            env_vars=env_vars,
            cwd=paths["app"],
        )
        calls = [
            line.strip()
            for line in paths["log"].read_text(encoding="utf-8").splitlines()
            if line.strip()
        ]
        return proc, calls

    def test_stage2_wdt_ramoops_and_fb_tool_invocation(self) -> None:
        with robust_tempdir() as sandbox:
            paths = self._create_sandbox(sandbox)
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, wdt_timeout_sec="60", ramoops_probe="1")

            self.assertEqual(
                proc.returncode,
                0,
                msg=proc.stdout + proc.stderr + paths["console"].read_text(encoding="utf-8"),
            )
            insmod_calls = [c for c in calls if c.startswith("insmod ")]
            self.assertEqual(len(insmod_calls), 1)
            self.assertIn("wdt_timeout_sec=60", insmod_calls[0])
            self.assertIn("ramoops_probe=1", insmod_calls[0])

            fb_calls = [c for c in calls if c.startswith("sp16-fb-postcode ")]
            self.assertEqual(fb_calls, ["sp16-fb-postcode --query-paddr --pan-reset"])
            idx_fb = calls.index(fb_calls[0])
            idx_insmod = calls.index(insmod_calls[0])
            self.assertLess(idx_fb, idx_insmod)
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_invalid_stage2_flags_exit_1_with_zero_side_effects(self) -> None:
        for bad_wdt in ("", "5", "9", "129", "60;id", "-1"):
            with self.subTest(wdt_timeout_sec=bad_wdt):
                with robust_tempdir() as sandbox:
                    paths = self._create_sandbox(sandbox)
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(
                        paths, wdt_timeout_sec=bad_wdt, ramoops_probe="0"
                    )

                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertFalse(
                        any(
                            c.startswith(("killall ", "mount ", "insmod ", "sp16-fb-postcode "))
                            for c in calls
                        )
                    )
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))

        for bad_ramoops in ("", "2", "1;id"):
            with self.subTest(ramoops_probe=bad_ramoops):
                with robust_tempdir() as sandbox:
                    paths = self._create_sandbox(sandbox)
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(
                        paths, wdt_timeout_sec="60", ramoops_probe=bad_ramoops
                    )

                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertFalse(
                        any(
                            c.startswith(("killall ", "mount ", "insmod ", "sp16-fb-postcode "))
                            for c in calls
                        )
                    )
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))


class TestWave3ModuleAbi(unittest.TestCase):
    """Verify compiled out/kexec_ram.ko symvers ABI and Wave 3 modinfo parms when present."""

    def test_compiled_kexec_ram_ko_symvers_and_wave3_parms_when_present(self) -> None:
        ko_path = REPO_ROOT / "out" / "kexec_ram.ko"
        if ko_path.is_file():
            symvers_path = STOCK_KBUILD_DIR / "Module.symvers"
            before_ko_sha = hashlib.sha256(ko_path.read_bytes()).hexdigest()
            before_symvers_sha = hashlib.sha256(symvers_path.read_bytes()).hexdigest()

            abi_proc = subprocess.run(
                [
                    sys.executable,
                    str(EXTRACT_SYMVERS),
                    "--check-abi",
                    str(ko_path),
                    "--symvers",
                    str(symvers_path),
                ],
                cwd=str(REPO_ROOT),
                capture_output=True,
                text=True,
                encoding="utf-8",
                check=False,
            )
            self.assertEqual(abi_proc.returncode, 0, msg=abi_proc.stdout + abi_proc.stderr)
            self.assertIn("ABI OK", abi_proc.stdout)

            modinfo_proc = POSIX.run(
                ["modinfo", "-F", "parm", POSIX.to_posix(ko_path)],
                env_vars={"PATH": "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"},
                cwd=REPO_ROOT,
            )
            self.assertEqual(
                modinfo_proc.returncode,
                0,
                msg=modinfo_proc.stdout + modinfo_proc.stderr,
            )
            parm_names = {
                line.split(":", 1)[0].strip()
                for line in modinfo_proc.stdout.splitlines()
                if line.strip()
            }
            self.assertIn("wdt_timeout_sec", parm_names)
            self.assertIn("ramoops_probe", parm_names)
            self.assertEqual(
                hashlib.sha256(ko_path.read_bytes()).hexdigest(),
                before_ko_sha,
            )
            self.assertEqual(
                hashlib.sha256(symvers_path.read_bytes()).hexdigest(),
                before_symvers_sha,
            )


class TestWave3InitNetCarrierSandbox(unittest.TestCase):
    """Wave 7B: Verify initramfs/init SANDBOX_MODE=1 emits SP16_NET_CARRIER alongside SP16_NET_UP & SP16_ZERO_FLASH_OK."""

    def _run_init_with_carrier(
        self,
        *,
        carrier_content: str | None,
        cmdline_text: str,
    ) -> tuple[subprocess.CompletedProcess[str], dict[str, str], dict[str, str], list[str]]:
        with robust_tempdir() as sandbox:
            bin_dir = sandbox / "bin"
            proc_dir = sandbox / "proc"
            sys_dir = sandbox / "sys"
            eth0_dir = sys_dir / "class" / "net" / "eth0"
            fb_dev = sandbox / "fb0"
            keys_file = sandbox / "authorized_keys"
            ip_log = sandbox / "ip.log"
            db_log = sandbox / "dropbear.log"
            fb_log = sandbox / "fb.log"

            for d in (bin_dir, proc_dir, eth0_dir):
                d.mkdir(parents=True, exist_ok=True)
            fb_dev.write_bytes(b"\x00" * 16)
            (proc_dir / "mounts").write_text(
                "tmpfs /run tmpfs rw 0 0\n/dev/mmcblk0p1 /mnt/emmc vfat ro 0 0\n",
                encoding="utf-8",
                newline="\n",
            )
            (proc_dir / "cmdline").write_text(cmdline_text, encoding="utf-8", newline="\n")
            keys_file.write_text(
                "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKeyOnlySandbox test@example.invalid\n",
                encoding="utf-8",
                newline="\n",
            )
            for f in (ip_log, db_log, fb_log):
                f.write_text("", encoding="utf-8", newline="\n")

            if carrier_content is not None:
                (eth0_dir / "carrier").write_text(
                    carrier_content, encoding="utf-8", newline="\n"
                )

            for name, env_var in (
                ("ip", "MOCK_IP_LOG"),
                ("dropbear", "MOCK_DB_LOG"),
                ("sp16-fb-postcode", "MOCK_FB_LOG"),
            ):
                shim = bin_dir / name
                shim.write_text(
                    f'#!/bin/sh\necho "$*" >> "${env_var}"\nexit 0\n',
                    encoding="utf-8",
                    newline="\n",
                )
                os.chmod(shim, 0o755)

            before_sys_proc = snapshot_tree(sys_dir)
            before_sys_proc.update(
                {f"proc/{k}": v for k, v in snapshot_tree(proc_dir).items()}
            )

            env_vars = {
                "PATH": "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
                "SP16_SANDBOX_MODE": "1",
                "SP16_PROC_ROOT": POSIX.to_posix(proc_dir),
                "SP16_SYS_ROOT": POSIX.to_posix(sys_dir),
                "SP16_FB_DEV": POSIX.to_posix(fb_dev),
                "SP16_FB_TOOL": POSIX.to_posix(bin_dir / "sp16-fb-postcode"),
                "SP16_IP_CMD": POSIX.to_posix(bin_dir / "ip"),
                "SP16_DROPBEAR_BIN": POSIX.to_posix(bin_dir / "dropbear"),
                "SP16_DROPBEAR_KEYS": POSIX.to_posix(keys_file),
                "MOCK_IP_LOG": POSIX.to_posix(ip_log),
                "MOCK_DB_LOG": POSIX.to_posix(db_log),
                "MOCK_FB_LOG": POSIX.to_posix(fb_log),
            }
            proc = POSIX.run(
                ["sh", POSIX.to_posix(INIT_SCRIPT)], env_vars=env_vars, cwd=REPO_ROOT
            )

            after_sys_proc = snapshot_tree(sys_dir)
            after_sys_proc.update(
                {f"proc/{k}": v for k, v in snapshot_tree(proc_dir).items()}
            )
            tmp_files = [
                p.relative_to(sandbox).as_posix()
                for p in sandbox.rglob("*.tmp")
            ]
            return proc, before_sys_proc, after_sys_proc, tmp_files

    def test_sandbox_mode_emits_net_carrier_0_1_and_unknown(self) -> None:
        cases = [
            ("carrier_down_0", "0\n", "console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n", "192.0.2.16/24", "0"),
            ("carrier_up_1", "1\n", "console=ttymxc0,115200\n", "169.254.16.16/16", "1"),
            ("carrier_missing_unknown", None, "console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n", "192.0.2.16/24", "unknown"),
            ("carrier_invalid_2_unknown", "2\n", "console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n", "192.0.2.16/24", "unknown"),
            ("carrier_empty_unknown", "", "console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n", "192.0.2.16/24", "unknown"),
        ]
        for label, carrier_val, cmdline, expected_cidr, expected_carrier in cases:
            with self.subTest(case=label):
                proc, before, after, tmp_files = self._run_init_with_carrier(
                    carrier_content=carrier_val,
                    cmdline_text=cmdline,
                )
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                lines = proc.stdout.splitlines()
                self.assertIn("SP16_ZERO_FLASH_OK", lines)
                self.assertIn(f"SP16_NET_UP: eth0 {expected_cidr}", lines)
                self.assertIn(f"SP16_NET_CARRIER: eth0 {expected_carrier}", lines)
                self.assertIn("SP16_STAGE3_INIT_READY", lines)
                self.assertLess(
                    lines.index("SP16_ZERO_FLASH_OK"),
                    lines.index(f"SP16_NET_UP: eth0 {expected_cidr}"),
                )
                self.assertLess(
                    lines.index(f"SP16_NET_UP: eth0 {expected_cidr}"),
                    lines.index(f"SP16_NET_CARRIER: eth0 {expected_carrier}"),
                )
                self.assertEqual(before, after)
                self.assertEqual(tmp_files, [])


if __name__ == "__main__":
    unittest.main()
