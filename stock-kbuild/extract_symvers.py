#!/usr/bin/env python3
"""Deterministic Module.symvers extractor and ARMv7 ABI validator for stock 3.0.101.

Extracts exported kernel symbols and their CONFIG_MODVERSIONS CRCs directly from
a stock U-Boot uImage (uncompressed piggy Image) + kallsyms symbol map, cross-
verifies stock .ko modules for the selected board, and validates out-of-tree .ko binary ABI
parity (ELF32 ARM EABI5 soft-float, vermagic, struct module layout, __versions).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import secrets
import struct
import sys
import time
import zlib
from pathlib import Path
from typing import NamedTuple

UIMAGE_MAGIC = 0x27051956
UIMAGE_HEADER_SIZE = 64

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFDATA2LSB = 1
ET_REL = 1
EM_ARM = 40
EF_ARM_EABI_MASK = 0xFF000000
EF_ARM_EABI_VER5 = 0x05000000
EF_ARM_ABI_FLOAT_HARD = 0x00000400
SHN_UNDEF = 0
SHN_ABS = 0xFFF1
SHT_SYMTAB = 2
SHT_RELA = 4
SHT_REL = 9
SHF_ALLOC = 0x2
STB_WEAK = 2
R_ARM_ABS32 = 2
# What apply_relocate() in arch/arm/kernel/module.c of 3.0.101 handles in ARM
# code: NONE, PC24, ABS32, CALL, JUMP24, V4BX, PREL31, MOVW_ABS_NC, MOVT_ABS.
# insmod refuses a module with any other type.
STOCK_RELOC_TYPES = frozenset((0, 1, 2, 28, 29, 40, 42, 43, 44))

THIS_MODULE_SIZE = 0x140
INIT_MODULE_OFFSET = 0x0BC
CLEANUP_MODULE_OFFSET = 0x138

STOCK_DIR = Path(__file__).resolve().parent
LOCK = json.loads((STOCK_DIR / "upstream-ref.lock.json").read_text(encoding="utf-8"))
DEFAULT_BOARD = "sp16"


class StockABI(NamedTuple):
    board: str
    release: str
    minimum_modules: int

    @property
    def vermagic(self) -> str:
        # The kernel includes a trailing space in the module metadata.
        return self.release + " " + LOCK["vermagic"].split(" ", 1)[1] + " "


def stock_abi(board: str) -> StockABI:
    profile = LOCK["boards"][board]
    release = LOCK["vermagic"].split(" ", 1)[0] + profile["releaseSuffix"]
    return StockABI(board, release, profile["minimumModules"])


REQUIRED_KALLSYMS = (
    "_stext",
    "__start___ksymtab",
    "__stop___ksymtab",
    "__start___ksymtab_gpl",
    "__stop___ksymtab_gpl",
    "__start___kcrctab",
    "__stop___kcrctab",
    "__start___kcrctab_gpl",
    "__stop___kcrctab_gpl",
)

PAGE_OFFSET_DEFAULT = "0x80000000"


class SymversError(RuntimeError):
    """Raised when extraction, parsing, or ABI verification fails."""


def atomic_write_bytes(dest: Path, payload: bytes) -> None:
    """Write bytes atomically with fsync and Windows-safe os.replace retries."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp_name = f".{dest.name}.tmp-{os.getpid()}-{secrets.token_hex(4)}"
    tmp_path = dest.parent / tmp_name
    try:
        with tmp_path.open("wb") as handle:
            handle.write(payload)
            handle.flush()
            os.fsync(handle.fileno())

        last_exc: OSError | None = None
        for attempt in range(5):
            try:
                os.replace(tmp_path, dest)
                return
            except OSError as exc:
                last_exc = exc
                if attempt < 4:
                    time.sleep(0.02 * (2 ** attempt))
        assert last_exc is not None
        raise last_exc
    finally:
        if tmp_path.exists():
            try:
                tmp_path.unlink()
            except OSError:
                pass


