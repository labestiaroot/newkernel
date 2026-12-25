"""PID 1 and the tools of the start image are one program with seven names.

build-initramfs.sh runs with the host's compiler. Each name must still start its own
program, and the archive must hold the program only once: it stays in memory.
"""
from __future__ import annotations

import gzip
import tempfile
import unittest
from pathlib import Path

import test_wave2_loader as wave2

POSIX = wave2.POSIX
ROOT = Path(__file__).resolve().parent.parent
NAMES = ["init", "bin/sp16-fb-postcode", "bin/sp16-ramoops-probe", "bin/sp16-rt-tune",
         "bin/sp16-splash", "bin/sp16-wdog", "usr/bin/sp16-dsf-probe"]


def archive_sizes(data: bytes) -> dict[str, int]:
    """Bytes of each regular file in a cpio archive (newc)."""
    sizes, at = {}, 0
    while True:
        mode, size, name_len = (int(data[at + i:at + i + 8], 16) for i in (14, 54, 94))
        name = data[at + 110:at + 110 + name_len - 1].decode()
        at = (at + 110 + name_len + 3) & ~3
        if name == "TRAILER!!!":
            return sizes
        if mode & 0o170000 == 0o100000:
            sizes[name.removeprefix("./")] = size
        at = (at + size + 3) & ~3


class TestStartProgram(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        compiler = work / "host-gcc"
        compiler.write_text('#!/bin/sh\nexec gcc "$@"\n')
        compiler.chmod(0o755)
        built = POSIX.run(["sh", POSIX.to_posix(ROOT / "initramfs" / "build-initramfs.sh")], env_vars={
            "WORK_DIR": POSIX.to_posix(work), "CROSS_COMPILE": POSIX.to_posix(work) + "/host-",
            "SP16_ARM_BUSYBOX": "", "SP16_ARM_DROPBEAR": "", "SP16_DROPBEAR_KEYS": "",
        })
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)
        cls.root = work / "initramfs" / "root"
        cls.archive = gzip.decompress((work / "initramfs" / "initramfs.cpio.gz").read_bytes())

    def test_each_name_starts_its_own_program(self) -> None:
        helps = set()
        for name in NAMES:
            path = POSIX.to_posix(self.root / name)
            proc = POSIX.run([path, "--help"])
            text = (proc.stdout + proc.stderr).replace(path, "PROGRAM")
            self.assertIn("usage", text.lower(), name)
            helps.add(text)
        self.assertEqual(len(helps), len(NAMES))

    def test_another_name_is_refused(self) -> None:
        (self.root / "other").hardlink_to(self.root / "init")
        proc = POSIX.run([POSIX.to_posix(self.root / "other")])
        self.assertEqual(proc.returncode, 127)
        self.assertIn("other", proc.stderr)

    def test_the_archive_holds_the_program_once(self) -> None:
        sizes = archive_sizes(self.archive)
        self.assertEqual(sum(sizes[name] for name in NAMES), (self.root / "init").stat().st_size)


if __name__ == "__main__":
    unittest.main()
