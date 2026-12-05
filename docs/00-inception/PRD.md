---
id: newkernel-prd
title: "Product Requirements Document (PRD) — Project newkernel (Strategy A: Zero-Flash Volatile Mainline Linux 6.12 LTS on TORAIZ SP-16)"
version: "1.0.0"
status: "SEALED FOR WAVE 1"
date: "2026-12-05"
owner: "product-director (Tier 1)"
license: "GPL-2.0-only"
repository: "labestiaroot/newkernel (private until Wave 6 Red Team gate)"
clean_room_policy: "INV-FW-03"
---

# Product Requirements Document (PRD) — `projects/newkernel`

> **Document Status:** `SEALED FOR WAVE 1` (Wave 0 Inception & Spec-First)  
> **Repository / License:** `labestiaroot/newkernel` (`GPL-2.0-only`, private until Wave 6 Red Team Gate)  
> **Owner (Tier 1):** `product-director` (aligned with `chief-architect` and `security-director`)  
> **Related Wave 0 Specifications:** [`ROADMAP.md`](../ROADMAP.md) · [`FILE-MAP.md`](../FILE-MAP.md) · [`ADR-001-strategy-a-zero-flash-ram-kexec.md`](./ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md) · [`THREAT-MODEL.md`](./THREAT-MODEL.md) · [`USER-WORKFLOW-MATRIX.md`](./USER-WORKFLOW-MATRIX.md) · `docs/00-inception/SPEC-TO-TEST-MATRIX.md` (Wave 0 QA Matrix)  
> **Workspace Truth References:** [`nxp-imx6q-kernel-reference.md`](../../../../docs/01-hardware-specs/nxp-imx6q-kernel-reference.md) · [`HARDWARE-DRIFT-LEDGER.md`](../../../../docs/00-inception/HARDWARE-DRIFT-LEDGER.md) · [`sp16_kexec_guard.c`](../../../sp16-hal/src/common/sp16_kexec_guard.c) · [`bootmenu/README.md`](../../../bootmenu/README.md)

---

## 1. Vision & Problem Statement

### 1.1 Hardware Target Baseline (`DWX3864`)
`projects/newkernel` delivers a clean-room, **Strategy A (Zero-Flash Volatile DRAM Boot)** port of **Mainline Linux 6.12 LTS (`PREEMPT_RT`)** with open-source **`etnaviv` / Mesa DRM/KMS** graphics (zero proprietary `galcore` blobs) for the **Pioneer DJ TORAIZ SP-16 (`TSP-16`)**:

