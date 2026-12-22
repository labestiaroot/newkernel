#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise PU probe in a trusted Linux 6.12.120 drivers/pmdomain/imx/gpc.c.

Usage: python3 tests/pu-probe.py [--baseline | --check-late] [--arm] [--diagnose-late] PATH/TO/gpc.c
Use --diagnose-late for observations. --check-late verifies both power request
bits are clear before retry, blocks retries after ambiguous supply errors, and
checks debugfs ownership through removal and rebind.
Only host-side models of the DT, clocks, regulator and PM core are used.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source, check_late):
    optional = "static void imx_pgc_put_supply("
    shutdown = ("static int imx6_pm_domain_power_off(",) if check_late else ()
    for entry in ("#define GPC_CLK_MAX", "struct imx_pm_domain_stats {",
                  "struct imx_pm_domain {", *shutdown, "static int imx6_pm_domain_power_on(",
                  "static int imx_pgc_get_clocks(", "static void imx_pgc_put_clocks(",
                  optional, "static int imx_pgc_parse_dt(", "static int imx_pgc_power_domain_probe(",
                  "static void imx_pgc_power_domain_remove("):
        if entry == optional and entry not in source:
            continue
        start = source.index(entry)
        last = start if entry.startswith("#") else source.index("\n}", start) + 2
        end = source.index("\n", last)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "gpc.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--baseline", action="store_true", help="expect the original probe failures")
    mode.add_argument("--check-late", action="store_true",
                      help="check retries, pending requests and debugfs release")
    parser.add_argument("--diagnose-late", action="store_true", help="report failures after resource lookup")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pu-probe-") as scratch:
        root = Path(scratch)
        (root / "probe.h").write_text("".join(definitions(args.driver.read_text(), args.check_late)))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", f"-DCHECK_LATE={int(args.check_late)}",
                        "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        flags = ["--diagnose-late"] if args.diagnose_late else []
        result = subprocess.run([*runner, "./check", *flags], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("PU probe test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
