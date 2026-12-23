"""Exercise the DJS QEMU launcher with a compiled tree and a simulated console."""

import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

if __package__:
    from .test_djs_layout import CHECK, make_build, make_tree, snapshot
else:
    from test_djs_layout import CHECK, make_build, make_tree, snapshot


LAUNCHER = CHECK.with_name("qemu_djs.py")
CONSOLE = """Linux version 6.12.120-sp16
Machine model: Pioneer DJ DJS-1000
SP16_STAGE3_INIT_START
SP16_UNAME: Linux 6.12.120-sp16
SP16_CPUS_ONLINE: 0-3
SP16_ZERO_FLASH_OK
DJS_BRINGUP_OK
SP16_STAGE3_INIT_READY
SP16_QEMU_SMOKE_PASS
"""

FAKE_QEMU = """#!/usr/bin/env python3
import os
import subprocess
import sys
import time
from pathlib import Path

Path(os.environ["QEMU_MARK"]).write_text("called")
args = sys.argv[1:]


def option(name):
    assert args.count(name) == 1, args
    return args[args.index(name) + 1]


def prop(tree, node, key):
    return subprocess.check_output(["fdtget", "-t", "s", str(tree), node, key], text=True).strip()


assert option("-M") == "sabrelite"
assert option("-smp") == "4"
assert "sp16_qemu_smoke=1" in option("-append").split()
assert not set(args).intersection({"-drive", "-blockdev", "-sd", "-hda", "-hdb", "-pflash", "-fsdev", "-virtfs"})
assert not any("usb-storage" in arg for arg in args)
source = Path(os.environ["SOURCE_DTB"])
copy = Path(option("-dtb"))
assert not source.samefile(copy)
node = prop(source, "/aliases", "serial0")
assert prop(copy, "/aliases", "serial0") == node
assert prop(source, node, "status") == "disabled"
assert prop(copy, node, "status") == "okay"
# The copy comes from the tree that was asked for.
for usb in ("usb@2184000", "usb@2184200"):
    node_status = "/soc/bus@2100000/" + usb
    assert prop(copy, node_status, "status") == prop(source, node_status, "status")
assert copy.name == source.name
# The watchdog is left as the build has it.
watchdog = "/soc/bus@2000000/watchdog@20bc000"
for key in ("status", "timeout-sec"):
    raw = [subprocess.run(["fdtget", str(tree), watchdog, key], capture_output=True) for tree in (source, copy)]
    assert (raw[0].returncode, raw[0].stdout) == (raw[1].returncode, raw[1].stdout)
assert subprocess.run(["fdtget", str(copy), "/aliases", "watchdog0"], capture_output=True).returncode != 0
assert prop(copy, "/chosen", "stdout-path") == "serial0:115200n8"
print(os.environ["BOOT_LOG"], flush=True)
time.sleep(float(os.environ["BOOT_SLEEP"]))
sys.exit(int(os.environ["BOOT_RC"]))
"""


@unittest.skipUnless(os.name == "posix" and shutil.which("fdtget") and shutil.which("fdtput"),
                     "requires POSIX and FDT tools")
