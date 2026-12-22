#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check power-down in a trusted Linux 6.12.120 drivers/pmdomain/imx/gpc.c with patch 0019.

Usage: python3 tests/pu-shutdown.py [--arm] [--check-late] PATH/TO/gpc.c
Only host-side models of registers, time and supply operations are used.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Compile complete kernel definitions without changing their bodies.
    for entry in ("struct imx_pm_domain_stats {", "static int imx6_pm_domain_power_off("):
        start = source.index(entry)
        end = source.index("\n", source.index("\n}", start) + 2)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "gpc.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--check-late", action="store_true", help="check held supply votes and disable errors")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pu-shutdown-") as scratch:
        root = Path(scratch)
        (root / "power-off.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DCHECK_LATE={int(args.check_late)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("PU shutdown test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
