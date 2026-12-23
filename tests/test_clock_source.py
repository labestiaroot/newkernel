"""Time source of the SP-16 kernel: the Cortex-A9 global timer, not the GPT.

The checks run real tools on the patched 6.12.120 source that kernel/build.sh
leaves in SP16_WORK_DIR, and skip without it:
- the kernel's own Kconfig resolves defconfig + sp16.config, alone and with the
  options under which the counter would stop or change rate;
- cpp + dtc compile the board tree, and fdtget reads the result back;
- the C compiler builds the driver's start code against a model of the counter.
"""
from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from test_config_dynticks import CONFIG_PATH, find_linux_src, parse_config

REPO_ROOT = Path(__file__).resolve().parent.parent
DTS_PATH = REPO_ROOT / "kernel" / "dts" / "imx6q-toraiz-sp16.dts"
CROSS = "arm-linux-gnueabihf-"


def run(argv: list[str], cwd: Path) -> str:
    proc = subprocess.run(argv, cwd=cwd, capture_output=True, text=True, check=False, timeout=600)
    if proc.returncode != 0:
        raise AssertionError(f"{' '.join(argv)} failed:\n{proc.stdout}{proc.stderr}")
    return proc.stdout


class TestClockSourceConfig(unittest.TestCase):
    def resolve(self, extra: str) -> dict[str, str | None]:
        linux = find_linux_src()
        if linux is None or shutil.which(CROSS + "gcc") is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        assert linux is not None
        with tempfile.TemporaryDirectory(prefix="sp16_clock_") as tmp:
            build = Path(tmp)
            fragment = build / "extra.config"
            fragment.write_text(extra, encoding="utf-8")
            make = ["make", "-s", "-C", str(linux), f"O={build}", "ARCH=arm", f"CROSS_COMPILE={CROSS}"]
            run(make + ["imx_v6_v7_defconfig"], build)
            run([str(linux / "scripts" / "kconfig" / "merge_config.sh"), "-m", "-O", str(build),
                 str(build / ".config"), str(CONFIG_PATH), str(fragment)], build)
            run(make + ["olddefconfig"], build)
            return parse_config((build / ".config").read_text(encoding="utf-8"))

    def test_board_config_reads_the_global_timer(self) -> None:
        cfg = self.resolve("")
        self.assertEqual(cfg.get("CONFIG_ARM_GLOBAL_TIMER"), "y")
        self.assertEqual(cfg.get("CONFIG_CLKSRC_ARM_GLOBAL_TIMER_SCHED_CLOCK"), "y")
        self.assertEqual(cfg.get("CONFIG_ARM_GT_INITIAL_PRESCALER_VAL"), "1")
        # The clock events stay on the local timers.
        self.assertEqual(cfg.get("CONFIG_HAVE_ARM_TWD"), "y")

    def test_cpuidle_takes_the_counter_away(self) -> None:
        cfg = self.resolve("CONFIG_CPU_IDLE=y\n")
        self.assertEqual(cfg.get("CONFIG_CPU_IDLE"), "y")
        self.assertIsNone(cfg.get("CONFIG_ARM_GLOBAL_TIMER"))

    def test_cpufreq_takes_the_counter_away(self) -> None:
        cfg = self.resolve("CONFIG_CPU_FREQ=y\nCONFIG_ARM_IMX6Q_CPUFREQ=y\n")
        self.assertEqual(cfg.get("CONFIG_ARM_IMX6Q_CPUFREQ"), "y")
        self.assertIsNone(cfg.get("CONFIG_ARM_GLOBAL_TIMER"))


class TestClockSourceTree(unittest.TestCase):
    def test_compiled_tree_describes_the_counter(self) -> None:
        linux = find_linux_src()
        if linux is None or any(shutil.which(t) is None for t in ("cpp", "dtc", "fdtget")):
            self.skipTest("kernel headers (SP16_WORK_DIR), cpp or dtc not available")
        assert linux is not None
        imx = linux / "arch" / "arm" / "boot" / "dts" / "nxp" / "imx"
        with tempfile.TemporaryDirectory(prefix="sp16_clock_") as tmp:
            box = Path(tmp)
            run(["cpp", "-nostdinc", f"-I{linux / 'include'}", f"-I{imx}", "-undef", "-x",
                 "assembler-with-cpp", str(DTS_PATH), "-o", "sp16.dts"], box)
            run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", "sp16.dtb", "sp16.dts"], box)

            def cells(node: str, prop: str) -> list[int]:
                return [int(v) for v in run(["fdtget", "-t", "u", "sp16.dtb", node, prop], box).split()]

            gt, twd = "/soc/timer@a00200", "/soc/timer@a00600"
            compatible = run(["fdtget", "sp16.dtb", gt, "compatible"], box).split()
            self.assertEqual(compatible, ["arm,cortex-a9-global-timer"])
            self.assertEqual(cells(gt, "reg"), [0x00A00200, 0x20])
            # PPI 11, wired to all four cores, rising edge.
            self.assertEqual(cells(gt, "interrupts"), [1, 11, 0xF01])
            # Same clock as the local timers: both count at the peripheral clock.
            self.assertEqual(cells(gt, "clocks"), cells(twd, "clocks"))
            self.assertEqual(cells(gt, "interrupt-parent"), cells(twd, "interrupt-parent"))


def cut(source: str, start: str, end: str) -> str:
    """One definition of the driver, unchanged, with its line numbers."""
    at = source.index(start)
    return f'#line {source.count(chr(10), 0, at) + 1}\n{source[at:source.index(end, at) + len(end)]}\n'


class TestClockSourceFallback(unittest.TestCase):
    def test_the_other_timer_stays_when_the_counter_cannot_be_used(self) -> None:
        linux = find_linux_src()
        if linux is None or shutil.which("cc") is None:
            self.skipTest("patched 6.12.120 source (SP16_WORK_DIR) or a C compiler not available")
        assert linux is not None
        driver = (linux / "drivers" / "clocksource" / "arm_global_timer.c").read_text(encoding="utf-8")
        kstrtox = (linux / "lib" / "kstrtox.c").read_text(encoding="utf-8")
        with tempfile.TemporaryDirectory(prefix="sp16_clock_") as tmp:
            box = Path(tmp)
            (box / "clock-under-test.h").write_text(
                cut(driver, "#define GT_COUNTER0", "GENMASK(15, 8)\n")
                + cut(kstrtox, "int kstrtobool(const char *s, bool *res)", "\n}\n")
                + cut(driver, "static bool gt_wanted", 'early_param("arm_global_timer", gt_param);\n')
                + "".join(cut(driver, f"static int __init {name}(", "\n}\n") for name in
                          ("gt_start_counter", "gt_clocksource_init", "global_timer_of_register")),
                encoding="utf-8")
            run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-macros", f"-I{box}",
                 str(REPO_ROOT / "tests" / "clock-fallback.c"), "-o", "check"], box)
            run(["./check"], box)


if __name__ == "__main__":
    unittest.main()
