"""Wave 2 forensic black-box and boundary fuzzing tests for loader, launcher, and trampoline ABI.

Executes real compiled C99 binaries against loader/kexec_validate.c and
stub/kexec_trampoline_abi.h, executes bootmenu-app/launch-kernel.sh in isolated
POSIX sh sandboxes with PATH shims, and validates out/kexec_ram.ko ABI against
stock-kbuild/Module.symvers when present on disk.

Supports both native POSIX environments (Linux/CI) and Windows hosts via WSL2
(wsl.exe --exec) without skipping any tests.
"""
from __future__ import annotations

import contextlib
import hashlib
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

REPO_ROOT = Path(__file__).resolve().parent.parent
LOADER_DIR = REPO_ROOT / "loader"
STUB_DIR = REPO_ROOT / "stub"
BOOTMENU_APP_DIR = REPO_ROOT / "bootmenu-app"
LAUNCH_SCRIPT = BOOTMENU_APP_DIR / "launch-kernel.sh"
STOCK_KBUILD_DIR = REPO_ROOT / "stock-kbuild"
EXTRACT_SYMVERS = STOCK_KBUILD_DIR / "extract_symvers.py"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    """Create a temp directory with retry cleanup for transient Windows/WSL file locks."""
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave2_"))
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
    """Run POSIX commands (gcc, sh, env) natively or via wsl.exe on Windows."""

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
            run_env = None
        else:
            full_cmd = cmd
            run_env = None

        return subprocess.run(
            full_cmd,
            cwd=str(cwd) if cwd is not None else None,
            env=run_env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )


POSIX = PosixRunner()


