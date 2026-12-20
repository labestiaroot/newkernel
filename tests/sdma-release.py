#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise SDMA channel release in a trusted Linux 6.12.120 drivers/dma/imx-sdma.c.

Run python3 tests/sdma-release.py [--baseline] [--arm] PATH/TO/imx-sdma.c.
Use --baseline to reproduce stale priorities and teardown of unused channels.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    for entry in ("static void sdma_event_disable(", "static int sdma_set_channel_priority(",
                  "static int sdma_alloc_chan_resources(", "static void sdma_free_chan_resources(",
                  "static void sdma_remove("):
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "imx-sdma.c"\n{source[start:end]}\n'


def limits(source):
    for name in ("SDMA_CHNPRI_0", "MAX_DMA_CHANNELS", "MXC_SDMA_MIN_PRIORITY", "MXC_SDMA_MAX_PRIORITY"):
        start = source.index("#define " + name)
        yield source[start:source.index("\n", start)] + "\n"


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--baseline", action="store_true", help="expect the old release failures")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    source = args.driver.read_text()
    with tempfile.TemporaryDirectory(prefix="sdma-release-") as scratch:
        root = Path(scratch)
        (root / "sdma-limits.h").write_text("".join(limits(source)))
        (root / "release.h").write_text("".join(definitions(source)))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            result = subprocess.run([*runner, "./check"], cwd=root, timeout=10)
        finally:
            if snapshot(root) != before:
                raise SystemExit("SDMA release test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
