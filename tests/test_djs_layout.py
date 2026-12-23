"""Exercise the offline DJS-1000 memory check with synthetic bootmenu captures."""

import hashlib
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


if __package__:
    from .test_board_hw_pins import DTS_PATH, compile_dtb
else:
    from test_board_hw_pins import DTS_PATH, compile_dtb


CHECK = Path(__file__).resolve().parents[1] / "stock-kbuild" / "check_djs_layout.py"
MIB = 1024 * 1024
PAGE = 4096
REPORT = """DJS-1000 stock Linux under bootmenu, Pioneer app stopped
fb0 smem_start=0x18000000 smem_len=768000 line_length=1600

==== /proc/sys/kernel/osrelease
3.0.101-2790-gc248ed7-svn3142

==== /proc/iomem
10000000-3effffff : System RAM
  10500000-109fffff : Kernel text
  10a00000-10bfffff : Kernel data
3f000000-3fffffff : galcore managed memory
40000000-4fffffff : System RAM

==== end
"""


def snapshot(root: Path) -> dict[str, str]:
    return {
        p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() if p.is_file() else "dir"
        for p in root.rglob("*")
    }


def run_check(tool: Path, root: Path, report: str | None, *args: str) -> subprocess.CompletedProcess[str]:
    if report is not None:
        capture = root / "memory.txt"
        capture.write_bytes(report.encode("ascii"))
        args = (str(capture), *args)
    before = snapshot(root)
    proc = subprocess.run(
        [sys.executable, "-B", str(tool), *args],
        cwd=root, text=True, capture_output=True, check=False,
    )
    if snapshot(root) != before:
        raise AssertionError("offline check changed the sandbox")
    if "Traceback" in proc.stderr:
        raise AssertionError(proc.stderr)
    return proc


def make_build(root: Path) -> Path:
    boot = root / "arch/arm/boot"
    dtb = boot / "dts/nxp/imx/imx6q-djs1000.dtb"
    dtb.parent.mkdir(parents=True)
    compile_dtb(DTS_PATH.with_name(dtb.with_suffix(".dts").name), dtb)
    system_map = root / "System.map"
    system_map.write_bytes(b"c0008000 T _text\nc1408000 B _end\n")
    image = boot / "Image"
    image.write_bytes(bytes(PAGE))
    payload = bytearray(PAGE)
    struct.pack_into("<III", payload, 36, 0x016F2818, 0, len(payload))
    compressed = boot / "zImage"
    compressed.write_bytes(payload)
    return dtb


class TestDjsShutdown(unittest.TestCase):
    def check_shutdown(self, report: str, expected: int) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            proc = run_check(CHECK.with_name("check_djs_shutdown.py"), Path(tmp), report)
            output = proc.stdout + proc.stderr
            self.assertEqual(proc.returncode, expected, msg=output)
            self.assertIn("offline", output.lower())
            self.assertRegex(output.lower(), r"live|hardware")

    def test_shutdown_blockers_and_incomplete_evidence(self) -> None:
        cpu = "==== /sys/devices/system/cpu/online\n0"
        drivers = "==== driver bindings\n/sys/bus/usb/devices/1-0:1.0/driver -> ../../../../../bus/usb/drivers/hub"
        modules = "==== loaded module names\nsnd_din_midi"
        clean = REPORT.replace("==== end", f"{cpu}\n\n{drivers}\n\n{modules}\n==== end")
        self.check_shutdown(clean, 0)
        for name, report in {
            "USB MIDI": clean.replace(modules, modules + "\ng_midi"),
            "USB storage": clean.replace("/drivers/hub", "/drivers/usb-storage"),
            "all CPUs": clean.replace(cpu, cpu + "-3"),
            "wrong CPU": clean.replace(cpu, cpu[:-1] + "1"),
            "bad CPU list": clean.replace(cpu, cpu + "-"),
            "bad binding": clean.replace(" -> ", " "),
            "bad module": clean.replace("snd_din_midi", "snd_din_midi invalid"),
        }.items():
            with self.subTest(name=name):
                self.check_shutdown(report, 1)
        for section in (cpu, drivers, modules):
            heading = section.splitlines()[0]
            for replacement in ("", heading):
                with self.subTest(section=heading, missing=not replacement):
                    self.check_shutdown(clean.replace(section, replacement), 1)


