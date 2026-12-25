#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check which thread hands over a serial port's data in a trusted Linux 6.12.120 tree with patch 0169.

Usage: python3 tests/serdev-worker.py [--arm] PATH/TO/linux-6.12.120
The kernel's worker, buffer and serdev functions run unchanged, while serial ports are
bound, used, closed and unbound in any order. Threads and time are the host's.
"""
import argparse
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path

FILES = {
    "kernel/kthread.c": (
        "queuing_blocked", "kthread_insert_work_sanity_check", "kthread_insert_work", "kthread_queue_work",
        "kthread_flush_work_fn", "kthread_flush_work", "__kthread_cancel_work", "__kthread_cancel_work_sync",
        "kthread_cancel_work_sync", "kthread_flush_worker", "kthread_destroy_worker",
    ),
    "drivers/tty/tty_buffer.c": (
        "tty_buffer_queue_work", "flush_to_ldisc", "flush_to_ldisc_kthread", "tty_flip_buffer_push",
        "tty_buffer_init", "tty_buffer_set_worker", "tty_buffer_restart_work", "tty_buffer_cancel_work",
        "tty_buffer_flush_work",
    ),
    "drivers/tty/serdev/serdev-ttyport.c": ("serdev_tty_port_register", "serdev_tty_port_unregister"),
}


def definitions(tree):
    # Keep the actual kernel bodies, with line numbers for compiler diagnostics.
    for name, functions in FILES.items():
        source = (tree / name).read_text()
        for function in functions:
            found = re.search(rf"^[a-z][^;{{}}()]*\b{function}\([^;{{}}]*\)\n{{.*?^}}\n", source, re.M | re.S)
            if found:
                line = source.count("\n", 0, found.start()) + 1
                yield f'#line {line} "{Path(name).name}"\n{found[0]}'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="serdev-worker-") as scratch:
        root = Path(scratch)
        (root / "serdev-under-test.h").write_text("".join(definitions(args.linux)))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("serdev worker test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
