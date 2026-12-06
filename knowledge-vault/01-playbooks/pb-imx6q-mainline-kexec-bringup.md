---
title: "i.MX6Q Strategy A Mainline Kexec Bring-Up Playbook"
type: playbook
date: "2026-12-06"
tags: [sp16, imx6q, kexec, strategy-a, zero-flash, modversions, pl310, bootmenu]
aliases: [pb-imx6q-mainline-kexec-bringup]
---

# i.MX6Q Strategy A Mainline Kexec Bring-Up Playbook

> **Vault Index:** [`_index.md`](../_index.md) · **Forensic Baseline:** [`w1-stock-uimage-and-ko-abi-dossier.md`](../02-forensics/w1-stock-uimage-and-ko-abi-dossier.md)  
> **Governing Specs:** [`LOADER-ABI-CONTRACT.md`](../../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](../../docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md)  
> **Compliance:** `INV-FW-03` Clean-Room (`0` RFC 1918 IPs, `0` host user paths, `0` MACs, `0` `dm-crypt` material)

This playbook consolidates the battle-tested Strategy A (Zero-Flash volatile DRAM kexec) sequence for booting mainline Linux `6.12.120` LTS on the Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`) from stock `3.0.101-2790-gc248ed7`.

---

## 1. Stock `3.0.101` `Module.symvers` & `vermagic` ABI Rules

1. **Deterministic CRC Extraction ([`extract_symvers.py`](../../stock-kbuild/extract_symvers.py)):**
   - Unpack stock `uImage` at file offset `0x4874` (`zImage` payload `0x4834`) to recover the `11,827,588 B` raw ARM `vmlinux` `Image` mapped at `0x80008000`.
   - Pair `__ksymtab` (`3,309` entries) + `__ksymtab_gpl` (`1,790` entries) with `__kcrctab` + `__kcrctab_gpl` to emit all **`5,099` `Module.symvers` exports** with **`15/15` stock `.ko` CRC parity** (`0` missing symbols, `0` CRC mismatches).
2. **Exact `vermagic` & `struct module` Layout:**
   - Preserve the mandatory trailing `0x20` ASCII space in `.modinfo`:
     `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 "`
   - Compile with `CONFIG_SMP=y`, `CONFIG_PREEMPT=y`, `CONFIG_MODULE_UNLOAD=y`, `CONFIG_MODVERSIONS=y`, and `CONFIG_ARM_UNWIND=y` so `.gnu.linkonce.this_module` measures **`0x140`** bytes (`init_module` at `0x0bc`, `cleanup_module` at `0x138`).
   - Use soft-float AAPCS (`arm-linux-gnueabi-gcc`, `-msoft-float -mabi=aapcs-linux -march=armv7-a -marm`) matching `e_flags = 0x05000000` (`Tag_ABI_VFP_args` omitted; never `armhf`).

---

## 2. `bootmenu-app/launch-kernel.sh` Target Safety Sequence

