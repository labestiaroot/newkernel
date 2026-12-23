"""The board kernel is compiled in Thumb-2, and nothing else in the config depends on ARM code.

Executable check, as in test_config_dynticks: the fragment is resolved with the
kernel's own Kconfig when the 6.12.120 source and the ARM compiler are there.
"""
from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from test_config_dynticks import resolve_kconfig  # noqa: E402


class TestThumb2Kernel(unittest.TestCase):
    def test_resolved_kconfig_when_source_present(self) -> None:
        cfg = resolve_kconfig()
        if cfg is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        assert cfg is not None
        self.assertEqual(cfg.get("CONFIG_THUMB2_KERNEL"), "y")
        # both kinds of program still run
        self.assertEqual(cfg.get("CONFIG_ARM_THUMB"), "y")
        self.assertEqual(cfg.get("CONFIG_AEABI"), "y")
        # Thumb-2 has no frame pointer unwinder
        self.assertEqual(cfg.get("CONFIG_ARM_UNWIND"), "y")
        # Kconfig drops these without a word if ARM code is required
        for key in ("CONFIG_SMP", "CONFIG_KEXEC", "CONFIG_JUMP_LABEL", "CONFIG_VFP", "CONFIG_NEON", "CONFIG_KUSER_HELPERS"):
            self.assertEqual(cfg.get(key), "y", key)


if __name__ == "__main__":
    unittest.main()