| Hardware Attribute | Verified Baseline Value |
| :--- | :--- |
| **Main PCB & SoC (`IC2000`)** | `DWX3864` (`MAIN ASSY`), NXP `MCIMX6Q5EYM10AD` (`i.MX6Quad`, 4x ARMv7-A Cortex-A9 `r2p10` @ `996 MHz`, `VFPv3-D32` + `NEONv1`, `PL310` `1 MiB` L2 cache) |
| **DDR3 RAM (`IC2300` + `IC2301`)** | `2x Samsung K4B4G1646D-BCMA` (`1 GiB` physical `0x10000000..0x4FFFFFFF`, `1,016,612 KiB` OS-visible, `0` swap, `MMDC` `528 MHz`) |
| **Stock Bootloader (`mtd0`)** | `U-Boot 2009.08-svn` (`226,720 B`), `MACH_TYPE 0x0F8C` (`3980`), ATAGS at `0x10000100`, `loadaddr=0x10007fc0`, `#undef CONFIG_OF_LIBFDT`, `#undef CONFIG_SECURE_BOOT`, no `bootz` |
| **Stock Kernel** | `Linux 3.0.101-2790-gc248ed7 #4 SMP PREEMPT armv7l` (Freescale LTIB `L3.0.35`, `# CONFIG_USE_OF is not set`, `CONFIG_VMSPLIT_2G=y`, `PAGE_OFFSET=0x80000000`) |
| **Stock `vermagic`** | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` |
| **Internal Storage (Read-Only / Untouched)** | `IC2601` Macronix `MX30LF2G18AC-TI` `256 MiB` SLC GPMI-NAND (`mtd0..mtd15`); `IC3800` Toshiba `8 GB` eMMC on `uSDHC3` (`/mnt/emmc`) |
| **Networking (`eth0`)** | `IC2602 LAN8720A-CP` (`100Base-TX` RMII PHY ONLY, `PHYAD=1`, `enet_clk=50 MHz`, `GPIO2_IO14` reset, `IRQ 150`, IPv4-only) |
| **Display & Backlight** | `CWX4352` `800x480` WVGA 16bpp `RGB565` over `LVDS0` (`IC7000 BU90R104`, `33 MHz` pixel clock) + `IC7101 BD81A04EFV-M` (`PWM2`, `/dev/backlight` `156:0`) |

### 1.2 Root Technical Problems Solved by `newkernel`
Stock `Linux 3.0.101-2790-gc248ed7` blocks modern audio/DSP, container/POSIX, and open graphics workloads while actively resisting naive kernel replacement:

1. **No In-Kernel `kexec` (`# CONFIG_KEXEC is not set`):** The stock kernel returns `-ENOSYS` for `sys_kexec_load`, preventing standard userspace `kexec -l` handoffs.
2. **Strict `CONFIG_MODVERSIONS=y` Without Force-Load (`# CONFIG_MODULE_FORCE_LOAD is not set`):** Any out-of-tree `.ko` loader injected into the running `3.0.101` kernel MUST match the exact `vermagic` string (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) and every referenced kernel symbol's CRC32 checksum.
3. **Zero `__crc_*` Symbols in Live `/proc/kallsyms`:** Although `/proc/kallsyms` exposes `39,409` runtime lines (`39,295` static in `uImage`), `CONFIG_KALLSYMS` omits all `__crc_*` symbol CRC entries at runtime. Consequently, a complete `Module.symvers` CANNOT be scraped from `/proc/kallsyms` alone; it MUST be deterministically extracted from the stock `uImage` binary sections (`__ksymtab`, `__ksymtab_gpl`, `__kcrctab`, `__kcrctab_gpl`) and cross-verified 100% against the **15 stock `.ko` modules** shipped in the official rootfs (`5` Pioneer custom: `snd-din-midi.ko`, `midi_thru.ko`, `g_midi2.ko`, `g_mass_storage2.ko`, `g_audio2.ko`; `10` upstream/stock: `drm.ko`, `vivante.ko`, `mxs-perfmon.ko`, `i2c-algo-bit.ko`, `autofs4.ko`, `fuse.ko`, `scsi_wait_scan.ko`, `nls_ascii.ko`, `tcrypt.ko`, `crc-ccitt.ko`).
4. **NAND Flash Brick Traps (`5 MiB` Read Ceiling & `0`-Byte Headroom):** Even though `kernel_a` (`mtd3`) and `kernel_b` (`mtd4`) span `10 MiB` each, stock `U-Boot 2009.08` `bootargs_nand_A`/`B` reads strictly `0x500000` (`5 MiB`), silently truncating larger kernels. Furthermore, stock `initramfs` budgets for `mtd5` (`rootfs2.tar.gz` = `2,422,834 B`) and `mtd6` (`pdj.tar.gz` = `4,561,658 B`) are at **`100.0%` capacity (`0`-byte headroom)**; flashing modified NAND images risks an unrecoverable hard-brick without JTAG/SDP bench intervention.
5. **Zero-UART Physical Bring-Up Reality:** Retail TORAIZ SP-16 units lack an exposed external UART1 (`ttymxc0`) connector. Kernel bring-up MUST operate **100% solderlessly** using `/dev/fb0` (`800x480` `RGB565` postcode color bands), `imx2-wdt` (`60 s` hardware watchdog auto-recovery back to stock NAND), DDR3-retained `ramoops` (`pstore`) diagnostics across warm resets, and `eth0` (`LAN8720A-CP` RMII) SSH at `${SP16_IP}`.
6. **Legacy ABI & Proprietary Blob Lock-In:** Stock userland is locked to `armel softfp <= GLIBC_2.13` (495/495 ELFs) and `Galcore 4.6.9.9754` (which suffers `ERR-12` `mlockall(MCL_FUTURE)` `BUG_ON` deadlocks and lacks ARM `vDSO` for `clock_gettime()`).

### 1.3 Executive Vision & Non-Negotiable Architecture
`projects/newkernel` implements **Strategy A — Zero-Flash Volatile DRAM Boot**:

