#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in host check for a trusted Linux 6.12.120 drivers/thermal/imx_thermal.c.

Run python3 tests/imx-thermal.py PATH/TO/imx_thermal.c with a native C compiler.
Only the two temperature callbacks run, with simulated sensor and PM operations.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile


def callbacks(source):
    # Kernel style places the closing brace of a function at column zero.
    # Compile the entire definitions unchanged, retaining diagnostic line numbers.
    for name in ("imx_get_temp", "imx_set_trip_temp"):
        start = source.index(f"static int {name}(")
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "imx_thermal.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    args = parser.parse_args()
    failed = []
    with tempfile.TemporaryDirectory(prefix="imx-thermal-") as scratch:
        root = Path(scratch)
        (root / "callbacks.h").write_text("".join(callbacks(args.driver.read_text())))
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"],
                       cwd=root, check=True)
        for case in ("unfinished", "read-error", "invalid-trip", "resume-error", "thresholds"):
            before = snapshot(root)
            result = subprocess.run(["./check", case], cwd=root, timeout=5)
            if snapshot(root) != before:
                raise RuntimeError(f"{case} modified the sandbox")
            if result.returncode:
                failed.append(case)
    if failed:
        raise SystemExit("Failed thermal cases: " + ", ".join(failed))
    print("Thermal callbacks passed all five host cases")


if __name__ == "__main__":
    main()