def decompress_uimage_payload(uimage_bytes: bytes) -> bytes:
    """Validate mkimage header and decompress the embedded gzipped vmlinux Image."""
    if len(uimage_bytes) < UIMAGE_HEADER_SIZE:
        raise SymversError(
            f"uImage too small ({len(uimage_bytes)} B < {UIMAGE_HEADER_SIZE} B)"
        )

    magic, _hcrc, _time, ih_size, _load, _ep, ih_dcrc = struct.unpack_from(
        ">7I", uimage_bytes, 0
    )
    if magic != UIMAGE_MAGIC:
        raise SymversError(
            f"Invalid mkimage magic: 0x{magic:08x} (expected 0x{UIMAGE_MAGIC:08x})"
        )
    if ih_size == 0 or UIMAGE_HEADER_SIZE + ih_size > len(uimage_bytes):
        raise SymversError(
            f"Invalid mkimage payload size {ih_size} for total {len(uimage_bytes)} B"
        )

    zimage = uimage_bytes[UIMAGE_HEADER_SIZE : UIMAGE_HEADER_SIZE + ih_size]
    if ih_dcrc != 0:
        actual_dcrc = zlib.crc32(zimage) & 0xFFFFFFFF
        if actual_dcrc != ih_dcrc:
            raise SymversError(
                f"uImage data CRC mismatch: 0x{actual_dcrc:08x} != 0x{ih_dcrc:08x}"
            )

    candidates: list[bytes] = []
    pos = 0
    while True:
        idx = zimage.find(b"\x1f\x8b\x08", pos)
        if idx < 0:
            break
        try:
            decomp = zlib.decompressobj(16 + zlib.MAX_WBITS)
            out = decomp.decompress(zimage[idx:])
            out += decomp.flush()
            if decomp.eof and len(out) > 0:
                candidates.append(out)
        except zlib.error:
            pass
        pos = idx + 1

    if not candidates:
        raise SymversError("No valid gzip-compressed vmlinux Image stream found in uImage")

    return max(candidates, key=len)


def parse_kallsyms(
    kallsyms_path: Path, overrides: dict[str, int] | None = None
) -> dict[str, int]:
    """Parse symbol addresses from kallsyms.txt and apply optional overrides."""
    if not kallsyms_path.is_file():
        raise SymversError(f"kallsyms file not found: {kallsyms_path}")

    symbols: dict[str, int] = {}
    text = kallsyms_path.read_text(encoding="utf-8", errors="replace")
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) < 3:
            continue
        try:
            addr = int(parts[0], 16)
        except ValueError as exc:
            raise SymversError(
                f"Invalid hex address on kallsyms line {lineno}: {parts[0]!r}"
            ) from exc
        symbols[parts[2]] = addr

    if overrides:
        symbols.update(overrides)

    missing = [name for name in REQUIRED_KALLSYMS if name not in symbols]
    if missing:
        raise SymversError(
            f"Missing required symbols in kallsyms: {', '.join(missing)}"
        )
    return symbols


