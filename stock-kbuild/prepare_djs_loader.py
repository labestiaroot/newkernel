"""Prepare a private, read-only DJS preflight from a verified stock build."""
import argparse
import hashlib
import json
import struct
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
from check_djs_layout import Dimensions, add_tree_argument, build_paths, layout, loader_limits, read_report, section
from extract_symvers import SymversError, check_module_abi, load_symvers_file, stock_abi


def loader_profile(args):
    abi = stock_abi("djs1000")
    module = check_module_abi(args.module, args.symvers, abi)
    metadata = module.modinfo_dict()
    if metadata.get("sampler_board") != abi.board:
        raise ValueError("module was not built with DJS shutdown support")
    if metadata.get("djs_handoff") != "blocked":
        raise ValueError("DJS preflight requires a module with handoff blocked")
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    if manifest["board"] != abi.board or manifest["vermagic"].rstrip() != abi.vermagic.rstrip():
        raise ValueError("stock export manifest belongs to another board or release")

    # Compare the complete export set before deriving the live text checks.
    symbols = {entry["name"]: entry for entry in manifest["symbols"]}
    table = load_symvers_file(args.symvers)
    if (len(symbols) != len(manifest["symbols"]) or
            {k: int(v["crcHex"], 16) for k, v in symbols.items()} != table):
        raise ValueError("stock export manifest and Module.symvers disagree")
    versions = module.versions_entries()
    if len(dict(versions)) != len(versions) or "module_layout" not in dict(versions):
        raise ValueError("incomplete or ambiguous loader symbol versions")

    rows = [f"release {abi.release}"]
    for name in ("printk", "kallsyms_lookup_name", "__kmalloc"):
        offset = int(symbols[name]["vmlinuxOffset"], 16)
        if not 0 < offset < 1 << 31 or offset % 4:
            raise ValueError(f"invalid ARM text offset for {name}")
        rows.append(f"offset {name} {offset}")
    return module.data, ("\n".join(rows) + "\n").encode("ascii")


def static_program(path):
    """The stock userland has no matching libc, so the program must be static."""
    data = path.read_bytes()
    if data[:6] != b"\x7fELF\x01\x01":
        raise ValueError("the mute tool is not a 32-bit little-endian program")
    kind, machine = struct.unpack_from("<HH", data, 16)
    offset = struct.unpack_from("<I", data, 28)[0]
    size, count = struct.unpack_from("<HH", data, 42)
    segments = [struct.unpack_from("<I", data, offset + i * size)[0] for i in range(count)]
    if (kind, machine) != (2, 40) or 1 not in segments or 3 in segments:
        raise ValueError("the mute tool is not a static ARM program")
    return data


def prepare(args):
    if args.output.exists() or args.output.is_symlink():
        raise ValueError("choose a new output directory")
    limit, base, ram = loader_limits()
    layout(args, Dimensions(None, None, None), limit, base, ram)
    report = read_report(args.report)
    lookup = section(report, "runtime lookup names only")
    for name in ("setup_mm_for_reboot", "v7_flush_kern_cache_all"):
        matches = [line.split()[1:] for line in lookup if line.split()[0] == name]
        if len(matches) != 1 or matches[0] not in (["T", "visible"], ["t", "visible"]):
            raise ValueError(f"missing or masked stock lookup {name}")

    module, profile = loader_profile(args)
    # Older captures contain only lookup visibility. The launcher always
    # checks live offsets again, even when the captured values match.
    marker = "runtime text offsets"
    if "==== " + marker in report:
        observed = section(report, marker)
        if not observed or observed == ["unavailable"]:
            raise ValueError("stock text offsets were not captured")
        expected = profile.decode("ascii").splitlines()[1:]
        if sorted(observed) != sorted(expected):
            raise ValueError("stock text offsets disagree with the loader profile")
    else:
        print("Warning: no captured text offsets. Live verification required.", file=sys.stderr)
    paths = build_paths(args.build_dir, args.tree)
    image = paths.zimage.read_bytes() + paths.dtb.read_bytes()
    if len(image) > limit("ZIMAGE_MAX_SIZE"):
        raise ValueError("appended image exceeds the module input limit")
    payloads = {
        "loader.abi": profile,
        "kexec_ram.ko": module,
        "panel-mute": static_program(args.mute_tool),
        "zImage-djs1000-dtb": image,
    }
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        bundle = Path(tmp) / "djs1000"
        bundle.mkdir()
        sums = []
        for name, data in payloads.items():
            (bundle / name).write_bytes(data)
            (bundle / name).chmod(0o755 if name == "panel-mute" else 0o644)
            sums.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
        (bundle / "SHA256SUMS.txt").write_bytes("".join(sums).encode("ascii"))
        bundle.rename(args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("module", "mute-tool", "symvers", "manifest", "build-dir", "report", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    add_tree_argument(parser)
    parser.set_defaults(initrd_bytes=0)
    args = parser.parse_args()
    try:
        prepare(args)
    except (OSError, ValueError, KeyError, AttributeError, TypeError, struct.error, SymversError) as exc:
        print(f"Rejected DJS preflight: {exc}", file=sys.stderr)
        return 1
    print("DJS preflight files prepared. Live handoff remains disabled.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
