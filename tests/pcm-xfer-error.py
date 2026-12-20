#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise PCM transfers in a trusted Linux 6.12.120 sound/core/pcm_lib.c.

Run python3 tests/pcm-xfer-error.py [--arm] [--baseline] PATH/TO/pcm_lib.c.
Use --baseline only to reproduce the original behavior after a failed refresh.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Kernel definitions end with a brace at column zero. Keep the bodies intact.
    for declaration in (
        "static int wait_for_avail(",
        "static int pcm_sanity_check(",
        "static int pcm_accessible_state(",
        "snd_pcm_sframes_t __snd_pcm_lib_xfer(",
    ):
        start = source.index(declaration)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "pcm_lib.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect the ignored refresh error")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-xfer-error-") as scratch:
        root = Path(scratch)
        (root / "pcm-under-test.h").write_text("".join(definitions(args.source.read_text())))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        for stream in ("playback", "capture"):
            for case in ("blocking", "nonblocking", "controls"):
                before = snapshot(root)
                try:
                    subprocess.run([*runner, "./check", stream, case], cwd=root, check=True, timeout=5)
                finally:
                    if snapshot(root) != before:
                        raise SystemExit(f"{stream} {case} modified the PCM test sandbox")


if __name__ == "__main__":
    main()