class TestDjsQemu(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.dtb = make_build(self.root)
        fake = self.root / "qemu-system-arm"
        fake.write_bytes(FAKE_QEMU.encode("ascii"))
        fake.chmod(0o755)
        # The marker lives outside the snapshotted root and shows whether QEMU ran.
        outside = tempfile.TemporaryDirectory()
        self.addCleanup(outside.cleanup)
        self.mark = Path(outside.name) / "qemu-called"

    def launch(self, log: str = CONSOLE, rc: int = 0, *args: str,
               sleep: float = 0) -> subprocess.CompletedProcess[str]:
        env = dict(os.environ, PATH=str(self.root) + os.pathsep + os.environ["PATH"],
                   TMPDIR=str(self.root), SOURCE_DTB=str(self.dtb), BOOT_LOG=log,
                   BOOT_RC=str(rc), BOOT_SLEEP=str(sleep), QEMU_MARK=str(self.mark),
                   PYTHONDONTWRITEBYTECODE="1")
        self.mark.unlink(missing_ok=True)
        before = snapshot(self.root)
        result = subprocess.run(
            [sys.executable, "-B", str(LAUNCHER), "--build-dir", str(self.root), *args],
            cwd=self.root, env=env, capture_output=True, text=True, timeout=30, check=False,
        )
        # The source DTB and the build tree stay unchanged and no temporary copy is left.
        self.assertEqual(snapshot(self.root), before)
        self.assertEqual(list(self.root.glob("djs-qemu-*")), [])
        self.assertNotIn("Traceback", result.stderr + result.stdout)
        return result

    def assert_rejected(self, result: subprocess.CompletedProcess[str], qemu_ran: bool) -> None:
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertEqual(self.mark.exists(), qemu_ran)

    def test_console_boot_with_temporary_uart(self) -> None:
        result = self.launch()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue(self.mark.exists())

    def test_each_tree_is_booted_when_asked_for(self) -> None:
        diagnostic, peripherals = self.dtb, make_tree(self.root, "peripherals")
        for tree, dtb in (("diagnostic", diagnostic), ("peripherals", peripherals)):
            with self.subTest(tree=tree):
                self.dtb = dtb
                result = self.launch(CONSOLE, 0, "--tree", tree)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertTrue(self.mark.exists())

    def test_a_tree_under_the_other_name_never_reaches_qemu(self) -> None:
        diagnostic, peripherals = self.dtb, make_tree(self.root, "peripherals")
        built = {"diagnostic": diagnostic.read_bytes(), "peripherals": peripherals.read_bytes()}
        for tree, dtb, other in (("diagnostic", diagnostic, "peripherals"),
                                 ("peripherals", peripherals, "diagnostic")):
            with self.subTest(tree=tree):
                dtb.write_bytes(built[other])
                self.assert_rejected(self.launch(CONSOLE, 0, "--tree", tree), qemu_ran=False)
                dtb.write_bytes(built[tree])

    def test_incomplete_or_failed_boot(self) -> None:
        for case, log in {
            "missing milestone": CONSOLE.replace("SP16_ZERO_FLASH_OK", ""),
            "missing DJS marker": CONSOLE.replace("DJS_BRINGUP_OK", ""),
            "wrong board": CONSOLE.replace("DJS-1000", "TORAIZ SP-16"),
            "panic": CONSOLE + "Kernel panic - not syncing: fatal exception\n",
            "stall": "rcu: INFO: rcu_preempt detected stalls on CPUs/tasks:\n" + CONSOLE,
            "early DJS marker": CONSOLE.replace("SP16_ZERO_FLASH_OK\nDJS_BRINGUP_OK",
                                                "DJS_BRINGUP_OK\nSP16_ZERO_FLASH_OK"),
            "late DJS marker": CONSOLE.replace("DJS_BRINGUP_OK\nSP16_STAGE3_INIT_READY",
                                               "SP16_STAGE3_INIT_READY\nDJS_BRINGUP_OK"),
            "wrong kernel": CONSOLE.replace("6.12.120", "6.13.0"),
        }.items():
            with self.subTest(case=case):
                self.assertNotEqual(log, CONSOLE)
                self.assert_rejected(self.launch(log), qemu_ran=True)
        self.assert_rejected(self.launch(rc=7), qemu_ran=True)

    def test_stops_a_hung_boot(self) -> None:
        # The fake prints a full console but never exits, so only the timeout can end it.
        start = time.monotonic()
        result = self.launch(CONSOLE, 0, "--timeout", "2", sleep=60)
        self.assert_rejected(result, qemu_ran=True)
        self.assertLess(time.monotonic() - start, 20)

    def test_rejects_malformed_build(self) -> None:
        (self.root / "arch/arm/boot/zImage").write_bytes(bytes(4096))
        self.assert_rejected(self.launch(), qemu_ran=False)

    def test_rejects_unusable_dtb_before_qemu(self) -> None:
        original = self.dtb.read_bytes()
        for case, command in {
            "no serial0 alias": ["fdtput", "-d", str(self.dtb), "/aliases", "serial0"],
            "foreign board": ["fdtput", "-t", "s", str(self.dtb), "/", "compatible",
                              "fsl,imx6q-sabrelite", "fsl,imx6q"],
        }.items():
            with self.subTest(case=case):
                self.dtb.write_bytes(original)
                subprocess.run(command, check=True)
                self.assert_rejected(self.launch(), qemu_ran=False)
        with self.subTest(case="bad header"):
            self.dtb.write_bytes(original[:-4])
            self.assert_rejected(self.launch(), qemu_ran=False)
