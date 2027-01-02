"""Wave 9 boot-contract QA for the 6.12 app start (initramfs/init ->
initramfs/sp16-app-init.sh + sp16-bootlib.sh), stage3_init and the sp16-wdog
WDOG1 keeper.

Executable runtime tests only: compiles the C sources and runs the real init
scripts in SP16_SANDBOX_MODE=1 under temporary roots (fake /proc, a fake FAT
volume, shims for the framebuffer tool, splash, ip, dropbear, the cache flush
and the restart command). Every run is bounded by a timeout and killed as a
process group, so a regression that loops cannot hang the suite.

PR #26 replaced #21's app path (sp16_wdt_keeper, SP16_APP_STATUS markers,
run_from/devaccess.conf) with the hardware-proven start; these tests follow
the new contract: SP16_K612_* markers, bootmenu.next, k612.boots, sp16_dev=.
As PID 1 the script waits for the watchdog reset forever by design and calls
the system's mount/reboot. Only the internal storage tests leave the sandbox:
there those commands are fakes, the fake reboot ends the script and nothing
runs as root.
"""
from __future__ import annotations

import contextlib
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
APP_INIT = INITRAMFS_DIR / "sp16-app-init.sh"
SELFTEST = INITRAMFS_DIR / "selftest-init612.sh"
STAGE3_SRC = INITRAMFS_DIR / "stage3_init.c"
FB_POSTCODE_SRC = INITRAMFS_DIR / "fb_postcode" / "fb_postcode.c"
WDOG_SRC = INITRAMFS_DIR / "sp16_wdog" / "sp16-wdog.c"
RUN_TIMEOUT_S = 120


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




def run_bounded(argv: list[str], env: dict[str, str], timeout: int = RUN_TIMEOUT_S,
                cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    """Run in a new session; on timeout kill the whole process group and fail."""
    proc = subprocess.Popen(
        _wsl_prefix() + argv,
        cwd=str(cwd or REPO_ROOT),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        start_new_session=True,
    )
    try:
        out, err = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        with contextlib.suppress(ProcessLookupError):
            os.killpg(proc.pid, signal.SIGKILL)
        out, err = proc.communicate()
        raise AssertionError(f"{argv[-1]} did not finish in {timeout} s\n{out}{err}")
    return subprocess.CompletedProcess(argv, proc.returncode, out, err)


# PID 1 from stage3_init.c with every call that reaches the system replaced.
# Each step is printed as an EV line. SHIM_DIR holds the files it reads.
PID1_HARNESS_C = r"""
#define main stage3_main
#include "stage3_init.c"
#undef main
#include <stdarg.h>
#include <stdlib.h>

int __real_open(const char *path, int flags, ...);
FILE *__real_fopen(const char *path, const char *mode);

static const char *shim(const char *name)
{
    static char path[512];

    snprintf(path, sizeof(path), "%s/%s", getenv("SHIM_DIR"), name);
    return path;
}

static void event(const char *what)
{
    printf("EV %s\n", what);
    fflush(stdout);
}

int __wrap_open(const char *path, int flags, ...)
{
    if (strcmp(path, "/sys/firmware/devicetree/base/compatible") == 0)
        return __real_open(shim("compatible"), flags);
    if (strcmp(path, "/proc/cmdline") == 0)
        return __real_open(shim("cmdline"), flags);
    if (strcmp(path, "/proc/mounts") == 0)
        return __real_open(shim("mounts"), flags);
    if (strcmp(path, "/sys/devices/system/cpu/online") == 0)
        return __real_open(shim("cpus"), flags);
    if (strcmp(path, "/dev/spidev0.1") == 0)
        event("panel");
    else if (strcmp(path, "/dev/fb0") == 0)
        event("paint");
    errno = ENOENT;
    return -1;
}

FILE *__wrap_fopen(const char *path, const char *mode)
{
    static unsigned int reads;
    FILE *file;

    if (strcmp(path, "/proc/interrupts") != 0)
        return NULL;
    file = __real_fopen(shim("interrupts"), "w");
    fprintf(file, " 29: %u 1 1 1 GIC-0 29 Level twd\n", ++reads);
    fclose(file);
    return __real_fopen(shim("interrupts"), mode);
}

int __wrap_sysinfo(struct sysinfo *info)
{
    memset(info, 0, sizeof(*info));
    info->totalram = 1000;
    info->mem_unit = 1U << 20;
    return 0;
}

int __wrap_mount(const char *s, const char *t, const char *f, unsigned long n, const void *d)
{
    (void)s; (void)t; (void)f; (void)n; (void)d;
    return 0;
}

int __wrap_mkdir(const char *path, mode_t mode)
{
    (void)path; (void)mode;
    return 0;
}

int __wrap_access(const char *path, int mode)
{
    (void)path; (void)mode;
    return 0;
}

pid_t __wrap_fork(void)
{
    event("keeper");
    return 100;
}

int __wrap_execv(const char *path, char *const argv[])
{
    printf("EV exec %s %s\n", path, argv[1]);
    exit(0);
}

int __wrap_pause(void)
{
    event("parked");
    exit(0);
}

int __wrap_reboot(int how)
{
    (void)how;
    event("reboot");
    exit(0);
}

void __wrap_sync(void)
{
}

int main(void)
{
    return run_pid1_init();
}
"""
PID1_WRAPPED = ("open", "fopen", "sysinfo", "mount", "mkdir", "access", "fork", "execv", "pause",
                "reboot", "sync")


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

    def test_stage3_init_pid1_starts_apps_on_both_units(self) -> None:
        djs, sp16 = "pioneer,djs1000", "pioneer,toraiz-sp16"
        app, dev = "sp16_app=demo", "sp16_app=demo sp16_dev=ssh"
        run = "exec /bin/sh /etc/sp16-init.sh"
        good, two_cores = "0-3\n", "0-1\n"
        flash = "/dev/mtdblock5 /mnt/flash jffs2 rw 0 0\n"
        cases = (
            # board, command line, cores, mounts, steps in order
            (sp16, app, good, "", ["keeper", run]),
            (sp16, dev, good, "", ["keeper", "paint", run]),
            (sp16, "", good, "", ["paint", run]),
            (djs, app, good, "", ["DJS_BRINGUP_OK", "keeper", run]),
            (djs, dev, good, "", ["DJS_BRINGUP_OK", "keeper", "paint", run]),
            (djs, app, two_cores, "", ["DJS_BRINGUP_FAIL", "panel", "parked"]),
            (djs, dev, two_cores, "", ["DJS_BRINGUP_FAIL", "panel", "parked"]),
            (djs, "", good, "", ["DJS_BRINGUP_OK", "panel", "parked"]),
            (djs, "", two_cores, "", ["DJS_BRINGUP_FAIL", "panel", "parked"]),
            (djs, app, good, flash, ["panel", "parked"]),
            (djs, app + " sp16_qemu_smoke=1", good, "", ["DJS_BRINGUP_OK", "paint", "reboot"]),
        )
        with robust_tempdir() as sandbox:
            source, binary = sandbox / "pid1.c", sandbox / "pid1"
            source.write_text(PID1_HARNESS_C, encoding="ascii", newline="\n")
            comp = POSIX.run(
                ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", f"-I{POSIX.to_posix(INITRAMFS_DIR)}",
                 POSIX.to_posix(source), POSIX.to_posix(FB_POSTCODE_SRC),
                 "-Wl," + ",".join(f"--wrap={name}" for name in PID1_WRAPPED),
                 "-o", POSIX.to_posix(binary)],
                cwd=sandbox,
            )
            self.assertEqual(comp.returncode, 0, msg=_combined(comp))
            for board, cmdline, cpus, mounts, steps in cases:
                with self.subTest(board=board, cmdline=cmdline, cpus=cpus.strip(), mounts=mounts):
                    for name, content in (("compatible", board + "\0fsl,imx6q\0"), ("cmdline", cmdline + "\n"),
                                          ("cpus", cpus), ("mounts", mounts)):
                        (sandbox / name).write_bytes(content.encode())
                    proc = POSIX.run(["env", f"SHIM_DIR={POSIX.to_posix(sandbox)}", "timeout", "20",
                                      POSIX.to_posix(binary)], cwd=sandbox)
                    self.assertEqual(proc.returncode, 0, msg=_combined(proc))
                    seen = [line.removeprefix("EV ") for line in proc.stdout.splitlines()
                            if line.startswith(("EV ", "DJS_BRINGUP_"))]
                    self.assertEqual(seen, steps, msg=_combined(proc))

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
# sp16-wdog (the single WDOG1 keeper of the 6.12 app start)
# ---------------------------------------------------------------------------


