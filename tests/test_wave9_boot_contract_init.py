"""Wave 9 boot-contract QA for initramfs init, stage3_init, and sp16_wdt_keeper.

Executable runtime tests only: compiles C sources and runs the real init shell
script under temp sandbox roots with mock commands. No static source-string tests.
"""
from __future__ import annotations

import contextlib
import hashlib
import os
import signal
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
INITRAMFS_DIR = REPO_ROOT / "initramfs"
INIT_SCRIPT = INITRAMFS_DIR / "init"
STAGE3_SRC = INITRAMFS_DIR / "stage3_init.c"
FB_POSTCODE_SRC = INITRAMFS_DIR / "fb_postcode" / "fb_postcode.c"
WDT_SRC = INITRAMFS_DIR / "wdt_keeper" / "sp16_wdt_keeper.c"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave9_"))
    try:
        yield tmp_path
    finally:
        for attempt in range(10):
            try:
                import shutil

                shutil.rmtree(tmp_path)
                break
            except OSError:
                if attempt == 9:
                    import shutil

                    shutil.rmtree(tmp_path, ignore_errors=True)
                else:
                    time.sleep(0.05)


class PosixRunner:
    def __init__(self) -> None:
        self.use_wsl = False
        self.wsl_exe: str | None = None
        if os.name == "nt":
            wsl_path = shutil_which("wsl.exe") or shutil_which("wsl")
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


def shutil_which(name: str) -> str | None:
    import shutil

    return shutil.which(name)


POSIX = PosixRunner()


def _wsl_prefix() -> list[str]:
    if POSIX.use_wsl:
        assert POSIX.wsl_exe is not None
        return [POSIX.wsl_exe, "--exec"]
    return []


