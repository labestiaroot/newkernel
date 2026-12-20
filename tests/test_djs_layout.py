"""Exercise the offline DJS-1000 memory check with synthetic bootmenu captures."""

import hashlib
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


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


class TestDjsLayout(unittest.TestCase):
    def check_layout(self, fits: bool, report: str = REPORT, **sizes: int) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            capture = root / "memory.txt"
            capture.write_bytes(report.encode("ascii"))
            args = [sys.executable, "-B", str(CHECK), str(capture)]
            dimensions = {"image": 8 * MIB, "dtb": 64 * 1024, "kernel": 20 * MIB, **sizes}
            for key, size in dimensions.items():
                args.extend([f"--{key}-bytes", str(size)])
            before = snapshot(root)
            proc = subprocess.run(args, cwd=root, text=True, capture_output=True, check=False)
            self.assertEqual(snapshot(root), before)
            self.assertNotIn("Traceback", proc.stderr)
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
