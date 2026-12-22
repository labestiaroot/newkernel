---
id: newkernel-stage2-zero-uart-runbook
title: "Stage 2 Zero-UART Diagnostics & Watchdog Recovery Runbook"
type: operational-runbook
version: "1.0.0"
status: active
date: "2026-12-06"
branch: "w3/zero-uart-diagnostics"
parent_specs:
  - "../00-inception/LOADER-ABI-CONTRACT.md"
  - "../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md"
  - "../00-inception/USER-WORKFLOW-MATRIX.md"
clean_room_policy: "INV-FW-03"
---

# Stage 2 Zero-UART Diagnostics & Watchdog Recovery Runbook

> **Workflow Anchor:** `WF-04` (Stage 2 / Epic `E3`) in [`USER-WORKFLOW-MATRIX.md`](../00-inception/USER-WORKFLOW-MATRIX.md)  
> **Binding Contracts:** [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`ADR-001`](../00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md)  
> **Implementation Anchors:** [`launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh) · [`kexec_ram.c`](../../loader/kexec_ram.c) · [`kexec_validate.h`](../../loader/kexec_validate.h) · [`kexec_trampoline.S`](../../stub/kexec_trampoline.S) · [`sp16-fb-postcode.c`](../../initramfs/fb_postcode/sp16-fb-postcode.c) · [`sp16-ramoops-probe.c`](../../initramfs/ramoops/sp16-ramoops-probe.c) · [`sp16_ramoops.h`](../../initramfs/ramoops/sp16_ramoops.h)  
> **Clean-Room Law (`INV-FW-03`):** Use `${SP16_IP}` for target IPv4 endpoints and `${WORKSPACE_ROOT}` for host build paths. Zero RFC 1918 literal IPs, real MAC addresses, OCOTP serials, host user paths, or `dm-crypt` key filenames/bytes are permitted.

---

## Purpose & Scope

Retail Pioneer DJ TORAIZ SP-16 units (`DWX3864`, `MCIMX6Q5EYM10AD`) have no exposed `UART1` (`ttymxc0`) serial header without hardware disassembly. **Stage 2 (`WF-04`)** certifies solderless bring-up observability and unattended recovery prior to Mainline Linux `6.12 LTS` (`WF-05`) by combining three deterministic diagnostic channels:

1. **Visual `/dev/fb0` (`800x480` `RGB565`) Postcode Bands** (`Bands 0..5` + `ERR`) painted by `kexec_ram.ko`, early boot stages, and [`sp16-fb-postcode`](../../initramfs/fb_postcode/sp16-fb-postcode.c).
2. **`imx2-wdt` (`WDOG1` `0x020BC000`) `<= 60 s` Hardware Auto-Recovery** back to unmodified stock `U-Boot 2009.08` and NAND `v1.60`.
3. **DDR3 Upper-RAM `ramoops` Retention Probe** (`0x4FF00000..0x4FFFFFFF`, `1 MiB`) verified across a warm watchdog reset via [`sp16-ramoops-probe`](../../initramfs/ramoops/sp16-ramoops-probe.c).

```mermaid
flowchart TD
    BM["1. bootmenu 1.3.0 (BOOTMENU_UNIT=sp16)"] --> PRE["2. launch-kernel.sh Preflight\nSHA-256 + passive WDT check + --preflight-only"]
    PRE --> FBPRE["3. sp16-fb-postcode --query-paddr --pan-reset\nQuery smem_start + reset pan (0,0)"]
    FBPRE --> QUIESCE["4. Safe Quiesce\nTX[102]=1 HardMute + $LOG_RUN -> /dev/console\nSIGTERM daemons + sync + mount -o remount,ro"]
    QUIESCE --> INSMOD["5. insmod kexec_ram.ko\nwdt_timeout_sec=60 + ramoops_probe=1"]
    INSMOD --> PREJUMP["6. Pre-Jump Hardware Hooks\nPaint Band 0 Amber + Write 32B SP16 Marker (0x4FF00000)\nArm WDOG1 (0x020BC000) + ARMv7 1:1 Jump (0x12000000)"]
    PREJUMP --> HANG["7. Deliberate Hang Test\nWithhold imx2-wdt Petting after Stage 2 Bands"]
    HANG --> RESET["8. Hardware Reset in <= 60 s\nUnmodified U-Boot 2009.08 -> NAND v1.60"]
    RESET --> VERIFY["9. sp16-ramoops-probe --verify --file /dev/mem\n--offset 0x4ff00000 --expect-seq 1"]
```

---

## 1. Visual `/dev/fb0` `800x480` RGB565 Postcode Decoder & `sp16-fb-postcode` CLI

### 1.1 Framebuffer Geometry & Address Handoff Contract

Per Section 4 of [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) and [`fb_postcode.h`](../../initramfs/fb_postcode/fb_postcode.h):

| Property | Contract Value | Notes |
| :--- | :--- | :--- |
| **Device Node** | `/dev/fb0` (`DISP3 BG`) | Driven over `LVDS0` (`IC7000 BU90R104`, `33 MHz` pixel clock) with `PWM2` backlight (`IC7101 BD81A04EFV-M`). |
| **Resolution (`xres x yres`)** | `800 x 480` pixels | Active WVGA LCD panel (`CWX4352`). |
| **Pixel Format (`bits_per_pixel`)** | `16 bpp` (`RGB565`, little-endian) | `2` bytes per pixel (`R[15:11] G[10:5] B[4:0]`). |
| **Line Stride (`line_length`)** | `1600` bytes (`800 * 2`) | Zero padding bytes per scanline (`SP16_FB_STRIDE`). |
| **Total Aperture (`smem_len`)** | `768,000` bytes (`480 * 1600` = `0xBB800`) | Each `80`-row band occupies `64,000` pixels = `128,000` bytes (`0x1F400`, `SP16_FB_BAND_BYTES`). |
| **Physical Address Handoff** | `FBIOGET_FSCREENINFO` (`smem_start`) | Queried dynamically (e.g. `0x18800000`) and appended as `sp16_fb_paddr=0x...` on kernel `cmdline` by `sp16_fb0_prepare_and_band0()` in [`kexec_ram.c`](../../loader/kexec_ram.c) after resetting `xoffset=0, yoffset=0` via `FBIOPAN_DISPLAY`. |

> [!IMPORTANT]
> Never access `/sys/class/backlight/backlight*` when preparing or debugging `/dev/fb0` (`INV-MS-BL` triggers an immediate `do_DataAbort` Kernel Oops). Keep `LVDS0` and `PWM2` undisturbed across the 1:1 handoff.

### 1.2 Postcode Band Decoder Table (`Bands 0..5` + `ERR`)

Every horizontal band spans all `800` pixels across `80` consecutive scanlines (`128,000` bytes = `0x1F400` bytes per band):

| Band | Row Range (`y`) | Byte Offset Range (`smem_start + ...`) | RGB565 Hex | Colour | Stage 2 Boot Meaning & Diagnostic Interpretation |
| :---: | :---: | :---: | :---: | :--- | :--- |
| **`0`** | `0 .. 79` | `0x00000 .. 0x1F3FF` | `0xFC00` | **Amber** | Pre-handoff / `kexec_ram.ko` quiesce (`sp16_fb0_prepare_and_band0()`, `cpu_down(1..3)`, DMA quiesce, `PL310` L2 disable). Stuck here indicates hang before or inside 1:1 stub jump. |
| **`1`** | `80 .. 159` | `0x1F400 .. 0x3E7FF` | `0x07FF` | **Cyan** | ARM `zImage` decompressor (`decompress_kernel`) executing at `load_addr` (`0x12000000`). Stuck here indicates corrupt/overlapping `zImage` or un-disabled `PL310` L2 cache. |
| **`2`** | `160 .. 239` | `0x3E800 .. 0x5DBFF` | `0x001F` | **Blue** | Kernel `stext` / Early MMU bring-up. Stuck here indicates invalid `r1` (`0xFFFFFFFF`), invalid `r2` physical DTB pointer, or early page-table fault. |
| **`3`** | `240 .. 319` | `0x5DC00 .. 0x7CFFF` | `0xF81F` | **Magenta** | `setup_arch` / Device Tree (`imx6q-toraiz-sp16.dtb`) parse. Stuck here indicates malformed `0xD00DFEED` FDT blob or memory reservation conflict. |
| **`4`** | `320 .. 399` | `0x7D000 .. 0x9C3FF` | `0xFFE0` | **Yellow** | `initramfs` `/init` userspace start. Stuck here indicates early userspace script/initramfs failure prior to network/SSH readiness. |
| **`5`** | `400 .. 479` | `0x9C400 .. 0xBB7FF` | `0x07E0` | **Green** | `eth0` (`LAN8720A-CP`) + Dropbear SSH ready (`WF-05`), or Stage 2 diagnostic payload completed cleanly prior to intentional `WDOG1` hang. |
| **`ERR`** | `400 .. 479` | `0x9C400 .. 0xBB7FF` | `0xF800` | **Red** | Panic / Fatal boot fault override (overwrites bottom band `400..479` to signal kernel panic or Stage 2 fault abort). |

### 1.3 `sp16-fb-postcode` CLI Usage

[`bootmenu-app/launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh) invokes `sp16-fb-postcode` (configurable via `SP16_FB_TOOL`, defaulting to `$APP_DIR/sp16-fb-postcode`) automatically during pre-handoff staging. Per [`sp16-fb-postcode.c`](../../initramfs/fb_postcode/sp16-fb-postcode.c), supported options are:

