#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the serial MIDI driver of a trusted Linux 6.12.120 tree with patches 0167 and 0168.

Usage: python3 tests/serial-midi.py [--arm] PATH/TO/linux-6.12.120
The driver and the serial port's receive function run unchanged. The host plays ALSA and
the UART. At each step of the driver, the other side may act.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

PORT = "drivers/tty/serdev/serdev-ttyport.c"
PORT_PARTS = (("#define SERPORT_ACTIVE", "static void ttyport_write_wakeup("),)
DRIVER = "sound/drivers/serial-generic.c"
DRIVER_PARTS = (
    ("#define SERIAL_MODE_INPUT_OPEN", "static void snd_serial_generic_parse_dt("),
    ("static void snd_serial_generic_substreams(", "static int snd_serial_generic_probe("),
)


def definitions(tree, name, parts):
    source = (tree / name).read_text()
    # Keep the actual kernel code, with line numbers for compiler diagnostics.
    for first, after in parts:
        start = source.index(first)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "{Path(name).name}"\n{source[start:source.index(after)]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="serial-midi-") as scratch:
        root = Path(scratch)
        (root / "serial-under-test.h").write_text("".join(definitions(args.linux, DRIVER, DRIVER_PARTS)))
        (root / "ttyport-under-test.h").write_text("".join(definitions(args.linux, PORT, PORT_PARTS)))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("Serial MIDI test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