Implemented in [`bootmenu-app/launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh) for BusyBox `ash` / POSIX `sh` with deterministic exit codes `0..4`:

1. **Zero-Mutation Preflight (`exit 1` / `2`):**
   - Require `BOOTMENU_UNIT=sp16` and `uname -r` matching `3.0.101*` before any filesystem or process mutation.
   - Validate `SP16_WDT_TIMEOUT_SEC` (`0` or `10..128`), `SP16_RAMOOPS_PROBE` (`0|1`), single-filename `SP16_IMAGE_NAME`, and reject `..` traversal and symlinks (`-L`).
   - Verify `kexec_ram.ko` and `zImage-sp16-dtb` against `SHA256SUMS.txt` using **`openssl dgst -sha256`** (stock BusyBox omits `sha256sum`).
   - Inspect `/proc/[0-9]*/fd` passively (`check_watchdog_passive`); never open `/dev/watchdog`.
2. **Dedicated `tmpfs` Staging & `fb0` Pan Reset:**
   - Mount a dedicated `64m` `tmpfs` at `/dev/kexec-stage` (avoiding the small `/tmp` mount), copy `kexec_ram.ko` and kernel image, `sync`, and invoke `sp16-fb-postcode --query-paddr --pan-reset` if executable.
3. **`$LOG_RUN` & Inherited FD Detachment (Dash-Safe `stderr`):**
   - Redirect FDs `0/1/2` away from the FAT32 USB stick onto `/dev/console` (`exec </dev/null >"$CONSOLE_DEV" 2>&1`) after probing `exec >"$CONSOLE_DEV"` in a subshell so `stderr` remains intact in `dash`/BusyBox `sh` if `/dev/console` fails, then close inherited FDs `3..9` (`exec 3>&- ... 9>&-`).
4. **Daemon Quiesce (`SIGTERM`-Only for `EP085_Main_R`):**
   - Send **`killall -TERM`** to `EP085_Main_R` (`run.sh`, `dropbear`, `Xfbdev`, `udevd`, `syslogd`, `klogd`), wait `1 s`, then send `-KILL` only to auxiliary daemons (`run.sh`, `dropbear`, `Xfbdev`, `udevd`). Never `SIGKILL` `EP085_Main_R` so it does not trigger an `mtd12` crash dump.
5. **Read-Only Storage Lock Before `insmod` (`exit 3`):**
   - Run `sync`, check `pwd` and **`cd /`** if inside `/mnt/emmc` or `/media/usb1/sda1`, run `mount -o remount,ro` (with `umount` fallback), and double-check via **`is_mounted_rw`** before offlining `cpu1..cpu3` and calling `insmod`.

---

## 3. `kexec_ram.ko` Ring-0 Quiesce & 1:1 ARMv7 Trampoline

Implemented across [`loader/kexec_ram.c`](../../loader/kexec_ram.c) and [`stub/kexec_trampoline.S`](../../stub/kexec_trampoline.S):

1. **SMP Offline Gate & Safe Page Allocation:**
   - Reject handoff (`-EBUSY`) unless `num_online_cpus() == 1` (`cpu1..cpu3` parked via `cpu_down(1..3)` / sysfs offline).
   - Exclude destination range (`load_addr=0x12000000`) and the `1 MiB` `ramoops` window (**`0x4FF00000..0x4FFFFFFF`**) in `sp16_phys_is_safe()` when allocating staged pages, trampoline page, args page, and chunk descriptors.
2. **Page-Safe Appended FDT Validation:**
   - `sp16_payload_validate_zimage()` reads `z_end - z_start` from the `zImage` header and uses `sp16_payload_read_bytes()` across page-backed `sp16_payload_buf` segments to verify an appended FDT (`0xD00DFEED` and `fdt_totalsize`) without assuming contiguous virtual memory.
3. **Optional `WDOG1` & `ramoops` Pre-Jump Safety:**
   - When `wdt_timeout_sec` (`10..128`, default `60 s` on bring-up) is requested, arm i.MX6 `WDOG1` MMIO (`0x020BC000`: `WCR` + `WSR` `0x5555`/`0xAAAA`) so an unresponsive target recovers cleanly to stock U-Boot/NAND.
   - Optionally paint `fb0` Band 0 Amber (`0xFC00`) and write the `SP16` retention header at `0x4FF00000`.
4. **Ring-0 Quiesce (`sp16_kexec_ring0_quiesce_and_jump`) & MMU-Off Jump:**
   - Execute `local_irq_disable()`, `local_fiq_disable()`, `v7_flush_kern_cache_all()`, `PL310` **`outer_flush_all()` + `outer_disable()`**, `setup_mm_for_reboot(0)`, `dsb(); isb()`.
   - Jump into the `<= 4 KiB` identity-mapped trampoline, which masks `IRQ`/`FIQ`, clears `SCTLR` **`0x1005`** (`M=0x1`, `C=0x4`, `I=0x1000`), invalidates `ICIALLU`/`BPIALL`/`TLBIALL`, copies chunk descriptors, and branches to `load_addr` with `r0=0`, `r1=0xFFFFFFFF` (appended DTB), `r2=0`.

---

## 4. Host Removable USB Staging (`tools/stage-usb.ps1`)

[`tools/stage-usb.ps1`](../../tools/stage-usb.ps1) enforces fail-closed removable media and path integrity on Windows hosts:

- **Removable USB Media Only:** Requires `Win32_LogicalDisk` `DriveType -eq 2`, `FileSystem -eq 'FAT32'`, and `Get-Partition | Get-Disk` **`BusType -eq 'USB'`** (wrapped in `@($usbDisk)` for `Set-StrictMode -Version Latest`).
- **Path & Reparse-Point Hygiene:** Rejects NUL bytes, UNC paths (`\\`, `//`), parent traversal (`..`), and segmented internal flash device strings; walks all ancestor directories, subdirectories, and files with `Assert-NoReparsePoint` (`FileAttributes::ReparsePoint`) plus canonical root prefix checks before writing `SHA256SUMS.txt` atomically with `LF` line endings.