- **Zero Flash Modification:** Pull the FAT32 USB stick and power-cycle (or let `imx2-wdt` reset in `60 s`), and the unit boots 100% unmodified Pioneer `v1.60` from NAND.
- **USB-to-RAM Chain:** `bootmenu` (`bootmenu-app/` -> staged to `${BOOTMENU_STICK}/apps/live-kernel/` running on a dedicated `128 MiB` `tmpfs`) -> `launch-kernel.sh` (enforcing `sp16_kexec_preflight` invariants) -> `insmod loader/kexec_ram.ko` -> deterministic SMP/DMA/`PL310`/MMU-off quiesce -> `stub/` 1:1 physical jump to `zImage` + `imx6q-toraiz-sp16.dtb` (`+ initramfs`) in DDR3 RAM (`load_addr=0x12000000`).
- **Modern Mainline Target:** **Mainline Linux 6.12 LTS** with `PREEMPT_RT`, open-source **`etnaviv` / Mesa DRM/KMS** (zero `galcore` blobs), standard `libgpiod` / `spidev` / `pwm-backlight` / `fec` RMII / `fsl_ssi` drivers, and pinned upstream git refs + checksummed `patches/` (zero vendored kernel trees).
- **Future Wave Workspace Integration:** Integrates cleanly with [`projects/bootmenu`](../../../bootmenu/README.md) (`128 MiB` `tmpfs` folder app runner) and [`projects/sp16-hal/src/common/sp16_kexec_guard.c`](../../../sp16-hal/src/common/sp16_kexec_guard.c) (`sp16_kexec_preflight`) in Waves 1–5.

---

## 2. Formal Domain Invariants (`INV-NK-01` .. `INV-NK-10`)

The following ten invariants are binding axioms across all kernel code, modules, Device Trees, launcher scripts, host build tooling, and documentation in `projects/newkernel`. Any violation blocks wave sign-off.

