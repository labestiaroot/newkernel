"""Wave 1 forensic black-box and boundary fuzzing tests for stock-kbuild ABI.

Covers stock-kbuild/Module.symvers, symvers-manifest.json, scmversion,
config-3.0.101-sp16, upstream-ref.lock.json, extract_symvers.py extraction and
--check-abi validation (both synthetic uImage/ELF32-ARM .ko sandboxes and the
compiled out/hello_probe.ko artifact when present on disk).

Every rejection path snapshots SHA-256 digests of the sandbox directory before
and after invocation to verify 100% disk immutability and zero residual .tmp
files.
"""
from __future__ import annotations

import gzip
import hashlib
import json
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
STOCK_KBUILD_DIR = REPO_ROOT / "stock-kbuild"
EXTRACT_SYMVERS = STOCK_KBUILD_DIR / "extract_symvers.py"

EXPECTED_VERMAGIC_STRIPPED = (
    "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"
)
EXPECTED_VERMAGIC_EXACT = EXPECTED_VERMAGIC_STRIPPED + " "

SYMVERS_LINE_RE = re.compile(
    r"^(0x[0-9a-f]{8})\t([^\t]+)\tvmlinux\t(EXPORT_SYMBOL(?:_GPL)?)$"
)
SHA256_HEX_RE = re.compile(r"^[0-9a-f]{64}$")

UIMAGE_MAGIC = 0x27051956
ELF_MAGIC = b"\x7fELF"
ET_REL = 1
EM_ARM = 40
EF_ARM_EABI_VER5 = 0x05000000
EF_ARM_ABI_FLOAT_HARD = 0x00000400
R_ARM_ABS32 = 2
THIS_MODULE_SIZE = 0x140
INIT_MODULE_OFFSET = 0x0BC
CLEANUP_MODULE_OFFSET = 0x138


