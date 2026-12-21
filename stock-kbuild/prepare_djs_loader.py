"""Prepare a private, read-only DJS preflight from a verified stock build."""
import argparse
import hashlib
import json
import struct
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
from check_djs_layout import Dimensions, build_paths, layout, loader_limits, read_report, section
from extract_symvers import SymversError, check_module_abi, load_symvers_file, stock_abi


def loader_profile(args):
    abi = stock_abi("djs1000")
    module = check_module_abi(args.module, args.symvers, abi)
    if module.modinfo_dict().get("sampler_board") != abi.board:
        raise ValueError("module was not built with DJS shutdown support")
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


def prepare(args):
    if args.output.exists() or args.output.is_symlink():
        raise ValueError("choose a new output directory")
    limit, base, ram = loader_limits()
    layout(args, Dimensions(None, None, None), limit, base, ram)
    lookup = section(read_report(args.report), "runtime lookup names only")
    for name in ("setup_mm_for_reboot", "v7_flush_kern_cache_all"):
        matches = [line.split()[1:] for line in lookup if line.split()[0] == name]
        if len(matches) != 1 or matches[0] not in (["T", "visible"], ["t", "visible"]):
            raise ValueError(f"missing or masked stock lookup {name}")

    module, profile = loader_profile(args)
    paths = build_paths(args.build_dir)
    image = paths.zimage.read_bytes() + paths.dtb.read_bytes()
    if len(image) > limit("ZIMAGE_MAX_SIZE"):
        raise ValueError("appended image exceeds the module input limit")
    payloads = {
        "loader.abi": profile,
        "kexec_ram.ko": module,
        "zImage-djs1000-dtb": image,
    }
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        bundle = Path(tmp) / "djs1000"
        bundle.mkdir()
        sums = []
        for name, data in payloads.items():
            (bundle / name).write_bytes(data)
            sums.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
        (bundle / "SHA256SUMS.txt").write_bytes("".join(sums).encode("ascii"))
        bundle.rename(args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("module", "symvers", "manifest", "build-dir", "report", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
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