@unittest.skipIf(POSIX.use_wsl, "signals to a WSL process are not portable")
class TestWave9Wdog(unittest.TestCase):
    def _compile(self, sandbox: Path) -> Path:
        bin_path = sandbox / "sp16-wdog"
        comp = POSIX.run(
            ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O2",
             POSIX.to_posix(WDOG_SRC), "-o", POSIX.to_posix(bin_path)],
            cwd=REPO_ROOT,
        )
        self.assertEqual(comp.returncode, 0, msg=_combined(comp))
        return bin_path

    def test_wdog_feeds_ignores_term_and_answers_restart(self) -> None:
        with robust_tempdir() as sb:
            wdog = self._compile(sb)
            dev, pidf, ack, log = sb / "wd", sb / "wd.pid", sb / "wd.ack", sb / "wd.out"
            dev.write_bytes(b"")
            with open(log, "w", encoding="utf-8") as out:
                proc = subprocess.Popen(
                    [str(wdog), "--dev", str(dev), "--interval", "1", "--pidfile", str(pidf),
                     "--ackfile", str(ack), "--foreground"],
                    stdout=out, stderr=subprocess.STDOUT, start_new_session=True,
                )
            try:
                for _ in range(50):
                    if pidf.is_file() and pidf.read_text(encoding="utf-8").strip():
                        break
                    time.sleep(0.1)
                self.assertEqual(pidf.read_text(encoding="utf-8").strip(), str(proc.pid))
                time.sleep(2)
                # PID 1 sends SIGTERM to everything at a restart: the keeper must survive it
                proc.send_signal(signal.SIGTERM)
                time.sleep(1)
                self.assertIsNone(proc.poll(), "keeper died on SIGTERM")
                fed = dev.read_bytes()
                self.assertGreaterEqual(len(fed), 2, "keeper did not feed")
                self.assertNotIn(b"V", fed, "magic close written: the watchdog would stop")
                # SIGUSR1 = restart: 1 s time-out, then no more feeding
                proc.send_signal(signal.SIGUSR1)
                time.sleep(1.5)
                self.assertIn("SP16_WDOG_RESTART", log.read_text(encoding="utf-8"))
                self.assertRegex(ack.read_text(encoding="utf-8"), r"^(timeout|error) [0-9]+")
                size = dev.stat().st_size
                time.sleep(2.2)
                self.assertEqual(dev.stat().st_size, size, "still feeding after the restart request")
            finally:
                with contextlib.suppress(ProcessLookupError):
                    os.killpg(proc.pid, signal.SIGKILL)
                proc.wait(timeout=5)

    def test_wdog_flush(self) -> None:
        with robust_tempdir() as sb:
            wdog = self._compile(sb)
            target = sb / "flushme"
            target.write_bytes(b"x")
            ok = POSIX.run([POSIX.to_posix(wdog), "--flush", POSIX.to_posix(target)])
            self.assertEqual(ok.returncode, 0, msg=_combined(ok))
            missing = POSIX.run([POSIX.to_posix(wdog), "--flush", POSIX.to_posix(sb / "nothere")])
            self.assertEqual(missing.returncode, 1, msg=_combined(missing))


