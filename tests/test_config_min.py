"""Opt-in trimmed config (SP16_KCONFIG=min, docs/MIN-CONFIG.md).

Executable checks only:
- tools/sp16-min-kconfig.py `merge` and `check` run on synthetic fragments;
- tools/sp16-dt-driver-check.py runs on a synthetic DTB and a tiny fake
  kernel tree;
- kernel/build.sh rejects an unknown SP16_KCONFIG value before it writes
  anything;
- when SP16_WORK_DIR holds the 6.12.120 source and the ARM cross compiler is
  installed, sp16-min.config + sp16.config are resolved with the kernel's own
  allnoconfig (as kernel/build.sh does) and every asked value must survive.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
MIN_TOOL = REPO_ROOT / "tools" / "sp16-min-kconfig.py"
DT_TOOL = REPO_ROOT / "tools" / "sp16-dt-driver-check.py"
BUILD_SH = REPO_ROOT / "kernel" / "build.sh"
MIN_FRAGMENT = REPO_ROOT / "kernel" / "configs" / "sp16-min.config"
SP16_FRAGMENT = REPO_ROOT / "kernel" / "configs" / "sp16.config"


def run(argv: list[str], cwd: Path, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(argv, cwd=str(cwd), capture_output=True, text=True, check=False, timeout=600, env=env)


def snapshot(root: Path) -> dict[str, str]:
    out: dict[str, str] = {}
    for path in sorted(root.rglob("*")):
        if path.is_file():
            out[str(path.relative_to(root))] = hashlib.sha256(path.read_bytes()).hexdigest()
        elif path.is_dir():
            out[str(path.relative_to(root)) + "/"] = "dir"
    return out


def parse_config(text: str) -> dict[str, str]:
    vals: dict[str, str] = {}
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("# CONFIG_") and line.endswith(" is not set"):
            vals[line[2:-len(" is not set")]] = "n"
        elif line.startswith("CONFIG_") and "=" in line:
            key, value = line.split("=", 1)
            vals[key] = value
    return vals


def fdt(nodes: list[tuple[str, dict[str, bytes], list]]) -> bytes:
    """A minimal flattened device tree. nodes: [(name, props, children)]."""
    strings = b""
    offsets: dict[str, int] = {}
    struct_blk = b""

    def name_off(name: str) -> int:
        nonlocal strings
        if name not in offsets:
            offsets[name] = len(strings)
            strings += name.encode() + b"\0"
        return offsets[name]

    def pad(data: bytes) -> bytes:
        return data + b"\0" * ((4 - len(data) % 4) % 4)

    def emit(name: str, props: dict[str, bytes], children: list) -> bytes:
        blk = struct.pack(">I", 1) + pad(name.encode() + b"\0")
        for key, value in props.items():
            blk += struct.pack(">III", 3, len(value), name_off(key)) + pad(value)
        for child in children:
            blk += emit(*child)
        return blk + struct.pack(">I", 2)

    struct_blk = emit("", {}, nodes) + struct.pack(">I", 9)
    off_rsv = 40
    off_struct = off_rsv + 16
    off_strings = off_struct + len(struct_blk)
    total = off_strings + len(strings)
    header = struct.pack(">IIIIIIIIII", 0xD00DFEED, total, off_struct, off_strings, off_rsv,
                         17, 16, 0, len(strings), len(struct_blk))
    return header + b"\0" * 16 + struct_blk + strings


class TestMinKconfigTool(unittest.TestCase):
    def test_merge_last_fragment_wins(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "a.config").write_text("CONFIG_A=y\nCONFIG_B=y\n# CONFIG_C is not set\n# comment\n")
            (root / "b.config").write_text("# CONFIG_B is not set\nCONFIG_C=y\nCONFIG_D=\"x\"\n")
            proc = run([sys.executable, str(MIN_TOOL), "merge", "out.config", "a.config", "b.config"], root)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            lines = (root / "out.config").read_text().splitlines()
            self.assertEqual(sorted(lines), sorted(["CONFIG_A=y", "# CONFIG_B is not set", "CONFIG_C=y", 'CONFIG_D="x"']))
            self.assertEqual(len(lines), 4)

    def test_check_passes_and_notes_forced_symbols(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "want").write_text("CONFIG_A=y\nCONFIG_N=13\n# CONFIG_OFF is not set\n")
            (root / ".config").write_text("CONFIG_A=y\nCONFIG_N=13\nCONFIG_OFF=y\nCONFIG_OTHER=y\n")
            proc = run([sys.executable, str(MIN_TOOL), "check", "want", ".config"], root)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn("note: CONFIG_OFF asked off, selected y", proc.stdout)
            self.assertIn("sp16-min config OK: 3 asked, 3 =y", proc.stdout)

    def test_check_fails_on_lost_symbol_without_writing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "want").write_text("CONFIG_A=y\nCONFIG_LOST=y\nCONFIG_N=13\n")
            (root / ".config").write_text("CONFIG_A=y\n# CONFIG_LOST is not set\nCONFIG_N=11\n")
            before = snapshot(root)
            proc = run([sys.executable, str(MIN_TOOL), "check", "want", ".config"], root)
            self.assertEqual(proc.returncode, 1)
            self.assertIn("CONFIG_LOST: asked y, got n", proc.stderr)
            self.assertIn("CONFIG_N: asked 13, got 11", proc.stderr)
            self.assertEqual(snapshot(root), before)

    def test_bad_input_exit_2(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            before = snapshot(root)
            self.assertEqual(run([sys.executable, str(MIN_TOOL), "check", "missing", "missing2"], root).returncode, 2)
            self.assertEqual(run([sys.executable, str(MIN_TOOL), "bogus"], root).returncode, 2)
            self.assertEqual(snapshot(root), before)


class TestDtDriverCheck(unittest.TestCase):
    def make_tree(self, root: Path) -> None:
        drv = root / "ksrc" / "drivers" / "acme"
        drv.mkdir(parents=True)
        (drv / "foo.c").write_text('static const char *c = "acme,foo";\n')
        (drv / "bar.c").write_text('static const char *c = "acme,bar";\n')
        (drv / "Makefile").write_text("obj-$(CONFIG_ACME_FOO) += foo.o\nobj-$(CONFIG_ACME_BAR) += bar.o\n")
        dtb = fdt([
            ("soc", {}, [
                ("foo@0", {"compatible": b"acme,foo\0", "status": b"okay\0"}, []),
                ("bar@1", {"compatible": b"acme,bar\0", "status": b"disabled\0"}, []),
            ]),
        ])
        (root / "board.dtb").write_bytes(dtb)
        (root / "full.config").write_text("CONFIG_ACME_FOO=y\nCONFIG_ACME_BAR=y\n")
        (root / "keep.config").write_text("CONFIG_ACME_FOO=y\n")
        (root / "drop.config").write_text("# CONFIG_ACME_FOO is not set\nCONFIG_ACME_BAR=y\n")

    def dt(self, root: Path, *extra: str) -> subprocess.CompletedProcess[str]:
        return run([sys.executable, str(DT_TOOL), "--ksrc", "ksrc", "--dtb", "board.dtb", *extra], root)

    def test_disabled_node_ignored_and_kept_driver_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.make_tree(root)
            proc = self.dt(root, "--config", "full.config", "--config", "keep.config")
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn("# 1 nodes checked", proc.stdout)
            self.assertIn("# no node lost its driver", proc.stdout)

    def test_lost_driver_fails_without_writing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.make_tree(root)
            before = snapshot(root)
            proc = self.dt(root, "--config", "full.config", "--config", "drop.config")
            self.assertEqual(proc.returncode, 1)
            self.assertIn("/soc/foo@0 (acme,foo): built in config 0, not in 1", proc.stdout)
            self.assertEqual(snapshot(root), before)

    def test_allow_lost_and_also(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.make_tree(root)
            proc = self.dt(root, "--config", "full.config", "--config", "drop.config", "--allow-lost", "acme,foo")
            self.assertEqual(proc.returncode, 0, proc.stdout)
            self.assertIn("# dropped on purpose: /soc/foo@0 (acme,foo)", proc.stdout)
            # --also pulls in the disabled node; keep.config lacks its driver
            proc = self.dt(root, "--config", "full.config", "--config", "keep.config", "--also", "acme,bar")
            self.assertEqual(proc.returncode, 1)
            self.assertIn("/soc/bar@1 (acme,bar)", proc.stdout)

    def test_not_a_dtb_exit_2(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.make_tree(root)
            (root / "board.dtb").write_bytes(b"\0" * 64)
            self.assertEqual(self.dt(root, "--config", "full.config").returncode, 2)


class TestBuildShSwitch(unittest.TestCase):
    def test_unknown_value_rejected_before_any_write(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            work = root / "work"
            work.mkdir()
            env = dict(os.environ, SP16_KCONFIG="tiny", WORK_DIR=str(work))
            before = snapshot(root)
            proc = run(["sh", str(BUILD_SH)], root, env)
            self.assertEqual(proc.returncode, 1)
            self.assertIn("SP16_KCONFIG must be full or min, not: tiny", proc.stderr)
            self.assertEqual(snapshot(root), before)


def find_linux_src() -> Path | None:
    env_work = os.environ.get("SP16_WORK_DIR")
    candidates = []
    if env_work:
        candidates.append(Path(env_work) / "src" / "linux-6.12.120")
    candidates.append(REPO_ROOT / "work" / "src" / "linux-6.12.120")
    return next((p for p in candidates if (p / "scripts" / "kconfig" / "conf.c").is_file()), None)


class TestMinResolves(unittest.TestCase):
    def test_min_config_resolves_with_allnoconfig(self) -> None:
        linux = find_linux_src()
        cross = "arm-linux-gnueabihf-"
        if linux is None or shutil.which(cross + "gcc") is None or shutil.which("make") is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        assert linux is not None
        with tempfile.TemporaryDirectory(prefix="sp16_kconfig_min_") as tmp:
            build = Path(tmp)
            allconfig = build / ".sp16-min.allconfig"
            proc = run([sys.executable, str(MIN_TOOL), "merge", str(allconfig), str(MIN_FRAGMENT), str(SP16_FRAGMENT)], build)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            proc = run(["make", "-s", "-C", str(linux), f"O={build}", "ARCH=arm", f"CROSS_COMPILE={cross}",
                        f"KCONFIG_ALLCONFIG={allconfig}", "allnoconfig"], build)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            proc = run([sys.executable, str(MIN_TOOL), "check", str(allconfig), str(build / ".config")], build)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            cfg = parse_config((build / ".config").read_text(encoding="utf-8"))
            for sym in ("CONFIG_SND_SOC_IMX_SP16", "CONFIG_SND_SOC_FSL_SSI", "CONFIG_IMX_SDMA",
                        "CONFIG_SPI_IMX", "CONFIG_SPI_SPIDEV", "CONFIG_FEC", "CONFIG_DRM_ETNAVIV",
                        "CONFIG_DRM_IMX", "CONFIG_USB_CHIPIDEA", "CONFIG_USB_S1R72V27",
                        "CONFIG_IMX2_WDT", "CONFIG_KEXEC", "CONFIG_PSTORE_RAM", "CONFIG_IKCONFIG_PROC",
                        "CONFIG_IP_MULTICAST", "CONFIG_FIXED_PHY", "CONFIG_USB_CHIPIDEA_UDC", "CONFIG_USB_HUB_USB251XB"):
                self.assertEqual(cfg.get(sym), "y", sym)
            self.assertNotEqual(cfg.get("CONFIG_MODULES"), "y")


if __name__ == "__main__":
    unittest.main()
