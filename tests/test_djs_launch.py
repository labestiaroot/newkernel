"""Run bootmenu-app/launch-kernel.sh for a DJS-1000 with fake commands.

Each test runs under sh and BusyBox ash.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import tempfile
import unittest
from pathlib import Path

import test_panel_mute as panel_mute
import test_wave2_loader as wave2
import test_wave9_boot_contract_init as wave9

POSIX = wave2.POSIX
DJS_RELEASE = wave2.TestWave2LaunchKernelSandbox.DJS_RELEASE
BUNDLE = ("kexec_ram.ko", "zImage-djs1000-dtb", "loader.abi", "panel-mute")
DJS_FRAME = panel_mute.request((0, 0x02), (108, 0x01), (109, 0x04))
SP16_FRAME = panel_mute.request((0, 0x02), (102, 0x01), (110, 0x04), (119, 0xAA))
MAC = ":".join(["02", "11", "22", "33", "44", "55"])
FEC_ARG = "fec.macaddr=" + ",".join("0x" + part for part in MAC.split(":"))
MUTE = "mute 1 "
STOPPED = ("killall ", "ifconfig ", "mount -o ", "umount ", "insmod ")
# Filesystems that cannot write to storage: in RAM, virtual, read-only or remote.
HARMLESS = (
    "rootfs tmpfs ramfs devtmpfs devpts proc sysfs debugfs securityfs configfs usbfs cgroup "
    "mqueue fusectl binfmt_misc rpc_pipefs squashfs cramfs romfs iso9660 nfs nfs4 cifs smbfs"
).split()
STOCK_APPS = ("EP085_Main_R", "EP113_Main_R")
BOARDS = ("djs1000", "sp16")
# How long the new kernel keeps the display running for the app's first picture.
BOOT_HOLD = "imx_ipu_v3.boot_display_hold_ms"
# The stock layout behind the one volume that may stay writable. Loop 3 is unused.
VOLUME = "/root/squash_misc"
MISC = f"0:15 {VOLUME} ubifs ubi11:misc"
IMAGES = tuple(f"7:{n} {point} squashfs /dev/loop{n}"
               for n, point in enumerate(("/usr/lib", "/usr/share", "/usr/bin")))
LOOPS = (204800, 102400, 51200, 0)
FILES = tuple(f"{VOLUME}/{name}.img" for name in ("lib", "share", "bin"))


def state(root: Path) -> dict[str, str]:
    """Every entry under root with its digest, so that any write shows."""
    entries = {}
    for path in sorted(root.rglob("*")):
        key = path.relative_to(root).as_posix()
        if path.is_symlink():
            entries[key] = f"link to {path.readlink()}"
        elif path.is_file():
            entries[key] = hashlib.sha256(path.read_bytes()).hexdigest()
        else:
            entries[key] = "dir"
    return entries


def script(path: Path, body: str) -> None:
    path.write_bytes(("#!/bin/sh\n" + body).encode())
    path.chmod(0o755)


class Unit:
    """A fake DJS-1000. Its stage, panel and logs sit outside the disk."""

    def __init__(self, root: Path, shell: str) -> None:
        self.root = root
        factory = wave2.TestWave2LaunchKernelSandbox()
        self.paths = factory._djs_sandbox(root)
        self.disk = root / "disk"
        self.payload = self.paths["app"] / "djs1000"
        self.paths["stage"] = root / "stage"
        self.paths["console"] = self.paths["console"].rename(root / "console.log")
        self.panel = root / "panel"
        self.panel.write_bytes(b"")
        (self.disk / "flags").mkdir()
        self.eth0 = self.disk / "net" / "eth0"
        self.eth0.mkdir(parents=True)

        script(self.paths["bin"] / "ifconfig", 'echo "ifconfig $*" >>"$SHIM_LOG"\n')
        # Note which cores are still up at the steps whose order matters.
        cores = ('echo "cpus $(cat "$SHIM_SYS_CPU_ROOT/cpu1/online" "$SHIM_SYS_CPU_ROOT/cpu2/online" '
                 '"$SHIM_SYS_CPU_ROOT/cpu3/online" | tr -d \'\\n\')" >>"$SHIM_LOG"\n')
        for name in ("ifconfig", "mount", "insmod"):
            shim = self.paths["bin"] / name
            shim.write_bytes(shim.read_bytes().replace(b"#!/bin/sh\n", ("#!/bin/sh\n" + cores).encode(), 1))

        self.busybox = shell == "busybox"

    def shell(self) -> list[str] | None:
        if not self.busybox:
            return None
        # BusyBox ash prefers its own applets over PATH, so name the fakes.
        names = sorted(shim.name for shim in self.paths["bin"].iterdir())
        prelude = "".join(
            f'{name}() {{ "{POSIX.to_posix(self.paths["bin"] / name)}" "$@"; }}\n' for name in names
        )
        return ["busybox", "sh", "-c", prelude + '. "$0"']

    def shim(self, name: str, body: str) -> None:
        script(self.paths["bin"] / name, body)

    def on_last_kill(self, command: str) -> None:
        """Run command once the stock software was told to stop."""
        script(self.paths["bin"] / "killall",
               'echo "killall $*" >>"$SHIM_LOG"\n'
               f'[ "$1 $2" != "-KILL udevd" ] || {{ {command}; }}\n')

    def loops(self, *sizes: int | None, files: tuple[str | None, ...] = FILES) -> None:
        """Loop devices with their sizes and image files. None leaves one out."""
        for number, size in enumerate(sizes):
            directory = self.paths["sys_block"] / f"loop{number}"
            directory.mkdir()
            if size is not None:
                (directory / "size").write_bytes(f"{size}\n".encode())
            if size != 0 and number < len(files) and files[number] is not None:
                (directory / "loop").mkdir()
                (directory / "loop" / "backing_file").write_bytes(
                    f"{files[number]}\n".encode() if files[number] else b"")

    def mountinfo(self, *mounts: str) -> Path:
        """Mounts given as "major:minor point type source"."""
        lines = [
            f"{n} 1 {device} / {point} rw,relatime {f'shared:{n} ' * (n % 2)}- {kind} {source} rw\n"
            for n, (device, point, kind, source) in enumerate(map(str.split, mounts), 20)
        ]
        table = self.paths["proc"] / "self" / "mountinfo"
        table.parent.mkdir(exist_ok=True)
        table.write_bytes("".join(lines).encode())
        return table

    def run(self, *args: str, unit: str = "djs1000",
            env: dict[str, str] | None = None, app_dir: str | None = None, mute_tool: str = ""):
        self.paths["log"].write_bytes(b"")
        return wave2.TestWave2LaunchKernelSandbox()._run_launch(
            self.paths, unit=unit,
            uname_r=DJS_RELEASE if unit == "djs1000" else "3.0.101-2790-gc248ed7",
            image_name="" if unit == "djs1000" else "zImage-sp16-dtb", mute_tool=mute_tool,
            args=list(args), overrides=env, app_dir_override=app_dir,
            net_root=POSIX.to_posix(self.disk / "net"),
            shell=self.shell(),
        )

    def manifest(self, names: tuple[str, ...] = BUNDLE) -> None:
        lines = [f"{hashlib.sha256((self.payload / n).read_bytes()).hexdigest()}  {n}\n" for n in names]
        (self.payload / "SHA256SUMS.txt").write_bytes("".join(lines).encode())

    def cores(self) -> str:
        return "".join((self.paths["sys_cpu"] / f"cpu{n}" / "online").read_text().strip() for n in (1, 2, 3))

    def console(self) -> str:
        return self.paths["console"].read_text(encoding="utf-8")

    def process(self, pid: int, comm: str, state_letter: str = "S") -> Path:
        directory = self.paths["proc"] / str(pid)
        (directory / "fd").mkdir(parents=True, exist_ok=True)
        stat = directory / "stat"
        stat.write_bytes(f"{pid} ({comm}) {state_letter} 1 {pid} {pid} 0\n".encode())
        return stat

    def holds(self, pid: int, target: Path) -> Path:
        link = self.paths["proc"] / str(pid) / "fd" / "7"
        link.parent.mkdir(parents=True, exist_ok=True)
        link.symlink_to(target)
        return link

    def goes_away_after(self, waits: int, path: Path) -> None:
        """Move path away at the given wait after the last KILL, and log that."""
        count = POSIX.to_posix(self.root / "waits")
        # The path may be a link to the panel. The link moves, not its target.
        removed = f"{POSIX.to_posix(path.parent)}/{path.name}"
        script(self.paths["bin"] / "sleep", (
            'echo "sleep $*" >>"$SHIM_LOG"\n'
            'grep -q "^killall -KILL udevd" "$SHIM_LOG" || exit 0\n'
            f'echo . >>"{count}"\n'
            f'[ "$(wc -l <"{count}")" -ne {waits} ] || '
            f'{{ /bin/mv "{removed}" "{POSIX.to_posix(self.root)}/left"; echo gone >>"$SHIM_LOG"; }}\n'
        ))

    def storage(self, *mounts: str, fail: tuple[str, ...] = (), busy: tuple[str, ...] = (),
                keep: tuple[str, ...] = (), appears: str = "", during: str = "") -> None:
        """Mounts given as "type point options". fail and busy refuse a remount or unmount."""
        table = POSIX.to_posix(self.paths["proc"] / "mounts")
        lines = [f"dev {point} {kind} {options} 0 0\n" for kind, point, options in map(str.split, mounts)]
        (self.paths["proc"] / "mounts").write_bytes("".join(lines).encode())
        for name, points in (("fail", fail), ("busy", busy), ("keep", keep)):
            (self.root / name).write_bytes("".join(f"{p}\n" for p in points).encode())
        names = {name: POSIX.to_posix(self.root / name) for name in ("fail", "busy", "keep")}
        rewrite = f'>"{table}.new" && /bin/cat "{table}.new" >"{table}"\n'
        late = f'grep -q " /late " "{table}" || echo "dev /late {appears} rw 0 0" >>"{table}"\n'
        script(self.paths["bin"] / "mount", (
            'echo "mount $*" >>"$SHIM_LOG"\n'
            'case "$*" in *remount,ro*) ;; *) exit 0 ;; esac\n'
            'for point; do :; done\n'
            + (late if appears else "") + (during + "\n") +
            f'! grep -qxF "$point" "{names["fail"]}" || exit 1\n'
            f'! grep -qxF "$point" "{names["keep"]}" || exit 0\n'
            f'awk -v p="$point" \'$2 == p {{ $4 = "ro" }} {{ print }}\' "{table}" ' + rewrite
        ))
        script(self.paths["bin"] / "umount", (
            'echo "umount $*" >>"$SHIM_LOG"\n'
            f'! grep -qxF "$1" "{names["busy"]}" || exit 1\n'
            f'awk -v p="$1" \'$2 != p\' "{table}" ' + rewrite
        ))


class TestDjsLaunch(unittest.TestCase):
    SHELL = "sh"

    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.unit = Unit(Path(temp.name), self.SHELL)

    def fresh(self) -> Unit:
        self.setUp()
        return self.unit

    def refused(self, unit: Unit, codes: tuple[int, ...], args: tuple[str, ...] = (), **options):
        """A refusal writes nothing and runs nothing that changes the unit."""
        before = state(unit.disk)
        proc, calls = unit.run(*args, **options)
        self.assertIn(proc.returncode, codes, proc.stdout + proc.stderr)
        self.assertEqual(state(unit.disk), before)
        self.assertEqual([c for c in calls if c != "uname -r"], [])
        self.assertFalse(unit.paths["stage"].exists())
        self.assertEqual(unit.panel.read_bytes(), b"")
        return proc

    def assert_ordered_launch(self, unit: Unit, proc, calls: list[str]) -> None:
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr + unit.console())
        emmc, stick = (POSIX.to_posix(unit.paths[n]) for n in ("emmc", "stick"))
        mute = f"{MUTE}{POSIX.to_posix(unit.panel)}"
        order = [
            next(i for i, c in enumerate(calls) if c.startswith("mount -t tmpfs ")),
            calls.index(mute),
            calls.index("killall -TERM EP085_Main_R"),
            calls.index("killall -TERM bootmenu"),
            calls.index("killall -KILL bootmenu"),
            len(calls) - 1 - calls[::-1].index(mute),
            calls.index("ifconfig eth0 down"),
        ]
        order.append(calls.index("sync", order[-1]))
        order.append(calls.index(f"mount -o remount,ro {emmc}"))
        order.append(calls.index(f"mount -o remount,ro {stick}"))
        insmod = next(i for i, c in enumerate(calls) if c.startswith("insmod "))
        order.append(insmod)
        self.assertEqual(order, sorted(order), calls)
        self.assertEqual(calls.count(mute), 2)
        # The cores go offline after the last remount and before the module.
        self.assertEqual(calls[calls.index(f"mount -o remount,ro {stick}") - 1], "cpus 111")
        self.assertEqual(calls[insmod - 1], "cpus 000")
        self.assertEqual(unit.cores(), "000")

    def test_a_launch_runs_the_shared_steps_with_the_djs_data(self) -> None:
        for mac in (None, MAC):
            with self.subTest(mac=mac):
                unit = self.fresh()
                if mac:
                    (unit.eth0 / "address").write_text(mac + "\n", encoding="ascii", newline="\n")
                bundle = state(unit.payload)
                proc, calls = unit.run()
                self.assert_ordered_launch(unit, proc, calls)
                stage = POSIX.to_posix(unit.paths["stage"])
                expected = (f"insmod {stage}/kexec_ram.ko image_path={stage}/zImage-djs1000-dtb"
                            " atags_addr=0 ubi_devices=2")
                if mac:
                    expected += f" cmdline={FEC_ARG}"
                # The DJS start is always watched.
                expected += " wdt_timeout_sec=60"
                self.assertEqual([c for c in calls if c.startswith("insmod ")], [expected])
                frame = (unit.root / "calls.log.frame").read_bytes()
                self.assertEqual(frame, DJS_FRAME)
                self.assertEqual(len(frame), 128)
                self.assertEqual(int.from_bytes(frame[124:126], "little"), panel_mute.x25(frame[:124]))
                # The helper stays on the stick. Only the module and image are staged.
                self.assertEqual({p.name for p in unit.paths["stage"].iterdir()},
                                 {"kexec_ram.ko", "zImage-djs1000-dtb"})
                for name in ("kexec_ram.ko", "zImage-djs1000-dtb"):
                    self.assertEqual((unit.paths["stage"] / name).read_bytes(),
                                     (unit.payload / name).read_bytes())
                self.assertEqual(state(unit.payload), bundle)

    def test_bundled_helper_built_from_source_accepts_the_djs_request(self) -> None:
        unit = self.unit
        helper = unit.payload / "panel-mute"
        shutil.copyfile(panel_mute.build(unit.root), helper)
        helper.chmod(0o755)
        unit.manifest()
        log = unit.root / "panel.log"
        proc, calls = unit.run(env={"PANEL_LOG": POSIX.to_posix(log), "PANEL_SCRIPT": "-GGGG"})
        self.assertEqual(proc.returncode, 0, proc.stderr + unit.console())
        self.assertTrue(any(c.startswith("insmod ") for c in calls))
        self.assertIn("message 0 0 0 1 128 " + DJS_FRAME.hex(), log.read_text(encoding="ascii"))

    def test_the_sp16_keeps_its_own_request(self) -> None:
        unit = self.unit
        proc, calls = unit.run(unit="sp16")
        self.assertEqual(proc.returncode, 0, proc.stderr + unit.console())
        self.assertEqual(unit.panel.read_bytes(), SP16_FRAME)
        stage = POSIX.to_posix(unit.paths["stage"])
        self.assertIn(f"insmod {stage}/kexec_ram.ko image_path={stage}/zImage-sp16-dtb atags_addr=0 ubi_devices=2", calls)
        self.assertFalse(any(c.startswith(MUTE) for c in calls))

    def test_an_empty_watchdog_variable_is_not_an_override(self) -> None:
        proc, calls = self.unit.run(env={"SP16_WDT_TIMEOUT_SEC": ""})
        self.assertEqual(proc.returncode, 0, proc.stderr + self.unit.console())
        insmod = [c for c in calls if c.startswith("insmod ")]
        self.assertEqual(len(insmod), 1, calls)
        self.assertEqual(insmod[0].split()[-1], "wdt_timeout_sec=60")

    def test_sp16_screen_tool_beside_the_app_is_not_run_on_a_djs(self) -> None:
        for board, expected in (("djs1000", False), ("sp16", True)):
            with self.subTest(board=board):
                unit = self.fresh()
                tool = unit.paths["app"] / "sp16-fb-postcode"
                script(tool, 'echo "fbtool $*" >>"$SHIM_LOG"\nexit 1\n')
                sums = unit.paths["app"] / "SHA256SUMS.txt"
                if board == "sp16":  # its bundle is the app folder, so the tool is listed
                    line = f"{hashlib.sha256(tool.read_bytes()).hexdigest()}  {tool.name}\n"
                    sums.write_bytes(sums.read_bytes() + line.encode())
                proc, calls = unit.run(unit=board)
                self.assertEqual(proc.returncode, 0, proc.stderr + unit.console())
                self.assertEqual(any(c.startswith("fbtool ") for c in calls), expected, calls)

    def test_failed_mute_stops_nothing(self) -> None:
        unit = self.unit
        script(unit.payload / "panel-mute", 'echo "mute $# $1" >>"$SHIM_LOG"\nexit 1\n')
        unit.manifest()
        before = state(unit.disk)
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 4, proc.stderr)
        self.assertEqual(sum(c.startswith(MUTE) for c in calls), 1)
        self.assertEqual([c for c in calls if c.startswith(STOPPED)], [])
        self.assertEqual(state(unit.disk), before)
        self.assertIn("mute helper failed", unit.console())

    def test_sp16_image_in_a_valid_bundle_is_refused(self) -> None:
        unit = self.unit
        (unit.payload / "zImage-djs1000-dtb").write_bytes(wave2.board_image("pioneer,toraiz-sp16"))
        unit.manifest()
        proc = self.refused(unit, (2,))
        self.assertIn("zImage-djs1000-dtb was not built for this unit (pioneer,djs1000)", proc.stderr)

    # What insmod loads is the copy in RAM, so a bad copy stops the launch
    # before anything on the unit changes.
    def assert_staged_refused(self, unit: Unit) -> None:
        before = state(unit.disk)
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 4, proc.stdout + proc.stderr)
        self.assertIn("the staged payloads do not match", proc.stderr)
        self.assertTrue(any(c.startswith("mount -t tmpfs ") for c in calls), calls)
        self.assertEqual([c for c in calls if c.startswith((*STOPPED, MUTE))], [])
        self.assertEqual(unit.panel.read_bytes(), b"")
        self.assertEqual(unit.cores(), "111")
        self.assertEqual(state(unit.disk), before)

    def test_payload_damaged_on_the_way_to_ram_is_refused(self) -> None:
        # The first byte of either payload is outside everything but its digest.
        damage = {
            "one byte changed": 'printf \'\\377\' | dd of="$2" bs=1 conv=notrunc 2>/dev/null',
            "cut short": 'dd if="$1" of="$2" bs=1 count=20 2>/dev/null',
        }
        for name in ("kexec_ram.ko", "zImage-djs1000-dtb"):
            for label, command in damage.items():
                with self.subTest(payload=name, damage=label):
                    unit = self.fresh()
                    script(unit.paths["bin"] / "cp",
                           f'/bin/cp "$@" || exit 1\ncase "$2" in */{name}) {command} ;; esac\n')
                    self.assert_staged_refused(unit)
                    self.assertNotEqual((unit.paths["stage"] / name).read_bytes(),
                                        (unit.payload / name).read_bytes())

    def test_manifest_replaced_during_the_copy_is_refused(self) -> None:
        unit = self.unit
        other = unit.root / "other"
        other.mkdir()
        for name in BUNDLE:
            shutil.copy(unit.payload / name, other / name)
        # A different build for the same unit, with a manifest that agrees with it.
        payloads = {
            "kexec_ram.ko": b"\x7fELF" + b"\x01" * 124,
            "zImage-djs1000-dtb": b"\x01" + wave2.board_image("pioneer,djs1000")[1:],
        }
        for name, data in payloads.items():
            (other / name).write_bytes(data)
        (other / "SHA256SUMS.txt").write_bytes("".join(
            f"{hashlib.sha256((other / n).read_bytes()).hexdigest()}  {n}\n" for n in BUNDLE
        ).encode())
        # The stick is rewritten before the first copy, so the copies match it.
        script(unit.paths["bin"] / "cp", (
            f'case "$2" in */kexec_ram.ko) /bin/cp "{POSIX.to_posix(other)}"/* '
            f'"{POSIX.to_posix(unit.payload)}"/ ;; esac\nexec /bin/cp "$@"\n'
        ))
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 4, proc.stdout + proc.stderr)
        self.assertIn("the staged payloads do not match", proc.stderr)
        self.assertEqual([c for c in calls if c.startswith((*STOPPED, MUTE))], [])
        self.assertEqual(unit.panel.read_bytes(), b"")
        self.assertEqual(unit.cores(), "111")
        for name, data in payloads.items():
            self.assertEqual((unit.paths["stage"] / name).read_bytes(), data)

    def test_tree_of_the_staged_image_is_checked_too(self) -> None:
        # A stick that reads differently once: the manifest and the digest agree on
        # an SP-16 image, and only the first look at the tree sees the DJS one.
        unit = self.unit
        image = unit.payload / "zImage-djs1000-dtb"
        good, sp16 = unit.root / "good", unit.root / "sp16"
        good.write_bytes(image.read_bytes())
        sp16.write_bytes(wave2.board_image("pioneer,toraiz-sp16"))
        image.write_bytes(sp16.read_bytes())
        unit.manifest()
        target = POSIX.to_posix(image)
        script(unit.paths["bin"] / "dd", (
            f'[ "$1" != "if={target}" ] || /bin/cp "{POSIX.to_posix(good)}" "{target}"\n'
            'exec /bin/dd "$@"\n'
        ))
        script(unit.paths["bin"] / "cp", (
            f'[ "$1" != "{target}" ] || /bin/cp "{POSIX.to_posix(sp16)}" "{target}"\n'
            'exec /bin/cp "$@"\n'
        ))
        self.assert_staged_refused(unit)
        self.assertEqual((unit.paths["stage"] / image.name).read_bytes(), sp16.read_bytes())

    def test_storage_that_stays_writable_never_reaches_the_module(self) -> None:
        for env in ({"SHIM_FAIL_REMOUNT": "1"}, {"SHIM_KEEP_RW": "1"}):
            with self.subTest(env=env):
                unit = self.fresh()
                bundle = state(unit.payload)
                proc, calls = unit.run(env=env)
                self.assertEqual(proc.returncode, 3, proc.stderr + unit.console())
                self.assertTrue(any("remount,ro" in c for c in calls))
                self.assertFalse(any(c.startswith("insmod ") for c in calls))
                self.assertEqual(unit.cores(), "111")
                self.assertEqual(state(unit.payload), bundle)

    def test_module_that_refuses_exits_4(self) -> None:
        unit = self.unit
        bundle = state(unit.payload)
        proc, calls = unit.run(env={"SHIM_FAIL_INSMOD": "1"})
        self.assertEqual(proc.returncode, 4, proc.stderr)
        self.assertEqual(sum(c.startswith("insmod ") for c in calls), 1)
        self.assertEqual(state(unit.payload), bundle)

    def test_signals_after_the_mute_do_not_cut_the_shutdown_short(self) -> None:
        unit = self.unit
        script(unit.paths["bin"] / "killall",
               'echo "killall $*" >>"$SHIM_LOG"\n'
               'if [ "$2" = EP085_Main_R ]; then kill -TERM "$PPID"; kill -HUP "$PPID"; fi\n')
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 0, proc.stderr + unit.console())
        self.assertIn("killall -TERM EP085_Main_R", calls)
        self.assertTrue(any(c.startswith("insmod ") for c in calls))

    def test_overrides_are_refused(self) -> None:
        unit = self.unit
        for env in (
            {"SP16_SKIP_UNAME_CHECK": "1"},
            {"SP16_UNAME_R": DJS_RELEASE},
            {"SP16_IMAGE_NAME": "zImage-djs1000-dtb"},
            {"SP16_MUTE_TOOL": "panel-mute"},
            {"SP16_CMDLINE": "console=ttymxc0,115200"},
            {"SP16_FB_TOOL": "sp16-fb-postcode"},
            {"SP16_WDT_TIMEOUT_SEC": "5"},
            {"SP16_WDT_TIMEOUT_SEC": "0"},
            {"SP16_WDT_TIMEOUT_SEC": "60"},
            {"SP16_RAMOOPS_PROBE": "1"},
        ):
            for args in ((), ("--preflight-only",)):
                with self.subTest(env=env, args=args):
                    before = state(unit.disk)
                    proc, calls = unit.run(*args, env=env)
                    self.assertEqual(proc.returncode, 1, proc.stderr)
                    self.assertIn("no overrides", proc.stderr)
                    self.assertEqual([c for c in calls if c != "uname -r"], [])
                    self.assertEqual(state(unit.disk), before)
                    self.assertFalse(unit.paths["stage"].exists())
        # Each path the fixture uses is also refused as an override, on its own.
        values = {
            "SP16_STAGE_DIR": unit.paths["stage"], "SP16_PROC_ROOT": unit.paths["proc"],
            "SP16_SYS_CPU_ROOT": unit.paths["sys_cpu"], "SP16_BOOTMENU_TMP_DIR": unit.disk / "flags",
            "SP16_SYS_BLOCK_ROOT": unit.paths["sys_block"],
            "SP16_SYS_UBI_ROOT": unit.paths["sys_ubi"],
            "SP16_SYS_NET_ROOT": unit.disk / "net", "SP16_CONSOLE_DEV": unit.paths["console"],
            "SP16_SUBUCOM_DEV": unit.panel,
        }
        self.assertEqual(set(values), set(wave2.PATH_OVERRIDES))
        for name, value in values.items():
            for args in ((), ("--preflight-only",)):
                with self.subTest(name=name, args=args):
                    proc = self.refused(unit, (1,), args=args, env={name: POSIX.to_posix(value)})
                    self.assertIn("no overrides", proc.stderr)
        link = unit.root / "app-link"
        link.symlink_to(unit.paths["app"], target_is_directory=True)
        # to_posix follows links, so name the link from its parent folder.
        proc = self.refused(unit, (1,), app_dir=f"{POSIX.to_posix(unit.root)}/{link.name}")
        self.assertIn("no overrides", proc.stderr)

    def assert_helper_refused(self, unit: Unit, proc) -> None:
        self.assertIn(f"invalid mute helper: {POSIX.to_posix(unit.payload)}/panel-mute", proc.stderr)
        self.assertNotIn("SP16_MUTE_TOOL", proc.stderr)

    # The helper is checked as a command before the bundle is verified, so a
    # missing or linked helper exits 1 and every other problem exits 2.
    def test_damaged_bundle_files_are_refused(self) -> None:
        for name in (*BUNDLE, "SHA256SUMS.txt"):
            for damage in ("missing", "symlink", "wrong digest"):
                with self.subTest(name=name, damage=damage):
                    unit = self.fresh()
                    file = unit.payload / name
                    code = 2
                    if damage == "wrong digest":
                        if name == "SHA256SUMS.txt":
                            file.write_bytes(b"0" * 64 + b"  kexec_ram.ko\n")
                        else:
                            file.write_bytes(file.read_bytes() + b"\n# changed\n")
                    else:
                        copy = unit.root / "copy"
                        file.rename(copy)
                        if damage == "symlink":
                            copy.chmod(0o755)
                            file.symlink_to(copy)
                        if name == "panel-mute":
                            code = 1
                    proc = self.refused(unit, (code,))
                    if code == 1:
                        self.assert_helper_refused(unit, proc)

    def test_bundle_file_without_a_manifest_entry_is_refused(self) -> None:
        for name in BUNDLE:
            with self.subTest(name=name):
                unit = self.fresh()
                unit.manifest(tuple(n for n in BUNDLE if n != name))
                self.refused(unit, (2,))

    def test_helper_that_cannot_run_is_refused(self) -> None:
        unit = self.unit
        (unit.payload / "panel-mute").chmod(0o644)
        self.assert_helper_refused(unit, self.refused(unit, (1,)))

    def loop_waits(self, calls: list[str]) -> int:
        """Waits after the last KILL and before the next request or step."""
        tail = calls[calls.index("killall -KILL udevd") + 1:]
        end = next((i for i, c in enumerate(tail) if c.startswith((MUTE, "ifconfig "))), len(tail))
        return tail[:end].count("sleep 1")

    def test_the_request_is_repeated_once_a_late_application_has_exited(self) -> None:
        for app, waits in zip(STOCK_APPS, (3, 10)):
            with self.subTest(app=app, waits=waits):
                unit = self.fresh()
                unit.goes_away_after(waits, unit.process(303, app).parent)
                proc, calls = unit.run()
                self.assert_ordered_launch(unit, proc, calls)
                self.assertEqual(self.loop_waits(calls), waits, calls)
                second = len(calls) - 1 - calls[::-1].index(f"{MUTE}{POSIX.to_posix(unit.panel)}")
                self.assertLess(calls.index("gone"), second)
                self.assertEqual((unit.root / "calls.log.frame").read_bytes(), DJS_FRAME)

    def test_the_sp16_request_is_repeated_after_a_late_application_too(self) -> None:
        unit = self.unit
        unit.goes_away_after(2, unit.process(303, "EP085_Main_R").parent)
        proc, calls = unit.run(unit="sp16")
        self.assertEqual(proc.returncode, 0, proc.stderr + unit.console())
        # The raw request went out before the wait and again after it.
        self.assertEqual(unit.panel.read_bytes(), SP16_FRAME)
        self.assertLess(calls.index("gone"), calls.index("ifconfig eth0 down"))

    def assert_still_running(self, unit: Unit, board: str = "djs1000") -> None:
        before = state(unit.payload)
        proc, calls = unit.run(unit=board)
        self.assertEqual(proc.returncode, 4, proc.stdout + proc.stderr + unit.console())
        self.assertIn("the stock software still runs", unit.console())
        self.assertEqual(sum(c.startswith(MUTE) for c in calls), int(board == "djs1000"))
        self.assertEqual([c for c in calls if c.startswith(("ifconfig ", "mount -o ", "umount ", "insmod "))], [])
        tail = calls[calls.index("killall -KILL udevd") + 1:]
        self.assertEqual(tail.count("sleep 1"), 10, calls)
        self.assertEqual(unit.cores(), "111")
        self.assertEqual(state(unit.payload), before)

    def test_an_application_that_never_exits_stops_the_launch(self) -> None:
        for board in ("djs1000", "sp16"):
            for app in STOCK_APPS:
                with self.subTest(board=board, app=app):
                    unit = self.fresh()
                    unit.process(303, app)
                    self.assert_still_running(unit, board)

    def test_the_eleventh_wait_is_one_too_many(self) -> None:
        unit = self.unit
        unit.goes_away_after(11, unit.process(303, "EP085_Main_R").parent)
        self.assert_still_running(unit)

    def test_another_process_that_holds_the_panel_is_waited_for(self) -> None:
        unit = self.unit
        unit.process(404, "helperd")
        unit.goes_away_after(4, unit.holds(404, unit.panel))
        proc, calls = unit.run()
        self.assert_ordered_launch(unit, proc, calls)
        self.assertEqual(self.loop_waits(calls), 4, calls)

    def test_a_panel_that_stays_held_stops_the_launch(self) -> None:
        unit = self.unit
        unit.process(404, "helperd")
        unit.holds(404, unit.panel)
        self.assert_still_running(unit)

    def test_exited_and_unrelated_processes_are_not_waited_for(self) -> None:
        unit = self.unit
        unit.process(301, "EP085_Main_R", "Z")
        unit.process(302, "EP113_Main_R", "X")
        unit.process(303, "EP085_Main_Rx")
        unit.process(304, "bootmenu")
        unit.holds(304, unit.paths["console"])
        proc, calls = unit.run()
        self.assert_ordered_launch(unit, proc, calls)
        self.assertEqual(self.loop_waits(calls), 0, calls)

    def test_a_second_request_that_fails_stops_the_handoff(self) -> None:
        unit = self.unit
        script(unit.payload / "panel-mute", (
            'echo "mute $# $1" >>"$SHIM_LOG"\ncat >/dev/null\n'
            '[ "$(grep -c "^mute " "$SHIM_LOG")" -lt 2 ]\n'
        ))
        unit.manifest()
        before = state(unit.payload)
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 4, proc.stderr + unit.console())
        self.assertIn("mute helper failed", unit.console())
        self.assertEqual(sum(c.startswith(MUTE) for c in calls), 2)
        self.assertEqual([c for c in calls if c.startswith(("ifconfig ", "mount -o ", "umount ", "insmod "))], [])
        self.assertEqual(state(unit.payload), before)

    def walked(self, calls: list[str]) -> tuple[list[str], list[str]]:
        """The mount points asked to go read-only and those unmounted."""
        remounted = [c.split()[-1] for c in calls if c.startswith("mount -o remount,ro ")]
        return remounted, [c.split()[1] for c in calls if c.startswith("umount ")]

    def assert_launched(self, unit: Unit, board: str = "djs1000") -> tuple[list[str], list[str]]:
        proc, calls = unit.run(unit=board)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr + unit.console())
        self.assertEqual(sum(c.startswith("insmod ") for c in calls), 1, calls)
        return self.walked(calls)

    def assert_storage_refused(self, unit: Unit, message: str, board: str = "djs1000") -> list[str]:
        before = state(unit.payload)
        proc, calls = unit.run(unit=board)
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr + unit.console())
        self.assertIn(message, unit.console())
        self.assertEqual([c for c in calls if c.startswith("insmod ")], [])
        self.assertEqual(unit.cores(), "111")
        self.assertEqual(state(unit.payload), before)
        return calls

    def test_filesystems_that_cannot_write_to_storage_are_left_alone(self) -> None:
        unit = self.unit
        unit.storage(*(f"{kind} /n/{kind} rw" for kind in HARMLESS),
                     "vfat /ro ro", "ext4 /ro2 ro,noatime", "vfat /emmc rw")
        self.assertEqual(self.assert_launched(unit), (["/emmc"], []))

    def test_every_other_writable_mount_is_made_read_only(self) -> None:
        unit = self.unit
        unit.storage("vfat /a rw", "ext4 /b rw,noatime", "yaffs2 /c noexec", "jffs2 /d relatime,rw",
                     "ubifs /e rw", "fuseblk /f rw", "newfs /g rw,errors=remount-ro", "vfat /h/deeper rw")
        self.assertEqual(self.assert_launched(unit),
                         (["/a", "/b", "/c", "/d", "/e", "/f", "/g", "/h/deeper"], []))

    def test_a_mount_that_stays_writable_is_unmounted(self) -> None:
        unit = self.unit
        unit.storage("vfat /a rw", "ext4 /b rw", fail=("/a",))
        self.assertEqual(self.assert_launched(unit), (["/a", "/b"], ["/a"]))

    def system_images(self, unit: Unit, *, misc: str = MISC, images: tuple[str, ...] = IMAGES,
                      loops: tuple[int | None, ...] = LOOPS, extra: tuple[str, ...] = (),
                      files: tuple[str | None, ...] = FILES,
                      mode: str = "busy", during: str = "") -> Path:
        """The stock volume beside a stick, busy or remounted in name only."""
        options = ({"fail": (VOLUME,), "busy": (VOLUME,)} if mode == "busy"
                   else {"keep": (VOLUME,)})
        unit.storage(f"ubifs {VOLUME} rw", "vfat /v rw", "squashfs /usr/lib ro", during=during,
                     **options)
        unit.loops(*loops, files=files)
        return unit.mountinfo(misc, *images, *extra)

    def test_the_volume_that_only_holds_the_running_images_may_stay_writable(self) -> None:
        for board in BOARDS:
            for mode in ("busy", "remounted in name only"):
                with self.subTest(board=board, mode=mode):
                    unit = self.fresh()
                    self.system_images(unit, mode=mode)
                    # Open files beside the volume and inside an image do not matter.
                    unit.process(404, "helperd")
                    unit.holds(404, Path(f"{VOLUME}2/file"))
                    unit.process(405, "other")
                    unit.holds(405, Path("/usr/lib/libc.so"))
                    remounted, _ = self.assert_launched(unit, board)
                    self.assertEqual(remounted, [VOLUME, "/v"])
                    self.assertIn(f"{VOLUME} only holds the running system images", unit.console())
                    self.assertEqual(unit.cores(), "000")

    def test_any_doubt_about_the_writable_volume_stops_the_launch(self) -> None:
        def held(path: str):
            def arrange(unit: Unit) -> None:
                self.system_images(unit)
                unit.process(404, "helperd")
                unit.holds(404, Path(path))
            return arrange

        def layout(**changes):
            return lambda unit: self.system_images(unit, **changes)

        def damaged(line: str):
            def arrange(unit: Unit) -> None:
                with self.system_images(unit).open("ab") as table:
                    table.write(line.encode())
            return arrange

        def unreadable(unit: Unit) -> None:
            stat = unit.process(404, "helperd")
            fd = POSIX.to_posix(stat.parent / "fd")
            self.system_images(unit, during=f'[ ! -d "{fd}" ] || /bin/rmdir "{fd}"')

        data = f"0:16 {VOLUME} ubifs ubi7:data"
        cases = {
            "the data volume": layout(misc=data, extra=("0:15 /m ubifs ubi11:misc",)),
            "another volume of that device": layout(misc=f"0:15 {VOLUME} ubifs ubi11:data"),
            "that name on another device": layout(misc=f"0:15 {VOLUME} ubifs ubi1:misc"),
            "ext4": layout(misc=f"8:1 {VOLUME} ext4 ubi11:misc"),
            "vfat": layout(misc=f"8:1 {VOLUME} vfat ubi11:misc"),
            "the mount is not listed": layout(misc="0:15 /m ubifs ubi11:misc"),
            "something mounted over it": layout(extra=(f"8:1 {VOLUME} ext4 /dev/sda1",)),
            "no loop in use": layout(loops=(0, 0, 0, 0), images=()),
            "no loop devices": layout(loops=()),
            "a loop in use is not mounted": layout(images=IMAGES[:2]),
            "a loop in use holds ext2": layout(images=(*IMAGES[:2], "7:2 /usr/bin ext2 /dev/loop2")),
            "an idle loop holds ext2": layout(extra=("7:3 /n/3 ext2 /dev/loop3",)),
            "a loop size cannot be read": layout(loops=(*LOOPS[:3], None)),
            "no mountinfo": lambda unit: self.system_images(unit).unlink(),
            "a line without a separator": damaged("40 1 0:40 / /x rw\n"),
            "a line cut short": damaged("40 1 0:40 / /x rw - tmpfs\n"),
            "a file open there": held(f"{VOLUME}/lib.img"),
            "a file open in a folder there": held(f"{VOLUME}/log/run.txt"),
            "a process that cannot be inspected": unreadable,
            "every image file elsewhere": layout(files=tuple(f"/root/other/{n}.img" for n in range(3))),
            "the first image file elsewhere": layout(files=("/tmp/lib.img", *FILES[1:])),
            "the last image file elsewhere": layout(files=(*FILES[:2], "/tmp/bin.img")),
            "a folder that only shares the prefix": layout(
                files=(*FILES[:2], f"{VOLUME}2/bin.img")),
            "the mount point itself as the image": layout(files=(*FILES[:2], VOLUME)),
            "a loop in use names no image": layout(files=(*FILES[:2], None)),
            "a loop in use names an empty image": layout(files=(*FILES[:2], "")),
        }
        for board in BOARDS:
            for label, arrange in cases.items():
                with self.subTest(board=board, case=label):
                    unit = self.fresh()
                    arrange(unit)
                    self.assert_storage_refused(unit, f"failed to remount RO or unmount {VOLUME}", board)
                    self.assertNotIn("only holds", unit.console())

    def test_a_remount_in_name_only_is_checked_the_same_way(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board, case="the data volume"):
                unit = self.fresh()
                self.system_images(unit, misc=f"0:16 {VOLUME} ubifs ubi7:data", mode="keep")
                self.assert_storage_refused(unit, f"mount point still rw after remount,ro: {VOLUME}", board)
            with self.subTest(board=board, case="another volume beside the images"):
                unit = self.fresh()
                unit.storage("ubifs /d rw", f"ubifs {VOLUME} rw", keep=("/d", VOLUME))
                unit.loops(*LOOPS)
                unit.mountinfo(MISC, "0:16 /d ubifs ubi7:data", *IMAGES)
                self.assert_storage_refused(unit, "mount point still rw after remount,ro: /d", board)

    def test_an_image_file_in_a_folder_of_the_volume_counts_as_there(self) -> None:
        unit = self.unit
        self.system_images(unit, files=(*FILES[:2], f"{VOLUME}/images/bin.img"))
        self.assert_launched(unit)

    def test_other_storage_that_stays_writable_stops_the_launch(self) -> None:
        for kind in ("vfat", "ext4", "yaffs2", "ubifs", "newfs"):
            for message, options in (
                ("failed to remount RO or unmount /k", {"fail": ("/k",), "busy": ("/k",)}),
                ("mount point still rw after remount,ro: /k", {"keep": ("/k",)}),
            ):
                with self.subTest(kind=kind, options=options):
                    unit = self.fresh()
                    unit.storage(f"{kind} /k rw", **options)
                    self.assert_storage_refused(unit, message)

    def test_storage_mounted_during_the_walk_stops_the_launch(self) -> None:
        unit = self.unit
        unit.storage("vfat /a rw", appears="vfat")
        self.assert_storage_refused(unit, "mount point still rw after remount,ro: /late")

    def test_mounts_that_cannot_be_read_stage_nothing(self) -> None:
        unit = self.unit
        (unit.paths["proc"] / "mounts").unlink()
        before = state(unit.disk)
        proc, calls = unit.run()
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("unreadable", proc.stderr)
        self.assertEqual([c for c in calls if c != "uname -r"], [])
        self.assertFalse(unit.paths["stage"].exists())
        self.assertEqual(unit.panel.read_bytes(), b"")
        self.assertEqual(state(unit.disk), before)

    def test_mounts_lost_or_damaged_before_the_walk_stop_the_launch(self) -> None:
        for label, command in (("lost", '/bin/rm -f "{0}"'), ("short line", 'echo "dev /x vfat" >>"{0}"')):
            with self.subTest(label):
                unit = self.fresh()
                table = POSIX.to_posix(unit.paths["proc"] / "mounts")
                script(unit.paths["bin"] / "killall",
                       'echo "killall $*" >>"$SHIM_LOG"\n' + command.format(table) + "\n")
                calls = self.assert_storage_refused(unit, "unreadable")
                self.assertEqual(self.walked(calls), ([], []))

    def test_mounts_lost_during_the_walk_stop_the_launch(self) -> None:
        unit = self.unit
        table = POSIX.to_posix(unit.paths["proc"] / "mounts")
        script(unit.paths["bin"] / "mount",
               'echo "mount $*" >>"$SHIM_LOG"\ncase "$*" in *remount,ro*) /bin/rm -f "' + table + '" ;; esac\n')
        self.assert_storage_refused(unit, "unreadable")

    def test_swap(self) -> None:
        header = "Filename Type Size Used Priority\n"
        # The second is how the stock kernel pads its header.
        for label, text in (("spaces", header),
                            ("tabs", "Filename\t\t\t\tType\t\tSize\tUsed\tPriority\n"),
                            ("runs of spaces", "Filename     Type  Size Used     Priority\n")):
            for board in BOARDS:
                with self.subTest(board=board, header=label):
                    unit = self.fresh()
                    (unit.paths["proc"] / "swaps").write_bytes(text.encode())
                    self.assert_launched(unit, board)
        entry = "/dev/sda2 partition 1 0 -1\n"
        tables = {
            "in use": header + entry,
            "in use behind a bare first word": "Filename\n" + entry,
            "missing": None,
            "empty": "",
            "no header": entry,
            "only the first word": "Filename\n",
            "four fields": "Filename Type Size Used\n",
            "six fields": header.rstrip("\n") + " More\n",
            "a misspelled field": "Filename Type Size Used Priorities\n",
            "fields in another order": "Filename Size Type Used Priority\n",
            "an empty line after the header": header + "\n",
            "the header twice": header + header,
            "cannot be read": header,
        }
        for label, text in tables.items():
            for board in BOARDS:
                with self.subTest(board=board, case=label):
                    unit = self.fresh()
                    swaps = unit.paths["proc"] / "swaps"
                    if text is None:
                        swaps.unlink()
                    else:
                        swaps.write_bytes(text.encode())
                    if label == "cannot be read":
                        swaps.chmod(0)
                        if os.access(swaps, os.R_OK):
                            self.skipTest("this user reads any file")
                    calls = self.assert_storage_refused(unit, "swap is in use or cannot be checked", board)
                    self.assertEqual(self.walked(calls), ([], []))

    def test_an_open_raw_storage_device_stops_the_launch(self) -> None:
        for board in BOARDS:
            for device in ("/dev/mtd0", "/dev/mtd4ro", "/dev/mtdblock2", "/dev/ubi0", "/dev/ubi11_0",
                           "/dev/ubi_ctrl", "/dev/loop0", "/dev/loop-control"):
                with self.subTest(board=board, device=device):
                    unit = self.fresh()
                    unit.process(404, "helperd")
                    unit.holds(404, Path(device))
                    calls = self.assert_storage_refused(unit, "is open or cannot be checked", board)
                    self.assertNotEqual(self.walked(calls)[0], [])
                    self.assertIn("/404/fd", unit.console())

    def test_other_open_files_do_not_stop_the_launch(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board):
                unit = self.fresh()
                for pid, target in enumerate(("/dev/null", "/dev/mmcblk1", "/srv/dev/mtd0",
                                              "/dev/shm/ubi"), 404):
                    unit.process(pid, "helperd")
                    unit.holds(pid, Path(target))
                self.assert_launched(unit, board)

    def test_raw_storage_is_looked_at_after_the_remounts(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board, case="opened during the remount"):
                unit = self.fresh()
                link = f"{POSIX.to_posix(unit.process(404, 'helperd').parent)}/fd/7"
                unit.storage("vfat /a rw", during=f'[ -L "{link}" ] || /bin/ln -s /dev/ubi0 "{link}"')
                self.assert_storage_refused(unit, "/dev/ubi* is open", board)
            with self.subTest(board=board, case="closed during the remount"):
                unit = self.fresh()
                unit.process(404, "helperd")
                link = POSIX.to_posix(unit.holds(404, Path("/dev/mtd0")).parent) + "/7"
                unit.storage("vfat /a rw", during=f'/bin/rm -f "{link}"')
                self.assert_launched(unit, board)

    def test_a_process_whose_devices_cannot_be_listed_stops_the_launch(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board):
                unit = self.fresh()
                fd = POSIX.to_posix(unit.process(404, "helperd").parent / "fd")
                unit.storage("vfat /a rw", during=f'[ ! -d "{fd}" ] || /bin/rmdir "{fd}"')
                self.assert_storage_refused(unit, "is open or cannot be checked", board)

    def ubi_class(self, unit: Unit, *folders: str, files: tuple[str, ...] = ()) -> None:
        root = unit.paths["sys_ubi"]
        shutil.rmtree(root)
        root.mkdir()
        for name in folders:
            (root / name).mkdir()
        for name in files:
            (root / name).write_bytes(b"1\n")

    def test_the_module_is_told_how_many_ubi_devices_are_attached(self) -> None:
        layouts = {
            1: {"folders": ("ubi0", "ubi0_0", "ubi0_1")},
            2: {"folders": ("ubi7", "ubi7_0", "ubi11", "ubi11_0"), "files": ("version", "ubi3")},
            3: {"folders": ("ubi0", "ubi7", "ubi11", "ubi11_0")},
        }
        for board in BOARDS:
            for count, layout in layouts.items():
                with self.subTest(board=board, count=count):
                    unit = self.fresh()
                    self.ubi_class(unit, *layout["folders"], files=layout.get("files", ()))
                    proc, calls = unit.run(unit=board)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr + unit.console())
                    insmod = [c.split() for c in calls if c.startswith("insmod ")]
                    self.assertEqual(len(insmod), 1, calls)
                    self.assertEqual([w for w in insmod[0] if w.startswith("ubi_devices=")],
                                     [f"ubi_devices={count}"])

    def test_without_an_attached_ubi_device_the_module_is_not_loaded(self) -> None:
        def missing(unit: Unit) -> None:
            shutil.rmtree(unit.paths["sys_ubi"])

        cases = {
            "an empty class": lambda unit: self.ubi_class(unit),
            "only the version file": lambda unit: self.ubi_class(unit, files=("version",)),
            "only volumes": lambda unit: self.ubi_class(unit, "ubi7_0", "ubi11_0"),
            "a plain file": lambda unit: self.ubi_class(unit, files=("ubi0",)),
            "no class folder": missing,
        }
        for board in BOARDS:
            for label, arrange in cases.items():
                with self.subTest(board=board, case=label):
                    unit = self.fresh()
                    arrange(unit)
                    self.assert_storage_refused(unit, "no UBI device in", board)

    def test_a_process_that_can_no_longer_be_read_stops_the_launch(self) -> None:
        for board in BOARDS:
            for label, command in (("no fd folder", '/bin/rmdir "{0}/fd"'), ("empty stat", ': >"{0}/stat"'),
                                   ("no stat", '/bin/rm "{0}/stat"')):
                with self.subTest(board=board, case=label):
                    unit = self.fresh()
                    directory = POSIX.to_posix(unit.process(404, "helperd").parent)
                    unit.on_last_kill(command.format(directory))
                    self.assert_still_running(unit, board)

    def test_a_watchdog_scan_that_cannot_read_a_process_refuses(self) -> None:
        unit = self.unit
        (unit.process(404, "helperd").parent / "fd").rmdir()
        for args in ((), ("--preflight-only",)):
            with self.subTest(args=args):
                proc = self.refused(unit, (1,), args=args)
                self.assertIn("cannot tell who has the watchdog open", proc.stderr)

    def test_processes_that_are_gone_need_no_readable_fd_folder(self) -> None:
        unit = self.unit
        for pid, letter in ((301, "Z"), (302, "X")):
            (unit.process(pid, "EP085_Main_R", letter).parent / "fd").rmdir()
        # Listed by the glob and gone when looked at.
        (unit.paths["proc"] / "505").symlink_to(unit.root / "exited")
        proc, calls = unit.run()
        self.assert_ordered_launch(unit, proc, calls)
        self.assertEqual(self.loop_waits(calls), 0, calls)

    def test_a_listing_that_fails_for_a_moment_is_tried_again(self) -> None:
        for failures, launches in ((2, True), (3, False)):
            with self.subTest(failures=failures):
                unit = self.fresh()
                fd = POSIX.to_posix(unit.process(404, "helperd").parent / "fd")
                count = POSIX.to_posix(unit.root / "listings")
                unit.shim("ls", (
                    f'case "$2" in "{fd}") echo . >>"{count}"\n'
                    f'    [ "$(wc -l <"{count}")" -gt {failures} ] || exit 2 ;;\n'
                    'esac\nexec /bin/ls "$@"\n'
                ))
                if launches:
                    self.assert_launched(unit)
                else:
                    self.refused(unit, (1,))

    def test_wrong_live_symbols_are_refused(self) -> None:
        unit = self.unit
        symbols = unit.paths["proc"] / "kallsyms"
        live = symbols.read_text(encoding="ascii")
        for name, text in {
            "missing": live.replace("80008040 T setup_mm_for_reboot\n", ""),
            "moved": live.replace("80008010 T printk", "80008100 T printk"),
            "hidden": live.replace("80008050 T v7", "00000000 T v7"),
        }.items():
            with self.subTest(name):
                symbols.write_bytes(text.encode())
                self.refused(unit, (1,))


RT_ARGS = "nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs workqueue.unbound_cpus=0-2"
IMAGE = {"sp16": "zImage-sp16-dtb", "djs1000": "zImage-djs1000-dtb"}


class TestAppStart(unittest.TestCase):
    """--app ID: the volume and folder of the session go on the 6.12 command line."""

    SHELL = "sh"

    def fresh(self) -> Unit:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        unit = Unit(Path(temp.name), self.SHELL)
        self.app(unit.paths["stick"])
        return unit

    @staticmethod
    def app(session: Path, app: str = "demo") -> None:
        folder = session / "apps" / app
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "app.ini").write_bytes(b"name=Demo\nexe=app\nkernel=6.12\n")

    @staticmethod
    def mounts(unit: Unit, *mounts: tuple[str, Path | str]) -> None:
        lines = ["rootfs / rootfs rw 0 0\n"]
        lines += [f"{device} {point if isinstance(point, str) else POSIX.to_posix(point)} vfat rw 0 0\n"
                  for device, point in mounts]
        (unit.paths["proc"] / "mounts").write_bytes("".join(lines).encode())

    def launch(self, unit: Unit, board: str, *args: str, env: dict[str, str | None] | None = None) -> list[str]:
        """Launch and return the module's arguments after atags_addr and ubi_devices."""
        proc, calls = unit.run(*args, unit=board, env=env)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr + unit.console())
        stage = POSIX.to_posix(unit.paths["stage"])
        head = f"insmod {stage}/kexec_ram.ko image_path={stage}/{IMAGE[board]} atags_addr=0 ubi_devices=2"
        insmod = [c for c in calls if c.startswith("insmod ")]
        self.assertEqual(len(insmod), 1, calls)
        self.assertTrue(insmod[0].startswith(head), insmod[0])
        return insmod[0][len(head):].strip()

    @staticmethod
    def expected(board: str, source: str, folder: str, extra: str = "", app: str = "demo",
                 splash: str = "", quiet: bool = True) -> str:
        line = (f'cmdline="{RT_ARGS} panic=10 sp16_app={app} sp16_source={source} '
                f'sp16_folder={folder} sp16_contract=0.2{f" sp16_splash={splash}" if splash else ""}'
                f'{f" {BOOT_HOLD}=5000" if quiet else ""}{extra}"')
        return (line + (" wdt_timeout_sec=60" if board == "djs1000" else "")
                + (" bands=0" if quiet else ""))

    def refused(self, unit: Unit, board: str, code: int, *args: str,
                env: dict[str, str | None] | None = None) -> str:
        for extra in ((), ("--preflight-only",)):
            before = state(unit.disk)
            proc, calls = unit.run(*extra, *args, unit=board, env=env)
            self.assertEqual(proc.returncode, code, proc.stdout + proc.stderr)
            self.assertEqual(state(unit.disk), before)
            self.assertEqual([c for c in calls if c != "uname -r"], [])
            self.assertFalse(unit.paths["stage"].exists())
            self.assertEqual(unit.panel.read_bytes(), b"")
        return proc.stderr

    def test_the_command_line_names_the_app_volume_and_folder(self) -> None:
        for board in BOARDS:
            for device, source in (("/dev/sda1", "usb"), ("/dev/sdc", "usb"), ("/dev/mmcblk0p1", "emmc")):
                for folder in ("", "sp16boot", "sets/live_1.0-a"):
                    with self.subTest(board=board, device=device, folder=folder):
                        unit = self.fresh()
                        session = unit.paths["stick"] / folder
                        self.app(session)
                        self.mounts(unit, (device, unit.paths["stick"]))
                        args = self.launch(unit, board, "--app", "demo",
                                           env={"BOOTMENU_STICK": POSIX.to_posix(session)})
                        self.assertEqual(args, self.expected(board, source, folder))

    def test_the_longest_and_then_the_last_mount_holds_the_session(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            disk, stick = unit.disk, unit.paths["stick"]
            beside = POSIX.to_posix(stick)[:-1]
            for label, table, source, folder in (
                ("inner listed last", (("/dev/mmcblk0p1", disk), ("/dev/sda1", stick)), "usb", ""),
                ("inner listed first", (("/dev/sda1", stick), ("/dev/mmcblk0p1", disk)), "usb", ""),
                ("over another", (("/dev/sdb2", stick), ("/dev/sda1", stick)), "usb", ""),
                ("name is a prefix", (("/dev/mmcblk0p1", disk), ("/dev/sda1", beside)), "emmc", stick.name),
            ):
                with self.subTest(board=board, case=label):
                    self.mounts(unit, *table)
                    self.assertEqual(self.launch(unit, board, "--app", "demo"),
                                     self.expected(board, source, folder))
                    shutil.rmtree(unit.paths["stage"])
                    unit.panel.write_bytes(b"")

    def test_a_session_on_any_other_device_is_refused(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            stick = unit.paths["stick"]
            tables = {name: ((name, stick),) for name in (
                "/dev/sdb2", "/dev/sda10", "/dev/mmcblk0p2", "/dev/mmcblk1p1", "ubi11:misc", "/dev/ubi0_0",
                "tmpfs",
            )}
            tables["hidden by another"] = (("/dev/sda1", stick), ("/dev/sdb2", stick))
            tables["on the root file system"] = ()
            for name, table in tables.items():
                with self.subTest(board=board, table=name):
                    self.mounts(unit, *table)
                    self.assertIn("cannot find apps/demo", self.refused(unit, board, 2, "--app", "demo"))

    def test_a_folder_the_command_line_cannot_carry_is_refused(self) -> None:
        for board in BOARDS:
            for folder in ("my set", "a=b", "sets/x y/z", "a..b", "..x", "x../y", "sets/a..b"):
                with self.subTest(board=board, folder=folder):
                    unit = self.fresh()
                    session = unit.paths["stick"] / folder
                    self.app(session)
                    self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                    self.refused(unit, board, 2, "--app", "demo",
                                 env={"BOOTMENU_STICK": POSIX.to_posix(session)})

    def test_the_session_is_the_folder_behind_links_and_dots(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            stick = unit.paths["stick"]
            self.app(stick / "set")
            (stick / "set" / "inner").mkdir()
            link = unit.root / "session-link"
            link.symlink_to(stick / "set", target_is_directory=True)
            self.mounts(unit, ("/dev/sda1", stick))
            root = POSIX.to_posix(unit.root)
            for label, value in (("link", f"{root}/{link.name}"),
                                 ("dot dot", f"{POSIX.to_posix(stick)}/set/inner/..")):
                with self.subTest(board=board, case=label):
                    self.assertEqual(
                        self.launch(unit, board, "--app", "demo", env={"BOOTMENU_STICK": value}),
                        self.expected(board, "usb", "set"),
                    )
                    shutil.rmtree(unit.paths["stage"])
                    unit.panel.write_bytes(b"")

    def test_a_missing_session_is_refused(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
            dangling = unit.root / "dangling"
            dangling.symlink_to(unit.root / "nowhere")
            root = POSIX.to_posix(unit.root)
            for value in (None, "", f"{root}/nowhere", f"{root}/{dangling.name}"):
                with self.subTest(board=board, value=value):
                    self.refused(unit, board, 2, "--app", "demo", env={"BOOTMENU_STICK": value})

    def test_a_missing_or_malformed_id_is_refused(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
            for args in (("--app",), ("--app", ""), ("--app", "Demo"), ("--app", "a b"), ("--app", "../demo"),
                         ("--app", "demo sp16_dev=ssh")):
                with self.subTest(board=board, args=args):
                    if args == ("--app",):
                        proc, calls = unit.run(*args, unit=board)
                        self.assertEqual(proc.returncode, 1, proc.stderr)
                        self.assertEqual(calls, [])
                    else:
                        self.assertIn("needs an app id", self.refused(unit, board, 1, *args))

    def test_an_app_id_has_at_most_32_characters(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board, length=32):
                unit = self.fresh()
                app = "a" * 32
                self.app(unit.paths["stick"], app)
                self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                self.assertEqual(self.launch(unit, board, "--app", app),
                                 self.expected(board, "usb", "", app=app))
            with self.subTest(board=board, length=33):
                unit = self.fresh()
                app = "a" * 33
                self.app(unit.paths["stick"], app)
                self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                self.assertIn("at most 32 characters", self.refused(unit, board, 1, "--app", app))

    @staticmethod
    def disks(unit: Unit, *names: str) -> None:
        for name in names:
            (unit.paths["sys_block"] / name).mkdir(parents=True)

    def test_a_usb_session_needs_the_only_usb_disk(self) -> None:
        for board in BOARDS:
            for names in (("sda", "sdb"), ("sda", "sdb", "sdc")):
                with self.subTest(board=board, disks=names):
                    unit = self.fresh()
                    self.disks(unit, *names)
                    self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                    self.assertIn("leave only one USB stick in the unit",
                                  self.refused(unit, board, 2, "--app", "demo"))
            with self.subTest(board=board, disks="one beside others"):
                unit = self.fresh()
                self.disks(unit, "sda", "mmcblk0", "ram0")
                self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                self.assertEqual(self.launch(unit, board, "--app", "demo"),
                                 self.expected(board, "usb", ""))

    def test_usb_sticks_do_not_matter_to_an_internal_session_or_a_plain_launch(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board, source="emmc"):
                unit = self.fresh()
                self.disks(unit, "sda", "sdb")
                self.mounts(unit, ("/dev/mmcblk0p1", unit.paths["stick"]))
                self.assertEqual(self.launch(unit, board, "--app", "demo"),
                                 self.expected(board, "emmc", ""))
            with self.subTest(board=board, source="no app"):
                unit = self.fresh()
                self.disks(unit, "sda", "sdb")
                self.launch(unit, board)

    def test_an_app_without_its_ini_is_refused(self) -> None:
        for board in BOARDS:
            unit = self.fresh()
            self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
            (unit.paths["stick"] / "apps" / "bare").mkdir()
            (unit.paths["stick"] / "apps" / "folder" / "app.ini").mkdir(parents=True)
            for app in ("nothere", "bare", "folder"):
                with self.subTest(board=board, app=app):
                    self.assertIn(f"cannot find apps/{app}", self.refused(unit, board, 2, "--app", app))

    def test_mounts_that_cannot_be_read_refuse_the_app(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board):
                unit = self.fresh()
                (unit.paths["proc"] / "mounts").unlink()
                self.refused(unit, board, 2, "--app", "demo")

    def test_a_command_line_that_already_names_an_app_is_refused(self) -> None:
        unit = self.fresh()
        self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
        for given in ("sp16_app=other", "quiet sp16_app=demo panic=10"):
            with self.subTest(given=given):
                self.assertIn("already names an app",
                              self.refused(unit, "sp16", 1, "--app", "demo", env={"SP16_CMDLINE": given}))

    def test_a_given_command_line_keeps_its_words(self) -> None:
        unit = self.fresh()
        self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
        args = self.launch(unit, "sp16", "--app", "demo", env={"SP16_CMDLINE": "quiet my_sp16_app=x"})
        self.assertEqual(args, 'cmdline="quiet my_sp16_app=x panic=10 sp16_app=demo sp16_source=usb '
                               f'sp16_folder= sp16_contract=0.2 {BOOT_HOLD}=5000" bands=0')

    def test_bands_on_request_leaves_the_display_alone(self) -> None:
        for board in BOARDS:
            for args in (("--app", "demo", "--bands"), ("--bands", "--app", "demo")):
                with self.subTest(board=board, args=args):
                    unit = self.fresh()
                    self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                    self.assertEqual(self.launch(unit, board, *args),
                                     self.expected(board, "usb", "", quiet=False))

    def test_an_app_named_by_the_given_command_line_starts_quietly_too(self) -> None:
        for given, passed in (
            ("sp16_app=demo", f'cmdline="sp16_app=demo {BOOT_HOLD}=5000" bands=0'),
            (f"sp16_app=demo {BOOT_HOLD}=100", f'cmdline="sp16_app=demo {BOOT_HOLD}=100" bands=0'),
            ("sp16_app=demo sp16_dev=ssh", 'cmdline="sp16_app=demo sp16_dev=ssh"'),
            ("sp16_dev=ssh sp16_app=demo", 'cmdline="sp16_dev=ssh sp16_app=demo"'),
        ):
            with self.subTest(given=given):
                unit = self.fresh()
                self.assertEqual(self.launch(unit, "sp16", env={"SP16_CMDLINE": given}), passed)

    def test_the_splash_is_named_only_when_the_app_has_one(self) -> None:
        for board in BOARDS:
            for folder in ("", "sp16boot"):
                for kind in ("file", "folder", "another app's", "none"):
                    with self.subTest(board=board, folder=folder, splash=kind):
                        unit = self.fresh()
                        session = unit.paths["stick"] / folder
                        self.app(session)
                        self.app(session, "other")
                        picture = session / "apps" / ("other" if kind == "another app's" else "demo") / "splash.bmp"
                        if kind == "folder":
                            picture.mkdir()
                        elif kind != "none":
                            picture.write_bytes(b"BM")
                        self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                        args = self.launch(unit, board, "--app", "demo",
                                           env={"BOOTMENU_STICK": POSIX.to_posix(session)})
                        self.assertEqual(args, self.expected(board, "usb", folder,
                                                             splash="apps/demo/splash.bmp" if kind == "file" else ""))

    def test_the_app_start_finds_the_splash_the_launcher_names(self) -> None:
        unit = self.fresh()
        session = unit.paths["stick"] / "sp16boot"
        self.app(session)
        (session / "apps" / "demo" / "splash.bmp").write_bytes(b"BM")
        self.mounts(unit, ("/dev/mmcblk0p1", unit.paths["stick"]))
        args = self.launch(unit, "sp16", "--app", "demo", env={"BOOTMENU_STICK": POSIX.to_posix(session)})
        # Hand that command line to the app start of the new kernel.
        start = wave9.Wave9AppSandboxMixin()
        with wave9.robust_tempdir() as root:
            case = start.make_case(root, cmdline=args.split('"')[1])
            picture = case["app_dir"] / "splash.bmp"
            picture.write_bytes(b"BM")
            start.run_init(case)
            shown = [line for line in start.calls(case) if line.endswith("splash.bmp")]
            self.assertEqual([line.split()[-1] for line in shown], [POSIX.to_posix(picture)])

    def test_the_network_address_and_framebuffer_follow_the_app(self) -> None:
        paddr = "sp16_fb_paddr=0x1a2b3c4d"
        for board in BOARDS:
            with self.subTest(board=board):
                unit = self.fresh()
                self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                (unit.eth0 / "address").write_bytes((MAC + "\n").encode())
                tool = (unit.payload if board == "djs1000" else unit.paths["app"]) / "sp16-fb-postcode"
                script(tool, f"echo {paddr}\n")
                if board == "djs1000":
                    unit.manifest((*BUNDLE, tool.name))
                else:
                    sums = unit.paths["app"] / "SHA256SUMS.txt"
                    line = f"{hashlib.sha256(tool.read_bytes()).hexdigest()}  {tool.name}\n"
                    sums.write_bytes(sums.read_bytes() + line.encode())
                self.assertEqual(self.launch(unit, board, "--app", "demo"),
                                 self.expected(board, "usb", "", f" {paddr} {FEC_ARG}"))

    def test_without_an_app_the_command_line_is_unchanged(self) -> None:
        for board, mac, expected in (
            ("sp16", False, ""),
            ("sp16", True, f'cmdline="{RT_ARGS} {FEC_ARG}"'),
            ("djs1000", False, "wdt_timeout_sec=60"),
            ("djs1000", True, f"cmdline={FEC_ARG} wdt_timeout_sec=60"),
        ):
            with self.subTest(board=board, mac=mac):
                unit = self.fresh()
                self.mounts(unit, ("/dev/sdb2", unit.paths["stick"]))
                if mac:
                    (unit.eth0 / "address").write_bytes((MAC + "\n").encode())
                self.assertEqual(self.launch(unit, board, env={"BOOTMENU_STICK": None}), expected)

    def test_preflight_with_an_app_changes_nothing(self) -> None:
        for board in BOARDS:
            with self.subTest(board=board):
                unit = self.fresh()
                self.mounts(unit, ("/dev/sda1", unit.paths["stick"]))
                before = state(unit.disk)
                proc, calls = unit.run("--preflight-only", "--app", "demo", unit=board)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertEqual(calls, ["uname -r"])
                self.assertEqual(state(unit.disk), before)
                self.assertFalse(unit.paths["stage"].exists())


@unittest.skipUnless(shutil.which("busybox") or POSIX.run(["busybox", "true"]).returncode == 0,
                     "BusyBox is not installed")
class TestDjsLaunchBusyBox(TestDjsLaunch):
    SHELL = "busybox"


@unittest.skipUnless(shutil.which("busybox") or POSIX.run(["busybox", "true"]).returncode == 0,
                     "BusyBox is not installed")
class TestAppStartBusyBox(TestAppStart):
    SHELL = "busybox"


if __name__ == "__main__":
    unittest.main()