```sh
# 1. Automated pre-handoff query and pan reset (executed by launch-kernel.sh)
"${SP16_FB_TOOL:-./sp16-fb-postcode}" --query-paddr --pan-reset

# 2. Query smem_start on a specific framebuffer node
./sp16-fb-postcode --query-paddr --fb /dev/fb0 --pan-reset

# 3. Paint a specific Stage 2 diagnostic band onto /dev/fb0 (0|1|2|3|4|5|err)
./sp16-fb-postcode --band 0 --fb /dev/fb0 --pan-reset
./sp16-fb-postcode --band 5 --fb /dev/fb0
./sp16-fb-postcode --band err --fb /dev/fb0

# 4. Offline / sandboxed test against a 768,000-byte framebuffer image file
./sp16-fb-postcode --band 3 --file /tmp/fb0_test.rgb565
```

| Flag | Purpose | Expected Output / Constraints |
| :--- | :--- | :--- |
| `--query-paddr` | Issues `FBIOGET_FSCREENINFO` and formats `smem_start` (page-aligned within `0x10000000..0x4BEFFFFF`). | Prints `sp16_fb_paddr=0xXXXXXXXX`. Mutually exclusive with `--band` and `--file`. |
| `--pan-reset` | Issues `FBIOPAN_DISPLAY` with `xoffset=0, yoffset=0`. | Ensures `IPUv3` `DISP3 BG` scans from byte offset `0x00000` (`Band 0`). |
| `--band <0\|1\|2\|3\|4\|5\|err>` | Fills exact `80`-row horizontal strip (`0x1F400` bytes) with the band's `RGB565` value. | Validates `800x480`, `16 bpp`, `stride=1600`, `smem_len >= 768000`. |
| `--fb <path>` | Target framebuffer device node (default `/dev/fb0`). | Mutually exclusive with `--file`; rejects `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, `/dev/ttymxc1`, and `..` traversal. |
| `--file <path>` | Target raw framebuffer file (`>= 768,000` bytes) with `msync(..., MS_SYNC)` + `fsync()`. | Used for host/QEMU pixel-band verification without hardware fbdev ioctls. |

---

## 2. `imx2-wdt` (`WDOG1` `0x020BC000`) `<= 60 s` Watchdog Auto-Recovery Procedure

### 2.1 Hardware Contract & `INV-MS-WDG` Pre-Checks

- **Silicon Target:** NXP `i.MX6Q` `WDOG1` at physical MMIO base `0x020BC000` (`SP16_IMX2_WDT_PHYS`), configured by `sp16_arm_imx2_wdt()` in [`kexec_ram.c`](../../loader/kexec_ram.c) via `WCR` (`+0x00`, `WDE = 1 << 2`, `WT` timeout field `((timeout_sec * 2) - 1) << 8`) and `WSR` (`+0x02`, `0x5555` -> `0xAAAA` service sequence).
- **Stock Kernel Constraint (`INV-MS-WDG`):** Stock `3.0.101-2790-gc248ed7` enables `CONFIG_WATCHDOG_NOWAYOUT=y` (`60 s` irrevocable hardware timer). Once `/dev/watchdog` is opened in userspace, closing the file descriptor does **not** disarm `WDOG1`.
- **Launcher & Module Bounds (`SP16_WDT_TIMEOUT_SEC` / `wdt_timeout_sec`):** [`launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh) and `sp16_kexec_validate_wdt_timeout()` in [`kexec_validate.h`](../../loader/kexec_validate.h) accept only `0` (disabled) or `10..128` seconds, rejecting any invalid or out-of-range value (`EXIT_UNIT_GUARD = 1` in shell, `-EINVAL` in `kexec_ram.ko`). For Stage 2 `WF-04`, always set `SP16_WDT_TIMEOUT_SEC=60` (`wdt_timeout_sec=60`).