# ---------------------------------------------------------------------------
# the app start (initramfs/init with sp16_app= -> sp16-app-init.sh), sandbox
# ---------------------------------------------------------------------------

BASE_CMDLINE = (
    "console=ttymxc0,115200 panic=10 sp16_app=demo sp16_source=emmc "
    "sp16_folder=sp16boot sp16_contract=0.2"
)


class Wave9AppSandboxMixin:
    def make_case(self, root: Path, cmdline: str = BASE_CMDLINE, ini: str | None = None,
                  exe: str | None = None, exe_name: str = "app") -> dict[str, Path]:
        proc_dir, run_dir, vol, bin_dir = root / "proc", root / "run", root / "vol", root / "bin"
        session = vol / "sp16boot"
        app_dir = session / "apps" / "demo"
        for d in (proc_dir, root / "sys", run_dir, app_dir, bin_dir):
            d.mkdir(parents=True, exist_ok=True)
        (proc_dir / "cmdline").write_text(cmdline + "\n", encoding="utf-8")
        (proc_dir / "mounts").write_text(
            "rootfs / rootfs rw 0 0\n/dev/mmcblk0p1 /mnt/emmc vfat ro 0 0\n", encoding="utf-8"
        )
        (proc_dir / "uptime").write_text("5.00 1.00\n", encoding="utf-8")
        (proc_dir / "loadavg").write_text("", encoding="utf-8")
        (root / "fb0").write_bytes(b"")
        calls = root / "calls.log"
        calls.write_text("", encoding="utf-8")
        _write_shim(bin_dir / "shim", f'#!/bin/sh\necho "$*" >> "{calls}"\nexit 0\n')
        _write_shim(bin_dir / "reboot", f'#!/bin/sh\necho "reboot $*" >> "{calls}"\nexit 0\n')
        _write_shim(bin_dir / "fsync", f'#!/bin/sh\necho "fsync $*" >> "{calls}"\nexit 0\n')
        if ini is not None:
            (app_dir / "app.ini").write_text(ini, encoding="utf-8", newline="")
        if exe is not None:
            p = app_dir / exe_name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(exe, encoding="utf-8", newline="\n")
            os.chmod(p, 0o755)
        return {"root": root, "proc": proc_dir, "run": run_dir, "vol": vol, "session": session,
                "app_dir": app_dir, "bin": bin_dir, "calls": calls}

    def run_init(self, c: dict[str, Path], **extra: str) -> subprocess.CompletedProcess[str]:
        b = c["bin"]
        env = {
            "PATH": "/usr/sbin:/usr/bin:/sbin:/bin",
            "SP16_SANDBOX_MODE": "1",
            "SP16_PROC_ROOT": POSIX.to_posix(c["proc"]),
            "SP16_SYS_ROOT": POSIX.to_posix(c["root"] / "sys"),
            "SP16_RUN_DIR": POSIX.to_posix(c["run"]),
            "SP16_MNT": POSIX.to_posix(c["vol"]),
            "SP16_FB_DEV": POSIX.to_posix(c["root"] / "fb0"),
            "SP16_FB_TOOL": POSIX.to_posix(b / "shim"),
            "SP16_SPLASH_TOOL": POSIX.to_posix(b / "shim"),
            "SP16_IP_CMD": POSIX.to_posix(b / "shim"),
            "SP16_DROPBEAR_BIN": POSIX.to_posix(b / "shim"),
            "SP16_APP_GOOD_SEC": "1",
            "SP16_REBOOT_CMD": POSIX.to_posix(b / "reboot") + " -f",
            "SP16_FSYNC_CMD": POSIX.to_posix(b / "fsync"),
        }
        env.update(extra)
        # through /init: the plain bring-up must hand sp16_app= starts over
        return run_bounded(["sh", POSIX.to_posix(INIT_SCRIPT)], env)

    @staticmethod
    def calls(c: dict[str, Path]) -> list[str]:
        return c["calls"].read_text(encoding="utf-8").splitlines()

    @staticmethod
    def next_of(c: dict[str, Path]) -> str:
        p = c["session"] / "bootmenu.next"
        return p.read_text(encoding="utf-8").strip() if p.is_file() else ""


