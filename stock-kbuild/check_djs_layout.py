#!/usr/bin/env python3
"""Check a proposed DJS copy and decompression layout offline."""
from __future__ import annotations

import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

sys.dont_write_bytecode = True
from extract_symvers import stock_abi

LOADER = Path(__file__).resolve().parents[1] / "loader"
PAGE = 4096
# Device tree name and the USB state it must declare. Apps need the stick.
TREES = {
    "diagnostic": ("imx6q-djs1000.dtb", "disabled"),
    "peripherals": ("imx6q-djs1000-peripherals.dtb", "okay"),
}
RAM_BYTES = 1 << 30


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


def read_report(path: Path) -> list[str]:
    lines = path.read_text(encoding="utf-8").strip().splitlines()
    header = "DJS-1000 stock Linux under bootmenu"
    if not lines or lines[0] not in (header, header + ", Pioneer app stopped"):
        raise ValueError("expected a DJS-1000 bootmenu report")
    if lines[-1] != "==== end" or lines.count("==== end") != 1:
        raise ValueError("incomplete report")
    if lines[0] == header or "==== Pioneer app check" in lines:
        if section(lines, "Pioneer app check") != ["EP113 absent"]:
            raise ValueError("Pioneer app shutdown was not confirmed")
    release = one(section(lines, "/proc/sys/kernel/osrelease"), "release")
    if release != stock_abi("djs1000").release:
        raise ValueError("unsupported DJS stock release")

    return lines


def read_map(lines: list[str]) -> list[Region]:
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
            or ram[1].end - ram[0].start != RAM_BYTES):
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


class Dimensions(NamedTuple):
    image: int
    dtb: int
    kernel: int


class BuildPaths(NamedTuple):
    zimage: Path
    image: Path
    dtb: Path
    system_map: Path


def build_paths(directory, tree="diagnostic"):
    boot = Path(directory) / "arch/arm/boot"
    return BuildPaths(boot / "zImage", boot / "Image", boot / "dts/nxp/imx" / TREES[tree][0],
                      Path(directory) / "System.map")


def build_dimensions(directory, ram_start, limit, tree="diagnostic"):
    paths = build_paths(directory, tree)
    zimage, dtb = paths.zimage, paths.dtb
    data = zimage.read_bytes()
    if len(data) < limit("ZIMAGE_TABLE_OFF") + 4:
        raise ValueError("truncated zImage")
    magic, start, end = struct.unpack_from("<III", data, 36)
    if magic != limit("ZIMAGE_MAGIC") or end - start != len(data):
        raise ValueError("expected a standalone ARM zImage")
    unpacked = zimage_kernel_bytes(data, limit)

    with dtb.open("rb") as stream:
        prefix = stream.read(8)
    if prefix != struct.pack(">II", limit("FDT_MAGIC"), dtb.stat().st_size):
        raise ValueError("invalid DTB header")

    def prop(node, name, kind="s"):
        result = subprocess.run(["fdtget", "-t", kind, str(dtb.resolve()), node, name],
                                capture_output=True, text=True)
        if result.returncode:
            raise ValueError(f"cannot read DTB property {node} {name}")
        return result.stdout.strip()

    if prop("/", "compatible").split() != ["pioneer,djs1000", "fsl,imx6q"]:
        raise ValueError("expected a DJS device tree")
    memory = f"/memory@{ram_start:x}"
    if (prop(memory, "device_type") != "memory"
            or prop(memory, "reg", "x").split() != [f"{ram_start:x}", f"{RAM_BYTES:x}"]):
        raise ValueError("unexpected DJS memory declaration")
    # ARM fdt_check_mem_start can override the PC-derived base on these trees.
    def entries(node, flag):
        result = subprocess.run(["fdtget", flag, str(dtb.resolve()), node],
                                capture_output=True, text=True)
        if result.returncode:
            raise ValueError(f"cannot list DTB entries at {node}")
        return result.stdout.splitlines()

    if ("linux,usable-memory" in entries(memory, "-p")
            or ("chosen" in entries("/", "-l")
                and "linux,usable-memory-range" in entries("/chosen", "-p"))):
        raise ValueError("unexpected usable memory override")
    emmc = prop("/aliases", "mmc0")
    if not emmc.startswith("/") or not emmc.endswith("/mmc@2198000") or prop(emmc, "status") != "disabled":
        raise ValueError("expected disabled DJS eMMC")

    soc = "/" + emmc.split("/")[1]
    if prop(soc + "/nand-controller@112000", "status") != "disabled":
        raise ValueError("expected disabled DJS NAND")

    bus = emmc.rsplit("/", 1)[0]
    for controller, mode in (("usb@2184000", "peripheral"), ("usb@2184200", "host")):
        node = f"{bus}/{controller}"
        if prop(node, "status") != TREES[tree][1] or prop(node, "dr_mode") != mode:
            raise ValueError(f"unexpected USB {mode} state at {node}")

    symbols = paths.system_map.read_text(encoding="utf-8")

    def address(name):
        matches = re.findall(rf"^([\da-fA-F]{{8}})\s+\S\s+{name}$", symbols, re.M)
        return int(one(matches, name), 16)

    footprint = address("_end") - address("_text")
    if not 0 < paths.image.stat().st_size <= footprint:
        raise ValueError("Image size disagrees with the linked kernel span")
    if unpacked != footprint:
        raise ValueError("zImage size table disagrees with the linked kernel span")
    return Dimensions(end - start, dtb.stat().st_size, footprint)