Run these mandatory pre-checks **before** arming a Stage 2 watchdog test:

1. **Dry-Run Preflight (`--preflight-only`):** Verify unit identity (`BOOTMENU_UNIT=sp16`), stock `uname -r` (`3.0.101*`), `kexec_ram.ko` + `zImage-sp16-dtb` presence, `SHA256SUMS.txt` parity (`openssl dgst -sha256`), and passive watchdog FD scan:
   ```sh
   BOOTMENU_UNIT=sp16 \
   SP16_WDT_TIMEOUT_SEC=60 \
   SP16_RAMOOPS_PROBE=1 \
   sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh --preflight-only
   ```
   Confirm exit code `0` (`launch-kernel: preflight OK`) and verify zero warnings of `open watchdog fd detected` in `/proc/[0-9]*/fd`.
2. **Passive Check Only (`INV-MS-WDG`):** Never run `cat /dev/watchdog`, `echo > /dev/watchdog`, or any open probe on `/dev/watchdog` during preflight; `launch-kernel.sh` inspects `/proc/[0-9]*/fd` symlinks passively (`check_watchdog_passive`) without opening the device node.
3. **Confirm Removable Stick & eMMC Cleanliness:** Verify `/media/usb1/sda1` and `/mnt/emmc` have no pending RW tasks and `BOOTMENU_STICK` is FAT32 removable media.

