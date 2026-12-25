#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in QEMU check that pictures are shown in time on a busy processor.

Requires a test kernel with CONFIG_DRM_VKMS=y, a virtual display.
Run python3 tests/qemu-flip-load.py PATH/TO/zImage-sp16-dtb PATH/TO/board.dtb
with qemu-system-arm, ARM hard-float GCC, cpio and dtc tools available.
QEMU counts instructions instead of time, so other work on the host does not
change the counts. It runs several CPUs one after the other, which would delay one of
them for the others, so the pictures are counted with a single CPU. The times
are not those of a unit. GPU jobs are not covered: QEMU has no GPU.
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


def guest_tree(root):
    """QEMU has no display controller and no GPU, and its timers run at 100 MHz."""
    def put(*args):
        subprocess.run(["fdtput", *args], cwd=root, check=True)
    phandle = "0xfffc"
    put("-c", "guest.dtb", "/qemu-clock")
    put("-t", "s", "guest.dtb", "/qemu-clock", "compatible", "fixed-clock")
    put("-t", "x", "guest.dtb", "/qemu-clock", "#clock-cells", "0")
    put("-t", "u", "guest.dtb", "/qemu-clock", "clock-frequency", "100000000")
    put("-t", "x", "guest.dtb", "/qemu-clock", "phandle", phandle)
    soc = subprocess.check_output(["fdtget", "-l", "guest.dtb", "/soc"], cwd=root, text=True).split()
    timers = [node for node in soc if re.fullmatch(r"timer@a00[26]00", node)]
    if not timers:
        raise SystemExit("No CPU timer in the device tree")
    for node in timers:
        put("-t", "x", "guest.dtb", f"/soc/{node}", "clocks", phandle)
    for node in subprocess.check_output(["fdtget", "-l", "guest.dtb", "/"], cwd=root, text=True).split():
        if node in ("display-subsystem", "gpu-subsystem"):
            put("-t", "s", "guest.dtb", f"/{node}", "status", "disabled")


def check(kernel, dtb, root):
    image = kernel.read_bytes()
    tree = dtb.read_bytes()
    magic, begin, end = struct.unpack_from("<III", image, 0x24)
    size = end - begin
    if magic != 0x016F2818 or not 64 <= size <= len(image) or image[size:] not in (b"", tree):
        raise SystemExit("Expected ARM zImage, optionally followed by the supplied DTB")
    (root / "zImage").write_bytes(image[:size])
    (root / "guest.dtb").write_bytes(tree)
    guest_tree(root)
    tag = secrets.token_hex(16)
    subprocess.run(["arm-linux-gnueabihf-gcc", "-std=gnu11", "-static", "-O2", "-Wall", "-Wextra",
                    "-Werror", f'-DGUEST_TAG="{tag}"', Path(__file__).resolve().with_suffix(".c"),
                    "-o", "flip-load"], cwd=root, check=True)
    with (root / "initrd").open("wb") as initrd:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=root,
                       input=b"flip-load\n", stdout=initrd, check=True)
    before = snapshot(root)
    rows, _ = run(root, tag, 1)
    _, (priority, cpu3) = run(root, tag, 4)
    if snapshot(root) != before:
        raise SystemExit("QEMU modified its sandbox")
    if [row[0] for row in rows] != [0, 1, 3]:
        raise SystemExit("Missing results")
    for busy, late, asked in rows:
        print(f"{busy} busy programs: {late} of {asked} pictures a frame late")
    print(f"the thread that writes them has priority {priority}")
    wrong = []
    if any(asked < 300 or late * 50 > asked for _, late, asked in rows):
        wrong.append("too many late pictures")
    if not 0 < priority < 50:
        wrong.append("the thread must come after the interrupt threads (50) and before ordinary programs")
    if cpu3:
        wrong.append("the thread may run on CPU 3")
    if wrong:
        raise SystemExit("FAILED: " + "; ".join(wrong))


def run(root, tag, cpus):
    result = subprocess.run([
        "qemu-system-arm", "-no-user-config", "-nodefaults", "-icount", "shift=1,sleep=off",
        "-M", "sabrelite", "-m", "1024", "-smp", str(cpus), "-nic", "none",
        "-global", "cortex-a9-arm-cpu.midr=0x412fc09a",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-kernel", "zImage", "-dtb", "guest.dtb", "-initrd", "initrd",
        "-append", "console=ttymxc0,115200 panic=-1 loglevel=5 threadirqs irqaffinity=0-2 "
                   "workqueue.unbound_cpus=0-2 drm_kms_helper.fbdev_emulation=0 rdinit=/flip-load",
    ], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    console = [line.strip() for line in result.stdout.decode(errors="replace").splitlines()]
    rows = [tuple(map(int, m.groups())) for line in console if
            (m := re.fullmatch(r"FLIP_RESULT busy=(\d+) late=(\d+) of=(\d+)", line))]
    done = [m for line in console if
            (m := re.fullmatch(rf"FLIP_DONE {tag} online={cpus} priority=(\d+) cpu3=(\d)", line))]
    faults = re.compile(r"FLIP_FAIL|Kernel panic|Internal error|BUG:|WARNING:|INFO: task")
    if result.returncode or any(map(faults.search, console)) or len(done) != 1:
        raise SystemExit("\n".join(console[-40:] + ["QEMU picture check failed"]))
    return rows, tuple(map(int, done[0].groups()))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="flip-load-") as tmp:
        check(args.kernel, args.dtb, Path(tmp))
