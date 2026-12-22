#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise audio timestamps from a trusted Linux 6.12.120 sound/core/pcm_lib.c.

Run python3 tests/pcm-clock.py [--arm] [--baseline] PATH/TO/pcm_lib.c.
Use --baseline only to reproduce the original overflow and delay underflow.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Keep the whole function and any conversion helper before it unchanged.
    update = source.index("static void update_audio_tstamp(")
    helper = source.find("static void pcm_frames_to_tstamp(", 0, update)
    start = update if helper < 0 else helper
    end = source.index("\n}", update) + 2
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "pcm_lib.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect the original wrap and underflow")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-clock-") as scratch:
        root = Path(scratch)
        (root / "pcm-under-test.h").write_text(definitions(args.source.read_text()))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=15)
        finally:
            if snapshot(root) != before:
                raise SystemExit("PCM timestamp test modified the sandbox")


if __name__ == "__main__":
    main()