| ID | Domain | Formal Invariant Specification | Deterministic Rejection / Enforcement |
| :--- | :--- | :--- | :--- |
| **`INV-NK-01`** | **Zero-Flash Storage Immunity** | Absolute ban on opening for write, erasing, flashing, or formatting `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. All staging, logs, and payloads execute strictly from DDR3 RAM (`128 MiB` `tmpfs`, never stock `10 MiB` `/tmp`) or read-only/safely-remounted removable USB-A (`BOOTMENU_STICK`). | `sp16_storage_is_forbidden_device()` returns `true` (`SP16_HAL_ERR_ZERO_FLASH_FORBIDDEN = -20`); `bootmenu` / `launch-kernel.sh` / `6.12` DTS keep internal flash read-only or disabled; CI/preflight blocks any forbidden device write. |
| **`INV-NK-02`** | **Exact `vermagic` & 100% `Module.symvers` CRC Parity** | `kexec_ram.ko` and `hello_probe.ko` MUST embed the exact stock `vermagic` string `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"` (`#4 SMP PREEMPT`), and every symbol CRC in generated `Module.symvers` (extracted from `uImage` `__kcrctab`/`__kcrctab_gpl`) MUST pass 100% parity verification against all `15` stock `.ko` modules before target deployment. | Build gate fails (`exit != 0`) if `modinfo -F vermagic` diverges by 1 byte or if any symbol CRC mismatches the `15` stock `.ko` reference CRCs. Target `insmod` refuses mismatched modules (`-ENOEXEC`). |
| **`INV-NK-03`** | **`H-05` `/dev/gpiodrv` Read Ban & `ERR-11` Pin Lock** | On stock `3.0.101`, `/dev/gpiodrv` MUST be opened strictly `O_WRONLY \| O_CLOEXEC`. Calling `read()` or `gpio_direction_input()` on protected pins `{5, 93, 126, 133, 134, 159}` is strictly prohibited (pin `93` `GPIO3_IO29` `SABRESD_POWER_OFF` cuts unit power immediately; pin `159` `XREADY2` returns `-EFAULT`). Pin `133` (`GPIO5_IO05` `SEL_xDSF/THRU`) MUST stay `0` permanently (`ERR-11`). On Mainline `6.12`, legacy `gpiodrv` is NOT ported; replaced by standard `libgpiod` + DTS `gpio-poweroff`. | Compile/preflight `BLOCK` (`SP16_HAL_ERR_FORBIDDEN_GPIO_READ = -2`, `SP16_HAL_ERR_FACTORY_TEST_LOCKED = -15`); `sp16_safety_preflight` fails any code calling `read()` on `/dev/gpiodrv` or opening it `O_RDONLY`/`O_RDWR`. |
| **`INV-NK-04`** | **`INV-MS-WDG` (`imx2-wdt` `60 s` Contract) & `INV-MS-BL` (Backlight Oops Guard)** | **(a) Watchdog (`INV-MS-WDG`):** Stock `imx2-wdt` compiles `CONFIG_WATCHDOG_NOWAYOUT=y` (`60 s` irrevocable reset timer). Normal userspace tools and `bootmenu` MUST NEVER open or write `/dev/watchdog`. Only Stage 2+ kernel handoff paths explicitly designated for auto-recovery may arm `/dev/watchdog` immediately before jump (with `6.12` petting or intentional `60 s` auto-recovery testing). **(b) Backlight (`INV-MS-BL`):** NEVER access `/sys/class/backlight/backlight*` (immediate `do_DataAbort` Kernel Oops). Canonical `3.0.101` control is `/dev/backlight` (`156:0`, verified via `fstat()` against `/dev/din_midi` `155:0`) `ioctl(0x40047000UL, &level)` `{0x13, 0x2c, 0x5b, 0x9e, 0xf8}` or guarded `pwm-backlight.1`. Mainline `6.12` uses standard `pwm-backlight` on `PWM2`. | `sp16_safety_preflight` emits `BLOCK` (`SP16_HAL_ERR_UNSAFE_BACKLIGHT_PATH = -16`) on `/sys/class/backlight/backlight*`, unverified `0x40047000` calls, or unauthorized `/dev/watchdog` opens. Stage 2 watchdog test guarantees reset `<= 60 s`. |
| **`INV-NK-05`** | **`BOOTMENU_UNIT=sp16` Unit Guard** | All launchers (`launch-kernel.sh`), HAL preflight gates (`sp16_kexec_preflight`), and payload stages MUST validate `BOOTMENU_UNIT == "sp16"`. Units reporting `djs1000`, empty, or unset MUST abort before stopping daemons, touching SPI/GPIO, or loading `kexec_ram.ko`. | `sp16_kexec_preflight` returns `SP16_HAL_ERR_KEXEC_PREFLIGHT = -19`; `launch-kernel.sh` exits non-zero and returns to `bootmenu` with error banner. |
| **`INV-NK-06`** | **`$LOG_RUN` FD Detachment, Daemon Stop & `MS_REMOUNT \| MS_RDONLY` Before `insmod`** | Before executing `insmod kexec_ram.ko`, the launcher MUST: (1) detach `$LOG_RUN` and all stdio FDs off `/media/*` and `/mnt/*` (`exec >/dev/console 2>&1` + close remaining FDs), (2) stop competing daemons (`bootmenu`, `dropbear`, `Xfbdev`, `udevd`, HTTP bridge, `EP085_Main_R` via `SIGTERM` only), (3) assert `TX[102]=1` HardMute (`>= 12 ms` SPI flush) to prevent PA pops, (4) call `sync()`, and (5) execute `mount -o remount,ro` (with bounded `EBUSY` retry) on `/mnt/emmc` and the USB stick so zero dirty FAT32 clusters can trigger `fat_free_clusters` / `EROFS` corruption. | `sp16_kexec_preflight` rejects (`-19`) if `log_run_detached_to_console == false`, `log_run_path` starts with `/media/` or `/mnt/`, `daemons_stopped == false`, or `storage_remounted_ro == false`. |
| **`INV-NK-07`** | **`sp16_kexec_preflight` Parity & SMP/DMA/`PL310`/MMU-Off Handoff** | Kernel handoff MUST enforce `sp16_kexec_preflight()` snapshot parity AND execute the ordered kernel-mode quiesce sequence inside `kexec_ram.ko`: (1) `cpu_down(1..3)` confirming secondary cores offline, (2) DMA quiesce (`SDMA`, `APBH-DMA`, `IPUv3` IDMAC, `FEC0`, `EHCI`), (3) local IRQ disable (`local_irq_disable()` / `local_fiq_disable()`), (4) L1 I/D cache flush + invalidate, (5) `PL310` L2 `outer_flush_all()` + `outer_disable()`, and (6) jump via a 1:1 identity-mapped (`phys == virt`) MMU-off trampoline passing `r0=0`, `r1=0xFFFFFFFF`, `r2=dtb_phys` (and preserving `ERR-12` `MCL_CURRENT`-only + `FPSCR.FZ \| DN` `0x63000010` in userland/DSP contexts). | Failure at any quiesce step aborts `kexec_ram.ko` cleanly with negative `errno` (`-EBUSY`/`-EINVAL`) before disabling MMU or jumping; `bootmenu` / recovery restores control or `imx2-wdt` resets in `<= 60 s`. |
| **`INV-NK-08`** | **`INV-FW-03` Clean-Room Hygiene** | Zero literal RFC 1918 IPv4 addresses, zero real MAC addresses, zero OCOTP UID/serial numbers, zero local host absolute paths, and zero `dm-crypt` key filenames or key bytes anywhere in source, patches, configs, logs, or docs. Standardize on `${SP16_IP}`, `XX:XX:XX:XX:XX:XX`, and `${WORKSPACE_ROOT}`. | Automated regex/Red-Team hygiene gate fails (`exit != 0`) on any literal match; Wave 6 public-release gate requires `0` findings. |
| **`INV-NK-09`** | **Pinned Upstream Refs + Patch Queues Only (No Vendoring)** | Full Linux (`6.12 LTS` / `3.0.101`), Buildroot, BusyBox, or Mesa source trees MUST NEVER be vendored into `labestiaroot/newkernel`. Upstream sources are fetched reproducibly via pinned git commit SHA / release tarball SHA-256 and customized solely through ordered, quilt-compatible `patches/` and `configs/`. | Repository size/tree gate rejects commits adding full upstream trees; CI verifies clean `git apply` / `quilt push` from pinned SHA. |
| **`INV-NK-10`** | **Strict Separation of Duties (SoD)** | Production artifacts (`loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/`) and verification suites (`tests/`) are strictly partitioned under Agentic Craftsman Suite SoD (`hooks.json`). Production engineers do not author tests; QA test engineers do not edit production code. | `craftsman_check_sod` and `pre-tool-guard.js` deterministically block cross-domain edits; Wave 6 forensic QA (`L0..L4`) certifies independence. |

