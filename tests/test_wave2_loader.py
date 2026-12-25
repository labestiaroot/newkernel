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
import re
import shlex
import shutil
import struct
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

        put_le32(small + 0x24, 0x016F2818U);
        put_le32(small + 0x28, 64U);
        put_le32(small + 0x2C, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, sizeof(small)), -22, "header_size==0");
        /* RT-03: appended FDT validation */
        memset(small, 0, sizeof(small));
        put_le32(small + 0x24, 0x016F2818U);
        put_le32(small + 0x28, 0U);
        put_le32(small + 0x2C, 64U);
        put_be32(small + 64U, 0xD00DFEEDU);
        put_be32(small + 68U, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 128U), 0, "valid appended FDT");
        CHECK_INT(sp16_kexec_validate_zimage(small, 84U), -22, "truncated appended FDT < 40B");
        CHECK_INT(sp16_kexec_validate_zimage(small, 112U), -22, "truncated appended FDT totalsize > tail");
        put_be32(small + 68U, 32U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 112U), -22, "invalid appended FDT totalsize < 40");

        memset(small, 0, sizeof(small));
        put_le32(small + 0x24, 0x016F2818U);
        put_le32(small + 0x28, 0U);
        put_le32(small + 0x2C, 64U);
        put_be32(small + 64U, 0xDEADBEEFU);
        put_be32(small + 68U, 64U);
        CHECK_INT(sp16_kexec_validate_zimage(small, 128U), -22, "corrupt trailing FDT magic");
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

        /* valid v17 header helper values */
        memset(buf, 0, sizeof(buf));
        put_be32(buf, 0xD00DFEEDU);
        put_be32(buf + 4, 40U);
        put_be32(buf + 8, 40U);
        put_be32(buf + 12, 40U);
        put_be32(buf + 16, 40U);
        put_be32(buf + 20, 17U);
        put_be32(buf + 24, 16U);
        put_be32(buf + 32, 0U);
        put_be32(buf + 36, 0U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 40U), 0, "valid 40B dtb");

        put_be32(buf + 4, 256U);
        put_be32(buf + 8, 56U);
        put_be32(buf + 12, 72U);
        put_be32(buf + 16, 40U);
        put_be32(buf + 20, 17U);
        put_be32(buf + 24, 16U);
        put_be32(buf + 32, 4U);
        put_be32(buf + 36, 16U);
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

        /* corrupt header offset rejection */
        put_be32(buf, 0xD00DFEEDU);
        put_be32(buf + 4, 256U);
        put_be32(buf + 8, 56U);
        put_be32(buf + 12, 72U);
        put_be32(buf + 16, 36U); /* off_mem_rsvmap < 40 */
        put_be32(buf + 20, 17U);
        put_be32(buf + 24, 16U);
        put_be32(buf + 32, 4U);
        put_be32(buf + 36, 16U);
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt off_mem_rsvmap < 40");

        put_be32(buf + 16, 40U);
        put_be32(buf + 8, 57U); /* misaligned off_dt_struct */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt off_dt_struct misaligned");

        put_be32(buf + 8, 56U);
        put_be32(buf + 12, 257U); /* off_dt_strings > totalsize */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt off_dt_strings > totalsize");

        put_be32(buf + 12, 72U);
        put_be32(buf + 36, 253U); /* size_dt_struct > remaining */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt size_dt_struct overflow");

        put_be32(buf + 36, 16U);
        put_be32(buf + 32, 253U); /* size_dt_strings > remaining */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt size_dt_strings overflow");

        put_be32(buf + 32, 4U);
        put_be32(buf + 20, 16U); /* version < 17 */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt version < 17");

        put_be32(buf + 20, 17U);
        put_be32(buf + 24, 18U); /* last_comp_version > version */
        CHECK_INT(sp16_kexec_validate_dtb(buf, 256U), -22, "corrupt last_comp > version");

        max_dtb = (uint8_t *)calloc(1U, 2097152U);
        CHECK_TRUE(max_dtb != NULL, "calloc 2MiB");
        if (max_dtb != NULL) {
            memset(max_dtb, 0, 2097152U);
            put_be32(max_dtb, 0xD00DFEEDU);
            put_be32(max_dtb + 4, 2097152U);
            put_be32(max_dtb + 8, 40U);
            put_be32(max_dtb + 12, 40U);
            put_be32(max_dtb + 16, 40U);
            put_be32(max_dtb + 20, 17U);
            put_be32(max_dtb + 24, 16U);
            put_be32(max_dtb + 32, 0U);
            put_be32(max_dtb + 36, 0U);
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
        CHECK_INT(sp16_kexec_validate_image_path("/dev/gpiodrv"), -22, "forbidden gpiodrv");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/watchdog"), -22, "forbidden watchdog");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/mem"), -22, "forbidden mem");
        CHECK_INT(sp16_kexec_validate_image_path("/dev/ttymxc1"), -22, "forbidden ttymxc1");
        CHECK_INT(sp16_kexec_validate_image_path("/sys/class/backlight/backlight"), -22, "forbidden backlight node");
        CHECK_INT(sp16_kexec_validate_image_path("/sys/class/backlight/backlight/brightness"), -22, "forbidden backlight");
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

    static void test_fdt_patch(void)
    {
        uint8_t buf[4096];
        uint8_t small[76];
        size_t len;
        size_t i;
        int found;
        int rc;

        memset(buf, 0, sizeof(buf));
        put_be32(buf, 0xD00DFEEDU);
        put_be32(buf + 4, 76U);
        put_be32(buf + 8, 56U);
        put_be32(buf + 12, 72U);
        put_be32(buf + 16, 40U);
        put_be32(buf + 20, 17U);
        put_be32(buf + 24, 16U);
        put_be32(buf + 28, 0U);
        put_be32(buf + 32, 4U);
        put_be32(buf + 36, 16U);
        put_be32(buf + 56, 0x00000001U);
        put_be32(buf + 64, 0x00000002U);
        put_be32(buf + 68, 0x00000009U);
        buf[72] = 0U;
        len = 76U;

        rc = sp16_fdt_patch_chosen(buf, sizeof(buf), &len,
                                   "console=ttymxc0", 0x19000000U,
                                   0x19800000U);
        CHECK_INT(rc, 0, "fdt patch chosen insert");
        CHECK_INT(sp16_kexec_validate_dtb(buf, len), 0, "patched dtb valid");

        found = 0;
        for (i = 0U; i + 15U <= len; i++) {
            if (memcmp(buf + i, "console=ttymxc0", 15U) == 0) {
                found = 1;
                break;
            }
        }
        CHECK_TRUE(found, "bootargs inserted");

        rc = sp16_fdt_patch_chosen(buf, sizeof(buf), &len,
                                   "console=ttymxc0,115200",
                                   0x19001000U, 0x19801000U);
        CHECK_INT(rc, 0, "fdt patch chosen upsert");
        CHECK_INT(sp16_kexec_validate_dtb(buf, len), 0, "upsert dtb valid");

        found = 0;
        for (i = 0U; i + 21U <= len; i++) {
            if (memcmp(buf + i, "console=ttymxc0,115200", 21U) == 0) {
                found = 1;
                break;
            }
        }
        CHECK_TRUE(found, "bootargs upserted");

        /* initrd-start value (big-endian) presence */
        {
            uint8_t needle[4];
            needle[0] = 0x19U;
            needle[1] = 0x00U;
            needle[2] = 0x10U;
            needle[3] = 0x00U;
            found = 0;
            for (i = 0U; i + 4U <= len; i++) {
                if (memcmp(buf + i, needle, 4U) == 0) {
                    found = 1;
                    break;
                }
            }
            CHECK_TRUE(found, "initrd-start value present");
        }

        /* undersized buffer -> -ENOSPC */
        memset(small, 0, sizeof(small));
        put_be32(small, 0xD00DFEEDU);
        put_be32(small + 4, 76U);
        put_be32(small + 8, 56U);
        put_be32(small + 12, 72U);
        put_be32(small + 16, 40U);
        put_be32(small + 20, 17U);
        put_be32(small + 24, 16U);
        put_be32(small + 28, 0U);
        put_be32(small + 32, 4U);
        put_be32(small + 36, 16U);
        put_be32(small + 56, 0x00000001U);
        put_be32(small + 64, 0x00000002U);
        put_be32(small + 68, 0x00000009U);
        small[72] = 0U;
        len = 76U;
        rc = sp16_fdt_patch_chosen(small, 76U, &len,
                                   "console=ttymxc0", 0U, 0U);
        CHECK_INT(rc, -28, "fdt patch chosen -ENOSPC");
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
        test_fdt_patch();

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


# Kernel headers that let loader/kexec_ram.c build as a host program.
LOADER_MOCK_HEADERS = {
    "linux/clk.h": (
        "#ifndef _MOCK_CLK_H\n#define _MOCK_CLK_H\n"
        "struct device;\nstruct clk { int id; };\n"
        "struct clk *clk_get(struct device *dev, const char *id);\n"
        "int clk_get_usecount(struct clk *clk);\nint clk_enable(struct clk *clk);\n"
        "void clk_disable(struct clk *clk);\nvoid clk_put(struct clk *clk);\n#endif\n"
    ),
    "linux/delay.h": "#ifndef _MOCK_DELAY_H\n#define _MOCK_DELAY_H\n"
                     "void msleep(unsigned int ms);\nvoid udelay(unsigned long us);\n#endif\n",
    # IS_ERR and PTR_ERR come with linux/fs.h below.
    "linux/err.h": "#ifndef _MOCK_ERR_H\n#define _MOCK_ERR_H\n#endif\n",
    "linux/mtd/mtd.h": (
        "#ifndef _MOCK_MTD_H\n#define _MOCK_MTD_H\n"
        "#define MTD_NORFLASH 3\n#define MTD_NANDFLASH 4\n"
        "struct mtd_info { int type; int (*suspend)(struct mtd_info *); void (*resume)(struct mtd_info *); };\n"
        "struct mtd_info *get_mtd_device(struct mtd_info *mtd, int num);\n"
        "void put_mtd_device(struct mtd_info *mtd);\n#endif\n"
    ),
    "linux/init.h": "#ifndef _MOCK_INIT_H\n#define _MOCK_INIT_H\n#define __init\n#define __exit\n#endif\n",
    "linux/module.h": (
        "#ifndef _MOCK_MODULE_H\n#define _MOCK_MODULE_H\n"
        "#define THIS_MODULE NULL\n"
        "#define MODULE_LICENSE(x)\n#define MODULE_AUTHOR(x)\n#define MODULE_DESCRIPTION(x)\n"
        "#define module_init(x)\n#define module_exit(x)\n#endif\n"
    ),
    "linux/moduleparam.h": "#ifndef _MOCK_MODPARAM_H\n#define _MOCK_MODPARAM_H\n#define module_param(a,b,c)\n#define MODULE_PARM_DESC(a,b)\n#endif\n",
    "linux/kernel.h": (
        "#ifndef _MOCK_KERNEL_H\n#define _MOCK_KERNEL_H\n"
        "#include <stddef.h>\n#include <stdint.h>\n#include <stdio.h>\n"
        "typedef uint8_t u8;\ntypedef uint16_t u16;\ntypedef uint32_t u32;\n"
        "typedef long long loff_t;\ntypedef long ssize_t;\n"
        "#define __user\n#define __iomem\n"
        "#define KERN_INFO \"\"\n#define KERN_WARNING \"\"\n#define KERN_ERR \"\"\n"
        "#define printk printf\n"
        "static inline int scnprintf(char *b, size_t s, const char *f, ...) { (void)b; (void)s; (void)f; return 0; }\n"
        "#endif\n"
    ),
    "linux/errno.h": (
        "#ifndef _MOCK_LINUX_ERRNO_H\n#define _MOCK_LINUX_ERRNO_H\n"
        "#ifndef ENOENT\n#define ENOENT 2\n#endif\n"
        "#ifndef EIO\n#define EIO 5\n#endif\n"
        "#ifndef ENOMEM\n#define ENOMEM 12\n#endif\n"
        "#ifndef ENODEV\n#define ENODEV 19\n#endif\n"
        "#ifndef EFAULT\n#define EFAULT 14\n#endif\n"
        "#ifndef ESRCH\n#define ESRCH 3\n#endif\n"
        "#ifndef EBUSY\n#define EBUSY 16\n#endif\n"
        "#ifndef EINVAL\n#define EINVAL 22\n#endif\n"
        "#ifndef ERESTARTSYS\n#define ERESTARTSYS 512\n#endif\n"
        "#endif\n"
    ),
    "linux/string.h": "#include <string.h>\n",
    "linux/list.h": (
        "#ifndef _MOCK_LIST_H\n#define _MOCK_LIST_H\n"
        "struct list_head { struct list_head *next, *prev; };\n"
        "static inline void INIT_LIST_HEAD(struct list_head *l) { l->next = l; l->prev = l; }\n"
        "static inline void list_add(struct list_head *n, struct list_head *h) { (void)n; (void)h; }\n"
        "static inline void list_del(struct list_head *e) { (void)e; }\n"
        "#define list_for_each_entry_safe(p, n, head, mem) for ((p) = NULL, (n) = NULL; (p) != NULL; (void)(head), (void)(n))\n"
        "#endif\n"
    ),
    "linux/mutex.h": (
        "#ifndef _MOCK_MUTEX_H\n#define _MOCK_MUTEX_H\n"
        "struct mutex { int v; };\n"
        "static inline void mutex_init(struct mutex *m) { m->v = 0; }\n"
        "static inline void mutex_lock(struct mutex *m) { (void)m; }\n"
        "static inline void mutex_unlock(struct mutex *m) { (void)m; }\n"
        "static inline int mutex_trylock(struct mutex *m) { (void)m; return 1; }\n"
        "static inline int mutex_lock_interruptible(struct mutex *m) { (void)m; return 0; }\n"
        "#endif\n"
    ),
    "linux/mm.h": (
        "#ifndef _MOCK_MM_H\n#define _MOCK_MM_H\n"
        "#include <linux/list.h>\n#include <stdint.h>\n"
        "#define PAGE_SIZE 4096U\n"
        "#define PAGE_ALIGN(x) (((x) + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U))\n"
        "#define MAX_ORDER 11U\n"
        "#define GFP_KERNEL 0U\n#define __GFP_ZERO 1U\n"
        "unsigned long mock_get_free_pages(unsigned int g, unsigned int o);\n"
        "void mock_free_pages(unsigned long va, unsigned int o);\n"
        "#define __get_free_pages(g, o) mock_get_free_pages((g), (o))\n"
        "#define free_pages(v, o) mock_free_pages((v), (o))\n"
        "static inline unsigned int get_order(size_t s) {\n"
        "    unsigned int o = 0U;\n"
        "    size_t sz = PAGE_SIZE;\n"
        "    while (sz < s && o < 10U) { sz <<= 1; o++; }\n"
        "    return o;\n"
        "}\n"
        "#endif\n"
    ),
    "linux/gfp.h": "#include <linux/mm.h>\n",
    "linux/slab.h": (
        "#ifndef _MOCK_SLAB_H\n#define _MOCK_SLAB_H\n"
        "#include <stdlib.h>\n"
        "static inline void *kmalloc(size_t s, unsigned int g) { (void)g; return malloc(s); }\n"
        "static inline void *kzalloc(size_t s, unsigned int g) { (void)g; return calloc(1U, s); }\n"
        "static inline void kfree(const void *p) { free((void *)p); }\n"
        "#endif\n"
    ),
    "linux/vmalloc.h": (
        "#ifndef _MOCK_VMALLOC_H\n#define _MOCK_VMALLOC_H\n"
        "#include <stdlib.h>\n"
        "static inline void *vmalloc(size_t s) { return malloc(s); }\n"
        "static inline void vfree(const void *p) { free((void *)p); }\n"
        "#endif\n"
    ),
    "linux/magic.h": "#ifndef _MOCK_MAGIC_H\n#define _MOCK_MAGIC_H\n#define TMPFS_MAGIC 0x01021994UL\n#endif\n",
    "linux/mount.h": (
        "#ifndef _MOCK_MOUNT_H\n#define _MOCK_MOUNT_H\n"
        "struct super_block { unsigned long s_magic; };\n"
        "struct vfsmount { struct super_block *mnt_sb; };\n"
        "#endif\n"
    ),
    "linux/fs.h": (
        "#ifndef _MOCK_FS_H\n#define _MOCK_FS_H\n"
        "#include <linux/kernel.h>\n#include <linux/mount.h>\n"
        "struct inode { unsigned int i_mode; };\n"
        "struct dentry { struct inode *d_inode; };\n"
        "struct path { struct dentry *dentry; struct vfsmount *mnt; };\n"
        "struct file { struct path f_path; void *private_data; };\n"
        "struct file_operations {\n"
        "    void *owner;\n"
        "    int (*open)(struct inode *, struct file *);\n"
        "    ssize_t (*read)(struct file *, char __user *, size_t, loff_t *);\n"
        "    ssize_t (*write)(struct file *, const char __user *, size_t, loff_t *);\n"
        "    int (*release)(struct inode *, struct file *);\n"
        "    int llseek;\n"
        "};\n"
        "#define O_RDONLY 0\n#define O_NOFOLLOW 0\n#define no_llseek 0\n#define default_llseek 1\n"
        "#define S_ISREG(m) (((m) & 1U) != 0U)\n#define S_ISLNK(m) (0)\n"
        "#define IS_ERR(p) ((p) == NULL)\n#define PTR_ERR(p) (-2)\n"
        "static inline struct file *filp_open(const char *p, int f, int m) { (void)p; (void)f; (void)m; return NULL; }\n"
        "static inline int filp_close(struct file *f, void *id) { (void)f; (void)id; return 0; }\n"
        "static inline loff_t i_size_read(const struct inode *i) { (void)i; return 0; }\n"
        "static inline ssize_t vfs_read(struct file *f, char *b, size_t c, loff_t *p) { (void)f; (void)b; (void)c; (void)p; return 0; }\n"
        "static inline ssize_t simple_read_from_buffer(void *t, size_t c, loff_t *p, const void *f, size_t a) { (void)t; (void)c; (void)p; (void)f; (void)a; return 0; }\n"
        "#endif\n"
    ),
    "linux/proc_fs.h": (
        "#ifndef _MOCK_PROC_FS_H\n#define _MOCK_PROC_FS_H\n"
        "#include <linux/fs.h>\n"
        "struct proc_dir_entry { void *data; };\n"
        "extern struct proc_dir_entry g_mock_proc_entry;\n"
        "static inline struct proc_dir_entry *PDE(const struct inode *i) { (void)i; return NULL; }\n"
        "static inline struct proc_dir_entry *proc_mkdir(const char *n, struct proc_dir_entry *p) { (void)n; (void)p; return &g_mock_proc_entry; }\n"
        "static inline struct proc_dir_entry *proc_create_data(const char *n, int m, struct proc_dir_entry *p, const struct file_operations *f, void *d) { (void)n; (void)m; (void)p; (void)f; (void)d; return &g_mock_proc_entry; }\n"
        "static inline void remove_proc_entry(const char *n, struct proc_dir_entry *p) { (void)n; (void)p; }\n"
        "#endif\n"
    ),
    "linux/cpumask.h": "#ifndef _MOCK_CPUMASK_H\n#define _MOCK_CPUMASK_H\nstatic inline unsigned int num_online_cpus(void) { return 1U; }\n#endif\n",
    # Each harness supplies the process list the loader walks.
    "linux/sched.h": (
        "#ifndef _MOCK_SCHED_H\n#define _MOCK_SCHED_H\n"
        "#include <stddef.h>\n#define TASK_INTERRUPTIBLE 1\n"
        "struct task_struct { char comm[16]; volatile long state; };\n"
        "void rcu_read_lock(void);\nvoid rcu_read_unlock(void);\n"
        "struct task_struct *sp16_test_next_task(struct task_struct *prev);\n"
        "#define for_each_process(p) for ((p) = sp16_test_next_task(NULL); (p) != NULL; "
        "(p) = sp16_test_next_task(p))\n"
        "#endif\n"
    ),
    "linux/kallsyms.h": "#ifndef _MOCK_KALLSYMS_H\n#define _MOCK_KALLSYMS_H\nunsigned long kallsyms_lookup_name(const char *n);\n#endif\n",
    "linux/uaccess.h": (
        "#ifndef _MOCK_UACCESS_H\n#define _MOCK_UACCESS_H\n"
        "typedef int mm_segment_t;\n#define KERNEL_DS 0\n"
        "static inline mm_segment_t get_fs(void) { return 0; }\n"
        "static inline void set_fs(mm_segment_t s) { (void)s; }\n"
        "static inline unsigned long copy_from_user(void *t, const void *f, unsigned long n) { (void)t; (void)f; (void)n; return 0UL; }\n"
        "#endif\n"
    ),
    "linux/fb.h": (
        "#ifndef _MOCK_FB_H\n#define _MOCK_FB_H\n"
        "#include <linux/kernel.h>\n"
        "struct fb_var_screeninfo { u32 xres; u32 yres; u32 bits_per_pixel; u32 xoffset; u32 yoffset; };\n"
        "struct fb_fix_screeninfo { unsigned long smem_start; u32 smem_len; u32 line_length; };\n"
        "struct fb_info { struct fb_var_screeninfo var; struct fb_fix_screeninfo fix; void *screen_base; };\n"
        "extern int num_registered_fb;\nextern struct fb_info *registered_fb[1];\n"
        "static int fb_lock_ok = 1;\n"
        "static inline int lock_fb_info(struct fb_info *i) { (void)i; return fb_lock_ok; }\n"
        "static inline void unlock_fb_info(struct fb_info *i) { (void)i; }\n"
        "static inline int fb_pan_display(struct fb_info *i, struct fb_var_screeninfo *v) { (void)i; (void)v; return 0; }\n"
        "#endif\n"
    ),
    "asm/page.h": "#ifndef _MOCK_ASM_PAGE_H\n#define _MOCK_ASM_PAGE_H\n#define PAGE_OFFSET 0x80000000UL\n#endif\n",
    "asm/io.h": (
        "#ifndef _MOCK_ASM_IO_H\n#define _MOCK_ASM_IO_H\n"
        "#include <linux/kernel.h>\n"
        "void *mock_ioremap(unsigned long p, size_t s);\n"
        "void mock_iounmap(void *p);\n"
        "u32 mock_readl(const volatile void *p);\n"
        "void mock_writel(u32 v, volatile void *p);\n"
        "#define ioremap(p, s) mock_ioremap((p), (s))\n"
        "#define iounmap(p) mock_iounmap((p))\n"
        "#define readl(p) mock_readl((p))\n"
        "#define writel(v, p) mock_writel((v), (p))\n"
        "static inline u16 readw(const volatile void *p) { return *(const volatile u16 *)p; }\n"
        "static unsigned int mock_mmio_writes;\n"
        "static inline void writew(u16 v, volatile void *p) { (void)v; (void)p; mock_mmio_writes++; }\n"
        "static inline void wmb(void) {}\n"
        "#endif\n"
    ),
    "asm/cacheflush.h": (
        "#ifndef _MOCK_CACHEFLUSH_H\n#define _MOCK_CACHEFLUSH_H\n"
        "static inline void flush_icache_range(unsigned long s, unsigned long e) { (void)s; (void)e; }\n"
        "#endif\n"
    ),
    "asm/outercache.h": (
        "#ifndef _MOCK_OUTERCACHE_H\n#define _MOCK_OUTERCACHE_H\n"
        "void sp16_test_record(const char *ev);\n"
        "#define outer_flush_all() sp16_test_record(\"outer_flush\")\n"
        "#define outer_disable() sp16_test_record(\"outer_disable\")\n"
        "#endif\n"
    ),
    "asm/system.h": (
        "#ifndef _MOCK_ASM_SYSTEM_H\n#define _MOCK_ASM_SYSTEM_H\n"
        "void sp16_test_record(const char *ev);\n"
        "void sp16_test_on_isb(void);\n"
        "void sp16_test_on_cpu_relax(void);\n"
        "void local_irq_save_mock(void);\nvoid local_irq_restore_mock(void);\n"
        "#define local_irq_save(f) do { (f) = 0UL; local_irq_save_mock(); } while (0)\n"
        "#define local_irq_restore(f) do { (void)(f); local_irq_restore_mock(); } while (0)\n"
        "#define local_irq_disable() sp16_test_record(\"irq_off\")\n"
        "#define local_fiq_disable() sp16_test_record(\"fiq_off\")\n"
        "#define dsb() sp16_test_record(\"dsb\")\n"
        "#define isb() do { sp16_test_record(\"isb\"); sp16_test_on_isb(); } while (0)\n"
        "#define cpu_relax() sp16_test_on_cpu_relax()\n"
        "#endif\n"
    ),
}

# Eight zero bytes stand in for the assembled trampoline.
MOCK_TRAMP_S = textwrap.dedent(
    """\
    .section .rodata
    .globl sp16_kexec_trampoline_start
    .globl sp16_kexec_trampoline_end
    sp16_kexec_trampoline_start:
        .byte 0, 0, 0, 0, 0, 0, 0, 0
        .byte 0, 0, 0, 0, 0, 0, 0, 0
    sp16_kexec_trampoline_end:
    .section .note.GNU-stack,"",%progbits
    """
)

ZIMAGE_HEADER_C = """\
/*
 * A 4096 byte fake zImage header with the endian and ext words and
 * a size table at 0x100. The unpacked Image size lives at 0x200.
 */
#define ZH_TABLE_OFF 0x100U
#define ZH_PIGGY_OFF 0x200U

static void make_zimage_header(uint8_t *buf, uint32_t kernel_bytes,
                               uint32_t bss, uint32_t text_offset)
{
    memset(buf, 0, 4096U);
    put_le32(buf + 0x24U, SP16_ZIMAGE_MAGIC);
    put_le32(buf + 0x28U, 0U);
    put_le32(buf + 0x2CU, 4096U);
    put_le32(buf + SP16_ZIMAGE_ENDIAN_OFF, SP16_ZIMAGE_ENDIAN_LE);
    put_le32(buf + SP16_ZIMAGE_EXT_OFF, SP16_ZIMAGE_EXT_MAGIC);
    put_le32(buf + SP16_ZIMAGE_TABLE_OFF, ZH_TABLE_OFF);
    put_le32(buf + ZH_TABLE_OFF + 0U, 6U);
    put_le32(buf + ZH_TABLE_OFF + 4U, SP16_ZIMAGE_KRNL_SIZE);
    put_le32(buf + ZH_TABLE_OFF + 8U, ZH_PIGGY_OFF);
    put_le32(buf + ZH_TABLE_OFF + 12U, bss);
    put_le32(buf + ZH_TABLE_OFF + 16U, text_offset);
    put_le32(buf + ZH_TABLE_OFF + 20U, 0x10000U);
    put_le32(buf + ZH_PIGGY_OFF, kernel_bytes);
}
"""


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


LAYOUT_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>

    #include "kexec_validate.h"

    static int g_failures = 0;

    #define EXPECT(call, want) expect_rc((call), (want), #call, __LINE__)

    static void expect_rc(int got, int want, const char *label, int line)
    {
        if (got != want) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n", line, label, got, want);
            g_failures++;
        }
    }

    static void put_le32(uint8_t *p, uint32_t v)
    {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
        p[2] = (uint8_t)(v >> 16);
        p[3] = (uint8_t)(v >> 24);
    }

    static void make_hdr(uint8_t *hdr, uint32_t table_off)
    {
        memset(hdr, 0, 64U);
        put_le32(hdr + SP16_ZIMAGE_ENDIAN_OFF, SP16_ZIMAGE_ENDIAN_LE);
        put_le32(hdr + SP16_ZIMAGE_EXT_OFF, SP16_ZIMAGE_EXT_MAGIC);
        put_le32(hdr + SP16_ZIMAGE_TABLE_OFF, table_off);
    }

    static void make_table(uint8_t *t, uint32_t count, uint32_t tag, uint32_t piggy,
                           uint32_t bss, uint32_t text)
    {
        put_le32(t, count);
        put_le32(t + 4, tag);
        put_le32(t + 8, piggy);
        put_le32(t + 12, bss);
        put_le32(t + 16, text);
        put_le32(t + 20, 0x10000U);
    }

    static void test_table_offset(void)
    {
        uint8_t hdr[64];
        uint32_t off = 0xAAAAAAAAU;

        make_hdr(hdr, 0x100U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), 0);
        if (off != 0x100U) {
            fprintf(stderr, "FAIL table offset value %u\\n", off);
            g_failures++;
        }
        EXPECT(sp16_kexec_zimage_table_offset(NULL, 64U, 4096U, &off), -EINVAL);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, 64U, 4096U, NULL), -EINVAL);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, 0x3CU, 4096U, &off), 0);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, 0x3BU, 4096U, &off), -EINVAL);

        make_hdr(hdr, 0x100U);
        put_le32(hdr + SP16_ZIMAGE_ENDIAN_OFF, 0U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        put_le32(hdr + SP16_ZIMAGE_ENDIAN_OFF, 0x01020304U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);

        make_hdr(hdr, 0x100U);
        put_le32(hdr + SP16_ZIMAGE_EXT_OFF, 0U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);

        make_hdr(hdr, 0x3CU);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), 0);
        make_hdr(hdr, 0x38U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 0U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 0x101U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 0x102U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 4096U - 24U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), 0);
        make_hdr(hdr, 4096U - 20U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 4096U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 0xFFFFFFFCU);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 4096U, &off), -EINVAL);
        make_hdr(hdr, 0xFFFFFFFCU);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 0xFFFFFFFFU, &off), -EINVAL);
        make_hdr(hdr, 0x100U);
        EXPECT(sp16_kexec_zimage_table_offset(hdr, sizeof(hdr), 16U, &off), -EINVAL);
    }

    static void test_parse_table(void)
    {
        uint8_t t[24];
        struct sp16_zimage_sizes z;

        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0x100000U, 0x8000U);
        memset(&z, 0, sizeof(z));
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), 0);
        if (z.piggy_size_off != 0x200U || z.bss_bytes != 0x100000U || z.text_offset != 0x8000U) {
            fprintf(stderr, "FAIL parsed values\\n");
            g_failures++;
        }
        EXPECT(sp16_kexec_parse_zimage_table(NULL, 24U, 4096U, &z), -EINVAL);
        EXPECT(sp16_kexec_parse_zimage_table(t, 24U, 4096U, NULL), -EINVAL);
        EXPECT(sp16_kexec_parse_zimage_table(t, 23U, 4096U, &z), -EINVAL);
        EXPECT(sp16_kexec_parse_zimage_table(t, 0U, 4096U, &z), -EINVAL);

        make_table(t, 5U, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 0U, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 0xFFFFFFFFU, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 7U, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 0x10U, 0U, 0x8000U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 0x200U, 0U, 0x8000U);
        put_le32(t + 20, 0xFFFFU);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        put_le32(t + 20, 0x10001U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE ^ 1U, 0x200U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);

        /* The size word may be unaligned, but all four bytes must be inside */
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 4093U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4097U, &z), 0);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 4092U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), 0);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 4096U, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 0xFFFFFFFFU, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 4096U, &z), -EINVAL);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 0xFFFFFFFFU, &z), -EINVAL);
        make_table(t, 6U, SP16_ZIMAGE_KRNL_SIZE, 0xFFFFFFFBU, 0U, 0U);
        EXPECT(sp16_kexec_parse_zimage_table(t, sizeof(t), 0xFFFFFFFFU, &z), 0);
    }

    #define PAD 0x00400000U
    #define KSTART 0x10008000U

    static struct sp16_kexec_layout base_layout(void)
    {
        struct sp16_kexec_layout l;

        memset(&l, 0, sizeof(l));
        l.load_addr = 0x12000000U;
        l.image_bytes = 0x1000U;
        l.next_dst = l.load_addr + 0x1000U + PAD;
        l.copy_bytes = 0x1000U + PAD + 0x2000U;
        l.kernel_image_bytes = 0x00800000U;
        l.kernel_bss_bytes = 0x00100000U;
        l.text_offset = 0x8000U;
        return l;
    }

    static void test_layout_basic(void)
    {
        struct sp16_kexec_layout l = base_layout();

        EXPECT(sp16_kexec_validate_layout(&l), 0);
        EXPECT(sp16_kexec_validate_layout(NULL), -EINVAL);

        l = base_layout();
        l.image_bytes = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l = base_layout();
        l.copy_bytes = l.image_bytes - 1U;
        l.next_dst = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* No following payload. The caller reserves the decompressor scratch area. */
        l = base_layout();
        l.next_dst = 0U;
        l.copy_bytes = l.image_bytes;
        EXPECT(sp16_kexec_validate_layout(&l), 0);

        /* The copy limit is 64 MiB inclusive */
        l = base_layout();
        l.next_dst = 0U;
        l.copy_bytes = SP16_STAGING_MAX_BYTES;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.copy_bytes = SP16_STAGING_MAX_BYTES + 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.copy_bytes = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
    }

    static void test_layout_next_dst(void)
    {
        struct sp16_kexec_layout l = base_layout();
        uint32_t image_end = l.load_addr + l.image_bytes;

        l.next_dst = image_end + PAD;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.next_dst = image_end + PAD - 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = image_end + 0x1000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = image_end;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = image_end - 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = l.load_addr;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = l.load_addr - 0x1000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* The next payload starts inside the copy */
        l.next_dst = l.load_addr + l.copy_bytes - 1U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.next_dst = l.load_addr + l.copy_bytes;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.next_dst = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
    }

    static void test_layout_kernel(void)
    {
        struct sp16_kexec_layout l = base_layout();
        uint32_t room = l.load_addr - KSTART;

        l.kernel_image_bytes = room - l.kernel_bss_bytes;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.kernel_image_bytes += 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        l = base_layout();
        l.kernel_image_bytes = room;
        l.kernel_bss_bytes = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.kernel_bss_bytes = 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        l = base_layout();
        l.kernel_image_bytes = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* image plus BSS would wrap around 4 GiB */
        l = base_layout();
        l.kernel_image_bytes = 1U;
        l.kernel_bss_bytes = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.kernel_image_bytes = 0xFFFFFFFFU;
        l.kernel_bss_bytes = 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.kernel_image_bytes = 0xFFFFFFFFU;
        l.kernel_bss_bytes = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.kernel_image_bytes = 0x80000000U;
        l.kernel_bss_bytes = 0x80000000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* text_offset must stay inside the 128 MiB block */
        l = base_layout();
        l.text_offset = 0x08000000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.text_offset = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.text_offset = 0x07FFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.text_offset = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.text_offset = 0x7FFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.text_offset = 0x10000U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);

        /* A zImage in a higher block unpacks in that block */
        l = base_layout();
        l.load_addr = 0x24000000U;
        l.next_dst = l.load_addr + l.image_bytes + PAD;
        l.text_offset = 0x8000U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.kernel_image_bytes = 0x03000000U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.kernel_image_bytes = 0x04000000U - 0x08000U;
        l.kernel_bss_bytes = 0U;
        l.load_addr = 0x20008000U;
        l.next_dst = l.load_addr + l.image_bytes + PAD;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
    }

    static void test_layout_load_addr_edges(void)
    {
        struct sp16_kexec_layout l = base_layout();

        l.load_addr = 0x4BEFFFFCU;
        l.image_bytes = 4U;
        l.copy_bytes = 4U;
        l.next_dst = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.copy_bytes = 8U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        l.load_addr = 0xFFFFFFFCU;
        l.image_bytes = 4U;
        l.copy_bytes = 4U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.load_addr = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.load_addr = 0xFFFFFFF0U;
        l.image_bytes = 0x1000U;
        l.copy_bytes = 0x1000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* load_addr + image_bytes must not wrap before the pad test */
        l = base_layout();
        l.load_addr = 0x4BEFF000U;
        l.image_bytes = 0xFFFFF000U;
        l.copy_bytes = 0xFFFFF000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        l = base_layout();
        l.load_addr = 0x10000000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.load_addr = 0x10008000U;
        l.next_dst = l.load_addr + l.image_bytes + PAD;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
    }

    static void test_layout_fb(void)
    {
        struct sp16_kexec_layout l = base_layout();
        uint32_t copy_end = l.load_addr + l.copy_bytes;
        uint32_t kernel_end = KSTART + l.kernel_image_bytes + l.kernel_bss_bytes;

        /* No fb: the start is ignored */
        l.fb_start = 0x12000000U;
        l.fb_bytes = 0U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);

        l.fb_start = 0x18000000U;
        l.fb_bytes = 0xBB800U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);

        /* Copy */
        l.fb_bytes = 0x1000U;
        l.fb_start = l.load_addr;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = copy_end - 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = copy_end;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.fb_start = l.load_addr - 0x1000U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.fb_start = l.load_addr - 0x1000U + 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = l.load_addr - 0x100000U;
        l.fb_bytes = 0x300000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* Kernel */
        l.fb_bytes = 0x1000U;
        l.fb_start = KSTART;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = kernel_end - 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = kernel_end;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.fb_start = KSTART - 0x1000U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.fb_start = KSTART - 0x1000U + 1U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = KSTART - 0x100000U;
        l.fb_bytes = 0x1000000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);

        /* Ranges that wrap past 4 GiB are refused */
        l.fb_start = 0xFFFFF000U;
        l.fb_bytes = 0x2000U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = 0xFFFFFFFFU;
        l.fb_bytes = 2U;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
        l.fb_start = 0xFFFFFFFFU;
        l.fb_bytes = 1U;
        EXPECT(sp16_kexec_validate_layout(&l), 0);
        l.fb_start = 0x2000U;
        l.fb_bytes = 0xFFFFFFFFU;
        EXPECT(sp16_kexec_validate_layout(&l), -EINVAL);
    }

    int main(void)
    {
        test_table_offset();
        test_parse_table();
        test_layout_basic();
        test_layout_next_dst();
        test_layout_kernel();
        test_layout_load_addr_edges();
        test_layout_fb();
        if (g_failures != 0) {
            fprintf(stderr, "%d failures\\n", g_failures);
            return 1;
        }
        printf("LAYOUT_PASSED\\n");
        return 0;
    }
    """
)


# A small flattened device tree writer for the C harnesses. The strings block
# sits before the structure block, so the last property ends near the end of
# the buffer and a sanitizer sees a read that runs past it.
FDT_BUILDER_C = textwrap.dedent(
    """\
    struct fb_tree {
        uint8_t s[1024];
        size_t n;
        char str[256];
        size_t sn;
    };

    static void fb_be32(uint8_t *p, uint32_t v)
    {
        p[0] = (uint8_t)(v >> 24);
        p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >> 8);
        p[3] = (uint8_t)v;
    }

    static void fb_word(struct fb_tree *t, uint32_t v)
    {
        fb_be32(t->s + t->n, v);
        t->n += 4U;
    }

    static void fb_bytes(struct fb_tree *t, const void *data, size_t len)
    {
        memcpy(t->s + t->n, data, len);
        t->n += (len + 3U) & ~(size_t)3U;
    }

    static void fb_begin(struct fb_tree *t, const char *name)
    {
        fb_word(t, 1U);
        fb_bytes(t, name, strlen(name) + 1U);
    }

    static void fb_end(struct fb_tree *t)
    {
        fb_word(t, 2U);
    }

    static void fb_prop(struct fb_tree *t, const char *name, const void *data, size_t len)
    {
        fb_word(t, 3U);
        fb_word(t, (uint32_t)len);
        fb_word(t, (uint32_t)t->sn);
        memcpy(t->str + t->sn, name, strlen(name) + 1U);
        t->sn += strlen(name) + 1U;
        fb_bytes(t, data, len);
    }

    static void fb_cells(struct fb_tree *t, const char *name, const uint32_t *v, size_t count)
    {
        uint8_t data[64];
        size_t i;

        for (i = 0U; i < count; i++) {
            fb_be32(data + i * 4U, v[i]);
        }
        fb_prop(t, name, data, count * 4U);
    }

    static void fb_root(struct fb_tree *t)
    {
        memset(t, 0, sizeof(*t));
        fb_begin(t, "");
    }

    /* A memory node holding `count` cells of reg. */
    static void fb_memory(struct fb_tree *t, const uint32_t *reg, size_t count)
    {
        fb_begin(t, "memory");
        fb_prop(t, "device_type", "memory", 7U);
        fb_cells(t, "reg", reg, count);
        fb_end(t);
    }

    /* Close the root node and lay the blob out. Returns its size. */
    static size_t fb_finish(struct fb_tree *t, uint8_t *out)
    {
        size_t off_str = 56U;
        size_t off_struct = off_str + ((t->sn + 3U) & ~(size_t)3U);
        size_t total;

        fb_end(t);
        fb_word(t, 9U);
        total = off_struct + t->n;
        memset(out, 0, total);
        fb_be32(out, 0xD00DFEEDU);
        fb_be32(out + 4, (uint32_t)total);
        fb_be32(out + 8, (uint32_t)off_struct);
        fb_be32(out + 12, (uint32_t)off_str);
        fb_be32(out + 16, 40U);
        fb_be32(out + 20, 17U);
        fb_be32(out + 24, 16U);
        fb_be32(out + 32, (uint32_t)t->sn);
        fb_be32(out + 36, (uint32_t)t->n);
        memcpy(out + off_str, t->str, t->sn);
        memcpy(out + off_struct, t->s, t->n);
        return total;
    }
    """
)


MEM_BASE_HARNESS_C = """\
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kexec_validate.h"

