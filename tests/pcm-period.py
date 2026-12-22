#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise period accounting from an applied, trusted Linux 6.12.120 tree.

Run python3 tests/pcm-period.py [--arm] PATH/TO/sound/core/pcm_lib.c.
Add --baseline to exercise the original modulo path before the period patch.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def extract(path, start, stop, after=""):
    source = path.read_text()
    begin = source.index(start, source.index(after))
    end = source.index(stop, begin)
    line = source.count("\n", 0, begin) + 1
    return f'#line {line} "{path.name}"\n{source[begin:end]}\n'


def headers(pcm, root, baseline):
    tree = pcm.resolve().parents[2]
    # Use the actual multiplier preparation and division from this kernel.
    header = extract(tree / "include/linux/reciprocal_div.h",
                     "struct reciprocal_value {", "struct reciprocal_value_adv {")
    impl = extract(tree / "lib/math/reciprocal_div.c",
                   "struct reciprocal_value reciprocal_value(", "EXPORT_SYMBOL(reciprocal_value)")
    (root / "reciprocal.h").write_text(header + impl)
    # Retain both configured divisors and the full interrupt cursor update.
    (root / "configure.h").write_text(extract(
        pcm.with_name("pcm_native.c"), "runtime->period_size = params_period_size(",
        "runtime->info = params->info;"))
    (root / "rounding.h").write_text("" if baseline else extract(
        pcm, "static inline snd_pcm_uframes_t pcm_whole_periods(", "static int snd_pcm_update_hw_ptr0("))
    (root / "interrupt.h").write_text(extract(
        pcm, "if (in_interrupt) {", "runtime->hw_ptr_base = hw_base;", after="no_delta_check:"))


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect modulo rounding only")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-period-") as scratch:
        root = Path(scratch)
        headers(args.source, root, args.baseline)
        for bits in (32, 64):
            subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-Wno-sign-compare", f"-DBITS_PER_LONG={bits}", f"-DBASELINE={int(args.baseline)}",
                            "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"],
                           cwd=root, check=True)
            before = snapshot(root)
            try:
                subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=15)
            finally:
                if snapshot(root) != before:
                    raise SystemExit("PCM period test modified the sandbox")


if __name__ == "__main__":
    main()
