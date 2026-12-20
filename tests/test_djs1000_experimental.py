"""Pioneer DJS-1000 EXPERIMENTAL skeleton (docs/DJS-1000.md, "Experimental build").

Executable and static checks only. The DJS-1000 build is opt-in and must not
change anything else:
- kernel/build.sh refuses SP16_BOARD=djs1000-experimental unless SP16_KCONFIG=min
  and SP16_DJS_EXPERIMENTAL=I_UNDERSTAND_THIS_IS_UNTESTED are both set, and it
  refuses an unknown board, before it writes anything;
- the skeleton DTS carries no SP-16 board facts: no "pioneer,*" property, no
  GPIO hog, no memory node, no SP-16 compatible, no SP-16 include;
- the fragment only names itself and switches SP-16-only drivers off;
- the 6.12 launcher still accepts BOOTMENU_UNIT=sp16 only (INV-NK-05; the
  behaviour is exercised in test_wave2_loader.py);
- when SP16_WORK_DIR holds the 6.12.120 source and the ARM cross compiler is
  installed, min + sp16 + the DJS fragment resolve with allnoconfig.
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
LAUNCH = REPO_ROOT / "bootmenu-app" / "launch-kernel.sh"
PHRASE = "I_UNDERSTAND_THIS_IS_UNTESTED"


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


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


class TestDjsSkeletonDts(unittest.TestCase):
    def setUp(self) -> None:
        self.raw = DJS_DTS.read_text(encoding="utf-8")
        self.code = strip_comments(self.raw)

    def test_own_compatible_and_soc_include_only(self) -> None:
        self.assertIn('compatible = "pioneer,djs1000-experimental", "fsl,imx6q";', self.code)
        includes = re.findall(r'#include\s+[<"]([^>"]+)[>"]', self.code)
        self.assertEqual(includes, ["imx6q.dtsi"])
        self.assertNotIn("toraiz", self.code)

    def test_no_sp16_board_facts(self) -> None:
        props = set(re.findall(r"(pioneer,[a-z0-9-]+)\s*[;=]", self.code))
        self.assertEqual(props, set(), f"SP-16 board properties in the DJS skeleton: {props}")
        for needle in ("gpio-hog", "pinctrl-", "fsl,pins", "memory@", "device_type", "regulator-", "gpios"):
            self.assertNotIn(needle, self.code, needle)
        self.assertNotIn("stdout-path", self.code)

    def test_only_disables_soc_nodes(self) -> None:
        for label, body in re.findall(r"&(\w+)\s*\{([^}]*)\}", self.code):
            self.assertEqual(body.strip(), 'status = "disabled";', label)


class TestDjsFragment(unittest.TestCase):
    def test_names_itself_and_only_switches_off(self) -> None:
        vals = parse_config(DJS_FRAGMENT.read_text(encoding="utf-8"))
        self.assertEqual(vals.pop("CONFIG_LOCALVERSION"), '"-djs1000-experimental"')
        self.assertEqual(vals, {"CONFIG_SND_SOC_IMX_SP16": "n", "CONFIG_USB_S1R72V27": "n"})


class TestLauncherStillRefusesDjs(unittest.TestCase):
    def test_unit_case_accepts_sp16_only(self) -> None:
        text = LAUNCH.read_text(encoding="utf-8")
        self.assertIn("unsupported BOOTMENU_UNIT='${BOOTMENU_UNIT:-}' (expected 'sp16')", text)
        self.assertNotIn("djs", text.lower())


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
