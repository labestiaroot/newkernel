#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the status ioctls in a trusted Linux 6.12.120 sound/core/pcm_native.c.

Run python3 tests/pcm-status-stop.py [--arm] [--baseline] PATH/TO/pcm_native.c.
Use --baseline only to reproduce stale state and trigger timestamps on stop.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Preserve complete kernel definitions and the original diagnostic lines.
    for declaration in (
        "static inline snd_pcm_uframes_t\nsnd_pcm_calc_delay(",
        "int snd_pcm_status64(",
        "static int snd_pcm_status_user64(",
        "static int snd_pcm_status_user32(",
    ):
        start = source.index(declaration)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "pcm_native.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect stale stop information")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-status-stop-") as scratch:
        root = Path(scratch)
        (root / "status-under-test.h").write_text("".join(definitions(args.source.read_text())))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=5)
        finally:
            if snapshot(root) != before:
                raise SystemExit("PCM status test modified the sandbox")


if __name__ == "__main__":
    main()