def _extract_table(
    image: bytes,
    stext: int,
    ks_start: int,
    ks_stop: int,
    kc_start: int,
    kc_stop: int,
    export_type: str,
) -> list[dict[str, object]]:
    if ks_stop < ks_start or kc_stop < kc_start:
        raise SymversError(f"Inverted table bounds for {export_type}")
    ks_bytes = ks_stop - ks_start
    kc_bytes = kc_stop - kc_start
    if ks_bytes % 8 != 0:
        raise SymversError(f"{export_type} ksymtab size {ks_bytes} not a multiple of 8")
    if kc_bytes % 4 != 0:
        raise SymversError(f"{export_type} kcrctab size {kc_bytes} not a multiple of 4")

    count = ks_bytes // 8
    if kc_bytes // 4 != count:
        raise SymversError(
            f"{export_type} entry count mismatch: ksymtab={count}, kcrctab={kc_bytes // 4}"
        )

    ks_off = ks_start - stext
    kc_off = kc_start - stext
    if ks_off < 0 or ks_off + ks_bytes > len(image):
        raise SymversError(
            f"{export_type} ksymtab range [0x{ks_off:x}, 0x{ks_off + ks_bytes:x}) out of Image bounds ({len(image)})"
        )
    if kc_off < 0 or kc_off + kc_bytes > len(image):
        raise SymversError(
            f"{export_type} kcrctab range [0x{kc_off:x}, 0x{kc_off + kc_bytes:x}) out of Image bounds ({len(image)})"
        )

    entries: list[dict[str, object]] = []
    for idx in range(count):
        val_va, name_va = struct.unpack_from("<II", image, ks_off + idx * 8)
        (crc,) = struct.unpack_from("<I", image, kc_off + idx * 4)
        name_off = name_va - stext
        if name_off < 0 or name_off >= len(image):
            raise SymversError(
                f"{export_type}[{idx}] name VA 0x{name_va:08x} out of Image bounds"
            )
        nul = image.find(b"\x00", name_off)
        if nul < 0 or nul == name_off:
            raise SymversError(
                f"{export_type}[{idx}] missing or empty symbol name at offset 0x{name_off:x}"
            )
        try:
            name = image[name_off:nul].decode("ascii")
        except UnicodeDecodeError as exc:
            raise SymversError(
                f"{export_type}[{idx}] non-ASCII symbol name at offset 0x{name_off:x}"
            ) from exc

        vmlinux_off = val_va - stext if val_va >= stext else val_va
        entries.append(
            {
                "name": name,
                "crc": crc,
                "crcHex": f"0x{crc:08x}",
                "exportType": export_type,
                "vmlinuxOffset": f"0x{vmlinux_off:08x}",
            }
        )
    return entries


def extract_vmlinux_symbols(
    image: bytes, ksyms: dict[str, int]
) -> list[dict[str, object]]:
    """Extract EXPORT_SYMBOL and EXPORT_SYMBOL_GPL records from Image."""
    stext = ksyms["_stext"]
    entries = _extract_table(
        image,
        stext,
        ksyms["__start___ksymtab"],
        ksyms["__stop___ksymtab"],
        ksyms["__start___kcrctab"],
        ksyms["__stop___kcrctab"],
        "EXPORT_SYMBOL",
    )
    entries.extend(
        _extract_table(
            image,
            stext,
            ksyms["__start___ksymtab_gpl"],
            ksyms["__stop___ksymtab_gpl"],
            ksyms["__start___kcrctab_gpl"],
            ksyms["__stop___kcrctab_gpl"],
            "EXPORT_SYMBOL_GPL",
        )
    )
    return entries


