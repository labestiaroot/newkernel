#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check shared SDMA register updates in a trusted Linux 6.12.120 drivers/dma/imx-sdma.c.

Usage: python3 tests/sdma-routing.py [--arm] PATH/TO/imx-sdma.c
The host injects a second channel's update between a register read and write.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Compile whole kernel definitions unchanged, retaining diagnostic lines.
    for entry in ("static int sdma_config_ownership(", "static void sdma_event_enable(",
                  "static void sdma_event_disable("):
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "imx-sdma.c"\n{source[start:end]}\n'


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
    with tempfile.TemporaryDirectory(prefix="sdma-routing-") as scratch:
        root = Path(scratch)
        (root / "routing.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("SDMA test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
