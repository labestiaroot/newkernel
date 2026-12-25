#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in QEMU check: DIN MIDI bytes must arrive when the program closes the port at once,
and bytes that came while no program listened must not come later.

Run python3 tests/qemu-midi-close.py PATH/TO/zImage-sp16-dtb PATH/TO/board.dtb
with qemu-system-arm, ARM hard-float GCC, cpio and dtc tools available.
QEMU's UART sends without delay, so this checks no timing.
"""
import argparse
import hashlib
import secrets
import socket
import struct
import subprocess
import tempfile
import threading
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
    subprocess.run(["arm-linux-gnueabihf-gcc", "-std=gnu11", "-static", "-O2", "-Wall", "-Wextra",
                    "-Werror", f'-DGUEST_TAG="{tag}"', Path(__file__).resolve().with_suffix(".c"),
                    "-o", "midi-close"], cwd=root, check=True)
    with (root / "initrd").open("wb") as initrd:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=root,
                       input=b"midi-close\n", stdout=initrd, check=True)
    before = snapshot(root)
    received = bytearray()
    console, rows, faults, old = [], 0, 0, None
    echo = threading.Event()
    with socket.create_server(("127.0.0.1", 0)) as server:
        guest = subprocess.Popen([
            "qemu-system-arm", "-no-user-config", "-nodefaults", "-accel", "tcg",
            "-M", "sabrelite", "-m", "1024", "-smp", "4", "-nic", "none",
            "-display", "none", "-monitor", "none", "-serial", "stdio",
            "-serial", f"tcp:127.0.0.1:{server.getsockname()[1]}", "-no-reboot",
            "-kernel", "zImage", "-dtb", "guest.dtb", "-initrd", "initrd",
            "-append", f"{board} console=ttymxc0,115200 panic=-1 loglevel=4 "
                       "drm_kms_helper.fbdev_emulation=0 rdinit=/midi-close",
        ], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, errors="replace")
        limit = threading.Timer(240, guest.kill)
        limit.start()
        server.settimeout(30)
        port, _ = server.accept()

        def receive():
            while data := port.recv(4096):
                received.extend(data)
                if echo.is_set():
                    port.sendall(data)

        threading.Thread(target=receive, daemon=True).start()
        for line in map(str.rstrip, guest.stdout):
            console.append(line)
            if line.startswith("MIDI_WROTE "):
                length, index, held = map(int, line.split()[1:])
                wanted = bytes((j * 7 + index + held * 3) & 255 for j in range(length))
                rows += 1
                if received != wanted:
                    faults += 1
                    print(f"{length} bytes written, {len(received)} arrived")
                received.clear()
            elif line == "MIDI_ECHO":
                echo.set()
            elif line.startswith("MIDI_OLD "):
                old = int(line.split()[1])
        guest.wait()
        limit.cancel()
    if snapshot(root) != before:
        raise SystemExit("QEMU modified its sandbox")
    if guest.returncode or console.count(f"MIDI_PASS {tag}") != 1 or rows != 24 or old is None:
        raise SystemExit("\n".join(console + ["QEMU MIDI check failed"]))
    print(f"MIDI: {rows} writes, {faults} incomplete, {old} old bytes received")
    raise SystemExit(faults != 0 or old != 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="midi-close-") as tmp:
        check(args.kernel, args.dtb, Path(tmp))
