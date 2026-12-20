#!/usr/bin/env python3
"""tools/sp16-dt-driver-check.py -- which Device Tree nodes have a built-in driver.

    python3 tools/sp16-dt-driver-check.py --ksrc KSRC --dtb DTB --config CONFIG [--config CONFIG2] [--also COMPAT ...]

For every enabled node of DTB (status absent, "okay" or "ok", and every parent
enabled) it finds the kernel source files that name one of the node's
compatible strings, maps each file to the Kconfig symbol that builds it (from
the Makefile next to it, through composite objects) and reports whether that
symbol is =y in each CONFIG. --also adds compatibles to check even when their
node is disabled (nodes that a pending change turns on, e.g. the GPU cores or
the S1R72V27 on the EIM bus). --allow-lost names a compatible whose driver
is left out on purpose.

Exit status: 0 when every compatible that has a built-in driver in the first
CONFIG also has one in every other CONFIG; 1 otherwise; 2 on bad input.
Written for SP16_KCONFIG=min (docs/MIN-CONFIG.md): --config
<full .config> --config <min .config>.

It is a static check. A matching string is not proof that the driver binds
(e.g. a string can appear only in a quirk table): read the per-node lines.
"""
import argparse
import os
import re
import struct
import sys

FDT_BEGIN_NODE, FDT_END_NODE, FDT_PROP, FDT_NOP, FDT_END = 1, 2, 3, 4, 9


def parse_dtb(path):
    with open(path, "rb") as handle:
        data = handle.read()
    magic, _total, off_struct, off_strings = struct.unpack_from(">IIII", data, 0)
    if magic != 0xD00DFEED:
        raise ValueError(f"{path}: not a DTB")
    pos = off_struct
    stack = []
    nodes = []
    while True:
        (tag,) = struct.unpack_from(">I", data, pos)
        pos += 4
        if tag == FDT_BEGIN_NODE:
            end = data.index(b"\0", pos)
            name = data[pos:end].decode()
            pos = (end + 4) & ~3
            node = {"name": name, "props": {}, "parent": stack[-1] if stack else None}
            node["path"] = "/" if not stack else (stack[-1]["path"].rstrip("/") + "/" + name)
            stack.append(node)
            nodes.append(node)
        elif tag == FDT_END_NODE:
            stack.pop()
        elif tag == FDT_PROP:
            length, nameoff = struct.unpack_from(">II", data, pos)
            pos += 8
            value = data[pos:pos + length]
            pos = (pos + length + 3) & ~3
            pend = data.index(b"\0", off_strings + nameoff)
            stack[-1]["props"][data[off_strings + nameoff:pend].decode()] = value
        elif tag == FDT_NOP:
            continue
        elif tag == FDT_END:
            break
        else:
            raise ValueError(f"{path}: bad FDT tag {tag}")
    return nodes


def strings(value):
    return [s.decode(errors="replace") for s in value.split(b"\0") if s]


def enabled(node):
    while node is not None:
        status = node["props"].get("status")
        if status is not None and strings(status)[:1] not in (["okay"], ["ok"]):
            return False
        node = node["parent"]
    return True


def parse_config(path):
    vals = {}
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            m = re.match(r"^(CONFIG_[A-Za-z0-9_]+)=(.*)$", line.strip())
            if m:
                vals[m.group(1)] = m.group(2)
    return vals


