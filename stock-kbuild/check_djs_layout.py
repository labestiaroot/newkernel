#!/usr/bin/env python3
"""Check a proposed DJS copy and decompression layout offline."""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import NamedTuple

sys.dont_write_bytecode = True
from extract_symvers import stock_abi

LOADER = Path(__file__).resolve().parents[1] / "loader"
PAGE = 4096
# LOADER-ABI-CONTRACT section 3 ends staging at the trampoline boundary.
STAGING_BYTES = 64 * 1024 * 1024


class Region(NamedTuple):
    name: str
    start: int
    end: int  # exclusive

    def contains(self, other: Region) -> bool:
        return self.start <= other.start and other.end <= self.end

    def overlaps(self, other: Region) -> bool:
        return self.start < other.end and other.start < self.end


def one(items, label):
    if len(items) != 1:
        raise ValueError(f"expected exactly one {label}")
    return items[0]


def section(lines, name):
    marker = "==== " + name
    index = one([i for i, line in enumerate(lines) if line == marker], name)
    result = []
    for line in lines[index + 1:]:
        if line.startswith("==== "):
            break
        if line.strip():
            result.append(line.strip())
    return result


def read_map(path: Path) -> list[Region]:
    lines = path.read_text(encoding="utf-8").strip().splitlines()
    if not lines or lines[0] != "DJS-1000 stock Linux under bootmenu, Pioneer app stopped":
        raise ValueError("expected a DJS-1000 bootmenu report")
    if lines[-1] != "==== end" or lines.count("==== end") != 1:
        raise ValueError("incomplete report")
    release = one(section(lines, "/proc/sys/kernel/osrelease"), "release")
    if release != stock_abi("djs1000").release:
        raise ValueError("unsupported DJS stock release")

    fb = one([line for line in lines if line.startswith("fb0 ")], "fb0 record")
    match = re.fullmatch(r"fb0 smem_start=(0x[\da-fA-F]+) smem_len=(\d+) line_length=(\d+)", fb)
    if not match:
        raise ValueError("missing framebuffer metadata")
    start, size, stride = (int(s, 0) for s in match.groups())
    if not 0 < stride <= size or start == 0 or start + size > 2**32:
        raise ValueError("invalid framebuffer range")
    regions = [Region("fb0", start, start + size)]
    for line in section(lines, "/proc/iomem"):
        match = re.fullmatch(r"([\da-fA-F]{8})-([\da-fA-F]{8})\s*:\s*(.+)", line)
        if not match:
            raise ValueError("malformed iomem entry")
        first, last, name = match.groups()
        region = Region(name, int(first, 16), int(last, 16) + 1)
        if region.start >= region.end:
            raise ValueError("reversed iomem range")
        regions.append(region)
    return regions


def check_map(regions, ram_start, output, copy):
    def named(name):
        return one([r for r in regions if r.name == name], name)

    ram = sorted((r for r in regions if r.name == "System RAM"), key=lambda r: r.start)
    gpu = named("galcore managed memory")
    if (len(ram) != 2 or ram[0].start != ram_start or ram[0].end != gpu.start or gpu.end != ram[1].start
            or ram[1].end - ram[0].start != 1 << 30):
        raise ValueError("unexpected DJS RAM or GPU map")
    live = [named("Kernel text"), named("Kernel data"), named("fb0")]
    for item in live + [output, copy]:
        if not any(bank.contains(item) for bank in ram):
            raise ValueError(f"{item.name} outside System RAM")
    for i, item in enumerate(live):
        if any(item.overlaps(r) for r in live[:i]):
            raise ValueError(f"conflicting live range for {item.name}")
    for region in regions:
        if region.name == "System RAM":
            continue
        if copy.overlaps(region):
            raise ValueError(f"copy overlaps {region.name}")
        # Stock text and data expire only after control leaves the old kernel.
        if region.name not in ("Kernel text", "Kernel data") and output.overlaps(region):
            raise ValueError(f"decompression overlaps {region.name}")


def aligned(size):
    return (size + PAGE - 1) // PAGE * PAGE


def layout(args):
    # Resolve the loader's literal limits from this checkout. Fail on format changes.
    header = (LOADER / "kexec_validate.h").read_text(encoding="utf-8")
    source = (LOADER / "kexec_ram.c").read_text(encoding="utf-8")

    def limit(name, text=header):
        pattern = rf"^#define SP16_{name}\s+(0x[\da-fA-F]+|\d+)UL?\b"
        return int(one(re.findall(pattern, text, re.M), name), 0)

    default = r"^static unsigned long load_addr = (0x[\da-fA-F]+)UL;"
    base = int(one(re.findall(default, source, re.M), "default load address"), 0)
    if not limit("ZIMAGE_MIN_SIZE") <= args.image_bytes <= limit("ZIMAGE_MAX_SIZE"):
        raise ValueError("zImage size outside loader limits")
    dtb_max = limit("DTB_MAX_SIZE")
    if not limit("DTB_MIN_SIZE") <= args.dtb_bytes <= dtb_max:
        raise ValueError("DTB size outside loader limits")
    if not 0 <= args.initrd_bytes <= limit("INITRD_MAX_SIZE"):
        raise ValueError("initrd size outside loader limits")
    start = limit("DDR3_MIN_LOAD_ADDR")
    if not 0 < args.kernel_bytes <= base - start:
        raise ValueError("kernel footprint outside decompression window")
    dtb = min(dtb_max, aligned(args.dtb_bytes + PAGE))
    size = (aligned(args.image_bytes) + limit("ZIMAGE_BSS_PAD_BYTES", source)
            + dtb + aligned(args.initrd_bytes))
    if size > STAGING_BYTES or base + size - 1 > limit("DDR3_MAX_LOAD_ADDR"):
        raise ValueError("copy exceeds staging window")
    output = Region("decompression", start, start + args.kernel_bytes)
    copy = Region("copy", base, base + size)
    check_map(read_map(args.report), limit("STOCK_PHYS_OFFSET", source), output, copy)
    return output, copy


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--image-bytes", type=int, required=True, help="compressed zImage without DTB")
    parser.add_argument("--dtb-bytes", type=int, required=True)
    parser.add_argument("--initrd-bytes", type=int, default=0, help="separate initrd only")
    parser.add_argument("--kernel-bytes", type=int, required=True, help="uncompressed footprint including BSS")
    args = parser.parse_args()
    try:
        output, copy = layout(args)
    except (OSError, ValueError) as exc:
        print(f"Rejected layout: {exc}", file=sys.stderr)
        return 1
    for item in (output, copy):
        print(f"{item.name} [{item.start:#010x}, {item.end:#010x})")
    print("Static ranges fit. Runtime handoff remains unverified.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
