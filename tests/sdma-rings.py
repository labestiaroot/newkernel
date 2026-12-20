#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run SSI ring retirement and reuse from a trusted patched Linux 6.12.120 imx-sdma.c.

Usage: python3 tests/sdma-rings.py [--arm] [--baseline] [--no-sync-slack] PATH/TO/imx-sdma.c
Use --baseline for four-period cache trees before configuration-time reservation.
Add --no-sync-slack for the patch that removes slack only on retained drains.
The host models time, interrupts, allocation and the virt-dma queues.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def section(source, start, stop=None):
    first = source.index(start)
    last = source.index(stop, first) if stop else source.index("\n", source.index("\n}", first) + 2)
    line = source.count("\n", 0, first) + 1
    return f'#line {line} "imx-sdma.c"\n{source[first:last]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="exercise the original four-period cache")
    parser.add_argument("--no-sync-slack", action="store_true", help="expect exact synchronous deadlines")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    source = args.driver.read_text()
    with tempfile.TemporaryDirectory(prefix="sdma-rings-") as scratch:
        root = Path(scratch)
        (root / "ring-types.h").write_text(
            section(source, "static bool ssi_ring_cache", "MODULE_PARM_DESC(ssi_local_timer,") +
            section(source, "#define SDMA_CHNPRI_0", "\n") +
            section(source, "struct sdma_mode_count {") +
            section(source, "struct sdma_buffer_descriptor {") +
            section(source, "struct sdma_desc {") +
            section(source, "struct sdma_channel {"))
        (root / "ring-functions.h").write_text(
            section(source, "static struct sdma_channel *to_sdma_chan(") +
            section(source, "static void sdma_wait_ssi_stop(", "static void sdma_set_watermarklevel_for_p2p(") +
            section(source, "static int sdma_alloc_chan_resources(",
                    "static struct dma_async_tx_descriptor *sdma_prep_memcpy(") +
            ("" if args.baseline else section(source, "static void sdma_reserve_ssi_ring(")) +
            section(source, "static int sdma_config("))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DNO_SYNC_SLACK={int(args.no_sync_slack)}", f"-DBASELINE={int(args.baseline)}",
                        "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("SDMA test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