---

## 3. Platform Configuration vs. Session/Target Data Partition (Rules #7 & #8)

To keep the `newkernel` build system, kernel patches, and loader 100% unit-agnostic and clean-room portable across operator workstations and physical SP-16 units:

| Partition Tier | Authoritative Location | Concrete Contents | Strict Prohibitions |
| :--- | :--- | :--- | :--- |
| **Global Platform Configuration** | `kernel/`, `stock-kbuild/`, `loader/`, `bootmenu-app/`, `toolchain/` | SoC physical map (`0x10000000..0x4FFFFFFF`, `ramoops` `0x4FF00000..0x4FFFFFFF`, `MACH_TYPE 0x0F8C`), exact `vermagic`, pinned Linux `6.12` LTS SHA (`upstream-ref.lock.json`) + patch series, `defconfig` (`PREEMPT_RT`, `DRM_ETNAVIV`), `/dev/fb0` `800x480` RGB565 postcode color table, `imx2-wdt` `60 s` contract, `128 MiB` `tmpfs` sizing, forbidden `/dev/mtd*` device list. | **FORBIDDEN:** Hardcoding operator host paths, unit MACs, OCOTP serials, RFC 1918 LAN IPs, or proprietary `uImage`/key binaries. |
| **Per-Operator / Per-Unit Runtime Data** | Local untracked workspace cache (`build/`, `${WORKSPACE_ROOT}/out/`), removable USB-A (`${BOOTMENU_STICK}/apps/live-kernel/`), volatile DDR3 `ramoops` | Operator-supplied stock `uImage` & `15` `.ko` inputs (for local `Module.symvers` extraction), runtime `${SP16_IP}` in `live-kernel.conf`, operator SSH public keys (`bootmenu-ssh/authorized_keys`), captured `ramoops` / `dmesg` logs. | **FORBIDDEN:** Committing operator `uImage`, `.ko`, SSH private keys, or unit dumps into git or embedding them in `configs/`. |
| **Automated Test Fixtures** | `fixtures/`, `tests/` & OS temp sandboxes | Synthetic minimal ELF/Kbuild `.ko` stubs, mock `sp16_io_ops_t` snapshots, synthetic `__kcrctab` binary slices, malformed `BOOTMENU_UNIT` / `$LOG_RUN` fault-injection vectors. | **FORBIDDEN:** Placing mock fixtures, `Math.random()`, or dummy payloads inside production `loader/`, `bootmenu-app/`, `kernel/`, or `tools/`. |