def snapshot_tree(root: Path) -> dict[str, str]:
    """Return a deterministic relative-path -> SHA-256 digest map for all files."""
    digests: dict[str, str] = {}
    for path in sorted(root.rglob("*")):
        if path.is_file():
            rel = path.relative_to(root).as_posix()
            digests[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return digests


def run_extractor(*args: str, cwd: Path = REPO_ROOT) -> subprocess.CompletedProcess[str]:
    """Invoke stock-kbuild/extract_symvers.py via the active Python interpreter."""
    cmd = [sys.executable, str(EXTRACT_SYMVERS), *args]
    return subprocess.run(
        cmd,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
    )


def build_synthetic_uimage_and_kallsyms(
    exports: list[tuple[str, int, str, int]],
    *,
    uimage_magic: int = UIMAGE_MAGIC,
    stext: int = 0x80008000,
    release: str | None = None,
) -> tuple[bytes, str]:
    """Build a minimal valid mkimage uImage + gzip vmlinux Image and kallsyms map.

    Each tuple in ``exports`` is ``(name, crc, export_type, val_va)``.
    """
    # Place symbol name strings starting at offset 0x100 inside Image
    image_buf = bytearray(0x100)
    name_vas: dict[str, int] = {}
    for name, _crc, _etype, _val_va in exports:
        name_vas[name] = stext + len(image_buf)
        image_buf.extend(name.encode("ascii") + b"\x00")

    while len(image_buf) % 4 != 0:
        image_buf.append(0)

    std_entries = [(n, c, v) for n, c, t, v in exports if t == "EXPORT_SYMBOL"]
    gpl_entries = [(n, c, v) for n, c, t, v in exports if t == "EXPORT_SYMBOL_GPL"]

    ksymtab_start = stext + len(image_buf)
    for name, _crc, val_va in std_entries:
        image_buf.extend(struct.pack("<II", val_va, name_vas[name]))
    ksymtab_stop = stext + len(image_buf)

    ksymtab_gpl_start = stext + len(image_buf)
    for name, _crc, val_va in gpl_entries:
        image_buf.extend(struct.pack("<II", val_va, name_vas[name]))
    ksymtab_gpl_stop = stext + len(image_buf)

    kcrctab_start = stext + len(image_buf)
    for _name, crc, _val_va in std_entries:
        image_buf.extend(struct.pack("<I", crc))
    kcrctab_stop = stext + len(image_buf)

    kcrctab_gpl_start = stext + len(image_buf)
    for _name, crc, _val_va in gpl_entries:
        image_buf.extend(struct.pack("<I", crc))
    kcrctab_gpl_stop = stext + len(image_buf)

    if release is not None:
        image_buf.extend(f"Linux version {release} (builder) #1 SMP PREEMPT\n\x00".encode("ascii"))

    # Prepend a synthetic ARM piggy stub before gzip stream
    piggy_prefix = b"\x00\x00\xa0\xe1" * 16
    gzip_blob = gzip.compress(bytes(image_buf), mtime=0)
    zimage = piggy_prefix + gzip_blob
    dcrc = zlib.crc32(zimage) & 0xFFFFFFFF

    header_head = struct.pack(
        ">7I",
        uimage_magic,
        0,
        0,
        len(zimage),
        0x10008000,
        0x10008000,
        dcrc,
    )
    header = header_head + b"\x00" * (64 - len(header_head))

    kallsyms_lines = [
        f"{stext:08x} T _stext",
        f"{ksymtab_start:08x} R __start___ksymtab",
        f"{ksymtab_stop:08x} R __stop___ksymtab",
        f"{ksymtab_gpl_start:08x} R __start___ksymtab_gpl",
        f"{ksymtab_gpl_stop:08x} R __stop___ksymtab_gpl",
        f"{kcrctab_start:08x} R __start___kcrctab",
        f"{kcrctab_stop:08x} R __stop___kcrctab",
        f"{kcrctab_gpl_start:08x} R __start___kcrctab_gpl",
        f"{kcrctab_gpl_stop:08x} R __stop___kcrctab_gpl",
    ]
    return header + zimage, "\n".join(kallsyms_lines) + "\n"


def build_synthetic_ko(
    *,
    vermagic: str = EXPECTED_VERMAGIC_EXACT,
    sampler_board: str | None = None,
    djs_handoff: str | None = None,
    versions: list[tuple[str, int]] | None = None,
    this_module_size: int = THIS_MODULE_SIZE,
    init_offset: int = INIT_MODULE_OFFSET,
    cleanup_offset: int = CLEANUP_MODULE_OFFSET,
    e_flags: int = EF_ARM_EABI_VER5,
    reloc_type: int = R_ARM_ABS32,
    exported_crcs: list[tuple[str, int]] | None = None,
    code_reloc_types: tuple[int, ...] = (),
    code_section_flags: int = 0x6,
    undefined: tuple[tuple[str, int], ...] = (),
) -> bytes:
    """Build a minimal valid ELF32-ARM ET_REL .ko module for ABI tests.

    ``code_reloc_types`` adds a section with these relocations, and ``undefined``
    adds undefined symbols as ``(name, binding)`` (1 is global, 2 is weak).
    """
    if versions is None:
        versions = [
            ("module_layout", 0x39B98A92),
            ("printk", 0x27E1A049),
        ]

    modinfo_data = (
        f"vermagic={vermagic}\x00license=GPL v2\x00".encode("ascii")
    )

    if sampler_board is not None:
        modinfo_data += f"sampler_board={sampler_board}\x00".encode("ascii")

    if djs_handoff is not None:
        modinfo_data += f"djs_handoff={djs_handoff}\x00".encode("ascii")

    versions_buf = bytearray()
    for sym_name, crc in versions:
        name_bytes = sym_name.encode("ascii")[:59]
        versions_buf.extend(struct.pack("<I60s", crc, name_bytes))

    this_module_data = b"\x00" * this_module_size

    strtab_buf = bytearray(b"\x00init_module\x00cleanup_module\x00")
    init_name_off = 1
    cleanup_name_off = len(b"\x00init_module\x00")

    symtab_parts = [
        struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0),
        struct.pack("<IIIBBH", init_name_off, 0, 0, 0x12, 0, 1),
        struct.pack("<IIIBBH", cleanup_name_off, 0, 0, 0x12, 0, 1),
    ]
    for exp_name, exp_crc in exported_crcs or []:
        crc_sym_off = len(strtab_buf)
        strtab_buf.extend(f"__crc_{exp_name}\x00".encode("ascii"))
        symtab_parts.append(
            struct.pack("<IIIBBH", crc_sym_off, exp_crc, 0, 0x10, 0, 0xFFF1)
        )
    for undef_name, binding in undefined:
        symtab_parts.append(struct.pack("<IIIBBH", len(strtab_buf), 0, 0, binding << 4, 0, 0))
        strtab_buf.extend(undef_name.encode("ascii") + b"\x00")
    strtab_data = bytes(strtab_buf)
    symtab_data = b"".join(symtab_parts)

    rel_data = b"".join(
        [
            struct.pack("<II", init_offset, (1 << 8) | reloc_type),
            struct.pack("<II", cleanup_offset, (2 << 8) | reloc_type),
        ]
    )

    # Section indices:
    # 0: "" (SHT_NULL)
    # 1: .modinfo
    # 2: __versions
    # 3: .gnu.linkonce.this_module
    # 4: .strtab
    # 5: .symtab
    # 6: .rel.gnu.linkonce.this_module
    # 7: .shstrtab
    section_defs = [
        (".modinfo", 1, 0, modinfo_data, 0, 0, 1, 0),
        ("__versions", 1, 0, bytes(versions_buf), 0, 0, 4, 0),
        (".gnu.linkonce.this_module", 1, 0, this_module_data, 0, 0, 4, 0),
        (".strtab", 3, 0, strtab_data, 0, 0, 1, 0),
        (".symtab", 2, 0, symtab_data, 4, 1, 4, 16),
        (".rel.gnu.linkonce.this_module", 9, 0, rel_data, 5, 3, 4, 8),
    ]
    if code_reloc_types:
        code_rel = b"".join(
            struct.pack("<II", 4 * i, (1 << 8) | rtype) for i, rtype in enumerate(code_reloc_types)
        )
        section_defs += [
            (".text", 1, code_section_flags, b"\x00" * 4 * len(code_reloc_types), 0, 0, 4, 0),
            (".rel.text", 9, 0, code_rel, 5, 7, 4, 8),
        ]

    shstr_buf = bytearray(b"\x00")
    sh_name_offsets: dict[str, int] = {"": 0}
    for sname, *_rest in section_defs:
        sh_name_offsets[sname] = len(shstr_buf)
        shstr_buf.extend(sname.encode("ascii") + b"\x00")
    sh_name_offsets[".shstrtab"] = len(shstr_buf)
    shstr_buf.extend(b".shstrtab\x00")

    ehdr_size = 52
    payload_buf = bytearray()
    section_offsets: list[tuple[int, int]] = []

    def append_sec(blob: bytes) -> tuple[int, int]:
        while len(payload_buf) % 4 != 0:
            payload_buf.append(0)
        off = ehdr_size + len(payload_buf)
        payload_buf.extend(blob)
        return off, len(blob)

    for _sname, _stype, _sflags, sdata, _slink, _sinfo, _salign, _sentsize in section_defs:
        section_offsets.append(append_sec(sdata))
    shstr_off, shstr_size = append_sec(bytes(shstr_buf))

    while (ehdr_size + len(payload_buf)) % 4 != 0:
        payload_buf.append(0)
    e_shoff = ehdr_size + len(payload_buf)

    shdrs = [struct.pack("<10I", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)]
    for idx, (sname, stype, sflags, _sdata, slink, sinfo, salign, sentsize) in enumerate(
        section_defs
    ):
        soff, ssize = section_offsets[idx]
        shdrs.append(
            struct.pack(
                "<10I",
                sh_name_offsets[sname],
                stype,
                sflags,
                0,
                soff,
                ssize,
                slink,
                sinfo,
                salign,
                sentsize,
            )
        )
    shdrs.append(
        struct.pack(
            "<10I",
            sh_name_offsets[".shstrtab"],
            3,
            0,
            0,
            shstr_off,
            shstr_size,
            0,
            0,
            1,
            0,
        )
    )

    e_ident = ELF_MAGIC + bytes([1, 1, 1]) + b"\x00" * 9
    ehdr = e_ident + struct.pack(
        "<HHIIIIIHHHHHH",
        ET_REL,
        EM_ARM,
        1,
        0,
        0,
        e_shoff,
        e_flags,
        ehdr_size,
        0,
        0,
        40,
        len(shdrs),
        len(shdrs) - 1,
    )

    return ehdr + bytes(payload_buf) + b"".join(shdrs)


