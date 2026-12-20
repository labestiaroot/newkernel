#!/usr/bin/env python3
"""tools/sp16-min-kconfig.py -- the two config steps of SP16_KCONFIG=min (kernel/build.sh).

    python3 tools/sp16-min-kconfig.py merge OUT FRAGMENT [FRAGMENT ...]
    python3 tools/sp16-min-kconfig.py check ALLCONFIG DOTCONFIG

merge: writes one line per symbol to OUT; when several fragments set the same
symbol, the last fragment wins (so `make allnoconfig KCONFIG_ALLCONFIG=OUT`
prints no override warnings). kernel/build.sh passes sp16-min.config, then
sp16.config, then the build-time values, so policy in sp16.config wins.

check: allnoconfig drops a symbol whose dependencies are not met without a
word. Every =y / =value in ALLCONFIG must be in the resolved DOTCONFIG with the
same value, or the build fails. A symbol asked off but selected on is only a
note.

Exit status: 0 OK; 1 lost symbols (check); 2 bad input. See docs/MIN-CONFIG.md.
"""
import re
import sys

SET_RE = re.compile(r"^(CONFIG_[A-Za-z0-9_]+)=(.*)$")
UNSET_RE = re.compile(r"^# (CONFIG_[A-Za-z0-9_]+) is not set$")


def merge(out_path, fragments):
    vals = {}
    for path in fragments:
        with open(path, "r", encoding="utf-8") as handle:
            for line in handle:
                line = line.strip()
                m = SET_RE.match(line) or UNSET_RE.match(line)
                if m:
                    vals.pop(m.group(1), None)
                    vals[m.group(1)] = line
    with open(out_path, "w", encoding="utf-8") as out:
        out.write("\n".join(vals.values()) + "\n")
    return 0


def parse(path):
    vals = {}
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            line = line.strip()
            m = SET_RE.match(line)
            if m:
                vals[m.group(1)] = m.group(2)
                continue
            m = UNSET_RE.match(line)
            if m:
                vals[m.group(1)] = "n"
    return vals


def check(allconfig, dotconfig):
    want = parse(allconfig)
    have = parse(dotconfig)
    missing = []
    forced = []
    for sym, val in sorted(want.items()):
        got = have.get(sym, "n")
        if val == "n":
            if got != "n":
                forced.append(f"{sym} asked off, selected {got}")
        elif got != val:
            missing.append(f"{sym}: asked {val}, got {got}")
    for item in forced:
        print(f"note: {item}")
    if missing:
        sys.stderr.write("error: SP16_KCONFIG=min lost symbols (unmet dependencies):\n")
        for item in missing:
            sys.stderr.write(f"  {item}\n")
        return 1
    print(f"sp16-min config OK: {len(want)} asked, {sum(1 for v in have.values() if v == 'y')} =y in .config")
    return 0


def main(argv):
    try:
        if len(argv) >= 3 and argv[0] == "merge":
            return merge(argv[1], argv[2:])
        if len(argv) == 3 and argv[0] == "check":
            return check(argv[1], argv[2])
    except OSError as exc:
        sys.stderr.write(f"sp16-min-kconfig: {exc}\n")
        return 2
    sys.stderr.write(__doc__.split("\n\n")[1] + "\n")
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