### Dev vs. Prod Isolation Rules (Rule #8)
- **Diagnostic vs. Stage Production Profiles:** Stage 0–2 bring-up payloads (`/dev/fb0` colour bands, intentional `60 s` watchdog hang-test flag, permissive SSH debug keys) are strictly gated behind explicit stage build targets (`STAGE=0..2`) and disabled in Stage 4–6 production `PREEMPT_RT` images.
- **No Unauthenticated Network Services in Production:** Stage 3–6 SSH listens strictly with public-key authentication (`PasswordAuthentication no`, root password login disabled) on IPv4 `${SP16_IP}` / `169.254.x.x` link-local.

---

## 4. Epics (`E0..E6`) Mapped 1:1 to Waves (`W0..W6`) & Bring-Up Stages (`0..6` + Backlog `7`)

Each Epic maps 1:1 to an execution Wave (`W0..W6`) and a deterministic Hardware Bring-Up Stage (`0..6`), traced in `docs/00-inception/SPEC-TO-TEST-MATRIX.md` and [`USER-WORKFLOW-MATRIX.md`](./USER-WORKFLOW-MATRIX.md):

| Epic | Wave | Bring-Up Stage | Scope & Deliverable Focus | Primary SLA / Exit Gate |
| :--- | :---: | :---: | :--- | :--- |
| **`E0`** | `W0` | Inception | Seal `PRD.md`, `ROADMAP.md`, `FILE-MAP.md`, `ADR-001`, `LOADER-ABI-CONTRACT.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`, `USER-WORKFLOW-MATRIX.md`, and scoped rules. | `0` placeholders, `0` broken links, `0` `INV-FW-03` leaks. |
| **`E1`** | `W1` | **Stage 0** | `__kcrctab` / `Module.symvers` extractor from stock `uImage` + 100% CRC parity check against `15` stock `.ko` + `hello_probe.ko` (`vermagic` smoke test). | `100%` CRC parity on all `15` stock `.ko`; clean `insmod`/`rmmod` `rc=0` on unit. |
| **`E2`** | `W2` | **Stage 1** | `kexec_ram.ko` (SMP `cpu_down(1..3)`, DMA quiesce, `PL310` `outer_flush_all()`/`outer_disable()`, 1:1 MMU-off stub) + `apps/live-kernel/` (`launch-kernel.sh` with `sp16_kexec_preflight` parity) -> self-kexec `3.0.101 -> 3.0.101-kexec-test`. | Warm self-kexec handoff `< 5 s`; `0` FAT32 `EROFS` errors; `0` NAND writes. |
| **`E3`** | `W3` | **Stage 2** | Zero-UART survival telemetry: `/dev/fb0` (`800x480` `RGB565`) postcode color bands + `imx2-wdt` `60 s` auto-recovery test + DDR3 `ramoops` (`pstore`) retention probe across watchdog reset. | Watchdog auto-recovery `<= 60 s`; `100%` `ramoops` retention across warm reset. |
| **`E4`** | `W4` | **Stage 3** | Pinned Mainline Linux `6.12 LTS` + `patches/` + `imx6q-toraiz-sp16.dts` (`FEC0` `rmii` `LAN8720A-CP`, `LVDS0`, `PWM2`, `PFUZE100`, `uSDHC3` guarded) + minimal `initramfs` -> `eth0` SSH at `${SP16_IP}`. | Cold `insmod`-to-SSH readiness `<= 15 s`; `0` kernel panics; `0` NAND/eMMC writes. |
| **`E5`** | `W5` | **Stage 4 & 5** | **Stage 4:** `PREEMPT_RT` + IRQ/SMP 4-core pinning (`C0` UI/FEC, `C1` SDMA, `C2` SPI/UART2/EHCI, `C3` DSP) + `FPSCR.FZ\|DN`. **Stage 5:** Open `etnaviv`/Mesa DRM/KMS + Triple-SSI ALSA (`anaclk_1 22.5792 MHz`, `AK4458`/`AK4452`/`AK5386`, `DAC7811`, `ERR-11` pin `133=0`) + `subucom_spi`/`AD7147`/`UART2` MIDI. | **`cyclictest` p99 `< 150 us`** on `6.12` `PREEMPT_RT` (60 s+ soak); `0` `etnaviv` GPU hangs; `0` `galcore` blobs. |
| **`E6`** | `W6` | **Stage 6** | Forensic QA `L0..L4` (`craftsman_scan_mocks` `0` violations, V8/CTest coverage 1:1, E2E workflows `WF-01..WF-06`, `100%` Mutants Killed) + Red Team `INV-FW-03` clean-room audit for `labestiaroot/newkernel` public release. | `100%` test pass, `100%` mutants killed, `0` Red Team `HIGH`/`CRITICAL` blockers. |
| **Backlog** | Post-`W6` | **Stage 7** | *(Optional Post-v1.0)* Forward-port Epson `IC4100 S2R72V27` (`s1r72v27`) 16-bit EIM USB-B Device UDC driver (`IRQ 381`) to Mainline `6.12` `usb_gadget` / ConfigFS. | Deferred cleanly without blocking `E0..E6` v1.0 release. |

