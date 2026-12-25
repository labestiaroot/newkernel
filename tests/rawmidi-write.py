#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check how a trusted Linux 6.12.120 rawmidi.c takes MIDI data from a program.

Usage: python3 tests/rawmidi-write.py [--arm] PATH/TO/rawmidi.c
Whenever the lock is free, the host plays a driver that sends what the buffer holds,
or another thread that writes. The file passes with patch 0166 and fails without it.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

ENTRIES = (
    "static inline bool __snd_rawmidi_ready(", "static int __snd_rawmidi_transmit_peek(",
    "static int __snd_rawmidi_transmit_ack(", "static long snd_rawmidi_kernel_write1(",
    "static long snd_rawmidi_user_write1(",
)


# Without the patch, one function copies for the kernel and for programs.
ORIGINAL = "#define snd_rawmidi_user_write1(s, buf, n) snd_rawmidi_kernel_write1(s, buf, NULL, n)\n"


def definitions(source):
    # Keep the actual kernel bodies, with line numbers for compiler diagnostics.
    for entry in ENTRIES:
        if entry == ENTRIES[-1] and entry not in source:
            yield ORIGINAL
            continue
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "rawmidi.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="rawmidi-write-") as scratch:
        root = Path(scratch)
        (root / "rawmidi-under-test.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("MIDI write test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