""" + FDT_BUILDER_C + textwrap.dedent(
    """\

    /* The handoff's load address. Its 128 MiB base is what memory must cover. */
    #define LOAD 0x12000000U
    #define BASE 0x10000000U
    #define OK 0
    #define BAD (-22)

    static int g_failures;

    /* An exact-size heap copy, so that the sanitizer guards both ends. */
    static int check_blob(const uint8_t *blob, size_t len)
    {
        uint8_t *copy = (uint8_t *)malloc(len ? len : 1U);
        int rc;

        memcpy(copy, blob, len);
        rc = sp16_fdt_check_mem_base(copy, len, LOAD);
        free(copy);
        return rc;
    }

    static void expect(const char *name, struct fb_tree *t, int want)
    {
        uint8_t blob[2048];
        size_t len = fb_finish(t, blob);
        int got = check_blob(blob, len);

        if (got != want) {
            fprintf(stderr, "%s: rc=%d (want %d)\\n", name, got, want);
            g_failures++;
        }
    }

    static void one_node(const char *name, const uint32_t *reg, size_t count, int want)
    {
        struct fb_tree t;

        fb_root(&t);
        fb_memory(&t, reg, count);
        expect(name, &t, want);
    }

    #define REG(...) (const uint32_t[]){__VA_ARGS__}, \\
        sizeof((const uint32_t[]){__VA_ARGS__}) / 4U

    static void test_regions(void)
    {
        one_node("covers", REG(BASE, 0x20000000U), OK);
        one_node("elsewhere", REG(0x40000000U, 0x10000000U), BAD);
        one_node("below", REG(0U, 0x08000000U), BAD);
        one_node("ends at the base", REG(0x0F000000U, 0x01000000U), BAD);
        one_node("ends one byte past the base", REG(0x0F000000U, 0x01000001U), OK);
        one_node("starts at the base", REG(BASE, 4U), OK);
        one_node("starts above the base", REG(BASE + 1U, 0x01000000U), BAD);
        one_node("covers the base but not the load address", REG(BASE, 0x01000000U), OK);
        one_node("covers the load address but not the base", REG(LOAD, 0x01000000U), BAD);
        one_node("high region does not wrap round", REG(0xF0000000U, 0x30000000U), BAD);
        one_node("only an empty region", REG(BASE, 0U), OK);
        one_node("empty region does not cover", REG(BASE, 0U, 0x40000000U, 0x1000U), BAD);
        one_node("third entry covers", REG(0x40000000U, 0x1000U, 0x60000000U, 0x1000U, BASE, 0x1000U), OK);
        one_node("no entry covers", REG(0x40000000U, 0x1000U, 0x60000000U, 0x1000U), BAD);
    }

    static void test_nodes(void)
    {
        struct fb_tree t;
        const uint32_t hit[2] = {BASE, 0x20000000U};
        const uint32_t miss[2] = {0x40000000U, 0x10000000U};

        fb_root(&t);
        expect("no memory node", &t, OK);

        fb_root(&t);
        fb_memory(&t, miss, 2U);
        fb_memory(&t, hit, 2U);
        expect("second node covers", &t, OK);

        fb_root(&t);
        fb_memory(&t, hit, 2U);
        fb_memory(&t, miss, 2U);
        expect("first node covers", &t, OK);

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_cells(&t, "reg", miss, 2U);
        fb_prop(&t, "device_type", "memory", 7U);
        fb_end(&t);
        expect("reg before device_type", &t, BAD);

        fb_root(&t);
        fb_begin(&t, "uart");
        fb_cells(&t, "reg", miss, 2U);
        fb_end(&t);
        fb_begin(&t, "cpu");
        fb_prop(&t, "device_type", "cpu", 4U);
        fb_cells(&t, "reg", miss, 2U);
        fb_end(&t);
        expect("other nodes are not memory", &t, OK);

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_prop(&t, "device_type", "memory", 7U);
        fb_end(&t);
        fb_begin(&t, "uart");
        fb_cells(&t, "reg", hit, 2U);
        fb_end(&t);
        fb_memory(&t, miss, 2U);
        expect("a later node's reg is not the memory node's", &t, BAD);

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_prop(&t, "device_type", "memory", 7U);
        fb_cells(&t, "reg", miss, 2U);
        fb_begin(&t, "child");
        fb_cells(&t, "reg", hit, 2U);
        fb_end(&t);
        fb_end(&t);
        expect("a child's reg is not the memory node's", &t, BAD);

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_prop(&t, "device_type", "memory", 6U);
        fb_cells(&t, "reg", miss, 2U);
        fb_end(&t);
        expect("unterminated device_type", &t, OK);

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_prop(&t, "device_type", "memory", 7U);
        fb_cells(&t, "linux,usable-memory", hit, 2U);
        fb_cells(&t, "reg", hit, 2U);
        fb_end(&t);
        expect("linux,usable-memory", &t, BAD);
    }

    static void cells(const char *name, uint32_t address, uint32_t size,
                      const uint32_t *reg, size_t count, int want)
    {
        struct fb_tree t;

        fb_root(&t);
        fb_cells(&t, "#address-cells", &address, 1U);
        fb_cells(&t, "#size-cells", &size, 1U);
        fb_memory(&t, reg, count);
        expect(name, &t, want);
    }

    static void test_cells(void)
    {
        cells("1/1 cells, covers", 1U, 1U, REG(BASE, 0x20000000U), OK);
        cells("1/1 cells, elsewhere", 1U, 1U, REG(0x40000000U, 0x1000U), BAD);
        cells("2 address cells", 2U, 1U, REG(0U, BASE, 0x20000000U), BAD);
        cells("2 size cells", 1U, 2U, REG(BASE, 0U, 0x20000000U), BAD);
        cells("2/2 cells", 2U, 2U, REG(0U, BASE, 0U, 0x20000000U), BAD);
    }

    static void reg_bytes(const char *name, const uint8_t *reg, size_t len, int want)
    {
        struct fb_tree t;

        fb_root(&t);
        fb_begin(&t, "memory");
        fb_prop(&t, "device_type", "memory", 7U);
        fb_prop(&t, "reg", reg, len);
        fb_end(&t);
        expect(name, &t, want);
    }

    static void test_malformed(void)
    {
        uint8_t reg[16];
        uint8_t blob[2048];
        struct fb_tree t;
        size_t len;
        size_t i;
        size_t at;

        /* A partial entry is no region, so the decompressor keeps its base. */
        fb_be32(reg, 0x40000000U);
        fb_be32(reg + 4, 0x1000U);
        fb_be32(reg + 8, BASE);
        fb_be32(reg + 12, 0x20000000U);
        reg_bytes("empty reg", reg, 0U, OK);
        reg_bytes("half an entry", reg, 4U, OK);
        reg_bytes("one byte short of an entry", reg, 7U, OK);
        reg_bytes("entry plus a partial one", reg, 12U, BAD);
        reg_bytes("covering entry cut off", reg, 15U, BAD);
        reg_bytes("both entries", reg, 16U, OK);

        fb_root(&t);
        fb_memory(&t, (const uint32_t[]){BASE, 0x20000000U}, 2U);
        len = fb_finish(&t, blob);
        for (i = 0U; i < len; i++) {
            if (check_blob(blob, i) != BAD) {
                fprintf(stderr, "cut to %lu bytes was accepted\\n", (unsigned long)i);
                g_failures++;
            }
        }
        /* The reg property's length word, grown past the end of the blob. */
        at = len - 4U - 4U - 4U - 8U - 8U;
        if (blob[at + 3U] != 8U) {
            fprintf(stderr, "reg length word not where expected\\n");
            g_failures++;
        }
        for (i = 9U; i < 64U; i++) {
            blob[at + 3U] = (uint8_t)i;
            if (i > 20U && check_blob(blob, len) != BAD) {
                fprintf(stderr, "reg length %lu past the blob was accepted\\n", (unsigned long)i);
                g_failures++;
            } else {
                (void)check_blob(blob, len);
            }
        }
        blob[at] = 0xFFU;
        if (check_blob(blob, len) != BAD) {
            fprintf(stderr, "huge reg length was accepted\\n");
            g_failures++;
        }
        /* Any one damaged byte gets an answer without a stray read. */
        len = fb_finish((fb_root(&t), fb_memory(&t, (const uint32_t[]){BASE, 1U}, 2U), &t), blob);
        for (i = 0U; i < len; i++) {
            static const uint8_t values[4] = {0x00U, 0x01U, 0x7FU, 0xFFU};
            const uint8_t keep = blob[i];
            size_t v;

            for (v = 0U; v < 4U; v++) {
                blob[i] = values[v];
                (void)check_blob(blob, len);
            }
            blob[i] = keep;
        }
    }

    int main(void)
    {
        test_regions();
        test_nodes();
        test_cells();
        test_malformed();
        if (g_failures > 0) {
            fprintf(stderr, "MEM_BASE_FAILED failures=%d\\n", g_failures);
            return 1;
        }
        printf("MEM_BASE_PASSED\\n");
        return 0;
    }
    """
)


class TestWave2ZimageTableAndLayoutC(unittest.TestCase):
    """Compiled C99 checks of the zImage size table parser and the copy layout rules."""

    def test_zimage_table_and_layout_rules_c99(self) -> None:
        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            harness_c = sandbox / "layout_harness.c"
            harness_c.write_text(LAYOUT_HARNESS_C, encoding="utf-8", newline="\n")
            binary_path = sandbox / "layout_harness"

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
            self.assertIn("LAYOUT_PASSED", run_proc.stdout)
            self.assertEqual(before_loader, snapshot_tree(LOADER_DIR))


class TestWave2MemBaseC(unittest.TestCase):
    """The DTB memory check against loader/kexec_validate.c, under sanitizers."""

    def test_dtb_memory_must_cover_the_load_address(self) -> None:
        with robust_tempdir() as sandbox:
            harness_c = sandbox / "mem_base_harness.c"
            harness_c.write_text(MEM_BASE_HARNESS_C, encoding="utf-8", newline="\n")
            binary = sandbox / "mem_base_harness"
            compile_proc = POSIX.run(
                [
                    "gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                    f"-I{POSIX.to_posix(LOADER_DIR)}",
                    POSIX.to_posix(LOADER_DIR / "kexec_validate.c"),
                    POSIX.to_posix(harness_c),
                    "-o", POSIX.to_posix(binary),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(compile_proc.returncode, 0, msg=compile_proc.stdout + compile_proc.stderr)
            run_proc = POSIX.run([POSIX.to_posix(binary)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("MEM_BASE_PASSED", run_proc.stdout)


def device_tree(root_props: list[tuple[str, bytes]], child_props: list[tuple[str, bytes]] | None = None,
                nops: int = 0) -> bytes:
    """A flattened device tree: the root node, and one child when asked for."""
    strings = bytearray()

    def padded(data: bytes) -> bytes:
        return data + bytes(-len(data) % 4)

    def props(entries: list[tuple[str, bytes]]) -> bytes:
        out = b""
        for name, value in entries:
            out += struct.pack(">III", 3, len(value), len(strings)) + padded(value)
            strings.extend(name.encode() + b"\0")
        return out

    body = struct.pack(">I", 1) + bytes(4) + struct.pack(">I", 4) * nops + props(root_props)
    if child_props is not None:
        body += struct.pack(">I", 1) + padded(b"child\0") + props(child_props) + struct.pack(">I", 2)
    body += struct.pack(">II", 2, 9)
    start = 40 + 16  # header and an empty memory reservation map
    header = struct.pack(">10I", 0xD00DFEED, start + len(body) + len(strings), start, start + len(body),
                         40, 17, 16, 0, len(strings), len(body))
    return header + bytes(16) + body + bytes(strings)


def board_tree(board: str) -> bytes:
    return device_tree([("compatible", f"{board}\0fsl,imx6q\0".encode())])


def zimage(body: bytes = bytes(64), start: int = 0) -> bytes:
    """An ARM zImage header whose size words cover exactly this file."""
    return bytes(36) + struct.pack("<III", 0x016F2818, start, start + 48 + len(body)) + body


def board_image(board: str) -> bytes:
    """A kernel image as packaged: the zImage with its board's tree appended."""
    return zimage() + board_tree(board)