### 4.1 Detailed Acceptance Criteria (`CA-E0` .. `CA-E6`)

#### Epic `E0` (Wave 0 — Inception & Spec-First)
- **CA-E0.1:** All Wave 0 inception docs (`PRD.md`, `ROADMAP.md`, `FILE-MAP.md`, `ADR-001`, `LOADER-ABI-CONTRACT.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`, `USER-WORKFLOW-MATRIX.md`) exist with zero placeholders and valid relative Markdown links.
- **CA-E0.2:** Every domain invariant `INV-NK-01..INV-NK-10` maps deterministically to threat controls in [`THREAT-MODEL.md`](./THREAT-MODEL.md), ABI/error rules in [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md), and test assertions in `docs/00-inception/SPEC-TO-TEST-MATRIX.md`.

#### Epic `E1` (Wave 1 — Stage 0: `Module.symvers` & `hello_probe.ko`)
- **CA-E1.1:** Host extraction tool parses an operator-provided stock `uImage`, decompresses/locates `__ksymtab`, `__ksymtab_gpl`, `__kcrctab`, and `__kcrctab_gpl`, and emits a valid `Module.symvers` covering all exported kernel symbols.
- **CA-E1.2:** Automated parity verifier compares extracted CRCs against all `15` stock `.ko` `__versions` tables and achieves **`100%` exact CRC match** (`0` mismatches).
- **CA-E1.3:** `hello_probe.ko` compiles out-of-tree under `armel softfp` with exact `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`), passes `sp16_safety_preflight`, and executes `insmod` -> `dmesg` -> `rmmod` cleanly on target via `bootmenu` (`rc=0`).

#### Epic `E2` (Wave 2 — Stage 1: `kexec_ram.ko` & Self-Kexec `3.0.101 -> 3.0.101-kexec-test`)
- **CA-E2.1:** `bootmenu-app/launch-kernel.sh` (staged at `${BOOTMENU_STICK}/apps/live-kernel/launch-kernel.sh`) enforces `BOOTMENU_UNIT=sp16` (`INV-NK-05`), validates payload existence/SHA-256 via `openssl dgst -sha256`, detaches `$LOG_RUN` to `/dev/console` (`INV-NK-06`), terminates daemons cleanly, asserts `TX[102]=1` HardMute, and runs `sync()` + `mount -o remount,ro` on `/mnt/emmc` and USB stick before `insmod` (returning deterministic exit codes `1..4` per [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md)).
- **CA-E2.2:** `loader/kexec_ram.ko` stages `zImage` (+ optional `initramfs`/DTB) in physical DDR3 (`0x10008000..0x4BEFFFFF`, default `load_addr=0x12000000`, never overlapping `ramoops` `0x4FF00000..0x4FFFFFFF`), executes `cpu_down(1..3)`, quiesces DMA, flushes L1 + disables `PL310` L2 (`outer_flush_all()` + `outer_disable()`), and jumps via `stub/` 1:1 MMU-off trampoline (`INV-NK-07`).
- **CA-E2.3:** Self-kexec boots `3.0.101-kexec-test` in `< 5 s` with `0` writes to `/dev/mtd*` or `/dev/mmcblk0*` and `0` FAT32 `EROFS` errors.

