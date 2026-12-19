#!/usr/bin/env python3
"""Compare two sp16-audio-snapshot captures. This checks kernel counters only."""
import argparse
import math
import re
import sys
from pathlib import Path

LINKS = {
    "ak4458audio/pcm0p": ("S16_LE", "16"),
    **{f"ak4452audio/pcm{link}{direction}": ("S24_LE", "2")
       for link in (0, 1) for direction in ("p", "c")},
}
COUNTERS = ["errors", "restarts"] + [
    f"{port}.{field}" for port in ("2028000", "202c000", "2030000")
    for field in ("tue0", "roe0")
]


def read_snapshot(path):
    fields = {}
    for line in path.read_text().splitlines():
        name, *values = line.split()
        if name in fields or not values:
            raise ValueError(f"duplicate or empty {name} in {path}")
        fields[name] = values
    return fields


def counts(fields, key, size=1):
    result = [int(v) for v in fields[key]]
    if len(result) != size or any(v < 0 or v > 0xffffffff for v in result):
        raise ValueError(f"invalid {key}")
    return result


def progress(sample, name):
    data = sample.get(name + ".progress", [])
    if len(data) != 4 or data[0] != "RUNNING":
        raise ValueError(f"missing or stopped progress on {name}")
    _, trigger, frames, ns = data
    if (not re.fullmatch(r"[0-9]+\.[0-9]{9}", trigger)
            or not int(trigger.replace(".", ""))
            or not all(re.fullmatch(r"[0-9]{1,20}", v) for v in (frames, ns))
            or max(int(frames), int(ns)) >= 1 << 64 or not int(ns)):
        raise ValueError(f"invalid progress on {name}")
    return trigger, int(frames), int(ns)


def check_progress(start, end, name, period):
    trigger, frames0, ns0 = progress(start, name)
    other, frames1, ns1 = progress(end, name)
    if trigger != other:
        raise ValueError(f"stream retriggered during progress check on {name}")
    elapsed = ns1 - ns0
    delta = frames1 - frames0
    if elapsed <= 0 or delta <= 0:
        raise ValueError(f"stalled or reversed progress on {name}")
    # Cached pointers advance in periods. Allow two periods of sampling
    # uncertainty and 100 ppm clock drift. This cannot detect every xrun.
    expected = elapsed * 44100 / 1e9
    if abs(delta - expected) > 2 * period + expected / 10000:
        raise ValueError(f"unexpected progress on {name}: {delta} vs {expected:.1f} frames")
    return delta


def compare(start, end):
    if start["boot"] != end["boot"] or len(start["boot"]) != 1:
        raise ValueError("different or ambiguous boot IDs")
    if any(len(s["uptime"]) != 1 for s in (start, end)):
        raise ValueError("ambiguous uptime")
    t0, t1 = float(start["uptime"][0]), float(end["uptime"][0])
    if not (math.isfinite(t1) and 0 <= t0 < t1):
        raise ValueError("invalid or reversed uptime")
    for name, fmt in LINKS.items():
        pcm = start[name]
        if pcm != end[name] or len(pcm) != 5 or tuple(pcm[:2]) != fmt or pcm[2] != "44100":
            raise ValueError(f"missing or changed PCM geometry on {name}")
        period, ring = map(int, pcm[3:])
        if period < 1 or ring < 2 * period or ring % period:
            raise ValueError(f"invalid PCM geometry on {name}")
        frames = check_progress(start, end, name, period)
        print(f"{name} {period} frames ({period * 1e6 / 44100:.2f} us), ring {ring}, +{frames} frames")
    before, after = (counts(sample, "irq", 4) for sample in (start, end))
    delta = [b - a for a, b in zip(before, after)]
    if min(delta) < 0 or not sum(delta):
        raise ValueError("SDMA IRQ counters reset or no activity")
    print(f"Window {t1-t0:.2f} s, SDMA IRQ deltas by CPU {delta}")
    failed = False
    missing = []
    for key in COUNTERS:
        if key not in start or key not in end:
            missing.append(key)
            continue
        diff = counts(end, key)[0] - counts(start, key)[0]
        if diff < 0:
            raise ValueError(f"counter reset or wrapped at {key}")
        print(f"{key} +{diff}")
        failed |= diff != 0
    if missing:
        print("Missing counters " + ", ".join(missing), file=sys.stderr)
    if failed:
        print("Kernel audio fault counters increased", file=sys.stderr)
        return 1
    if missing:
        return 2
    print("No observed SDMA/SSI counter increase. Check app xruns, timing and audio separately.")
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    args = parser.parse_args()
    try:
        return compare(read_snapshot(args.before), read_snapshot(args.after))
    except (OSError, KeyError, ValueError) as exc:
        print(f"Incomplete window ({exc})", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
