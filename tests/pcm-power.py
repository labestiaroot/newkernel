#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the power check of PCM ioctls in a trusted, patched Linux 6.12.120 tree.

Run python3 tests/pcm-power.py [--arm] [--baseline] PATH/TO/linux-6.12.120.
Use --baseline only to show the reference traffic of the original function.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path


def definition(path, declaration):
    # Kernel definitions end with a brace at column zero. Keep the bodies intact.
    source = path.read_text()
    start = source.index(declaration)
    end = source.index("\n}", start) + 2
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "{path.name}"\n{source[start:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect a reference for a powered card")
    args = parser.parse_args()
    header = args.linux / "include/sound/core.h"
    core = args.linux / "sound/core/init.c"
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-power-") as scratch:
        root = Path(scratch)
        (root / "power-under-test.h").write_text("".join((
            definition(header, "static inline unsigned int snd_power_get_state("),
            definition(header, "static inline void snd_power_ref("),
            definition(header, "static inline void snd_power_unref("),
            definition(core, "int snd_power_ref_and_wait("),
            definition(core, "int snd_power_wait("),
        )))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=5)


if __name__ == "__main__":
    main()
