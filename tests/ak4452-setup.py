#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise setup from a trusted Linux 6.12.120 sound/soc/codecs/ak4458.c.

Run python3 tests/ak4452-setup.py [--baseline] [--arm] PATH/TO/ak4458.c.
The register header defaults to ak4458.h beside the supplied driver.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    for line in source.splitlines():
        if line.startswith(("#define AK4458_", "#define AK4452_")) and "_MASK" in line:
            yield line + "\n"
    for entry in ("static int ak4458_get_tdm_mode(", "static int ak4458_rstn_control(",
                  "static int ak4458_hw_params(", "static int ak4458_set_dai_fmt("):
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "ak4458.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--header", type=Path, help="override the adjacent ak4458.h")
    parser.add_argument("--baseline", action="store_true", help="expect split updates and ignored errors")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="ak4452-") as scratch:
        root = Path(scratch)
        (root / "linux").mkdir()
        (root / "linux/regmap.h").touch()
        header = args.header or args.driver.with_name("ak4458.h")
        (root / "ak4458.h").write_bytes(header.read_bytes())
        (root / "setup.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            result = subprocess.run([*runner, "./check"], cwd=root, timeout=10)
        finally:
            if snapshot(root) != before:
                raise SystemExit("Codec setup modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
