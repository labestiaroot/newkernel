#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Switch USB-B off while it is in use, with the driver of a trusted Linux 6.12.120 tree.

Usage: python3 tests/usb-b-switch-off.py [--arm] [--rounds N] PATH/TO/linux-6.12.120
The tree needs this repository's patches up to 0180. The complete driver runs
unchanged, on a model of its chip. A program sends and cancels, a computer reads
and writes, and lets the chip sleep now and then. At any step the cable is pulled or
a program switches the port off.
"""
import argparse
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path

DRIVER = "drivers/usb/gadget/udc/"
HEADERS = ("s1r72v27.h", "s1r72v27_udc-regs.h", "s1r72xxx_pdata.h", "s1r72xxx_udc.h")
STRUCTS = ("usb_request", "usb_ep_caps", "usb_ep")


def without_includes(source):
    # The program below provides what the kernel's own headers would. Line numbers stay.
    return re.sub(r"^#include <.*", "", source, flags=re.M)


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    parser.add_argument("--rounds", type=int, default=3000)
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="usb-b-switch-off-") as scratch:
        root = Path(scratch)
        for name in (*HEADERS, "s1r72v27_udc.c"):
            (root / name).write_text(without_includes((args.linux / DRIVER / name).read_text()))
        (root / "ch9-under-test.h").write_text(
            without_includes((args.linux / "include/uapi/linux/usb/ch9.h").read_text()))
        gadget = (args.linux / "include/linux/usb/gadget.h").read_text()
        (root / "gadget-under-test.h").write_text("".join(
            re.search(rf"^struct {name} {{.*?^}};\n", gadget, re.M | re.S)[0] for name in STRUCTS))
        subprocess.run([*compiler, "-std=gnu11", "-O1", "-g", "-w", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check", str(args.rounds)], cwd=root, timeout=300)
        if snapshot(root) != before:
            raise SystemExit("USB-B test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
