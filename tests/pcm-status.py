#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the status and delay paths of a trusted Linux 6.12.120 pcm_native.c.

Run python3 tests/pcm-status.py PATH/TO/pcm_native.c on either revision.
Add --single-sample for the patch that reuses the reported availability.
Add --post-refresh when status reports stops detected by the pointer update.
The caller boundary is simulated. This does not measure device latency.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Extract whole definitions unchanged, including the two-line prototype.
    for declaration in (
        "static inline snd_pcm_uframes_t\nsnd_pcm_calc_delay(",
        "int snd_pcm_status64(",
        "static int snd_pcm_status_user32(",
        "static int snd_pcm_delay(",
    ):
        start = source.index(declaration)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "pcm_native.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--single-sample", action="store_true", help="advance appl_ptr after the first sample")
    parser.add_argument("--post-refresh", action="store_true", help="expect the new state and trigger on XRUN")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    cases = ["stable", "get-fault", "copy-fault", "busy", "sync-fault"]
    if args.single_sample:
        cases.append("moving")
    with tempfile.TemporaryDirectory(prefix="pcm-status-") as scratch:
        root = Path(scratch)
        (root / "status-under-test.h").write_text("".join(definitions(args.source.read_text())))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DPOST_REFRESH={int(args.post_refresh)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        for case in cases:
            before = snapshot(root)
            result = subprocess.run([*runner, "./check", case], cwd=root, timeout=5)
            if snapshot(root) != before:
                raise SystemExit(f"{case} modified the sandbox")
            result.check_returncode()


if __name__ == "__main__":
    main()
