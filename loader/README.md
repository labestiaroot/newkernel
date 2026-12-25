# `loader/` — Volatile RAM Kexec Kernel Module (`kexec_ram.ko`)

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`AGENTS.md`](./AGENTS.md)

## Charter & Scope
Implements the out-of-tree Linux `3.0.101-2790-gc248ed7` kernel module `kexec_ram.ko` that enables Strategy A non-destructive volatile DDR3 kernel replacement when `CONFIG_KEXEC` is disabled in the stock TORAIZ SP-16 kernel.

## DJS-1000 build

The default build targets the SP-16. For the [DJS bundle](../stock-kbuild/README.md#prepare-a-djs-bundle),
`build-loader.sh --board djs1000` builds against the DJS stock tree. The module
carries a board tag and checks the running release at initialization. The SP-16
and DJS modules are not interchangeable. Both run the same shutdown and jump.

The DJS handoff has run on one unit.

## Responsibilities
- **Exact ABI & `vermagic` Compliance:** Built against `stock-kbuild/` extracted `Module.symvers` (`__kcrctab`) so `insmod` succeeds with `vermagic` `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` without `MODULE_FORCE_LOAD`.
- **Dual Staging Interface:**
  - `L1` module parameters: `image_path`, `cmdline`, `load_addr` (default `0x12000000`), `atags_addr` (`0` for appended/external DTB), `wdt_timeout_sec` (`0` or `10..128`), `ramoops_probe` (`0|1`), `bands` (`0` leaves the amber and cyan bands out, default `1`), `ubi_devices` (the number of attached UBI devices, required).
  - `L2` `/proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status}` interface (`status` mode `0400`) with strict bounds/magic checks (`0x016F2818`, `0xD00DFEED`), `+4 MiB` `SP16_ZIMAGE_BSS_PAD_BYTES` after every zImage, and deterministic errnos (`-EINVAL`, `-ENOENT`, `-ENOMEM`, `-EFAULT`, `-EBUSY`).
- **Layout Check Before Handoff:** The whole copy stays within the 64 MiB staging window. The zImage's own size table gives the unpacked kernel and its BSS, which must end at or below `load_addr`. Neither the copy nor the unpacked kernel may cover the live `fb0` scanout. Invalid layouts fail before allocation. A missing lock or changed framebuffer range returns `-EBUSY`.
- **Pre-Jump Hardware Quiesce (`41a3187` Verified Live):** Enforce `num_online_cpus() == 1`, use stock `vmlinux` `__get_free_pages()`/`free_pages()` + explicit `VMSPLIT_2G` `sp16_va_to_phys()`, run CCGR-guarded MMIO quiesce (`FEC0`, `USBH1`/`USB_OTG`, `SDMA`, `GPC IMR1..4`, `GPT1`, `GICD`/`GICC`, `SRC`/`SCU`, `CCM_CLPCR=0x79`), record the result (below), `setup_mm_for_reboot(0)` -> `v7_flush_kern_cache_all()` -> `outer_flush_all()` -> `outer_disable()` -> `PL310 INTR_CLEAR` before branching to `stub/`.
- **Confirmed Stop:** The loader refuses the handoff if it cannot map the registers of every part. Ethernet, both USB ports and SDMA each get a timed wait to confirm they stopped. SD and eMMC are only watched until their last transfer ends. A GPU or VPU that still has power and a clock is only reported. The jump is past the point of refusal, so the loader passes the parts that did not confirm as `sp16_quiesce=0x........` on the new command line. The bits are in `kexec_validate.h`, and the app start logs them in words as `SP16_K612_QUIESCE`.
- **Internal Flash Hold:** On both units the loader suspends the stock NAND driver before anything else is stopped. The suspend waits for the running operation and holds back every later one, including UBI's background writes. Stock can still mark a bad block without that hold, so the UBI and UBIFS threads must be idle first, for which the loader waits up to 5 seconds. Those threads and all 16 APBH DMA channels are checked again with interrupts masked, right before the jump. Work left at either point returns `-EBUSY`. The number of UBI threads must match `ubi_devices`, otherwise the loader returns `-ESRCH`. A refusal before the jump resumes the driver. The loader never reads, writes or erases the flash.
- **Refusal Messages:** Every refused launch logs the step that failed and its error code in the kernel log. The watchdog, when asked for, starts last, so a refused jump leaves it off.
- **Non-Negotiable Boundaries:** Respect `VMSPLIT_2G` (`PAGE_OFFSET=0x80000000`, `PHYS_OFFSET=0x10000000`), protect `0x4FF00000..0x4FFFFFFF` (`ramoops`), never access `MTD`/`eMMC` contents or `/dev/gpiodrv` read paths, and never edit `tests/`.