class TestWave9AppStart(Wave9AppSandboxMixin, unittest.TestCase):
    def test_happy_path_env_args_boots_reset_next_and_restart(self) -> None:
        with robust_tempdir() as root:
            run_dir = root / "run"
            exe = (
                "#!/bin/sh\n"
                '{ echo "args=$*"; echo "pwd=$(pwd)"; '
                "env | grep -E '^(BOOTMENU_|HOME=|GREETING=)' | sort; } > \"$BOOTMENU_STICK/env.out\"\n"
                "sleep 2\n"
                f'echo other_app > "{POSIX.to_posix(run_dir)}/sp16-next"\n'
                "exit 3\n"
            )
            c = self.make_case(
                root,
                ini="﻿name = Demo\r\nexe=bin/run.sh\r\nkernel=6.12\r\nargs=one two\r\n"
                    "env=GREETING=hi ${STICK}\r\nenv=bad-name=x\r\n",
                exe=exe,
                exe_name="bin/run.sh",
            )
            s = c["session"]
            (s / "k612.boots").write_text("2\n", encoding="utf-8")
            proc = self.run_init(c)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            env_out = (s / "env.out").read_text(encoding="utf-8").splitlines()
            self.assertEqual(env_out[0], "args=one two")
            self.assertEqual(env_out[1], f"pwd={POSIX.to_posix(c['app_dir'])}")
            self.assertIn(f"BOOTMENU_STICK={POSIX.to_posix(s)}", env_out)
            self.assertIn("BOOTMENU_APP_ID=demo", env_out)
            self.assertIn("BOOTMENU_KERNEL=6.12", env_out)
            self.assertIn(f"GREETING=hi {POSIX.to_posix(s)}", env_out)
            self.assertIn(f"HOME={POSIX.to_posix(s)}/data/demo", env_out)
            self.assertNotIn("bad-name", "".join(env_out))
            self.assertEqual((s / "k612.boots").read_text(encoding="utf-8").strip(), "0")
            self.assertEqual(self.next_of(c), "other_app")
            out = _combined(proc)
            for marker in ("SP16_K612_INIT", "SP16_ZERO_FLASH_OK", "SP16_K612_APPINI", "SP16_K612_APP_START",
                           "SP16_K612_BOOTS_RESET", "SP16_K612_APP_EXIT", "SP16_K612_NEXT",
                           "SP16_K612_RESTART", "SP16_K612_SYSRQ_B", "SP16_K612_REBOOT_F"):
                self.assertIn(marker, out)
            # restart: cache flush of the volume, then the reboot command (-f) last
            seq = [ln for ln in self.calls(c) if ln.startswith(("fsync", "reboot"))]
            self.assertEqual(seq, [f"fsync {POSIX.to_posix(c['vol'])}", "reboot -f"])
            self.assertEqual((c["proc"] / "sysrq-trigger").read_text(encoding="utf-8").strip(), "b")
            self.assertEqual(list(c["vol"].rglob("*.tmp")), [])

    def test_quick_crash_keeps_boots_and_returns_to_menu(self) -> None:
        with robust_tempdir() as root:
            c = self.make_case(root, ini="name=Demo\nexe=crash\nkernel=6.12\n",
                               exe="#!/bin/sh\nexit 1\n", exe_name="crash")
            (c["session"] / "k612.boots").write_text("2\n", encoding="utf-8")
            proc = self.run_init(c)
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertEqual((c["session"] / "k612.boots").read_text(encoding="utf-8").strip(), "2")
            self.assertEqual(self.next_of(c), "menu")
            self.assertIn("SP16_K612_APP_FAILED", _combined(proc))
            self.assertFalse(any("-R -s" in ln for ln in self.calls(c)), "dropbear without sp16_dev")

    def _assert_refused(self, c: dict[str, Path], proc: subprocess.CompletedProcess[str]) -> None:
        self.assertEqual(proc.returncode, 0, msg=_combined(proc))
        self.assertEqual(self.next_of(c), "menu", msg=_combined(proc))
        self.assertFalse((c["session"] / "RAN").exists(), "app ran")
        self.assertIn("reboot -f", self.calls(c))

    def test_app_ini_refusals(self) -> None:
        cases = {
            "kernel=stock": "name=D\nexe=app\nkernel=stock\n",
            "no kernel": "name=D\nexe=app\n",
            "exe traversal": "name=D\nexe=../demo/app\nkernel=6.12\n",
            "exe absolute": "name=D\nexe=/bin/sh\nkernel=6.12\n",
            "exe missing": "name=D\nexe=nothere\nkernel=6.12\n",
            "value too long": f"name=D\nexe=app\nkernel=6.12\ndescription={'0' * 300}\n",
            "no name": "exe=app\nkernel=6.12\n",
            "data traversal": "name=D\nexe=app\nkernel=6.12\ndata=../x\n",
        }
        for label, ini in cases.items():
            with self.subTest(label), robust_tempdir() as root:
                c = self.make_case(root, ini=ini, exe='#!/bin/sh\ntouch "$BOOTMENU_STICK/RAN"\n')
                self._assert_refused(c, self.run_init(c))

    def test_invalid_app_ids_refused(self) -> None:
        for bad in ("../demo", "a/b", "Demo", "A" * 33, "bad.id"):
            with self.subTest(bad), robust_tempdir() as root:
                c = self.make_case(
                    root, cmdline=BASE_CMDLINE.replace("sp16_app=demo", f"sp16_app={bad}"),
                    ini="name=D\nexe=app\nkernel=6.12\n", exe='#!/bin/sh\ntouch "$BOOTMENU_STICK/RAN"\n',
                )
                self._assert_refused(c, self.run_init(c))

    def test_bad_folder_or_source_writes_nothing(self) -> None:
        for label, cmdline in (
            ("folder traversal", BASE_CMDLINE.replace("sp16_folder=sp16boot", "sp16_folder=../etc")),
            ("source nand", BASE_CMDLINE.replace("sp16_source=emmc", "sp16_source=nand")),
        ):
            with self.subTest(label), robust_tempdir() as root:
                c = self.make_case(root, cmdline=cmdline)
                proc = self.run_init(c)
                self.assertEqual(proc.returncode, 0, msg=_combined(proc))
                self.assertEqual([p for p in c["vol"].rglob("*") if p.is_file()], [])
                self.assertIn("reboot -f", self.calls(c))

    def test_zero_flash_rw_mount_refused_before_start(self) -> None:
        with robust_tempdir() as root:
            c = self.make_case(root, ini="name=D\nexe=app\nkernel=6.12\n",
                               exe='#!/bin/sh\ntouch "$BOOTMENU_STICK/RAN"\n')
            with open(c["proc"] / "mounts", "a", encoding="utf-8") as fh:
                fh.write("/dev/mtdblock3 /x jffs2 rw 0 0\n")
            proc = self.run_init(c)
            self.assertIn("SP16_ZERO_FLASH_VIOLATION", _combined(proc))
            self.assertFalse((c["session"] / "RAN").exists())
            # refused before any mount: nothing new on the volume
            self.assertEqual({p.name for p in c["vol"].rglob("*") if p.is_file()}, {"app.ini", "app"})

    def test_test_device_services_only_with_sp16_dev(self) -> None:
        for dev, want_ssh in (("", False), (" sp16_dev=ssh,http", True)):
            with self.subTest(dev or "none"), robust_tempdir() as root:
                c = self.make_case(root, cmdline=BASE_CMDLINE + dev,
                                   ini="name=D\nexe=quit\nkernel=6.12\n", exe="#!/bin/sh\nexit 0\n",
                                   exe_name="quit")
                s = c["session"]
                (s / "ssh").mkdir()
                (s / "ssh" / "authorized_keys").write_text("ssh-ed25519 AAAATEST k\n", encoding="utf-8")
                proc = self.run_init(c)
                self.assertEqual(proc.returncode, 0, msg=_combined(proc))
                ssh = any("-R -s -g -j -k" in ln for ln in self.calls(c))
                self.assertEqual(ssh, want_ssh, msg=_combined(proc))
                self.assertEqual((c["run"] / "www" / "cgi-bin" / "status").is_file(), want_ssh)
                self.assertNotIn("SP16_K612_APP_FAILED", _combined(proc))

    def test_restart_runs_the_reboot_command_and_returns(self) -> None:
        """Replaces #21's non-sandbox reboot test: the restart path is driven in
        the sandbox with SP16_REBOOT_CMD (the designed hook) and must return;
        on the unit PID 1 instead waits for the WDOG1 reset forever."""
        with robust_tempdir() as root:
            c = self.make_case(root, ini="name=D\nexe=quit\nkernel=6.12\n", exe="#!/bin/sh\nexit 0\n",
                               exe_name="quit")
            proc = self.run_init(c, SP16_RESTART_STEP_SEC="1")
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            out = _combined(proc)
            self.assertLess(out.index("SP16_K612_NEXT"), out.index("SP16_K612_SYSRQ_B"))
            self.assertLess(out.index("SP16_K612_SYSRQ_B"), out.index("SP16_K612_REBOOT_F"))
            self.assertEqual(self.calls(c)[-1], "reboot -f")
            self.assertEqual(self.next_of(c), "menu")


