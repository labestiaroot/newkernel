#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare PCM streams with and without position queries between periods.

Run python3 tests/pcm-position.py [--arm] PATH/TO/sound/core/pcm_lib.c on an
applied, trusted Linux 6.12.120 tree. The host simulates the device, not its
timing or concurrent interrupts.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path


def extract(path, start, stop):
    source = path.read_text()
    begin = source.index(start)
    end = source.index(stop, begin)
    line = source.count("\n", 0, begin) + 1
    return f'#line {line} "{path.name}"\n{source[begin:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    tree = args.source.resolve().parents[2]
    with tempfile.TemporaryDirectory(prefix="pcm-position-") as scratch:
        root = Path(scratch)
        (root / "reciprocal.h").write_text(
            extract(tree / "include/linux/reciprocal_div.h",
                    "struct reciprocal_value {", "struct reciprocal_value_adv {") +
            extract(tree / "lib/math/reciprocal_div.c",
                    "struct reciprocal_value reciprocal_value(", "EXPORT_SYMBOL(reciprocal_value)"))
        # Every function from the state check to the public position query.
        (root / "pcm-under-test.h").write_text(extract(
            args.source, "int snd_pcm_update_state(", "/**\n * snd_pcm_set_ops"))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-sign-compare",
                        "-Wno-unused-parameter", "-I", root, Path(__file__).resolve().with_suffix(".c"),
                        "-o", "check"], cwd=root, check=True)
        subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=60)


if __name__ == "__main__":
    main()
