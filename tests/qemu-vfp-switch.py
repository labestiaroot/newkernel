#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in QEMU check that threads keep their VFP and NEON registers.

Run python3 tests/qemu-vfp-switch.py PATH/TO/zImage-sp16-dtb PATH/TO/board.dtb
with qemu-system-arm, ARM hard-float GCC and cpio available. The guest takes a minute.
Checks what the kernel saves and restores. No timing measurements.
"""
import argparse
import hashlib
import re
import secrets
import struct
import subprocess
import tempfile
from pathlib import Path


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def check(kernel, dtb, root):
    image = kernel.read_bytes()
    tree = dtb.read_bytes()
    magic, begin, end = struct.unpack_from("<III", image, 0x24)
    size = end - begin
    if magic != 0x016F2818 or not 64 <= size <= len(image) or image[size:] not in (b"", tree):
        raise SystemExit("Expected ARM zImage, optionally followed by the supplied DTB")
    (root / "zImage").write_bytes(image[:size])
    (root / "guest.dtb").write_bytes(tree)
    tag = secrets.token_hex(16)
    subprocess.run(["arm-linux-gnueabihf-gcc", "-std=gnu11", "-static", "-marm", "-O2", "-Wall", "-Wextra",
                    "-Werror", f'-DGUEST_TAG="{tag}"', Path(__file__).resolve().with_suffix(".c"),
                    "-o", "vfp-switch", "-lpthread"], cwd=root, check=True)
    with (root / "initrd").open("wb") as initrd:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=root,
                       input=b"vfp-switch\n", stdout=initrd, check=True)
    before = snapshot(root)
    result = subprocess.run([
        "qemu-system-arm", "-no-user-config", "-nodefaults", "-accel", "tcg,thread=multi",
        "-M", "sabrelite", "-m", "1024", "-smp", "4", "-nic", "none",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-kernel", "zImage", "-dtb", "guest.dtb", "-initrd", "initrd",
        "-append", "console=ttymxc0,115200 panic=-1 loglevel=4 threadirqs "
                   "drm_kms_helper.fbdev_emulation=0 rdinit=/vfp-switch",
    ], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
    if snapshot(root) != before:
        raise SystemExit("QEMU modified its sandbox")
    console = result.stdout.decode(errors="replace").splitlines()
    passed = [re.fullmatch(rf"VFP_PASS {tag} rounds=(\d+) moves=(\d+) signals=(\d+) forks=(\d+) "
                           r"debugger=(\d+) pushes=(\d+) wrong=0",
                           line.strip()) for line in console]
    counts = [tuple(map(int, match.groups())) for match in passed if match]
    faults = re.compile(r"VFP_FAIL|Kernel panic|Internal error|BUG:")
    if result.returncode or any(map(faults.search, console)) or len(counts) != 1 or min(counts[0]) < 100:
        raise SystemExit("\n".join(console[-40:] + ["QEMU VFP register check failed"]))
    print("rounds {}, moves {}, signals {}, forks {}, debugger {}, pushes {}, wrong 0".format(*counts[0]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="vfp-switch-") as tmp:
        check(args.kernel, args.dtb, Path(tmp))
