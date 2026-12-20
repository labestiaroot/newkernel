"""Pioneer DJS-1000 EXPERIMENTAL skeleton (docs/DJS-1000.md, "Experimental build").

Executable and static checks only. The DJS-1000 build is opt-in and must not
change anything else:
- kernel/build.sh refuses SP16_BOARD=djs1000-experimental unless SP16_KCONFIG=min
  and SP16_DJS_EXPERIMENTAL=I_UNDERSTAND_THIS_IS_UNTESTED are both set, and it
  refuses an unknown board, before it writes anything;
- with the 6.12.120 source (SP16_WORK_DIR), cpp and dtc: the skeleton compiled
  as the build compiles it has no "pioneer,*" property, GPIO hog, pin setting,
  memory node or console, its own compatible, and the GPU/VPU/IPU nodes off;
- with the source and the ARM cross compiler: min + sp16 + the DJS fragment
  resolve with allnoconfig, the two SP-16-only drivers are off and the image is
  named -djs1000-experimental.
The launcher's refusal of BOOTMENU_UNIT=djs1000 (INV-NK-05) is executed in
test_wave2_loader.py and is not changed here.
"""
from __future__ import annotations

import os
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_config_min import MIN_FRAGMENT, MIN_TOOL, SP16_FRAGMENT, find_linux_src, parse_config, run, snapshot  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parent.parent
BUILD_SH = REPO_ROOT / "kernel" / "build.sh"
DJS_DTS = REPO_ROOT / "kernel" / "dts" / "imx6q-pioneer-djs1000-experimental.dts"
DJS_FRAGMENT = REPO_ROOT / "kernel" / "configs" / "djs1000-min-experimental.config"
PHRASE = "I_UNDERSTAND_THIS_IS_UNTESTED"


class TestDjsBuildOptIn(unittest.TestCase):
    def refused(self, extra: dict[str, str], message: str) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            work = root / "work"
            work.mkdir()
            env = {k: v for k, v in os.environ.items() if not k.startswith("SP16_")}
            env.update(extra, WORK_DIR=str(work))
            before = snapshot(root)
            proc = run(["sh", str(BUILD_SH)], root, env)
            self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
            self.assertIn(message, proc.stderr)
            self.assertEqual(snapshot(root), before)

    def test_refused_without_the_phrase(self) -> None:
        self.refused({"SP16_KCONFIG": "min", "SP16_BOARD": "djs1000-experimental"}, "untested, not bootable skeleton")

    def test_refused_with_a_wrong_phrase(self) -> None:
        self.refused({"SP16_KCONFIG": "min", "SP16_BOARD": "djs1000-experimental", "SP16_DJS_EXPERIMENTAL": "1"},
                     "untested, not bootable skeleton")

    def test_refused_without_min(self) -> None:
        self.refused({"SP16_BOARD": "djs1000-experimental", "SP16_DJS_EXPERIMENTAL": PHRASE}, "needs SP16_KCONFIG=min")

    def test_unknown_board_refused(self) -> None:
        self.refused({"SP16_BOARD": "djs1000"}, "SP16_BOARD must be sp16 or djs1000-experimental, not: djs1000")


class TestDjsSkeletonCompiled(unittest.TestCase):
    """The skeleton as the kernel build compiles it (cpp + dtc against the 6.12 headers)."""

    def test_compiled_tree_has_no_sp16_board_facts(self) -> None:
        linux = find_linux_src()
        if linux is None or shutil.which("dtc") is None or shutil.which("cpp") is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR), cpp or dtc not available")
        assert linux is not None
        imx_dts = linux / "arch" / "arm" / "boot" / "dts" / "nxp" / "imx"
        with tempfile.TemporaryDirectory(prefix="djs_dtb_") as tmp:
            pre, dtb = Path(tmp) / "djs.pre.dts", Path(tmp) / "djs.dtb"
            proc = run(["cpp", "-nostdinc", f"-I{linux / 'include'}", f"-I{imx_dts}", f"-I{DJS_DTS.parent}", "-undef",
                        "-x", "assembler-with-cpp", str(DJS_DTS), "-o", str(pre)], Path(tmp))
            self.assertEqual(proc.returncode, 0, proc.stderr)
            proc = run(["dtc", "-I", "dts", "-O", "dtb", "-q", "-o", str(dtb), str(pre)], Path(tmp))
            self.assertEqual(proc.returncode, 0, proc.stderr)
            proc = run(["dtc", "-I", "dtb", "-O", "dts", "-q", str(dtb)], Path(tmp))
            self.assertEqual(proc.returncode, 0, proc.stderr)
            tree = proc.stdout
        self.assertIn('compatible = "pioneer,djs1000-experimental\\0fsl,imx6q";', tree)
        self.assertNotIn("toraiz", tree)
        props = sorted(set(re.findall(r"\b(pioneer,[a-z0-9-]+)\s*[;=]", tree)))
        self.assertEqual(props, [], f"SP-16 board properties in the compiled DJS tree: {props}")
        for needle in ("gpio-hog", "pinctrl-0", "device_type = \"memory\"", "stdout-path", "regulator-name = \"vgen"):
            self.assertNotIn(needle, tree, needle)
        for node in ("gpu@130000", "gpu@134000", "gpu@2204000", "vpu@2040000", "ipu@2400000", "ipu@2800000"):
            m = re.search(re.escape(node) + r" \{(.*?)\n\t*\};", tree, flags=re.S)
            self.assertIsNotNone(m, node)
            assert m is not None
            body = m.group(1)
            self.assertIn('status = "disabled";', body, node)


class TestDjsMinResolves(unittest.TestCase):
    def test_djs_fragment_resolves_with_allnoconfig(self) -> None:
        linux = find_linux_src()
        cross = "arm-linux-gnueabihf-"
        if linux is None or shutil.which(cross + "gcc") is None or shutil.which("make") is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        assert linux is not None
        with tempfile.TemporaryDirectory(prefix="djs_kconfig_min_") as tmp:
            build = Path(tmp)
            allconfig = build / ".djs-min.allconfig"
            proc = run([sys.executable, str(MIN_TOOL), "merge", str(allconfig), str(MIN_FRAGMENT), str(SP16_FRAGMENT),
                        str(DJS_FRAGMENT)], build)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            proc = run(["make", "-s", "-C", str(linux), f"O={build}", "ARCH=arm", f"CROSS_COMPILE={cross}",
                        f"KCONFIG_ALLCONFIG={allconfig}", "allnoconfig"], build)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            proc = run([sys.executable, str(MIN_TOOL), "check", str(allconfig), str(build / ".config")], build)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            cfg = parse_config((build / ".config").read_text(encoding="utf-8"))
            self.assertEqual(cfg.get("CONFIG_LOCALVERSION"), '"-djs1000-experimental"')
            for sym in ("CONFIG_SND_SOC_IMX_SP16", "CONFIG_USB_S1R72V27"):
                self.assertNotEqual(cfg.get(sym), "y", sym)
            for sym in ("CONFIG_SOC_IMX6Q", "CONFIG_IMX2_WDT", "CONFIG_KEXEC", "CONFIG_PSTORE_RAM"):
                self.assertEqual(cfg.get(sym), "y", sym)


if __name__ == "__main__":
    unittest.main()