VALIDATOR_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <stdlib.h>
    #include <string.h>

    #include "kexec_validate.h"

    static int g_checks = 0;
    static int g_failures = 0;

    static void check_eq_int(int actual, int expected, const char *label, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n",
                    line, label, actual, expected);
            g_failures++;
        }
    }

    static void check_true(int cond, const char *label, int line)
    {
        g_checks++;
        if (!cond) {
            fprintf(stderr, "FAIL line %d (%s): condition false\\n", line, label);
            g_failures++;
        }
    }

    #define CHECK_INT(a, e, lbl) check_eq_int((a), (e), (lbl), __LINE__)
    #define CHECK_TRUE(c, lbl) check_true((c) ? 1 : 0, (lbl), __LINE__)

    static void put_le32(uint8_t *p, uint32_t v)
    {
        p[0] = (uint8_t)(v & 0xFFU);
        p[1] = (uint8_t)((v >> 8) & 0xFFU);
        p[2] = (uint8_t)((v >> 16) & 0xFFU);
        p[3] = (uint8_t)((v >> 24) & 0xFFU);
    }

    static void put_be32(uint8_t *p, uint32_t v)
    {
        p[0] = (uint8_t)((v >> 24) & 0xFFU);
        p[1] = (uint8_t)((v >> 16) & 0xFFU);
        p[2] = (uint8_t)((v >> 8) & 0xFFU);
        p[3] = (uint8_t)(v & 0xFFU);
    }

    static void test_load_addr(void)
    {
        CHECK_INT(EINVAL, 22, "EINVAL == 22");
        CHECK_INT(ENOENT, 2, "ENOENT == 2");
        CHECK_INT(EBUSY, 16, "EBUSY == 16");

        CHECK_INT(sp16_kexec_validate_load_addr(0x12000000U, 4096U), 0, "default 0x12000000 4K");
        CHECK_INT(sp16_kexec_validate_load_addr(0x10008000U, 4U), 0, "min boundary");
        CHECK_INT(sp16_kexec_validate_load_addr(0x4BEFFFFCU, 4U), 0, "max boundary");
        CHECK_INT(sp16_kexec_validate_load_addr(0x4BEFFFFCU, 0U), 0, "max aligned zero size");
        CHECK_INT(sp16_kexec_validate_load_addr(0x12000000U, 0U), 0, "zero size");

        CHECK_INT(sp16_kexec_validate_load_addr(0x12000001U, 4096U), -22, "unaligned +1");
        CHECK_INT(sp16_kexec_validate_load_addr(0x12000002U, 4096U), -22, "unaligned +2");
        CHECK_INT(sp16_kexec_validate_load_addr(0x12000003U, 4096U), -22, "unaligned +3");

        CHECK_INT(sp16_kexec_validate_load_addr(0x10007FC0U, 4096U), -22, "below min 0x10007FC0");
        CHECK_INT(sp16_kexec_validate_load_addr(0x10007FFCU, 4U), -22, "just below min");
        CHECK_INT(sp16_kexec_validate_load_addr(0x00000000U, 4096U), -22, "zero addr");

        CHECK_INT(sp16_kexec_validate_load_addr(0x4BF00000U, 4096U), -22, "above max");
        CHECK_INT(sp16_kexec_validate_load_addr(0x4BF00000U, 0U), -22, "above max zero size");
        CHECK_INT(sp16_kexec_validate_load_addr(0x4BEFFFFCU, 5U), -22, "crosses max by 1");

        CHECK_INT(sp16_kexec_validate_load_addr(0x4BFFF000U, 0xC0000000U), -22, "uint32 overflow high");
        CHECK_INT(sp16_kexec_validate_load_addr(0x12000000U, 0xF0000000U), -22, "uint32 overflow mid");
        CHECK_INT(sp16_kexec_validate_load_addr(0x10008000U, 0xFFFFFFFFU), -22, "uint32 overflow max size");

        CHECK_INT(sp16_kexec_validate_load_addr(0x4FF00000U, 4096U), -22, "ramoops direct");
        CHECK_INT(sp16_kexec_validate_load_addr(0x4BEFF000U, 0x04100000U), -22, "ramoops overlap span");
    }

    static void test_zimage(void)
    {
        uint8_t small[4096];
        uint8_t *max_buf;
        uint8_t *over_buf;

        memset(small, 0, sizeof(small));
        put_le32(small + 0x24, 0x016F2818U);
        put_le32(small + 0x28, 0U);
        put_le32(small + 0x2C, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 64U), 0, "valid 64B zImage");

        put_le32(small + 0x28, 0x1000U);
        put_le32(small + 0x2C, 0x2000U);
        CHECK_INT(sp16_kexec_validate_zimage(small, sizeof(small)), 0, "valid 4096B zImage");

        CHECK_INT(sp16_kexec_validate_zimage(NULL, 64U), -22, "NULL zImage");
        CHECK_INT(sp16_kexec_validate_zimage(small, 63U), -22, "63B < min");
        CHECK_INT(sp16_kexec_validate_zimage(small, 0U), -22, "0B < min");

        put_le32(small + 0x24, 0x016F2819U);
        put_le32(small + 0x28, 0U);
        put_le32(small + 0x2C, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 64U), -22, "bad magic");

        put_le32(small + 0x24, 0x18286F01U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 64U), -22, "endian-swapped magic");

        put_le32(small + 0x24, 0x016F2818U);
        put_le32(small + 0x28, 0U);
        put_le32(small + 0x2C, 0x00500000U);
        CHECK_INT(sp16_kexec_validate_zimage(small, sizeof(small)), -22, "truncated 5MiB image");

        put_le32(small + 0x28, 128U);
        put_le32(small + 0x2C, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, sizeof(small)), -22, "z_end < z_start");

        max_buf = (uint8_t *)calloc(1U, 33554432U);
        CHECK_TRUE(max_buf != NULL, "calloc 32MiB");
        if (max_buf != NULL) {
            put_le32(max_buf + 0x24, 0x016F2818U);
            put_le32(max_buf + 0x28, 0U);
            put_le32(max_buf + 0x2C, 33554432U);
            CHECK_INT(sp16_kexec_validate_zimage(max_buf, 33554432U), 0, "exact 32MiB max");
            free(max_buf);
        }

        over_buf = (uint8_t *)calloc(1U, 33554433U);
        CHECK_TRUE(over_buf != NULL, "calloc 32MiB+1");
        if (over_buf != NULL) {
            put_le32(over_buf + 0x24, 0x016F2818U);
            put_le32(over_buf + 0x28, 0U);
            put_le32(over_buf + 0x2C, 33554433U);
            CHECK_INT(sp16_kexec_validate_zimage(over_buf, 33554433U), -22, "32MiB+1 > max");
            free(over_buf);
        }
    }

    static void test_dtb(void)
    {
        uint8_t buf[256];
        uint8_t *max_dtb;
        uint8_t *over_dtb;

        memset(buf, 0, sizeof(buf));
        put_be32(buf, 0xD00DFEEDU);
        put_be32(buf + 4, 40U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 40U), 0, "valid 40B dtb");

        put_be32(buf + 4, 256U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), 0, "valid 256B dtb");

        CHECK_INT(sp16_kexec_validate_dtb(NULL, 40U), -22, "NULL dtb");
        put_be32(buf + 4, 39U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 39U), -22, "39B < min");
        CHECK_INT(sp16_kexec_validate_dtb(buf, 0U), -22, "0B < min");

        put_be32(buf, 0xEDFE0DD0U);
        put_be32(buf + 4, 40U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 40U), -22, "little-endian magic");

        put_be32(buf, 0xD00DFEEDU);
        put_be32(buf + 4, 255U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "totalsize < len");

        put_be32(buf + 4, 257U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "totalsize > len");

        max_dtb = (uint8_t *)calloc(1U, 2097152U);
        CHECK_TRUE(max_dtb != NULL, "calloc 2MiB");
        if (max_dtb != NULL) {
            put_be32(max_dtb, 0xD00DFEEDU);
            put_be32(max_dtb + 4, 2097152U);
            CHECK_INT(sp16_kexec_validate_dtb(max_dtb, 2097152U), 0, "exact 2MiB max dtb");
            free(max_dtb);
        }

        over_dtb = (uint8_t *)calloc(1U, 2097153U);
        CHECK_TRUE(over_dtb != NULL, "calloc 2MiB+1");
        if (over_dtb != NULL) {
            put_be32(over_dtb, 0xD00DFEEDU);
            put_be32(over_dtb + 4, 2097153U);
            CHECK_INT(sp16_kexec_validate_dtb(over_dtb, 2097153U), -22, "2MiB+1 > max dtb");
            free(over_dtb);
        }
    }

    static void test_initrd(void)
    {
        CHECK_INT(sp16_kexec_validate_initrd(1U), 0, "initrd 1B");
        CHECK_INT(sp16_kexec_validate_initrd(4096U), 0, "initrd 4K");
        CHECK_INT(sp16_kexec_validate_initrd(33554432U), 0, "initrd 32MiB");
        CHECK_INT(sp16_kexec_validate_initrd(0U), -22, "initrd 0B");
        CHECK_INT(sp16_kexec_validate_initrd(33554433U), -22, "initrd 32MiB+1");
        CHECK_INT(sp16_kexec_validate_initrd((size_t)-1), -22, "initrd size_t max");
    }

    static void test_cmdline(void)
    {
        char out[1024];
        char sentinel[1024];
        char large_in[1026];
        char small_out[8];
        char small_sentinel[8];
        const char nul_mid[] = {'a', 'b', '\\0', 'c', 'd'};
        const char bell_mid[] = {'a', 'b', '\\x07', 'c', 'd'};
        const char cr_mid[] = {'a', 'b', '\\r', 'c', 'd'};
        const char del_mid[] = {'a', 'b', '\\x7f', 'c', 'd'};

        memset(sentinel, 0x5A, sizeof(sentinel));
        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline("console=ttymxc0\\n", 16U, out, sizeof(out)),
                  0, "strip LF");
        CHECK_TRUE(strcmp(out, "console=ttymxc0") == 0, "strip LF output");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline("console=ttymxc0\\r\\n", 17U, out, sizeof(out)),
                  0, "strip CRLF");
        CHECK_TRUE(strcmp(out, "console=ttymxc0") == 0, "strip CRLF output");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline("", 0U, out, sizeof(out)), 0, "empty cmdline");
        CHECK_TRUE(strcmp(out, "") == 0, "empty cmdline output");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline("\\n", 1U, out, sizeof(out)), 0, "newline only");
        CHECK_TRUE(strcmp(out, "") == 0, "newline only output");

        memset(large_in, 'A', 1023U);
        large_in[1023] = '\\n';
        large_in[1024] = '\\0';
        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(large_in, 1023U, out, sizeof(out)),
                  0, "exact 1023 chars");
        CHECK_TRUE(strlen(out) == 1023U, "1023 chars length");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(large_in, 1024U, out, sizeof(out)),
                  0, "1023 chars + LF");
        CHECK_TRUE(strlen(out) == 1023U, "1023 chars + LF length");

        memset(large_in, 'B', 1024U);
        large_in[1024] = '\\0';
        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(large_in, 1024U, out, sizeof(out)),
                  -22, "1024 chars overflow");
        CHECK_TRUE(memcmp(out, sentinel, sizeof(out)) == 0, "out intact on 1024 overflow");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(nul_mid, sizeof(nul_mid), out, sizeof(out)),
                  -22, "embedded NUL");
        CHECK_TRUE(memcmp(out, sentinel, sizeof(out)) == 0, "out intact on embedded NUL");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(bell_mid, sizeof(bell_mid), out, sizeof(out)),
                  -22, "control char 0x07");
        CHECK_TRUE(memcmp(out, sentinel, sizeof(out)) == 0, "out intact on 0x07");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(cr_mid, sizeof(cr_mid), out, sizeof(out)),
                  -22, "embedded CR");
        CHECK_TRUE(memcmp(out, sentinel, sizeof(out)) == 0, "out intact on embedded CR");

        memcpy(out, sentinel, sizeof(out));
        CHECK_INT(sp16_kexec_validate_cmdline(del_mid, sizeof(del_mid), out, sizeof(out)),
                  -22, "DEL 0x7f");
        CHECK_TRUE(memcmp(out, sentinel, sizeof(out)) == 0, "out intact on 0x7f");

        memset(small_sentinel, 0x3C, sizeof(small_sentinel));
        memcpy(small_out, small_sentinel, sizeof(small_out));
        CHECK_INT(sp16_kexec_validate_cmdline("12345678", 8U, small_out, sizeof(small_out)),
                  -22, "out_cap too small");
        CHECK_TRUE(memcmp(small_out, small_sentinel, sizeof(small_out)) == 0, "small_out intact");

        CHECK_INT(sp16_kexec_validate_cmdline(NULL, 1U, out, sizeof(out)), -22, "NULL buf");
        CHECK_INT(sp16_kexec_validate_cmdline("ok", 2U, NULL, 16U), -22, "NULL out");
        CHECK_INT(sp16_kexec_validate_cmdline("ok", 2U, out, 0U), -22, "zero out_cap");
    }

    static void test_image_path(void)
    {
        char overlong[4105];

        CHECK_INT(sp16_kexec_validate_image_path("/dev/sp16-ram/zImage-sp16-dtb"), 0, "valid sp16-ram");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/kexec-stage/zImage-sp16-dtb"), 0, "valid kexec-stage");
        CHECK_INT(sp16_kexec_validate_image_path("/tmp/zImage"), 0, "valid tmp");

        CHECK_INT(sp16_kexec_validate_image_path(NULL), -22, "NULL path");
        CHECK_INT(sp16_kexec_validate_image_path(""), -22, "empty path");
        CHECK_INT(sp16_kexec_validate_image_path("/"), -22, "root slash");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/sp16-ram/"), -22, "trailing slash");
        CHECK_INT(sp16_kexec_validate_image_path("zImage"), -22, "relative path");
        CHECK_INT(sp16_kexec_validate_image_path("./zImage"), -22, "dot relative");
        CHECK_INT(sp16_kexec_validate_image_path("/tmp/../etc/passwd"), -22, "dotdot traversal");
        CHECK_INT(sp16_kexec_validate_image_path("/.."), -22, "root dotdot");
        CHECK_INT(sp16_kexec_validate_image_path("/tmp/.."), -22, "trailing dotdot");

        CHECK_INT(sp16_kexec_validate_image_path("/dev/mtd0"), -22, "forbidden mtd0");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/ubi0_0"), -22, "forbidden ubi0_0");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/mmcblk0p1"), -22, "forbidden mmcblk0p1");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/subucom_spi0.0"), -22, "forbidden subucom_spi0.0");
        CHECK_INT(sp16_kexec_validate_image_path("/sys/class/backlight/backlight/brightness"), -22, "forbidden backlight");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/watchdog"), -22, "forbidden watchdog");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/ttymxc1"), -22, "forbidden ttymxc1");
        CHECK_INT(sp16_kexec_validate_image_path("/./dev/mtd0"), -22, "obfuscated /./dev/mtd0");
        CHECK_INT(sp16_kexec_validate_image_path("//dev//watchdog"), -22, "obfuscated //dev//watchdog");
        CHECK_INT(sp16_kexec_validate_image_path("/sys/./class/backlight/backlight/brightness"), -22, "obfuscated backlight");
        CHECK_INT(sp16_kexec_validate_image_path("/tmp/bad\\x07path"), -22, "control byte in path");

        overlong[0] = '/';
        memset(overlong + 1, 'a', 4096U);
        overlong[4097] = '\\0';
        CHECK_INT(sp16_kexec_validate_image_path(overlong), -22, "overlong path > 4095");
    }

    static void test_boot_trigger(void)
    {
        CHECK_INT(sp16_kexec_validate_boot_trigger("1", 1U, 4096U, 1U, 0), 0, "trigger 1");
        CHECK_INT(sp16_kexec_validate_boot_trigger("1\\n", 2U, 4096U, 1U, 0), 0, "trigger 1+LF");
        CHECK_INT(sp16_kexec_validate_boot_trigger("BOOT", 4U, 4096U, 1U, 0), 0, "trigger BOOT");
        CHECK_INT(sp16_kexec_validate_boot_trigger("BOOT\\n", 5U, 4096U, 1U, 0), 0, "trigger BOOT+LF");

        CHECK_INT(sp16_kexec_validate_boot_trigger("0", 1U, 4096U, 1U, 0), -22, "reject 0");
        CHECK_INT(sp16_kexec_validate_boot_trigger("boot", 4U, 4096U, 1U, 0), -22, "reject lowercase boot");
        CHECK_INT(sp16_kexec_validate_boot_trigger("", 0U, 4096U, 1U, 0), -22, "reject empty");
        CHECK_INT(sp16_kexec_validate_boot_trigger("1\\r\\n", 3U, 4096U, 1U, 0), -22, "reject CRLF");
        CHECK_INT(sp16_kexec_validate_boot_trigger(NULL, 1U, 4096U, 1U, 0), -22, "reject NULL");

        CHECK_INT(sp16_kexec_validate_boot_trigger("1", 1U, 0U, 1U, 0), -2, "image_bytes==0 -> -ENOENT");
        CHECK_INT(sp16_kexec_validate_boot_trigger("1", 1U, 0U, 4U, 0), -2, "image_bytes==0 beats cpus");
        CHECK_INT(sp16_kexec_validate_boot_trigger("1", 1U, 4096U, 4U, 0), -16, "online_cpus==4 -> -EBUSY");
        CHECK_INT(sp16_kexec_validate_boot_trigger("BOOT", 4U, 4096U, 0U, 0), -16, "online_cpus==0 -> -EBUSY");
        CHECK_INT(sp16_kexec_validate_boot_trigger("BOOT", 4U, 4096U, 1U, 1), -16, "busy==1 -> -EBUSY");
    }

    int main(void)
    {
        test_load_addr();
        test_zimage();
        test_dtb();
        test_initrd();
        test_cmdline();
        test_image_path();
        test_boot_trigger();

        if (g_failures > 0) {
            fprintf(stderr, "VALIDATOR_FAILED checks=%d failures=%d\\n", g_checks, g_failures);
            return 1;
        }
        printf("VALIDATOR_PASSED checks=%d\\n", g_checks);
        return 0;
    }
    """
)


TRAMPOLINE_ABI_HARNESS_C = textwrap.dedent(
    """\
    #include <stddef.h>
    #include <stdio.h>
    #include "kexec_trampoline_abi.h"

    int main(void)
    {
        if (sizeof(struct sp16_kexec_trampoline_args) != 32U) {
            fprintf(stderr, "sizeof(sp16_kexec_trampoline_args) = %lu\\n",
                    (unsigned long)sizeof(struct sp16_kexec_trampoline_args));
            return 1;
        }
        if (sizeof(struct sp16_kexec_chunk) != 12U) {
            fprintf(stderr, "sizeof(sp16_kexec_chunk) = %lu\\n",
                    (unsigned long)sizeof(struct sp16_kexec_chunk));
            return 1;
        }
        if (SP16_KEXEC_TRAMPOLINE_MAGIC != 0x53503136U) {
            fprintf(stderr, "magic mismatch: 0x%08x\\n", SP16_KEXEC_TRAMPOLINE_MAGIC);
            return 1;
        }
        if (TRAMP_ARGS_SIZE != 32 || TRAMP_CHUNK_SIZE != 12 ||
            SP16_KEXEC_TRAMPOLINE_MAX_BYTES != 4096U) {
            return 1;
        }
        if (offsetof(struct sp16_kexec_trampoline_args, magic) != TRAMP_OFF_MAGIC ||
            offsetof(struct sp16_kexec_trampoline_args, entry_phys) != TRAMP_OFF_ENTRY_PHYS ||
            offsetof(struct sp16_kexec_trampoline_args, r0_val) != TRAMP_OFF_R0_VAL ||
            offsetof(struct sp16_kexec_trampoline_args, r1_val) != TRAMP_OFF_R1_VAL ||
            offsetof(struct sp16_kexec_trampoline_args, r2_val) != TRAMP_OFF_R2_VAL ||
            offsetof(struct sp16_kexec_trampoline_args, chunk_count) != TRAMP_OFF_CHUNK_CNT ||
            offsetof(struct sp16_kexec_trampoline_args, chunks_phys) != TRAMP_OFF_CHUNKS_PA ||
            offsetof(struct sp16_kexec_trampoline_args, fb_smem_start) != TRAMP_OFF_FB_SMEM ||
            offsetof(struct sp16_kexec_chunk, phys_src) != TRAMP_CHUNK_SRC ||
            offsetof(struct sp16_kexec_chunk, phys_dst) != TRAMP_CHUNK_DST ||
            offsetof(struct sp16_kexec_chunk, word_count) != TRAMP_CHUNK_WORDS) {
            fprintf(stderr, "offsetof mismatch in trampoline ABI structs\\n");
            return 1;
        }
        printf("TRAMPOLINE_ABI_PASSED\\n");
        return 0;
    }
    """
)


class TestWave2ValidatorCompiledC(unittest.TestCase):
    """Compile and execute C99 boundary/fuzz harness against loader/kexec_validate.c."""

    def test_kexec_validate_compiles_cleanly_c99_and_passes_all_boundaries(self) -> None:
        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            harness_c = sandbox / "harness.c"
            harness_c.write_text(VALIDATOR_HARNESS_C, encoding="utf-8", newline="\n")
            binary_path = sandbox / "validator_harness"

            before_loader = snapshot_tree(LOADER_DIR)
            compile_proc = POSIX.run(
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
                    POSIX.to_posix(binary_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(
                compile_proc.returncode,
                0,
                msg=f"gcc compile failed:\nSTDOUT:\n{compile_proc.stdout}\nSTDERR:\n{compile_proc.stderr}",
            )
            self.assertEqual(compile_proc.stderr.strip(), "", msg=compile_proc.stderr)

            run_proc = POSIX.run([POSIX.to_posix(binary_path)], cwd=sandbox)
            self.assertEqual(
                run_proc.returncode,
                0,
                msg=f"C harness failed:\nSTDOUT:\n{run_proc.stdout}\nSTDERR:\n{run_proc.stderr}",
            )
            self.assertIn("VALIDATOR_PASSED", run_proc.stdout)
            self.assertEqual(before_loader, snapshot_tree(LOADER_DIR))


class TestWave2LaunchKernelSandbox(unittest.TestCase):
    """Black-box POSIX sh sandbox tests for bootmenu-app/launch-kernel.sh."""

    def _create_sandbox(
        self,
        root: Path,
        *,
        create_ko: bool = True,
        create_img: bool = True,
        corrupt_sha: bool = False,
        uname_release: str = "3.0.101-2790-gc248ed7",
    ) -> dict[str, Path]:
        bin_dir = root / "bin"
        app_dir = root / "app"
        stick_dir = root / "stick"
        emmc_dir = root / "emmc"
        stage_dir = root / "stage"
        proc_dir = root / "proc"
        sys_cpu_dir = root / "sys_cpu"
        log_file = root / "shim_calls.log"
        console_file = root / "console.log"

        for d in (bin_dir, app_dir, stick_dir, emmc_dir, proc_dir, sys_cpu_dir):
            d.mkdir(parents=True, exist_ok=True)
        (proc_dir / "101" / "fd").mkdir(parents=True, exist_ok=True)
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
        img_bytes = b"\x00" * 0x24 + b"\x18\x28\x6f\x01" + b"\x00" * 64
        sums_lines: list[str] = []

        if create_ko:
            (app_dir / "kexec_ram.ko").write_bytes(ko_bytes)
            ko_sha = hashlib.sha256(ko_bytes).hexdigest()
            sums_lines.append(f"{ko_sha}  kexec_ram.ko")

        if create_img:
            (app_dir / "zImage-sp16-dtb").write_bytes(img_bytes)
            img_sha = hashlib.sha256(img_bytes).hexdigest()
            if corrupt_sha:
                img_sha = ("0" if img_sha[0] != "0" else "1") + img_sha[1:]
            sums_lines.append(f"{img_sha}  zImage-sp16-dtb")

        if sums_lines:
            (app_dir / "SHA256SUMS.txt").write_text(
                "\n".join(sums_lines) + "\n", encoding="utf-8", newline="\n"
            )

        shims = {
            "mount": textwrap.dedent(
                """\
                #!/bin/sh
                echo "mount $*" >> "$SHIM_LOG"
                case " $* " in
                    *" remount,ro "*)
                        if [ "${SHIM_FAIL_REMOUNT:-0}" = "1" ]; then
                            exit 1
                        fi
                        ;;
                    *" -t tmpfs "*)
                        if [ "${SHIM_FAIL_TMPFS:-0}" = "1" ]; then
                            exit 1
                        fi
                        ;;
                esac
                exit 0
                """
            ),
            "umount": textwrap.dedent(
                """\
                #!/bin/sh
                echo "umount $*" >> "$SHIM_LOG"
                if [ "${SHIM_FAIL_REMOUNT:-0}" = "1" ]; then
                    exit 1
                fi
                exit 0
                """
            ),
            "sync": textwrap.dedent(
                """\
                #!/bin/sh
                echo "sync" >> "$SHIM_LOG"
                exit 0
                """
            ),
            "killall": textwrap.dedent(
                """\
                #!/bin/sh
                echo "killall $*" >> "$SHIM_LOG"
                exit 0
                """
            ),
            "sleep": textwrap.dedent(
                """\
                #!/bin/sh
                echo "sleep $*" >> "$SHIM_LOG"
                exit 0
                """
            ),
            "insmod": textwrap.dedent(
                """\
                #!/bin/sh
                echo "insmod $*" >> "$SHIM_LOG"
                if [ "${SHIM_FAIL_INSMOD:-0}" = "1" ]; then
                    exit 1
                fi
                exit 0
                """
            ),
            "uname": textwrap.dedent(
                f"""\
                #!/bin/sh
                echo "uname $*" >> "$SHIM_LOG"
                if [ "${{1:-}}" = "-r" ]; then
                    printf '%s\\n' "${{SHIM_UNAME_R:-{uname_release}}}"
                    exit 0
                fi
                printf 'Linux\\n'
                exit 0
                """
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
            "log": log_file,
            "console": console_file,
        }

    def _run_launch(
        self,
        paths: dict[str, Path],
        *,
        unit: str = "sp16",
        uname_r: str = "3.0.101-2790-gc248ed7",
        fail_remount: str = "0",
        fail_insmod: str = "0",
        cmdline: str = "",
        args: list[str] | None = None,
    ) -> tuple[subprocess.CompletedProcess[str], list[str]]:
        base_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
        env_vars = {
            "PATH": f"{POSIX.to_posix(paths['bin'])}:{base_path}",
            "BOOTMENU_UNIT": unit,
            "BOOTMENU_APP_DIR": POSIX.to_posix(paths["app"]),
            "BOOTMENU_STICK": POSIX.to_posix(paths["stick"]),
            "SP16_STAGE_DIR": POSIX.to_posix(paths["stage"]),
            "SP16_EMMC_DIR": POSIX.to_posix(paths["emmc"]),
            "SP16_PROC_ROOT": POSIX.to_posix(paths["proc"]),
            "SP16_SYS_CPU_ROOT": POSIX.to_posix(paths["sys_cpu"]),
            "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
            "SP16_SKIP_UNAME_CHECK": "0",
            "SP16_UNAME_R": "",
            "SP16_CMDLINE": cmdline,
            "SHIM_LOG": POSIX.to_posix(paths["log"]),
            "SHIM_UNAME_R": uname_r,
            "SHIM_FAIL_REMOUNT": fail_remount,
            "SHIM_FAIL_INSMOD": fail_insmod,
        }
        proc = POSIX.run(
            ["sh", POSIX.to_posix(LAUNCH_SCRIPT), *(args or [])],
            env_vars=env_vars,
            cwd=paths["app"],
        )
        calls = [
            line.strip()
            for line in paths["log"].read_text(encoding="utf-8").splitlines()
            if line.strip()
        ]
        return proc, calls

    def test_unit_and_uname_guards_exit_1_with_zero_mutations(self) -> None:
        for bad_unit in ("djs1000", ""):
            with self.subTest(bootmenu_unit=bad_unit):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    before_app = snapshot_tree(paths["app"])
                    before_stick = snapshot_tree(paths["stick"])

                    proc, calls = self._run_launch(paths, unit=bad_unit)

                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertEqual(calls, [])
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))
                    self.assertEqual(before_stick, snapshot_tree(paths["stick"]))

        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])
            proc, calls = self._run_launch(paths, uname_r="6.12.0-generic")

            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertFalse(any(c.startswith(("mount ", "insmod ", "killall ")) for c in calls))
            self.assertFalse(paths["stage"].exists())
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_missing_payloads_and_corrupt_sha256_exit_2(self) -> None:
        scenarios = [
            ("missing_ko", {"create_ko": False, "create_img": True, "corrupt_sha": False}),
            ("missing_img", {"create_ko": True, "create_img": False, "corrupt_sha": False}),
            ("corrupt_sha", {"create_ko": True, "create_img": True, "corrupt_sha": True}),
        ]
        for label, opts in scenarios:
            with self.subTest(scenario=label):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir), **opts)
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(paths)

                    self.assertEqual(proc.returncode, 2, msg=proc.stdout + proc.stderr)
                    self.assertFalse(
                        any(c.startswith(("mount ", "insmod ", "killall ")) for c in calls)
                    )
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))
                    self.assertEqual(
                        [k for k in before_app if k.endswith(".tmp")],
                        [],
                    )

    def test_preflight_only_exits_0_without_killall_mount_or_insmod(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, args=["--preflight-only"])

            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("preflight OK", proc.stdout)
            self.assertFalse(any(c.startswith(("mount ", "killall ", "insmod ")) for c in calls))
            self.assertFalse(paths["stage"].exists())
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_remount_ro_failure_exits_3_and_never_calls_insmod(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, fail_remount="1")

            self.assertEqual(proc.returncode, 3, msg=proc.stdout + proc.stderr)
            self.assertFalse(any(c.startswith("insmod ") for c in calls))
            self.assertTrue(any("remount,ro" in c for c in calls))
            for cpu in (1, 2, 3):
                online_val = (paths["sys_cpu"] / f"cpu{cpu}" / "online").read_text(
                    encoding="utf-8"
                ).strip()
                self.assertEqual(online_val, "1")
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_insmod_failure_exits_4_and_preserves_app_payloads(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, fail_insmod="1")

            self.assertEqual(proc.returncode, 4, msg=proc.stdout + proc.stderr)
            self.assertTrue(any(c.startswith("insmod ") for c in calls))
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_happy_path_enforces_exact_order_and_preserves_sha256(self) -> None:
        for cmdline in ("", "console=ttymxc0"):
            with self.subTest(cmdline=cmdline):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(paths, cmdline=cmdline)

                    self.assertEqual(
                        proc.returncode,
                        0,
                        msg=f"rc={proc.returncode}\nCONSOLE:\n"
                        + paths["console"].read_text(encoding="utf-8"),
                    )

                    idx_tmpfs = next(
                        i for i, c in enumerate(calls) if c.startswith("mount -t tmpfs ")
                    )
                    idx_sync_after_cp = next(
                        i for i, c in enumerate(calls) if i > idx_tmpfs and c == "sync"
                    )
                    idx_term = next(
                        i for i, c in enumerate(calls) if c == "killall -TERM EP085_Main_R"
                    )
                    idx_sync_pre_ro = next(
                        i for i, c in enumerate(calls) if i > idx_term and c == "sync"
                    )
                    idx_ro_emmc = next(
                        i
                        for i, c in enumerate(calls)
                        if c == f"mount -o remount,ro {POSIX.to_posix(paths['emmc'])}"
                    )
                    idx_ro_stick = next(
                        i
                        for i, c in enumerate(calls)
                        if c == f"mount -o remount,ro {POSIX.to_posix(paths['stick'])}"
                    )
                    idx_insmod = next(
                        i for i, c in enumerate(calls) if c.startswith("insmod ")
                    )

                    self.assertLess(idx_tmpfs, idx_sync_after_cp)
                    self.assertLess(idx_sync_after_cp, idx_term)
                    self.assertLess(idx_term, idx_sync_pre_ro)
                    self.assertLess(idx_sync_pre_ro, idx_ro_emmc)
                    self.assertLess(idx_ro_emmc, idx_ro_stick)
                    self.assertLess(idx_ro_stick, idx_insmod)

                    stage_posix = POSIX.to_posix(paths["stage"])
                    insmod_call = calls[idx_insmod]
                    self.assertIn(f"{stage_posix}/kexec_ram.ko", insmod_call)
                    self.assertIn(f"image_path={stage_posix}/zImage-sp16-dtb", insmod_call)
                    if cmdline:
                        self.assertIn(f"cmdline={cmdline}", insmod_call)
                    else:
                        self.assertNotIn("cmdline=", insmod_call)

                    for cpu in (1, 2, 3):
                        online_val = (paths["sys_cpu"] / f"cpu{cpu}" / "online").read_text(
                            encoding="utf-8"
                        ).strip()
                        self.assertEqual(online_val, "0")

                    self.assertEqual(before_app, snapshot_tree(paths["app"]))
                    self.assertEqual(
                        (paths["stage"] / "kexec_ram.ko").read_bytes(),
                        (paths["app"] / "kexec_ram.ko").read_bytes(),
                    )
                    self.assertEqual(
                        (paths["stage"] / "zImage-sp16-dtb").read_bytes(),
                        (paths["app"] / "zImage-sp16-dtb").read_bytes(),
                    )


class TestWave2TrampolineAndModuleAbi(unittest.TestCase):
    """Compiled ABI checks for stub/kexec_trampoline_abi.h and out/kexec_ram.ko."""

    def test_trampoline_abi_struct_sizes_offsets_and_magic(self) -> None:
        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            abi_c = sandbox / "trampoline_abi_check.c"
            abi_c.write_text(TRAMPOLINE_ABI_HARNESS_C, encoding="utf-8", newline="\n")
            binary_path = sandbox / "trampoline_abi_check"

            compile_proc = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(STUB_DIR)}",
                    POSIX.to_posix(abi_c),
                    "-o",
                    POSIX.to_posix(binary_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(
                compile_proc.returncode,
                0,
                msg=compile_proc.stdout + compile_proc.stderr,
            )
            self.assertEqual(compile_proc.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(binary_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("TRAMPOLINE_ABI_PASSED", run_proc.stdout)

    def test_loader_and_stub_build_sources_present(self) -> None:
        required = (
            LOADER_DIR / "kexec_ram.c",
            LOADER_DIR / "Kbuild",
            STUB_DIR / "kexec_trampoline.S",
            STUB_DIR / "kexec_trampoline_abi.h",
        )
        for path in required:
            self.assertTrue(path.is_file(), f"Missing required loader/stub file: {path}")
            self.assertGreater(path.stat().st_size, 0, f"Empty file: {path}")

    def test_compiled_kexec_ram_ko_abi_when_present(self) -> None:
        ko_path = REPO_ROOT / "out" / "kexec_ram.ko"
        if ko_path.is_file():
            symvers_path = STOCK_KBUILD_DIR / "Module.symvers"
            before_ko_sha = hashlib.sha256(ko_path.read_bytes()).hexdigest()
            before_symvers_sha = hashlib.sha256(symvers_path.read_bytes()).hexdigest()

            proc = subprocess.run(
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

            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("ABI OK", proc.stdout)
            self.assertEqual(
                hashlib.sha256(ko_path.read_bytes()).hexdigest(),
                before_ko_sha,
            )
            self.assertEqual(
                hashlib.sha256(symvers_path.read_bytes()).hexdigest(),
                before_symvers_sha,
            )


if __name__ == "__main__":
    unittest.main()
