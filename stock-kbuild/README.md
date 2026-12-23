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

A pass covers the module ABI only. Memory reservations, hardware shutdown
and the DJS loader handoff require separate verification.

### Prepare a DJS preflight

Use a prepared DJS GPL tree with the matching stock configuration and release.
Place the verified DJS `Module.symvers` at its root. Keep this tree separate
from the SP-16 tree. Use the export manifest from the same extraction and a
complete stock report with the runtime lookup names. Choose a new private
output directory outside the checkout.

~~~sh
DJS_KSRC_DIR="$DJS_TREE" OUT_DIR="$MODULE_OUT" sh loader/build-loader.sh --board djs1000
make -C bootmenu-app/panel-mute CROSS_COMPILE=arm-linux-gnueabi- BUILD_DIR="$WORK_DIR"
python3 stock-kbuild/prepare_djs_loader.py \
  --module "$MODULE_OUT/djs1000/kexec_ram.ko" --symvers "$DJS_TREE/Module.symvers" \
  --mute-tool "$WORK_DIR/panel-mute" --manifest "$WORK_DIR/manifest.json" \
  --build-dir "$WORK_DIR/build-kernel-6.12" --report "$REPORT" --output "$PRIVATE_DIR/djs1000"
~~~

The tool checks the module ABI and board tag, the exported CRCs, the stock
report and the DJS build layout. It appends the DJS DTB to the shared zImage.
A report with a `==== runtime text offsets` section must include exactly the
`offset` lines from `loader.abi`, in any order. Values are decimal byte offsets
from the running kernel's `_stext`. Older reports without the section produce
a warning. The launcher still checks the running kernel independently.
Add `--tree peripherals` for an image that starts apps. The layout check and the
QEMU smoke test take the same option.
The output contains the image, module, mute helper, stock release and symbol offsets in
`loader.abi`, and their SHA-256 manifest. Keep the input files from one stable
build. Digests detect accidental changes, but do not authenticate the source.
The bundle contains no launch script and is excluded from SP-16 packaging.
See [read-only preflight](../bootmenu-app/README.md#djs-1000).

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
The window and pad come from the loader header, and the loader checks the same
rules at run time. With a build directory, the zImage size table must match the
linked kernel span. The offline check requires the six-word ARM 6.12 record,
the expected text offset and 64 KiB heap. It rejects usable memory overrides
that could change the decompression base. It models separate inputs at the default
address. It does not track live DMA or authorize a boot. Keep reports and build artifacts outside the repository.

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

The kernel CI job prints the three byte counts in the **Measure DJS kernel
footprint** step. Copy the line beginning with `--image-bytes` after the
report argument in the manual command above. To produce that line locally
from the same build directory, run the following command.

~~~sh
python3 stock-kbuild/check_djs_layout.py --measure-build "$WORK_DIR/build-kernel-6.12"
~~~

Measurement runs without a stock report and leaves the capture on your
machine. It checks the build inputs, including the disabled USB host and
peripheral nodes. It makes no claim about available memory on a device.
The kernel includes the current SP-16 initramfs. Measure again after any
change to the kernel, initramfs or DJS tree.

For the shutdown command include three more sections before the end marker.
Use `==== /sys/devices/system/cpu/online` with the online CPU list,
`==== loaded module names` with the first field of each /proc/modules row,
and `==== driver bindings` with one `/sys/.../driver -> target` line per
binding. Include the USB device and interface driver links. Keep all three
sections from the same capture.

A bootmenu capture normally shows secondary CPUs. The shutdown check reports
them as a blocker and returns 1. Missing sections also fail. Exit zero means
only that no listed blocker was in the supplied snapshot. The check leaves the
hardware untouched and never unloads modules.

To look for activity after client shutdown, compare two independent RAM
captures from the same boot. Take both with only CPU 0 online. Include
the original single-CPU GIC rows under `==== relevant interrupts` in each.

~~~sh
python3 stock-kbuild/check_djs_shutdown.py "$AFTER" --baseline "$BEFORE"
~~~

When present, the storage and Ethernet sections must show no writable
storage and no IFF_UP flag on eth0. Older reports without these sections
cannot establish those conditions.

Both samples must pass the snapshot checks. USB devices and the MIDI gadget may
stay bound, since the loader stops both controllers itself. A changed module,
binding, IRQ owner or counter blocks the comparison. Shared IRQ activity cannot
identify which endpoint fired. Quiet interrupts cannot establish DMA completion.
The checker cannot verify when a capture was taken. It never grants boot
permission.

### Boot the DJS tree in QEMU

The kernel CI job boots each build with the DJS tree in QEMU. To repeat it
locally, put `qemu-system-arm`, `fdtget` and `fdtput` on PATH and use the
same build directory.

~~~sh
python3 stock-kbuild/qemu_djs.py --build-dir "$WORK_DIR/build-kernel-6.12"
~~~

The runner first applies the build checks above. It then copies the DJS tree
to a temporary directory and, in the copy only, enables the `serial0` UART
without DMA and points `/chosen` at it. SabreLite boots the zImage on four cores and
1 GiB with no network or storage. The [diagnostic boot](../docs/01-bringup/DJS1000-DIAGNOSTIC.md)
checks the kernel, model, online CPUs, mounts, RAM and timer interrupts
before accepting the smoke pass.
A panic, an RCU stall, a timeout or a nonzero QEMU exit fails the run.

A pass shows only that the kernel, the DJS tree and the initramfs start on
the same SoC. SabreLite has none of the DJS board parts, so the run tests no
pins, audio, USB, display, power or stock handoff. It never touches a unit.

### DJS handoff requirements

The DJS uses the [loader](../loader/README.md)'s SP-16 shutdown. Keep the DJS
launcher guard in place until a unit has passed it. Before the module loads, all
inputs must be in RAM, all storage read-only, Ethernet down and CPU 0 the only
one online. The offline commands above cannot certify a physical shutdown.

## SP-16 responsibilities
- **`uImage` Unpacking & `__kcrctab` Extraction:** Unpacks a user-supplied BYO-UPD `uImage` (`4,732,596 B`, `0x27051956` header, `PAGE_OFFSET=0x80000000`), locates `__ksymtab`, `__ksymtab_gpl`, `__ksymtab_strings`, `__kcrctab`, and `__kcrctab_gpl`, and generates a clean Kbuild `Module.symvers` plus `symvers-manifest.json`.
- **15-Module Stock `.ko` Cross-Verification:** Validates extracted CRCs and `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) against all `15` stock `.ko` files (`5` Pioneer custom + `10` upstream) and fails hard on any mismatch or missing symbol.
- **Minimal Out-of-Tree Kbuild Headers:** Provides minimal ABI-compatible headers/scripts needed to compile `loader/kexec_ram.ko` cleanly with `arm-linux-gnueabi` (`softfp`).
- **Clean-Room Rule:** Never commit extracted `uImage`, `vmlinux`, or stock `.ko` binaries; inputs live in untracked build staging or `fixtures/` synthetic tests only.