### 2.2 Deliberate Hang Test Execution (`WF-04`)

1. **Launch Stage 2 with `WDOG1` (`60 s`) and `ramoops` Probe Armed:**
   ```sh
   BOOTMENU_UNIT=sp16 \
   SP16_WDT_TIMEOUT_SEC=60 \
   SP16_RAMOOPS_PROBE=1 \
   SP16_CMDLINE="sp16_wdt_hang_test=1" \
   sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh
   ```
2. **Ordered Launcher Execution:**
   - Stages `kexec_ram.ko` and kernel image into `64 MiB` `tmpfs` (`SP16_STAGE_DIR=/dev/kexec-stage`, never stock `10 MiB` `/tmp`).
   - Runs `sp16-fb-postcode --query-paddr --pan-reset`.
   - Detaches stdio / `$LOG_RUN` to `/dev/console` (`exec </dev/null >/dev/console 2>&1`).
   - Stops `EP085_Main_R` via `SIGTERM` only (never `SIGSEGV`/`SIGABRT`), plus `run.sh`, `dropbear`, `Xfbdev`, `udevd`, `syslogd`, `klogd`.
   - Runs `sync` and makes every mounted storage filesystem read-only, including `/mnt/emmc`, `/media/usb1/sda1` and the UBIFS volumes.
   - Offlines `cpu1..cpu3` (`0 > /sys/devices/system/cpu/cpu{1..3}/online`).
   - Loads `kexec_ram.ko` with `wdt_timeout_sec=60` and `ramoops_probe=1`.
3. **Ordered Pre-Jump Hooks Inside `kexec_ram.ko`:**
   - `sp16_fb0_prepare_and_band0()` pans `fb0` to `(0,0)`, appends `sp16_fb_paddr=0x...` to `cmdline`, and paints Band `0` (`0xFC00` Amber).
   - `sp16_write_ramoops_marker()` writes the 32-byte `SP16` retention header (`seq=1`, `wdt_armed=60`, `fb_paddr=smem_start`) at `0x4FF00000`.
   - `sp16_arm_imx2_wdt(60)` arms `WDOG1` (`0x020BC000`) immediately prior to `PL310` disable and the 1:1 MMU-off jump to `0x12000000`.
4. **In-Kernel Hang Trigger:** Stage 2 paints its postcode bands on `/dev/fb0` and intentionally withholds `WDOG1` (`0x020BC000`) petting.

### 2.3 Expected Recovery Window (`<= 60 s`)

| Elapsed Time (`T+`) | Observable Hardware / Display State | Recovery Verification |
| :---: | :--- | :--- |
| **`T + 0 s`** | `kexec_ram.ko` paints Band `0` (`Amber`), writes `0x4FF00000` marker, arms `WDOG1` (`60 s`), and branches via `stub/` to `0x12000000`. | Band `0` (`Amber`) transitions cleanly into Stage 2 Bands `1..4` (`Cyan`/`Blue`/`Magenta`/`Yellow`). |
| **`T + 1 .. 5 s`** | Stage 2 reaches target postcode band (`Band 5` Green or test hang point) and stops petting `WDOG1`. | LCD remains lit (`LVDS0` + `PWM2`) displaying the final Stage 2 band; unit stays in deliberate hang. |
| **`T <= 60 s`** | `WDOG1` (`0x020BC000`) countdown reaches zero and asserts internal SoC hardware reset (`WDOG_SRS`). | LCD blanks briefly as `MCIMX6Q5EYM10AD` resets unconditionally. |
| **`T + 61 .. 75 s`** | Unmodified stock `U-Boot 2009.08-svn` (`MACH_TYPE 0x0F8C`) boots stock `mtd3` NAND `v1.60`. | Unit boots stock Pioneer `v1.60` (or `bootmenu` if USB stick remains inserted) with **0** NAND or FAT32 mutations. |