class TestWave9QuiesceText(Wave9AppSandboxMixin, unittest.TestCase):
    """sp16_quiesce_text: the loader's shutdown result in words."""

    def text(self, cmdline: str) -> tuple[str, int]:
        script = '. "$1"; sp16_quiesce_text "$2"; echo "status $?"'
        lib = POSIX.to_posix(INITRAMFS_DIR / "sp16-bootlib.sh")
        proc = run_bounded(["sh", "-c", script, "sh", lib, cmdline], {"PATH": "/usr/bin:/bin"})
        self.assertEqual(proc.returncode, 0, msg=_combined(proc))
        said, status = proc.stdout.splitlines()
        return said, int(status.split()[1])

    def test_each_result_is_put_into_words(self) -> None:
        none = ("no shutdown result from the loader", 1)
        partly = "not confirmed stopped: "
        cases = {
            "sp16_quiesce=0x00000000": ("every controller confirmed its stop", 0),
            "sp16_quiesce=0x00000001": (partly + "Ethernet (0x00000001)", 1),
            "sp16_quiesce=0x00000002": (partly + "USB-host (0x00000002)", 1),
            "sp16_quiesce=0x00000004": (partly + "USB-OTG (0x00000004)", 1),
            "sp16_quiesce=0x00000008": (partly + "SDMA (0x00000008)", 1),
            "sp16_quiesce=0x00000010": (partly + "SD/eMMC (0x00000010)", 1),
            "sp16_quiesce=0x00000020": (partly + "GPU/VPU (0x00000020)", 1),
            "sp16_quiesce=0x0000003f": (
                partly + "Ethernet USB-host USB-OTG SDMA SD/eMMC GPU/VPU (0x0000003f)", 1),
            "sp16_quiesce=0x00000040": (partly + "unknown (0x00000040)", 1),
            "sp16_quiesce=0xffffffff": none,
            "console=ttymxc0": none,
            "sp16_quiesce=": none,
            "sp16_quiesce=0": none,
            "sp16_quiesce=0x0": none,
            "sp16_quiesce=00000000": none,
            "sp16_quiesce=0x000000000": none,
            "sp16_quiesce=0x0000000g": none,
            # The loader's own word is the last one.
            "sp16_quiesce=0x00000000 quiet sp16_quiesce=0x00000002": (
                partly + "USB-host (0x00000002)", 1),
        }
        for cmdline, expected in cases.items():
            with self.subTest(cmdline=cmdline):
                self.assertEqual(self.text(cmdline), expected)

    def test_the_app_start_logs_the_result(self) -> None:
        with robust_tempdir() as root:
            c = self.make_case(root, cmdline=BASE_CMDLINE + " sp16_quiesce=0x00000008",
                               ini="name=D\nexe=quit\nkernel=6.12\n", exe="#!/bin/sh\nexit 0\n",
                               exe_name="quit")
            proc = self.run_init(c, SP16_RESTART_STEP_SEC="1")
            self.assertEqual(proc.returncode, 0, msg=_combined(proc))
            self.assertIn("SP16_K612_QUIESCE: not confirmed stopped: SDMA (0x00000008)", _combined(proc))


