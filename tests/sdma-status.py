#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run sdma_tx_status from a trusted Linux 6.12.120 drivers/dma/imx-sdma.c.

Usage: python3 tests/sdma-status.py [--arm] PATH/TO/imx-sdma.c
The host models DMAengine and injects completion at lock acquisition.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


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
    # Extract the whole kernel definition unchanged, preserving diagnostic lines.
    source = args.driver.read_text()
    start = source.index("static enum dma_status sdma_tx_status(")
    end = source.index("\n}", start) + 2
    line = source.count("\n", 0, start) + 1
    with tempfile.TemporaryDirectory(prefix="sdma-status-") as scratch:
        root = Path(scratch)
        (root / "sdma-under-test.h").write_text(f'#line {line} "imx-sdma.c"\n{source[start:end]}\n')
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("SDMA test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