### 2.4 Safety Abort Criteria

Abort the test **immediately** (or refrain from launching) under any of the following conditions:

| Condition | Phase | Required Operator Action |
| :--- | :--- | :--- |
| `launch-kernel.sh --preflight-only` returns `rc != 0` (`1` or `2`). | Preflight | Do **not** launch. Fix `BOOTMENU_UNIT`, `SP16_WDT_TIMEOUT_SEC` (`0` or `10..128`), `SP16_RAMOOPS_PROBE` (`0\|1`), or missing/`SHA256SUMS.txt`-mismatched payloads. |
| `open watchdog fd detected` warning appears during preflight. | Preflight | Do **not** launch; inspect `/proc/[0-9]*/fd` and power-cycle cleanly to clear any rogue `NOWAYOUT` opener. |
| `launch-kernel.sh` exits `EXIT_RO_REMOUNT_FAIL` (`rc=3`). | Quiesce | Confirm `insmod` was **not** called; close lingering open FDs on `/mnt/emmc` or `/media/usb1/sda1` before retrying. |
| `launch-kernel.sh` exits `EXIT_INSMOD_OR_STAGE_FAIL` (`rc=4`). | Loader | Storage is already `ro`; verify `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) and `dmesg` before retry. |
| **Hard Timeout Exceeded (`> 70 s`):** Unit stays frozen on a postcode band past `70 s` (`60 s` window + `10 s` margin) without resetting. | Hang Wait | `WDOG1` failed to reset. Disconnect `12 V` DC adapter, remove the USB stick, power on to confirm unmodified stock `v1.60`, and audit `sp16_arm_imx2_wdt()` / `WDOG1` clocking before re-testing. |

---

## 3. DDR3 Upper-RAM `ramoops` Retention Probe (`0x4FF00000..0x4FFFFFFF`, `1 MiB`)

### 3.1 Physical DDR3 Memory Map & Exclusion Guard

Per [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) Section 3.3, [`kexec_validate.h`](../../loader/kexec_validate.h), and [`sp16_ramoops.h`](../../initramfs/ramoops/sp16_ramoops.h):

| Physical DDR3 Range | Size | Allocation / Purpose | Collision Policy |
| :--- | :---: | :--- | :--- |
| `0x10000000 .. 0x10007FFF` | `32 KiB` | U-Boot vectors, `bi_boot_params` (`0x10000100`), `mkimage` header (`0x10007FC0`) | Off-limits to `load_addr`. |
| `0x10008000 .. 0x4BEFFFFF` | `~959 MiB` | Safe `kexec_ram` kernel/DTB/initrd window (`load_addr = 0x12000000` default) | `sp16_kexec_validate_load_addr()` enforces strict bounds. |
| `0x16000000 .. 0x160FFFFF` | `1 MiB` | `stub/` 1:1 identity trampoline & descriptor table (`4 KiB` active page) | Non-overlapping with staged image. |
| `0x4FF00000 .. 0x4FFFFFFF` | `1 MiB` | **Upper-RAM `ramoops` / `pstore` retention ring (`SP16_RAMOOPS_START..END`)** | `sp16_phys_is_safe()` and `sp16_ramoops_validate_region()` reject (`-EINVAL` / `-22`) any overlap with `load_addr`, `atags_addr`, or `16 MiB` GPU pool (`WF-04-BP1`). |

### 3.2 32-Byte `SP16` Retention Frame Header & CRC32 Contract

Every diagnostic frame stored in `0x4FF00000..0x4FFFFFFF` uses the **32-byte little-endian `sp16_ramoops_record_hdr`** defined in [`sp16_ramoops.h`](../../initramfs/ramoops/sp16_ramoops.h) followed by `0..4096` bytes of trace payload:

| Byte Offset | Size | Field | Type (LE) | Contract / Verification Rule |
| :---: | :---: | :--- | :--- | :--- |
| `0x00 .. 0x03` | `4 B` | `magic` | `uint32_t` | `0x53503136` (`"SP16"`). Any other value indicates uninitialized, cleared, or overwritten DRAM. |
| `0x04 .. 0x05` | `2 B` | `version` | `uint16_t` | Format version (`1` = `SP16_RAMOOPS_VERSION`). |
| `0x06` | `1 B` | `stage` | `uint8_t` | Bring-up stage (`0..6`; `kexec_ram.ko` pre-jump marker writes `2`). |
| `0x07` | `1 B` | `band` | `uint8_t` | Last `/dev/fb0` postcode band (`0..6`, where `6` = `ERR`). |
| `0x08 .. 0x0B` | `4 B` | `seq` | `uint32_t` | Monotonic probe sequence (`kexec_ram.ko` pre-jump marker writes `1`; CLI `--seq <N>` overrides/increments). |
| `0x0C .. 0x0F` | `4 B` | `wdt_armed` | `uint32_t` | Armed `WDOG1` timeout in seconds (`0` or `10..128`, e.g. `60`). |
| `0x10 .. 0x13` | `4 B` | `fb_paddr` | `uint32_t` | Queried `/dev/fb0` `smem_start` physical address (`0x00000000` if headless/unqueried). |
| `0x14 .. 0x17` | `4 B` | `payload_len` | `uint32_t` | Byte length of trace payload (`0 .. 4096` bytes, `SP16_RAMOOPS_MAX_PAYLOAD`). |
| `0x18 .. 0x1B` | `4 B` | `payload_crc32` | `uint32_t` | IEEE 802.3 CRC32 (`0xEDB88320`) over `payload[0..payload_len-1]` (`0` when `payload_len == 0`). |
| `0x1C .. 0x1F` | `4 B` | `header_crc32` | `uint32_t` | IEEE 802.3 CRC32 (`0xEDB88320`) over header bytes `0x00..0x1B` (`28` bytes). |
| `0x20 ..` | `payload_len` | `payload` | UTF-8 / bytes | Diagnostic trace message (`--msg <text>` or Stage 2 kernel log slice). |

### 3.3 `sp16-ramoops-probe` Workflow (`--write`, `--read --json`, `--verify`)

Per [`sp16-ramoops-probe.c`](../../initramfs/ramoops/sp16-ramoops-probe.c), `--file <path>` is mandatory (`--file /dev/mem --offset 0x4ff00000` on target hardware, or `--file /tmp/ramoops.bin` in host/QEMU sandboxes; `/dev/mem` reads/writes are strictly range-checked to `0x4FF00000..0x4FFFFFFF`):

```sh
# Step 1 (Pre-Reset Baseline / Optional Manual Marker): Write seq=42 into 0x4FF00000
sp16-ramoops-probe --write \
  --file /dev/mem --offset 0x4ff00000 \
  --stage 2 --band 5 --seq 42 --wdt-armed 60 \
  --fb-paddr 0x18800000 --msg "wf04-stage2-wdt-hang-probe"

