#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check how a trusted Linux 6.12.120 tree with patch 0172 sends USB MIDI.

Usage: python3 tests/usb-midi-send.py [--arm] PATH/TO/linux-6.12.120
The functions that send run unchanged, those of the driver for USB MIDI devices and
those of the gadget. The host plays ALSA and the USB controller. At any step,
another processor may write, end a transfer or take the device away.
"""
import argparse
import hashlib
import re
import subprocess
import tempfile
from pathlib import Path

DEVICE = ("sound/usb/midi.c", ("#define OUTPUT_URBS", "struct snd_usb_midi_in_endpoint {"), (
    "snd_usbmidi_urb_error", "snd_usbmidi_out_urb_complete", "snd_usbmidi_do_output", "snd_usbmidi_out_work",
    "snd_usbmidi_output_standard_packet", "snd_usbmidi_transmit_byte", "snd_usbmidi_standard_output",
    "snd_usbmidi_output_trigger", "snd_usbmidi_disconnect", "snd_usbmidi_free"))
GADGET = ("drivers/usb/gadget/function/f_midi.c", ("enum {\n\tSTATE_INITIAL", "static inline struct f_midi *func_to_midi("), (
    "f_midi_drop_out_substreams", "f_midi_complete", "f_midi_transmit_byte", "f_midi_do_transmit",
    "f_midi_transmit", "f_midi_in_work", "f_midi_in_trigger"))


def definitions(tree, name, types, functions):
    source = (tree / name).read_text()

    def part(start, end):
        # Keep the actual kernel code, with line numbers for compiler diagnostics.
        line = source.count("\n", 0, start) + 1
        return f'#line {line} "{Path(name).name}"\n{source[start:end]}\n'

    start = source.index(types[0])
    yield part(start, source.index(types[1], start))
    for function in functions:
        found = re.search(rf"^(?:static )?void {function}\([^;{{]*\)\n{{.*?^}}\n|"
                          rf"^static int {function}\([^;{{]*\)\n{{.*?^}}\n|"
                          rf"^static void\n{function}\([^;{{]*\)\n{{.*?^}}\n", source, re.M | re.S)
        if found:
            yield part(found.start(), found.end())
            if function == "snd_usbmidi_out_work":
                yield "#define HAS_WORK\n"
        elif not function.endswith("_work"):
            raise SystemExit(f"{name} has no {function}()")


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
    with tempfile.TemporaryDirectory(prefix="usb-midi-send-") as scratch:
        root = Path(scratch)
        (root / "device-under-test.h").write_text("".join(definitions(args.linux, *DEVICE)))
        (root / "gadget-under-test.h").write_text("".join(definitions(args.linux, *GADGET)))
        subprocess.run([*compiler, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-Wno-deprecated-declarations",
                        "-I", root, Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=120)
        if snapshot(root) != before:
            raise SystemExit("USB MIDI test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
