"""Exercise the offline DJS-1000 memory check with synthetic bootmenu captures."""

import hashlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


if __package__:
    from .test_board_hw_pins import DTS_PATH, compile_dtb
    from .test_wave1_stock_kbuild import EXPECTED_VERMAGIC_EXACT, build_synthetic_ko
else:
    from test_board_hw_pins import DTS_PATH, compile_dtb
    from test_wave1_stock_kbuild import EXPECTED_VERMAGIC_EXACT, build_synthetic_ko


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


def set_size_table(payload: bytearray, unpacked: int, bss: int, *, piggy: int = 0x200) -> None:
    """Give a synthetic zImage the endian and ext words and the kernel size table."""
    table = 0x100
    struct.pack_into("<III", payload, 0x30, 0x04030201, 0x45454545, table)
    struct.pack_into("<IIIIII", payload, table, 6, 0x5A534C4B, piggy, bss, 0x8000, 0x10000)
    struct.pack_into("<I", payload, piggy, unpacked)


MINIMAL_DTS = """/dts-v1/;
/ {
    #address-cells = <1>;
    #size-cells = <1>;
    compatible = "pioneer,djs1000", "fsl,imx6q";
    aliases { mmc0 = "/soc/bus@2100000/mmc@2198000"; };
    memory@10000000 { device_type = "memory"; reg = <0x10000000 0x40000000>; };
    soc {
        #address-cells = <1>;
        #size-cells = <1>;
        nand-controller@112000 { status = "disabled"; };
        bus@2100000 {
            #address-cells = <1>;
            #size-cells = <1>;
            mmc@2198000 { status = "disabled"; };
            usb@2184000 { status = "disabled"; dr_mode = "peripheral"; };
            usb@2184200 { status = "disabled"; dr_mode = "host"; };
        };
    };
};
"""


def make_build(root: Path, minimal_dtb: bool = False) -> Path:
    """Lay out a synthetic build. The minimal tree needs only dtc, not the kernel headers."""
    boot = root / "arch/arm/boot"
    dtb = boot / "dts/nxp/imx/imx6q-djs1000.dtb"
    dtb.parent.mkdir(parents=True)
    if minimal_dtb:
        source = root / "minimal.dts"
        source.write_text(MINIMAL_DTS, encoding="ascii", newline="\n")
        subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", str(dtb), str(source)], check=True)
        source.unlink()
    else:
        compile_dtb(DTS_PATH.with_name(dtb.with_suffix(".dts").name), dtb)
    system_map = root / "System.map"
    system_map.write_bytes(b"c0008000 T _text\nc1408000 B _end\n")
    image = boot / "Image"
    image.write_bytes(bytes(PAGE))
    payload = bytearray(PAGE)
    struct.pack_into("<III", payload, 36, 0x016F2818, 0, len(payload))
    set_size_table(payload, 19 * MIB, MIB)
    compressed = boot / "zImage"
    compressed.write_bytes(payload)
    return dtb