class SourceIndex:
    SEARCH = ("arch/arm", "drivers", "sound", "kernel", "fs", "mm", "net")

    def __init__(self, ksrc):
        self.ksrc = ksrc
        self.files = []
        for top in self.SEARCH:
            for root, _dirs, names in os.walk(os.path.join(ksrc, top)):
                if "/arch/" in root and "/arch/arm" not in root:
                    continue
                for name in names:
                    if name.endswith(".c"):
                        self.files.append(os.path.join(root, name))
        self.text = {}
        self.makefiles = {}

    def files_naming(self, compat):
        needle = '"' + compat + '"'
        hits = []
        for path in self.files:
            body = self.text.get(path)
            if body is None:
                try:
                    with open(path, "r", encoding="utf-8", errors="replace") as handle:
                        body = handle.read()
                except OSError:
                    body = ""
                self.text[path] = body
            if needle in body:
                hits.append(path)
        return hits

    def makefile_lines(self, directory):
        if directory not in self.makefiles:
            lines = []
            for name in ("Makefile", "Kbuild"):
                path = os.path.join(directory, name)
                if os.path.exists(path):
                    with open(path, "r", encoding="utf-8", errors="replace") as handle:
                        joined = handle.read().replace("\\\n", " ")
                    lines.extend(joined.splitlines())
            self.makefiles[directory] = lines
        return self.makefiles[directory]

    def symbols_for(self, path, depth=0):
        """Kconfig symbols that build `path` (an object base name inside its directory)."""
        directory, base = os.path.split(path)
        obj = os.path.splitext(base)[0] + ".o"
        syms = set()
        always = False
        for line in self.makefile_lines(directory):
            if not re.search(r"(^|[\s=+])" + re.escape(obj) + r"(\s|$)", line):
                continue
            m = re.match(r"^\s*obj-\$\((CONFIG_[A-Za-z0-9_]+)\)\s*[+:]?=", line)
            if m:
                syms.add(m.group(1))
                continue
            if re.match(r"^\s*obj-y\s*[+:]?=", line):
                always = True
                continue
            m = re.match(r"^\s*([A-Za-z0-9_-]+?)-(?:objs|y|\$\((CONFIG_[A-Za-z0-9_]+)\))\s*[+:]?=", line)
            if m and depth < 3:
                if m.group(2):
                    syms.add(m.group(2))
                inner = self.symbols_for(os.path.join(directory, m.group(1) + ".c"), depth + 1)
                syms |= inner[0]
                always = always or inner[1]
        return syms, always


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--ksrc", required=True)
    ap.add_argument("--dtb", required=True)
    ap.add_argument("--config", action="append", required=True)
    ap.add_argument("--also", action="append", default=[])
    ap.add_argument("--allow-lost", action="append", default=[],
                    help="a compatible whose driver is dropped on purpose (reported, not an error)")
    args = ap.parse_args()
    try:
        nodes = parse_dtb(args.dtb)
        configs = [parse_config(c) for c in args.config]
    except (OSError, ValueError) as exc:
        sys.stderr.write(f"sp16-dt-driver-check: {exc}\n")
        return 2
    idx = SourceIndex(args.ksrc)
    wanted = []
    for node in nodes:
        comp = node["props"].get("compatible")
        if comp is None:
            continue
        on = enabled(node)
        compats = strings(comp)
        if on or any(c in args.also for c in compats):
            wanted.append((node["path"], compats, on))
    print("node\tcompatible\tsymbols\t" + "\t".join(f"built[{i}]" for i in range(len(args.config))))
    regressions = []
    dropped = []
    summary = [0] * len(configs)
    for path, compats, on in wanted:
        found = []
        for compat in compats:
            for src in idx.files_naming(compat):
                syms, always = idx.symbols_for(src)
                found.append((compat, os.path.relpath(src, args.ksrc), syms, always))
            if found:
                break
        if not found:
            print(f"{path}\t{compats[0]}\t(no source names it)\t" + "\t".join("-" for _ in configs))
            continue
        built = []
        for cfg in configs:
            ok = any(always or any(cfg.get(s) == "y" for s in syms) for _c, _src, syms, always in found)
            built.append(ok)
        for i, ok in enumerate(built):
            summary[i] += 1 if ok else 0
        sym_text = ",".join(sorted({s for _c, _src, syms, _a in found for s in syms} | ({"obj-y"} if any(a for *_x, a in found) else set()))) or "?"
        tag = "" if on else " (disabled node, --also)"
        print(f"{path}{tag}\t{found[0][0]}\t{sym_text}\t" + "\t".join("y" if b else "NO" for b in built))
        if built[0] and not all(built) and found[0][0] in args.allow_lost:
            dropped.append(f"{path} ({found[0][0]})")
        elif built[0] and not all(built):
            regressions.append(f"{path} ({found[0][0]}): built in config 0, not in " +
                               ",".join(str(i) for i, b in enumerate(built) if not b))
    print(f"# {len(wanted)} nodes checked; with a built-in driver: " +
          ", ".join(f"config {i} = {n}" for i, n in enumerate(summary)))
    for item in dropped:
        print("# dropped on purpose: " + item)
    if regressions:
        print("# LOST:")
        for item in regressions:
            print("#   " + item)
        return 1
    print("# no node lost its driver")
    return 0


if __name__ == "__main__":
    sys.exit(main())