class TestWave1StockKbuildArtifacts(unittest.TestCase):
    """Contract and schema verification for Wave 1 stock-kbuild artifacts."""

    def test_module_symvers_format_and_required_exports(self) -> None:
        symvers_path = STOCK_KBUILD_DIR / "Module.symvers"
        self.assertTrue(symvers_path.is_file(), f"Missing {symvers_path}")
        lines = symvers_path.read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(lines), 5099)

        symbols: dict[str, tuple[str, str]] = {}
        for lineno, line in enumerate(lines, start=1):
            match = SYMVERS_LINE_RE.match(line)
            self.assertIsNotNone(
                match,
                f"Malformed Module.symvers line {lineno}: {line!r}",
            )
            assert match is not None
            crc_hex, sym_name, export_type = match.groups()
            symbols[sym_name] = (crc_hex, export_type)

        self.assertEqual(symbols.get("module_layout", (None, None))[0], "0x39b98a92")
        self.assertEqual(symbols.get("printk", (None, None))[0], "0x27e1a049")
        self.assertEqual(
            symbols.get("kallsyms_lookup_name"),
            ("0xe007de41", "EXPORT_SYMBOL_GPL"),
        )

        required_exports = (
            "cpu_down",
            "outer_cache",
            "printk",
            "__kmalloc",
            "module_layout",
            "kallsyms_lookup_name",
        )
        for name in required_exports:
            self.assertIn(name, symbols, f"Missing required export in Module.symvers: {name}")

        lock = json.loads((STOCK_KBUILD_DIR / "upstream-ref.lock.json").read_text(encoding="utf-8"))
        self.assertEqual(set(lock.get("requiredExports", [])), set(required_exports))
        expected_kallsyms_lookup = {
            "disable_nonboot_cpus",
            "setup_mm_for_reboot",
            "v7_flush_kern_cache_all",
            "cpu_v7_proc_fin",
            "cpu_v7_reset",
        }
        self.assertEqual(
            set(lock.get("requiredKallsymsLookup", [])),
            expected_kallsyms_lookup,
        )
        for sym in expected_kallsyms_lookup:
            self.assertNotIn(
                sym,
                symbols,
                f"Non-exported kallsyms symbol unexpectedly present in Module.symvers: {sym}",
            )

    def test_symvers_manifest_schema_and_15_stock_modules(self) -> None:
        manifest_path = STOCK_KBUILD_DIR / "symvers-manifest.json"
        self.assertTrue(manifest_path.is_file(), f"Missing {manifest_path}")
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

        self.assertEqual(manifest.get("schemaVersion"), "1.0.0")
        self.assertEqual(manifest.get("vermagic"), EXPECTED_VERMAGIC_STRIPPED)
        self.assertEqual(manifest.get("architecture"), "ARMv7")
        self.assertEqual(manifest.get("pageOffset"), "0x80000000")
        self.assertRegex(str(manifest.get("sourceUImageSha256", "")), SHA256_HEX_RE)
        self.assertEqual(manifest.get("symbolCount"), 5099)
        self.assertEqual(len(manifest.get("symbols", [])), 5099)

        modules = manifest.get("verifiedStockModules", [])
        self.assertEqual(len(modules), 15)
        for mod in modules:
            self.assertTrue(str(mod.get("filename", "")).endswith(".ko"))
            self.assertRegex(str(mod.get("sha256", "")), SHA256_HEX_RE)
            self.assertEqual(mod.get("vermagic"), EXPECTED_VERMAGIC_STRIPPED)
            self.assertGreater(mod.get("matchedSymbols", 0), 0)
            self.assertEqual(mod.get("missingSymbols"), 0)
            self.assertEqual(mod.get("crcMismatches"), 0)

    def test_stock_kbuild_config_scmversion_and_lockfile(self) -> None:
        scm_path = STOCK_KBUILD_DIR / "scmversion"
        self.assertTrue(scm_path.is_file(), f"Missing {scm_path}")
        self.assertEqual(scm_path.read_text(encoding="utf-8").strip(), "-2790-gc248ed7")

        cfg_path = STOCK_KBUILD_DIR / "config-3.0.101-sp16"
        self.assertTrue(cfg_path.is_file(), f"Missing {cfg_path}")
        cfg_map: dict[str, str] = {}
        for line in cfg_path.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            if not stripped or stripped.startswith("#") or "=" not in stripped:
                continue
            key, val = stripped.split("=", 1)
            cfg_map[key] = val

        expected_kconfig = {
            "CONFIG_MODVERSIONS": "y",
            "CONFIG_MODULE_UNLOAD": "y",
            "CONFIG_SMP": "y",
            "CONFIG_PREEMPT": "y",
            "CONFIG_VMSPLIT_2G": "y",
            "CONFIG_PAGE_OFFSET": "0x80000000",
            "CONFIG_LOCALVERSION_AUTO": "y",
        }
        for key, expected_val in expected_kconfig.items():
            self.assertEqual(cfg_map.get(key), expected_val, f"{key} mismatch")

        lock_path = STOCK_KBUILD_DIR / "upstream-ref.lock.json"
        lock = json.loads(lock_path.read_text(encoding="utf-8"))
        self.assertEqual(lock.get("status"), "w1-verified")
        self.assertRegex(str(lock.get("kernelOrgSha256", "")), SHA256_HEX_RE)
        self.assertEqual(lock.get("vermagic"), EXPECTED_VERMAGIC_STRIPPED)