def _write_shim(path: Path, body: str) -> None:
    path.write_text(body, encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


def _combined(proc: subprocess.CompletedProcess[str]) -> str:
    return (proc.stdout or "") + (proc.stderr or "")


# ---------------------------------------------------------------------------
# WDT keeper
# ---------------------------------------------------------------------------


class TestWave9WdtKeeper(unittest.TestCase):
    def _compile(self, sandbox: Path) -> Path:
        bin_path = sandbox / "sp16_wdt_keeper"
        comp = POSIX.run(
            [
                "gcc",
                "-std=c99",
                "-Wall",
                "-Wextra",
                "-Werror",
                POSIX.to_posix(WDT_SRC),
                "-o",
                POSIX.to_posix(bin_path),
            ],
            cwd=REPO_ROOT,
        )
        self.assertEqual(comp.returncode, 0, msg=_combined(comp))
        self.assertTrue(bin_path.is_file())
        return bin_path

    def test_wdt_keeper_compiles(self) -> None:
        with robust_tempdir() as sandbox:
            self._compile(sandbox)

    def test_wdt_keeper_oneshot_writes_one(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = self._compile(sandbox)
            dev_file = sandbox / "wdt.dev"
            dev_file.write_text("", encoding="utf-8", newline="\n")
            proc = POSIX.run(
                [
                    POSIX.to_posix(bin_path),
                    "--dev",
                    POSIX.to_posix(dev_file),
                    "--oneshot-test",
                ],
                cwd=sandbox,
            )
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertEqual(dev_file.read_text(encoding="utf-8"), "1")

    def test_wdt_keeper_daemon_signal_exit_foreground(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = self._compile(sandbox)
            dev_file = sandbox / "wdt.dev"
            dev_file.write_text("", encoding="utf-8", newline="\n")
            pidfile = sandbox / "wdt.pid"
            cmd = _wsl_prefix() + [
                POSIX.to_posix(bin_path),
                "--dev",
                POSIX.to_posix(dev_file),
                "--interval",
                "1",
                "--pidfile",
                POSIX.to_posix(pidfile),
                "--foreground",
            ]
            proc = subprocess.Popen(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            # let it feed at least once
            time.sleep(0.3)
            self.assertIsNone(proc.poll())
            # wait for pidfile to be populated
            for _ in range(50):
                if pidfile.is_file() and pidfile.read_text(encoding="utf-8").strip():
                    break
                time.sleep(0.1)
            self.assertTrue(pidfile.is_file() and pidfile.read_text(encoding="utf-8").strip())
            pid = int(pidfile.read_text(encoding="utf-8").strip())
            if POSIX.use_wsl:
                subprocess.run(
                    [POSIX.wsl_exe, "--exec", "kill", "-TERM", str(pid)],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    check=False,
                )
            else:
                os.kill(pid, signal.SIGTERM)
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
                self.fail("wdt keeper did not exit on SIGTERM")
            self.assertEqual(proc.returncode, 0)
            self.assertFalse(pidfile.exists())
            self.assertEqual(dev_file.read_text(encoding="utf-8"), "1")

    def test_wdt_keeper_daemon_fork_signal_exit(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = self._compile(sandbox)
            dev_file = sandbox / "wdt.dev"
            dev_file.write_text("", encoding="utf-8", newline="\n")
            pidfile = sandbox / "wdt.pid"
            if POSIX.use_wsl:
                wrap_cmd = (
                    f"{POSIX.to_posix(bin_path)} --dev {POSIX.to_posix(dev_file)} "
                    f"--interval 1 --pidfile {POSIX.to_posix(pidfile)}; sleep 5"
                )
                cmd = [POSIX.wsl_exe, "--exec", "bash", "-c", wrap_cmd]
            else:
                cmd = [
                    POSIX.to_posix(bin_path),
                    "--dev",
                    POSIX.to_posix(dev_file),
                    "--interval",
                    "1",
                    "--pidfile",
                    POSIX.to_posix(pidfile),
                ]
            parent = subprocess.Popen(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            # parent process returns 0 quickly; give it time
            time.sleep(0.5)
            # wait for pidfile to be populated
            for _ in range(50):
                if pidfile.is_file() and pidfile.read_text(encoding="utf-8").strip():
                    break
                time.sleep(0.1)
            self.assertTrue(
                pidfile.is_file() and pidfile.read_text(encoding="utf-8").strip(),
                "pidfile not created by daemon",
            )
            pid = int(pidfile.read_text(encoding="utf-8").strip())
            # signal
            if POSIX.use_wsl:
                subprocess.run(
                    [POSIX.wsl_exe, "--exec", "kill", "-TERM", str(pid)],
                    check=False,
                )
            else:
                os.kill(pid, signal.SIGTERM)
            # wait for cleanup
            for _ in range(50):
                if not pidfile.exists():
                    break
                time.sleep(0.1)
            self.assertFalse(pidfile.exists(), "pidfile not removed after SIGTERM")
            self.assertEqual(dev_file.read_text(encoding="utf-8"), "1")
            try:
                parent.terminate()
                parent.wait(timeout=5)
            except Exception:
                parent.kill()
                parent.wait(timeout=5)

# ---------------------------------------------------------------------------
# stage3_init
# ---------------------------------------------------------------------------


class TestWave9Stage3Init(unittest.TestCase):
    def _compile(self, sandbox: Path) -> Path:
        bin_path = sandbox / "stage3_init"
        comp = POSIX.run(
            [
                "gcc",
                "-std=c99",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{POSIX.to_posix(INITRAMFS_DIR)}",
                POSIX.to_posix(STAGE3_SRC),
                POSIX.to_posix(FB_POSTCODE_SRC),
                "-o",
                POSIX.to_posix(bin_path),
            ],
            cwd=REPO_ROOT,
        )
        self.assertEqual(comp.returncode, 0, msg=_combined(comp))
        return bin_path

    def test_stage3_init_check_mounts(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = self._compile(sandbox)
            mounts_file = sandbox / "mounts"
            valid = (
                "tmpfs /run tmpfs rw,nosuid,nodev,mode=0755 0 0\n"
                "/dev/mtdblock5 /mnt/nand jffs2 ro 0 0\n"
            )
            mounts_file.write_text(valid, encoding="utf-8", newline="\n")
            proc = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(mounts_file)],
                cwd=sandbox,
            )
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_ZERO_FLASH_OK", proc.stdout)

            mounts_file.write_text(
                valid + "/dev/mmcblk0p1 /mnt/emmc vfat rw 0 0\n",
                encoding="utf-8",
                newline="\n",
            )
            proc2 = POSIX.run(
                [POSIX.to_posix(bin_path), "--check-mounts", POSIX.to_posix(mounts_file)],
                cwd=sandbox,
            )
            self.assertEqual(proc2.returncode, 1, msg=_combined(proc2))
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", proc2.stdout)

    def test_stage3_init_check_cmdline(self) -> None:
        with robust_tempdir() as sandbox:
            bin_path = self._compile(sandbox)
            cmdline_file = sandbox / "cmdline"
            cmdline_file.write_text(
                "console=ttymxc0,115200 sp16_qemu_smoke=1\n",
                encoding="utf-8",
                newline="\n",
            )
            proc = POSIX.run(
                [
                    POSIX.to_posix(bin_path),
                    "--check-cmdline",
                    POSIX.to_posix(cmdline_file),
                    "sp16_qemu_smoke=1",
                ],
                cwd=sandbox,
            )
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_CMDLINE_MATCH", proc.stdout)

            cmdline_file.write_text(
                "console=ttymxc0,115200\n", encoding="utf-8", newline="\n"
            )
            proc2 = POSIX.run(
                [
                    POSIX.to_posix(bin_path),
                    "--check-cmdline",
                    POSIX.to_posix(cmdline_file),
                    "sp16_qemu_smoke=1",
                ],
                cwd=sandbox,
            )
            self.assertEqual(proc2.returncode, 1, msg=_combined(proc2))
            self.assertIn("SP16_CMDLINE_MISS", proc2.stdout)


# ---------------------------------------------------------------------------
# init sandbox helpers
# ---------------------------------------------------------------------------


class Wave9AppSandboxMixin:
    def _create_app_sandbox(
        self,
        root: Path,
        *,
        mounts_text: str,
        cmdline_text: str,
        with_keys: bool = True,
        sandbox_mode: str = "1",
        udhcpc_fail: bool = False,
    ) -> dict:
        bin_dir = root / "bin"
        proc_dir = root / "proc"
        sys_dir = root / "sys"
        run_dir = root / "run"
        mnt_emmc = root / "mnt" / "emmc"
        mnt_usb = root / "mnt" / "usb"
        fb_dev = root / "fb0"
        keys_file = root / "authorized_keys"

        for d in (bin_dir, proc_dir, sys_dir, run_dir, mnt_emmc, mnt_usb):
            d.mkdir(parents=True, exist_ok=True)
        fb_dev.write_bytes(b"\x00" * 16)
        (proc_dir / "mounts").write_text(mounts_text, encoding="utf-8", newline="\n")
        (proc_dir / "cmdline").write_text(cmdline_text, encoding="utf-8", newline="\n")

        if with_keys:
            keys_file.write_text(
                "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITestKeyOnlySandbox test@example.invalid\n",
                encoding="utf-8",
                newline="\n",
            )

        ip_log = root / "ip.log"
        db_log = root / "dropbear.log"
        fb_log = root / "fb.log"
        mount_log = root / "mount.log"
        udhcpc_log = root / "udhcpc.log"
        telnetd_log = root / "telnetd.log"
        httpd_log = root / "httpd.log"
        reboot_log = root / "reboot.log"
        sync_log = root / "sync.log"
        for f in (
            ip_log,
            db_log,
            fb_log,
            mount_log,
            udhcpc_log,
            telnetd_log,
            httpd_log,
            reboot_log,
            sync_log,
        ):
            f.write_text("", encoding="utf-8", newline="\n")

        # shims
        ip_shim = bin_dir / "ip"
        _write_shim(ip_shim, '#!/bin/sh\necho "$*" >> "$MOCK_IP_LOG"\nexit 0\n')

        db_shim = bin_dir / "dropbear"
        _write_shim(db_shim, '#!/bin/sh\necho "$*" >> "$MOCK_DB_LOG"\nexit 0\n')

        fb_shim = bin_dir / "sp16-fb-postcode"
        _write_shim(fb_shim, '#!/bin/sh\necho "$*" >> "$MOCK_FB_LOG"\nexit 0\n')

        mount_shim = bin_dir / "mount"
        _write_shim(mount_shim, '#!/bin/sh\necho "$*" >> "$MOCK_MOUNT_LOG"\nexit 0\n')

        umount_shim = bin_dir / "umount"
        _write_shim(umount_shim, '#!/bin/sh\necho "$*" >> "$MOCK_UMOUNT_LOG"\nexit 0\n')

        udhcpc_shim = bin_dir / "udhcpc"
        _write_shim(
            udhcpc_shim,
            '#!/bin/sh\necho "$*" >> "$MOCK_UDHCPC_LOG"\n'
            'if [ "${MOCK_UDHCPC_FAIL:-0}" = "1" ]; then exit 1; fi\nexit 0\n',
        )

        telnetd_shim = bin_dir / "telnetd"
        _write_shim(telnetd_shim, '#!/bin/sh\necho "$*" >> "$MOCK_TELNETD_LOG"\nexit 0\n')

        httpd_shim = bin_dir / "httpd"
        _write_shim(httpd_shim, '#!/bin/sh\necho "$*" >> "$MOCK_HTTPD_LOG"\nexit 0\n')

        reboot_shim = bin_dir / "reboot"
        _write_shim(reboot_shim, '#!/bin/sh\necho "$*" >> "$MOCK_REBOOT_LOG"\nexit 0\n')

        sync_shim = bin_dir / "sync"
        _write_shim(sync_shim, '#!/bin/sh\necho "sync" >> "$MOCK_SYNC_LOG"\nexit 0\n')

        sb = {
            "root": root,
            "bin_dir": bin_dir,
            "proc": proc_dir,
            "sys": sys_dir,
            "run": run_dir,
            "mnt_emmc": mnt_emmc,
            "mnt_usb": mnt_usb,
            "fb_dev": fb_dev,
            "keys": keys_file,
            "with_keys": with_keys,
            "ip_log": ip_log,
            "db_log": db_log,
            "fb_log": fb_log,
            "mount_log": mount_log,
            "udhcpc_log": udhcpc_log,
            "telnetd_log": telnetd_log,
            "httpd_log": httpd_log,
            "reboot_log": reboot_log,
            "sync_log": sync_log,
            "umount_log": root / "umount.log",
            "sandbox_mode": sandbox_mode,
            "udhcpc_fail": udhcpc_fail,
        }
        # umount log file
        (root / "umount.log").write_text("", encoding="utf-8", newline="\n")
        sb["umount_log"] = root / "umount.log"
        return sb

    def _populate_app(
        self,
        sb: dict,
        *,
        stick_path: Path,
        app_id: str = "demo",
        app_ini=None,
        exe_name: str = "app.sh",
        exe_content=None,
        devaccess_files: dict | None = None,
        folder: str = "",
    ) -> Path:
        if not folder:
            folder = f"apps/{app_id}"
        app_dir = stick_path / folder
        app_dir.mkdir(parents=True, exist_ok=True)
        if app_ini is not None:
            p = app_dir / "app.ini"
            if isinstance(app_ini, (bytes, bytearray)):
                p.write_bytes(app_ini)
            else:
                p.write_text(app_ini, encoding="utf-8", newline="\n")
        if exe_content is not None:
            p = app_dir / exe_name
            if isinstance(exe_content, (bytes, bytearray)):
                p.write_bytes(exe_content)
            else:
                p.write_text(exe_content, encoding="utf-8", newline="\n")
            os.chmod(p, 0o755)
        if devaccess_files:
            for rel, content in devaccess_files.items():
                p = app_dir / rel if not Path(rel).is_absolute() else Path(rel)
                # allow stick-relative by prefix "stick:"? keep simple: relative to app_dir
                p.parent.mkdir(parents=True, exist_ok=True)
                if isinstance(content, (bytes, bytearray)):
                    p.write_bytes(content)
                else:
                    p.write_text(content, encoding="utf-8", newline="\n")
        (stick_path / "session").mkdir(parents=True, exist_ok=True)
        return app_dir

    def _run_init(self, sb: dict, sandbox_mode: str | None = None) -> subprocess.CompletedProcess[str]:
        if sandbox_mode is None:
            sandbox_mode = sb["sandbox_mode"]
        bin_dir = sb["bin_dir"]
        root = sb["root"]
        env_vars = {
            "PATH": POSIX.to_posix(bin_dir) + ":/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            "SP16_SANDBOX_MODE": sandbox_mode,
            "SP16_PROC_ROOT": POSIX.to_posix(sb["proc"]),
            "SP16_SYS_ROOT": POSIX.to_posix(sb["sys"]),
            "SP16_FB_DEV": POSIX.to_posix(sb["fb_dev"]),
            "SP16_FB_TOOL": POSIX.to_posix(bin_dir / "sp16-fb-postcode"),
            "SP16_IP_CMD": POSIX.to_posix(bin_dir / "ip"),
            "SP16_DROPBEAR_BIN": POSIX.to_posix(bin_dir / "dropbear"),
            "SP16_DROPBEAR_KEYS": POSIX.to_posix(sb["keys"]) if sb["with_keys"] else "/nonexistent/authorized_keys",
            "SP16_UDHCPC_CMD": POSIX.to_posix(bin_dir / "udhcpc"),
            "SP16_TELNETD_CMD": POSIX.to_posix(bin_dir / "telnetd"),
            "SP16_HTTPD_CMD": POSIX.to_posix(bin_dir / "httpd"),
            "SP16_MOUNT_CMD": POSIX.to_posix(bin_dir / "mount"),
            "SP16_UMOUNT_CMD": POSIX.to_posix(bin_dir / "umount"),
            "SP16_REBOOT_CMD": POSIX.to_posix(bin_dir / "reboot"),
            "SP16_RUN_DIR": POSIX.to_posix(sb["run"]),
            "SP16_MNT_EMMC": POSIX.to_posix(sb["mnt_emmc"]),
            "SP16_MNT_USB": POSIX.to_posix(sb["mnt_usb"]),
            "SP16_EMMC_DEV": "/dev/mmcblk0p1",
            "SP16_USB_DEV": "/dev/sda1",
            "SP16_WDT_KEEPER": "/nonexistent/sp16-wdt-keeper",
            "SP16_WDT_DEV": "/nonexistent/watchdog",
            "MOCK_IP_LOG": POSIX.to_posix(sb["ip_log"]),
            "MOCK_DB_LOG": POSIX.to_posix(sb["db_log"]),
            "MOCK_FB_LOG": POSIX.to_posix(sb["fb_log"]),
            "MOCK_MOUNT_LOG": POSIX.to_posix(sb["mount_log"]),
            "MOCK_UMOUNT_LOG": POSIX.to_posix(sb["umount_log"]),
            "MOCK_UDHCPC_LOG": POSIX.to_posix(sb["udhcpc_log"]),
            "MOCK_TELNETD_LOG": POSIX.to_posix(sb["telnetd_log"]),
            "MOCK_HTTPD_LOG": POSIX.to_posix(sb["httpd_log"]),
            "MOCK_REBOOT_LOG": POSIX.to_posix(sb["reboot_log"]),
            "MOCK_SYNC_LOG": POSIX.to_posix(sb["sync_log"]),
            "MOCK_UDHCPC_FAIL": "1" if sb["udhcpc_fail"] else "0",
        }
        return POSIX.run(["sh", POSIX.to_posix(INIT_SCRIPT)], env_vars=env_vars, cwd=REPO_ROOT)


# ---------------------------------------------------------------------------
# App id validation
# ---------------------------------------------------------------------------


RO_MOUNTS = "tmpfs /run tmpfs rw 0 0\n"


class TestWave9AppIdValidation(Wave9AppSandboxMixin, unittest.TestCase):
    DEFAULT_EXE = "#!/bin/sh\necho \"APP_STARTED:$0\"\nexit 0\n"

    def test_valid_app_id_passes(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_APP_STATUS: starting demo", proc.stdout)
            self.assertNotIn("SP16_APP_ERR", _combined(proc))

    def test_invalid_app_ids_rejected(self) -> None:
        cases = ["..", "a/b", "A" * 33, "bad.id"]
        for bad in cases:
            with self.subTest(app_id=bad), robust_tempdir() as sandbox:
                sb = self._create_app_sandbox(
                    sandbox,
                    mounts_text=RO_MOUNTS,
                    cmdline_text=f"console=ttymxc0,115200 sp16_app={bad} sp16_source=usb\n",
                )
                proc = self._run_init(sb)
                self.assertNotEqual(proc.returncode, 0, msg=_combined(proc))
                self.assertIn("SP16_APP_ERR", _combined(proc))


# ---------------------------------------------------------------------------
# Source mounting & folder traversal
# ---------------------------------------------------------------------------


class TestWave9SourceAndFolder(Wave9AppSandboxMixin, unittest.TestCase):
    DEFAULT_EXE = "#!/bin/sh\necho \"APP_STARTED:$0\"\nexit 0\n"

    def test_source_emmc_mounts(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=emmc\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_emmc"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            mount_lines = sb["mount_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(
                any("/dev/mmcblk0p1" in ln and POSIX.to_posix(sb["mnt_emmc"]) in ln for ln in mount_lines),
                msg=str(mount_lines),
            )
            self.assertTrue(any("-t vfat" in ln for ln in mount_lines))

    def test_source_usb_default_mounts(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            mount_lines = sb["mount_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(
                any("/dev/sda1" in ln and POSIX.to_posix(sb["mnt_usb"]) in ln for ln in mount_lines),
                msg=str(mount_lines),
            )

    def test_sp16_folder_traversal_rejected(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb sp16_folder=../evil\n",
            )
            proc = self._run_init(sb)
            self.assertNotEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_APP_ERR", _combined(proc))


# ---------------------------------------------------------------------------
# app.ini parsing
# ---------------------------------------------------------------------------


class TestWave9AppIni(Wave9AppSandboxMixin, unittest.TestCase):
    def test_bom_utf8(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = b"\xef\xbb\xbfexe=app.sh\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\necho APP_OK\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_APP_STATUS: starting demo", proc.stdout)

    def test_crlf(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = b"exe=app.sh\r\nargs=--foo\r\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\necho \"ARGS=$*\"\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("ARGS=--foo", proc.stdout)

    def test_spaces_around_equals(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "  exe   =   app.sh  \n  args =  hello world  \n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\necho \"ARGS=$*\"\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("ARGS=hello world", proc.stdout)

    def test_value_too_long_rejected(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            long_val = "a" * 256
            ini = f"exe={long_val}\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertNotEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("value too long", _combined(proc))

    def test_exe_traversal_rejected(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            for ini in ("exe=../evil.sh\n", "exe=/bin/sh\n"):
                # recreate
                stick = sb["mnt_usb"]
                app_dir = stick / "apps" / "demo"
                app_dir.mkdir(parents=True, exist_ok=True)
                (app_dir / "app.ini").write_text(ini, encoding="utf-8", newline="\n")
                proc = self._run_init(sb)
                self.assertNotEqual(proc.returncode, 0, msg=_combined(proc))
                self.assertIn("SP16_APP_ERR", _combined(proc))

    def test_data_none_vs_default(self) -> None:
        # none
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\ndata=none\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\necho \"DATA=${SP16_APP_DATA:-}\"\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("DATA=", proc.stdout)
            # default data dir should not be created for none
            self.assertFalse((sb["mnt_usb"] / "data" / "demo").exists())
        # default
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content="#!/bin/sh\necho \"DATA=${SP16_APP_DATA:-}\"\nexit 0\n",
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertTrue((sb["mnt_usb"] / "data" / "demo").is_dir())
            self.assertIn(POSIX.to_posix(sb["mnt_usb"] / "data" / "demo"), proc.stdout)

    def test_run_from_ram_vs_stick(self) -> None:
        exe = "#!/bin/sh\necho \"EXE_PATH=$0\"\nexit 0\n"
        # ram
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\nrun_from=ram\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content=exe,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn(POSIX.to_posix(sb["run"]), proc.stdout)
            self.assertTrue((sb["run"] / "sp16-app" / "demo" / "app.sh").is_file())
        # stick
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\nrun_from=stick\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content=exe,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn(POSIX.to_posix(sb["mnt_usb"]), proc.stdout)

    def test_repeatable_env_with_stick_and_app_dir(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\nenv=FOO=$STICK/foo\nenv=BAR=$APP_DIR/bar\n"
            exe = "#!/bin/sh\necho \"FOO=$FOO\"\necho \"BAR=$BAR\"\nexit 0\n"
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content=exe,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            stick_posix = POSIX.to_posix(sb["mnt_usb"])
            appdir_posix = stick_posix + "/apps/demo"
            self.assertIn(f"FOO={stick_posix}/foo", proc.stdout)
            self.assertIn(f"BAR={appdir_posix}/bar", proc.stdout)

    def test_conf_and_prefix_exported(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            ini = "exe=app.sh\nconf=myconf\nprefix=myprefix\n"
            exe = (
                "#!/bin/sh\n"
                "echo \"CONF=${SP16_APP_CONF:-}\"\n"
                "echo \"PREFIX=${SP16_APP_PREFIX:-}\"\n"
                "exit 0\n"
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini=ini,
                exe_content=exe,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("CONF=myconf", proc.stdout)
            self.assertIn("PREFIX=myprefix", proc.stdout)


# ---------------------------------------------------------------------------
# devaccess gating
# ---------------------------------------------------------------------------


class TestWave9DevAccess(Wave9AppSandboxMixin, unittest.TestCase):
    DEFAULT_EXE = "#!/bin/sh\necho APP_OK\nexit 0\n"

    def test_zero_listeners_by_default(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertEqual(sb["db_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(sb["telnetd_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(sb["httpd_log"].read_text(encoding="utf-8").strip(), "")
            self.assertFalse((sb["run"] / "sp16-status.json").exists())

    def test_bare_devaccess_enables_ssh_http_only(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
                devaccess_files={"devaccess": ""},
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertNotEqual(sb["db_log"].read_text(encoding="utf-8").strip(), "")
            self.assertNotEqual(sb["httpd_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(sb["telnetd_log"].read_text(encoding="utf-8").strip(), "")
            # status files
            status = (sb["run"] / "sp16-status.json").read_text(encoding="utf-8")
            app_status = (sb["run"] / "sp16-app-status.json").read_text(encoding="utf-8")
            self.assertIn("demo", status)
            self.assertIn("running", status)
            self.assertIn("demo", app_status)
            # httpd invoked with run root
            httpd_lines = sb["httpd_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any(POSIX.to_posix(sb["run"]) in ln for ln in httpd_lines))

    def test_devaccess_conf_telnet_1_enables_telnetd(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
                devaccess_files={"devaccess.conf": "telnet=1\n"},
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertNotEqual(sb["telnetd_log"].read_text(encoding="utf-8"), "")

    def test_sp16_dev_enables_telnetd(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb sp16_dev=1\n",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertNotEqual(sb["telnetd_log"].read_text(encoding="utf-8"), "")
            self.assertEqual(sb["db_log"].read_text(encoding="utf-8").strip(), "")
            self.assertEqual(sb["httpd_log"].read_text(encoding="utf-8").strip(), "")


# ---------------------------------------------------------------------------
# Networking
# ---------------------------------------------------------------------------


class TestWave9Networking(Wave9AppSandboxMixin, unittest.TestCase):
    DEFAULT_EXE = "#!/bin/sh\necho APP_OK\nexit 0\n"

    def test_udhcpc_success_skips_ip(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb sp16_ip=192.0.2.16/24\n",
                udhcpc_fail=False,
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_NET_UP: eth0 192.0.2.16/24", proc.stdout)
            udhcpc_lines = sb["udhcpc_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("-i eth0" in ln or "-i" in ln and "eth0" in ln for ln in udhcpc_lines))
            self.assertEqual(sb["ip_log"].read_text(encoding="utf-8").strip(), "")

    def test_udhcpc_fail_fallback_sp16_ip(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb sp16_ip=192.0.2.16/24\n",
                udhcpc_fail=True,
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            ip_lines = sb["ip_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("addr add 192.0.2.16/24 dev eth0" in ln for ln in ip_lines))

    def test_udhcpc_fail_fallback_link_local(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
                udhcpc_fail=True,
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_NET_UP: eth0 169.254.16.16/16", proc.stdout)
            ip_lines = sb["ip_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("addr add 169.254.16.16/16 dev eth0" in ln for ln in ip_lines))


# ---------------------------------------------------------------------------
# k612 / cleanup / reboot
# ---------------------------------------------------------------------------


class TestWave9K612Cleanup(Wave9AppSandboxMixin, unittest.TestCase):
    DEFAULT_EXE = "#!/bin/sh\necho APP_OK\nexit 0\n"

    def test_k612_reset_sync_bootmenu_remount(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
                sandbox_mode="1",
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb, sandbox_mode="1")
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            k612_path = sb["mnt_usb"] / "session" / "k612.boots"
            self.assertTrue(k612_path.is_file())
            self.assertEqual(k612_path.read_text(encoding="utf-8").strip(), "0")
            # sync called at least twice (before launch + after sleep)
            sync_lines = sb["sync_log"].read_text(encoding="utf-8").splitlines()
            self.assertGreaterEqual(len(sync_lines), 2)
            # bootmenu.next created with menu
            bm = sb["mnt_usb"] / "bootmenu.next"
            self.assertTrue(bm.is_file())
            self.assertEqual(bm.read_text(encoding="utf-8").strip(), "menu")
            # RO remount
            mount_lines = sb["mount_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("remount,ro" in ln for ln in mount_lines))

    def test_reboot_invocation_non_sandbox(self) -> None:
        with robust_tempdir() as sandbox:
            sb = self._create_app_sandbox(
                sandbox,
                mounts_text=RO_MOUNTS,
                cmdline_text="console=ttymxc0,115200 sp16_app=demo sp16_source=usb\n",
                sandbox_mode="0",
                udhcpc_fail=False,
            )
            self._populate_app(
                sb,
                stick_path=sb["mnt_usb"],
                app_id="demo",
                app_ini="exe=app.sh\n",
                exe_content=self.DEFAULT_EXE,
            )
            proc = self._run_init(sb, sandbox_mode="0")
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            reboot_lines = sb["reboot_log"].read_text(encoding="utf-8").splitlines()
            self.assertTrue(any("-f" in ln for ln in reboot_lines), msg=str(reboot_lines))


if __name__ == "__main__":
    unittest.main()
