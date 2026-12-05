---
id: ADR-002
title: "ADR-002: Mainline Linux 6.12 LTS (`PREEMPT_RT` + `etnaviv`) and Zero-UART Diagnostics"
type: architecture-decision
status: accepted
date: 2026-12-05
target_profile: sp16-1.60 / imx6q-linux-6.12-lts / newkernel-v1
tags:
  - adr
  - adr-002
  - mainline-6-12-lts
  - preempt-rt
  - etnaviv
  - zero-uart
  - fb0-postcode
  - ramoops
---

# ADR-002: Mainline Linux 6.12 LTS (`PREEMPT_RT` + `etnaviv`) and Zero-UART Diagnostics

> **Decision ID:** `ADR-002`  
> **Status:** `Accepted (Binding — Wave 0)`  
> **Date:** `2026-12-05`  
> **Primary Author (Tier 1):** `chief-architect`  
> **Companion Decisions:** [`ADR-001`](./ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md)

---

## 1. Context & Kernel Selection Rationale

Strategy A (`ADR-001`) replaces the running stock `Linux 3.0.101` kernel in DDR3 RAM with a modern `ARCH=arm` kernel (`imx6q-toraiz-sp16.dtb`). We evaluated three candidate kernel baselines:

1. **Vendor `nxp-imx/linux-imx` (`lf-6.12.y`):** Relies on downstream Vivante `galcore` (`6.4.x`) and NXP Yocto `imx-gpu-viv` proprietary userspace blobs, perpetuating closed-source GPU coupling.
2. **Legacy `3.0.101` Recompile:** Lacks Device Tree (`CONFIG_OF`), modern `PREEMPT_RT`, `libgpiod` v2, `etnaviv`, `CONFIG_NAMESPACES`, `DEVTMPFS`, and modern ALSA SoC codecs.
3. **Mainline Linux `6.12 LTS` (`kernel.org`, Selected):** Upstreamed `PREEMPT_RT` (`CONFIG_PREEMPT_RT=y` natively available for ARMv7 `i.MX6Q` without out-of-tree RT patch drift), open-source **`etnaviv`** DRM/KMS + Mesa GPU acceleration (eliminating `galcore` and `ERR-12` `mlockall(MCL_FUTURE)` deadlocks), standard **`libgpiod` v2** (`/dev/gpiochip*`, eliminating `/dev/gpiodrv` `H-05` read-cuts-power trap), standard **`spidev`** (`ECSPI1/3/5`), upstream **`fec` + `smsc`** (`LAN8720A-CP` `RMII` `PHYAD=1`), **`imx-ldb`** (`LVDS0`), **`pwm-imx27`** (`PWM2`), **`gpmi-nand`** (read-only mount option), **`sdhci-esdhc-imx`** (`uSDHC3` eMMC), **`fsl_ssi` / `imx-audmux` / `ak4458`** (`anaclk_1 = 22.5792 MHz`), and **`imx2-wdt`**.

---

## 2. Kernel Packaging & Boot Decision

- **Single-Image `zImage` + Appended DTB + Embedded `initramfs`:**
  - Enable `CONFIG_ARM_APPENDED_DTB=y` so `cat zImage imx6q-toraiz-sp16.dtb > zImage-dtb` produces a single self-contained kernel+DTB binary staged by `kexec_ram.ko` (zero reliance on bootloader `fdt` commands).
  - Embed a minimal `musl`/BusyBox `initramfs` (`CONFIG_INITRAMFS_SOURCE`) directly inside the kernel image so early userspace (`/init`), `eth0` network bring-up, and Dropbear SSH operate independently of external rootfs media after USB/eMMC are remounted read-only.
- **Deferred Peripherals (Out of Wave 1-3 Scope):**
  - Epson `IC4100 S2R72V27` USB-B Device controller on 16-bit EIM (`s1r72v27_udc`) is NOT required for initial kernel bring-up and is tracked as a dedicated later-wave driver effort.
  - Stock `EP085_Main_R` (`armel softfp <= GLIBC_2.13` + `Galcore 4.6.9`) is ABI-incompatible with Mainline `6.12` + `etnaviv` by design; `newkernel` targets modern open userspace (`livesp16` / modern `armhf`/`armel` Mesa).

---

## 3. Zero-UART Diagnostics Architecture

Retail TORAIZ SP-16 units do not expose `UART1` (`ttymxc0`) externally without disassembly and soldering. Every `newkernel` boot stage MUST therefore be observable and recoverable without a serial cable via **four deterministic diagnostic channels**:

### 3.1 `/dev/fb0` `800x480` RGB565 Postcode Bands
Before jumping, `launch-kernel.sh` / `kexec_ram.ko` preserves the active `DISP3 BG` framebuffer physical address (`smem_start`, `800 x 480`, `16 bpp` `RGB565`, `stride = 1600 B`, `smem_len = 768,000 B`) while `LVDS0` (`IC7000 BU90R104`) and `PWM2` backlight stay active. Early assembly/C boot stages write solid `800 x 80` horizontal colour bands directly to `smem_start`:

| Band | Scanlines (`y`) | Boot Stage | RGB565 Color |
| :---: | :---: | :--- | :--- |
| **0** | `0..79` | Pre-handoff / `kexec_ram` quiesce | Amber (`0xFC00`) |
| **1** | `80..159` | ARM `zImage` decompressor (`decompress_kernel`) | Cyan (`0x07FF`) |
| **2** | `160..239` | `stext` / Early MMU initialization | Blue (`0x001F`) |
| **3** | `240..319` | `setup_arch` / Device Tree (`imx6q-toraiz-sp16.dtb`) parse | Magenta (`0xF81F`) |
| **4** | `320..399` | Embedded `initramfs` `/init` execution | Yellow (`0xFFE0`) |
| **5** | `400..479` | `eth0` (`LAN8720A-CP`) + Dropbear SSH ready | Green (`0x07E0`) |
| **Fault** | `400..479` / Border | Kernel panic / fatal fault hook | Red (`0xF800`) |

### 3.2 `imx2-wdt` `60 s` Hardware Auto-Recovery
- Because `i.MX6Q` `imx2-wdt.0` implements hardware-enforced countdown (`~60 s` timeout; `CONFIG_WATCHDOG_NOWAYOUT=y` in stock `3.0.101`), an unresponsive boot hang automatically triggers a clean SoC reset back into stock `U-Boot` + `mtd3` NAND within `60 s`.
- **Safety Invariant (`INV-MS-WDG`):** Normal preflight/userland tooling NEVER opens `/dev/watchdog` arbitrarily. Watchdog supervision in `6.12 LTS` (`imx2_wdt`) MUST only be kicked once `initramfs` `/init` reaches healthy state (or left disarmed until explicit bring-up watchdog test mode), guaranteeing zero silent infinite-hang soft-locks.

### 3.3 `eth0` `LAN8720A-CP` RMII SSH Telemetry
- `imx6q-toraiz-sp16.dts` explicitly overrides Sabre-SD's `RGMII AR8031` configuration with `phy-mode = "rmii"`, `PHYAD = 1`, `50 MHz` reference clock, and `GPIO2_IO14` `ENET_xRST` (`ERR-05`: `100Base-TX` RMII only).
- `initramfs` `/init` brings up `eth0` using the configured `${SP16_IP}` endpoint (supplied via boot config/environment, never hardcoded RFC1918 IP) and starts Dropbear SSH for live `dmesg`, `/proc/interrupts`, `/sys/kernel/debug`, and `ramoops` retrieval.

### 3.4 DDR3 Upper-RAM Retention (`ramoops` @ `0x4FF00000`)
- The top `1 MiB` of physical DDR3 (`0x4FF00000..0x4FFFFFFF`, inside `0x10000000..0x4FFFFFFF`) is reserved via Device Tree `reserved-memory` (`compatible = "ramoops"`) so warm resets or `imx2-wdt` resets preserve panic `dmesg` / console logs in DRAM when probed in a subsequent `ramoops`-enabled boot.

---

## 4. Consequences & Verification Criteria

- **Positive:** Full modern mainline kernel stack with `PREEMPT_RT`, open `etnaviv` DRM/KMS, safe `libgpiod` v2, and complete visibility on sealed retail units without soldering `UART1`.
- **Negative / Trade-offs:** Requires careful DTS verification against `QRT1001` pinmux and Sabre-SD divergences (`ERR-01..12`, `QRT-ERR-01..10`) to avoid wrong clock/PHY/regulator bindings.
- **Verification Gate:** Wave 3-5 gates require clean `zImage-dtb` cross-compile (`<= 16 MiB`), DTS schema check (`dtbs_check`), `fb0` postcode unit/QEMU framebuffer pixel-band verification, and live `eth0` SSH + `dmesg` capture.
