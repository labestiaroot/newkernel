#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check PTP clock maintenance in a trusted Linux 6.12.120 fec_ptp.c.

Usage: python3 tests/fec-ptp.py [--arm] PATH/TO/fec_ptp.c
The host models workqueue events and the selected timer CPU, not timing.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Keep the actual driver bodies, with line numbers for compiler diagnostics.
    for entry in ("static void fec_time_keep(", "void fec_ptp_init(", "void fec_ptp_stop("):
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "fec_ptp.c"\n{source[start:end]}\n'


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
    with tempfile.TemporaryDirectory(prefix="fec-ptp-") as scratch:
        root = Path(scratch)
        (root / "fec-under-test.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("PTP test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
