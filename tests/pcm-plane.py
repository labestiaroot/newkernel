#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise PCM transfers from a trusted Linux 6.12.120 sound/core/pcm_lib.c.

Run python3 tests/pcm-plane.py [--arm] PATH/TO/pcm_lib.c.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Keep both typedefs, the DMA helpers, do_transfer and both copy paths intact.
    start = source.index("typedef int (*pcm_transfer_f)(")
    end = source.index("\n}", source.index("static int noninterleaved_copy(", start)) + 2
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "pcm_lib.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-plane-") as scratch:
        root = Path(scratch)
        (root / "pcm-under-test.h").write_text(definitions(args.source.read_text()))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=15)
        finally:
            if snapshot(root) != before:
                raise SystemExit("PCM transfer test modified the sandbox")


if __name__ == "__main__":
    main()
