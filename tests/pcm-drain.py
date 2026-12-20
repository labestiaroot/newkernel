#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise single-stream drain initialization in a trusted Linux 6.12.120 tree.

Run python3 tests/pcm-drain.py [--arm] [--baseline] PATH/TO/sound/core/pcm_native.c.
Use --baseline only to reproduce the ignored START error before the fix.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(source):
    # Preserve complete kernel definitions, including the action tables.
    for declaration in (
        "void snd_pcm_sync_stop(",
        "static void snd_pcm_trigger_tstamp(",
        "struct action_ops {",
        "static int snd_pcm_action_single(",
        "static int snd_pcm_pre_start(",
        "static int snd_pcm_do_start(",
        "static void snd_pcm_undo_start(",
        "static void snd_pcm_post_start(",
        "static const struct action_ops snd_pcm_action_start =",
        "static int snd_pcm_do_stop(",
        "static void snd_pcm_post_stop(",
        "static int snd_pcm_pre_drain_init(",
        "static int snd_pcm_do_drain_init(",
        "static void snd_pcm_post_drain_init(",
        "static const struct action_ops snd_pcm_action_drain_init =",
    ):
        start = source.index(declaration)
        end = source.index("\n", source.index("\n}", start) + 2)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "pcm_native.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--baseline", action="store_true", help="expect the original failed START behavior")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="pcm-drain-") as scratch:
        root = Path(scratch)
        (root / "pcm-under-test.h").write_text("".join(definitions(args.source.read_text())))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        for case in ("xrun", "io", "drain-error", "invalid", "controls"):
            before = snapshot(root)
            try:
                subprocess.run([*runner, "./check", case], cwd=root, check=True, timeout=5)
            finally:
                if snapshot(root) != before:
                    raise SystemExit(f"{case} modified the PCM test sandbox")


if __name__ == "__main__":
    main()