class TestDjsLayout(unittest.TestCase):
    def check_layout(self, fits: bool, report: str = REPORT, **sizes: int) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            args = []
            dimensions = {"image": 8 * MIB, "dtb": 64 * 1024, "kernel": 20 * MIB, **sizes}
            for key, size in dimensions.items():
                args.extend([f"--{key}-bytes", str(size)])
            proc = run_check(CHECK, root, report, *args)
            self.assertEqual(proc.returncode == 0, fits, msg=proc.stdout + proc.stderr)

    def test_capture_and_reservations(self) -> None:
        self.check_layout(True)
        for name, report in {
            "wrong board": REPORT.replace("DJS-1000", "SP-16"),
            "truncated": REPORT.split("==== end")[0],
            "stock release": REPORT.replace("-svn3142", ""),
            "framebuffer collision": REPORT.replace("0x18000000", "0x12000000"),
            "missing RAM": REPORT.replace("40000000-4fffffff : System RAM", ""),
            "invalid range": REPORT.replace("10000000-3effffff", "3effffff-10000000"),
            "reserved collision": REPORT.replace(
                "3f000000-", "  12010000-12010fff : peripheral buffer\n3f000000-"
            ),
        }.items():
            with self.subTest(name=name):
                self.check_layout(False, report)

    def test_decompression_limit_including_bss(self) -> None:
        limit = 0x12000000 - 0x10008000
        self.check_layout(True, kernel=limit)
        self.check_layout(False, kernel=limit + 1)

    def test_page_rounding_and_dtb_growth(self) -> None:
        # Leave four MiB for the decompressor and one page for DTB growth.
        exact = {"image": 30 * MIB - PAGE, "dtb": MIB, "initrd": 29 * MIB}
        self.check_layout(True, **exact)
        for key in exact:
            with self.subTest(key=key):
                self.check_layout(False, **{**exact, key: exact[key] + 1})
        self.check_layout(False, image=32 * MIB, dtb=MIB, initrd=32 * MIB)

    def test_negative_sizes(self) -> None:
        for key in ("image", "dtb", "kernel", "initrd"):
            with self.subTest(key=key):
                self.check_layout(False, **{key: -1})

    def test_incomplete_build(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            proc = run_check(CHECK, root, REPORT, "--build-dir", str(root))
            self.assertNotEqual(proc.returncode, 0)

    @unittest.skipUnless(shutil.which("fdtget"), "fdtget not available")
    def test_build_artifacts_and_kernel_footprint(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_build(root)
            system_map = root / "System.map"
            compressed = root / "arch/arm/boot/zImage"
            payload = bytearray(compressed.read_bytes())

            def check(fits: bool, *extra: str) -> None:
                proc = run_check(CHECK, root, REPORT, "--build-dir", str(root), *extra)
                self.assertEqual(proc.returncode == 0, fits, msg=proc.stdout + proc.stderr)

            check(True)
            for option in ("--image-bytes", "--dtb-bytes", "--kernel-bytes"):
                with self.subTest(option=option):
                    check(False, option, str(PAGE))
            for offset in (36, 40, 44):
                with self.subTest(header_offset=offset):
                    corrupt = payload.copy()
                    corrupt[offset] ^= 1
                    compressed.write_bytes(corrupt)
                    check(False)
            compressed.write_bytes(payload)
            for end in (b"c0008fff", b"c2000001"):
                with self.subTest(end=end):
                    system_map.write_bytes(b"c0008000 T _text\n" + end + b" B _end\n")
                    check(False)

    @unittest.skipUnless(shutil.which("fdtget"), "fdtget not available")
    def test_measurements_are_report_free_and_replayable(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dtb = make_build(root)
            args = ("--measure-build", str(root))
            proc = run_check(CHECK, root, None, *args)
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            self.assertEqual(
                proc.stdout,
                f"--image-bytes {PAGE} --dtb-bytes {dtb.stat().st_size} --kernel-bytes {20 * MIB}\n",
            )
            replay = run_check(CHECK, root, REPORT, *proc.stdout.split())
            self.assertEqual(replay.returncode, 0, msg=replay.stderr)
            self.assertNotEqual(run_check(CHECK, root, REPORT, *args).returncode, 0)
            for option in ("--image-bytes", "--dtb-bytes", "--kernel-bytes", "--initrd-bytes", "--build-dir"):
                with self.subTest(option=option):
                    value = str(root) if option == "--build-dir" else str(PAGE)
                    mixed = run_check(CHECK, root, None, *args, option, value)
                    self.assertNotEqual(mixed.returncode, 0)

    @unittest.skipUnless(shutil.which("fdtget") and shutil.which("fdtput"), "FDT tools not available")
    def test_both_build_modes_reject_enabled_or_reversed_usb_ports(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dtb = make_build(root)
            original = dtb.read_bytes()
            for address, wrong_role in (("2184000", "host"), ("2184200", "peripheral")):
                node = f"/soc/bus@2100000/usb@{address}"
                for prop, value in (("status", "okay"), ("dr_mode", wrong_role)):
                    dtb.write_bytes(original)
                    subprocess.run(["fdtput", "-t", "s", str(dtb), node, prop, value], check=True)
                    for mode, report in (("--measure-build", None), ("--build-dir", REPORT)):
                        with self.subTest(node=node, prop=prop, mode=mode):
                            proc = run_check(CHECK, root, report, mode, str(root))
                            self.assertNotEqual(proc.returncode, 0)