class Elf32ArmModule:
    """Minimal pure-Python ELF32-ARM relocatable kernel module (.ko) parser."""

    def __init__(self, data: bytes, label: str) -> None:
        self.data = data
        self.label = label
        if len(data) < 52:
            raise SymversError(f"{label}: ELF file too small ({len(data)} B)")
        if data[:4] != ELF_MAGIC:
            raise SymversError(f"{label}: invalid ELF magic")
        if data[4] != ELFCLASS32 or data[5] != ELFDATA2LSB:
            raise SymversError(f"{label}: not ELF32 little-endian")

        (
            self.e_type,
            self.e_machine,
            _e_version,
            _e_entry,
            _e_phoff,
            e_shoff,
            self.e_flags,
            _e_ehsize,
            _e_phentsize,
            _e_phnum,
            e_shentsize,
            e_shnum,
            e_shstrndx,
        ) = struct.unpack_from("<HHIIIIIHHHHHH", data, 16)

        if self.e_type != ET_REL:
            raise SymversError(f"{label}: ELF type {self.e_type} != ET_REL ({ET_REL})")
        if self.e_machine != EM_ARM:
            raise SymversError(f"{label}: e_machine {self.e_machine} != EM_ARM ({EM_ARM})")
        if (self.e_flags & EF_ARM_EABI_MASK) != EF_ARM_EABI_VER5:
            raise SymversError(
                f"{label}: e_flags 0x{self.e_flags:08x} is not ARM EABI5"
            )
        if self.e_flags & EF_ARM_ABI_FLOAT_HARD:
            raise SymversError(
                f"{label}: e_flags 0x{self.e_flags:08x} sets EF_ARM_ABI_FLOAT_HARD"
            )
        if e_shentsize < 40 or e_shnum == 0 or e_shstrndx >= e_shnum:
            raise SymversError(f"{label}: invalid section header table metadata")
        if e_shoff + e_shentsize * e_shnum > len(data):
            raise SymversError(f"{label}: section header table exceeds file size")

        self.shdrs: list[tuple[int, ...]] = []
        for idx in range(e_shnum):
            sh = struct.unpack_from("<10I", data, e_shoff + idx * e_shentsize)
            sh_type, sh_offset, sh_size = sh[1], sh[4], sh[5]
            if sh_type != 8 and sh_offset + sh_size > len(data):  # SHT_NOBITS == 8
                raise SymversError(
                    f"{label}: section {idx} exceeds file size"
                )
            self.shdrs.append(sh)

        shstr_sh = self.shdrs[e_shstrndx]
        shstr = data[shstr_sh[4] : shstr_sh[4] + shstr_sh[5]]
        self.sections: dict[str, tuple[int, tuple[int, ...]]] = {}
        for idx, sh in enumerate(self.shdrs):
            name_off = sh[0]
            if name_off >= len(shstr):
                raise SymversError(f"{label}: section {idx} name offset out of bounds")
            nul = shstr.find(b"\x00", name_off)
            sname = (
                shstr[name_off:nul] if nul >= 0 else shstr[name_off:]
            ).decode("ascii", errors="replace")
            self.sections[sname] = (idx, sh)

    def section_bytes(self, name: str) -> bytes:
        if name not in self.sections:
            raise SymversError(f"{self.label}: missing required section {name!r}")
        sh = self.sections[name][1]
        return self.data[sh[4] : sh[4] + sh[5]]

    def modinfo_dict(self) -> dict[str, str]:
        raw = self.section_bytes(".modinfo")
        info: dict[str, str] = {}
        for item in raw.split(b"\x00"):
            if not item or b"=" not in item:
                continue
            key_b, val_b = item.split(b"=", 1)
            info[key_b.decode("ascii", errors="replace")] = val_b.decode(
                "ascii", errors="replace"
            )
        return info

    def versions_entries(self) -> list[tuple[str, int]]:
        raw = self.section_bytes("__versions")
        if len(raw) == 0 or len(raw) % 64 != 0:
            raise SymversError(
                f"{self.label}: __versions size {len(raw)} invalid (must be non-empty multiple of 64)"
            )
        entries: list[tuple[str, int]] = []
        for off in range(0, len(raw), 64):
            crc, name_b = struct.unpack_from("<I60s", raw, off)
            name = name_b.split(b"\x00", 1)[0].decode("ascii", errors="replace")
            if not name:
                raise SymversError(
                    f"{self.label}: empty symbol name in __versions at offset 0x{off:x}"
                )
            entries.append((name, crc))
        return entries

    def this_module_size(self) -> int:
        if ".gnu.linkonce.this_module" not in self.sections:
            raise SymversError(
                f"{self.label}: missing .gnu.linkonce.this_module section"
            )
        return self.sections[".gnu.linkonce.this_module"][1][5]

    def this_module_relocs(self) -> list[tuple[int, int, str]]:
        rel_name = ".rel.gnu.linkonce.this_module"
        if rel_name not in self.sections:
            return []
        rsh = self.sections[rel_name][1]
        sym_idx_sh = rsh[6]
        if sym_idx_sh >= len(self.shdrs):
            raise SymversError(f"{self.label}: invalid symtab link in {rel_name}")
        sym_sh = self.shdrs[sym_idx_sh]
        str_idx_sh = sym_sh[6]
        if str_idx_sh >= len(self.shdrs):
            raise SymversError(f"{self.label}: invalid strtab link in symtab")
        str_sh = self.shdrs[str_idx_sh]
        strtab = self.data[str_sh[4] : str_sh[4] + str_sh[5]]

        rel_off, rel_size = rsh[4], rsh[5]
        if rel_size % 8 != 0:
            raise SymversError(f"{self.label}: {rel_name} size {rel_size} not multiple of 8")
        sym_off, sym_size = sym_sh[4], sym_sh[5]
        relocs: list[tuple[int, int, str]] = []
        for off in range(rel_off, rel_off + rel_size, 8):
            r_offset, r_info = struct.unpack_from("<II", self.data, off)
            sym_idx = r_info >> 8
            rtype = r_info & 0xFF
            if sym_idx * 16 + 16 > sym_size:
                raise SymversError(f"{self.label}: relocation symbol index {sym_idx} out of range")
            (st_name,) = struct.unpack_from("<I", self.data, sym_off + sym_idx * 16)
            nul = strtab.find(b"\x00", st_name)
            sym_name = (
                strtab[st_name:nul] if nul >= 0 else strtab[st_name:]
            ).decode("ascii", errors="replace")
            relocs.append((r_offset, rtype, sym_name))
        return relocs

    def loaded_reloc_types(self) -> dict[int, int]:
        """Count relocation types in the sections that insmod loads."""
        counts: dict[int, int] = {}
        for idx, sh in enumerate(self.shdrs):
            if sh[1] not in (SHT_REL, SHT_RELA):
                continue
            if sh[7] >= len(self.shdrs):
                raise SymversError(f"{self.label}: section {idx}: invalid relocation target")
            if not self.shdrs[sh[7]][2] & SHF_ALLOC:
                continue
            if sh[1] == SHT_RELA:
                raise SymversError(f"{self.label}: section {idx}: ARM modules use REL, not RELA")
            if sh[5] % 8 != 0:
                raise SymversError(f"{self.label}: section {idx}: relocation size {sh[5]} not multiple of 8")
            for off in range(sh[4], sh[4] + sh[5], 8):
                rtype = struct.unpack_from("<I", self.data, off + 4)[0] & 0xFF
                counts[rtype] = counts.get(rtype, 0) + 1
        return counts

    def undefined_symbols(self) -> list[str]:
        """Return the names insmod has to find in the kernel (weak ones may miss)."""
        names: list[str] = []
        for sh in self.shdrs:
            if sh[1] != SHT_SYMTAB:
                continue
            str_sh = self.shdrs[sh[6]]
            strtab = self.data[str_sh[4] : str_sh[4] + str_sh[5]]
            for off in range(sh[4] + 16, sh[4] + sh[5], 16):
                st_name, _value, _size, st_info, _other, st_shndx = struct.unpack_from(
                    "<IIIBBH", self.data, off
                )
                if st_shndx != SHN_UNDEF or st_info >> 4 == STB_WEAK:
                    continue
                nul = strtab.find(b"\x00", st_name)
                name = strtab[st_name:nul] if nul >= 0 else strtab[st_name:]
                names.append(name.decode("ascii", errors="replace"))
        return names

    def exported_crc_symbols(self) -> dict[str, int]:
        """Return __crc_<symbol> SHN_ABS values exported by this module."""
        if ".symtab" not in self.sections:
            return {}
        sym_sh = self.sections[".symtab"][1]
        str_sh = self.shdrs[sym_sh[6]]
        strtab = self.data[str_sh[4] : str_sh[4] + str_sh[5]]
        sym_off, sym_size = sym_sh[4], sym_sh[5]
        exports: dict[str, int] = {}
        for off in range(sym_off, sym_off + sym_size, 16):
            st_name, st_value, _st_size, _st_info, _st_other, st_shndx = struct.unpack_from(
                "<IIIBBH", self.data, off
            )
            if st_shndx != SHN_ABS:
                continue
            nul = strtab.find(b"\x00", st_name)
            name = (strtab[st_name:nul] if nul >= 0 else strtab[st_name:]).decode(
                "ascii", errors="replace"
            )
            if name.startswith("__crc_"):
                exports[name[6:]] = st_value
        return exports


