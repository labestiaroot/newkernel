#!/usr/bin/env python3
"""Identify visible DJS shutdown blockers in a stock bootmenu snapshot."""
import re
import sys
from argparse import ArgumentParser
from pathlib import Path

sys.dont_write_bytecode = True
from check_djs_layout import one, read_report, section


def blockers(lines):
    cpus = one(section(lines, "/sys/devices/system/cpu/online"), "CPU list")
    if cpus != "0":
        yield f"the loader requires CPU 0 alone (online: {cpus})"

    modules = section(lines, "loaded module names")
    if not modules or any(not re.fullmatch(r"[a-zA-Z0-9_-]+", name) for name in modules):
        raise ValueError("missing or malformed module list")
    if "unavailable" in modules or len(set(modules)) != len(modules):
        raise ValueError("unreliable module list")
    if any(name.replace("-", "_") == "g_midi" for name in modules):
        yield "g_midi is loaded on the USB device port. Host halt cannot confirm gadget shutdown"

    bindings = section(lines, "driver bindings")
    if not bindings:
        raise ValueError("missing driver bindings")
    for line in bindings:
        match = re.fullmatch(r"(/sys/\S+) -> (\S+)/([^/\s]+)", line)
        if not match:
            raise ValueError("malformed driver binding")
        if match[3] in ("usb-storage", "uas"):
            yield f"USB storage remains bound at {match[1]}. Verify staging and storage release"


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    print("Offline snapshot only. Live DMA and endpoint state remain unverified.")
    try:
        issues = list(blockers(read_report(args.report)))
    except (OSError, ValueError) as exc:
        print(f"Rejected snapshot: {exc}", file=sys.stderr)
        return 1
    for issue in issues:
        print(f"Blocked: {issue}", file=sys.stderr)
    if not issues:
        print("No listed blockers in this snapshot. Boot remains disabled.")
    return int(bool(issues))


if __name__ == "__main__":
    sys.exit(main())
