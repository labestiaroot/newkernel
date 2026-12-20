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

A bootmenu capture normally shows secondary CPUs, the USB MIDI gadget and
the storage device holding the report. The shutdown check reports these as
blockers and returns 1. Missing sections also fail. Exit zero means only that
these blockers were absent from the supplied snapshot. A host controller
halt cannot establish that device-mode USB endpoints have drained. The
check leaves the hardware untouched and never unloads modules.

### Boot the DJS tree in QEMU

The kernel CI job boots each build with the DJS tree in QEMU. To repeat it
locally, put `qemu-system-arm`, `fdtget` and `fdtput` on PATH and use the
same build directory.

~~~sh
python3 stock-kbuild/qemu_djs.py --build-dir "$WORK_DIR/build-kernel-6.12"
~~~

The runner first applies the build checks above. It then copies the DJS tree
to a temporary directory and, in the copy only, enables the `serial0` UART
without DMA and points `/chosen` at it. QEMU's SabreLite machine boots the
zImage with that copy on four cores and 1 GiB, with no network and no
storage. The Stage 3 init must print its milestones in order: the 6.12
kernel, the DJS model, the CPU list, the zero-flash check and the smoke pass.
A panic, an RCU stall, a timeout or a nonzero QEMU exit fails the run.

A pass shows only that the kernel, the DJS tree and the initramfs start on
the same SoC. SabreLite has none of the DJS board parts, so the run tests no
pins, audio, USB, display, power or stock handoff. It never touches a unit.

### DJS handoff requirements

Keep the DJS launcher guard in place. Treat the following checks as ordered
requirements for a future diagnostic. The offline commands above cannot
complete them.

1. Keep the stock drivers in control while checking the board, kernel, payload
   and recovery path. Stage all inputs in RAM. Finish storage access before
   releasing the USB stick. Confirm internal storage has no pending requests.
2. Stop new MIDI submissions and close ALSA clients. Keep the USB MIDI module
   loaded. Prevent reconnection, drain deferred work, then verify that both
   device endpoints have stopped and their queues have emptied. Treat a flush
   timeout or unknown endpoint state as a failure. A disconnect alone leaves
   the controller able to accept a new configuration.
3. Check the USB host separately after storage release. Confirm the host
   schedules have stopped. Verify Ethernet, SDMA, SPI and card controller
   completion through their owners. Account for active display scanout in
   the memory map. A driver binding or interrupt count cannot show DMA idle.
4. Verify CPU 0 is the only online CPU. Recheck the live allocations and all
   idle conditions before transferring control. Stop before the irreversible
   part of handoff if any check is unavailable. Do not use a hardware reset
   as evidence of successful shutdown.

## SP-16 responsibilities
- **`uImage` Unpacking & `__kcrctab` Extraction:** Unpacks a user-supplied BYO-UPD `uImage` (`4,732,596 B`, `0x27051956` header, `PAGE_OFFSET=0x80000000`), locates `__ksymtab`, `__ksymtab_gpl`, `__ksymtab_strings`, `__kcrctab`, and `__kcrctab_gpl`, and generates a clean Kbuild `Module.symvers` plus `symvers-manifest.json`.
- **15-Module Stock `.ko` Cross-Verification:** Validates extracted CRCs and `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) against all `15` stock `.ko` files (`5` Pioneer custom + `10` upstream) and fails hard on any mismatch or missing symbol.
- **Minimal Out-of-Tree Kbuild Headers:** Provides minimal ABI-compatible headers/scripts needed to compile `loader/kexec_ram.ko` cleanly with `arm-linux-gnueabi` (`softfp`).
- **Clean-Room Rule:** Never commit extracted `uImage`, `vmlinux`, or stock `.ko` binaries; inputs live in untracked build staging or `fixtures/` synthetic tests only.
