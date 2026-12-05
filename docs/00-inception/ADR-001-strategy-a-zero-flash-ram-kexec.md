---
id: ADR-001
title: "ADR-001: Strategy A — Zero-Flash Volatile RAM Kexec (`kexec_ram.ko` + 1:1 MMU-Off Trampoline)"
type: architecture-decision
status: accepted
date: 2026-12-05
target_profile: sp16-1.60 / imx6q-linux-3.0.101 / newkernel-v1
tags:
  - adr
  - adr-001
  - strategy-a
  - zero-flash
  - kexec-ram
  - modversions
  - pl310
  - imx6q
---

# ADR-001: Strategy A — Zero-Flash Volatile RAM Kexec (`kexec_ram.ko` + 1:1 MMU-Off Trampoline)

> **Decision ID:** `ADR-001`  
> **Status:** `Accepted (Binding — Wave 0)`  
> **Date:** `2026-12-05`  
> **Primary Author (Tier 1):** `chief-architect`  
> **Hardware Truth Anchors:** [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md) · `docs/01-hardware-specs/nxp-imx6q-kernel-reference.md` · `docs/00-inception/HARDWARE-DRIFT-LEDGER.md`

---

## 1. Context & Problem Statement

The Pioneer DJ TORAIZ SP-16 (`TSP-16`, `DWX3864` MAIN ASSY) runs an NXP `MCIMX6Q5EYM10AD` (`i.MX6Quad`, 4x Cortex-A9 @ `996 MHz`, `1 GiB` DDR3 `0x10000000..0x4FFFFFFF`, `0` swap) booting a legacy Freescale `L3.0.35` / `3.0.101` kernel from `256 MiB` SLC GPMI-NAND (`IC2601 MX30LF2G18AC-TI`). Attempting to boot a modern Linux kernel (`6.12 LTS`) on unmodified retail hardware confronts five hard stock constraints:

1. **`CONFIG_KEXEC` Disabled:** Stock `uImage` does not set `CONFIG_KEXEC`; calling `sys_kexec_load` returns `-ENOSYS`.
2. **Strict Module Versioning Without Force-Load:** Stock kernel compiles `CONFIG_MODULES=y`, `CONFIG_MODVERSIONS=y`, and `# CONFIG_MODULE_FORCE_LOAD is not set`, enforcing exact `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) and CRC checksums for every imported kernel symbol.
3. **Zero `__crc_*` Exports in `/proc/kallsyms`:** Although live `/proc/kallsyms` exposes `39,409` lines (`39,295` in static `uImage`), it exports `0` `__crc_*` entries. Stock module symbol CRCs reside exclusively in the `uImage` `vmlinux` `__kcrctab` / `__kcrctab_gpl` tables.
4. **Zero NAND Headroom & `5 MiB` Boot Ceiling:** Stock updater archives are at `100.0%` quota (`rootfs2.tar.gz` on `mtd5` = `2,422,834 B`; `pdj.tar.gz` on `mtd6` = `4,561,658 B`), and `U-Boot 2009.08-svn` (`mtd0`, `226,720 B`) hardcodes `bootargs_nand_A/B` to read only `0x500000` (`5 MiB`) from the `10 MiB` `mtd3`/`mtd4` partitions while setting `bootdelay=0` without `fdt`, `bootz`, or FIT support.
5. **Non-Negotiable `ZERO-FLASH` & Hardware Traps:** Any write to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1` risks irreversible unit bricking. Hardware traps (`H-05` `/dev/gpiodrv` read on pin `93`, `ERR-11` pin `133`, `INV-MS-BL`, `INV-MS-WDG`) remain active until the stock kernel is cleanly quiesced and exited.

---

## 2. Options Considered

| Strategy | Mechanism | Brick Risk | UART Required? | Verdict |
| :--- | :--- | :---: | :---: | :--- |
| **Strategy A (Selected): Zero-Flash RAM Kexec** | USB `bootmenu` folder app -> `launch-kernel.sh` -> `insmod kexec_ram.ko` -> 1:1 MMU-off stub -> `zImage+DTB` in DDR3 | **Zero** (RAM-only; pull USB + power-cycle restores stock `v1.60`) | **No** | **ACCEPTED** |
| **Strategy B: Stock U-Boot `bootm` Override** | Interrupt `bootdelay=0` on `UART1` (`CONFIG_ZERO_BOOTDELAY_CHECK`) or flash `mtd3`/`mtd4` `< 5 MiB` `uImage` | **High** if flashing NAND (`5 MiB` ceiling, `0 B` rootfs/pdj headroom) | **Yes** (`UART1` soldering) | Rejected for primary path |
| **Strategy C: Replace U-Boot in `mtd0`** | Rewrite `mtd0` with mainline U-Boot SPL (`K4B4G1646D-BCMA` MMDC + GPMI FCB/DBBT) | **Critical** (unrecoverable without `UART1` + USB SDP `download_mode`) | **Yes** | Rejected |

---

## 3. Architectural Decision (Strategy A)

We adopt **Strategy A** across the entire `projects/newkernel` stack:

