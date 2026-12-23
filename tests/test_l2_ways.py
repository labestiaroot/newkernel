#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the L2 way limit from its patch on the host, with scripted task switches and registers."""
import hashlib
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PATCH = ROOT / "kernel/patches/0099-arm-l2c-keep-ordinary-tasks-out-of-some-ways.patch"


def new_file(patch, name):
    """The contents of a file that the patch creates."""
    body = patch.split(f"+++ b/{name}\n", 1)[1].split("\n--- ", 1)[0]
    return "".join(f"{line[1:]}\n" for line in body.splitlines() if line.startswith("+"))


def snapshot(root):
    return {p.name: hashlib.sha256(p.read_bytes()).digest() for p in root.iterdir()}


@unittest.skipUnless(shutil.which("cc"), "needs a host C compiler")
class TestL2Ways(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory(prefix="l2-ways-")
        cls.addClassCleanup(scratch.cleanup)
        root = Path(scratch.name)
        source = new_file(PATCH.read_text(), "arch/arm/mm/cache-l2x0-ways.c")
        (root / "driver.h").write_text(
            "".join(f"{line}\n" for line in source.splitlines() if not line.startswith("#include ")))
        cls.check = root / "check"
        subprocess.run(["cc", "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-I", root,
                        ROOT / "tests/l2-ways.c", "-o", cls.check], check=True)

    def run_case(self, name):
        before = snapshot(self.check.parent)
        subprocess.run([self.check, name], cwd=self.check.parent, check=True, timeout=5)
        self.assertEqual(before, snapshot(self.check.parent))

    def test_off_by_default_and_switchable(self):
        self.run_case("default")

    def test_only_ordinary_tasks_are_limited(self):
        self.run_case("tasks")

    def test_change_and_turn_off_at_run_time(self):
        self.run_case("change")

    def test_out_of_range_values(self):
        self.run_case("limits")

    def test_eight_way_cache(self):
        self.run_case("eight-ways")

    def test_controller_without_registers_per_cpu(self):
        self.run_case("one-register")

    def test_other_cache_controller(self):
        self.run_case("other-cache")


if __name__ == "__main__":
    unittest.main()