def verify_stock_ko_directory(
    ko_dir: Path, vmlinux_crcs: dict[str, int], abi: StockABI
) -> list[dict[str, object]]:
    """Verify all stock .ko modules recursively against extracted CRCs and vermagic."""
    if not ko_dir.is_dir():
        raise SymversError(f"Stock .ko directory not found: {ko_dir}")

    ko_paths = sorted(ko_dir.rglob("*.ko"), key=lambda p: p.name)
    count = len({p.name for p in ko_paths})
    if count < abi.minimum_modules:
        raise SymversError(
            f"Found {count} distinct .ko files in {ko_dir}, require >= {abi.minimum_modules}"
        )

    parsed_modules: list[tuple[Path, bytes, Elf32ArmModule]] = []
    module_export_crcs: dict[str, int] = {}
    for ko_path in ko_paths:
        ko_bytes = ko_path.read_bytes()
        elf = Elf32ArmModule(ko_bytes, ko_path.name)
        parsed_modules.append((ko_path, ko_bytes, elf))
        for sym_name, crc in elf.exported_crc_symbols().items():
            if sym_name in module_export_crcs and module_export_crcs[sym_name] != crc:
                raise SymversError(
                    f"Conflicting module export CRC for {sym_name}: 0x{crc:08x}"
                )
            module_export_crcs[sym_name] = crc

    combined_crcs = dict(module_export_crcs)
    combined_crcs.update(vmlinux_crcs)

    verified_reports: list[dict[str, object]] = []
    failures: list[str] = []
    for ko_path, ko_bytes, elf in parsed_modules:
        modinfo = elf.modinfo_dict()
        raw_vermagic = modinfo.get("vermagic", "")
        if raw_vermagic != abi.vermagic:
            failures.append(
                f"{ko_path.name}: vermagic {raw_vermagic!r} != {abi.vermagic!r}"
            )

        matched = 0
        missing = 0
        mismatches = 0
        for sym_name, mod_crc in elf.versions_entries():
            expected_crc = combined_crcs.get(sym_name)
            if expected_crc is None:
                missing += 1
                failures.append(f"{ko_path.name}: missing symbol {sym_name}")
            elif expected_crc != mod_crc:
                mismatches += 1
                failures.append(
                    f"{ko_path.name}: CRC mismatch for {sym_name}: ko=0x{mod_crc:08x} != symvers=0x{expected_crc:08x}"
                )
            else:
                matched += 1

        verified_reports.append(
            {
                "filename": ko_path.name,
                "sha256": hashlib.sha256(ko_bytes).hexdigest(),
                "vermagic": raw_vermagic.rstrip(),
                "matchedSymbols": matched,
                "missingSymbols": missing,
                "crcMismatches": mismatches,
            }
        )

    if failures:
        raise SymversError(
            "Stock module verification failed:\n  " + "\n  ".join(failures)
        )
    return verified_reports


