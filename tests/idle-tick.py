#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check when an idle period stops the tick in a trusted, patched Linux 6.12.120 kernel/sched/idle.c.

Usage: python3 tests/idle-tick.py [--arm] PATH/TO/kernel/sched/idle.c
Covers nohz_idle_ticks. The host scripts the ticks and wakeups: no real timers or idle CPUs.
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
        yield f'#line {line} "idle.c"\n{source[start:end]}\n'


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
    source = args.driver.read_text()
    with tempfile.TemporaryDirectory(prefix="idle-tick-") as scratch:
        root = Path(scratch)
        param = source[source.index("static unsigned int nohz_idle_ticks"):]
        (root / "idle-loop.h").write_text(param[:param.index("\n")] + "\n" + "".join(definitions(source, (
            "static void idle_call_stop_or_retain_tick(", "static void cpuidle_idle_call(",
            "static void do_idle("))))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-Wno-unused-parameter", "-Wno-sign-compare", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("idle tick test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