# ---------------------------------------------------------------------------
# the internal storage at /mnt/emmc, outside the sandbox with fake tools
# ---------------------------------------------------------------------------


# The script puts /bin first in PATH, so fakes on PATH would lose to the real
# tools. Shell functions win over PATH. $0 stays the script (it finds its
# library from it) and $$ is not 1, so the SP16_* hooks apply.
UNIT_PRELUDE = r"""
mount() { "$T/bin/mount" "$@"; }
umount() { "$T/bin/umount" "$@"; }
sync() { echo sync >> "$T/calls.log"; }
reboot() { "$T/bin/reboot" "$@"; }
echo $$ > "$T/script.pid"
mkdir -p "$T/sys/devices/usb1/$DISK" "$T/sys/block"
ln -s "$T/sys/devices/usb1/$DISK" "$T/sys/block/$DISK"
if [ -n "${PARTS:-}" ]; then
    for p in $PARTS; do mkdir "$T/sys/devices/usb1/$DISK/$p"; done
elif [ -b "/dev/${DISK}1" ]; then
    mkdir "$T/sys/devices/usb1/$DISK/${DISK}1"
fi
if [ -n "${HOLD:-}" ]; then
    sleep 40 > /dev/null 2>&1 &
    echo $! > "$T/holder.pid"
    mkdir -p "$T/proc/$!/fd"
    echo holder > "$T/proc/$!/comm"
    ln -s "$HOLD/project.db" "$T/proc/$!/fd/3"
fi
. "$0"
"""

# mount and umount only write down what was asked. A device listed in
# $T/absent cannot be mounted, and the folder a live holder has a file in can
# be neither made read-only nor unmounted. $T/app_on names the partition with
# the apps folder: the others show an empty stick.
FAKE_MOUNT = r"""#!/bin/sh
echo "${0##*/} $*" >> "@T@/calls.log"
last=""
for a in "$@"; do
    grep -qxF -e "$a" "@T@/absent" && exit 32
    before=$last
    last=$a
done
if [ -f "@T@/app_on" ] && [ "${0##*/} $last" = "mount @T@/vol" ]; then
    case $before in
        "$(cat "@T@/app_on")") [ ! -d "@T@/hidden" ] || mv "@T@/hidden" "@T@/vol/sp16boot/apps" ;;
        */dev/*) [ ! -d "@T@/vol/sp16boot/apps" ] || mv "@T@/vol/sp16boot/apps" "@T@/hidden" ;;
    esac
fi
case "${0##*/} $*" in "mount -o remount,ro "*|"umount "*) ;; *) exit 0 ;; esac
[ -f "@T@/holder.pid" ] && [ "$last" = "@T@/emmc" ] || exit 0
s=$(cat "/proc/$(cat "@T@/holder.pid")/stat" 2>/dev/null)
case "${s##*) }" in ""|Z*|X*) exit 0 ;; esac
exit 32
"""


