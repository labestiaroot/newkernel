#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Report new Linux high-resolution timer hangs between two SP-16 snapshots."""
import argparse
import re
import sys
from decimal import Decimal
from pathlib import Path
from uuid import UUID


def read_snapshot(path):
    lines = path.read_text(encoding="ascii").splitlines()
    if not 3 <= len(lines) <= 6:
        raise ValueError(f"missing or extra rows in {path}")
    boot = lines[0].split()
    time = lines[1].split()
    if len(boot) != 2 or boot[0] != "boot" or str(UUID(boot[1])) != boot[1]:
        raise ValueError(f"invalid boot ID in {path}")
    if (len(time) != 2 or time[0] != "uptime"
            or not re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", time[1])):
        raise ValueError(f"invalid uptime in {path}")
    cpus = {}
    for line in lines[2:]:
        parts = line.split()
        if (len(parts) != 6 or parts[0] != "cpu" or parts[1] not in ("0", "1", "2", "3")
                or not all(re.fullmatch(r"[0-9]{1,10}", v) for v in parts[2:])):
            raise ValueError(f"invalid CPU row in {path}")
        cpu = int(parts[1])
        counters = tuple(map(int, parts[2:]))
        # Linux 6.12 hrtimer_cpu_base uses u16 for retries and hangs.
        if cpu in cpus or max(counters) > 0xffffffff or max(counters[1:3]) > 0xffff:
            raise ValueError(f"duplicate CPU or counter out of range in {path}")
        cpus[cpu] = counters
    return boot[1], Decimal(time[1]), cpus


def compare(before, after):
    boot, start, first = read_snapshot(before)
    other, end, last = read_snapshot(after)
    if boot != other or start >= end or first.keys() != last.keys():
        raise ValueError("different boots, CPU sets or unordered timestamps")
    report = []
    total = 0
    for cpu in sorted(first):
        events, retries, hangs, peak_change = (
            b - a for a, b in zip(first[cpu], last[cpu]))
        if min(events, retries, hangs, peak_change) < 0:
            raise ValueError(f"CPU {cpu} counter reset or wrap")
        if peak_change and not hangs:
            raise ValueError(f"CPU {cpu} peak changed without hang count, repeat capture")
        # hrtimer_interrupt() tries up to three times. A completed
        # non-hang can account for at most two failed programming attempts.
        # timer_list reads the fields separately, including mid-interrupt.
        if hangs > events or not 3 * hangs <= retries <= 2 * events + hangs:
            raise ValueError(f"CPU {cpu} inconsistent event/retry/hang deltas, repeat capture")
        detail = ""
        if hangs:
            detail = " (new peak)" if peak_change else " (unchanged peak)"
        total += hangs
        report.append(f"CPU {cpu}  events +{events}  retries +{retries}  hangs +{hangs}"
                      f"  boot peak {last[cpu][3]} ns{detail}")
    print(f"Window {end - start} s")
    print("\n".join(report))
    print(f"New hrtimer hangs {total}")
    return int(total != 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    try:
        return compare(args.before, args.after)
    except (OSError, ValueError) as error:
        print(f"Incomplete timer window ({error})", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