```mermaid
flowchart TD
    USB["USB FAT32 (bootmenu 1.3.0 folder app)"] --> PRE["launch-kernel.sh + sp16_kexec_preflight"]
    PRE --> STAGE["Stage zImage+DTB + kexec_ram.ko in 128 MiB tmpfs"]
    STAGE --> QUIESCE["Detach LOG_RUN -> /dev/console; stop daemons; TX[102]=1 HardMute; sync + remount,ro"]
    QUIESCE --> MOD["insmod kexec_ram.ko (vermagic + __kcrctab CRCs verified against 15 stock .ko)"]
    MOD --> CPU["cpu_down(1..3); DMA quiesce; local IRQ/FIQ off; L1 flush; PL310 outer_flush_all + outer_disable"]
    CPU --> STUB["1:1 identity-mapped stub: clear SCTLR M/C/I, TLBIALL/BPIALL, copy payload -> load_addr"]
    STUB --> ENTRY["Jump: r0=0, r1=0xFFFFFFFF, r2=phys_dtb_or_atags -> Mainline 6.12 LTS zImage"]
```

### 3.1 `Module.symvers` Recovery via `stock-kbuild/`
Because `/proc/kallsyms` omits `__crc_*` symbols and `CONFIG_MODULE_FORCE_LOAD` is disabled, `stock-kbuild/` MUST reconstruct an authentic `Module.symvers` from the user's BYO-UPD `uImage` (`4,732,596 B`, `64`-byte `mkimage` header `0x27051956`, `loadaddr=0x10007fc0`, `entry=0x10008000`) by:
1. Decompressing the `zImage` piggy payload to obtain raw `vmlinux` (with `CONFIG_VMSPLIT_2G=y`, `PAGE_OFFSET=0x80000000`).
2. Parsing `__ksymtab`, `__ksymtab_gpl`, `__ksymtab_strings`, `__kcrctab`, and `__kcrctab_gpl` to pair every exported symbol name with its 32-bit CRC.
3. Cross-verifying extracted CRCs and `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) against all **15 stock `.ko` modules** (`snd-din-midi.ko`, `midi_thru.ko`, `g_midi2.ko`, `g_mass_storage2.ko`, `g_audio2.ko`, `drm.ko`, `vivante.ko`, `mxs-perfmon.ko`, `i2c-algo-bit.ko`, `autofs4.ko`, `fuse.ko`, `scsi_wait_scan.ko`, `nls_ascii.ko`, `tcrypt.ko`, `crc-ccitt.ko`). Any CRC mismatch aborts the build before generating `kexec_ram.ko`.

### 3.2 Mandatory Pre-Jump Quiesce & Hardware Safety Invariants
Before `kexec_ram.ko` executes the 1:1 MMU-off stub:
1. **Unit & Environment Guard:** `BOOTMENU_UNIT` MUST equal `sp16`.
2. **Log Detachment:** `$LOG_RUN` MUST be detached from `/media/` or `/mnt/` and redirected to `/dev/console` so USB/eMMC unmounts/remounts never fail with `EBUSY`.
3. **Graceful Stock Stop & HardMute:** Stop `EP085_Main_R` strictly via `SIGTERM` (never `SIGSEGV`/`SIGABRT`, which triggers `DebugSub::launchGdbserver` formatting `/dev/mtd12`), stop `bootmenu`, `dropbear`, `Xfbdev`, and `udevd`, and assert `TX[102]=1` HardMute on `/dev/subucom_spi0.1`.
4. **Filesystem Protection:** Execute `sync()` and remount `/mnt/emmc` and the USB stick read-only (`MS_REMOUNT | MS_RDONLY`) to eliminate FAT32 cluster corruption (`EROFS`).
5. **SMP & Outer Cache Teardown:** Offline secondary cores with `cpu_down(1..3)` (`CONFIG_HOTPLUG_CPU=y`), quiesce DMA (`SDMA`, `FEC`, `ECSPI`, `uSDHC`), mask interrupts, flush L1 D-cache, and invoke `outer_flush_all()` followed by `outer_disable()` on the ARM `PL310` L2 cache controller (`CONFIG_CACHE_L2X0=y`, `CONFIG_OUTER_CACHE=y`).
6. **Hardware Driver Safety:** Never open `/dev/gpiodrv` with `O_RDONLY`/`O_RDWR` (`H-05` pin `93` power-cut trap), keep `GPIO5_IO05` pin `133 = 0` (`ERR-11`), never write `/sys/class/backlight/backlight*` (`INV-MS-BL`), never open `/dev/watchdog` during normal runtime (`INV-MS-WDG`), and never touch forbidden flash/MCU nodes (`ZERO-FLASH`).

---

## 4. Consequences & Verification Criteria

- **Positive:** 100% reversible non-destructive boot; full `> 5 MiB` `zImage+DTB+initramfs` payload support; zero soldering required.
- **Negative / Trade-offs:** Boot passes transiently through stock `3.0.101` (`~10-15 s` cold boot before `bootmenu` handoff), and `kexec_ram.ko` requires exact BYO-UPD `uImage` CRC extraction on the developer host.
- **Verification Gate:** Verified in Wave 1-2 via host unit/contract tests (`tests/`), `Module.symvers` cross-verification against all 15 stock `.ko` modules, `armel` softfp cross-compile checks, QEMU/stub register-ABI validation, and `sp16_safety_preflight` (`0` `BLOCK` findings).