class TestDjsShutdown(unittest.TestCase):
    CPU = "==== /sys/devices/system/cpu/online\n0"
    HUB = "/sys/bus/usb/devices/1-0:1.0/driver -> ../../../../../bus/usb/drivers/hub"
    DRIVERS = "==== driver bindings\n" + HUB
    MODULES = "==== loaded module names\nsnd_din_midi"
    CLEAN = REPORT.replace("==== end", f"{CPU}\n\n{DRIVERS}\n\n{MODULES}\n==== end")

    def check_shutdown(self, report: str, expected: int, baseline: str | None = None) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            args = []
            if baseline is not None:
                before = root / "before.txt"
                before.write_bytes(baseline.encode("ascii"))
                args.extend(["--baseline", str(before)])
            proc = run_check(CHECK.with_name("check_djs_shutdown.py"), root, report, *args)
            output = proc.stdout + proc.stderr
            self.assertEqual(proc.returncode, expected, msg=output)
            self.assertIn("offline", output.lower())
            self.assertRegex(output.lower(), r"live|hardware")
            if baseline is not None and expected == 0:
                self.assertIn("unverified", output.lower())

    def test_shutdown_blockers_and_incomplete_evidence(self) -> None:
        cpu, drivers, modules, clean = self.CPU, self.DRIVERS, self.MODULES, self.CLEAN
        self.check_shutdown(clean, 0)
        for name, report in {
            "duplicate driver path": clean.replace(drivers, drivers + "\n" + self.HUB),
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

    def test_shutdown_accepts_the_usb_gadget_and_bound_usb_devices(self) -> None:
        for module in ("g_midi", "g-midi"):
            with self.subTest(module=module):
                self.check_shutdown(self.CLEAN.replace(self.MODULES, f"{self.MODULES}\n{module}"), 0)
        client = "/sys/bus/usb/devices/2-1:1.0/driver -> ../../drivers/"
        for driver in ("usb-storage", "usb_storage", "uas", "snd-usb-audio"):
            with self.subTest(driver=driver):
                report = self.CLEAN.replace(self.DRIVERS, f"{self.DRIVERS}\n{client}{driver}")
                self.check_shutdown(report, 0)
                # A bound device does not hide the other blockers.
                self.check_shutdown(report.replace(self.CPU, self.CPU + "-3"), 1)

    def test_shutdown_requires_stable_interrupts_and_clean_baseline(self) -> None:
        dma = " 34: 4 GIC sdma"
        usb = " 75: 2 GIC fsl-usb2-udc, ehci_hcd:usb1"
        interrupts = f"==== relevant interrupts\n{dma}\n{usb}"
        clean = self.CLEAN.replace(self.MODULES, f"{interrupts}\n\n{self.MODULES}")
        self.check_shutdown(clean, 0, baseline=clean)
        for name, current in {
            "count advanced": clean.replace("75: 2", "75: 3"),
            "count decreased": clean.replace("34: 4", "34: 3"),
            "owner changed": clean.replace("ehci_hcd:usb1", "ehci_hcd:usb2"),
            "row missing": clean.replace(usb, ""),
            "duplicate IRQ": clean.replace(dma, dma + "\n" + dma),
            "malformed count": clean.replace("34: 4", "34: NaN"),
            "missing section": self.CLEAN,
        }.items():
            with self.subTest(current=name):
                self.check_shutdown(current, 1, baseline=clean)
        for name, before in {
            "truncated": clean.split("==== end")[0],
            "missing interrupts": self.CLEAN,
            "blocked": clean.replace(self.CPU, self.CPU + "-3"),
        }.items():
            with self.subTest(baseline=name):
                self.check_shutdown(clean, 1, baseline=before)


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

            compressed.write_bytes(payload)
            for end in (b"c0008fff", b"c2000001"):
                with self.subTest(end=end):
                    system_map.write_bytes(b"c0008000 T _text\n" + end + b" B _end\n")
                    check(False)

    @unittest.skipUnless(shutil.which("fdtget") and shutil.which("dtc"), "FDT tools not available")
    def test_zimage_size_table_must_match_the_linked_kernel_span(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_build(root, minimal_dtb=True)
            compressed = root / "arch/arm/boot/zImage"
            payload = bytearray(compressed.read_bytes())

            def check(fits: bool) -> None:
                proc = run_check(CHECK, root, REPORT, "--build-dir", str(root))
                self.assertEqual(proc.returncode == 0, fits, msg=proc.stdout + proc.stderr)

            check(True)
            # The size table must agree with System.map _end - _text (20 MiB).
            def with_table(unpacked: int, bss: int) -> None:
                changed = payload.copy()
                set_size_table(changed, unpacked, bss)
                compressed.write_bytes(changed)

            with_table(19 * MIB, MIB)
            check(True)
            for name, (unpacked, bss) in {
                "zero image with matching span": (0, 20 * MIB),
                "image short": (19 * MIB - 1, MIB),
                "image long": (19 * MIB + 1, MIB),
                "bss short": (19 * MIB, MIB - 1),
                "bss long": (19 * MIB, MIB + 1),
            }.items():
                with self.subTest(table=name):
                    with_table(unpacked, bss)
                    check(False)
            with self.subTest(table="same total, other split"):
                with_table(18 * MIB, 2 * MIB)
                check(True)
            # Move the size word without changing the linked kernel span.
            for name, offset, valid in (("unaligned piggy", 0x203, True), ("piggy in header", 0x10, False)):
                with self.subTest(table=name):
                    changed = payload.copy()
                    set_size_table(changed, 19 * MIB, MIB, piggy=offset)
                    compressed.write_bytes(changed)
                    check(valid)

            for name, damage in {
                "endian word": lambda p: struct.pack_into("<I", p, 0x30, 0),
                "ext word": lambda p: struct.pack_into("<I", p, 0x34, 0),
                "unaligned table": lambda p: struct.pack_into("<I", p, 0x38, 0x101),
                "table past end": lambda p: struct.pack_into("<I", p, 0x38, PAGE - 4),
                "tag": lambda p: struct.pack_into("<I", p, 0x104, 0),
                "count": lambda p: struct.pack_into("<I", p, 0x100, 5),
                "oversized count": lambda p: struct.pack_into("<I", p, 0x100, 7),
                "wrong text offset": lambda p: struct.pack_into("<I", p, 0x110, 0x9000),
                "heap above 64 KiB": lambda p: struct.pack_into("<I", p, 0x114, 0x10001),
                "heap consumes nearly all padding": lambda p: struct.pack_into("<I", p, 0x114, 4 * MIB - 1),
                "excessive heap": lambda p: struct.pack_into("<I", p, 0x114, 4 * MIB + 1),
                "size word past end": lambda p: struct.pack_into("<I", p, 0x108, PAGE - 3),
            }.items():
                with self.subTest(damage=name):
                    broken = payload.copy()
                    damage(broken)
                    compressed.write_bytes(broken)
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

    @unittest.skipUnless(all(shutil.which(tool) for tool in ("dtc", "fdtget", "fdtput")),
                         "FDT tools not available")
    def test_dtb_cannot_restrict_usable_memory(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            dtb = make_build(root, minimal_dtb=True)
            original = dtb.read_bytes()
            args = ("--build-dir", str(root))
            baseline = run_check(CHECK, root, REPORT, *args)
            self.assertEqual(baseline.returncode, 0, baseline.stderr)
            for node, prop in (
                ("/memory@10000000", "linux,usable-memory"),
                ("/chosen", "linux,usable-memory-range"),
            ):
                with self.subTest(node=node, prop=prop):
                    dtb.write_bytes(original)
                    subprocess.run(
                        ["fdtput", "-p", "-t", "x", str(dtb), node, prop, "10000000", "01000000"],
                        check=True,
                    )
                    proc = run_check(CHECK, root, REPORT, *args)
                    self.assertNotEqual(proc.returncode, 0)


@unittest.skipUnless(shutil.which("fdtget") and shutil.which("dtc"), "FDT tools not available")
class TestDjsLoaderBundle(unittest.TestCase):
    def test_bundle_matches_build_and_capture(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build = root / "build"
            dtb = make_build(build, minimal_dtb=True)
            output = root / "djs1000"
            module = root / "kexec_ram.ko"
            manifest = root / "manifest.json"
            symvers = root / "Module.symvers"
            report = root / "stock.txt"
            capture = REPORT.replace(
                "==== end", "==== runtime lookup names only\nsetup_mm_for_reboot T visible\n"
                "v7_flush_kern_cache_all T visible\n==== end"
            )
            report.write_bytes(capture.encode())
            release = "3.0.101-2790-gc248ed7-svn3142"
            vermagic = release + " " + EXPECTED_VERMAGIC_EXACT.split(" ", 1)[1]
            versions = [("printk", 0x27E1A049), ("kallsyms_lookup_name", 2),
                        ("__kmalloc", 3), ("module_layout", 0x39B98A92)]
            symvers.write_bytes("".join(
                f"0x{crc:08x}\t{name}\tvmlinux\tEXPORT_SYMBOL\n" for name, crc in versions
            ).encode())
            symbols = [
                {"name": name, "crcHex": f"0x{crc:08x}", "vmlinuxOffset": f"0x{i * 16:08x}"}
                for i, (name, crc) in enumerate(versions, start=1)
            ]
            data = {"board": "djs1000", "vermagic": vermagic.rstrip(), "symbols": symbols}
            manifest.write_bytes(json.dumps(data).encode())

            def check(ok: bool = False) -> None:
                before = snapshot(root)
                proc = subprocess.run(
                    [sys.executable, "-B", str(CHECK.with_name("prepare_djs_loader.py")),
                     "--module", str(module), "--symvers", str(symvers), "--manifest", str(manifest),
                     "--build-dir", str(build), "--report", str(report), "--output", str(output)],
                    cwd=root, capture_output=True, text=True, check=False,
                )
                if not ok:
                    self.assertEqual(snapshot(root), before)
                self.assertNotIn("Traceback", proc.stderr)
                self.assertEqual(proc.returncode == 0, ok, proc.stdout + proc.stderr)

            for board in (None, "sp16"):
                module.write_bytes(build_synthetic_ko(vermagic=vermagic, sampler_board=board, versions=versions))
                check()
            module.write_bytes(build_synthetic_ko(sampler_board="djs1000", versions=versions))
            check()
            module.write_bytes(build_synthetic_ko(vermagic=vermagic, sampler_board="djs1000", versions=versions))
            manifest.write_bytes(json.dumps(dict(data, board="sp16")).encode())
            check()
            bad = [dict(symbols[0], vmlinuxOffset="0xffffffff"), *symbols[1:]]
            manifest.write_bytes(json.dumps(dict(data, symbols=bad)).encode())
            check()
            manifest.write_bytes(json.dumps(data).encode())
            report.write_bytes(capture.replace(release, "3.0.101").encode())
            check()
            report.write_bytes(capture.encode())
            check(True)
            expected = {"kexec_ram.ko", "zImage-djs1000-dtb", "loader.abi"}
            self.assertEqual({p.name for p in output.iterdir()}, expected | {"SHA256SUMS.txt"})
            self.assertEqual((output / module.name).read_bytes(), module.read_bytes())
            packed = (build / "arch/arm/boot/zImage").read_bytes() + dtb.read_bytes()
            self.assertEqual((output / "zImage-djs1000-dtb").read_bytes(), packed)
            abi = (output / "loader.abi").read_text().splitlines()
            self.assertIn(f"release {release}", abi)
            for i, (name, _) in enumerate(versions[:3], start=1):
                self.assertIn(f"offset {name} {i * 16}", abi)
            sums = (output / "SHA256SUMS.txt").read_text().splitlines()
            self.assertCountEqual(sums, [f"{hashlib.sha256((output / f).read_bytes()).hexdigest()}  {f}"
                                         for f in expected])
