#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise cyclic IRQ service in a trusted Linux 6.12.120 imx-sdma.c.

Usage: python3 tests/sdma-peer.py [--arm] [--baseline | --prefer-late] PATH/TO/imx-sdma.c
The host injects completions and pending bits, not real DMA or IRQ timing.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source, entries):
    # Compile the original definitions without altering their bodies.
    for entry in entries:
        start = source.index(entry)
        end = source.index("\n", source.index("\n}", start) + 2)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "imx-sdma.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--baseline", action="store_true", help="expect late peers to wait for the backlog")
    mode.add_argument("--prefer-late", action="store_true", help="expect late peers first on the next IRQ")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    source = args.driver.read_text()
    with tempfile.TemporaryDirectory(prefix="sdma-peer-") as scratch:
        root = Path(scratch)
        (root / "sdma-types.h").write_text("".join(definitions(source, (
            "struct sdma_mode_count {", "struct sdma_buffer_descriptor {", "struct sdma_desc {"))))
        (root / "sdma-irq.h").write_text("".join(definitions(source, (
            "static int is_sdma_channel_enabled(", "static void sdma_enable_channel(",
            *(entry for entry in (
                "static void sdma_update_channel_loop(", "static bool sdma_update_channel_loop(",
                "static void sdma_restart_stopped(", "static void sdma_service_channel(",
                "static bool sdma_service_channel(") if entry in source),
            "static irqreturn_t sdma_int_handler("))))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-Wno-address-of-packed-member", f"-DBASELINE={int(args.baseline)}",
                        f"-DPREFER_LATE={int(args.prefer_late)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("SDMA test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
