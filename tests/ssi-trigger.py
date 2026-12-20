#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run the DMA triggers from a trusted, patched Linux 6.12.120 fsl_ssi.c.

Usage: python3 tests/ssi-trigger.py [--arm] [--baseline] [--fast-prefill] PATH/TO/fsl_ssi.c
Add --fast-prefill to exercise the mapped FIFO status path as well as regmap.
Simulated register accesses test sequencing and rollback, not hardware timing.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def section(source, start, stop=None):
    # Preserve whole definitions and their original diagnostic locations.
    first = source.index(start)
    last = source.index(stop, first) if stop else source.index("\n}", first) + 2
    line = source.count("\n", 0, first) + 1
    return f'#line {line} "fsl_ssi.c"\n{source[first:last]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--header", type=Path, help="override the adjacent fsl_ssi.h")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect one empty online update before 0066")
    parser.add_argument("--fast-prefill", action="store_true", help="also test a mapped prefill base")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    source = args.driver.read_text()
    with tempfile.TemporaryDirectory(prefix="ssi-trigger-") as scratch:
        root = Path(scratch)
        (root / "fsl_ssi.h").write_bytes((args.header or args.driver.with_suffix(".h")).read_bytes())
        (root / "ssi-values.h").write_text(
            section(source, "#define RX ", "static bool require_tx_prefill;") +
            section(source, "#define FSLSSI_SIER_DBG_RX_FLAGS", "static bool fsl_ssi_readable_reg("))
        (root / "ssi-trigger.h").write_text(
            section(source, "static int fsl_ssi_wait_tx(", "static void fsl_ssi_tx_ac97_saccst_setup(") +
            section(source, "static void fsl_ssi_setup_regvals(") +
            section(source, "static int fsl_ssi_trigger("))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", f"-DBASELINE={int(args.baseline)}",
                        f"-DFAST_PREFILL={int(args.fast_prefill)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("SSI test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
