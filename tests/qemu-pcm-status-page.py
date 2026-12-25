#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in QEMU check of the PCM pages for programs with 32-bit time (patch 0154).

Requires a test kernel with CONFIG_SND_DUMMY=y.
Run python3 tests/qemu-pcm-status-page.py PATH/TO/zImage-sp16-dtb PATH/TO/board.dtb
with qemu-system-arm, ARM hard-float GCC, cpio and dtc tools available.
Checks ALSA core behavior only. No real DMA, audio or timing measurements.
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
    board = subprocess.check_output(["fdtget", dtb, "/chosen", "bootargs"], text=True).strip()
    tag = secrets.token_hex(16)
    subprocess.run(["fdtput", "-t", "s", "guest.dtb", "/chosen", "pcm-status-page-tag", tag],
                   cwd=root, check=True)
    subprocess.run(["arm-linux-gnueabihf-gcc", "-std=c11", "-static", "-O2", "-Wall", "-Wextra",
                    "-Werror", f'-DGUEST_TAG="{tag}"', Path(__file__).resolve().with_suffix(".c"),
                    "-o", "pcm-status-page"], cwd=root, check=True)
    with (root / "initrd").open("wb") as initrd:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=root,
                       input=b"pcm-status-page\n", stdout=initrd, check=True)
    before = snapshot(root)
    result = subprocess.run([
        "qemu-system-arm", "-no-user-config", "-nodefaults", "-accel", "tcg",
        "-M", "sabrelite", "-m", "1024", "-smp", "4", "-nic", "none",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-kernel", "zImage", "-dtb", "guest.dtb", "-initrd", "initrd",
        "-append", f"{board} console=ttymxc0,115200 panic=-1 loglevel=4 "
                   "drm_kms_helper.fbdev_emulation=0 rdinit=/pcm-status-page",
    ], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
    if snapshot(root) != before:
        raise SystemExit("QEMU modified its sandbox")
    console = result.stdout.decode(errors="replace").splitlines()
    faults = re.compile(r"PAGE_FAIL|Kernel panic|rcu_(?:preempt|sched).*?(?:stall|starved|timer wakeup)")
    rows = [line for line in console if line.startswith("PAGE_OK ")]
    if (result.returncode or any(map(faults.search, console)) or console.count(f"PAGE_PASS {tag}") != 1
            or len(rows) != 1):
        raise SystemExit("\n".join(console + ["QEMU PCM status page check failed"]))
    print(*rows, sep="\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pcm-status-page-") as tmp:
        check(args.kernel, args.dtb, Path(tmp))
