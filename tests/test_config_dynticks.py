"""No full dynticks (PR #31): NO_HZ_IDLE instead of NO_HZ_FULL.

Executable check: when SP16_WORK_DIR holds the 6.12.120 source and the ARM
cross compiler is installed, imx_v6_v7_defconfig + kernel/configs/sp16.config
are resolved with the kernel's own Kconfig (defconfig, merge_config.sh -m,
olddefconfig, as kernel/build.sh does) in a temporary build directory, and the
resulting .config is checked - so a symbol that Kconfig would re-select or drop
is caught, not just the fragment's text.
"""
from __future__ import annotations

import contextlib
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
CONFIG_PATH = REPO_ROOT / "kernel" / "configs" / "sp16.config"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    tmp = Path(tempfile.mkdtemp(prefix="sp16_kconfig_"))
    try:
        yield tmp
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def parse_config(text: str) -> dict[str, str | None]:
    """KEY -> value, or None for '# KEY is not set'. Later lines win (as merge_config)."""
    out: dict[str, str | None] = {}
    for raw in text.splitlines():
        line = raw.strip()
        m = re.match(r"#\s*(CONFIG_[A-Za-z0-9_]+)\s+is not set", line)
        if m:
            out[m.group(1)] = None
        elif line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def find_linux_src() -> Path | None:
    env_work = os.environ.get("SP16_WORK_DIR")
    candidates = []
    if env_work:
        candidates.append(Path(env_work) / "src" / "linux-6.12.120")
    candidates.append(REPO_ROOT / "work" / "src" / "linux-6.12.120")
    return next((p for p in candidates if (p / "scripts" / "kconfig" / "merge_config.sh").is_file()), None)


def resolve_kconfig() -> dict[str, str | None] | None:
    """Resolve imx_v6_v7_defconfig + sp16.config exactly as kernel/build.sh does
    (defconfig, merge_config.sh -m, olddefconfig) in a throw-away O= directory.
    Returns the final .config, or None when the 6.12 source or the ARM
    cross compiler is not available."""
    linux = find_linux_src()
    cross = "arm-linux-gnueabihf-"
    if linux is None or shutil.which(cross + "gcc") is None or shutil.which("make") is None:
        return None
    with robust_tempdir() as build:
        base = ["make", "-s", "-C", str(linux), f"O={build}", "ARCH=arm", f"CROSS_COMPILE={cross}"]
        steps = [
            base + ["imx_v6_v7_defconfig"],
            [str(linux / "scripts" / "kconfig" / "merge_config.sh"), "-m", "-O", str(build),
             str(build / ".config"), str(CONFIG_PATH)],
            base + ["olddefconfig"],
        ]
        for argv in steps:
            proc = subprocess.run(argv, cwd=str(build), capture_output=True, text=True, check=False, timeout=600)
            if proc.returncode != 0:
                raise AssertionError(f"{' '.join(argv)} failed:\n{proc.stdout}{proc.stderr}")
        return parse_config((build / ".config").read_text(encoding="utf-8"))


import unittest  # noqa: E402


class TestNoFullDynticks(unittest.TestCase):
    def test_fragment_idle_dynticks_only(self) -> None:
        frag = parse_config(CONFIG_PATH.read_text(encoding="utf-8"))
        self.assertIn("CONFIG_NO_HZ_FULL", frag)
        self.assertIsNone(frag["CONFIG_NO_HZ_FULL"])
        self.assertEqual(frag.get("CONFIG_NO_HZ_IDLE"), "y")
        self.assertIsNone(frag.get("CONFIG_RCU_NOCB_CPU", "missing"))
        self.assertEqual(frag.get("CONFIG_PREEMPT"), "y")

    def test_resolved_kconfig_when_source_present(self) -> None:
        cfg = resolve_kconfig()
        if cfg is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        assert cfg is not None
        self.assertEqual(cfg.get("CONFIG_NO_HZ_IDLE"), "y")
        self.assertIsNone(cfg.get("CONFIG_NO_HZ_FULL"))
        # no context tracking on the syscall path (what NO_HZ_FULL pulled in)
        self.assertIsNone(cfg.get("CONFIG_CONTEXT_TRACKING_USER"))
        self.assertIsNone(cfg.get("CONFIG_RCU_NOCB_CPU"))
        self.assertEqual(cfg.get("CONFIG_PREEMPT"), "y")
        # patch 0108: compaction does not move locked pages
        self.assertEqual(cfg.get("CONFIG_COMPACT_UNEVICTABLE_DEFAULT"), "0")
        self.assertEqual(cfg.get("CONFIG_HIGH_RES_TIMERS"), "y")
        # pressure accounting works in every context switch: built in, off until psi=1
        self.assertEqual(cfg.get("CONFIG_PSI"), "y")
        self.assertEqual(cfg.get("CONFIG_PSI_DEFAULT_DISABLED"), "y")
        # the kernel scans blocks of this size with interrupts off (2^10 pages = 4 MB)
        self.assertEqual(cfg.get("CONFIG_ARCH_FORCE_MAX_ORDER"), "10")
        # the page allocator keeps interrupts off for one batch: never scale it up
        self.assertEqual(cfg.get("CONFIG_PCP_BATCH_SCALE_MAX"), "0")
        # one free must not give back a CPU's whole stock of slab pages
        self.assertIsNone(cfg.get("CONFIG_SLUB_CPU_PARTIAL"))
        # kernel messages go to dmesg and pstore only, unless a console is named
        self.assertEqual(cfg.get("CONFIG_NULL_TTY_DEFAULT_CONSOLE"), "y")
        # No module is shipped, so module support is off. Kconfig then builds in what the
        # board default asks for as a module, unless the fragment switches it off.
        self.assertIsNone(cfg.get("CONFIG_MODULES"))
        linux = find_linux_src()
        assert linux is not None
        default = parse_config((linux / "arch/arm/configs/imx_v6_v7_defconfig").read_text(encoding="utf-8"))
        frag = parse_config(CONFIG_PATH.read_text(encoding="utf-8"))
        self.assertEqual([k for k, v in default.items()
                          if v == "m" and cfg.get(k) == "y" and frag.get(k) != "y"], [])
        # Kconfig drops a line without a word when another option wants it otherwise. Then a
        # part that is switched off here is back in memory.
        self.assertEqual([k for k, v in frag.items() if cfg.get(k) != v], [])


if __name__ == "__main__":
    unittest.main()
