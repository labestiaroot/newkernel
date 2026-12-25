#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check a trusted Linux 6.12.120 serial-generic.c with patches 0167 and 0168.

Usage: python3 tests/serial-midi.py [--arm] PATH/TO/serial-generic.c
The host plays ALSA and the serial port. At each step of the driver, the other side may act.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

PARTS = (
    ("#define SERIAL_MODE_INPUT_OPEN", "static void snd_serial_generic_parse_dt("),
    ("static void snd_serial_generic_substreams(", "static int snd_serial_generic_probe("),
)


def definitions(source):
    # Keep the actual kernel code, with line numbers for compiler diagnostics.
    for first, after in PARTS:
        start = source.index(first)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "serial-generic.c"\n{source[start:source.index(after)]}\n'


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
    with tempfile.TemporaryDirectory(prefix="serial-midi-") as scratch:
        root = Path(scratch)
        (root / "serial-under-test.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("Serial MIDI test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