def load_symvers_file(symvers_path: Path) -> dict[str, int]:
    """Load symbol -> CRC32 mapping from a Kbuild Module.symvers file."""
    if not symvers_path.is_file():
        raise SymversError(f"Module.symvers not found: {symvers_path}")
    crcs: dict[str, int] = {}
    for lineno, raw_line in enumerate(
        symvers_path.read_text(encoding="utf-8").splitlines(), start=1
    ):
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split("\t")
        if len(parts) != 4:
            raise SymversError(
                f"Malformed Module.symvers line {lineno}: expected 4 tab-separated columns"
            )
        try:
            crc = int(parts[0], 16)
        except ValueError as exc:
            raise SymversError(
                f"Invalid CRC hex on Module.symvers line {lineno}: {parts[0]!r}"
            ) from exc
        crcs[parts[1]] = crc
    return crcs


def check_module_abi(ko_path: Path, symvers_path: Path, abi: StockABI) -> Elf32ArmModule:
    """Check the selected stock ABI on a .ko module."""
    if not ko_path.is_file():
        raise SymversError(f"Module not found: {ko_path}")

    symvers = load_symvers_file(symvers_path)
    ko_bytes = ko_path.read_bytes()
    elf = Elf32ArmModule(ko_bytes, ko_path.name)

    errors: list[str] = []

    modinfo = elf.modinfo_dict()
    vermagic = modinfo.get("vermagic", "")
    if vermagic != abi.vermagic:
        errors.append(
            f"vermagic mismatch: got {vermagic!r}, expected {abi.vermagic!r}"
        )

    tm_size = elf.this_module_size()
    if tm_size != THIS_MODULE_SIZE:
        errors.append(
            f".gnu.linkonce.this_module sh_size 0x{tm_size:x} != 0x{THIS_MODULE_SIZE:x}"
        )

    relocs = elf.this_module_relocs()
    for r_offset, rtype, sym_name in relocs:
        if rtype != R_ARM_ABS32:
            errors.append(
                f".rel.gnu.linkonce.this_module unexpected reloc type {rtype} for {sym_name}"
            )
        if sym_name == "init_module" and r_offset != INIT_MODULE_OFFSET:
            errors.append(
                f"init_module reloc offset 0x{r_offset:03x} != 0x{INIT_MODULE_OFFSET:03x}"
            )
        if sym_name == "cleanup_module" and r_offset != CLEANUP_MODULE_OFFSET:
            errors.append(
                f"cleanup_module reloc offset 0x{r_offset:03x} != 0x{CLEANUP_MODULE_OFFSET:03x}"
            )

    versions = elf.versions_entries()
    for sym_name, mod_crc in versions:
        expected_crc = symvers.get(sym_name)
        if expected_crc is None:
            errors.append(f"__versions symbol {sym_name!r} missing from {symvers_path.name}")
        elif expected_crc != mod_crc:
            errors.append(
                f"__versions CRC mismatch for {sym_name!r}: ko=0x{mod_crc:08x} != symvers=0x{expected_crc:08x}"
            )

    for rtype, count in sorted(elf.loaded_reloc_types().items()):
        if rtype not in STOCK_RELOC_TYPES:
            errors.append(
                f"relocation type {rtype} ({count} times) is not handled by the stock kernel; "
                "build without position-independent code"
            )

    for sym_name in elf.undefined_symbols():
        if sym_name not in symvers:
            errors.append(f"undefined symbol {sym_name!r} is not exported by the stock kernel")

    if errors:
        raise SymversError(
            f"ABI parity check FAILED for {ko_path}:\n  " + "\n  ".join(errors)
        )
    return elf


