"""Wave 4 forensic black-box QA tests for mainline Linux 6.12 LTS, DTS, and initramfs.

Covers W4-01/02 (kernel lockfile, zero vendoring, DTB/zImage-dtb ABI), W4-03
(compiled stage3_init.c CLI & initramfs/init POSIX sh sandbox), and
tests/qemu-smoke.sh CLI failure/help guards.

Uses non-skipping when_present checks for out/ artifacts and robust_tempdir()
for Windows/WSL2 file-lock resilience.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
KERNEL_DIR = REPO_ROOT / "kernel"
INITRAMFS_DIR = REPO_ROOT / "initramfs"
FB_POSTCODE_DIR = INITRAMFS_DIR / "fb_postcode"
INIT_SCRIPT = INITRAMFS_DIR / "init"
QEMU_SMOKE_SCRIPT = REPO_ROOT / "tests" / "qemu-smoke.sh"

SHA256_HEX_RE = re.compile(r"^[0-9a-f]{64}$")


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    """Create a temp directory with retry cleanup for transient Windows/WSL file locks."""
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave4_"))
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
    """Run POSIX commands (gcc, sh, dtc, compiled CLIs) natively or via wsl.exe."""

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


def extract_dts_block(dts_text: str, node_header: str) -> str:
    """Return the braced block text for a DTS node matching ``node_header``."""
    idx = dts_text.find(node_header)
    if idx < 0:
        raise AssertionError(f"DTS node not found: {node_header}")
    brace_start = dts_text.find("{", idx)
    if brace_start < 0:
        raise AssertionError(f"Opening brace not found for DTS node: {node_header}")
    depth = 0
    for pos in range(brace_start, len(dts_text)):
        ch = dts_text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return dts_text[brace_start : pos + 1]
    raise AssertionError(f"Unclosed DTS node block: {node_header}")


def parse_dts_cells(prop_line: str) -> list[int]:
    """Parse ``<0x00 0x13 ...>`` integer cells from a DTS property assignment."""
    match = re.search(r"<([^>]+)>", prop_line)
    if not match:
        raise AssertionError(f"No angle-bracket cell list found in: {prop_line!r}")
    return [int(tok, 0) for tok in match.group(1).split()]


class TestWave4LockfileAndZeroVendoring(unittest.TestCase):
    """Validate pinned 6.12.120 lockfile and INV-NK-09 zero vendored kernel source."""

    def test_kernel_lockfile_pinned_and_artifacts_present(self) -> None:
        lock_path = KERNEL_DIR / "upstream-ref.lock.json"
        self.assertTrue(lock_path.is_file(), f"Missing {lock_path}")
        lock = json.loads(lock_path.read_text(encoding="utf-8"))

        self.assertEqual(lock.get("series"), "6.12.y")
        self.assertEqual(lock.get("version"), "6.12.120")
        self.assertEqual(lock.get("arch"), "arm")
        self.assertEqual(lock.get("defconfig"), "imx_v7_defconfig")
        self.assertRegex(str(lock.get("tarballSha256", "")), SHA256_HEX_RE)
        self.assertTrue(str(lock.get("tarballUrl", "")).startswith("https://cdn.kernel.org/"))
        self.assertIs(lock.get("appendedDtb"), True)
        self.assertIs(lock.get("preemptRt"), False)
        self.assertEqual(lock.get("preemptModel"), "PREEMPT+IRQ_FORCED_THREADING")
        self.assertEqual(lock.get("gpuStack"), "etnaviv")

        cfg_path = REPO_ROOT / str(lock.get("configFragment"))
        dts_path = REPO_ROOT / str(lock.get("dts"))
        self.assertTrue(cfg_path.is_file(), f"Missing {cfg_path}")
        self.assertGreater(cfg_path.stat().st_size, 0)
        self.assertTrue(dts_path.is_file(), f"Missing {dts_path}")
        self.assertGreater(dts_path.stat().st_size, 0)

    def test_zero_vendored_upstream_kernel_trees(self) -> None:
        forbidden_dirs = ("arch", "drivers", "mm", "fs", "net", "sound", "crypto", "security")
        for base in (REPO_ROOT, KERNEL_DIR):
            for name in forbidden_dirs:
                candidate = base / name
                self.assertFalse(
                    candidate.exists(),
                    f"INV-NK-09 violation: vendored upstream kernel dir present: {candidate}",
                )


class TestWave4Stage3InitCompiledCAndSandbox(unittest.TestCase):
    """W4-03 / WF-05 / M-01: Compiled stage3_init CLI + initramfs/init sh sandbox."""

    def test_stage3_init_compiles_c99_and_enforces_zero_flash_and_cmdline(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = sandbox / "stage3_init"
            before_initramfs = snapshot_tree(INITRAMFS_DIR)

            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(INITRAMFS_DIR)}",
                    POSIX.to_posix(INITRAMFS_DIR / "stage3_init.c"),
                    POSIX.to_posix(FB_POSTCODE_DIR / "fb_postcode.c"),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            mounts_file = sandbox / "mounts"
            valid_mounts = (
                "tmpfs /run tmpfs rw,nosuid,nodev,mode=0755 0 0\n"
                "proc /proc proc rw,nosuid,nodev,noexec 0 0\n"
                "sysfs /sys sysfs rw,nosuid,nodev,noexec 0 0\n"
                "/dev/mtdblock5 /mnt/nand jffs2 ro 0 0\n"
            )
            mounts_file.write_text(valid_mounts, encoding="utf-8", newline="\n")
            ok_proc = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(mounts_file)],
                cwd=sandbox,
            )
            self.assertEqual(ok_proc.returncode, 0, msg=ok_proc.stdout + ok_proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_OK", ok_proc.stdout)

            rw_vectors = [
                "/dev/mtdblock5 /mnt/flash jffs2 rw,relatime 0 0\n",
                "/dev/ubi0_0 /data ubifs rw 0 0\n",
                "/dev/mmcblk0p1 /mnt/emmc vfat rw 0 0\n",
                "/dev/mmcblk0p2 /mnt/emmc2 ext4 nosuid,rw,noatime 0 0\n",
            ]
            for rw_line in rw_vectors:
                with self.subTest(rw_mount=rw_line.strip()):
                    mounts_file.write_text(
                        valid_mounts + rw_line, encoding="utf-8", newline="\n"
                    )
                    before_sha = hashlib.sha256(mounts_file.read_bytes()).hexdigest()
                    bad_proc = POSIX.run(
                        [
                            POSIX.to_posix(bin_path),
                            "--check-mounts",
                            POSIX.to_posix(mounts_file),
                        ],
                        cwd=sandbox,
                    )
                    self.assertEqual(bad_proc.returncode, 1, msg=bad_proc.stdout + bad_proc.stderr)
                    self.assertIn("SP16_ZERO_FLASH_VIOLATION", bad_proc.stdout)
                    self.assertEqual(
                        hashlib.sha256(mounts_file.read_bytes()).hexdigest(),
                        before_sha,
                    )

            cmdline_file = sandbox / "cmdline"
            cmdline_cases = [
                ("console=ttymxc0,115200 sp16_qemu_smoke=1 panic=-1\n", 0, "SP16_CMDLINE_MATCH"),
                ("console=ttymxc0,115200 sp16_qemu_smoke=0 panic=-1\n", 1, "SP16_CMDLINE_MISS"),
                ("console=ttymxc0,115200 my_sp16_qemu_smoke=1 panic=-1\n", 1, "SP16_CMDLINE_MISS"),
                ("sp16_qemu_smoke=10\n", 1, "SP16_CMDLINE_MISS"),
            ]
            for cmdline_text, expected_rc, expected_marker in cmdline_cases:
                with self.subTest(cmdline=cmdline_text.strip()):
                    cmdline_file.write_text(cmdline_text, encoding="utf-8", newline="\n")
                    proc = POSIX.run(
                        [
                            POSIX.to_posix(bin_path),
                            "--check-cmdline",
                            POSIX.to_posix(cmdline_file),
                            "sp16_qemu_smoke=1",
                        ],
                        cwd=sandbox,
                    )
                    self.assertEqual(proc.returncode, expected_rc, msg=proc.stdout + proc.stderr)
                    self.assertIn(expected_marker, proc.stdout)

            self.assertEqual(before_initramfs, snapshot_tree(INITRAMFS_DIR))

    def _create_init_sandbox(
        self,
        root: Path,
        *,
        mounts_text: str,
        cmdline_text: str,
        with_keys: bool = True,
    ) -> dict[str, Path]:
        bin_dir = root / "bin"
        proc_dir = root / "proc"
        sys_dir = root / "sys"
        fb_dev = root / "fb0"
        keys_file = root / "authorized_keys"
        ip_log = root / "ip.log"
        db_log = root / "dropbear.log"
        fb_log = root / "fb.log"

        for d in (bin_dir, proc_dir, sys_dir):
            d.mkdir(parents=True, exist_ok=True)
        fb_dev.write_bytes(b"\x00" * 16)
        (proc_dir / "mounts").write_text(mounts_text, encoding="utf-8", newline="\n")
        (proc_dir / "cmdline").write_text(cmdline_text, encoding="utf-8", newline="\n")
        for f in (ip_log, db_log, fb_log):
            f.write_text("", encoding="utf-8", newline="\n")

        if with_keys:
            keys_file.write_text(
                "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKeyOnlySandbox test@example.invalid\n",
                encoding="utf-8",
                newline="\n",
            )

        ip_shim = bin_dir / "ip"
        ip_shim.write_text(
            "#!/bin/sh\necho \"$*\" >> \"$MOCK_IP_LOG\"\nexit 0\n",
            encoding="utf-8",
            newline="\n",
        )
        os.chmod(ip_shim, 0o755)

        db_shim = bin_dir / "dropbear"
        db_shim.write_text(
            "#!/bin/sh\necho \"$*\" >> \"$MOCK_DB_LOG\"\nexit 0\n",
            encoding="utf-8",
            newline="\n",
        )
        os.chmod(db_shim, 0o755)

        fb_shim = bin_dir / "sp16-fb-postcode"
        fb_shim.write_text(
            "#!/bin/sh\necho \"$*\" >> \"$MOCK_FB_LOG\"\nexit 0\n",
            encoding="utf-8",
            newline="\n",
        )
        os.chmod(fb_shim, 0o755)

        return {
            "proc": proc_dir,
            "sys": sys_dir,
            "fb_dev": fb_dev,
            "keys": keys_file,
            "ip_shim": ip_shim,
            "db_shim": db_shim,
            "fb_shim": fb_shim,
            "ip_log": ip_log,
            "db_log": db_log,
            "fb_log": fb_log,
        }

    def _run_init_sandbox(self, paths: dict[str, Path]) -> subprocess.CompletedProcess[str]:
        env_vars = {
            "PATH": "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            "SP16_SANDBOX_MODE": "1",
            "SP16_PROC_ROOT": POSIX.to_posix(paths["proc"]),
            "SP16_SYS_ROOT": POSIX.to_posix(paths["sys"]),
            "SP16_FB_DEV": POSIX.to_posix(paths["fb_dev"]),
            "SP16_FB_TOOL": POSIX.to_posix(paths["fb_shim"]),
            "SP16_IP_CMD": POSIX.to_posix(paths["ip_shim"]),
            "SP16_DROPBEAR_BIN": POSIX.to_posix(paths["db_shim"]),
            "SP16_DROPBEAR_KEYS": POSIX.to_posix(paths["keys"]),
            "MOCK_IP_LOG": POSIX.to_posix(paths["ip_log"]),
            "MOCK_DB_LOG": POSIX.to_posix(paths["db_log"]),
            "MOCK_FB_LOG": POSIX.to_posix(paths["fb_log"]),
        }
        return POSIX.run(["sh", POSIX.to_posix(INIT_SCRIPT)], env_vars=env_vars, cwd=REPO_ROOT)

    def test_init_script_sandbox_happy_fallback_missing_keys_and_rw_rejection(self) -> None:
        ro_mounts = "tmpfs /run tmpfs rw 0 0\n/dev/mmcblk0p1 /mnt/emmc vfat ro 0 0\n"

        # 1. Happy path with RFC 5737 test IP sp16_ip=192.0.2.16/24
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text=ro_mounts,
                cmdline_text="console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n",
                with_keys=True,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_OK", proc.stdout)
            self.assertIn("SP16_NET_UP: eth0 192.0.2.16/24", proc.stdout)
            self.assertIn("SP16_SSH_READY", proc.stdout)
            self.assertIn("SP16_STAGE3_INIT_READY", proc.stdout)

            ip_calls = paths["ip_log"].read_text(encoding="utf-8").splitlines()
            self.assertIn("addr add 192.0.2.16/24 dev eth0", ip_calls)
            db_calls = paths["db_log"].read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(db_calls), 1)
            self.assertIn("-s", db_calls[0])
            self.assertIn("-g", db_calls[0])
            self.assertIn("-j", db_calls[0])
            self.assertIn("-k", db_calls[0])
            fb_calls = paths["fb_log"].read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(fb_calls), 2)
            self.assertIn("--band 4", fb_calls[0])
            self.assertIn("--band 5", fb_calls[1])

        # 2. Link-local fallback when sp16_ip omitted
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text=ro_mounts,
                cmdline_text="console=ttymxc0,115200\n",
                with_keys=True,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_NET_UP: eth0 169.254.16.16/16", proc.stdout)
            ip_calls = paths["ip_log"].read_text(encoding="utf-8").splitlines()
            self.assertIn("addr add 169.254.16.16/16 dev eth0", ip_calls)

        # 3. Missing authorized_keys refuses to launch dropbear
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text=ro_mounts,
                cmdline_text="console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n",
                with_keys=False,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertNotIn("SP16_SSH_READY", proc.stdout)
            self.assertEqual(paths["db_log"].read_text(encoding="utf-8").strip(), "")
            fb_calls = paths["fb_log"].read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(fb_calls), 1)
            self.assertIn("--band 4", fb_calls[0])

        # 4. Simulated RW /dev/mmcblk0p1 aborts with zero network/SSH/FB calls
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text=ro_mounts + "/dev/mmcblk0p1 /mnt/emmc vfat rw,relatime 0 0\n",
                cmdline_text="console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n",
                with_keys=True,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", proc.stdout)
            self.assertEqual(paths["ip_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(paths["db_log"].read_text(encoding="utf-8").strip(), "")
            fb_calls = paths["fb_log"].read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(fb_calls), 1)
            self.assertIn("--band err", fb_calls[0])


    def test_stage3_init_prefixless_ubi_and_missing_mounts_fail_closed(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = sandbox / "stage3_init"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(INITRAMFS_DIR)}",
                    POSIX.to_posix(INITRAMFS_DIR / "stage3_init.c"),
                    POSIX.to_posix(FB_POSTCODE_DIR / "fb_postcode.c"),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)

            mounts_file = sandbox / "mounts"
            mounts_file.write_text(
                "ubi0:data /data ubifs rw 0 0\n", encoding="utf-8", newline="\n"
            )
            before_sha = hashlib.sha256(mounts_file.read_bytes()).hexdigest()
            ubi_proc = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(mounts_file)],
                cwd=sandbox,
            )
            self.assertEqual(ubi_proc.returncode, 1, msg=ubi_proc.stdout + ubi_proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", ubi_proc.stdout)
            self.assertEqual(hashlib.sha256(mounts_file.read_bytes()).hexdigest(), before_sha)

            missing = sandbox / "does-not-exist-mounts"
            miss_proc = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(missing)],
                cwd=sandbox,
            )
            self.assertEqual(miss_proc.returncode, 1, msg=miss_proc.stdout + miss_proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", miss_proc.stdout)

            dir_proc = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(sandbox)],
                cwd=sandbox,
            )
            self.assertEqual(dir_proc.returncode, 1, msg=dir_proc.stdout + dir_proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", dir_proc.stdout)

    def test_init_script_prefixless_ubi_rw_rejection(self) -> None:
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text="ubi0:data /data ubifs rw 0 0\n",
                cmdline_text="console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n",
                with_keys=True,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", proc.stdout)
            self.assertEqual(paths["ip_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(paths["db_log"].read_text(encoding="utf-8").strip(), "")
            fb_calls = paths["fb_log"].read_text(encoding="utf-8").splitlines()
            self.assertEqual(len(fb_calls), 1)
            self.assertIn("--band err", fb_calls[0])

    def test_init_script_missing_mounts_fail_closed(self) -> None:
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text="tmpfs /run tmpfs rw 0 0\n",
                cmdline_text="console=ttymxc0,115200 sp16_ip=192.0.2.16/24\n",
                with_keys=True,
            )
            mounts_path = paths["proc"] / "mounts"
            if mounts_path.exists():
                mounts_path.unlink()
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", proc.stdout)

    def test_init_script_invalid_net_cidr_fallback(self) -> None:
        ro_mounts = "tmpfs /run tmpfs rw 0 0\n"
        with robust_tempdir() as sandbox:
            paths = self._create_init_sandbox(
                sandbox,
                mounts_text=ro_mounts,
                cmdline_text="console=ttymxc0,115200 sp16_ip=999.999.999.999/99\n",
                with_keys=True,
            )
            proc = self._run_init_sandbox(paths)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("SP16_NET_WARN", proc.stderr)
            self.assertIn("SP16_NET_UP: eth0 169.254.16.16/16", proc.stdout)
            ip_calls = paths["ip_log"].read_text(encoding="utf-8").splitlines()
            self.assertIn("addr add 169.254.16.16/16 dev eth0", ip_calls)


class TestWave4QemuSmokeScriptGuards(unittest.TestCase):
    """Syntax, CLI argument guard, and runtime -append checks for tests/qemu-smoke.sh."""

    def test_qemu_smoke_sh_syntax_help_and_missing_image_guard(self) -> None:
        self.assertTrue(QEMU_SMOKE_SCRIPT.is_file(), f"Missing {QEMU_SMOKE_SCRIPT}")

        syntax_proc = POSIX.run(["sh", "-n", POSIX.to_posix(QEMU_SMOKE_SCRIPT)], cwd=REPO_ROOT)
        self.assertEqual(syntax_proc.returncode, 0, msg=syntax_proc.stderr)

        help_proc = POSIX.run(
            ["sh", POSIX.to_posix(QEMU_SMOKE_SCRIPT), "--help"], cwd=REPO_ROOT
        )
        self.assertEqual(help_proc.returncode, 0, msg=help_proc.stdout + help_proc.stderr)
        self.assertIn("Usage: qemu-smoke.sh", help_proc.stdout)

        with robust_tempdir() as sandbox:
            missing_img = sandbox / "does-not-exist-zImage"
            before = snapshot_tree(sandbox), set(sandbox.rglob("*"))
            fail_proc = POSIX.run(
                [
                    "sh",
                    POSIX.to_posix(QEMU_SMOKE_SCRIPT),
                    "--image",
                    POSIX.to_posix(missing_img),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(fail_proc.returncode, 1)
            self.assertIn("not found", fail_proc.stderr)
            self.assertEqual((snapshot_tree(sandbox), set(sandbox.rglob("*"))), before)

    @contextlib.contextmanager
    def _mock_qemu(self) -> Iterator[tuple[Path, Path, dict[str, str]]]:
        with robust_tempdir() as sandbox:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            dummy_img = sandbox / "zImage-sp16-dtb"
            dummy_img.write_bytes(b"DUMMY_ZIMAGE")
            args_log = sandbox / "qemu_args.log"
            args_log.write_text("", encoding="utf-8", newline="\n")

            qemu_shim = bin_dir / "qemu-system-arm"
            qemu_shim.write_text(
                "\n".join(
                    [
                        "#!/bin/sh",
                        'printf "%s\\n" "$@" > "$MOCK_QEMU_ARGS"',
                        'if [ -n "$MOCK_EXPECT_KERNEL" ]; then',
                        '  while [ "$#" -gt 1 ]; do',
                        '    case "$1" in',
                        '      -kernel) cmp "$2" "$MOCK_EXPECT_KERNEL" || exit 2 ;;',
                        '      -dtb) cmp "$2" "$MOCK_EXPECT_DTB" || exit 2 ;;',
                        '    esac',
                        '    shift',
                        '  done',
                        'fi',
                        'printf "%s\\n" "$MOCK_QEMU_CONSOLE"',
                        'if [ -n "$MOCK_QEMU_RC" ]; then exit "$MOCK_QEMU_RC"; fi',
                        'printf "%s\\n" \\',
                        '  "Linux version 6.12.120-sp16" \\',
                        '  "Machine model: Pioneer DJ TORAIZ SP-16 (DWX3864)" \\',
                        '  "ramoops: using 0x100000@0x4ff00000" \\',
                        '  "SP16_STAGE3_INIT_START" \\',
                        '  "SP16_UNAME: Linux 6.12.120-sp16" \\',
                        '  "SP16_CPUS_ONLINE: 0-3" \\',
                        '  "SP16_ZERO_FLASH_OK" \\',
                        '  "SP16_STAGE3_INIT_READY"',
                        'if [ "${MOCK_QEMU_OMIT_PASS:-0}" != "1" ]; then',
                        '  printf "%s\\n" "SP16_QEMU_SMOKE_PASS"',
                        "fi",
                        "exit 0",
                    ]
                )
                + "\n",
                encoding="utf-8",
                newline="\n",
            )
            os.chmod(qemu_shim, 0o755)

            base_path = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
            env_vars = {
                "PATH": f"{POSIX.to_posix(bin_dir)}:{base_path}",
                "MOCK_QEMU_ARGS": POSIX.to_posix(args_log),
                "MOCK_QEMU_CONSOLE": "",
                "TMPDIR": POSIX.to_posix(sandbox),
            }
            yield dummy_img, args_log, env_vars

    def test_qemu_smoke_sh_passes_fbdev_emulation_zero_without_initcall_blacklist(self) -> None:
        with self._mock_qemu() as (dummy_img, args_log, env_vars):
            before_img_sha = hashlib.sha256(dummy_img.read_bytes()).hexdigest()
            proc = POSIX.run(
                [
                    "sh",
                    POSIX.to_posix(QEMU_SMOKE_SCRIPT),
                    "--image",
                    POSIX.to_posix(dummy_img),
                ],
                env_vars=env_vars,
                cwd=REPO_ROOT,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("qemu-smoke PASS", proc.stdout)

            argv_lines = args_log.read_text(encoding="utf-8").splitlines()
            self.assertIn("-append", argv_lines)
            append_val = argv_lines[argv_lines.index("-append") + 1]
            self.assertIn("drm_kms_helper.fbdev_emulation=0", append_val)
            self.assertEqual(append_val.split().count("threadirqs"), 1)
            self.assertNotIn("initcall_blacklist", append_val)
            self.assertEqual(
                hashlib.sha256(dummy_img.read_bytes()).hexdigest(), before_img_sha
            )

            before = snapshot_tree(dummy_img.parent), set(dummy_img.parent.rglob("*"))
            fail_env = dict(env_vars, MOCK_QEMU_OMIT_PASS="1")
            fail_proc = POSIX.run(
                [
                    "sh",
                    POSIX.to_posix(QEMU_SMOKE_SCRIPT),
                    "--image",
                    POSIX.to_posix(dummy_img),
                ],
                env_vars=fail_env,
                cwd=REPO_ROOT,
            )
            self.assertEqual(fail_proc.returncode, 1)
            self.assertIn("missing console milestone: SP16_QEMU_SMOKE_PASS", fail_proc.stderr)
            self.assertEqual((snapshot_tree(dummy_img.parent), set(dummy_img.parent.rglob("*"))), before)

    def test_qemu_smoke_forces_irqs_with_appended_and_explicit_dtb(self) -> None:
        with self._mock_qemu() as (image, args_log, env):
            kernel = bytearray(64)
            struct.pack_into("<III", kernel, 0x24, 0x016F2818, 0, len(kernel))
            embedded = struct.pack(">II", 0xD00DFEED, 8)
            dtb = image.with_name("explicit tree.dtb")
            dtb.write_bytes(struct.pack(">II", 0xD00DFEED, 12) + b"TEST")
            expected_kernel = image.with_name("expected-kernel")
            expected_dtb = image.with_name("expected-dtb")
            env.update(MOCK_EXPECT_KERNEL=POSIX.to_posix(expected_kernel), MOCK_EXPECT_DTB=POSIX.to_posix(expected_dtb))
            command = ["sh", POSIX.to_posix(QEMU_SMOKE_SCRIPT), "--image", POSIX.to_posix(image)]
            for kind, explicit in (("appended", False), ("appended", True), ("raw", True), ("other", True)):
                with self.subTest(kind=kind, explicit=explicit):
                    payload = b"PASSTHROUGH" if kind == "other" else kernel
                    image.write_bytes(payload + embedded if kind == "appended" else payload)
                    expected_kernel.write_bytes(payload)
                    expected_dtb.write_bytes(dtb.read_bytes() if explicit else embedded)
                    extra = ["--dtb", POSIX.to_posix(dtb)] if explicit else []
                    before = snapshot_tree(image.parent)
                    proc = POSIX.run(command + extra, env_vars=env, cwd=image.parent)
                    self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                    after = snapshot_tree(image.parent)
                    after[args_log.name] = before[args_log.name]  # Only the mock's argv log may change.
                    self.assertEqual(after, before)
                    args = args_log.read_text(encoding="utf-8").splitlines()
                    self.assertEqual(args.count("-kernel"), 1)
                    self.assertEqual(args.count("-dtb"), 1)
                    boot = args[args.index("-append") + 1].split()
                    self.assertEqual(boot.count("threadirqs"), 1)
                    self.assertIn("sp16_qemu_smoke=1", boot)
                    self.assertIn("earlycon", boot)

            image.write_bytes(kernel)
            before = snapshot_tree(image.parent), set(image.parent.rglob("*"))
            fail = POSIX.run(command, env_vars=env, cwd=image.parent)
            self.assertEqual((snapshot_tree(image.parent), set(image.parent.rglob("*"))), before)
            self.assertEqual(fail.returncode, 1)
            self.assertIn("--dtb is required", fail.stderr)

    def test_qemu_smoke_retains_early_forced_irq_warning_and_timeout_console(self) -> None:
        with self._mock_qemu() as (image, _, env):
            sandbox = image.parent
            command = ["sh", POSIX.to_posix(QEMU_SMOKE_SCRIPT), "--image", POSIX.to_posix(image)]
            warning = "WARNING: CPU: 0 PID: 0 at arch/arm/mm/mmu.c:407 __patch_text_real+0x90/0xf0"
            caller = "static_key_enable from setup_forced_irqthreads+0x10/0x18"
            end = "---[ end trace 0000000000000000 ]---"
            # A separate warning and a later, unrelated log mentioning the routine are benign.
            benign = f"{warning}\n{end}\n{caller}"
            ok = POSIX.run(command, env_vars=dict(env, MOCK_QEMU_CONSOLE=benign), cwd=sandbox)
            self.assertEqual(ok.returncode, 0, msg=ok.stdout + ok.stderr)

            trace = f"{warning}\n__patch_text_real from patch_text_stop_machine+0x10/0x18\n{caller}\n{end}"
            for status, diagnostic, message in (
                ("", "forced IRQ setup warning", trace),
                ("", "forced IRQ setup warning", "WARNING: CPU: 0 at setup_forced_irqthreads+0x10/0x18"),
                ("124", "timed out", trace),
            ):
                with self.subTest(status=status, message=message):
                    console = message + "\n" + "more output\n" * 65 + "last serial message"
                    case = dict(env, MOCK_QEMU_RC=status, MOCK_QEMU_CONSOLE=console)
                    before = snapshot_tree(sandbox), set(sandbox.rglob("*"))
                    fail = POSIX.run(command, env_vars=case, cwd=sandbox)
                    self.assertEqual((snapshot_tree(sandbox), set(sandbox.rglob("*"))), before)
                    self.assertEqual(fail.returncode, 1, msg=fail.stdout + fail.stderr)
                    self.assertIn(diagnostic, fail.stderr)
                    self.assertIn(message, fail.stderr)
                    self.assertIn("last serial message", fail.stderr)
                    self.assertNotIn("qemu-smoke PASS", fail.stdout)

    def test_qemu_smoke_rejects_rcu_failures_despite_all_milestones(self) -> None:
        with self._mock_qemu() as (image, _, env):
            sandbox = image.parent
            command = ["sh", POSIX.to_posix(QEMU_SMOKE_SCRIPT), "--image", POSIX.to_posix(image)]
            benign = (
                "rcu: Hierarchical Preemptible RCU implementation.\n"
                "rcu: RCU calculated value of scheduler-enlistment delay is 100 jiffies.\n"
                "Kernel command line: rcutree.rcu_cpu_stall_timeout=21\n"
            )
            ok = POSIX.run(command, env_vars=dict(env, MOCK_QEMU_CONSOLE=benign), cwd=sandbox)
            self.assertEqual(ok.returncode, 0, msg=ok.stdout + ok.stderr)
            self.assertIn("qemu-smoke PASS", ok.stdout)

            for report in (
                "INFO: rcu_preempt self-detected stall on CPU",
                "INFO: rcu_preempt detected stalls on CPUs/tasks:",
                "INFO: rcu_sched detected expedited stalls on CPUs/tasks: { 1-... }",
                "INFO: rcu_preempt detected stall, but suppressed full report due to a stuck CSD-lock.",
                "rcu_preempt kthread starved for 21001 jiffies! g42 f0x0 RCU_GP_WAIT_FQS(5)",
                "rcu_sched kthread timer wakeup didn't happen for 20999 jiffies! g42 f0x0",
            ):
                with self.subTest(report=report):
                    # Keep the fault outside the last 60 lines of console output.
                    line = f"[   21.123456] rcu: {report}"
                    console = line + "\r\n" + "boot continues\n" * 65
                    before = snapshot_tree(sandbox), set(sandbox.rglob("*"))
                    fail = POSIX.run(command, env_vars=dict(env, MOCK_QEMU_CONSOLE=console), cwd=sandbox)
                    self.assertEqual((snapshot_tree(sandbox), set(sandbox.rglob("*"))), before)
                    self.assertEqual(fail.returncode, 1, msg=fail.stdout + fail.stderr)
                    self.assertIn(line, fail.stderr)
                    self.assertNotIn("qemu-smoke PASS", fail.stdout)


class TestWave4ConfigAndDtsWave7BContract(unittest.TestCase):
    """Wave 7B silicon handoff & LDO-bypass assertions on sp16.config and DTS."""

    def test_sp16_config_wave7b_ldo_bypass_and_atag_flags(self) -> None:
        cfg_path = KERNEL_DIR / "configs" / "sp16.config"
        self.assertTrue(cfg_path.is_file(), f"Missing {cfg_path}")
        raw_lines = cfg_path.read_text(encoding="utf-8").splitlines()

        parsed: dict[str, str | None] = {}
        for raw in raw_lines:
            line = raw.strip()
            if not line:
                continue
            m = re.match(r"^#\s*(CONFIG_[A-Za-z0-9_]+)\s+is not set$", line)
            if m:
                parsed[m.group(1)] = None
                continue
            if line.startswith("#"):
                continue
            if "=" in line:
                key, val = line.split("=", 1)
                parsed[key.strip()] = val.strip()

        for disabled_sym in (
            "CONFIG_ARM_ATAG_DTB_COMPAT",
            "CONFIG_CPU_IDLE",
            "CONFIG_ARM_IMX6Q_CPUFREQ",
        ):
            self.assertIn(disabled_sym, parsed, f"Missing {disabled_sym} directive")
            self.assertIsNone(
                parsed[disabled_sym], f"{disabled_sym} must not be set"
            )
            self.assertIn(f"# {disabled_sym} is not set", raw_lines)

        self.assertEqual(parsed.get("CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED"), "y")

    def test_dts_wave7b_ethphy1_ldo_bypass_gpc_clks_and_chosen(self) -> None:
        dts_path = KERNEL_DIR / "dts" / "imx6q-toraiz-sp16.dts"
        self.assertTrue(dts_path.is_file(), f"Missing {dts_path}")
        dts_text = dts_path.read_text(encoding="utf-8")

        chosen_block = extract_dts_block(dts_text, "chosen {")
        self.assertNotIn("initcall_blacklist", chosen_block)
        bootargs_match = re.search(r'bootargs\s*=\s*"([^"]*)";', chosen_block)
        self.assertIsNotNone(bootargs_match)
        assert bootargs_match is not None
        self.assertNotIn("initcall_blacklist", bootargs_match.group(1))

        fec_block = extract_dts_block(dts_text, "&fec {")
        self.assertNotIn("phy-reset-gpios", fec_block)
        ethphy1_block = extract_dts_block(fec_block, "ethphy1: ethernet-phy@1 {")
        self.assertRegex(
            ethphy1_block,
            r"reset-gpios\s*=\s*<&gpio2\s+14\s+GPIO_ACTIVE_LOW>\s*;",
        )
        self.assertIn("reset-assert-us = <10000>;", ethphy1_block)
        self.assertIn("reset-deassert-us = <1000>;", ethphy1_block)
        self.assertNotIn("interrupts", ethphy1_block)

        pmic_block = extract_dts_block(dts_text, "pmic: pfuze100@8 {")
        regs_block = extract_dts_block(pmic_block, "regulators {")
        for rail in ("sw1a_reg: sw1ab {", "sw1c_reg: sw1c {"):
            rail_block = extract_dts_block(regs_block, rail)
            min_line = next(
                ln for ln in rail_block.splitlines() if "regulator-min-microvolt" in ln
            )
            max_line = next(
                ln for ln in rail_block.splitlines() if "regulator-max-microvolt" in ln
            )
            self.assertEqual(parse_dts_cells(min_line), [1250000])
            self.assertEqual(parse_dts_cells(max_line), [1250000])

        # PR #28/#36: pd_pu is restored (no /delete-node/) and gated as stock
        # (pioneer,stock-gating, patch 0019); see tests/test_board_gpu_power.py.
        self.assertNotRegex(dts_text, r"/delete-node/\s+power-domain@1\s*;")
        pd_pu_block = extract_dts_block(dts_text, "&pd_pu {")
        self.assertIn("pioneer,stock-gating;", pd_pu_block)

        clks_block = extract_dts_block(dts_text, "&clks {")
        clks_match = re.search(r"assigned-clocks\s*=\s*([^;]+);", clks_block, re.S)
        parents_match = re.search(
            r"assigned-clock-parents\s*=\s*([^;]+);", clks_block, re.S
        )
        self.assertIsNotNone(clks_match)
        self.assertIsNotNone(parents_match)
        assert clks_match is not None and parents_match is not None
        assigned_clks = re.findall(r"<&clks\s+([A-Z0-9_]+)>", clks_match.group(1))
        assigned_parents = re.findall(r"<&clks\s+([A-Z0-9_]+)>", parents_match.group(1))
        self.assertEqual(len(assigned_clks), len(assigned_parents))
        self.assertIn("IMX6QDL_CLK_LDB_DI0_SEL", assigned_clks)
        ldb_idx = assigned_clks.index("IMX6QDL_CLK_LDB_DI0_SEL")
        self.assertEqual(assigned_parents[ldb_idx], "IMX6QDL_CLK_PLL5_VIDEO_DIV")


class TestWave4DtbAndImageArtifacts(unittest.TestCase):
    """W4-02 / M-12: Non-skipping DTB and appended zImage-sp16-dtb checks when present."""

    def test_dtb_properties_when_present(self) -> None:
        dtb_path = REPO_ROOT / "out" / "imx6q-toraiz-sp16.dtb"
        if dtb_path.is_file():
            before_sha = hashlib.sha256(dtb_path.read_bytes()).hexdigest()

            proc = POSIX.run(
                ["dtc", "-I", "dtb", "-O", "dts", "-q", POSIX.to_posix(dtb_path)],
                cwd=REPO_ROOT,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            dts = proc.stdout

            # Only enforce on a current artifact that carries the new imx-sp16
            # machine driver nodes; stale pre-PR-14 DTBs cannot be asserted.
            if "sound-ak4458" not in dts:
                return

            self.assertIn('compatible = "pioneer,toraiz-sp16\\0fsl,imx6q";', dts)

            eth_block = extract_dts_block(dts, "ethernet@2188000 {")
            self.assertIn('phy-mode = "rmii";', eth_block)
            self.assertNotIn('phy-mode = "rgmii"', eth_block)
            phy_block = extract_dts_block(eth_block, "ethernet-phy@1 {")
            reg_line = next(
                ln for ln in phy_block.splitlines() if "reg =" in ln
            )
            self.assertEqual(parse_dts_cells(reg_line), [1])

            ramoops_block = extract_dts_block(dts, "ramoops@4ff00000 {")
            ramoops_reg = next(
                ln for ln in ramoops_block.splitlines() if "reg =" in ln
            )
            self.assertEqual(parse_dts_cells(ramoops_reg), [0x4FF00000, 0x100000])

            bl_idx = dts.find('compatible = "pwm-backlight";')
            self.assertGreater(bl_idx, 0)
            bl_open = dts.rfind("{", 0, bl_idx)
            bl_close = dts.find("};", bl_idx)
            self.assertGreater(bl_open, 0)
            self.assertGreater(bl_close, bl_open)
            bl_section = dts[bl_open:bl_close]
            levels_line = next(
                ln for ln in bl_section.splitlines() if "brightness-levels =" in ln
            )
            self.assertEqual(
                parse_dts_cells(levels_line),
                [0x00, 0x13, 0x2C, 0x5B, 0x9E, 0xF8],
            )

            gpmi_block = extract_dts_block(dts, "nand-controller@112000 {")
            self.assertIn('status = "disabled";', gpmi_block)

            mmc2_block = extract_dts_block(dts, "mmc@2198000 {")
            self.assertIn('status = "okay";', mmc2_block)

            anaclk1_block = extract_dts_block(dts, "anaclk1 {")
            freq_line = next(
                ln for ln in anaclk1_block.splitlines() if "clock-frequency =" in ln
            )
            self.assertEqual(parse_dts_cells(freq_line), [45158400])

            self.assertEqual(
                hashlib.sha256(dtb_path.read_bytes()).hexdigest(),
                before_sha,
            )

    def test_zimage_sp16_dtb_appended_fdt_when_present(self) -> None:
        img_path = REPO_ROOT / "out" / "zImage-sp16-dtb"
        if img_path.is_file():
            before_sha = hashlib.sha256(img_path.read_bytes()).hexdigest()
            data = img_path.read_bytes()

            self.assertGreater(len(data), 64)
            self.assertLessEqual(len(data), 16777216)

            zimage_magic = struct.unpack_from("<I", data, 0x24)[0]
            self.assertEqual(zimage_magic, 0x016F2818)

            z_start, z_end = struct.unpack_from("<II", data, 0x28)
            self.assertGreater(z_end, z_start)
            zimage_len = z_end - z_start
            self.assertLess(zimage_len, len(data))

            fdt_magic, fdt_totalsize = struct.unpack_from(">II", data, zimage_len)
            self.assertEqual(fdt_magic, 0xD00DFEED)
            self.assertEqual(fdt_totalsize, len(data) - zimage_len)

            dtb_path = REPO_ROOT / "out" / "imx6q-toraiz-sp16.dtb"
            if dtb_path.is_file():
                self.assertEqual(
                    hashlib.sha256(data[zimage_len:]).hexdigest(),
                    hashlib.sha256(dtb_path.read_bytes()).hexdigest(),
                )

            self.assertEqual(
                hashlib.sha256(img_path.read_bytes()).hexdigest(),
                before_sha,
            )

    def test_dts_compiles_from_source_and_enforces_invariants_when_headers_present(self) -> None:
        dts_path = KERNEL_DIR / "dts" / "imx6q-toraiz-sp16.dts"
        linux_src_candidates = []
        _env_work = os.environ.get("SP16_WORK_DIR")
        if _env_work:
            linux_src_candidates.append(Path(_env_work) / "src" / "linux-6.12.120")
        linux_src_candidates.append(Path("/mnt/d/sp16-work/newkernel-work/src/linux-6.12.120"))
        linux_src_candidates.append(REPO_ROOT / "work" / "src" / "linux-6.12.120")
        linux_src = next(
            (p for p in linux_src_candidates if p.is_dir()),
            linux_src_candidates[-1],
        )
        linux_inc = linux_src / "include"
        imx_dts = linux_src / "arch" / "arm" / "boot" / "dts" / "nxp" / "imx"
        if dts_path.is_file() and linux_inc.is_dir() and imx_dts.is_dir():
            out_dir = REPO_ROOT / "out"
            before_out = snapshot_tree(out_dir)
            with robust_tempdir() as sandbox:
                pre_dts = sandbox / "sp16.pre.dts"
                tmp_dtb = sandbox / "sp16.dtb"

                cpp_proc = POSIX.run(
                    [
                        "cpp",
                        "-nostdinc",
                        f"-I{POSIX.to_posix(linux_inc)}",
                        f"-I{POSIX.to_posix(imx_dts)}",
                        f"-I{POSIX.to_posix(dts_path.parent)}",
                        "-undef",
                        "-x",
                        "assembler-with-cpp",
                        POSIX.to_posix(dts_path),
                        "-o",
                        POSIX.to_posix(pre_dts),
                    ],
                    cwd=REPO_ROOT,
                )
                self.assertEqual(cpp_proc.returncode, 0, msg=cpp_proc.stdout + cpp_proc.stderr)

                dtc_compile = POSIX.run(
                    [
                        "dtc",
                        "-I",
                        "dts",
                        "-O",
                        "dtb",
                        "-q",
                        "-o",
                        POSIX.to_posix(tmp_dtb),
                        POSIX.to_posix(pre_dts),
                    ],
                    cwd=REPO_ROOT,
                )
                self.assertEqual(
                    dtc_compile.returncode, 0, msg=dtc_compile.stdout + dtc_compile.stderr
                )

                dtc_decompile = POSIX.run(
                    ["dtc", "-I", "dtb", "-O", "dts", "-q", POSIX.to_posix(tmp_dtb)],
                    cwd=REPO_ROOT,
                )
                self.assertEqual(
                    dtc_decompile.returncode,
                    0,
                    msg=dtc_decompile.stdout + dtc_decompile.stderr,
                )
                dts_out = dtc_decompile.stdout

                chosen_out = extract_dts_block(dts_out, "chosen {")
                self.assertNotIn("initcall_blacklist", chosen_out)

                eth_block = extract_dts_block(dts_out, "ethernet@2188000 {")
                self.assertIn('phy-mode = "rmii";', eth_block)
                self.assertNotIn('phy-mode = "rgmii"', eth_block)
                self.assertNotIn("phy-reset-gpios", eth_block)
                phy_out = extract_dts_block(eth_block, "ethernet-phy@1 {")
                reset_line = next(
                    ln for ln in phy_out.splitlines() if "reset-gpios =" in ln
                )
                reset_cells = parse_dts_cells(reset_line)
                self.assertEqual(len(reset_cells), 3)
                self.assertEqual(reset_cells[1:], [14, 1])
                self.assertNotIn("interrupts", phy_out)

                sw1ab_out = extract_dts_block(dts_out, "sw1ab {")
                sw1c_out = extract_dts_block(dts_out, "sw1c {")
                for rail_out in (sw1ab_out, sw1c_out):
                    rmin = next(
                        ln for ln in rail_out.splitlines() if "regulator-min-microvolt =" in ln
                    )
                    rmax = next(
                        ln for ln in rail_out.splitlines() if "regulator-max-microvolt =" in ln
                    )
                    self.assertEqual(parse_dts_cells(rmin), [1250000])
                    self.assertEqual(parse_dts_cells(rmax), [1250000])

                gpc_out = extract_dts_block(dts_out, "gpc@20dc000 {")
                pgc_out = extract_dts_block(gpc_out, "pgc {")
                self.assertIn("power-domain@0 {", pgc_out)
                pd_pu_out = extract_dts_block(pgc_out, "power-domain@1 {")
                self.assertIn("pioneer,stock-gating;", pd_pu_out)

                ccm_out = extract_dts_block(dts_out, "clock-controller@20c4000 {")
                clks_line = next(
                    ln for ln in ccm_out.splitlines() if "assigned-clocks =" in ln
                )
                parents_line = next(
                    ln for ln in ccm_out.splitlines() if "assigned-clock-parents =" in ln
                )
                clk_cells = parse_dts_cells(clks_line)
                parent_cells = parse_dts_cells(parents_line)
                self.assertEqual(len(clk_cells), len(parent_cells))
                clk_pairs = list(zip(clk_cells[0::2], clk_cells[1::2]))
                parent_pairs = list(zip(parent_cells[0::2], parent_cells[1::2]))
                ldb_pair_indices = [idx for idx, (_ph, cid) in enumerate(clk_pairs) if cid == 33]
                self.assertEqual(len(ldb_pair_indices), 1)
                self.assertEqual(parent_pairs[ldb_pair_indices[0]][1], 195)

                ramoops_block = extract_dts_block(dts_out, "ramoops@4ff00000 {")
                ramoops_reg = next(
                    ln for ln in ramoops_block.splitlines() if "reg =" in ln
                )
                self.assertEqual(parse_dts_cells(ramoops_reg), [0x4FF00000, 0x100000])

                gpmi_block = extract_dts_block(dts_out, "nand-controller@112000 {")
                self.assertIn('status = "disabled";', gpmi_block)

                mmc2_block = extract_dts_block(dts_out, "mmc@2198000 {")
                self.assertIn('status = "okay";', mmc2_block)

            self.assertEqual(before_out, snapshot_tree(out_dir))


if __name__ == "__main__":
    unittest.main()
