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

### Check a proposed DJS memory layout

Run the host check with byte counts from the same build. Use the compressed
zImage size before appending a DTB. For the uncompressed kernel include BSS
and alignment gaps from the linked image. Count an embedded initramfs only
as part of that image. Pass an external initrd separately with `--initrd-bytes`.

~~~sh
python3 stock-kbuild/check_djs_layout.py "$REPORT" \
  --image-bytes "$ZIMAGE_BYTES" --dtb-bytes "$DTB_BYTES" \
  --kernel-bytes "$KERNEL_FOOTPRINT"
~~~

Use a plain text capture from one stock DJS session with the Pioneer app stopped.
The first two lines below identify the session and give the fixed framebuffer
fields from FBIOGET_FSCREENINFO. Replace the angle brackets with observed values.
Keep the full iomem listing, including nested reservations. Other sections may
start with `==== ` followed by a name.

~~~text
DJS-1000 stock Linux under bootmenu, Pioneer app stopped
fb0 smem_start=0x<hex> smem_len=<bytes> line_length=<bytes>
==== /proc/sys/kernel/osrelease
<kernel release>
==== /proc/iomem
<complete iomem listing>
==== end
~~~

Exit zero means the proposed ranges fit the captured map and the 64 MiB staging
window in the [loader contract](../docs/00-inception/LOADER-ABI-CONTRACT.md).
The check models separate loader inputs at the default address. It does not
inspect binaries, verify decompressor scratch space, track live DMA or authorize
a boot. Keep reports and build artifacts outside the repository.

### Inspect a build and a stock shutdown snapshot

After a full kernel build, use the ARM output directory with `fdtget` on PATH.
Keep all inputs from one build. The DJS tree stays in the build directory.

~~~sh
python3 stock-kbuild/check_djs_layout.py "$REPORT" --build-dir "$WORK_DIR/build-kernel-6.12"
python3 stock-kbuild/check_djs_shutdown.py "$REPORT"
~~~

Build mode uses System.map to measure the span from _text to _end, including
BSS. It checks the raw Image length, standalone zImage header, DJS identity,
RAM declaration and disabled eMMC and NAND nodes. It cannot establish that
the files belong to one build or that the initramfs is suitable for the DJS.
Use either build mode or manual dimensions. Neither command creates a package.

For the second command include three more sections before the end marker.
Use `==== /sys/devices/system/cpu/online` with the online CPU list,
`==== loaded module names` with the first field of each /proc/modules row,
and `==== driver bindings` with one `/sys/.../driver -> target` line per
binding. Include the USB device and interface driver links. Keep all three
sections from the same capture.

A bootmenu capture normally shows secondary CPUs, the USB MIDI gadget and
the storage device holding the report. The shutdown check reports these as
blockers and returns 1. Missing sections also fail. Exit zero means only that
these blockers were absent from the supplied snapshot. A host controller
halt cannot establish that device-mode USB endpoints have drained. The
check leaves the hardware untouched and never unloads modules.

## SP-16 responsibilities
- **`uImage` Unpacking & `__kcrctab` Extraction:** Unpacks a user-supplied BYO-UPD `uImage` (`4,732,596 B`, `0x27051956` header, `PAGE_OFFSET=0x80000000`), locates `__ksymtab`, `__ksymtab_gpl`, `__ksymtab_strings`, `__kcrctab`, and `__kcrctab_gpl`, and generates a clean Kbuild `Module.symvers` plus `symvers-manifest.json`.
- **15-Module Stock `.ko` Cross-Verification:** Validates extracted CRCs and `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) against all `15` stock `.ko` files (`5` Pioneer custom + `10` upstream) and fails hard on any mismatch or missing symbol.
- **Minimal Out-of-Tree Kbuild Headers:** Provides minimal ABI-compatible headers/scripts needed to compile `loader/kexec_ram.ko` cleanly with `arm-linux-gnueabi` (`softfp`).
- **Clean-Room Rule:** Never commit extracted `uImage`, `vmlinux`, or stock `.ko` binaries; inputs live in untracked build staging or `fixtures/` synthetic tests only.
