#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the send path of a trusted Linux 6.12.120 fec_main.c with patch 0161.

Usage: python3 tests/fec-send.py [--arm] PATH/TO/fec_main.c
The host models the controller and the order in which it sees memory, not timing.
"""
import argparse
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path

ENTRIES = (
    "static struct bufdesc *fec_enet_get_nextdesc(", "static struct bufdesc *fec_enet_get_prevdesc(",
    "static int fec_enet_get_bd_index(", "static int fec_enet_get_free_txdesc_num(",
    "static void swap_buffer(", "static dma_addr_t fec_enet_tx_bounce(", "static void fec_enet_tx_unmap(",
    "static struct bufdesc *\nfec_enet_txq_submit_frag_skb(", "static int fec_enet_txq_submit_skb(",
    "static int\nfec_enet_txq_put_data_tso(", "static int\nfec_enet_txq_put_hdr_tso(",
    "static int fec_enet_txq_submit_tso(", "static netdev_tx_t\nfec_enet_start_xmit(",
    "static void fec_enet_bd_init(", "static void\nfec_enet_tx_queue(",
    "static void fec_enet_free_buffers(", "static void fec_enet_free_queue(", "static int fec_enet_alloc_queue(",
    "static int\nfec_enet_alloc_txq_buffers(",
)


def definitions(source):
    # Keep the actual driver bodies, with line numbers for compiler diagnostics.
    for name in ("FEC_MAX_TSO_SEGS", "FEC_MAX_SKB_DESCS", "IS_TSO_HEADER", "IS_TX_BOUNCE"):
        yield re.search(rf"^#define {name}\b(?:.*\\\n)*.*\n", source, re.M).group(0)
    for entry in ENTRIES:
        start = source.index(entry)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "fec_main.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="fec-send-") as scratch:
        root = Path(scratch)
        (root / "fec-under-test.h").write_text("".join(definitions(args.driver.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-fno-strict-aliasing", "-Wall", "-Wextra", "-Werror",
                        "-Wno-sign-compare", "-Wno-unused-parameter",
                        "-Wno-unknown-warning-option", "-Wno-maybe-uninitialized", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("send test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
