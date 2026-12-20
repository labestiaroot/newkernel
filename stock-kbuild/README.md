# `stock-kbuild/` — Stock `3.0.101` `Module.symvers` Extractor & Minimal Kbuild Shim

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-003`](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Solves the stock TORAIZ SP-16 kernel `CONFIG_MODVERSIONS=y` / `# CONFIG_MODULE_FORCE_LOAD` requirement without committing Pioneer DJ binaries or full Freescale `3.0.101` kernel trees to Git.

## Offline DJS-1000 checks

The default profile remains SP-16. Select the DJS-1000 profile explicitly for
both extraction and validation. Use the kernel image, symbol map and stock
modules from the same release. The [lock file](upstream-ref.lock.json) defines
the supported release suffix and minimum module count for each board.

~~~sh
python3 stock-kbuild/extract_symvers.py --board djs1000 \
  --uimage "$IMAGE" --kallsyms "$SYMBOL_MAP" --verify-stock-ko-dir "$MODULES" \
  --out-symvers "$WORK_DIR/Module.symvers" --out-manifest "$WORK_DIR/manifest.json"
python3 stock-kbuild/extract_symvers.py --board djs1000 \
  --check-abi "$MODULE" --symvers "$WORK_DIR/Module.symvers"
~~~

Use a separate work directory outside the checkout. Extraction checks the kernel
release and the stock modules' version strings and symbol CRCs. The second command
checks a candidate module against the supplied table. Use the table from the
first command. A symbol table alone does not identify its board.

A pass covers the module ABI only. The stock build and boot scripts still target
the SP-16. Memory reservations, hardware shutdown and the DJS loader handoff
require separate verification.

## SP-16 responsibilities
- **`uImage` Unpacking & `__kcrctab` Extraction:** Unpacks a user-supplied BYO-UPD `uImage` (`4,732,596 B`, `0x27051956` header, `PAGE_OFFSET=0x80000000`), locates `__ksymtab`, `__ksymtab_gpl`, `__ksymtab_strings`, `__kcrctab`, and `__kcrctab_gpl`, and generates a clean Kbuild `Module.symvers` plus `symvers-manifest.json`.
- **15-Module Stock `.ko` Cross-Verification:** Validates extracted CRCs and `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) against all `15` stock `.ko` files (`5` Pioneer custom + `10` upstream) and fails hard on any mismatch or missing symbol.
- **Minimal Out-of-Tree Kbuild Headers:** Provides minimal ABI-compatible headers/scripts needed to compile `loader/kexec_ram.ko` cleanly with `arm-linux-gnueabi` (`softfp`).
- **Clean-Room Rule:** Never commit extracted `uImage`, `vmlinux`, or stock `.ko` binaries; inputs live in untracked build staging or `fixtures/` synthetic tests only.