@unittest.skipIf(os.name == "nt" and not POSIX.use_wsl, "needs a POSIX shell")
class TestWave9InternalStorage(Wave9AppSandboxMixin, unittest.TestCase):
    """mount_internal() and the read-only and flush steps on the real path.
    mount, umount, sync, reboot and the cache flush are all fakes, /proc, /sys
    and /run are folders of the test, and nothing runs as root."""

    def setUp(self) -> None:
        probe = run_bounded(
            ["sh", "-c", 'id -u; [ -w /dev/kmsg ] && echo kmsg; '
                         'for d in /dev/sd?; do [ -b "$d" ] && echo "disk ${d##*/}" && break; done; true'],
            {"PATH": "/usr/bin:/bin"},
        ).stdout.split("\n")
        if probe[0] == "0" or "kmsg" in probe:
            self.skipTest("runs only as a user who can neither mount nor write the kernel log")
        disks = [line.split()[1] for line in probe if line.startswith("disk ")]
        if not disks:
            self.skipTest("no /dev/sd? block device to stand for a stick (it is never opened)")
        self.disk = disks[0]

    def run_unit(self, root: Path, source: str, *, absent: str = "", holder: bool = False,
                 sandbox: bool = False, late_keeper: bool = False, disk: str = "",
                 parts: tuple[str, ...] = (), app_on: str = "") -> tuple[list[str], str, dict[str, str]]:
        c = self.make_case(
            root, cmdline=BASE_CMDLINE.replace("sp16_source=emmc", f"sp16_source={source}"),
            ini="name=D\nexe=quit\nkernel=6.12\n", exe_name="quit",
            exe=f'#!/bin/sh\n[ -d "{POSIX.to_posix(root / "emmc")}" ] && f=folder || f=nofolder\n'
                f'echo "app $f" >> "{POSIX.to_posix(root / "calls.log")}"\n',
        )
        t = POSIX.to_posix(root)
        # the session's device when it is on the eMMC: mount_storage wants a
        # block device there, the fake mount never opens it
        emmc_dev = f"/dev/{self.disk}" if source == "emmc" else f"{t}/fake-emmc"
        (root / "absent").write_text(f"{emmc_dev}\n" if absent == "emmc" else absent and f"{absent}\n", encoding="utf-8")
        if app_on:
            (root / "app_on").write_text(app_on, encoding="utf-8")
        if parts:
            # made-up names for a real block device, which is never opened
            (root / "dev").mkdir()
            for part in parts:
                (root / "dev" / part).symlink_to(f"/dev/{self.disk}")
        for name in ("mount", "umount"):
            _write_shim(c["bin"] / name, FAKE_MOUNT.replace("@T@", t))
        if late_keeper:
            # the first keeper writes its pid only while a second one, which
            # finds the watchdog in use, is giving up
            _write_shim(c["bin"] / "no-wdog",
                        f'#!/bin/sh\nsleep 30 >/dev/null 2>&1 &\necho $! > "{t}/run/sp16-wdog.pid"\nexit 1\n')
        # outside the sandbox the script never returns: it waits for the
        # watchdog. The reboot command ends it.
        _write_shim(c["bin"] / "reboot",
                    f'#!/bin/sh\necho "reboot $*" >> "{t}/calls.log"\nkill -KILL "$(cat "{t}/script.pid")"\n')
        (root / "sys" / "class" / "net" / "eth0").mkdir(parents=True)
        (root / "sys" / "class" / "net" / "eth0" / "carrier").write_text("1\n", encoding="utf-8")
        env = {
            "PATH": "/usr/sbin:/usr/bin:/sbin:/bin",
            "T": t,
            "DISK": disk or self.disk,
            "PARTS": " ".join(parts),
            **({"SP16_DEV_ROOT": f"{t}/dev"} if parts else {}),
            "HOLD": f"{t}/emmc" if holder else "",
            "SP16_SANDBOX_MODE": "1" if sandbox else "0",
            "SP16_PROC_ROOT": f"{t}/proc",
            "SP16_SYS_ROOT": f"{t}/sys",
            "SP16_RUN_DIR": f"{t}/run",
            "SP16_MNT": f"{t}/vol",
            "SP16_EMMC_DEV": emmc_dev,
            "SP16_EMMC_MNT": f"{t}/emmc",
            "SP16_FB_DEV": f"{t}/fb0",
            "SP16_FB_TOOL": f"{t}/bin/shim",
            "SP16_SPLASH_TOOL": f"{t}/bin/shim",
            "SP16_IP_CMD": f"{t}/bin/shim",
            "SP16_WDOG_TOOL": f"{t}/bin/no-wdog",
            "SP16_UDHCPC_SCRIPT": f"{t}/bin/no-udhcpc",
            "SP16_DROPBEAR_BIN": f"{t}/bin/shim",
            "SP16_REBOOT_CMD": f"{t}/bin/reboot -f",
            "SP16_FSYNC_CMD": f"{t}/bin/fsync",
            "SP16_RESTART_STEP_SEC": "0",
        }
        proc = run_bounded(["sh", "-c", UNIT_PRELUDE, POSIX.to_posix(APP_INIT)], env, timeout=45)
        out = _combined(proc)
        wanted = ("mount ", "umount ", "app ", "fsync ", "reboot ")
        steps = [ln for ln in self.calls(c) if ln.startswith(wanted)]
        self.assertEqual(steps[-1:], ["reboot -f"], msg=out)
        names = {"vol": f"{t}/vol", "emmc": f"{t}/emmc", "dev": emmc_dev}
        return steps, out, names

    def stick_of(self, steps: list[str]) -> str:
        return steps[0].split()[-2]

    def test_a_stick_session_also_mounts_the_internal_storage(self) -> None:
        with robust_tempdir() as root:
            steps, out, n = self.run_unit(root, "usb")
            vfat = "mount -t vfat -o rw,noatime,umask=022"
            stick = self.stick_of(steps)
            self.assertIn(stick, (f"/dev/{self.disk}", f"/dev/{self.disk}1"), msg=out)
            self.assertEqual(steps, [
                f"{vfat} {stick} {n['vol']}",
                f"{vfat} {n['dev']} {n['emmc']}",
                "app folder",
                f"mount -o remount,ro {n['emmc']}",
                f"mount -o remount,ro {n['vol']}",
                f"fsync {n['dev']}",
                f"fsync {stick}",
                "reboot -f",
            ], msg=out)
            self.assertIn(f"SP16_K612_INTERNAL: {n['dev']} on {n['emmc']} read-write", out)

    def test_the_partition_with_the_app_is_taken(self) -> None:
        """A Mac's GUID Partition Map has a small FAT partition in front of the one with the files."""
        one, two = "sdz1", "sdz2"
        rw, ro = "mount -t vfat -o rw,noatime,umask=022", "mount -t vfat -o ro,noatime,umask=022"
        for name, app_on, absent, wanted in (
            ("the first", one, "", [f"{ro} /dev/{one}", "umount", f"{rw} /dev/{one}"]),
            ("the second", two, "", [f"{ro} /dev/{one}", "umount", f"{ro} /dev/{two}", "umount", f"{rw} /dev/{two}"]),
            ("the first is no FAT", two, one, [f"{ro} /dev/{one}", f"{ro} /dev/{two}", "umount", f"{rw} /dev/{two}"]),
        ):
            with self.subTest(name), robust_tempdir() as root:
                dev = f"{POSIX.to_posix(root)}/dev"
                steps, out, n = self.run_unit(root, "usb", disk="sdz", parts=(one, two), app_on=f"{dev}/{app_on}",
                                              absent=absent and f"{dev}/{absent}")
                self.assertEqual(steps[:len(wanted)], [f"{step} {n['vol']}".replace("/dev/", f"{dev}/") for step in wanted], msg=out)
                self.assertIn("app folder", steps, msg=out)
                self.assertIn(f"fsync {dev}/{app_on}", steps, msg=out)
        # the app is on neither: the first one, so the log says what is missing there
        with robust_tempdir() as root:
            dev = f"{POSIX.to_posix(root)}/dev"
            steps, out, n = self.run_unit(root, "usb", disk="sdz", parts=(one, two), app_on=f"{dev}/none")
            self.assertEqual(steps[4], f"{rw} {dev}/{one} {n['vol']}", msg=out)
            self.assertNotIn("app folder", steps, msg=out)
            self.assertIn("no app folder apps/", out)

    def test_a_missing_internal_storage_does_not_stop_the_app(self) -> None:
        with robust_tempdir() as root:
            steps, out, n = self.run_unit(root, "usb", absent="emmc")
            stick = self.stick_of(steps)
            self.assertEqual(steps[2:], [
                "app nofolder",
                f"mount -o remount,ro {n['vol']}",
                f"fsync {stick}",
                "reboot -f",
            ], msg=out)
            self.assertFalse((root / "emmc").exists(), "empty folder left: saves would go to RAM")
            self.assertIn(f"SP16_K612_INTERNAL: no internal storage on {n['emmc']}", out)

    def test_a_keeper_that_was_still_starting_is_found(self) -> None:
        with robust_tempdir() as root:
            steps, out, _ = self.run_unit(root, "usb", late_keeper=True)
            self.assertIn("app folder", steps, msg=out)
            self.assertRegex(out, r"SP16_K612_WDOG: keeper running \(pid \d+\)")
            self.assertNotIn("no keeper", out)

    def test_an_internal_session_shows_at_both_places_and_is_flushed_once(self) -> None:
        with robust_tempdir() as root:
            steps, out, n = self.run_unit(root, "emmc")
            self.assertEqual(steps[1:], [
                f"mount -o bind {n['vol']} {n['emmc']}",
                "app folder",
                f"mount -o remount,ro {n['emmc']}",
                f"mount -o remount,ro {n['vol']}",
                f"fsync {n['dev']}",
                "reboot -f",
            ], msg=out)

    def test_a_program_holding_the_internal_storage_is_killed(self) -> None:
        with robust_tempdir() as root:
            steps, out, n = self.run_unit(root, "usb", holder=True)
            pid = (root / "holder.pid").read_text(encoding="utf-8").strip()
            self.assertIn(f"storage busy: pid {pid} (holder): SIGKILL", out)
            remount = f"mount -o remount,ro {n['emmc']}"
            self.assertEqual(steps[3:6], [remount, remount, f"mount -o remount,ro {n['vol']}"], msg=out)
            self.assertIn(f"{n['emmc']} read-only", out)
            self.assertNotIn("sysrq u", out)

    def test_the_sandbox_only_says_what_it_would_mount(self) -> None:
        with robust_tempdir() as root:
            steps, out, n = self.run_unit(root, "usb", sandbox=True)
            self.assertEqual([s for s in steps if s.startswith(("mount", "umount"))], [], msg=out)
            self.assertIn(f"sandbox: would mount the internal storage on {n['emmc']}", out)
            self.assertFalse((root / "emmc").exists())


class TestWave9SelfTest(unittest.TestCase):
    """initramfs/selftest-init612.sh: the parsers, every app-start case and the
    C tools (sp16-splash, sp16-wdog incl. the restart order and the CPU watch)."""

    @unittest.skipIf(POSIX.use_wsl or os.name == "nt", "POSIX host only")
    def test_selftest_init612_passes(self) -> None:
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "CC": "gcc"}
        with robust_tempdir() as tmp:
            env["TMPDIR"] = str(tmp)
            proc = run_bounded(["sh", str(SELFTEST)], env, timeout=600)
        self.assertEqual(proc.returncode, 0, msg=_combined(proc))
        self.assertRegex(proc.stdout, r"selftest-init612: [1-9][0-9]* passed, 0 failed")


if __name__ == "__main__":
    unittest.main()