# The DJS start refuses every path override.
PATH_OVERRIDES = (
    "SP16_STAGE_DIR", "SP16_PROC_ROOT", "SP16_SYS_CPU_ROOT", "SP16_BOOTMENU_TMP_DIR",
    "SP16_SYS_BLOCK_ROOT", "SP16_SYS_UBI_ROOT", "SP16_SYS_NET_ROOT", "SP16_CONSOLE_DEV",
    "SP16_SUBUCOM_DEV",
)


def with_default_paths(source: Path, defaults: dict[str, str], copy: Path) -> Path:
    """Copy the launcher with its default paths replaced, so a DJS needs no overrides."""
    text = source.read_bytes().decode("utf-8").replace("\r\n", "\n")
    for name, value in defaults.items():
        text, count = re.subn(rf"(?m)^(\w+)=\$\{{{name}:-[^}}]*\}}$", rf"\1=${{{name}:-{value}}}", text)
        assert count == 1, name
    copy.write_bytes(text.encode("utf-8"))
    return copy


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
        sys_block_dir = root / "sys_block"
        log_file = root / "shim_calls.log"
        console_file = root / "console.log"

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
                        if [ -n "${PPID:-}" ] && [ -e "/proc/$PPID/fd/3" ]; then
                            echo "FD3_STILL_OPEN" >> "$SHIM_LOG"
                        fi
                        if [ "${SHIM_FAIL_REMOUNT:-0}" = "1" ]; then
                            exit 1
                        fi
                        if [ "${SHIM_KEEP_RW:-0}" != "1" ] && [ -n "${SHIM_PROC_ROOT:=${SP16_PROC_ROOT:-}}" ] && [ -w "$SHIM_PROC_ROOT/mounts" ]; then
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
                            }' "$SHIM_PROC_ROOT/mounts" > "$SHIM_PROC_ROOT/mounts.new" && mv "$SHIM_PROC_ROOT/mounts.new" "$SHIM_PROC_ROOT/mounts"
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
                echo "INSMOD_CONSOLE_MARKER"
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
            "sys_block": sys_block_dir,
            "sys_ubi": sys_ubi_dir,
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
        keep_rw: str = "0",
        fail_insmod: str = "0",
        cmdline: str = "",
        image_name: str = "zImage-sp16-dtb",
        app_dir_override: str | None = None,
        mute_tool: str = "",
        args: list[str] | None = None,
        overrides: dict[str, str] | None = None,
        script: Path | None = None,
        shell: list[str] | None = None,
        net_root: str | None = None,
    ) -> tuple[subprocess.CompletedProcess[str], list[str]]:
        base_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
        env_vars = {
            "PATH": f"{POSIX.to_posix(paths['bin'])}:{base_path}",
            "BOOTMENU_UNIT": unit,
            "BOOTMENU_APP_DIR": app_dir_override or POSIX.to_posix(paths["app"]),
            "BOOTMENU_STICK": POSIX.to_posix(paths["stick"]),
            "SP16_STAGE_DIR": POSIX.to_posix(paths["stage"]),
            "SP16_PROC_ROOT": POSIX.to_posix(paths["proc"]),
            "SP16_SYS_CPU_ROOT": POSIX.to_posix(paths["sys_cpu"]),
            "SP16_SYS_BLOCK_ROOT": POSIX.to_posix(paths["sys_block"]),
            "SP16_SYS_UBI_ROOT": POSIX.to_posix(paths["sys_ubi"]),
            "SP16_BOOTMENU_TMP_DIR": POSIX.to_posix(paths["app"].parent / "flags"),
            "SP16_SUBUCOM_DEV": POSIX.to_posix(paths["stage"].parent / "panel"),
            "SP16_MUTE_TOOL": mute_tool,
            "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
            "SP16_SKIP_UNAME_CHECK": "0",
            "SP16_UNAME_R": "",
            "SP16_CMDLINE": cmdline,
            "SP16_IMAGE_NAME": image_name,
            "SHIM_LOG": POSIX.to_posix(paths["log"]),
            "SHIM_UNAME_R": uname_r,
            "SHIM_FAIL_REMOUNT": fail_remount,
            "SHIM_KEEP_RW": keep_rw,
            "SHIM_FAIL_INSMOD": fail_insmod,
            "SHIM_PROC_ROOT": POSIX.to_posix(paths["proc"]),
            "SHIM_SYS_CPU_ROOT": POSIX.to_posix(paths["sys_cpu"]),
        }
        if net_root is not None:
            env_vars["SP16_SYS_NET_ROOT"] = net_root
        if unit == "djs1000":
            defaults = {name: env_vars.pop(name) for name in PATH_OVERRIDES if name in env_vars}
            script = with_default_paths(script or LAUNCH_SCRIPT, defaults,
                                        paths["log"].parent / "launch-paths.sh")
        env_vars.update(overrides or {})
        # An override of None leaves the variable unset.
        env_vars = {name: value for name, value in env_vars.items() if value is not None}
        proc = POSIX.run(
            [*(shell or ["sh"]), POSIX.to_posix(script or LAUNCH_SCRIPT), *(args or [])],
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
        # A DJS with only the SP-16's bundle has no helper of its own to run.
        for bad_unit, options, reason in (
            ("djs1000", {"image_name": "", "uname_r": self.DJS_RELEASE}, "djs1000/panel-mute"),
            ("", {}, "unsupported BOOTMENU_UNIT"),
        ):
            with self.subTest(bootmenu_unit=bad_unit):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    before_app = snapshot_tree(paths["app"])
                    before_stick = snapshot_tree(paths["stick"])

                    proc, calls = self._run_launch(paths, unit=bad_unit, **options)

                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertIn(reason, proc.stderr)
                    self.assertEqual([c for c in calls if c != "uname -r"], [])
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

    DJS_RELEASE = "3.0.101-2790-gc248ed7-svn3142"

    def _djs_sandbox(self, root: Path) -> dict[str, Path]:
        release = self.DJS_RELEASE
        disk = root / "disk"
        paths = self._create_sandbox(disk)
        # Keep the fake commands' observations outside the filesystem under test.
        paths["log"] = paths["log"].rename(root / "calls.log")
        payload = paths["app"] / "djs1000"
        payload.mkdir()
        (payload / "kexec_ram.ko").write_bytes((paths["app"] / "kexec_ram.ko").read_bytes())
        (payload / "zImage-djs1000-dtb").write_bytes(board_image("pioneer,djs1000"))
        (payload / "loader.abi").write_bytes(
            f"release {release}\noffset printk 16\noffset kallsyms_lookup_name 32\noffset __kmalloc 48\n".encode()
        )
        helper = payload / "panel-mute"
        helper.write_bytes(
            b'#!/bin/sh\necho "mute $# $1" >> "$SHIM_LOG"\ncat > "$SHIM_LOG.frame"\n'
        )
        helper.chmod(0o755)
        (disk / "panel").write_bytes(b"")  # stands for the panel's device node
        hashes = {file.name: hashlib.sha256(file.read_bytes()).hexdigest() for file in sorted(payload.iterdir())}
        manifest = payload / "SHA256SUMS.txt"
        manifest.write_bytes("".join(f"{digest}  {name}\n" for name, digest in hashes.items()).encode())
        symbols = paths["proc"] / "kallsyms"
        live = (
            "80008000 T _stext\n80008010 T printk\n80008020 T kallsyms_lookup_name\n"
            "80008030 T __kmalloc\n80008040 T setup_mm_for_reboot\n80008050 T v7_flush_kern_cache_all\n"
        )
        symbols.write_bytes(live.encode())
        return paths

    def test_djs_preflight_checks_live_release_payloads_and_offsets_without_writes(self) -> None:
        release = self.DJS_RELEASE
        with robust_tempdir() as tmpdir:
            root = Path(tmpdir)
            paths = self._djs_sandbox(root)
            disk = root / "disk"
            payload = paths["app"] / "djs1000"
            manifest = payload / "SHA256SUMS.txt"
            symbols = paths["proc"] / "kallsyms"
            live = symbols.read_text(encoding="ascii")

            def check(ok: bool = False, *, unit: str = "djs1000", uname: str = release,
                      image: str = "", **overrides: str) -> None:
                paths["log"].write_bytes(b"")
                before = snapshot_tree(disk)
                listing = sorted(disk.rglob("*"))
                proc, calls = self._run_launch(
                    paths, unit=unit, uname_r=uname, image_name=image, overrides=overrides,
                    args=["--preflight-only"],
                )
                self.assertEqual(snapshot_tree(disk), before)
                self.assertEqual(sorted(disk.rglob("*")), listing)
                self.assertIn(calls, ([], ["uname -r"]))
                if ok:
                    self.assertEqual(calls, ["uname -r"])
                self.assertEqual(proc.returncode == 0, ok, msg=proc.stdout + proc.stderr)

            check(True)
            check(unit="sp16")
            check(uname=release.split("-svn")[0])
            check(uname="6.12.0", SP16_UNAME_R=release)
            check(SP16_SKIP_UNAME_CHECK="1")
            check(image="zImage-sp16-dtb")
            for file in sorted(set(payload.iterdir()) - {manifest}):
                with self.subTest(bad_hash=file.name):
                    digest = hashlib.sha256(file.read_bytes()).hexdigest().encode()
                    original = manifest.read_bytes()
                    manifest.write_bytes(original.replace(digest, b"0" * 64))
                    check()
                    manifest.write_bytes(original)
            for line in live.splitlines(keepends=True):
                with self.subTest(missing=line):
                    symbols.write_bytes(live.replace(line, "").encode())
                    check()
            for address in ("80008010", "80008020", "80008030", "80008040", "80008050"):
                with self.subTest(wrong_address=address):
                    replacement = "00000000" if address in ("80008040", "80008050") else "80008100"
                    symbols.write_bytes(live.replace(address, replacement).encode())
                    check()

    def _mute_sandbox(self, root: Path, helper_rc: int = 0) -> dict[str, Path]:
        # Keep simulated RAM, the panel, and observations outside the disk snapshot.
        paths = self._create_sandbox(root / "disk")
        paths["stage"] = root / "stage"
        for name in ("log", "console"):
            paths[name] = paths[name].rename(root / name)
        (root / "disk" / "flags").mkdir()
        (root / "panel").touch()
        helper = paths["app"] / "mute-helper"
        helper.write_text(
            '#!/bin/sh\necho "mute $# $1" >> "$SHIM_LOG"\n'
            'cat > "$SHIM_LOG.frame"\n'
            f"exit {helper_rc}\n",
            encoding="utf-8", newline="\n",
        )
        helper.chmod(0o755)
        return paths

    def test_mute_preflight_validates_without_invoking_or_staging(self) -> None:
        for case in ("valid", "missing-helper", "directory-helper", "missing-target"):
            with self.subTest(case=case), robust_tempdir() as root:
                paths = self._mute_sandbox(root)
                helper = paths["app"] / "mute-helper"
                if case in ("missing-helper", "directory-helper"):
                    helper.unlink()
                    if case == "directory-helper":
                        helper.mkdir()
                if case == "missing-target":
                    (root / "panel").unlink()
                before = snapshot_tree(root / "disk")
                proc, calls = self._run_launch(
                    paths, mute_tool=POSIX.to_posix(helper), args=["--preflight-only"]
                )
                self.assertEqual(proc.returncode, 0 if case == "valid" else 1, proc.stderr)
                self.assertEqual(calls, ["uname -r"])
                self.assertFalse(paths["stage"].exists())
                self.assertEqual(snapshot_tree(root / "disk"), before)

    def test_mute_failure_after_staging_blocks_shutdown(self) -> None:
        for case in ("reject", "target-lost", "delay-failed"):
            with self.subTest(case=case), robust_tempdir() as root:
                paths = self._mute_sandbox(root, helper_rc=78 if case == "reject" else 0)
                if case == "target-lost":
                    (paths["bin"] / "sync").write_text(
                        '#!/bin/sh\nmv "$SP16_SUBUCOM_DEV" "$SP16_SUBUCOM_DEV.gone" 2>/dev/null || :\n',
                        encoding="utf-8", newline="\n",
                    )
                if case == "delay-failed":
                    for name in ("usleep", "sleep"):
                        wait = paths["bin"] / name
                        wait.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8", newline="\n")
                        wait.chmod(0o755)
                before = snapshot_tree(root / "disk")
                proc, calls = self._run_launch(paths, mute_tool="mute-helper")
                self.assertEqual(proc.returncode, 4, proc.stderr)
                self.assertTrue(any(c.startswith("mount -t tmpfs ") for c in calls))
                self.assertEqual(sum(c.startswith("mute ") for c in calls), int(case != "target-lost"))
                self.assertFalse(any(c.startswith(("killall ", "mount -o ", "umount ", "insmod ")) for c in calls))
                self.assertEqual(snapshot_tree(root / "disk"), before)

    def test_mute_frame_precedes_shutdown_with_and_without_helper(self) -> None:
        for tool in ("mute-helper", ""):
            with self.subTest(tool=tool), robust_tempdir() as root:
                paths = self._mute_sandbox(root)
                proc, calls = self._run_launch(paths, mute_tool=tool)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertTrue(any(c.startswith("insmod ") for c in calls))
                panel = root / "panel"
                if tool:
                    call = f"mute 1 {POSIX.to_posix(panel)}"
                    first, second = (i for i, c in enumerate(calls) if c == call)
                    self.assertLess(first, calls.index("killall -TERM EP085_Main_R"))
                    self.assertLess(calls.index("killall -KILL udevd"), second)
                    self.assertEqual(panel.read_bytes(), b"")
                    frame = (root / "log.frame").read_bytes()
                else:
                    self.assertFalse(any(c.startswith("mute ") for c in calls))
                    frame = panel.read_bytes()
                self.assertEqual(len(frame), 128)
                self.assertEqual(frame[102], 1)

    def test_remount_ro_failure_exits_3_and_never_calls_insmod(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, fail_remount="1")

            self.assertEqual(proc.returncode, 3, msg=proc.stdout + proc.stderr)
            self.assertIn(
                "failed to remount RO or unmount",
                paths["console"].read_text(encoding="utf-8"),
            )
            self.assertFalse(any(c.startswith("insmod ") for c in calls))
            self.assertTrue(any("remount,ro" in c for c in calls))
            for cpu in (1, 2, 3):
                online_val = (paths["sys_cpu"] / f"cpu{cpu}" / "online").read_text(
                    encoding="utf-8"
                ).strip()
                self.assertEqual(online_val, "1")
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    # What insmod loads is the copy in RAM, so the launcher checks that copy.

    def _shim(self, paths: dict[str, Path], name: str, body: str) -> None:
        shim = paths["bin"] / name
        shim.write_text("#!/bin/sh\n" + body, encoding="utf-8", newline="\n")
        os.chmod(shim, 0o755)

    def _assert_staged_payloads_refused(self, paths: dict[str, Path], **kwargs) -> None:
        proc, calls = self._run_launch(paths, **kwargs)
        self.assertEqual(proc.returncode, 4, msg=proc.stdout + proc.stderr)
        self.assertIn("the staged payloads do not match", proc.stderr)
        self.assertFalse(
            any(c.startswith(("killall ", "mount -o ", "umount ", "insmod ")) for c in calls), calls
        )

    def test_payload_damaged_on_the_way_to_ram_never_reaches_insmod(self) -> None:
        # The first byte of either payload is outside everything but its digest.
        damage = {
            "one byte changed": 'printf \'\\377\' | dd of="$2" bs=1 conv=notrunc 2>/dev/null',
            "cut short": 'dd if="$1" of="$2" bs=1 count=20 2>/dev/null',
        }
        for name in ("kexec_ram.ko", "zImage-sp16-dtb"):
            for label, command in damage.items():
                with self.subTest(payload=name, damage=label), robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    self._shim(paths, "cp", f'/bin/cp "$@" || exit 1\ncase "$2" in */{name}) {command} ;; esac\n')
                    before_app = snapshot_tree(paths["app"])

                    self._assert_staged_payloads_refused(paths)

                    self.assertNotEqual((paths["stage"] / name).read_bytes(), (paths["app"] / name).read_bytes())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_undamaged_copies_reach_insmod_from_ram(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            self._shim(paths, "cp", 'exec /bin/cp "$@"\n')

            proc, calls = self._run_launch(paths)

            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            stage = POSIX.to_posix(paths["stage"])
            insmod = [c for c in calls if c.startswith("insmod ")]
            self.assertEqual(len(insmod), 1, calls)
            self.assertIn(f"{stage}/kexec_ram.ko image_path={stage}/zImage-sp16-dtb ", insmod[0])

    def test_stick_replaced_with_its_manifest_after_the_checks_is_refused(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            other = Path(tmpdir) / "other"
            other.mkdir()
            payloads = {
                "kexec_ram.ko": b"\x7fELF" + b"\x01" * 124,
                "zImage-sp16-dtb": b"\x01" + board_image("pioneer,toraiz-sp16")[1:],
            }
            for name, data in payloads.items():
                (other / name).write_bytes(data)
            (other / "SHA256SUMS.txt").write_bytes("".join(
                f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in payloads.items()
            ).encode())
            # Swapped before the first copy, so the copies agree with the new manifest.
            self._shim(paths, "cp", (
                f'case "$2" in */kexec_ram.ko) /bin/cp "{POSIX.to_posix(other)}"/* '
                f'"{POSIX.to_posix(paths["app"])}"/ ;; esac\nexec /bin/cp "$@"\n'
            ))

            self._assert_staged_payloads_refused(paths)

            for name, data in payloads.items():
                self.assertEqual((paths["stage"] / name).read_bytes(), data)

    def test_tree_of_the_staged_image_is_checked_too(self) -> None:
        # A stick that reads differently once: the manifest and the digest agree on
        # the DJS image, and only the first look at the tree sees an SP-16 one.
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            image = paths["app"] / "zImage-sp16-dtb"
            good, djs = Path(tmpdir) / "good", Path(tmpdir) / "djs"
            good.write_bytes(image.read_bytes())
            djs.write_bytes(board_image("pioneer,djs1000"))
            image.write_bytes(djs.read_bytes())
            sums = paths["app"] / "SHA256SUMS.txt"
            sums.write_bytes(sums.read_bytes().replace(
                hashlib.sha256(good.read_bytes()).hexdigest().encode(),
                hashlib.sha256(djs.read_bytes()).hexdigest().encode(),
            ))
            target = POSIX.to_posix(image)
            self._shim(paths, "dd", (
                f'[ "$1" != "if={target}" ] || /bin/cp "{POSIX.to_posix(good)}" "{target}"\n'
                'exec /bin/dd "$@"\n'
            ))
            self._shim(paths, "cp", (
                f'[ "$1" != "{target}" ] || /bin/cp "{POSIX.to_posix(djs)}" "{target}"\n'
                'exec /bin/cp "$@"\n'
            ))

            self._assert_staged_payloads_refused(paths)

            self.assertEqual((paths["stage"] / image.name).read_bytes(), djs.read_bytes())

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
                    self.assertIn("atags_addr=0", insmod_call)
                    self.assertIn("ubi_devices=2", insmod_call.split())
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

    def test_log_run_fd_detached_to_console_and_closed_before_remount(self) -> None:
        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            paths = self._create_sandbox(sandbox)
            stick_log_run = paths["stick"] / "log_run.txt"
            stick_extra_fd = paths["stick"] / "extra_fd.txt"
            wrapper_sh = sandbox / "wrap_log_run.sh"
            wrapper_sh.write_text(
                textwrap.dedent(
                    """\
                    #!/bin/sh
                    exec >"$TEST_STICK_LOG_RUN" 2>&1
                    exec 3>"$TEST_STICK_EXTRA_FD"
                    exec sh "$1"
                    """
                ),
                encoding="utf-8",
                newline="\n",
            )
            os.chmod(wrapper_sh, 0o755)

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
                "SHIM_LOG": POSIX.to_posix(paths["log"]),
                "SHIM_UNAME_R": "3.0.101-2790-gc248ed7",
                "TEST_STICK_LOG_RUN": POSIX.to_posix(stick_log_run),
                "TEST_STICK_EXTRA_FD": POSIX.to_posix(stick_extra_fd),
            }
            proc = POSIX.run(
                ["sh", POSIX.to_posix(wrapper_sh), POSIX.to_posix(LAUNCH_SCRIPT)],
                env_vars=env_vars,
                cwd=paths["app"],
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            calls = paths["log"].read_text(encoding="utf-8").splitlines()
            self.assertNotIn("FD3_STILL_OPEN", calls)

            stick_text = stick_log_run.read_text(encoding="utf-8")
            console_text = paths["console"].read_text(encoding="utf-8")
            self.assertIn("launch-kernel: staged payloads", stick_text)
            self.assertNotIn("INSMOD_CONSOLE_MARKER", stick_text)
            self.assertIn("INSMOD_CONSOLE_MARKER", console_text)

    def test_remount_ro_still_rw_in_proc_mounts_exits_3_without_insmod(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths, keep_rw="1")

            self.assertEqual(proc.returncode, 3, msg=proc.stdout + proc.stderr)
            self.assertIn(
                "mount point still rw after remount,ro",
                paths["console"].read_text(encoding="utf-8"),
            )
            self.assertFalse(any(c.startswith("insmod ") for c in calls))
            self.assertIn(
                f"mount -o remount,ro {POSIX.to_posix(paths['emmc'])}",
                calls,
            )
            self.assertIn(
                f"mount -o remount,ro {POSIX.to_posix(paths['stick'])}",
                calls,
            )
            for cpu in (1, 2, 3):
                self.assertEqual(
                    (paths["sys_cpu"] / f"cpu{cpu}" / "online").read_text(encoding="utf-8").strip(),
                    "1",
                )
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_traversal_and_symlink_payload_rejected_with_zero_staging(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            proc, calls = self._run_launch(paths, image_name="../outside.bin")
            self.assertEqual(proc.returncode, 2, msg=proc.stdout + proc.stderr)
            self.assertFalse(any(c.startswith(("mount ", "insmod ")) for c in calls))
            self.assertFalse(paths["stage"].exists())

        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            paths = self._create_sandbox(sandbox)
            app_pos = POSIX.to_posix(paths["app"])
            proc, calls = self._run_launch(
                paths, app_dir_override=f"{app_pos}/../app"
            )
            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertFalse(
                any(c.startswith(("mount ", "killall ", "insmod ")) for c in calls),
                msg=f"calls={calls}",
            )

        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            paths = self._create_sandbox(sandbox)
            outside = sandbox / "outside.bin"
            outside.write_bytes(b"\x00" * 64)
            img_link = paths["app"] / "zImage-sp16-dtb"
            img_link.unlink()
            try:
                POSIX.run(
                    ["ln", "-s", POSIX.to_posix(outside), POSIX.to_posix(img_link)],
                    cwd=sandbox,
                )
                proc, calls = self._run_launch(paths)
                self.assertEqual(proc.returncode, 2, msg=proc.stdout + proc.stderr)
                self.assertFalse(any(c.startswith(("mount ", "insmod ")) for c in calls))
                self.assertFalse(paths["stage"].exists())
            finally:
                if img_link.is_symlink() or img_link.exists():
                    img_link.unlink()


class TestWave2LaunchKernelForensics(unittest.TestCase):
    """Focused forensic sandbox assertions for launch-kernel.sh HF-01 hardening."""

    def _create_sandbox(self, root: Path) -> dict[str, Path]:
        # Reuse the main sandbox factory by importing method? Instead duplicate minimal via TestWave2LaunchKernelSandbox.
        return TestWave2LaunchKernelSandbox()._create_sandbox(root)

    def _run_launch(self, paths, **kw):
        return TestWave2LaunchKernelSandbox()._run_launch(paths, **kw)

    def test_missing_sha256sums_exits_2_fail_closed(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            sums = paths["app"] / "SHA256SUMS.txt"
            self.assertTrue(sums.is_file())
            sums.unlink()
            before_app = snapshot_tree(paths["app"])

            proc, calls = self._run_launch(paths)

            self.assertEqual(proc.returncode, 2, msg=proc.stdout + proc.stderr)
            self.assertFalse(any(c.startswith(("mount ", "insmod ", "killall ")) for c in calls))
            self.assertFalse(paths["stage"].exists())
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_bootmenu_stopped_in_happy_path(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            proc, calls = self._run_launch(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("killall -TERM bootmenu", calls)
            self.assertIn("killall -KILL bootmenu", calls)

    def test_multitoken_cmdline_quoted_for_insmod(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            cmdline = "console=ttymxc0,115200 sp16_ip=192.0.2.10/24"
            proc, calls = self._run_launch(paths, cmdline=cmdline)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            insmod_calls = [c for c in calls if c.startswith("insmod ")]
            self.assertEqual(len(insmod_calls), 1)
            self.assertIn('cmdline="console=ttymxc0,115200 sp16_ip=192.0.2.10/24"', insmod_calls[0])

    def test_passive_watchdog_fd_exits_1(self) -> None:
        with robust_tempdir() as tmpdir:
            sandbox = Path(tmpdir)
            paths = self._create_sandbox(sandbox)
            fd_dir = paths["proc"] / "101" / "fd"
            fd_link = fd_dir / "3"
            ln_proc = POSIX.run(["ln", "-s", "/dev/watchdog", POSIX.to_posix(fd_link)], cwd=sandbox)
            self.assertEqual(ln_proc.returncode, 0, msg=ln_proc.stdout + ln_proc.stderr)

            before_app = snapshot_tree(paths["app"])
            proc, calls = self._run_launch(paths)
            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertFalse(any(c.startswith(("mount ", "insmod ")) for c in calls))
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_tmpfs_uses_size_128m(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            proc, calls = self._run_launch(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            tmpfs_calls = [c for c in calls if c.startswith("mount -t tmpfs ")]
            self.assertTrue(tmpfs_calls, msg=f"calls={calls}")
            self.assertTrue(any("size=128m" in c for c in tmpfs_calls), msg=f"calls={calls}")

    def _insmod_cmdline(self, call: str) -> str:
        lines = [arg.removeprefix("cmdline=") for arg in shlex.split(call) if arg.startswith("cmdline=")]
        self.assertEqual(len(lines), 1, msg=call)
        return lines[0]

    def _assert_generated_workqueue(self, call: str) -> None:
        args = self._insmod_cmdline(call).split()
        self.assertEqual([arg for arg in args if arg.startswith("workqueue.unbound_cpus=")],
                         ["workqueue.unbound_cpus=0-2"])

    def test_fb_paddr_forwarded(self) -> None:
        with robust_tempdir() as tmpdir:
            paths = self._create_sandbox(Path(tmpdir))
            fb_tool = paths["bin"] / "sp16-fb-postcode"
            fb_tool.write_text(
                "#!/bin/sh\n"
                "echo \"sp16-fb-postcode $*\" >> \"$SHIM_LOG\"\n"
                "printf 'sp16_fb_paddr=0x18800000\\n'\n"
                "exit 0\n",
                encoding="utf-8",
                newline="\n",
            )
            os.chmod(fb_tool, 0o755)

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
                "SP16_FB_TOOL": POSIX.to_posix(fb_tool),
                "SP16_CMDLINE": "",
                "SP16_SYS_NET_ROOT": "",
                "SHIM_LOG": POSIX.to_posix(paths["log"]),
            }
            proc = POSIX.run(["sh", POSIX.to_posix(LAUNCH_SCRIPT)], env_vars=env_vars, cwd=paths["app"])
            calls = [line.strip() for line in paths["log"].read_text(encoding="utf-8").splitlines() if line.strip()]
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr + paths["console"].read_text(encoding="utf-8"))
            insmod_calls = [c for c in calls if c.startswith("insmod ")]
            self.assertEqual(len(insmod_calls), 1)
            self._assert_generated_workqueue(insmod_calls[0])
            self.assertIn("sp16_fb_paddr=0x18800000", insmod_calls[0])
            self.assertIn("atags_addr=0", insmod_calls[0])

            # The framebuffer address is still appended to a custom command line.
            custom = self._create_sandbox(Path(tmpdir) / "override")
            shutil.copy2(fb_tool, custom["app"] / fb_tool.name)
            with (custom["app"] / "SHA256SUMS.txt").open("ab") as manifest:
                manifest.write(f"{hashlib.sha256(fb_tool.read_bytes()).hexdigest()}  {fb_tool.name}\n".encode())
            override = "console=ttymxc0,115200 quiet"
            proc, calls = self._run_launch(custom, cmdline=override)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            insmod = next(c for c in calls if c.startswith("insmod "))
            self.assertEqual(self._insmod_cmdline(insmod), f"{override} sp16_fb_paddr=0x18800000")

    def test_stock_mac_forwarding_keeps_an_explicit_address_and_the_defaults(self) -> None:
        def mac(*octets: str) -> str:  # no literal MAC addresses in the repository
            return ":".join(octets)

        def arg(*octets: str) -> str:
            return "fec.macaddr=" + ",".join("0x" + o for o in octets)

        good = ("0a", "1b", "2c", "3d", "4e", "5f")
        defaults = "nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs workqueue.unbound_cpus=0-2"
        explicit = "console=ttymxc0,115200 " + arg("02", "00", "00", "00", "00", "01")
        custom = "console=ttymxc0,115200"
        cases = (
            ("defaults", mac(*good).upper(), "", f"{defaults} {arg(*good)}"),
            ("appended", mac(*good), custom, f"{custom} {arg(*good)}"),
            ("explicit wins", mac(*good), explicit, explicit),
            ("zero", mac(*["00"] * 6), custom, custom),
            ("multicast", mac("01", *good[1:]), custom, custom),
            ("malformed", mac(*good[:5]), custom, custom),
            ("no address file", None, custom, custom),
            ("nothing at all", None, "", None),
        )
        for label, address, cmdline, expected in cases:
            with self.subTest(label), robust_tempdir() as sandbox:
                paths = self._create_sandbox(sandbox / "unit")
                net = sandbox / "net"
                (net / "eth0").mkdir(parents=True)
                if address is not None:
                    (net / "eth0/address").write_bytes((address + "\n").encode())
                proc, calls = self._run_launch(
                    paths, cmdline=cmdline,
                    overrides={"SP16_SYS_NET_ROOT": POSIX.to_posix(net)})
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                insmod = [c for c in calls if c.startswith("insmod ")]
                self.assertEqual(len(insmod), 1, msg=calls)
                if expected is None:
                    self.assertNotIn("cmdline=", insmod[0])
                else:
                    self.assertEqual(self._insmod_cmdline(insmod[0]), expected)

    def test_wave7b_bootmenu_tmp_quiesce_eth0_quiesce_and_atags_zero(self) -> None:
        base_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
        clean_mac = ":".join(["02", "11", "22", "33", "44", "55"])
        expected_fec_arg = "fec.macaddr=" + ",".join(
            ["0x02", "0x11", "0x22", "0x33", "0x44", "0x55"]
        )

        def _setup_net_and_tmp(sandbox: Path, mac_text: str) -> tuple[dict[str, Path], Path, Path]:
            paths = TestWave2LaunchKernelSandbox()._create_sandbox(sandbox)
            bm_tmp = sandbox / "bootmenu_tmp"
            bm_tmp.mkdir(parents=True, exist_ok=True)
            sys_net = sandbox / "sys_net"
            eth0_dir = sys_net / "eth0"
            eth0_dir.mkdir(parents=True, exist_ok=True)
            (eth0_dir / "address").write_text(mac_text, encoding="utf-8", newline="\n")

            ifconfig_shim = paths["bin"] / "ifconfig"
            ifconfig_shim.write_text(
                "#!/bin/sh\n"
                'echo "ifconfig $*" >> "$SHIM_LOG"\n'
                'if [ "${SHIM_FAIL_IFCONFIG:-0}" = "1" ]; then\n'
                "    exit 1\n"
                "fi\n"
                "exit 0\n",
                encoding="utf-8",
                newline="\n",
            )
            os.chmod(ifconfig_shim, 0o755)

            ip_shim = paths["bin"] / "ip"
            ip_shim.write_text(
                '#!/bin/sh\necho "ip $*" >> "$SHIM_LOG"\nexit 0\n',
                encoding="utf-8",
                newline="\n",
            )
            os.chmod(ip_shim, 0o755)
            return paths, bm_tmp, sys_net

        # 1. Happy path: touches flush.stop & runner.done, forwards fec.macaddr, downs eth0 via ifconfig, passes atags_addr=0
        with robust_tempdir() as sandbox:
            paths, bm_tmp, sys_net = _setup_net_and_tmp(sandbox, clean_mac + "\n")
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
                "SP16_BOOTMENU_TMP_DIR": POSIX.to_posix(bm_tmp),
                "SP16_SYS_NET_ROOT": POSIX.to_posix(sys_net),
                "SP16_CMDLINE": "",
                "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
                "SP16_SKIP_UNAME_CHECK": "0",
                "SP16_UNAME_R": "",
                "SHIM_LOG": POSIX.to_posix(paths["log"]),
                "SHIM_UNAME_R": "3.0.101-2790-gc248ed7",
            }
            proc = POSIX.run(["sh", POSIX.to_posix(LAUNCH_SCRIPT)], env_vars=env_vars, cwd=paths["app"])
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            calls = [ln.strip() for ln in paths["log"].read_text(encoding="utf-8").splitlines() if ln.strip()]

            self.assertTrue((bm_tmp / "flush.stop").is_file())
            self.assertTrue((bm_tmp / "runner.done").is_file())
            self.assertIn("ifconfig eth0 down", calls)
            idx_eth_down = calls.index("ifconfig eth0 down")
            idx_remount = next(i for i, c in enumerate(calls) if "remount,ro" in c)
            idx_insmod = next(i for i, c in enumerate(calls) if c.startswith("insmod "))
            self.assertLess(idx_eth_down, idx_remount)
            self.assertLess(idx_remount, idx_insmod)

            insmod_call = calls[idx_insmod]
            self.assertIn("atags_addr=0", insmod_call)
            self.assertIn("ubi_devices=2", insmod_call.split())
            self.assertIn("nohz_full=3 rcu_nocbs=3", insmod_call)
            self.assertIn(expected_fec_arg, insmod_call)
            self._assert_generated_workqueue(insmod_call)

        # 2. Fallback when ifconfig fails: ip link set eth0 down executes before remount,ro
        with robust_tempdir() as sandbox:
            paths, bm_tmp, sys_net = _setup_net_and_tmp(sandbox, clean_mac + "\n")
            override = "console=ttymxc0,115200 workqueue.unbound_cpus=0"
            env_vars = {
                "SP16_CMDLINE": override,
                "PATH": f"{POSIX.to_posix(paths['bin'])}:{base_path}",
                "BOOTMENU_UNIT": "sp16",
                "BOOTMENU_APP_DIR": POSIX.to_posix(paths["app"]),
                "BOOTMENU_STICK": POSIX.to_posix(paths["stick"]),
                "SP16_STAGE_DIR": POSIX.to_posix(paths["stage"]),
                "SP16_PROC_ROOT": POSIX.to_posix(paths["proc"]),
                "SP16_SYS_CPU_ROOT": POSIX.to_posix(paths["sys_cpu"]),
                "SP16_SYS_BLOCK_ROOT": POSIX.to_posix(paths["sys_block"]),
                "SP16_SYS_UBI_ROOT": POSIX.to_posix(paths["sys_ubi"]),
                "SP16_BOOTMENU_TMP_DIR": POSIX.to_posix(bm_tmp),
                "SP16_SYS_NET_ROOT": POSIX.to_posix(sys_net),
                "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
                "SP16_SKIP_UNAME_CHECK": "0",
                "SP16_UNAME_R": "",
                "SHIM_LOG": POSIX.to_posix(paths["log"]),
                "SHIM_UNAME_R": "3.0.101-2790-gc248ed7",
                "SHIM_FAIL_IFCONFIG": "1",
            }
            proc = POSIX.run(["sh", POSIX.to_posix(LAUNCH_SCRIPT)], env_vars=env_vars, cwd=paths["app"])
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            calls = [ln.strip() for ln in paths["log"].read_text(encoding="utf-8").splitlines() if ln.strip()]
            insmod = next(c for c in calls if c.startswith("insmod "))
            self.assertEqual(self._insmod_cmdline(insmod), f"{override} {expected_fec_arg}")
            self.assertIn("ifconfig eth0 down", calls)
            self.assertIn("ip link set eth0 down", calls)
            self.assertLess(
                calls.index("ip link set eth0 down"),
                next(i for i, c in enumerate(calls) if c.startswith("insmod ")),
            )

        # 3. Symlink BOOTMENU_TMP_DIR is ignored (no files touched inside target), traversal rejected, zero/multicast MAC ignored
        with robust_tempdir() as sandbox:
            zero_mac = ":".join(["00"] * 6)
            paths, bm_real, sys_net = _setup_net_and_tmp(sandbox, zero_mac + "\n")
            bm_link = sandbox / "bootmenu_tmp_link"
            ln_proc = POSIX.run(["ln", "-s", POSIX.to_posix(bm_real), POSIX.to_posix(bm_link)], cwd=sandbox)
            self.assertEqual(ln_proc.returncode, 0, msg=ln_proc.stdout + ln_proc.stderr)
            before_bm = snapshot_tree(bm_real)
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
                "SP16_BOOTMENU_TMP_DIR": f"{POSIX.to_posix(sandbox)}/bootmenu_tmp_link",
                "SP16_SYS_NET_ROOT": POSIX.to_posix(sys_net),
                "SP16_CONSOLE_DEV": POSIX.to_posix(paths["console"]),
                "SP16_SKIP_UNAME_CHECK": "0",
                "SP16_UNAME_R": "",
                "SHIM_LOG": POSIX.to_posix(paths["log"]),
                "SHIM_UNAME_R": "3.0.101-2790-gc248ed7",
            }
            proc = POSIX.run(["sh", POSIX.to_posix(LAUNCH_SCRIPT)], env_vars=env_vars, cwd=paths["app"])
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertEqual(before_bm, snapshot_tree(bm_real))
            calls = [ln.strip() for ln in paths["log"].read_text(encoding="utf-8").splitlines() if ln.strip()]
            insmod_call = next(c for c in calls if c.startswith("insmod "))
            self.assertIn("atags_addr=0", insmod_call)
            self.assertIn("ubi_devices=2", insmod_call.split())
            self.assertNotIn("fec.macaddr=", insmod_call)

            before_app = snapshot_tree(paths["app"])
            trav_env = dict(env_vars, SP16_BOOTMENU_TMP_DIR=f"{POSIX.to_posix(bm_real)}/../escape")
            trav_proc = POSIX.run(["sh", POSIX.to_posix(LAUNCH_SCRIPT)], env_vars=trav_env, cwd=paths["app"])
            self.assertEqual(trav_proc.returncode, 1, msg=trav_proc.stdout + trav_proc.stderr)
            self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_benign_paths_containing_ubi_or_mtd_substrings_pass_preflight(self) -> None:
        """Benign ubi/mtd substrings in directory names must not trip the anchored guard."""
        for name in ("sp16_wave2_gfoubibe", "sp16_wave2_abcmtdxy", "cubic"):
            with self.subTest(dir_name=name):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir) / name)
                    self.assertIn(name, POSIX.to_posix(paths["app"]))
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(paths, args=["--preflight-only"])

                    self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                    self.assertIn("preflight OK", proc.stdout)
                    self.assertFalse(any(c.startswith(("mount ", "killall ", "insmod ")) for c in calls))
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_anchored_forbidden_device_paths_still_rejected(self) -> None:
        """Real/obfuscated forbidden device paths must be rejected by the guard."""
        forbidden_paths = [
            "/dev/mtd0",
            "/./dev/mtd0",
            "/dev/mtdblock0",
            "/dev/ubi0_0",
            "/dev/ubi_ctrl",
            "ubi0:rootfs",
            "/dev/subucom_spi0.0",
            "/dev/mmcblk0p1",
            "/dev/gpiodrv",
            "/dev/ttymxc1",
        ]
        for bad in forbidden_paths:
            with self.subTest(forbidden=bad):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    before_app = snapshot_tree(paths["app"])

                    proc, calls = self._run_launch(
                        paths, app_dir_override=bad, args=["--preflight-only"]
                    )

                    # LOADER-ABI-CONTRACT §1: a ZERO-FLASH/H-05 guard trip is EXIT_UNIT_GUARD (1).
                    self.assertEqual(
                        proc.returncode,
                        1,
                        msg=f"expected guard rejection for {bad!r}\n"
                        f"stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}",
                    )
                    self.assertIn("forbidden or traversal path rejected", proc.stdout + proc.stderr)
                    self.assertFalse(any(c.startswith(("mount ", "insmod ", "killall ")) for c in calls))
                    self.assertFalse(paths["stage"].exists())
                    self.assertEqual(before_app, snapshot_tree(paths["app"]))

    def test_a_root_override_with_a_traversal_is_rejected(self) -> None:
        roots = {
            "SP16_PROC_ROOT": "proc", "SP16_SYS_CPU_ROOT": "sys_cpu",
            "SP16_SYS_BLOCK_ROOT": "sys_block", "SP16_STAGE_DIR": "stage",
            "SP16_SYS_UBI_ROOT": "sys_ubi",
        }
        for name, key in roots.items():
            with self.subTest(name=name):
                with robust_tempdir() as tmpdir:
                    paths = self._create_sandbox(Path(tmpdir))
                    before = snapshot_tree(Path(tmpdir))
                    value = f"{POSIX.to_posix(paths[key].parent)}/app/../{paths[key].name}"
                    proc, calls = self._run_launch(paths, overrides={name: value}, args=["--preflight-only"])
                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertIn("forbidden or traversal path rejected", proc.stdout + proc.stderr)
                    self.assertEqual(calls, ["uname -r"])
                    after = snapshot_tree(Path(tmpdir))
                    before.pop(paths["log"].name), after.pop(paths["log"].name)
                    self.assertEqual(after, before)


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

    def test_kexec_ram_ring0_quiesce_sequence_c99_host_test(self) -> None:
        with robust_tempdir() as sandbox:
            inc = sandbox / "mock_inc"
            (inc / "linux").mkdir(parents=True)
            (inc / "asm").mkdir(parents=True)

            mock_headers = {
                "linux/init.h": "#ifndef _MOCK_INIT_H\n#define _MOCK_INIT_H\n#define __init\n#define __exit\n#endif\n",
                "linux/module.h": (
                    "#ifndef _MOCK_MODULE_H\n#define _MOCK_MODULE_H\n"
                    "#define THIS_MODULE NULL\n"
                    "#define MODULE_LICENSE(x)\n#define MODULE_AUTHOR(x)\n#define MODULE_DESCRIPTION(x)\n"
                    "#define module_init(x)\n#define module_exit(x)\n#endif\n"
                ),
                "linux/moduleparam.h": "#ifndef _MOCK_MODPARAM_H\n#define _MOCK_MODPARAM_H\n#define module_param(a,b,c)\n#define MODULE_PARM_DESC(a,b)\n#endif\n",
                "linux/kernel.h": (
                    "#ifndef _MOCK_KERNEL_H\n#define _MOCK_KERNEL_H\n"
                    "#include <stddef.h>\n#include <stdint.h>\n#include <stdio.h>\n"
                    "typedef uint8_t u8;\ntypedef uint16_t u16;\ntypedef uint32_t u32;\n"
                    "typedef long long loff_t;\ntypedef long ssize_t;\n"
                    "#define __user\n#define __iomem\n"
                    "#define KERN_INFO \"\"\n#define KERN_WARNING \"\"\n#define KERN_ERR \"\"\n"
                    "#define printk printf\n"
                    "static inline int scnprintf(char *b, size_t s, const char *f, ...) { (void)b; (void)s; (void)f; return 0; }\n"
                    "#endif\n"
                ),
                "linux/errno.h": (
                    "#ifndef _MOCK_LINUX_ERRNO_H\n#define _MOCK_LINUX_ERRNO_H\n"
                    "#ifndef ENOENT\n#define ENOENT 2\n#endif\n"
                    "#ifndef EIO\n#define EIO 5\n#endif\n"
                    "#ifndef ENOMEM\n#define ENOMEM 12\n#endif\n"
                    "#ifndef EFAULT\n#define EFAULT 14\n#endif\n"
                    "#ifndef EBUSY\n#define EBUSY 16\n#endif\n"
                    "#ifndef EINVAL\n#define EINVAL 22\n#endif\n"
                    "#ifndef ERESTARTSYS\n#define ERESTARTSYS 512\n#endif\n"
                    "#endif\n"
                ),
                "linux/string.h": "#include <string.h>\n",
                "linux/list.h": (
                    "#ifndef _MOCK_LIST_H\n#define _MOCK_LIST_H\n"
                    "struct list_head { struct list_head *next, *prev; };\n"
                    "static inline void INIT_LIST_HEAD(struct list_head *l) { l->next = l; l->prev = l; }\n"
                    "static inline void list_add(struct list_head *n, struct list_head *h) { (void)n; (void)h; }\n"
                    "static inline void list_del(struct list_head *e) { (void)e; }\n"
                    "#define list_for_each_entry_safe(p, n, head, mem) for ((p) = NULL, (n) = NULL; (p) != NULL; (void)(head), (void)(n))\n"
                    "#endif\n"
                ),
                "linux/mutex.h": (
                    "#ifndef _MOCK_MUTEX_H\n#define _MOCK_MUTEX_H\n"
                    "struct mutex { int v; };\n"
                    "static inline void mutex_init(struct mutex *m) { m->v = 0; }\n"
                    "static inline void mutex_lock(struct mutex *m) { (void)m; }\n"
                    "static inline void mutex_unlock(struct mutex *m) { (void)m; }\n"
                    "static inline int mutex_trylock(struct mutex *m) { (void)m; return 1; }\n"
                    "static inline int mutex_lock_interruptible(struct mutex *m) { (void)m; return 0; }\n"
                    "#endif\n"
                ),
                "linux/mm.h": (
                    "#ifndef _MOCK_MM_H\n#define _MOCK_MM_H\n"
                    "#include <linux/list.h>\n"
                    "#define PAGE_SIZE 4096U\n"
                    "#define PAGE_ALIGN(x) (((x) + PAGE_SIZE - 1U) & ~(PAGE_SIZE - 1U))\n"
                    "#define MAX_ORDER 11U\n"
                    "#define GFP_KERNEL 0U\n#define __GFP_ZERO 1U\n"
                    "struct page { struct list_head lru; void *virt; uint32_t phys; };\n"
                    "static inline void *page_address(struct page *p) { return p ? p->virt : NULL; }\n"
                    "static inline unsigned long page_to_phys(struct page *p) { return p ? p->phys : 0UL; }\n"
                    "static inline unsigned int get_order(size_t s) { (void)s; return 0U; }\n"
                    "static inline struct page *alloc_page(unsigned int g) { (void)g; return NULL; }\n"
                    "static inline struct page *alloc_pages(unsigned int g, unsigned int o) { (void)g; (void)o; return NULL; }\n"
                    "static inline void __free_page(struct page *p) { (void)p; }\n"
                    "static inline void __free_pages(struct page *p, unsigned int o) { (void)p; (void)o; }\n"
                    "#endif\n"
                ),
                "linux/gfp.h": "#include <linux/mm.h>\n",
                "linux/slab.h": (
                    "#ifndef _MOCK_SLAB_H\n#define _MOCK_SLAB_H\n"
                    "#include <stdlib.h>\n"
                    "static inline void *kmalloc(size_t s, unsigned int g) { (void)g; return malloc(s); }\n"
                    "static inline void *kzalloc(size_t s, unsigned int g) { (void)g; return calloc(1U, s); }\n"
                    "static inline void kfree(const void *p) { free((void *)p); }\n"
                    "#endif\n"
                ),
                "linux/vmalloc.h": (
                    "#ifndef _MOCK_VMALLOC_H\n#define _MOCK_VMALLOC_H\n"
                    "#include <stdlib.h>\n"
                    "static inline void *vmalloc(size_t s) { return malloc(s); }\n"
                    "static inline void vfree(const void *p) { free((void *)p); }\n"
                    "#endif\n"
                ),
                "linux/fs.h": (
                    "#ifndef _MOCK_FS_H\n#define _MOCK_FS_H\n"
                    "#include <linux/kernel.h>\n"
                    "struct inode { unsigned int i_mode; };\n"
                    "struct dentry { struct inode *d_inode; };\n"
                    "struct path { struct dentry *dentry; };\n"
                    "struct file { struct path f_path; void *private_data; };\n"
                    "struct file_operations {\n"
                    "    void *owner;\n"
                    "    int (*open)(struct inode *, struct file *);\n"
                    "    ssize_t (*read)(struct file *, char __user *, size_t, loff_t *);\n"
                    "    ssize_t (*write)(struct file *, const char __user *, size_t, loff_t *);\n"
                    "    int (*release)(struct inode *, struct file *);\n"
                    "    int llseek;\n"
                    "};\n"
                    "#define O_RDONLY 0\n#define no_llseek 0\n#define default_llseek 1\n"
                    "#define S_ISREG(m) (((m) & 1U) != 0U)\n"
                    "#define IS_ERR(p) ((p) == NULL)\n#define PTR_ERR(p) (-2)\n"
                    "static inline struct file *filp_open(const char *p, int f, int m) { (void)p; (void)f; (void)m; return NULL; }\n"
                    "static inline int filp_close(struct file *f, void *id) { (void)f; (void)id; return 0; }\n"
                    "static inline loff_t i_size_read(const struct inode *i) { (void)i; return 0; }\n"
                    "static inline ssize_t vfs_read(struct file *f, char *b, size_t c, loff_t *p) { (void)f; (void)b; (void)c; (void)p; return 0; }\n"
                    "static inline ssize_t simple_read_from_buffer(void *t, size_t c, loff_t *p, const void *f, size_t a) { (void)t; (void)c; (void)p; (void)f; (void)a; return 0; }\n"
                    "#endif\n"
                ),
                "linux/proc_fs.h": (
                    "#ifndef _MOCK_PROC_FS_H\n#define _MOCK_PROC_FS_H\n"
                    "#include <linux/fs.h>\n"
                    "struct proc_dir_entry { void *data; };\n"
                    "static inline struct proc_dir_entry *PDE(const struct inode *i) { (void)i; return NULL; }\n"
                    "extern struct proc_dir_entry g_mock_proc_entry;\n"
                    "static inline struct proc_dir_entry *proc_mkdir(const char *n, struct proc_dir_entry *p) { (void)n; (void)p; return &g_mock_proc_entry; }\n"
                    "static inline struct proc_dir_entry *proc_create_data(const char *n, int m, struct proc_dir_entry *p, const struct file_operations *f, void *d) { (void)n; (void)m; (void)p; (void)f; (void)d; return &g_mock_proc_entry; }\n"
                    "static inline void remove_proc_entry(const char *n, struct proc_dir_entry *p) { (void)n; (void)p; }\n"
                    "#endif\n"
                ),
                "linux/cpumask.h": "#ifndef _MOCK_CPUMASK_H\n#define _MOCK_CPUMASK_H\nstatic inline unsigned int num_online_cpus(void) { return 1U; }\n#endif\n",
                "linux/kallsyms.h": "#ifndef _MOCK_KALLSYMS_H\n#define _MOCK_KALLSYMS_H\nunsigned long kallsyms_lookup_name(const char *n);\n#endif\n",
                "linux/uaccess.h": (
                    "#ifndef _MOCK_UACCESS_H\n#define _MOCK_UACCESS_H\n"
                    "typedef int mm_segment_t;\n#define KERNEL_DS 0\n"
                    "static inline mm_segment_t get_fs(void) { return 0; }\n"
                    "static inline void set_fs(mm_segment_t s) { (void)s; }\n"
                    "static inline unsigned long copy_from_user(void *t, const void *f, unsigned long n) { (void)t; (void)f; (void)n; return 0UL; }\n"
                    "#endif\n"
                ),
                "linux/fb.h": (
                    "#ifndef _MOCK_FB_H\n#define _MOCK_FB_H\n"
                    "#include <linux/kernel.h>\n"
                    "struct fb_var_screeninfo { u32 xres; u32 yres; u32 bits_per_pixel; u32 xoffset; u32 yoffset; };\n"
                    "struct fb_fix_screeninfo { unsigned long smem_start; u32 smem_len; u32 line_length; };\n"
                    "struct fb_info { struct fb_var_screeninfo var; struct fb_fix_screeninfo fix; void *screen_base; };\n"
                    "extern int num_registered_fb;\nextern struct fb_info *registered_fb[1];\n"
                    "static inline int lock_fb_info(struct fb_info *i) { (void)i; return 0; }\n"
                    "static inline void unlock_fb_info(struct fb_info *i) { (void)i; }\n"
                    "static inline int fb_pan_display(struct fb_info *i, struct fb_var_screeninfo *v) { (void)i; (void)v; return 0; }\n"
                    "#endif\n"
                ),
                "asm/page.h": "#ifndef _MOCK_ASM_PAGE_H\n#define _MOCK_ASM_PAGE_H\n#define PAGE_OFFSET 0x80000000UL\n#endif\n",
                "asm/io.h": (
                    "#ifndef _MOCK_ASM_IO_H\n#define _MOCK_ASM_IO_H\n"
                    "#include <linux/kernel.h>\n"
                    "static inline void *ioremap(unsigned long p, size_t s) { (void)p; (void)s; return NULL; }\n"
                    "static inline void iounmap(void *p) { (void)p; }\n"
                    "static inline u16 readw(const volatile void *p) { (void)p; return 0U; }\n"
                    "static inline void writew(u16 v, volatile void *p) { (void)v; (void)p; }\n"
                    "static inline void writel(u32 v, volatile void *p) { (void)v; (void)p; }\n"
                    "static inline void wmb(void) {}\n"
                    "#endif\n"
                ),
                "asm/cacheflush.h": (
                    "#ifndef _MOCK_CACHEFLUSH_H\n#define _MOCK_CACHEFLUSH_H\n"
                    "static inline void flush_icache_range(unsigned long s, unsigned long e) { (void)s; (void)e; }\n"
                    "#endif\n"
                ),
                "asm/outercache.h": (
                    "#ifndef _MOCK_OUTERCACHE_H\n#define _MOCK_OUTERCACHE_H\n"
                    "void sp16_test_record(const char *ev);\n"
                    "#define outer_flush_all() sp16_test_record(\"outer_flush\")\n"
                    "#define outer_disable() sp16_test_record(\"outer_disable\")\n"
                    "#endif\n"
                ),
                "asm/system.h": (
                    "#ifndef _MOCK_ASM_SYSTEM_H\n#define _MOCK_ASM_SYSTEM_H\n"
                    "void sp16_test_record(const char *ev);\n"
                    "#define local_irq_disable() sp16_test_record(\"irq_off\")\n"
                    "#define local_fiq_disable() sp16_test_record(\"fiq_off\")\n"
                    "#define dsb() sp16_test_record(\"dsb\")\n"
                    "#define isb() sp16_test_record(\"isb\")\n"
                    "#define cpu_relax() do {} while (0)\n"
                    "#endif\n"
                ),
            }

            for rel_h, body in mock_headers.items():
                (inc / rel_h).parent.mkdir(parents=True, exist_ok=True)
                (inc / rel_h).write_text(body, encoding="utf-8", newline="\n")

            driver_c = sandbox / "ring0_driver.c"
            driver_c.write_text(
                textwrap.dedent(
                    """\
                    #include <stdint.h>
                    #include <stdio.h>
                    #include <string.h>
                    #include <linux/proc_fs.h>

                    struct proc_dir_entry g_mock_proc_entry = { NULL };
                    int num_registered_fb = 0;
                    struct fb_info *registered_fb[1] = { NULL };
                    const unsigned char sp16_kexec_trampoline_start[4] = { 0, 0, 0, 0 };
                    const unsigned char sp16_kexec_trampoline_end[4] = { 0, 0, 0, 0 };

                    typedef void (*sp16_setup_mm_fn_t)(char mode);
                    typedef void (*sp16_flush_cache_fn_t)(void);
                    typedef void (*sp16_trampoline_fn_t)(uint32_t args_phys);

                    int sp16_kexec_ram_init(void);
                    void sp16_kexec_ram_exit(void);
                    void sp16_kexec_ring0_quiesce_and_jump(
                        sp16_flush_cache_fn_t flush_fn,
                        sp16_setup_mm_fn_t setup_mm_fn,
                        sp16_trampoline_fn_t tramp_fn,
                        uint32_t args_phys);

                    static const char *g_events[32];
                    static size_t g_event_count = 0U;
                    static int g_queried_proc_fin = 0;
                    static char g_setup_mm_mode = (char)0x7F;
                    static uint32_t g_tramp_args_phys = 0U;

                    unsigned long kallsyms_lookup_name(const char *n)
                    {
                        if (n != NULL && strcmp(n, "cpu_v7_proc_fin") == 0) {
                            g_queried_proc_fin = 1;
                        }
                        return 0UL;
                    }

                    void sp16_test_record(const char *ev)
                    {
                        if (g_event_count < 32U) {
                            g_events[g_event_count++] = ev;
                        }
                    }

                    static void mock_flush(void) { sp16_test_record("l1_flush"); }
                    static void mock_setup_mm(char mode) { g_setup_mm_mode = mode; sp16_test_record("setup_mm"); }
                    static void mock_tramp(uint32_t args_phys) { g_tramp_args_phys = args_phys; sp16_test_record("tramp"); }

                    int main(void)
                    {
                        static const char *const expected[9] = {
                            "irq_off", "fiq_off", "setup_mm", "l1_flush", "outer_flush",
                            "outer_disable", "dsb", "isb", "tramp"
                        };
                        size_t i;

                        if (sp16_kexec_ram_init() != 0) {
                            fprintf(stderr, "sp16_kexec_ram_init failed\\n");
                            return 1;
                        }
                        sp16_kexec_ram_exit();
                        if (g_queried_proc_fin != 0) {
                            fprintf(stderr, "unexpected cpu_v7_proc_fin lookup\\n");
                            return 1;
                        }

                        sp16_kexec_ring0_quiesce_and_jump(
                            mock_flush, mock_setup_mm, mock_tramp, 0x16000000U);

                        if (g_setup_mm_mode != 0 || g_tramp_args_phys != 0x16000000U) {
                            fprintf(stderr, "bad args: mode=%d args_phys=0x%08x\\n",
                                    (int)g_setup_mm_mode, (unsigned int)g_tramp_args_phys);
                            return 1;
                        }
                        if (g_event_count != 9U) {
                            fprintf(stderr, "unexpected event count %lu\\n",
                                    (unsigned long)g_event_count);
                            return 1;
                        }
                        for (i = 0U; i < 9U; i++) {
                            if (strcmp(g_events[i], expected[i]) != 0) {
                                fprintf(stderr, "step %lu: got %s expected %s\\n",
                                        (unsigned long)i, g_events[i], expected[i]);
                                return 1;
                            }
                        }
                        printf("RING0_SEQUENCE_OK\\n");
                        return 0;
                    }
                    """
                ),
                encoding="utf-8",
                newline="\n",
            )
            bin_path = sandbox / "ring0_driver"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-DSP16_HOST_TEST",
                    f"-I{POSIX.to_posix(inc)}",
                    f"-I{POSIX.to_posix(LOADER_DIR)}",
                    f"-I{POSIX.to_posix(STUB_DIR)}",
                    POSIX.to_posix(LOADER_DIR / "kexec_validate.c"),
                    POSIX.to_posix(LOADER_DIR / "kexec_ram.c"),
                    POSIX.to_posix(driver_c),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(bin_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("RING0_SEQUENCE_OK", run_proc.stdout)

    def test_kexec_ram_wave7b_quiesce_va_to_phys_4mib_pad_and_no_dtb_r2_zero_c99(self) -> None:
        with robust_tempdir() as sandbox:
            inc = sandbox / "mock_inc"
            (inc / "linux").mkdir(parents=True)
            (inc / "asm").mkdir(parents=True)

            mock_headers = LOADER_MOCK_HEADERS

            for rel_h, body in mock_headers.items():
                (inc / rel_h).parent.mkdir(parents=True, exist_ok=True)
                (inc / rel_h).write_text(body, encoding="utf-8", newline="\n")

            mock_tramp_s = sandbox / "mock_tramp.S"
            mock_tramp_s.write_text(
                MOCK_TRAMP_S,
                encoding="utf-8",
                newline="\n",
            )

            harness_c = sandbox / "wave7b_handoff_harness.c"
            harness_c.write_text(
                textwrap.dedent(
                    """\
                    #include <setjmp.h>
                    #include <stdint.h>
                    #include <stdio.h>
                    #include <stdlib.h>
                    #include <string.h>

                    extern const unsigned char sp16_kexec_trampoline_start[];
                    extern const unsigned char sp16_kexec_trampoline_end[];

                    #include "kexec_ram.c"

                    struct proc_dir_entry g_mock_proc_entry = { NULL };
                    int num_registered_fb = 0;
                    struct fb_info *registered_fb[1] = { NULL };

                    static jmp_buf g_jmp_env;
                    static int g_abort_at_isb = 0;
                    static int g_abort_on_relax = 0;
                    static int g_relax_loops = 0;
                    static int g_queried_proc_fin = 0;
                    static char g_setup_mm_mode = (char)0x7F;
                    static uint32_t g_tramp_args_phys = 0U;

                    static const char *g_events[64];
                    static size_t g_event_count = 0U;

                    #define MOCK_ALLOC_CAP 512U
                    struct mock_alloc_slot {
                        void *raw;
                        void *aligned;
                        size_t size;
                    };
                    static struct mock_alloc_slot g_allocs[MOCK_ALLOC_CAP];

                    static uint32_t g_mmio_fec[1024];
                    static uint32_t g_mmio_usb[1024];
                    static uint32_t g_mmio_sdma[1024];
                    static uint32_t g_mmio_gpc[1024];
                    static uint32_t g_mmio_gpt1[1024];
                    static uint32_t g_mmio_scu[1024];
                    static uint32_t g_mmio_gicd[1024];
                    static uint32_t g_mmio_pl310[1024];
                    static uint32_t g_mmio_src[1024];
                    static uint32_t g_mmio_ccm[1024];
                    static uint32_t g_mmio_wdog[1024];
                    static uint32_t g_mmio_apbh[1024];
                    static int g_nand_present = 1, g_nand_refs = 0;
                    static unsigned int g_nand_suspends = 0U, g_nand_resumes = 0U;
                    /* What the flash is doing in one handoff. */
                    struct flash_fault {
                        int present;
                        uint32_t pending;          /* APBH channel 3 from the start */
                        unsigned int timeout;      /* requested watchdog seconds */
                        int no_wdog;               /* its registers do not map */
                        const char *thread;        /* flash thread with work at the start */
                        long state;
                        unsigned int idle_after;   /* sleeps until it has finished */
                        int at_suspend;            /* it wakes while the chip is suspended */
                        const char *late_thread;   /* it wakes once interrupts are masked */
                        int late_channel;          /* 1 to 16, gets work at the same moment */
                        const char *gone;          /* flash thread that is not there at the start */
                        int extra;                 /* one worker more than there are devices */
                        int no_devices;            /* the launcher counted none */
                        const char *lost_at_suspend;
                        const char *lost_late;     /* gone once interrupts are masked */
                    };
                    static struct flash_fault g_flash = { .present = 1 };
                    static int g_clk_refs = 0, g_clk_on = 0;
                    static unsigned int g_sleeps = 0U, g_bad_sleeps = 0U;
                    static unsigned int g_irq_saves = 0U, g_irq_restores = 0U;
                    static int g_rcu_depth = 0, g_unlocked_walks = 0;
                    /* The two busy processes are not flash threads by name. */
                    static struct task_struct g_tasks[] = {
                        { "init", 1 }, { "flush-ubifs_7_0", 0 }, { "kubi", 2 },
                        { "ubi_bgt0d", 1 }, { "ubifs_bgt0_0", 1 }, { "ubi_bgt1d", 1 }, { "spare", 1 },
                    };
                    static struct task_struct g_tasks_at_start[sizeof(g_tasks) / sizeof(g_tasks[0])];

                    static void rename_thread(const char *from, const char *to)
                    {
                        size_t i;

                        for (i = 0U; i < sizeof(g_tasks) / sizeof(g_tasks[0]); i++) {
                            if (from != NULL && strncmp(g_tasks[i].comm, from, strlen(from)) == 0) {
                                snprintf(g_tasks[i].comm, sizeof(g_tasks[i].comm), "%s", to);
                            }
                        }
                    }

                    static void set_thread(const char *name, long state)
                    {
                        size_t i;

                        for (i = 0U; i < sizeof(g_tasks) / sizeof(g_tasks[0]); i++) {
                            if (name != NULL && strcmp(g_tasks[i].comm, name) == 0) {
                                g_tasks[i].state = state;
                            }
                        }
                    }

                    void rcu_read_lock(void) { g_rcu_depth++; }
                    void rcu_read_unlock(void) { g_rcu_depth--; }

                    struct task_struct *sp16_test_next_task(struct task_struct *prev)
                    {
                        size_t next = prev == NULL ? 0U : (size_t)(prev - g_tasks) + 1U;

                        if (g_rcu_depth != 1) {
                            g_unlocked_walks++;
                        }
                        return next < sizeof(g_tasks) / sizeof(g_tasks[0]) ? &g_tasks[next] : NULL;
                    }

                    void msleep(unsigned int ms)
                    {
                        if (ms != 100U || g_rcu_depth != 0) {
                            g_bad_sleeps++;
                        }
                        g_sleeps++;
                        if (g_sleeps == g_flash.idle_after) {
                            set_thread(g_flash.thread, 1);
                        }
                    }

                    void local_irq_save_mock(void)
                    {
                        g_irq_saves++;
                        set_thread(g_flash.late_thread, 0);
                        rename_thread(g_flash.lost_late, "gone");
                        if (g_flash.late_channel) {
                            g_mmio_apbh[(0x140U + (unsigned int)(g_flash.late_channel - 1) * 0x70U) / 4U] =
                                0x00010000U;
                        }
                    }
                    void local_irq_restore_mock(void) { g_irq_restores++; }
                    static uint32_t g_mmio_anatop[1024];
                    static int g_sdma_reset_seen = 0;
                    static int g_poison_pages = 0;
                    static unsigned int g_page_alloc_calls = 0U;

                    void sp16_test_record(const char *ev)
                    {
                        if (g_event_count < 64U) {
                            g_events[g_event_count++] = ev;
                        }
                    }

                    void sp16_test_on_isb(void)
                    {
                        if (g_abort_at_isb) {
                            longjmp(g_jmp_env, 1);
                        }
                    }

                    void sp16_test_on_cpu_relax(void)
                    {
                        g_relax_loops++;
                        if (g_abort_on_relax) {
                            longjmp(g_jmp_env, 2);
                        }
                    }

                    static void mock_flush(void) { sp16_test_record("l1_flush"); }
                    static void mock_setup_mm(char mode) { g_setup_mm_mode = mode; sp16_test_record("setup_mm"); }
                    static void mock_tramp(uint32_t phys) { g_tramp_args_phys = phys; sp16_test_record("tramp"); }

                    unsigned long kallsyms_lookup_name(const char *n)
                    {
                        if (n == NULL) {
                            return 0UL;
                        }
                        if (strcmp(n, "cpu_v7_proc_fin") == 0) {
                            g_queried_proc_fin = 1;
                            return 0UL;
                        }
                        if (strcmp(n, "setup_mm_for_reboot") == 0) {
                            return (unsigned long)mock_setup_mm;
                        }
                        if (strcmp(n, "v7_flush_kern_cache_all") == 0) {
                            return (unsigned long)mock_flush;
                        }
                        return 0UL;
                    }

                    unsigned long mock_get_free_pages(unsigned int g, unsigned int o)
                    {
                        size_t sz;
                        size_t i;
                        uint8_t *raw;
                        uintptr_t addr;

                        g_page_alloc_calls++;
                        sz = (size_t)PAGE_SIZE << o;
                        raw =(uint8_t *)calloc(1U, sz + PAGE_SIZE);
                        if (raw == NULL) {
                            return 0UL;
                        }
                        /* A real allocator hands out old contents unless asked to clear. */
                        if (g_poison_pages && (g & __GFP_ZERO) == 0U) {
                            memset(raw, 0xD0, sz + PAGE_SIZE);
                        }
                        addr = ((uintptr_t)raw + (PAGE_SIZE - 1U)) & ~((uintptr_t)(PAGE_SIZE - 1U));
                        for (i = 0U; i < MOCK_ALLOC_CAP; i++) {
                            if (g_allocs[i].raw == NULL) {
                                g_allocs[i].raw = raw;
                                g_allocs[i].aligned = (void *)addr;
                                g_allocs[i].size = sz;
                                return (unsigned long)addr;
                            }
                        }
                        free(raw);
                        return 0UL;
                    }

                    void mock_free_pages(unsigned long va, unsigned int o)
                    {
                        size_t i;
                        (void)o;
                        for (i = 0U; i < MOCK_ALLOC_CAP; i++) {
                            if (g_allocs[i].aligned == (void *)va) {
                                free(g_allocs[i].raw);
                                g_allocs[i].raw = NULL;
                                g_allocs[i].aligned = NULL;
                                return;
                            }
                        }
                    }

                    static void free_all_mock_allocs(void)
                    {
                        size_t i;
                        for (i = 0U; i < MOCK_ALLOC_CAP; i++) {
                            if (g_allocs[i].raw != NULL) {
                                free(g_allocs[i].raw);
                                g_allocs[i].raw = NULL;
                                g_allocs[i].aligned = NULL;
                            }
                        }
                    }

                    static int mock_nand_suspend(struct mtd_info *mtd)
                    {
                        (void)mtd;
                        g_nand_suspends++;
                        rename_thread(g_flash.lost_at_suspend, "gone");
                        if (g_flash.at_suspend) {
                            set_thread("ubi_bgt0d", 0);
                        }
                        return 0;
                    }
                    static void mock_nand_resume(struct mtd_info *mtd) { (void)mtd; g_nand_resumes++; }
                    static struct mtd_info g_mock_nand = { MTD_NANDFLASH, mock_nand_suspend, mock_nand_resume };

                    struct mtd_info *get_mtd_device(struct mtd_info *mtd, int num)
                    {
                        if (mtd != NULL || num != 0 || !g_nand_present) {
                            return NULL;
                        }
                        g_nand_refs++;
                        return &g_mock_nand;
                    }
                    void put_mtd_device(struct mtd_info *mtd) { (void)mtd; g_nand_refs--; }

                    static struct clk g_mock_clk;
                    struct clk *clk_get(struct device *dev, const char *id)
                    {
                        if (dev != NULL || strcmp(id, "mxs-dma-apbh") != 0) {
                            return NULL;
                        }
                        g_clk_refs++;
                        return &g_mock_clk;
                    }
                    int clk_enable(struct clk *clk) { (void)clk; g_clk_on++; return 0; }
                    void clk_disable(struct clk *clk) { (void)clk; g_clk_on--; }
                    void clk_put(struct clk *clk) { (void)clk; g_clk_refs--; }
                    void udelay(unsigned long us) { (void)us; }

                    static uint32_t g_mmio_usdhc[SP16_USDHC_COUNT][1024];

                    void *mock_ioremap(unsigned long p, size_t s)
                    {
                        switch (p) {
                            case SP16_FEC0_PHYS:     return g_mmio_fec;
                            case SP16_USB_PHYS:      return g_mmio_usb;
                            case SP16_SDMA_PHYS:     return g_mmio_sdma;
                            case SP16_GPC_PHYS:      return g_mmio_gpc;
                            case SP16_GPT1_PHYS:     return g_mmio_gpt1;
                            case SP16_SCU_PHYS:      return g_mmio_scu;
                            case SP16_GIC_DIST_PHYS: return g_mmio_gicd;
                            case SP16_PL310_PHYS:    return g_mmio_pl310;
                            case SP16_SRC_PHYS:      return g_mmio_src;
                            case SP16_CCM_PHYS:      return g_mmio_ccm;
                            case SP16_ANATOP_PHYS:   return g_mmio_anatop;
                            case SP16_IMX2_WDT_PHYS: return g_flash.no_wdog ? NULL : g_mmio_wdog;
                            case SP16_APBH_PHYS:     return g_mmio_apbh;
                            default:
                                for (s = 0U; s < SP16_USDHC_COUNT; s++) {
                                    if (p == SP16_USDHC_PHYS(s)) {
                                        return g_mmio_usdhc[s];
                                    }
                                }
                                return NULL;
                        }
                    }

                    void mock_iounmap(void *p) { (void)p; }

                    u32 mock_readl(const volatile void *p)
                    {
                        return *(const volatile uint32_t *)p;
                    }

                    void mock_writel(u32 v, volatile void *p)
                    {
                        volatile uint32_t *reg = (volatile uint32_t *)p;
                        mock_mmio_writes++;
                        if (reg == &g_mmio_fec[SP16_FEC_ECR / 4U] && (v & SP16_FEC_ECR_RESET) != 0U) {
                            *reg = v & ~SP16_FEC_ECR_RESET;
                            return;
                        }
                        if (reg == &g_mmio_sdma[SP16_SDMA_RESET / 4U] && (v & 1U) != 0U) {
                            g_sdma_reset_seen = 1;
                            *reg = 0U;
                            return;
                        }
                        /* Event and channel status bits are cleared by writing ones. */
                        if (reg == &g_mmio_fec[SP16_FEC_EIR / 4U] ||
                            reg == &g_mmio_sdma[SP16_SDMA_STATSTOP / 4U]) {
                            *reg &= ~v;
                            return;
                        }
                        /* A graceful stop is reported once the last frame is out. */
                        if (reg == &g_mmio_fec[SP16_FEC_TCR / 4U] && (v & SP16_FEC_TCR_GTS) != 0U) {
                            g_mmio_fec[SP16_FEC_EIR / 4U] |= SP16_FEC_EIR_GRA;
                        }
                        /* A flush empties the device endpoints and then clears itself. */
                        if (reg == &g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_ENDPTFLUSH) / 4U]) {
                            g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_ENDPTSTAT) / 4U] = 0U;
                            g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_ENDPTPRIME) / 4U] = 0U;
                            v = 0U;
                        }
                        *reg = v;
                        if (reg == &g_mmio_ccm[SP16_CCM_CLPCR / 4U]) {
                            sp16_test_record("quiesce_silicon");
                        } else if (reg == &g_mmio_pl310[SP16_PL310_INTR_CLEAR / 4U]) {
                            sp16_test_record("pl310_clear_intr");
                        }
                    }

                    static void reset_mmio_banks(void)
                    {
                        memset(g_mmio_fec, 0, sizeof(g_mmio_fec));
                        memset(g_mmio_usb, 0, sizeof(g_mmio_usb));
                        memset(g_mmio_sdma, 0, sizeof(g_mmio_sdma));
                        memset(g_mmio_gpc, 0, sizeof(g_mmio_gpc));
                        memset(g_mmio_gpt1, 0, sizeof(g_mmio_gpt1));
                        memset(g_mmio_scu, 0, sizeof(g_mmio_scu));
                        memset(g_mmio_gicd, 0, sizeof(g_mmio_gicd));
                        memset(g_mmio_pl310, 0, sizeof(g_mmio_pl310));
                        memset(g_mmio_src, 0, sizeof(g_mmio_src));
                        memset(g_mmio_ccm, 0, sizeof(g_mmio_ccm));
                        memset(g_mmio_anatop, 0, sizeof(g_mmio_anatop));
                        memset(g_mmio_wdog, 0, sizeof(g_mmio_wdog));
                        memset(g_mmio_apbh, 0, sizeof(g_mmio_apbh));
                        memset(g_mmio_usdhc, 0, sizeof(g_mmio_usdhc));
                        /* A handoff that reached the jump keeps the flash held. */
                        g_nand = NULL;
                        g_apbh_clk = NULL;
                        g_clk_refs = 0;
                        g_clk_on = 0;
                        g_nand_present = g_flash.present;
                        g_mmio_apbh[(0x140U + 3U * 0x70U) / 4U] = g_flash.pending;
                        /* Set once the module is up, like the other faults. */
                        wdt_timeout_sec = g_flash.timeout;
                        if (g_tasks_at_start[0].comm[0] == '\\0') {
                            memcpy(g_tasks_at_start, g_tasks, sizeof(g_tasks));
                        }
                        memcpy(g_tasks, g_tasks_at_start, sizeof(g_tasks));
                        ubi_devices = g_flash.no_devices ? 0U : 2U;
                        rename_thread(g_flash.gone, "gone");
                        rename_thread(g_flash.extra ? "spare" : NULL, "ubi_bgt2d");
                        set_thread(g_flash.thread, g_flash.state);
                        g_sleeps = 0U;
                        g_bad_sleeps = 0U;
                        g_irq_saves = 0U;
                        g_irq_restores = 0U;
                        g_unlocked_walks = 0;
                        g_nand_refs = 0;
                        g_nand_suspends = 0U;
                        g_nand_resumes = 0U;
                        g_sdma_reset_seen = 0;

                        g_mmio_ccm[SP16_CCM_CCGR1 / 4U] = SP16_CCM_CCGR1_ENET_MASK | SP16_CCM_CCGR1_GPT_MASK;
                        g_mmio_ccm[SP16_CCM_CCGR5 / 4U] = SP16_CCM_CCGR5_SDMA_MASK;
                        g_mmio_ccm[SP16_CCM_CCGR6 / 4U] = SP16_CCM_CCGR6_USBOH3_MASK;
                        g_mmio_ccm[SP16_CCM_CLPCR / 4U] = 0xFFFFFFFFU;
                        g_mmio_fec[SP16_FEC_EIMR / 4U] = 0xFFFFFFFFU;
                        g_mmio_fec[SP16_FEC_ECR / 4U] = 0x00000002U;
                        g_mmio_usb[(SP16_USBH1_OFF + SP16_USB_USBINTR) / 4U] = 0xFFFFFFFFU;
                        g_mmio_usb[(SP16_USBH1_OFF + SP16_USB_USBCMD) / 4U] = 0x3FU;
                        g_mmio_usb[(SP16_USBH1_OFF + SP16_USB_USBMODE) / 4U] = SP16_USB_USBMODE_HOST;
                        g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_USBMODE) / 4U] = SP16_USB_USBMODE_DEVICE;
                        g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_ENDPTSTAT) / 4U] = 0x00010001U;
                        g_mmio_usb[(SP16_USBH1_OFF + SP16_USB_USBSTS) / 4U] = SP16_USB_USBSTS_HCH;
                        g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_USBINTR) / 4U] = 0xFFFFFFFFU;
                        g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_USBCMD) / 4U] = 0x3FU;
                        g_mmio_usb[(SP16_USB_OTG_OFF + SP16_USB_USBSTS) / 4U] = SP16_USB_USBSTS_HCH;
                        g_mmio_gpt1[SP16_GPT_IR / 4U] = 0x3FU;
                        g_mmio_gpt1[SP16_GPT_CR / 4U] = 0x0FU;
                        g_mmio_gicd[SP16_GIC_DIST_CTRL / 4U] = 1U;
                        g_mmio_gicd[SP16_GIC_DIST_CTR / 4U] = 3U;
                        g_mmio_scu[(SP16_GICC_OFF + SP16_GICC_IAR) / 4U] = SP16_GICC_SPURIOUS_IRQ;
                        g_mmio_scu[(SP16_GICC_OFF + SP16_GICC_CTLR) / 4U] = 1U;
                        g_mmio_scu[SP16_SCU_CPU_STATUS / 4U] = 0xFFU;
                        g_mmio_src[SP16_SRC_SCR / 4U] = SP16_SRC_SCR_CORE1_3_ENABLE | 0x00000015U;
                        g_mmio_src[SP16_SRC_GPR3 / 4U] = 0xDEADBEEFU;
                    }

                    /*FDT_BUILDER*/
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

                    static const struct sp16_kexec_trampoline_args *find_tramp_args(void)
                    {
                        size_t i;
                        for (i = 0U; i < MOCK_ALLOC_CAP; i++) {
                            if (g_allocs[i].aligned != NULL) {
                                const struct sp16_kexec_trampoline_args *cand =
                                    (const struct sp16_kexec_trampoline_args *)g_allocs[i].aligned;
                                if (cand->magic == SP16_KEXEC_TRAMPOLINE_MAGIC) {
                                    return cand;
                                }
                            }
                        }
                        return NULL;
                    }

                    static void build_minimal_dtb(uint8_t *buf, size_t *out_len)
                    {
                        memset(buf, 0, 76U);
                        put_be32(buf, SP16_FDT_MAGIC);
                        put_be32(buf + 4U, 76U);
                        put_be32(buf + 8U, 56U);
                        put_be32(buf + 12U, 72U);
                        put_be32(buf + 16U, 40U);
                        put_be32(buf + 20U, 17U);
                        put_be32(buf + 24U, 16U);
                        put_be32(buf + 28U, 0U);
                        put_be32(buf + 32U, 4U);
                        put_be32(buf + 36U, 16U);
                        put_be32(buf + 56U, 0x00000001U);
                        put_be32(buf + 64U, 0x00000002U);
                        put_be32(buf + 68U, 0x00000009U);
                        *out_len = 76U;
                    }

                    /*ZIMAGE_HEADER*/

                    #define HANDOFF_REACHED_ISB 0x7FFF

                    /* Run the handoff on a staged image. Reports page allocations it made. */
                    static int run_handoff(const uint8_t *img, size_t len, unsigned long la,
                                           unsigned int *calls_out)
                    {
                        int rc;

                        load_addr = la;
                        atags_addr = 0UL;
                        if (sp16_kexec_ram_init() != 0) {
                            return -9999;
                        }
                        if (sp16_pack_buffer_pages(&g_state.image, img, len) != 0) {
                            return -9998;
                        }
                        reset_mmio_banks();
                        g_page_alloc_calls = 0U;
                        g_abort_at_isb = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            rc = sp16_kexec_execute_handoff();
                        } else {
                            rc = HANDOFF_REACHED_ISB;
                        }
                        g_abort_at_isb = 0;
                        *calls_out = g_page_alloc_calls;
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();
                        return rc;
                    }

                    static int check_case(const char *name, const uint8_t *img, size_t len,
                                          unsigned long la, int want, int want_no_alloc)
                    {
                        unsigned int calls = 0U;
                        int got = run_handoff(img, len, la, &calls);

                        if (got != want || (want_no_alloc && calls != 0U)) {
                            fprintf(stderr, "%s: rc=%d (want %d) page allocs=%u\\n",
                                    name, got, want, calls);
                            return 1;
                        }
                        return 0;
                    }

                    /* The SP-16 handoff with the flash stopped, or refusing to stop. */
                    static int check_flash_hold(const uint8_t *img, size_t len)
                    {
                        static const struct {
                            const char *name;
                            struct flash_fault fault;
                            int want;
                            unsigned int sleeps;
                            unsigned int stops;
                            unsigned int masks; /* times interrupts were masked */
                        } cases[] = {
                            { "no NAND", { .present = 0 }, -ENODEV, 0U, 0U, 0U },
                            { "DMA has work", { .present = 1, .pending = 0x00010000U }, -EBUSY, 0U, 1U, 0U },
                            /* A block that does not map refuses before the flash is held. */
                            { "no watchdog registers", { .present = 1, .timeout = 60U, .no_wdog = 1 },
                              -ENOMEM, 0U, 0U, 0U },
                            { "held to the jump", { .present = 1 }, HANDOFF_REACHED_ISB, 0U, 1U, 1U },
                            { "armed and held to the jump", { .present = 1, .timeout = 60U },
                              HANDOFF_REACHED_ISB, 0U, 1U, 1U },
                            { "ubi running", { .present = 1, .thread = "ubi_bgt0d", .state = 0 },
                              -EBUSY, 50U, 0U, 0U },
                            { "ubi uninterruptible", { .present = 1, .thread = "ubi_bgt0d", .state = 2 },
                              -EBUSY, 50U, 0U, 0U },
                            { "ubifs running", { .present = 1, .thread = "ubifs_bgt0_0", .state = 0 },
                              -EBUSY, 50U, 0U, 0U },
                            { "ubifs uninterruptible", { .present = 1, .thread = "ubifs_bgt0_0", .state = 2 },
                              -EBUSY, 50U, 0U, 0U },
                            { "idle after one sleep",
                              { .present = 1, .thread = "ubi_bgt0d", .state = 0, .idle_after = 1U },
                              HANDOFF_REACHED_ISB, 1U, 1U, 1U },
                            { "idle after the last sleep",
                              { .present = 1, .thread = "ubifs_bgt0_0", .state = 2, .idle_after = 50U },
                              HANDOFF_REACHED_ISB, 50U, 1U, 1U },
                            { "wakes during the suspend", { .present = 1, .at_suspend = 1 },
                              -EBUSY, 0U, 1U, 0U },
                            { "ubi wakes before the jump",
                              { .present = 1, .timeout = 60U, .late_thread = "ubi_bgt0d" },
                              -EBUSY, 0U, 1U, 1U },
                            { "ubifs wakes before the jump",
                              { .present = 1, .timeout = 60U, .late_thread = "ubifs_bgt0_0" },
                              -EBUSY, 0U, 1U, 1U },
                            /* Every attached device has its worker, or nothing can be trusted. */
                            { "one ubi worker missing", { .present = 1, .gone = "ubi_bgt1d" },
                              -ESRCH, 0U, 0U, 0U },
                            { "one ubi worker too many", { .present = 1, .extra = 1 }, -ESRCH, 0U, 0U, 0U },
                            { "no device counted", { .present = 1, .no_devices = 1 }, -ESRCH, 0U, 0U, 0U },
                            { "no device and no worker", { .present = 1, .no_devices = 1, .gone = "ubi_bgt" },
                              -ESRCH, 0U, 0U, 0U },
                            { "a worker missing beside a busy one",
                              { .present = 1, .gone = "ubi_bgt1d", .thread = "ubi_bgt0d", .state = 0 },
                              -ESRCH, 0U, 0U, 0U },
                            { "second ubi running", { .present = 1, .thread = "ubi_bgt1d", .state = 0 },
                              -EBUSY, 50U, 0U, 0U },
                            { "no ubifs thread", { .present = 1, .gone = "ubifs_bgt0_0" },
                              HANDOFF_REACHED_ISB, 0U, 1U, 1U },
                            { "a worker lost during the suspend",
                              { .present = 1, .lost_at_suspend = "ubi_bgt1d" }, -ESRCH, 0U, 1U, 0U },
                            { "a worker lost before the jump",
                              { .present = 1, .timeout = 60U, .lost_late = "ubi_bgt0d" }, -ESRCH, 0U, 1U, 1U },
                            { "first channel gets work", { .present = 1, .timeout = 60U, .late_channel = 1 },
                              -EBUSY, 0U, 1U, 1U },
                            { "last channel gets work", { .present = 1, .timeout = 60U, .late_channel = 16 },
                              -EBUSY, 0U, 1U, 1U },
                        };
                        unsigned int calls = 0U;
                        size_t i;

                        for (i = 0U; i < sizeof(cases) / sizeof(cases[0]); i++) {
                            int jumped = cases[i].want == HANDOFF_REACHED_ISB;
                            unsigned int writes;
                            int got;

                            /* run_handoff() resets the banks, so the faults are set through the hook. */
                            g_flash = cases[i].fault;
                            writes = mock_mmio_writes;
                            got = run_handoff(img, len, 0x12000000UL, &calls);
                            writes = mock_mmio_writes - writes;
                            if (got != cases[i].want || g_nand_suspends != cases[i].stops ||
                                g_nand_resumes != (jumped ? 0U : cases[i].stops) ||
                                g_nand_refs != (jumped ? 1 : 0) ||
                                g_clk_refs != (jumped ? 1 : 0) || g_clk_on != (jumped ? 1 : 0) ||
                                g_sleeps != cases[i].sleeps || g_bad_sleeps != 0U ||
                                g_rcu_depth != 0 || g_unlocked_walks != 0 ||
                                g_irq_saves != cases[i].masks ||
                                g_irq_restores != (jumped ? 0U : cases[i].masks) ||
                                /* A refusal arms no watchdog and stops no controller. */
                                (!jumped && writes != 0U)) {
                                fprintf(stderr, "%s: rc=%d suspends=%u resumes=%u refs=%d clk=%d/%d "
                                        "sleeps=%u/%u rcu=%d/%d irq=%u/%u writes=%u\\n",
                                        cases[i].name, got, g_nand_suspends, g_nand_resumes,
                                        g_nand_refs, g_clk_refs, g_clk_on, g_sleeps, g_bad_sleeps,
                                        g_rcu_depth, g_unlocked_walks, g_irq_saves, g_irq_restores,
                                        writes);
                                return 1;
                            }
                        }
                        g_flash = (struct flash_fault){ .present = 1 };
                        wdt_timeout_sec = 0U;
                        return 0;
                    }

                    /* The host address behind a chunk's physical source, or NULL. */
                    static const uint8_t *chunk_va(uint32_t phys, size_t len)
                    {
                        size_t i;

                        for (i = 0U; i < MOCK_ALLOC_CAP; i++) {
                            if (g_allocs[i].aligned != NULL) {
                                uint32_t off = phys - sp16_va_to_phys(g_allocs[i].aligned);

                                if (off < g_allocs[i].size && len <= g_allocs[i].size - off) {
                                    return (const uint8_t *)g_allocs[i].aligned + off;
                                }
                            }
                        }
                        return NULL;
                    }

                    #define SIM_LOAD 0x12000000U
                    #define SIM_BYTES 0x00500000U
                    #define SIM_SCRATCH 0x00400000U
                    #define SIM_INITRD_BYTES 6000U

                    /*
                     * Stage the payloads, run the handoff and replay its chunk list onto RAM
                     * that is full of old device tree magic. `header` is the zImage's own size.
                     */
                    static int check_replay(const char *name, const uint8_t *img, size_t img_len,
                                            uint32_t header, const uint8_t *dtb, size_t dtb_bytes,
                                            const uint8_t *tree, size_t tree_len, int with_initrd)
                    {
                        const uint32_t clear = SIM_LOAD + header;
                        const struct sp16_kexec_trampoline_args *args;
                        const struct sp16_kexec_chunk *chunks;
                        static uint8_t initrd[SIM_INITRD_BYTES];
                        uint8_t *ram = NULL;
                        uint8_t expect[4096];
                        size_t expect_len = 0U;
                        size_t quiesce_at = 0U;
                        uint32_t image_len = (dtb_bytes || tree_len) && img_len - header >= 40U
                                                 ? header : (uint32_t)img_len;
                        uint32_t dtb_at = ((image_len + 4095U) & ~4095U) + SIM_SCRATCH;
                        uint32_t initrd_at = dtb_at + (tree_len ? 8192U : 0U);
                        size_t i;
                        unsigned int clears = 0U;
                        int last_cover = -1;
                        int clear_at = -1;
                        int failed = 1;
                        int rc;

                        for (i = 0U; i < sizeof(initrd); i++) {
                            initrd[i] = (uint8_t)(i * 7U + 1U);
                        }
                        load_addr = SIM_LOAD;
                        atags_addr = 0UL;
                        if (sp16_kexec_ram_init() != 0 ||
                            sp16_pack_buffer_pages(&g_state.image, img, img_len) != 0 ||
                            (dtb_bytes && sp16_pack_buffer_pages(&g_state.dtb, dtb, dtb_bytes) != 0) ||
                            (with_initrd && sp16_pack_buffer_pages(&g_state.initrd, initrd, sizeof(initrd)) != 0)) {
                            fprintf(stderr, "%s: staging failed\\n", name);
                            return 1;
                        }
                        reset_mmio_banks();
                        g_poison_pages = 1;
                        g_abort_at_isb = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            rc = sp16_kexec_execute_handoff();
                            fprintf(stderr, "%s: handoff returned %d\\n", name, rc);
                            goto out;
                        }
                        args = find_tramp_args();
                        if (args == NULL) {
                            fprintf(stderr, "%s: no trampoline arguments\\n", name);
                            goto out;
                        }
                        chunks = (const struct sp16_kexec_chunk *)chunk_va(
                            args->chunks_phys, args->chunk_count * sizeof(*chunks));
                        ram = (uint8_t *)malloc(SIM_BYTES);
                        if (chunks == NULL || ram == NULL) {
                            fprintf(stderr, "%s: no chunk list\\n", name);
                            goto out;
                        }
                        for (i = 0U; i < SIM_BYTES; i += 4U) {
                            put_be32(ram + i, SP16_FDT_MAGIC);
                        }
                        for (i = 0U; i < args->chunk_count; i++) {
                            size_t bytes = (size_t)chunks[i].word_count * 4U;
                            uint32_t off = chunks[i].phys_dst - SIM_LOAD;
                            const uint8_t *src = chunk_va(chunks[i].phys_src, bytes);

                            if (src == NULL || off >= SIM_BYTES || bytes > SIM_BYTES - off) {
                                fprintf(stderr, "%s: chunk %lu is out of range\\n", name, (unsigned long)i);
                                goto out;
                            }
                            if (chunks[i].phys_dst <= clear && clear - chunks[i].phys_dst < bytes) {
                                last_cover = (int)i;
                            }
                            if (chunks[i].phys_dst == clear && chunks[i].word_count == 1U &&
                                sp16_be32(src) == 0U) {
                                clears++;
                                clear_at = (int)i;
                                /* The source must survive the copies that come before it. */
                                if (chunks[i].phys_src - SIM_LOAD < SIM_BYTES) {
                                    fprintf(stderr, "%s: the clearing source is inside the copy\\n", name);
                                    goto out;
                                }
                            }
                            memcpy(ram + off, src, bytes);
                        }
                        if (clears != 1U || last_cover != clear_at) {
                            fprintf(stderr, "%s: clearing chunks=%u at %d, last write there by %d\\n",
                                    name, clears, clear_at, last_cover);
                            goto out;
                        }
                        if (sp16_be32(ram + header) != 0U) {
                            fprintf(stderr, "%s: the word after the zImage is not zero\\n", name);
                            goto out;
                        }
                        /* The zImage is whole. So is any tail kept with it, apart from the word. */
                        if (memcmp(ram, img, header) != 0 ||
                            (image_len > header + 4U &&
                             memcmp(ram + header + 4U, img + header + 4U, image_len - header - 4U) != 0)) {
                            fprintf(stderr, "%s: image bytes differ\\n", name);
                            goto out;
                        }
                        if (tree_len) {
                            memcpy(expect, tree, tree_len);
                            expect_len = tree_len;
                            if (sp16_fdt_patch_chosen(expect, sizeof(expect), &expect_len, g_state.bootargs,
                                                      with_initrd ? SIM_LOAD + initrd_at : 0U,
                                                      with_initrd ? SIM_LOAD + initrd_at + SIM_INITRD_BYTES : 0U) != 0 ||
                                (quiesce_at = sp16_kexec_find_quiesce(expect, expect_len)) == 0U) {
                                fprintf(stderr, "%s: no shutdown result word\\n", name);
                                goto out;
                            }
                            /* Every simulated part stops, so the result is filled in as zero. */
                            memcpy(expect + quiesce_at, "00000000", 8U);
                            if (args->r2_val != SIM_LOAD + dtb_at ||
                                memcmp(ram + dtb_at, expect, expect_len) != 0) {
                                fprintf(stderr, "%s: device tree differs\\n", name);
                                goto out;
                            }
                        } else if (args->r2_val != 0U) {
                            fprintf(stderr, "%s: r2 set with no tree\\n", name);
                            goto out;
                        }
                        if (with_initrd && memcmp(ram + initrd_at, initrd, sizeof(initrd)) != 0) {
                            fprintf(stderr, "%s: initrd differs\\n", name);
                            goto out;
                        }
                        failed = 0;
                    out:
                        g_abort_at_isb = 0;
                        g_poison_pages = 0;
                        free(ram);
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();
                        return failed;
                    }

                    static void make_sized_zimage(uint8_t *buf, size_t len, uint32_t header)
                    {
                        size_t i;

                        for (i = 4096U; i < len; i++) {
                            buf[i] = (uint8_t)(i * 5U + 3U);
                        }
                        make_zimage_header(buf, 0x00800000U, 0x00100000U, 0x8000U);
                        put_le32(buf + 0x2CU, header);
                    }

                    static int test_tail_word(void)
                    {
                        static uint8_t img[12288];
                        uint8_t tree[512];
                        size_t tree_len;
                        struct fb_tree t;
                        int with_initrd;
                        int failed = 0;

                        fb_root(&t);
                        fb_memory(&t, (const uint32_t[]){0x10000000U, 0x40000000U}, 2U);
                        tree_len = fb_finish(&t, tree);

                        for (with_initrd = 0; with_initrd <= 1; with_initrd++) {
                            make_sized_zimage(img, 4096U, 4096U);
                            failed |= check_replay("separate tree", img, 4096U, 4096U,
                                                   tree, tree_len, tree, tree_len, with_initrd);
                            failed |= check_replay("no tree", img, 4096U, 4096U,
                                                   NULL, 0U, NULL, 0U, with_initrd);
                            memcpy(img + 4096U, tree, tree_len);
                            failed |= check_replay("appended tree", img, 4096U + tree_len, 4096U,
                                                   NULL, 0U, tree, tree_len, with_initrd);
                            failed |= check_replay("separate tree over an appended one", img, 4096U + tree_len, 4096U,
                                                   tree, tree_len, tree, tree_len, with_initrd);
                            /* Under a word of tail is copied with the image, then cleared. */
                            make_sized_zimage(img, sizeof(img), 4096U);
                            failed |= check_replay("tail under a word", img, 4099U, 4096U,
                                                   NULL, 0U, NULL, 0U, with_initrd);
                            failed |= check_replay("tail under a word, separate tree", img, 4099U, 4096U,
                                                   tree, tree_len, tree, tree_len, with_initrd);
                            make_sized_zimage(img, sizeof(img), 4092U);
                            failed |= check_replay("end inside a page", img, 4092U, 4092U,
                                                   NULL, 0U, NULL, 0U, with_initrd);
                            make_sized_zimage(img, 8192U, 8192U);
                            failed |= check_replay("two pages", img, 8192U, 8192U,
                                                   tree, tree_len, tree, tree_len, with_initrd);
                        }
                        return failed;
                    }

                    /* A separate tree through the whole handoff, run like run_handoff(). */
                    static int check_tree_case(const char *name, const uint8_t *img, size_t img_len,
                                               const uint8_t *dtb, size_t dtb_bytes, int want)
                    {
                        int rc;
                        int failed;

                        load_addr = SIM_LOAD;
                        atags_addr = 0UL;
                        if (sp16_kexec_ram_init() != 0 ||
                            sp16_pack_buffer_pages(&g_state.image, img, img_len) != 0 ||
                            (dtb_bytes && sp16_pack_buffer_pages(&g_state.dtb, dtb, dtb_bytes) != 0)) {
                            return 1;
                        }
                        reset_mmio_banks();
                        g_page_alloc_calls = 0U;
                        g_abort_at_isb = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            rc = sp16_kexec_execute_handoff();
                        } else {
                            rc = HANDOFF_REACHED_ISB;
                        }
                        g_abort_at_isb = 0;
                        failed = rc != want || (want != HANDOFF_REACHED_ISB && g_page_alloc_calls != 0U);
                        if (failed) {
                            fprintf(stderr, "%s: rc=%d (want %d) page allocs=%u\\n", name, rc, want,
                                    g_page_alloc_calls);
                        }
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();
                        return failed;
                    }

                    static int test_refusals(void)
                    {
                        static uint8_t img[8192];
                        uint8_t tree[512];
                        size_t tree_len;
                        struct fb_tree t;
                        uint32_t end;
                        int covers;
                        int failed = 0;

                        for (end = 4093U; end <= 4095U; end++) {
                            make_sized_zimage(img, 4096U, end);
                            failed |= check_case("unaligned zImage", img, 4096U, SIM_LOAD, -EINVAL, 1);
                            build_minimal_dtb(img + end, &tree_len);
                            failed |= check_case("unaligned zImage with a tree", img, end + tree_len,
                                                 SIM_LOAD, -EINVAL, 1);
                        }

                        for (covers = 0; covers <= 1; covers++) {
                            const uint32_t base = covers ? 0x10000000U : 0x40000000U;
                            const int want = covers ? HANDOFF_REACHED_ISB : -EINVAL;

                            fb_root(&t);
                            fb_memory(&t, (const uint32_t[]){base, 0x10000000U}, 2U);
                            tree_len = fb_finish(&t, tree);
                            make_sized_zimage(img, 4096U, 4096U);
                            failed |= check_tree_case("separate tree memory", img, 4096U, tree, tree_len, want);
                            memcpy(img + 4096U, tree, tree_len);
                            failed |= check_tree_case("appended tree memory", img, 4096U + tree_len, NULL, 0U, want);
                        }
                        return failed;
                    }

                    int main(void)
                    {
                        static const char *const expected_seq[11] = {
                            "irq_off", "fiq_off", "quiesce_silicon", "setup_mm",
                            "l1_flush", "outer_flush", "outer_disable",
                            "pl310_clear_intr", "dsb", "isb", "tramp"
                        };
                        uint8_t zimg_only[4096];
                        uint8_t zimg_with_dtb[4096 + 76];
                        size_t dtb_len;
                        size_t i;
                        const struct sp16_kexec_trampoline_args *targs;
                        int rc;

                        /* 1. Verify VMSPLIT_2G sp16_va_to_phys mapping */
                        if (sp16_va_to_phys((void *)(unsigned long)0x80000000UL) != 0x10000000U ||
                            sp16_va_to_phys((void *)(unsigned long)0x82001000UL) != 0x12001000U ||
                            sp16_va_to_phys((void *)(unsigned long)0xBF000000UL) != 0x4F000000U) {
                            fprintf(stderr, "VMSPLIT_2G sp16_va_to_phys mismatch\\n");
                            return 1;
                        }

                        /* 2. Verify full ring0 silicon quiesce + jump order & MMIO writes */
                        reset_mmio_banks();
                        sp16_map_quiesce_mmio();
                        g_event_count = 0U;
                        g_setup_mm_mode = (char)0x7F;
                        g_tramp_args_phys = 0U;
                        g_abort_at_isb = 0;
                        g_abort_on_relax = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            sp16_kexec_ring0_quiesce_and_jump(
                                mock_flush, mock_setup_mm, mock_tramp, 0x16000000U);
                            fprintf(stderr, "expected cpu_relax longjmp\\n");
                            return 1;
                        }
                        g_abort_on_relax = 0;
                        if (g_setup_mm_mode != 0 || g_tramp_args_phys != 0x16000000U) {
                            fprintf(stderr, "ring0 args mismatch\\n");
                            return 1;
                        }
                        if (g_event_count != 11U) {
                            fprintf(stderr, "unexpected event_count=%lu\\n",
                                    (unsigned long)g_event_count);
                            return 1;
                        }
                        for (i = 0U; i < 11U; i++) {
                            if (strcmp(g_events[i], expected_seq[i]) != 0) {
                                fprintf(stderr, "step %lu: got %s expected %s\\n",
                                        (unsigned long)i, g_events[i], expected_seq[i]);
                                return 1;
                            }
                        }
                        if (g_mmio_fec[SP16_FEC_EIMR / 4U] != 0U ||
                            g_mmio_fec[SP16_FEC_ECR / 4U] != 0U ||
                            g_sdma_reset_seen != 1 ||
                            g_mmio_gpc[SP16_GPC_IMR1 / 4U] != 0xFFFFFFFFU ||
                            g_mmio_gpc[SP16_GPC_IMR4 / 4U] != 0xFFFFFFFFU ||
                            g_mmio_gpt1[SP16_GPT_CR / 4U] != 0U ||
                            g_mmio_gpt1[SP16_GPT_TSTAT / 4U] != SP16_GPT_TSTAT_CLEAR_ALL ||
                            g_mmio_gicd[SP16_GIC_DIST_CTRL / 4U] != 0U ||
                            g_mmio_scu[(SP16_GICC_OFF + SP16_GICC_PMR) / 4U] != 0xF0U ||
                            g_mmio_scu[(SP16_GICC_OFF + SP16_GICC_CTLR) / 4U] != 0U ||
                            (g_mmio_src[SP16_SRC_SCR / 4U] & SP16_SRC_SCR_CORE1_3_ENABLE) != 0U ||
                            (g_mmio_src[SP16_SRC_SCR / 4U] & 0x15U) != 0x15U ||
                            g_mmio_src[SP16_SRC_GPR3 / 4U] != 0U ||
                            g_mmio_scu[SP16_SCU_CPU_STATUS / 4U] != 0U ||
                            g_mmio_scu[SP16_SCU_INVALIDATE / 4U] != 0xFFFFU ||
                            g_mmio_ccm[SP16_CCM_CLPCR / 4U] != SP16_CCM_CLPCR_SAFE_RUN ||
                            g_mmio_pl310[SP16_PL310_INTR_CLEAR / 4U] != SP16_PL310_INTR_CLEAR_ALL) {
                            fprintf(stderr, "MMIO quiesce state mismatch\\n");
                            return 1;
                        }
                        sp16_unmap_quiesce_mmio();

                        /* 3. Verify +4 MiB (0x00400000U) dtb_dst padding in sp16_kexec_execute_handoff() */
                        memset(zimg_with_dtb, 0, sizeof(zimg_with_dtb));
                        make_zimage_header(zimg_with_dtb, 0x00800000U, 0x00100000U, 0x8000U);
                        build_minimal_dtb(zimg_with_dtb + 4096U, &dtb_len);

                        load_addr = 0x12000000UL;
                        atags_addr = 0UL;
                        if (sp16_kexec_ram_init() != 0) {
                            return 1;
                        }
                        if (sp16_pack_buffer_pages(&g_state.image, zimg_with_dtb, 4096U + dtb_len) != 0) {
                            return 1;
                        }
                        reset_mmio_banks();
                        g_abort_at_isb = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            rc = sp16_kexec_execute_handoff();
                            fprintf(stderr, "expected isb longjmp with DTB, got rc=%d\\n", rc);
                            return 1;
                        }
                        g_abort_at_isb = 0;
                        targs = find_tramp_args();
                        if (targs == NULL ||
                            targs->entry_phys != 0x12000000U ||
                            targs->r0_val != 0U ||
                            targs->r1_val != 0xFFFFFFFFU ||
                            targs->r2_val != (0x12000000U + 4096U + 0x00400000U) ||
                            targs->chunk_count < 2U) {
                            fprintf(stderr, "DTB handoff args mismatch (r2=0x%08x)\\n",
                                    targs ? (unsigned int)targs->r2_val : 0U);
                            return 1;
                        }
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();

                        /* 4. Verify r2_val == 0U when !have_dtb (even if atags_addr != 0) */
                        make_zimage_header(zimg_only, 0x00800000U, 0x00100000U, 0x8000U);

                        load_addr = 0x12000000UL;
                        atags_addr = 0x10000100UL;
                        if (sp16_kexec_ram_init() != 0) {
                            return 1;
                        }
                        if (sp16_pack_buffer_pages(&g_state.image, zimg_only, sizeof(zimg_only)) != 0) {
                            return 1;
                        }
                        reset_mmio_banks();
                        g_abort_at_isb = 1;
                        if (setjmp(g_jmp_env) == 0) {
                            rc = sp16_kexec_execute_handoff();
                            fprintf(stderr, "expected isb longjmp without DTB, got rc=%d\\n", rc);
                            return 1;
                        }
                        g_abort_at_isb = 0;
                        targs = find_tramp_args();
                        if (targs == NULL ||
                            targs->r1_val != 0xFFFFFFFFU ||
                            targs->r2_val != 0U) {
                            fprintf(stderr, "no-DTB handoff args mismatch (r1=0x%08x r2=0x%08x)\\n",
                                    targs ? (unsigned int)targs->r1_val : 0U,
                                    targs ? (unsigned int)targs->r2_val : 0U);
                            return 1;
                        }
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();

                        if (check_flash_hold(zimg_only, sizeof(zimg_only))) {
                            return 1;
                        }

                        /* 5. Boundary: +4 MiB DTB padding exceeding 0x4BEFFFFF returns -EINVAL */
                        load_addr = 0x4BB00000UL;
                        atags_addr = 0UL;
                        if (sp16_kexec_ram_init() != 0) {
                            return 1;
                        }
                        if (sp16_pack_buffer_pages(&g_state.image, zimg_with_dtb, 4096U + dtb_len) != 0) {
                            return 1;
                        }
                        rc = sp16_kexec_execute_handoff();
                        if (rc != -EINVAL) {
                            fprintf(stderr, "expected -EINVAL on +4MiB boundary overflow, got %d\\n", rc);
                            return 1;
                        }
                        sp16_kexec_ram_exit();
                        free_all_mock_allocs();

                        /* 6. The decompressor needs 4 MiB even with no DTB. */
                        {
                            uint8_t zimg_pad[4096 + 76];

                            if (check_case("no-DTB last fit", zimg_only, sizeof(zimg_only), 0x4BAFF000UL, HANDOFF_REACHED_ISB, 0) ||
                                check_case("no-DTB four bytes past", zimg_only, sizeof(zimg_only), 0x4BAFF004UL, -EINVAL, 1) ||
                                check_case("no-DTB one page past", zimg_only, sizeof(zimg_only), 0x4BB00000UL, -EINVAL, 1) ||
                                check_case("DTB last fitting load", zimg_with_dtb, 4096U + dtb_len, 0x4BAFD000UL, HANDOFF_REACHED_ISB, 0) ||
                                check_case("DTB one page too high", zimg_with_dtb, 4096U + dtb_len, 0x4BAFE000UL, -EINVAL, 1)) {
                                return 1;
                            }

                            /* 7. Unpacked kernel plus BSS must end at or below load_addr */
                            memcpy(zimg_pad, zimg_with_dtb, sizeof(zimg_pad));
                            /* Window is 0x12000000 - 0x10008000 = 0x1FF8000 bytes */
                            make_zimage_header(zimg_pad, 0x01EF8000U, 0x00100000U, 0x8000U);
                            if (check_case("kernel exactly fits", zimg_pad, sizeof(zimg_pad), 0x12000000UL, HANDOFF_REACHED_ISB, 0)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x01EF8001U, 0x00100000U, 0x8000U);
                            if (check_case("kernel one byte too big", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x01EF8000U, 0x00100001U, 0x8000U);
                            if (check_case("bss one byte too big", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0xFFFFFFFFU, 0xFFFFFFFFU, 0x8000U);
                            if (check_case("kernel size overflow", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x08000000U);
                            if (check_case("text_offset past the block", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x9000U);
                            if (check_case("wrong board text offset", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0U, 0x00100000U, 0x8000U);
                            if (check_case("zero kernel size", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }

                            /* 8. Missing or malformed size table is refused before any allocation */
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                            put_le32(zimg_pad + SP16_ZIMAGE_ENDIAN_OFF, 0U);
                            if (check_case("no endian word", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                            put_le32(zimg_pad + SP16_ZIMAGE_EXT_OFF, 0U);
                            if (check_case("no ext word", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                            put_le32(zimg_pad + ZH_TABLE_OFF + 4U, 0x12345678U);
                            if (check_case("wrong tag", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                            put_le32(zimg_pad + SP16_ZIMAGE_TABLE_OFF, 4094U);
                            if (check_case("table off past image", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }

                            make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                            put_le32(zimg_pad + ZH_TABLE_OFF + 8U, ZH_TABLE_OFF + 12U);
                            if (check_case("piggy inside table", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                return 1;
                            }
                            put_le32(zimg_pad + ZH_TABLE_OFF + 8U, ZH_PIGGY_OFF + 3U);
                            put_le32(zimg_pad + ZH_PIGGY_OFF + 3U, 0x00800000U);
                            if (check_case("unaligned piggy", zimg_pad, sizeof(zimg_pad), 0x12000000UL, HANDOFF_REACHED_ISB, 0)) {
                                return 1;
                            }

                            /* 9. The live framebuffer is protected, whatever its geometry */
                            {
                                static struct fb_info fbi;
                                static char fb_mem[4];

                                memset(&fbi, 0, sizeof(fbi));
                                fbi.screen_base = fb_mem;
                                make_zimage_header(zimg_pad, 0x00800000U, 0x00100000U, 0x8000U);
                                num_registered_fb = 1;
                                if (check_case("missing registered fb0", zimg_only, sizeof(zimg_only), 0x12000000UL, -EBUSY, 1)) {
                                    return 1;
                                }
                                registered_fb[0] = &fbi;
                                fbi.fix.smem_start = 0x18000000UL;
                                if (check_case("unknown fb extent", zimg_only, sizeof(zimg_only), 0x12000000UL, -EBUSY, 1)) {
                                    return 1;
                                }
                                fbi.fix.smem_len = 0x100000U;
                                fb_lock_ok = 0;
                                if (check_case("fb lock failed", zimg_only, sizeof(zimg_only), 0x12000000UL, -EBUSY, 1)) {
                                    return 1;
                                }
                                fb_lock_ok = 1;
                                fbi.fix.smem_start = 0x12100000UL;
                                if (check_case("fb inside no-DTB scratch", zimg_only, sizeof(zimg_only), 0x12000000UL, -EINVAL, 1)) {
                                    return 1;
                                }
                                if (check_case("fb inside copy", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                    return 1;
                                }
                                fbi.fix.smem_start = 0x10100000UL;
                                if (check_case("fb inside kernel", zimg_pad, sizeof(zimg_pad), 0x12000000UL, -EINVAL, 1)) {
                                    return 1;
                                }
                                fbi.fix.smem_start = 0x18000000UL;
                                if (check_case("fb disjoint", zimg_pad, sizeof(zimg_pad), 0x12000000UL, HANDOFF_REACHED_ISB, 0)) {
                                    return 1;
                                }
                                num_registered_fb = 0;
                                registered_fb[0] = NULL;
                            }
                        }

                        if (test_tail_word() || test_refusals()) {
                        return 1;
                    }

                    if (g_queried_proc_fin != 0) {
                            fprintf(stderr, "cpu_v7_proc_fin unexpectedly queried\\n");
                            return 1;
                        }
                        printf("WAVE7B_HANDOFF_C_OK\\n");
                        return 0;
                    }
                    """
                ).replace("/*FDT_BUILDER*/", FDT_BUILDER_C)
                .replace("/*ZIMAGE_HEADER*/", ZIMAGE_HEADER_C),
                encoding="utf-8",
                newline="\n",
            )
            bin_path = sandbox / "wave7b_handoff_harness"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(inc)}",
                    f"-I{POSIX.to_posix(LOADER_DIR)}",
                    f"-I{POSIX.to_posix(STUB_DIR)}",
                    POSIX.to_posix(LOADER_DIR / "kexec_validate.c"),
                    POSIX.to_posix(mock_tramp_s),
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
            self.assertIn("WAVE7B_HANDOFF_C_OK", run_proc.stdout)

    def test_trampoline_arm_assembly_sctlr_0x1005_and_zero_relocs(self) -> None:
        cross_path = "/opt/sp16/toolchain/bin:/usr/local/bin:/usr/bin:/bin"
        cross_env = {"PATH": cross_path}
        with robust_tempdir() as sandbox:
            pre_s = sandbox / "tramp.s"
            obj_as_path = sandbox / "tramp_as.o"
            obj_path = sandbox / "tramp.o"
            bin_path = sandbox / "tramp.bin"

            cpp_proc = POSIX.run(
                [
                    "arm-linux-gnueabi-gcc",
                    "-E",
                    "-D__ASSEMBLY__",
                    f"-I{POSIX.to_posix(STUB_DIR)}",
                    POSIX.to_posix(STUB_DIR / "kexec_trampoline.S"),
                    "-o",
                    POSIX.to_posix(pre_s),
                ],
                env_vars=cross_env,
                cwd=REPO_ROOT,
            )
            self.assertEqual(cpp_proc.returncode, 0, msg=cpp_proc.stdout + cpp_proc.stderr)

            raw_as_proc = POSIX.run(
                [
                    "arm-linux-gnueabi-as",
                    "-march=armv7-a",
                    "-mfloat-abi=soft",
                    POSIX.to_posix(pre_s),
                    "-o",
                    POSIX.to_posix(obj_as_path),
                ],
                env_vars=cross_env,
                cwd=sandbox,
            )
            self.assertEqual(raw_as_proc.returncode, 0, msg=raw_as_proc.stdout + raw_as_proc.stderr)

            as_proc = POSIX.run(
                [
                    "arm-linux-gnueabi-gcc",
                    "-march=armv7-a",
                    "-msoft-float",
                    "-mabi=aapcs-linux",
                    "-D__ASSEMBLY__",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(STUB_DIR)}",
                    "-c",
                    POSIX.to_posix(STUB_DIR / "kexec_trampoline.S"),
                    "-o",
                    POSIX.to_posix(obj_path),
                ],
                env_vars=cross_env,
                cwd=REPO_ROOT,
            )
            self.assertEqual(as_proc.returncode, 0, msg=as_proc.stdout + as_proc.stderr)

            for target_obj in (obj_as_path, obj_path):
                rel_proc = POSIX.run(
                    ["arm-linux-gnueabi-readelf", "-r", POSIX.to_posix(target_obj)],
                    env_vars=cross_env,
                    cwd=sandbox,
                )
                self.assertEqual(rel_proc.returncode, 0, msg=rel_proc.stderr)
                self.assertIn("There are no relocations in this file.", rel_proc.stdout)

            oc_proc = POSIX.run(
                [
                    "arm-linux-gnueabi-objcopy",
                    "-O",
                    "binary",
                    "-j",
                    ".text",
                    POSIX.to_posix(obj_as_path),
                    POSIX.to_posix(bin_path),
                ],
                env_vars=cross_env,
                cwd=sandbox,
            )
            self.assertEqual(oc_proc.returncode, 0, msg=oc_proc.stderr)
            tramp_size = bin_path.stat().st_size
            self.assertGreater(tramp_size, 0)
            self.assertLessEqual(tramp_size, 4096)

            od_proc = POSIX.run(
                ["arm-linux-gnueabi-objdump", "-d", POSIX.to_posix(obj_as_path)],
                env_vars=cross_env,
                cwd=sandbox,
            )
            self.assertEqual(od_proc.returncode, 0, msg=od_proc.stderr)
            dis = od_proc.stdout

            import re as _re

            m_mrc = _re.search(r"mrc\s+15,\s*0,\s*r4,\s*cr1,\s*cr0,\s*\{0\}", dis)
            m_bic_i = _re.search(r"bic\s+r4,\s*r4,\s*#4096\b", dis)
            m_bic_cm = _re.search(r"bic\s+r4,\s*r4,\s*#5\b", dis)
            m_mcr = _re.search(r"mcr\s+15,\s*0,\s*r4,\s*cr1,\s*cr0,\s*\{0\}", dis)

            m_actlr_mrc = _re.search(r"mrc\s+15,\s*0,\s*r4,\s*cr1,\s*cr0,\s*\{1\}", dis)
            m_actlr_bic = _re.search(r"bic\s+r4,\s*r4,\s*#(?:79|0x4f)\b", dis, _re.IGNORECASE)
            m_actlr_mcr = _re.search(r"mcr\s+15,\s*0,\s*r4,\s*cr1,\s*cr0,\s*\{1\}", dis)

            m_scu_movw = _re.search(r"movw\s+r4,\s*#0\b", dis)
            m_scu_movt = _re.search(r"movt\s+r4,\s*#(?:160|0xa0)\b", dis, _re.IGNORECASE)
            m_scu_ldr = _re.search(r"ldr\s+r5,\s*\[r4\]", dis)
            m_scu_bic = _re.search(r"bic\s+r5,\s*r5,\s*#1\b", dis)
            m_scu_str = _re.search(r"str\s+r5,\s*\[r4\]", dis)

            m_bx = _re.search(r"bx\s+r3\b", dis)

            for m in (
                m_mrc,
                m_bic_i,
                m_bic_cm,
                m_mcr,
                m_actlr_mrc,
                m_actlr_bic,
                m_actlr_mcr,
                m_scu_movw,
                m_scu_movt,
                m_scu_ldr,
                m_scu_bic,
                m_scu_str,
                m_bx,
            ):
                self.assertIsNotNone(m, msg=dis)
            assert (
                m_mrc
                and m_bic_i
                and m_bic_cm
                and m_mcr
                and m_actlr_mrc
                and m_actlr_bic
                and m_actlr_mcr
                and m_scu_movw
                and m_scu_movt
                and m_scu_ldr
                and m_scu_bic
                and m_scu_str
                and m_bx
            )
            self.assertLess(m_mrc.start(), m_bic_i.start())
            self.assertLess(m_bic_i.start(), m_mcr.start())
            self.assertLess(m_bic_cm.start(), m_mcr.start())
            self.assertLess(m_mcr.start(), m_actlr_mrc.start())
            self.assertLess(m_actlr_mrc.start(), m_actlr_bic.start())
            self.assertLess(m_actlr_bic.start(), m_actlr_mcr.start())
            self.assertLess(m_actlr_mcr.start(), m_scu_movw.start())
            self.assertLess(m_scu_movw.start(), m_scu_movt.start())
            self.assertLess(m_scu_movt.start(), m_scu_ldr.start())
            self.assertLess(m_scu_ldr.start(), m_scu_bic.start())
            self.assertLess(m_scu_bic.start(), m_scu_str.start())
            self.assertLess(m_scu_str.start(), m_bx.start())


if __name__ == "__main__":
    unittest.main()