#### Epic `E3` (Wave 3 — Stage 2: Zero-UART Postcodes, `imx2-wdt` `60 s` Auto-Recovery & `ramoops`)
- **CA-E3.1:** Early-boot `/dev/fb0` (`800x480` `RGB565`) postcode renderer displays distinct, documented horizontal color bands per bring-up checkpoint (`Entry`, `MMU On`, `DTB/Mem Init`, `Net/SSH Ready`, `Error/Panic`) without touching `/sys/class/backlight/backlight*` (`INV-NK-04`).
- **CA-E3.2:** Deliberate hang test with `imx2-wdt` armed (`60 s` `NOWAYOUT`) resets the SP-16 automatically within `<= 60 s`, returning cleanly to stock `U-Boot 2009.08` + NAND `v1.60` (`INV-NK-04`).
- **CA-E3.3:** Reserved DDR3 `ramoops` (`pstore`) region survives the `60 s` watchdog warm reset and is readable post-reboot with `100%` intact magic header and panic/postcode trace.

#### Epic `E4` (Wave 4 — Stage 3: Mainline `6.12 LTS` Minimal Boot & `eth0` SSH)
- **CA-E4.1:** Upstream `linux-6.12.y` is fetched from a pinned git SHA + checksummed `patches/` series (`INV-NK-09`, zero vendoring).
- **CA-E4.2:** `imx6q-toraiz-sp16.dts` accurately models `MCIMX6Q5EYM10AD` (`DWX3864`), `PFUZE100` (`i2c-1 0x08`), `FEC0` (`phy-mode = "rmii"`, `LAN8720A-CP` `PHYAD=1`, `GPIO2_IO14` reset, `50 MHz` refclk — overriding Sabre-SD `AR8031`), `LVDS0` (`800x480` `33 MHz` pixel clock), `PWM2` backlight, `imx2-wdt`, and keeps GPMI-NAND/eMMC read-only or unmounted (`INV-NK-01`).
- **CA-E4.3:** Unit boots via `kexec_ram.ko` to `initramfs` and brings up `eth0` at `${SP16_IP}` with key-only SSH reachable within `<= 15 s`.

#### Epic `E5` (Wave 5 — Stage 4 & 5: `PREEMPT_RT`, Peripherals & Open `etnaviv`)
- **CA-E5.1 (Stage 4 — RT SLA):** Mainline `6.12` with `PREEMPT_RT` enabled passes `cyclictest` (`-Sp99 -i1000 -D60s` under CPU/IO stress) with **p99 latency `< 150 us`** and deterministic 4-core SMP/IRQ affinity (`Core 0` UI/FEC, `Core 1` SDMA, `Core 2` SPI/UART2/EHCI, `Core 3` DSP).
- **CA-E5.2 (Stage 5 — Graphics & Audio/Panel):** `etnaviv` + Mesa GBM/GLES2 renders `800x480` `RGB565` frames on `LVDS0` with zero `galcore` blobs; Triple-SSI ALSA locks to external `anaclk_1` (`22.5792 MHz`), drives `AK4458VN` TDM256 + `AK4452`/`AK5386VT` (`S24_LE`), `DAC7811`, `ERR-11` (`GPIO5_IO05=0`), `subucom_spi` (`DSX1128` touch + pads + LEDs clamped `0..74`), `AD7147` (`CDC-SPI-32`), and `UART2` `31,250` baud MIDI.

#### Epic `E6` (Wave 6 — Stage 6: Forensic QA `L0..L4` & Public Release Gate)
- **CA-E6.1:** L0 anti-mock AST (`craftsman_scan_mocks`) reports `0` violations; L1/L2 coverage maps `1:1` to `docs/00-inception/SPEC-TO-TEST-MATRIX.md`; L3 executes `WF-01..WF-06` in [`USER-WORKFLOW-MATRIX.md`](./USER-WORKFLOW-MATRIX.md); L4 mutation testing achieves **`100%` Mutants Killed**.
- **CA-E6.2:** Red Team security & `INV-FW-03` clean-room audit certifies `0` RFC 1918 literal IPs, `0` real MACs, `0` OCOTP serials, `0` host paths, `0` keys, and `0` vendored upstream trees before making `labestiaroot/newkernel` public (`GPL-2.0-only`).
