#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check that the fair server rests while real-time tasks have no limit.

Run python3 tests/fair-server.py [--arm] PATH/TO/linux-6.12.120 with a trusted, patched tree.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path


def definition(path, declaration):
    # Kernel definitions end with a brace at column zero. Keep the bodies intact.
    source = path.read_text()
    start = source.index(declaration)
    end = source.index("\n}", start) + 2
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "{path.name}"\n{source[start:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    sched = args.linux / "kernel/sched"
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="fair-server-") as scratch:
        root = Path(scratch)
        (root / "server-under-test.h").write_text("".join((
            definition(sched / "sched.h", "static inline int rt_bandwidth_enabled("),
            definition(sched / "sched.h", "static inline bool dl_server_active("),
            definition(sched / "deadline.c", "void dl_server_start(struct sched_dl_entity *dl_se)\n"),
            definition(sched / "deadline.c", "void dl_server_stop(struct sched_dl_entity *dl_se)\n"),
            definition(sched / "deadline.c", "void fair_servers_follow_rt_limit(void)\n"),
            definition(sched / "rt.c", "static int sched_rt_handler(const struct ctl_table *table, int write, void *buffer,\n\t\tsize_t *lenp, loff_t *ppos)\n{"),
        )))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        subprocess.run([*runner, "./check"], cwd=root, check=True, timeout=30)


if __name__ == "__main__":
    main()
