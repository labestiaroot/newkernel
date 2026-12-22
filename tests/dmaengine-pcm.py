#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in host check of a trusted Linux 6.12.120 sound/core/pcm_dmaengine.c.

Run python3 tests/dmaengine-pcm.py [--arm] [--baseline] PATH/TO/pcm_dmaengine.c.
Use --baseline for the version before the optional DMA error policy.
The host simulates cyclic DMA, not hardware timing or concurrent interrupts.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source, baseline):
    if not baseline:
        # Compile the actual module setting so its initial value is exercised.
        start = source.index("static bool xrun_on_dma_error")
        end = source.index(";", start) + 1
        yield source[start:end] + "\n"
    # Copy complete definitions without rewriting their bodies. Kernel style
    # keeps the closing brace at column zero, including for a multiline prototype.
    for declaration in (
        "struct dmaengine_pcm_runtime_data {",
        "static inline struct dmaengine_pcm_runtime_data *substream_to_prtd(",
        "static void dmaengine_pcm_dma_complete(",
        "static int dmaengine_pcm_prepare_and_submit(",
        "snd_pcm_uframes_t snd_dmaengine_pcm_pointer_no_residue(",
        "snd_pcm_uframes_t snd_dmaengine_pcm_pointer(",
    ):
        start = source.index(declaration)
        end = source.index("\n", source.index("\n}", start) + 2)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "pcm_dmaengine.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect zero on every DMA error")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="dmaengine-pcm-") as scratch:
        root = Path(scratch)
        (root / "pcm-under-test.h").write_text("".join(definitions(args.driver.read_text(), args.baseline)))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        try:
            subprocess.run([*runner, "./check"], cwd=root, timeout=5, check=True)
        finally:
            if snapshot(root) != before:
                raise SystemExit("DMA test modified the sandbox")


if __name__ == "__main__":
    main()