def zimage_kernel_bytes(data, limit):
    # The loader reads the same table before the handoff.
    endian, ext, table = struct.unpack_from("<III", data, limit("ZIMAGE_ENDIAN_OFF"))
    if endian != limit("ZIMAGE_ENDIAN_LE") or ext != limit("ZIMAGE_EXT_MAGIC"):
        raise ValueError("zImage has no size table")
    table_end = table + limit("ZIMAGE_TABLE_BYTES")
    if table % 4 or table < limit("ZIMAGE_TABLE_OFF") + 4 or table_end > len(data):
        raise ValueError("zImage size table out of range")
    count, tag, piggy, bss, text, heap = struct.unpack_from("<6I", data, table)
    if (count * 4 != limit("ZIMAGE_TABLE_BYTES") or tag != limit("ZIMAGE_KRNL_SIZE")
            or piggy < table_end or piggy + 4 > len(data)):
        raise ValueError("unexpected zImage size table")
    # The stock map check uses this exact output address.
    if text != limit("DDR3_MIN_LOAD_ADDR") - limit("STOCK_PHYS_OFFSET"):
        raise ValueError("unexpected kernel text offset")
    # ARM 6.12 reserves MALLOC_SIZE above its stack. Keep the rest of the pad free.
    if heap != limit("ZIMAGE_HEAP_BYTES") or heap >= limit("ZIMAGE_BSS_PAD_BYTES"):
        raise ValueError("invalid decompressor heap")
    image = struct.unpack_from("<I", data, piggy)[0]
    if not image or image + bss > 0xffffffff:
        raise ValueError("invalid kernel span")
    return image + bss


def loader_limits():
    # Resolve the loader's literal limits from this checkout. Fail on format changes.
    header = (LOADER / "kexec_validate.h").read_text(encoding="utf-8")
    source = (LOADER / "kexec_ram.c").read_text(encoding="utf-8")

    def limit(name):
        pattern = rf"^#define SP16_{name}\s+(0x[\da-fA-F]+|\d+)UL?\b"
        return int(one(re.findall(pattern, header + "\n" + source, re.M), name), 0)

    default = r"^static unsigned long load_addr = (0x[\da-fA-F]+)UL;"
    base = int(one(re.findall(default, source, re.M), "default load address"), 0)
    ram_start = limit("STOCK_PHYS_OFFSET")
    return limit, base, ram_start


def layout(args, sizes, limit, base, ram_start):
    if args.build_dir is not None:
        if any(value is not None for value in sizes):
            raise ValueError("choose either --build-dir or manual dimensions")
        sizes = build_dimensions(args.build_dir, ram_start, limit, args.tree)
    elif None in sizes:
        raise ValueError("supply --build-dir or image, DTB and kernel byte counts")
    if not limit("ZIMAGE_MIN_SIZE") <= sizes.image <= limit("ZIMAGE_MAX_SIZE"):
        raise ValueError("zImage size outside loader limits")
    dtb_max = limit("DTB_MAX_SIZE")
    if not limit("DTB_MIN_SIZE") <= sizes.dtb <= dtb_max:
        raise ValueError("DTB size outside loader limits")
    if not 0 <= args.initrd_bytes <= limit("INITRD_MAX_SIZE"):
        raise ValueError("initrd size outside loader limits")
    start = limit("DDR3_MIN_LOAD_ADDR")
    if not 0 < sizes.kernel <= base - start:
        raise ValueError("kernel footprint outside decompression window")
    dtb = min(dtb_max, aligned(sizes.dtb + PAGE))
    size = (aligned(sizes.image) + limit("ZIMAGE_BSS_PAD_BYTES")
            + dtb + aligned(args.initrd_bytes))
    if size > limit("STAGING_MAX_BYTES") or base + size - 1 > limit("DDR3_MAX_LOAD_ADDR"):
        raise ValueError("copy exceeds staging window")
    output = Region("decompression", start, start + sizes.kernel)
    copy = Region("copy", base, base + size)
    check_map(read_map(read_report(args.report)), ram_start, output, copy)
    return output, copy


def add_tree_argument(parser):
    parser.add_argument("--tree", choices=TREES, default="diagnostic",
                        help="DJS device tree to use, apps need peripherals")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path, nargs="?")
    parser.add_argument("--measure-build", type=Path, help="print dimensions without a stock report")
    parser.add_argument("--build-dir", type=Path, help="ARM kernel output directory")
    parser.add_argument("--image-bytes", type=int, help="compressed zImage without DTB")
    parser.add_argument("--dtb-bytes", type=int)
    parser.add_argument("--initrd-bytes", type=int, help="separate initrd only")
    parser.add_argument("--kernel-bytes", type=int, help="uncompressed footprint including BSS")
    add_tree_argument(parser)
    args = parser.parse_args()
    try:
        limit, base, ram_start = loader_limits()
        sizes = Dimensions(args.image_bytes, args.dtb_bytes, args.kernel_bytes)
        if args.measure_build is not None:
            if any(value is not None for value in (args.report, args.build_dir, args.initrd_bytes, *sizes)):
                parser.error("--measure-build takes only the build directory")
            measured = build_dimensions(args.measure_build, ram_start, limit, args.tree)
            print(f"--image-bytes {measured.image} --dtb-bytes {measured.dtb} --kernel-bytes {measured.kernel}")
            return 0
        if args.report is None:
            parser.error("supply a stock report or use --measure-build")
        if args.initrd_bytes is None:
            args.initrd_bytes = 0
        output, copy = layout(args, sizes, limit, base, ram_start)
    except (OSError, ValueError) as exc:
        print(f"Rejected layout: {exc}", file=sys.stderr)
        return 1
    for item in (output, copy):
        print(f"{item.name} [{item.start:#010x}, {item.end:#010x})")
    print("Static ranges fit. Runtime handoff remains unverified.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