class TestWave1ExtractorAndAbiFuzzing(unittest.TestCase):
    """Forensic black-box extraction, ELF32-ARM ABI checks, and boundary fuzzing."""

    def test_extract_symvers_synthetic_uimage_and_ko_abi_sandbox(self) -> None:
        exports = [
            ("module_layout", 0x39B98A92, "EXPORT_SYMBOL", 0x80090000),
            ("printk", 0x27E1A049, "EXPORT_SYMBOL", 0x80350000),
            ("cpu_down", 0xABCDEF12, "EXPORT_SYMBOL_GPL", 0x80050000),
        ]
        uimage_bytes, kallsyms_text = build_synthetic_uimage_and_kallsyms(exports)
        ko_bytes = build_synthetic_ko(
            versions=[("module_layout", 0x39B98A92), ("printk", 0x27E1A049)]
        )

        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            uimage_path = sandbox / "uImage"
            kallsyms_path = sandbox / "kallsyms.txt"
            out_symvers = sandbox / "Module.symvers"
            out_manifest = sandbox / "symvers-manifest.json"
            ko_path = sandbox / "synthetic_probe.ko"

            uimage_path.write_bytes(uimage_bytes)
            kallsyms_path.write_text(kallsyms_text, encoding="utf-8")
            ko_path.write_bytes(ko_bytes)

            extract_proc = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(out_symvers),
                "--out-manifest",
                str(out_manifest),
            )
            self.assertEqual(
                extract_proc.returncode,
                0,
                msg=extract_proc.stdout + extract_proc.stderr,
            )
            self.assertTrue(out_symvers.is_file())
            self.assertTrue(out_manifest.is_file())

            sym_lines = out_symvers.read_text(encoding="utf-8").splitlines()
            self.assertEqual(
                sym_lines,
                [
                    "0xabcdef12\tcpu_down\tvmlinux\tEXPORT_SYMBOL_GPL",
                    "0x39b98a92\tmodule_layout\tvmlinux\tEXPORT_SYMBOL",
                    "0x27e1a049\tprintk\tvmlinux\tEXPORT_SYMBOL",
                ],
            )

            manifest = json.loads(out_manifest.read_text(encoding="utf-8"))
            self.assertEqual(manifest.get("schemaVersion"), "1.0.0")
            self.assertEqual(manifest.get("symbolCount"), 3)
            self.assertEqual(
                manifest.get("sourceUImageSha256"),
                hashlib.sha256(uimage_bytes).hexdigest(),
            )

            abi_proc = run_extractor(
                "--check-abi",
                str(ko_path),
                "--symvers",
                str(out_symvers),
            )
            self.assertEqual(
                abi_proc.returncode,
                0,
                msg=abi_proc.stdout + abi_proc.stderr,
            )
            self.assertIn("ABI OK", abi_proc.stdout)

    def test_check_abi_rejects_code_the_stock_kernel_cannot_link(self) -> None:
        """insmod on 3.0.101 refuses position-independent code; --check-abi must too."""
        symvers_content = (
            "0x39b98a92\tmodule_layout\tvmlinux\tEXPORT_SYMBOL\n"
            "0x27e1a049\tprintk\tvmlinux\tEXPORT_SYMBOL\n"
        )
        stock = (0, 1, 2, 28, 29, 40, 42, 43, 44)
        cases = [
            ("stock_types", {"code_reloc_types": stock}, None),
            ("kernel_symbol", {"undefined": (("printk", 1),)}, None),
            ("weak_symbol", {"undefined": (("__optional", 2),)}, None),
            ("debug_section", {"code_reloc_types": (3,), "code_section_flags": 0}, None),
            ("rel32", {"code_reloc_types": (*stock, 3)}, "relocation type 3 (1 times)"),
            ("base_prel", {"code_reloc_types": (25, 25)}, "relocation type 25 (2 times)"),
            ("got_brel", {"code_reloc_types": (26,)}, "relocation type 26 (1 times)"),
            ("got_symbol", {"undefined": (("_GLOBAL_OFFSET_TABLE_", 1),)}, "'_GLOBAL_OFFSET_TABLE_'"),
            ("unknown_symbol", {"undefined": (("printk", 1), ("no_such", 1))}, "'no_such'"),
        ]
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            symvers_path = sandbox / "Module.symvers"
            symvers_path.write_text(symvers_content, encoding="utf-8")
            for name, options, message in cases:
                with self.subTest(case=name):
                    ko_path = sandbox / f"{name}.ko"
                    ko_path.write_bytes(build_synthetic_ko(**options))
                    before = snapshot_tree(sandbox)
                    proc = run_extractor("--check-abi", str(ko_path), "--symvers", str(symvers_path))
                    self.assertEqual(snapshot_tree(sandbox), before)
                    if message is None:
                        self.assertEqual(proc.returncode, 0, proc.stderr)
                    else:
                        self.assertNotEqual(proc.returncode, 0)
                        self.assertIn(message, proc.stderr)

    def test_check_abi_rejects_corrupt_crc_size_vermagic_and_preserves_disk(self) -> None:
        symvers_content = (
            "0x39b98a92\tmodule_layout\tvmlinux\tEXPORT_SYMBOL\n"
            "0x27e1a049\tprintk\tvmlinux\tEXPORT_SYMBOL\n"
        )

        # 1. Corrupt 1 byte of CRC in __versions
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            symvers_path = sandbox / "Module.symvers"
            symvers_path.write_text(symvers_content, encoding="utf-8")
            ko_path = sandbox / "bad_crc.ko"
            ko_path.write_bytes(
                build_synthetic_ko(
                    versions=[("module_layout", 0x39B98A93), ("printk", 0x27E1A049)]
                )
            )
            before = snapshot_tree(sandbox)

            proc = run_extractor("--check-abi", str(ko_path), "--symvers", str(symvers_path))

            after = snapshot_tree(sandbox)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("CRC mismatch", proc.stderr)
            self.assertEqual(before, after)
            self.assertEqual([p for p in after if p.endswith(".tmp")], [])

        # 2. Mutate .gnu.linkonce.this_module sh_size to 0x144
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            symvers_path = sandbox / "Module.symvers"
            symvers_path.write_text(symvers_content, encoding="utf-8")
            ko_path = sandbox / "bad_size.ko"
            ko_path.write_bytes(build_synthetic_ko(this_module_size=0x144))
            before = snapshot_tree(sandbox)

            proc = run_extractor("--check-abi", str(ko_path), "--symvers", str(symvers_path))

            after = snapshot_tree(sandbox)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn(".gnu.linkonce.this_module", proc.stderr)
            self.assertEqual(before, after)
            self.assertEqual([p for p in after if p.endswith(".tmp")], [])

        # 3. Strip trailing 0x20 space from vermagic
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            symvers_path = sandbox / "Module.symvers"
            symvers_path.write_text(symvers_content, encoding="utf-8")
            ko_path = sandbox / "bad_vermagic.ko"
            ko_path.write_bytes(build_synthetic_ko(vermagic=EXPECTED_VERMAGIC_STRIPPED))
            before = snapshot_tree(sandbox)

            proc = run_extractor("--check-abi", str(ko_path), "--symvers", str(symvers_path))

            after = snapshot_tree(sandbox)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("vermagic mismatch", proc.stderr)
            self.assertEqual(before, after)
            self.assertEqual([p for p in after if p.endswith(".tmp")], [])

        # 4. Corrupt ih_magic in uImage -> extraction returns non-zero and leaves disk untouched
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            uimage_bytes, kallsyms_text = build_synthetic_uimage_and_kallsyms(
                [("printk", 0x27E1A049, "EXPORT_SYMBOL", 0x80350000)],
                uimage_magic=0xDEADBEEF,
            )
            uimage_path = sandbox / "bad_uImage"
            kallsyms_path = sandbox / "kallsyms.txt"
            out_symvers = sandbox / "Module.symvers"
            out_manifest = sandbox / "symvers-manifest.json"
            uimage_path.write_bytes(uimage_bytes)
            kallsyms_path.write_text(kallsyms_text, encoding="utf-8")
            before = snapshot_tree(sandbox)

            proc = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(out_symvers),
                "--out-manifest",
                str(out_manifest),
            )

            after = snapshot_tree(sandbox)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("Invalid mkimage magic", proc.stderr)
            self.assertFalse(out_symvers.exists())
            self.assertFalse(out_manifest.exists())
            self.assertEqual(before, after)
            self.assertEqual([p for p in after if p.endswith(".tmp")], [])

    def test_compiled_hello_probe_abi_when_present(self) -> None:
        hello_c = REPO_ROOT / "loader" / "hello_probe" / "hello_probe.c"
        hello_mk = REPO_ROOT / "loader" / "hello_probe" / "Makefile"
        self.assertTrue(hello_c.is_file(), f"Missing {hello_c}")
        self.assertGreater(hello_c.stat().st_size, 0)
        self.assertTrue(hello_mk.is_file(), f"Missing {hello_mk}")
        self.assertGreater(hello_mk.stat().st_size, 0)

        ko_path = REPO_ROOT / "out" / "hello_probe.ko"
        if ko_path.is_file():
            before_ko_sha = hashlib.sha256(ko_path.read_bytes()).hexdigest()
            symvers_path = STOCK_KBUILD_DIR / "Module.symvers"
            before_symvers_sha = hashlib.sha256(symvers_path.read_bytes()).hexdigest()

            proc = run_extractor(
                "--check-abi",
                str(ko_path),
                "--symvers",
                str(symvers_path),
            )

            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("ABI OK", proc.stdout)
            self.assertEqual(
                hashlib.sha256(ko_path.read_bytes()).hexdigest(),
                before_ko_sha,
            )
            self.assertEqual(
                hashlib.sha256(symvers_path.read_bytes()).hexdigest(),
                before_symvers_sha,
            )

    def test_djs_board_requires_matching_image_and_distinct_stock_modules(self) -> None:
        sp_release, flags = EXPECTED_VERMAGIC_EXACT.split(" ", 1)
        release = sp_release + "-svn3142"
        vermagic = f"{release} {flags}"
        exports = [
            ("module_layout", 0x39B98A92, "EXPORT_SYMBOL", 0x80090000),
            ("printk", 0x27E1A049, "EXPORT_SYMBOL", 0x80350000),
        ]
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            image = root / "uImage"
            symbols = root / "kallsyms"
            modules = root / "modules"
            modules.mkdir()
            symvers = root / "Module.symvers"
            manifest = root / "manifest.json"
            board = ("--board", "djs1000")
            extract = (
                "--uimage", str(image), "--kallsyms", str(symbols),
                "--out-symvers", str(symvers), "--out-manifest", str(manifest),
            )
            verify = ("--verify-stock-ko-dir", str(modules))

            def rejected(*args: str) -> None:
                before = snapshot_tree(root)
                proc = run_extractor(*args, cwd=root)
                self.assertNotEqual(proc.returncode, 0, msg=str(args))
                self.assertEqual(snapshot_tree(root), before)

            def write_image(version: str | None) -> None:
                payload, mapping = build_synthetic_uimage_and_kallsyms(exports, release=version)
                image.write_bytes(payload)
                symbols.write_text(mapping, encoding="utf-8")

            write_image(release)
            ko = build_synthetic_ko(vermagic=vermagic)
            for i in range(13):
                (modules / f"mod_{i}.ko").write_bytes(ko)
            rejected(*board, *extract, *verify)
            duplicate = modules / "nested" / "mod_0.ko"
            duplicate.parent.mkdir()
            duplicate.write_bytes(ko)
            rejected(*board, *extract, *verify)
            duplicate.unlink()

            last = modules / "mod_13.ko"
            for wrong in (EXPECTED_VERMAGIC_EXACT, vermagic.rstrip()):
                last.write_bytes(build_synthetic_ko(vermagic=wrong))
                rejected(*board, *extract, *verify)
            last.write_bytes(ko)
            rejected(*board, *extract)
            rejected(*extract)  # The default SP-16 profile must reject a DJS banner.
            for wrong_release in (None, sp_release, release + "0"):
                with self.subTest(release=wrong_release):
                    write_image(wrong_release)
                    rejected(*board, *extract, *verify)

            write_image(release)
            rejected("--board", "unknown", *extract, *verify)
            proc = run_extractor(*board, *extract, *verify, cwd=root)
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            result = json.loads(manifest.read_text(encoding="utf-8"))
            self.assertEqual(result["board"], "djs1000")
            self.assertEqual(result["vermagic"], vermagic.rstrip())
            self.assertEqual(len(result["verifiedStockModules"]), 14)

            check = ("--symvers", str(symvers), "--check-abi", str(last))
            proc = run_extractor(*board, *check, cwd=root)
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            rejected(*check)
            last.write_bytes(build_synthetic_ko())
            rejected(*board, *check)

    def test_verify_stock_ko_dir_15_pass_14_fail_and_15_crc_flip_fail(self) -> None:
        exports = [
            ("module_layout", 0x39B98A92, "EXPORT_SYMBOL", 0x80090000),
            ("printk", 0x27E1A049, "EXPORT_SYMBOL", 0x80350000),
        ]
        uimage_bytes, kallsyms_text = build_synthetic_uimage_and_kallsyms(exports)

        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            uimage_path = sandbox / "uImage"
            kallsyms_path = sandbox / "kallsyms.txt"
            ko_dir = sandbox / "stock_kos"
            ko_dir.mkdir()
            uimage_path.write_bytes(uimage_bytes)
            kallsyms_path.write_text(kallsyms_text, encoding="utf-8")

            (ko_dir / "mod_00.ko").write_bytes(
                build_synthetic_ko(
                    versions=[("module_layout", 0x39B98A92), ("printk", 0x27E1A049)],
                    exported_crcs=[("sp16_shared_sym", 0x11223344)],
                )
            )
            (ko_dir / "mod_01.ko").write_bytes(
                build_synthetic_ko(
                    versions=[
                        ("module_layout", 0x39B98A92),
                        ("sp16_shared_sym", 0x11223344),
                    ]
                )
            )
            for idx in range(2, 15):
                (ko_dir / f"mod_{idx:02d}.ko").write_bytes(
                    build_synthetic_ko(
                        versions=[("module_layout", 0x39B98A92), ("printk", 0x27E1A049)]
                    )
                )

            out_symvers = sandbox / "Module.symvers"
            out_manifest = sandbox / "symvers-manifest.json"
            ok_proc = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(out_symvers),
                "--out-manifest",
                str(out_manifest),
                "--verify-stock-ko-dir",
                str(ko_dir),
            )
            self.assertEqual(ok_proc.returncode, 0, msg=ok_proc.stdout + ok_proc.stderr)
            manifest = json.loads(out_manifest.read_text(encoding="utf-8"))
            self.assertEqual(len(manifest.get("verifiedStockModules", [])), 15)
            for mod_rep in manifest["verifiedStockModules"]:
                self.assertEqual(mod_rep["missingSymbols"], 0)
                self.assertEqual(mod_rep["crcMismatches"], 0)

            # Kill M-06b: 14 .ko modules must fail (< 15)
            mod14 = ko_dir / "mod_14.ko"
            mod14.unlink()
            fail_sym14 = sandbox / "fail14.symvers"
            fail_man14 = sandbox / "fail14.json"
            proc14 = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(fail_sym14),
                "--out-manifest",
                str(fail_man14),
                "--verify-stock-ko-dir",
                str(ko_dir),
            )
            self.assertNotEqual(proc14.returncode, 0)
            self.assertIn("require >= 15", proc14.stderr)
            self.assertFalse(fail_sym14.exists())
            self.assertFalse(fail_man14.exists())

            # Kill M-06c: 15 .ko modules with 1-bit flipped CRC in #15 must fail
            mod14.write_bytes(
                build_synthetic_ko(
                    versions=[("module_layout", 0x39B98A93), ("printk", 0x27E1A049)]
                )
            )
            fail_sym15 = sandbox / "fail15.symvers"
            fail_man15 = sandbox / "fail15.json"
            proc15 = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(fail_sym15),
                "--out-manifest",
                str(fail_man15),
                "--verify-stock-ko-dir",
                str(ko_dir),
            )
            self.assertNotEqual(proc15.returncode, 0)
            self.assertIn("CRC mismatch", proc15.stderr)
            self.assertFalse(fail_sym15.exists())
            self.assertFalse(fail_man15.exists())

    def test_override_sym_and_error_paths_preserve_disk(self) -> None:
        exports = [("printk", 0x27E1A049, "EXPORT_SYMBOL", 0x80350000)]
        uimage_bytes, kallsyms_text = build_synthetic_uimage_and_kallsyms(exports)
        real_ksymtab_start = next(
            line.split()[0]
            for line in kallsyms_text.splitlines()
            if line.endswith(" __start___ksymtab")
        )
        broken_kallsyms = kallsyms_text.replace(
            f"{real_ksymtab_start} R __start___ksymtab",
            "00000000 R __start___ksymtab",
        )

        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            uimage_path = sandbox / "uImage"
            kallsyms_path = sandbox / "kallsyms.txt"
            out_sym = sandbox / "Module.symvers"
            out_man = sandbox / "symvers.json"
            uimage_path.write_bytes(uimage_bytes)
            kallsyms_path.write_text(broken_kallsyms, encoding="utf-8")

            ok_override = run_extractor(
                "--uimage",
                str(uimage_path),
                "--kallsyms",
                str(kallsyms_path),
                "--out-symvers",
                str(out_sym),
                "--out-manifest",
                str(out_man),
                "--override-sym",
                f"__start___ksymtab=0x{real_ksymtab_start}",
            )
            self.assertEqual(
                ok_override.returncode, 0, msg=ok_override.stdout + ok_override.stderr
            )

        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            uimage_path = sandbox / "uImage"
            kallsyms_path = sandbox / "kallsyms.txt"
            uimage_path.write_bytes(uimage_bytes)
            kallsyms_path.write_text(kallsyms_text, encoding="utf-8")
            symvers_ok = sandbox / "Module.symvers"
            symvers_ok.write_text(
                "0x39b98a92\tmodule_layout\tvmlinux\tEXPORT_SYMBOL\n"
                "0x27e1a049\tprintk\tvmlinux\tEXPORT_SYMBOL\n",
                encoding="utf-8",
            )
            bad_symvers = sandbox / "Bad.symvers"
            bad_symvers.write_text("0x12345678\tprintk\tvmlinux\n", encoding="utf-8")

            tiny_uimage = sandbox / "tiny_uImage"
            tiny_uimage.write_bytes(b"\x00" * 32)
            dcrc_bad = bytearray(uimage_bytes)
            dcrc_bad[24] ^= 0x01
            dcrc_uimage = sandbox / "dcrc_uImage"
            dcrc_uimage.write_bytes(bytes(dcrc_bad))
            nogz_uimage = sandbox / "nogz_uImage"
            raw_hdr = struct.pack(">7I", UIMAGE_MAGIC, 0, 0, 16, 0x10008000, 0x10008000, 0)
            nogz_uimage.write_bytes(raw_hdr + b"\x00" * (64 - len(raw_hdr)) + b"\xAA" * 16)

            non_elf_ko = sandbox / "non_elf.ko"
            non_elf_ko.write_bytes(b"NOPE" + b"\x00" * 64)
            hardfloat_ko = sandbox / "hardfloat.ko"
            hardfloat_ko.write_bytes(
                build_synthetic_ko(e_flags=EF_ARM_EABI_VER5 | EF_ARM_ABI_FLOAT_HARD)
            )
            bad_reloc_ko = sandbox / "bad_reloc.ko"
            bad_reloc_ko.write_bytes(build_synthetic_ko(reloc_type=99))
            bad_off_ko = sandbox / "bad_off.ko"
            bad_off_ko.write_bytes(build_synthetic_ko(init_offset=0x10))
            missing_sym_ko = sandbox / "missing_sym.ko"
            missing_sym_ko.write_bytes(
                build_synthetic_ko(versions=[("nonexistent_sym", 0x12345678)])
            )

            before = snapshot_tree(sandbox)
            bad_invocations = [
                ("--check-abi", str(non_elf_ko)),
                ("--uimage", str(uimage_path)),
                (
                    "--uimage",
                    str(uimage_path),
                    "--kallsyms",
                    str(kallsyms_path),
                    "--out-symvers",
                    str(sandbox / "unused.sym"),
                    "--out-manifest",
                    str(sandbox / "unused.json"),
                    "--override-sym",
                    "bad_no_equals",
                ),
                (
                    "--uimage",
                    str(uimage_path),
                    "--kallsyms",
                    str(kallsyms_path),
                    "--out-symvers",
                    str(sandbox / "unused.sym"),
                    "--out-manifest",
                    str(sandbox / "unused.json"),
                    "--override-sym",
                    "sym=nothex",
                ),
                (
                    "--uimage",
                    str(tiny_uimage),
                    "--kallsyms",
                    str(kallsyms_path),
                    "--out-symvers",
                    str(sandbox / "unused.sym"),
                    "--out-manifest",
                    str(sandbox / "unused.json"),
                ),
                (
                    "--uimage",
                    str(dcrc_uimage),
                    "--kallsyms",
                    str(kallsyms_path),
                    "--out-symvers",
                    str(sandbox / "unused.sym"),
                    "--out-manifest",
                    str(sandbox / "unused.json"),
                ),
                (
                    "--uimage",
                    str(nogz_uimage),
                    "--kallsyms",
                    str(kallsyms_path),
                    "--out-symvers",
                    str(sandbox / "unused.sym"),
                    "--out-manifest",
                    str(sandbox / "unused.json"),
                ),
                ("--check-abi", str(non_elf_ko), "--symvers", str(symvers_ok)),
                ("--check-abi", str(hardfloat_ko), "--symvers", str(symvers_ok)),
                ("--check-abi", str(bad_reloc_ko), "--symvers", str(symvers_ok)),
                ("--check-abi", str(bad_off_ko), "--symvers", str(symvers_ok)),
                ("--check-abi", str(missing_sym_ko), "--symvers", str(symvers_ok)),
                ("--check-abi", str(bad_off_ko), "--symvers", str(bad_symvers)),
            ]
            for argv in bad_invocations:
                with self.subTest(argv=argv):
                    proc = run_extractor(*argv)
                    self.assertNotEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            self.assertEqual(before, snapshot_tree(sandbox))


if __name__ == "__main__":
    unittest.main()
