#!/usr/bin/env python3
"""Check packaged board images: one zImage, each with its own board's tree appended."""
import argparse
import struct
import sys
from pathlib import Path

# Image name to the board's root compatible. launch-kernel.sh repeats this check on the unit.
BOARDS = {
    "zImage-sp16-dtb": "pioneer,toraiz-sp16",
    "zImage-djs1000-dtb": "pioneer,djs1000",
    "zImage-djs1000-peripherals-dtb": "pioneer,djs1000",
}
ZIMAGE_MAGIC = 0x016F2818
FDT_MAGIC = 0xD00DFEED
MAX_BYTES = 16 * 1024 * 1024  # the loader's limit


def root_compatible(tree):
    """The first compatible string of the root node."""
    struct_off, strings_off = struct.unpack_from(">II", tree, 8)
    offset, depth = struct_off, 0
    while True:
        (token,) = struct.unpack_from(">I", tree, offset)
        offset += 4
        if token == 1:  # begin node
            depth += 1
            if depth > 1:
                break  # root properties come before its children
            offset = (tree.index(b"\0", offset) + 4) & ~3
        elif token == 3:  # property
            length, name_off = struct.unpack_from(">II", tree, offset)
            offset += 8
            start = strings_off + name_off
            if tree[start:tree.index(b"\0", start)] == b"compatible":
                return tree[offset:offset + length].split(b"\0")[0].decode("ascii")
            offset = (offset + length + 3) & ~3
        elif token != 4:  # anything but a no-op ends the properties
            break
    raise ValueError("the device tree names no board")


def split(data, board):
    """Return the zImage part of an appended image after checking both parts."""
    if len(data) > MAX_BYTES:
        raise ValueError(f"larger than the loader's 16 MiB ({len(data)} bytes)")
    if len(data) < 48:
        raise ValueError("too small to be a zImage")
    magic, start, end = struct.unpack_from("<III", data, 36)
    size = end - start
    if magic != ZIMAGE_MAGIC or not 48 <= size <= len(data) - 40:
        raise ValueError("not an ARM zImage with a tree appended")
    tree = data[size:]
    if struct.unpack_from(">II", tree) != (FDT_MAGIC, len(tree)):
        raise ValueError("the appended device tree is damaged")
    found = root_compatible(tree)
    if found != board:
        raise ValueError(f"tree is for {found}, expected {board}")
    return data[:size]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path, nargs="+", help=" or ".join(BOARDS))
    args = parser.parse_args()
    kernels = set()
    for path in args.images:
        try:
            board = BOARDS.get(path.name)
            if board is None:
                raise ValueError("unknown board image name")
            data = path.read_bytes()
            kernels.add(split(data, board))
        except (OSError, ValueError, struct.error) as exc:
            print(f"error: {path}: {exc}", file=sys.stderr)
            return 1
        print(f"{path.name} OK: {board}, {len(data)} bytes")
    if len(kernels) != 1:
        print("error: the board images hold different kernels", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