def parse_overrides(raw_overrides: list[str]) -> dict[str, int]:
    """Parse NAME=0xHEX symbol address overrides."""
    overrides: dict[str, int] = {}
    for item in raw_overrides:
        if "=" not in item:
            raise SymversError(f"Invalid --override-sym {item!r}, expected NAME=0xHEX")
        name, raw_val = item.split("=", 1)
        try:
            overrides[name.strip()] = int(raw_val.strip(), 16)
        except ValueError as exc:
            raise SymversError(f"Invalid hex address in --override-sym: {item!r}") from exc
    return overrides


def run_extraction(args: argparse.Namespace) -> None:
    """Extract exports for one board and validate before writing either output."""
    abi = stock_abi(args.board)
    if Path(args.out_symvers).resolve() == Path(args.out_manifest).resolve():
        raise SymversError("Manifest and symbol table must have different output paths")
    if abi.board != DEFAULT_BOARD:
        if not args.verify_stock_ko_dir:
            raise SymversError(f"{abi.board} extraction requires --verify-stock-ko-dir")
        for path in (args.out_symvers, args.out_manifest):
            if Path(path).resolve().is_relative_to(STOCK_DIR):
                raise SymversError("Keep board-specific outputs outside stock-kbuild")
    uimage_path = Path(args.uimage)
    if not uimage_path.is_file():
        raise SymversError(f"uImage not found: {uimage_path}")
    uimage_bytes = uimage_path.read_bytes()
    uimage_sha256 = hashlib.sha256(uimage_bytes).hexdigest()

    image = decompress_uimage_payload(uimage_bytes)
    releases = set(re.findall(rb"Linux version ([0-9]+\.[0-9]+\.[^\s\x00]+) ", image))
    if releases and releases != {abi.release.encode("ascii")}:
        raise SymversError(f"Kernel release mismatch for {abi.board}, expected {abi.release}")
    if not releases and abi.board != DEFAULT_BOARD:
        raise SymversError(f"Missing Linux version banner for {abi.board}")

    overrides = parse_overrides(args.override_sym or [])
    ksyms = parse_kallsyms(Path(args.kallsyms), overrides=overrides)
    raw_entries = extract_vmlinux_symbols(image, ksyms)

    # Sort deterministically by symbol name (stable across runs)
    sorted_entries = sorted(raw_entries, key=lambda e: (str(e["name"]), str(e["exportType"])))

    vmlinux_crcs: dict[str, int] = {}
    for entry in sorted_entries:
        vmlinux_crcs[str(entry["name"])] = int(entry["crc"])

    verified_modules: list[dict[str, object]] = []
    if args.verify_stock_ko_dir:
        verified_modules = verify_stock_ko_directory(
            Path(args.verify_stock_ko_dir), vmlinux_crcs, abi
        )

    symvers_lines = [
        f"{entry['crcHex']}\t{entry['name']}\tvmlinux\t{entry['exportType']}\n"
        for entry in sorted_entries
    ]
    symvers_payload = "".join(symvers_lines).encode("utf-8")

    manifest = {
        "schemaVersion": "1.0.0",
        "board": abi.board,
        "vermagic": abi.vermagic.rstrip(),
        "sourceUImageSha256": uimage_sha256,
        "architecture": "ARMv7",
        "pageOffset": args.page_offset,
        "symbolCount": len(sorted_entries),
        "verifiedStockModules": verified_modules,
        "symbols": [
            {
                "name": entry["name"],
                "crcHex": entry["crcHex"],
                "exportType": entry["exportType"],
                "vmlinuxOffset": entry["vmlinuxOffset"],
            }
            for entry in sorted_entries
        ],
    }
    manifest_payload = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")

    atomic_write_bytes(Path(args.out_symvers), symvers_payload)
    atomic_write_bytes(Path(args.out_manifest), manifest_payload)


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Stock 3.0.101 Module.symvers extractor and ARMv7 ABI validator."
    )
    parser.add_argument(
        "--board", choices=LOCK["boards"], default=DEFAULT_BOARD,
        help="Stock ABI to verify (default: %(default)s).",
    )
    parser.add_argument("--uimage", help="Path to stock U-Boot uImage.")
    parser.add_argument("--kallsyms", help="Path to kallsyms.txt symbol table.")
    parser.add_argument("--out-symvers", help="Output Module.symvers path.")
    parser.add_argument("--out-manifest", help="Output symvers-manifest.json path.")
    parser.add_argument(
        "--verify-stock-ko-dir",
        "--verify-stock-ko",
        dest="verify_stock_ko_dir",
        help="Directory of stock .ko modules from the same release (required for DJS-1000).",
    )
    parser.add_argument(
        "--override-sym",
        action="append",
        help="Override kallsyms symbol address (NAME=0xHEX).",
    )
    parser.add_argument(
        "--page-offset",
        default=PAGE_OFFSET_DEFAULT,
        help=f"Kernel PAGE_OFFSET hex string (default: {PAGE_OFFSET_DEFAULT}).",
    )
    parser.add_argument("--print-release", action="store_true", help="Print the selected stock kernel release.")
    parser.add_argument("--check-abi", help="Path to compiled .ko module for ABI validation.")
    parser.add_argument("--symvers", help="Path to Module.symvers for --check-abi.")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    try:
        if args.print_release:
            if args.check_abi or args.uimage or args.out_symvers or args.out_manifest:
                raise SymversError("--print-release cannot run with extraction or ABI checks")
            print(stock_abi(args.board).release)
            return 0
        if args.check_abi:
            if not args.symvers:
                raise SymversError("--check-abi requires --symvers")
            check_module_abi(Path(args.check_abi), Path(args.symvers), stock_abi(args.board))
            print(f"ABI OK: {args.check_abi}")
            return 0

        missing_extract = [
            flag
            for flag, val in (
                ("--uimage", args.uimage),
                ("--kallsyms", args.kallsyms),
                ("--out-symvers", args.out_symvers),
                ("--out-manifest", args.out_manifest),
            )
            if not val
        ]
        if missing_extract:
            raise SymversError(
                f"Extraction mode requires {', '.join(missing_extract)} (or pass --check-abi)"
            )

        run_extraction(args)
        print(f"Extracted Module.symvers -> {args.out_symvers}")
        return 0
    except SymversError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
