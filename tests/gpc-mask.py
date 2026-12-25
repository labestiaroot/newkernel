#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in host check for a trusted Linux 6.12.120 arch/arm/mach-imx/gpc.c.

Run python3 tests/gpc-mask.py PATH/TO/gpc.c with a native C compiler. It
compiles the whole file, without its includes, against a model of the registers.
"""
import argparse
import hashlib
from pathlib import Path
import subprocess
import tempfile


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    args = parser.parse_args()
    lines = args.driver.read_text().splitlines()
    body = "\n".join("" if line.startswith("#include") else line for line in lines)
    failed = []
    with tempfile.TemporaryDirectory(prefix="gpc-mask-") as scratch:
        root = Path(scratch)
        (root / "gpc-under-test.h").write_text(f'#line 1 "gpc.c"\n{body}\n')
        subprocess.run(["cc", "-std=c11", "-O0", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-Wno-unused-const-variable", "-Wno-sign-compare", "-Wno-unused-parameter",
                        "-pthread", "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"],
                       cwd=root, check=True)
        for case in ("each", "no-read", "two-cores", "wakes", "suspend", "old-tree"):
            before = snapshot(root)
            result = subprocess.run(["./check", case], cwd=root, timeout=60)
            if snapshot(root) != before:
                raise RuntimeError(f"{case} modified the sandbox")
            print(f"{case}: {'FAIL' if result.returncode else 'PASS'}")
            if result.returncode:
                failed.append(case)
    if failed:
        raise SystemExit("failed: " + ", ".join(failed))


if __name__ == "__main__":
    main()
