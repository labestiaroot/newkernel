#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in QEMU check: /proc/midi_through switches the DIN MIDI pins in the stock kernel's order.

Run python3 tests/qemu-midi-thru.py PATH/TO/zImage-sp16-dtb PATH/TO/board.dtb
with qemu-system-arm, ARM hard-float GCC, cpio and dtc tools available.
QEMU has neither the pin multiplexer nor the gate. This checks the register writes
and what programs see, not that MIDI passes from one socket to the other.
"""
import argparse
import re
import secrets
import socket
import struct
import subprocess
import tempfile
import threading
from pathlib import Path

TX_MUX = 0x020E0240  # pad GPIO_7: UART2 transmit or GPIO1_IO07
TX, PASS = 1 << 7, 1 << 5
# QEMU's own lines. They can start in the middle of a console line.
TRACE = re.compile(r"(?:Invalid (?:read|write) at addr 0x|imx_gpio_write ).*\n")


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
                    "-Werror", "-pthread", f'-DGUEST_TAG="{tag}"',
                    Path(__file__).resolve().with_suffix(".c"), "-o", "midi-thru"], cwd=root, check=True)
    with (root / "initrd").open("wb") as initrd:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], cwd=root,
                       input=b"midi-thru\n", stdout=initrd, check=True)
    received = bytearray()
    text, steps, mark = "", {}, None
    with socket.create_server(("127.0.0.1", 0)) as server:
        guest = subprocess.Popen([
            "qemu-system-arm", "-no-user-config", "-nodefaults", "-accel", "tcg",
            "-M", "sabrelite", "-m", "1024", "-smp", "4", "-nic", "none",
            "-display", "none", "-monitor", "none", "-serial", "stdio",
            "-serial", f"tcp:127.0.0.1:{server.getsockname()[1]}", "-no-reboot",
            "-d", "guest_errors,invalid_mem", "-trace", "imx_gpio_write",
            "-kernel", "zImage", "-dtb", "guest.dtb", "-initrd", "initrd",
            "-append", f"{board} console=ttymxc0,115200 panic=-1 loglevel=4 "
                       "drm_kms_helper.fbdev_emulation=0 rdinit=/midi-thru",
        ], cwd=root, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, errors="replace")
        limit = threading.Timer(240, guest.kill)
        limit.start()
        server.settimeout(30)
        port, _ = server.accept()

        def receive():
            while data := port.recv(4096):
                received.extend(data)

        threading.Thread(target=receive, daemon=True).start()
        for line in guest.stdout:
            trace = TRACE.search(line)
            text += line[:trace.start()] if trace else line
            for name in re.findall(r"THRU_MARK (\w+)\n", text)[len(steps):]:
                mark, steps[name] = name, []
                if name == "input":
                    port.sendall(b"\x90\x3c\x40")
            if not trace or mark in (None, "end"):
                continue
            if re.match(f"Invalid write at addr 0x{TX_MUX:X},", trace.group()):
                steps[mark].append("mux")
            elif found := re.search(r"gpio1:\[DR\] <- (0x[0-9a-f]+)", trace.group()):
                steps[mark].append(int(found.group(1), 16) & (TX | PASS))
        guest.wait()
        limit.cancel()
    if guest.returncode or text.count(f"THRU_PASS {tag}\n") != 1:
        raise SystemExit(text + "\nQEMU MIDI THRU check failed")
    print("\n".join(re.findall("THRU_TIME .*", text)))
    print("writes:", steps)
    wanted = {
        "on": [0, "mux", PASS],       # the gate is claimed at 0, then the pin, then the gate
        "again": [], "input": [],
        "off": ["mux", 0],
        "held": [PASS],               # the program's own request
        "left": [0, 0],               # the pin is the UART's already
    }
    bad = [f"{name}: {steps.get(name)} instead of {want}" for name, want in wanted.items()
           if steps.get(name) != want]
    if bytes(received) != b"\x90\x3c\x40":
        bad.append(f"MIDI OUT after THRU sent {bytes(received).hex()}")
    print("\n".join(bad) or "MIDI THRU: ok")
    raise SystemExit(bool(bad))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="midi-thru-") as tmp:
        check(args.kernel, args.dtb, Path(tmp))
