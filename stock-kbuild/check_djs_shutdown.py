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

    flags = "/sys/class/net/eth0/flags"
    if "==== " + flags in lines:
        value = one(section(lines, flags), "eth0 flags")
        if not re.fullmatch(r"0x[0-9a-fA-F]{1,8}", value):
            raise ValueError("missing or malformed eth0 flags")
        if int(value, 16) & 1:  # IFF_UP, independent of cable state
            yield "eth0 is administratively up"

    if "==== storage mounts" in lines:
        for row in section(lines, "storage mounts"):
            match = re.fullmatch(r"(\S+)\s+(\S+)\s+(ro|rw)", row)
            if not match:
                raise ValueError("unavailable or malformed storage mount")
            source, filesystem, mode = match.groups()
            if mode == "rw":
                yield f"writable storage {source} ({filesystem}) remains mounted"

    modules = section(lines, "loaded module names")
    if not modules or any(not re.fullmatch(r"[a-zA-Z0-9_-]+", name) for name in modules):
        raise ValueError("missing or malformed module list")
    if "unavailable" in modules or len(set(modules)) != len(modules):
        raise ValueError("unreliable module list")

    bindings = section(lines, "driver bindings")
    if not bindings:
        raise ValueError("missing driver bindings")
    seen = set()
    for line in bindings:
        match = re.fullmatch(r"(/sys/\S+/driver) -> \S+/([^/\s]+)", line)
        if not match or match[1] in seen:
            raise ValueError("malformed or duplicate driver binding")
        seen.add(match[1])


def interrupts(lines):
    # With only CPU 0 online, each stock interrupt row has one counter.
    rows = {}
    for line in section(lines, "relevant interrupts"):
        match = re.fullmatch(r"([0-9]+):\s+([0-9]+)\s+(GIC\s+.+)", line)
        if not match:
            raise ValueError("expected a single CPU interrupt sample")
        irq, count, owner = match.groups()
        number = int(irq)
        if number in rows or int(count) > 0xffffffff:
            raise ValueError("duplicate interrupt or invalid counter")
        rows[number] = (int(count), " ".join(owner.split()))
    if not rows:
        raise ValueError("missing interrupt counters")
    return rows


def changes(before, after):
    previous, current = interrupts(before), interrupts(after)
    for irq in sorted(previous.keys() | current.keys()):
        if irq not in previous or irq not in current or previous[irq][1] != current[irq][1]:
            yield f"IRQ {irq} ownership changed"
        elif previous[irq][0] != current[irq][0]:
            yield f"IRQ {irq} counter changed for {current[irq][1]}"
    for name in ("driver bindings", "loaded module names"):
        if sorted(section(before, name)) != sorted(section(after, name)):
            yield f"{name} changed during observation"


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--baseline", type=Path, help="earlier sample from the same single-CPU interval")
    args = parser.parse_args()
    print("Offline only. Live hardware, DMA and endpoint state remain unverified.")
    try:
        current = read_report(args.report)
        issues = list(blockers(current))
        if args.baseline is not None:
            if args.report.samefile(args.baseline):
                raise ValueError("provide two separate captures")
            before = read_report(args.baseline)
            issues.extend(f"baseline: {issue}" for issue in blockers(before))
            if not issues:
                issues.extend(changes(before, current))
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