# Step 2: Trigger Stage 2 launch with SP16_WDT_TIMEOUT_SEC=60 and SP16_RAMOOPS_PROBE=1
# Note: kexec_ram.ko writes pre-jump marker seq=1 at 0x4FF00000 (or Stage 2 kernel increments seq)
BOOTMENU_UNIT=sp16 SP16_WDT_TIMEOUT_SEC=60 SP16_RAMOOPS_PROBE=1 \
  sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh

# Step 3 (Post-Reset in stock 3.0.101 or recovery shell): Read retention frame as JSON
sp16-ramoops-probe --read --file /dev/mem --offset 0x4ff00000 --json

# Step 4 (Automated PASS/FAIL gate): Verify magic 0x53503136, version, dual CRC32, and seq
sp16-ramoops-probe --verify --file /dev/mem --offset 0x4ff00000 --expect-seq 1
```

Expected `--read --json` output for a retained `kexec_ram.ko` pre-jump marker (`seq=1`, `wdt_armed=60`, `payload_len=0`):

```json
{"magic":"0x53503136","version":1,"stage":2,"band":0,"seq":1,"wdt_armed":60,"fb_paddr":"0x18800000","payload_len":0,"payload_crc32":"0x00000000","header_crc32":"0x1234abcd","payload":""}
```

And `--verify --expect-seq <N>` exits `0` (silent PASS) when `magic == 0x53503136`, `version == 1`, `header_crc32` matches bytes `0x00..0x1B`, `payload_crc32` matches the payload, and `seq == N` — or exits `1` with an explicit `error:` diagnostic on stderr.

### 3.4 Post-Watchdog-Reset PASS / FAIL Retention Verdict Matrix

| Case | `magic` (`0x00..0x03`) | `header_crc32` & `payload_crc32` | `seq == expect_seq` | CLI Exit / Verdict | Root Cause & Next Diagnostic Step |
| :---: | :---: | :---: | :---: | :---: | :--- |
| **1** | `0x53503136` (`"SP16"`) | Both valid | `true` | `rc=0` (**`PASS`**) | DDR3 upper-RAM retention across `WDOG1` reset verified (`100%` bit-exact). Stage 2 (`WF-04`) gate satisfied. |
| **2** | `0x53503136` (`"SP16"`) | Both valid | `false` (`seq` stale) | `rc=1` (**`FAIL`** `seq mismatch`) | Earlier marker survived, meaning the Stage 2 writer under test never reached its `ramoops` update before `WDOG1` reset. Check `/dev/fb0` last band (`0..4`). |
| **3** | `0x53503136` (`"SP16"`) | Mismatch (`invalid ramoops probe record`) | `true` / `false` | `rc=1` (**`FAIL`** CRC32) | Partial corruption (L1/L2 cache not flushed before jump/reset, incomplete write at reset boundary, or DMA ring overlap). Verify `PL310` `outer_flush_all()` and `sp16_phys_is_safe()`. |
| **4** | `0x00000000` / `0xFFFFFFFF` | Invalid | `false` | `rc=1` (**`FAIL`** unretained) | DRAM cleared by `U-Boot` / stock `3.0.101` memory init (`mem=` missing `1 MiB` exclusion) or `12 V` rail power loss instead of warm `WDOG1` reset. |
| **5** | Non-`SP16` kernel/ELF bytes | Invalid | `false` | `rc=1` (**`FAIL`** overwritten) | Upper DDR3 (`0x4FF00000..0x4FFFFFFF`) was overwritten by `zImage`, `initramfs`, or Vivante `16 MiB` GPU pool (`WF-04-BP1`). Audit `load_addr` and `reserved-memory` DTS node. |
| **6** | `open('/dev/mem')` / `pread` fails | N/A | N/A | `rc=1` (**`FAIL`** `-EACCES`/`-EINVAL`) | Missing `root` `/dev/mem` privilege, `CONFIG_STRICT_DEVMEM`, or `--offset` outside `0x4FF00000..0x4FFFFFFF`. |

---

## 4. Troubleshooting & Zero-Flash Recovery Matrix

All recovery procedures strictly obey **`INV-NK-01` (`ZERO-FLASH`)**: never write, erase, format, or open read-write `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`.

| Failure / Symptom | Invariant / Trap | Probable Cause | Safe Recovery & Corrective Action |
| :--- | :--- | :--- | :--- |
| **`/dev/fb0` frozen on Band `0` (`Amber`) -> resets in `60 s`** | `INV-NK-07` (`PL310` / `cpu_down`) | Hang inside `kexec_ram.ko` teardown or `stub/` 1:1 jump before `decompress_kernel`. | Allow `WDOG1` (`60 s`) to auto-recover to stock `v1.60`. Verify `cpu_down(1..3)`, `PL310` `outer_disable()`, and `load_addr=0x12000000` (`4`-byte aligned). |
| **`/dev/fb0` frozen on Band `1` (`Cyan`) or `2` (`Blue`)** | `LOADER-ABI` Sec 3.1 | Missing `0x016F2818` ARM `zImage` header, un-flushed L1/L2 cache, or bad `r1`/`r2` (`0xFFFFFFFF` / `dtb_phys`). | Wait `<= 60 s` for `WDOG1` reset. Re-verify `zImage-sp16-dtb` integrity (`SHA256SUMS.txt`) and `CONFIG_ARM_APPENDED_DTB=y`. |
| **`/dev/fb0` shows Band `ERR` (`Red`, `0xF800` at `y=400..479`)** | `ADR-002` Sec 3.1 | Stage 2 kernel panic or fatal fault hook hit after early `fb0` initialization. | Wait `<= 60 s` for `WDOG1` reset, then run `sp16-ramoops-probe --read --file /dev/mem --offset 0x4ff00000 --json` in stock `3.0.101` to inspect the retained fault record. |
| **Kernel Oops (`do_DataAbort`) when touching backlight** | **`INV-MS-BL`** | Code read/wrote `/sys/class/backlight/backlight*` or sent `0x40047000UL` to `/dev/din_midi` (`155:0`) without `fstat()` check. | Remove all `/sys/class/backlight/backlight*` accesses. Use `/dev/backlight` (`156:0`, verified via `fstat()` `major:minor`) `ioctl(0x40047000UL, &level)` `{0x13, 0x2c, 0x5b, 0x9e, 0xf8}` or guarded `/sys/class/backlight/pwm-backlight.1/brightness` (`<= 248`). |
| **Loud audio pop or relay click during handoff** | **`TX[102]=1` HardMute (`Trap C`)** | `/dev/subucom_spi0.1` closed before `TX[102]=1` (`P7_5` HardMute, `TX[119]=0xAA`, `RX[62] bit 0` echo) flushed for `>= 8-12 ms`. | Ensure `bootmenu` / panel helper asserts `TX[102]=1` (clamping `TX[1..96]` RGB LEDs `0..74`), keeps SPI timer active `>= 12 ms` (`Trap C`), and confirms `RX[62] bit 0` before closing SPI. Keep `GPIO5_IO05` (`pin 133`) at `0` (`ERR-11`). |
| **`launch-kernel.sh` exits `3` (`EXIT_RO_REMOUNT_FAIL`) or USB stick hits `EROFS`** | **`FAT32` RO Protection (`INV-NK-06`)** | Open `$LOG_RUN` or CWD on `/media/usb1/sda1` / `/mnt/emmc` blocked `mount -o remount,ro` (`EBUSY`), or stick was already `,ro,` (`EROFS`). | `launch-kernel.sh` aborts safely before `insmod`. Ensure `exec >/dev/console 2>&1` runs first, `cd /` precedes `umount`, and verify `,ro` in `/proc/mounts` (`fat_free_clusters` never triggered). Run host `fsck.vfat` if the stick had prior unclean removal. |
| **`/dev/mtd12` formatted after stopping `EP085_Main_R`** | **`INV-NK-01` (`ZERO-FLASH`)** | Sending `SIGSEGV` or `SIGABRT` to `EP085_Main_R` triggers `DebugSub::launchGdbserver`, which formats `/dev/mtd12`. | Stop `EP085_Main_R` strictly with `SIGTERM` (`killall -TERM EP085_Main_R` as enforced in [`launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh)); **never** send `SIGSEGV`, `SIGABRT`, or `SIGKILL` to `EP085_Main_R`. |
| **Unit powers off immediately during GPIO diagnostics** | **`H-05` (`/dev/gpiodrv`)** | Calling `read()` on `/dev/gpiodrv` forces `gpio_direction_input()`; reading pin `93` (`SABRESD_POWER_OFF`) drops `12 V` rail instantly. | Open `/dev/gpiodrv` strictly `O_WRONLY \| O_CLOEXEC`, never `read()` pins `{5, 93, 126, 133, 134, 159}`, and use `/sys/kernel/debug/gpio` for passive inspection. |
| **Unit fails to recover after `> 70 s` or wrong-unit launch** | **`INV-NK-05` / `INV-NK-04`** | `BOOTMENU_UNIT` mismatch (if bypassed) or un-armed `WDOG1` (`SP16_WDT_TIMEOUT_SEC=0`) during hang test. | Disconnect `12 V` DC adapter for `5 s`, remove the FAT32 USB stick from `JA7600`, and power on. Unmodified stock `U-Boot 2009.08` + NAND `v1.60` restores normal operation immediately. |

---

## Verification Checklist (`WF-04` Sign-Off)

- [ ] `python3 tools/check-cleanroom.py --root .` returns `rc=0` (`0` `INV-FW-03` violations).
- [ ] `python3 tools/check-markdown-links.py --root .` returns `rc=0` (`0` broken or out-of-root links).
- [ ] `launch-kernel.sh --preflight-only` exits `0` with `SP16_WDT_TIMEOUT_SEC=60` and `SP16_RAMOOPS_PROBE=1`.
- [ ] `sp16-fb-postcode` renders exact `RGB565` `800x480` bands `0..5` (and `err`) without touching `/sys/class/backlight/backlight*`.
- [ ] `WDOG1` (`0x020BC000`) resets a deliberate Stage 2 hang back to stock `U-Boot 2009.08` + `v1.60` in `<= 60 s`.
- [ ] `sp16-ramoops-probe --verify --file /dev/mem --offset 0x4ff00000 --expect-seq 1` returns `rc=0` post-reset with `0` writes to `/dev/mtd*` or `/dev/mmcblk0*`.
