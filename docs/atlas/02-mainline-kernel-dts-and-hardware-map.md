---
id: NEWKERNEL-ATLAS-02
title: "Mainline Linux 6.12 LTS Build, i.MX6Q Device Tree & sp16-hal Silicon Map"
domain: mainline-kernel
topic: linux612-dts-and-sp16hal-alignment
status: active
verified_commit: 1b32ff5c92ff3360a607e303629e3fab96bdaa6a
code_anchors:
  - kernel/upstream-ref.lock.json
  - kernel/build.sh
  - kernel/patches/series
  - kernel/configs/sp16.config
  - kernel/dts/imx6q-toraiz-sp16.dts
---

# 02 — Mainline Linux `6.12 LTS` Build, i.MX6Q Device Tree & `sp16-hal` Silicon Map

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`)  
> **Governing Specs:** [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](../01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md) · [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](../01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md)  
> **Cross-Layer Grounding:** `QRT1001` (`14` PCBs / `97` BOM / `20` `CN*`), `Megasonda v4.0.0` (`45/46`), `--dsi-probe v2`, and `projects/sp16-hal/` (`Layer 2`).

---

## 1. Upstream `6.12.120` Lockfile, Zero-Vendoring & Kconfig Fragment

### 1.1 Pinned Upstream & Out-of-Tree Build Contract `[OBSERVED-CODE-VERIFIED]`

- **`kernel/upstream-ref.lock.json`:** Pins `linux-6.12.120.tar.xz` (`sha256: 00cef364529fbbb19aa0b69b28292af615d60d395caff411c76c753e3292ac24`), `arch: arm`, `defconfig: imx_v7_defconfig`, `appendedDtb: true`, `preemptRt: true`, `gpuStack: etnaviv`.
- **Zero-Vendoring (`kernel/build.sh`):** Downloads and SHA-256-verifies upstream `6.12.120` into `$WORK_DIR`, applies `kernel/patches/series`, merges `imx_v7_defconfig` + `kernel/configs/sp16.config`, embeds `initramfs` (`SKIP_INITRAMFS=0`), and appends `imx6q-toraiz-sp16.dtb` to emit `out/zImage-sp16-dtb` (`<= 16 MiB`) + `out/imx6q-toraiz-sp16.dtb`.
- `[ADJUDICATED-GAP]` **`PA-17` (WSL2 / `D:\` Policy):** `kernel/build.sh:28-30` defaults `WORK_DIR`, `CACHE_DIR`, and `OUT_DIR` relative to `$REPO_ROOT` (`C:\`), requiring callers on Windows/WSL2 to override `WORK_DIR="$HOME/builds/newkernel/work"` and `OUT_DIR=/mnt/d/sp16-work/...` per `wsl2-d-drive-build-policy.md`.
- `[ADJUDICATED-GAP]` **`NEW-3b` (Missing BusyBox/Dropbear Env Wiring):** `kernel/build.sh` does not propagate `SP16_ARM_BUSYBOX` or `SP16_ARM_DROPBEAR` into `initramfs/build-initramfs.sh:109`, so default `kernel/build.sh` builds omit `/bin/sh` and silently skip `/etc/sp16-init.sh`.

### 1.2 Kconfig Fragment Drift (`kernel/configs/sp16.config`) `[ADJUDICATED-GAP]`

- **Verified Config Highlights `[OBSERVED-CODE-VERIFIED]`:** `CONFIG_LOCALVERSION="-sp16"`, `CONFIG_ARM_APPENDED_DTB=y`, `CONFIG_ARM_ATAG_DTB_COMPAT=y`, `CONFIG_DRM_ETNAVIV=y`, `CONFIG_DRM_IMX=y`, `CONFIG_DRM_IMX_LDB=y`, `CONFIG_FB_SIMPLE=y`, `CONFIG_IMX2_WDT=y`, `CONFIG_PSTORE_RAM=y`, `CONFIG_GPIO_CDEV=y`, `CONFIG_FEC=y`, `CONFIG_SMSC_PHY=y`, `# CONFIG_MTD is not set`, `# CONFIG_IPV6 is not set`.
- **`PA-04` (`P1`, Preemption & Core 3 Isolation):** `sp16.config:13` sets `CONFIG_PREEMPT=y` + `CONFIG_IRQ_FORCED_THREADING=y` rather than `CONFIG_PREEMPT_RT=y` (contradicting `upstream-ref.lock.json:12` `preemptRt: true`), leaving kernel `spinlock_t` non-preemptible. It also enables `CONFIG_NO_HZ_FULL=y` (`L16`) without specifying `nohz_full=3 rcu_nocbs=3 isolcpus=3` in `/chosen/bootargs`.
- **`PA-03b` (`P0`, Empty Patch Series):** `kernel/patches/series` (`L1-2`) contains comments only (`0` patches). Mainline `6.12` therefore has no kernel-side `fb_postcode` writer for Bands `1..3` / `ERR`.
- **`PA-09` (`P2`, Panel LVDS Kconfig):** `CONFIG_DRM_PANEL_LVDS` is unset in `sp16.config` (`&ldb` relies on legacy inline `display-timings`).

---

## 2. Device Tree Silicon Map (`DWX3864`..`DWX3878`) vs. `QRT1001` & `Megasonda`

| Silicon / Board Node | `imx6q-toraiz-sp16.dts` State | Layer 1 (`QRT1001` / `Megasonda` / Errata) Truth | Status / Gap |
| :--- | :--- | :--- | :--- |
| **SoC & Memory** | `MCIMX6Q5EYM10AD`, `memory@10000000` (`1 GiB`) | `i.MX6Q` `996 MHz` (`1,016,612 KiB` RAM, `0` swap) | `[OBSERVED-HW-LIVE]` Match |
| **`ramoops@4ff00000`** | `0x4ff00000..0x4fffffff` (`record=0x20000`, `console=0x40000`, `ftrace=0x20000`, `pmsg=0x20000`) | Upper `1 MiB` DDR3 retention ring (`PA-11` offset `0` collides with `kexec_ram.c` marker) | `[ADJUDICATED-GAP]` `PA-11` (`HF-02`) |
| **`backlight` (`L57-62`)** | `backlight: backlight`, `&pwm2` `50 kHz`, levels `0, 19, 44, 91, 158, 248` | Steps match `INV-MS-BL` (`0x13, 0x2c, 0x5b, 0x9e, 0xf8`); **BUT node name `backlight` creates `/sys/class/backlight/backlight/`** colliding with `sp16-hal` hard block (`-16`) | `[ADJUDICATED-GAP]` **`NEW-1` (`P1`)** |
| **`&ldb` (`CWX4352`, `L319-343`)** | `lvds-channel@0` (`spwg`, `18`-bit, `33 MHz`, `800x480`, `1056x525` -> `59.524 Hz`) | Matches `QRT-ERR-02` (`LVDS0`, `59.53 Hz` live); lacks `panel-lvds` + `backlight` phandle (`PA-09`) and `simple-framebuffer` early handoff (`PA-03b`) | `[ADJUDICATED-GAP]` `PA-03b`, `PA-09` |
| **`&fec` (`IC2602`, `L146-168`)** | `rmii`, `phy-handle = <&ethphy1>` (`reg=<1>`), `GPIO2_IO14` reset, `GPIO2_IO13` IRQ, `ENET_REF_CLK` `SION` | Matches `ERR-05` (`LAN8720A-CP`, `PHYAD=1`, `100Base-TX`, IPv4-only) | `[OBSERVED-HW-LIVE]` Match |
| **`&pmic` (`PFUZE100`, `L209-316`)** | `i2c2` (`0x08`), `GPIO7_IO13` IRQ (`461`), `15` regulator nodes; `L363-369` binds `vdd1p1`/`vdd2p5` to `vgen5_reg` | Omits `&reg_vdd3p0` (`vgen6_reg` `3.3 V` live), leaves `SW1AB`/`SW1C` unconstrained (`0.3..1.875 V` vs `1.25 V` live), omits `always-on`/`fsl,pfuze-support-disable-sw` (`FAULT_DET` `400 ms` hazard) | `[ADJUDICATED-GAP]` **`NEW-2` (`P2`)** |
| **`&gpio5` (`ERR-11`, `L170-180`)** | `dsf-thru-hog`: `GPIO5_IO05` `output-low` (`0`) | Locks `SEL_xDSF_THRU = 0` runtime mode (`1` = Factory Audio Test Mode) | `[OBSERVED-HW-LIVE]` Match |
| **`&gpmi` (`L182-184`)** | `status = "disabled";` + `# CONFIG_MTD is not set` | Eliminates NAND (`MTD`/`UBI`) writes in `6.12` | `[OBSERVED-CODE-VERIFIED]` Match |
| **`&wdog1` (`L412-415`)** | `status = "okay"; timeout-sec = <60>;` | Hardware `60 s` rescue; userland must NEVER open `/dev/watchdog` (`INV-MS-WDG`) | `[OBSERVED-HW-LIVE]` Match |

---

## 3. Audio, Storage & Peripheral Bus Bring-Up (`PA-03a`, `PA-05`, `PA-10`, `PA-18`)

### 3.1 Triple-SSI Audio & `CY2302SXI-1` Clocking (`PA-03a` `P0`) `[ADJUDICATED-GAP]`

- **Declared Now:** `anaclk1: anaclk1` (`22,579,200 Hz`, `L50-54`), `&i2c1` (`ak4458: dac@10` with `GPIO4_IO30` reset, `L186-201`), `&audmux` (`status = "okay"`, `L100`), `&ssi1..&ssi3` (`status = "okay"`, `L371-381`).
- **Missing Hardware Bindings Blocking Wave 5 Audio:**
  - `ak4452@12` (`IC6600` Send/Return / Phones) and `ak4452@13` (`IC6000` Cue) under `&i2c1` (`i2c-0` alias).
  - `GPIO7_IO12` (`CLK_CONT`) clock enable control and `anaclk1` -> `pll4_audio_main_clk` -> `&ssi1..&ssi3` parent/rate bindings.
  - `&audmux` internal/external port routing (`AUD4` <-> `SSI1` `16ch S16_LE TDM256`; `AUD5` <-> `SSI2` clock master `CBM_CFM` raw `S24_LE`; `AUD6` <-> `SSI3` clock slave `CBS_CFS`).
  - ASoC machine card (`simple-audio-card` / `audio-graph-card` or custom Triple-SSI SP-16 machine glue).

### 3.2 `eMMC` (`&usdhc3`) `ZERO-FLASH` Reality in Linux `6.12.120` (`PA-05` / `P0-02`) `[ADJUDICATED-GAP]`

`imx6q-toraiz-sp16.dts:402-410` configures `&usdhc3` (`8 GB` Toshiba `IC3800 THGBMHG6C1LBAWL`, `8`-bit, `non-removable`) with `status = "okay"; read-only;`. Direct inspection of pinned `linux-6.12.120/drivers/mmc/core/host.c:272-352` (`mmc_of_parse()`) and `drivers/mmc/` confirms **`read-only` is NOT parsed in mainline Linux `6.12` MMC core or `sdhci-esdhc-imx`**. With `CONFIG_MMC_BLOCK=y` and `CONFIG_VFAT_FS=y`, `/dev/mmcblk0` remains **read-write at the block layer** — contradicting `STAGE4-5-PERIPHERALS-RT-RUNBOOK.md:126` (`usdhc3` disabled during Stage 3) and violating `ZERO-FLASH` defense-in-depth. **`HF-02` Fix:** Set `&usdhc3 { status = "disabled"; };` in default bring-up DTS (or enforce `set_disk_ro` / disable `CONFIG_MMC_BLOCK`).

### 3.3 SPI, DIN MIDI & USB Host Gaps (`PA-10`, `PA-18`) `[ADJUDICATED-GAP]`

| Bus / Controller | Current DTS (`imx6q-toraiz-sp16.dts`) | Missing Silicon Binding (`QRT1001` / `HF-02`) |
| :--- | :--- | :--- |
| **`&ecspi1` (`L103-115`)** | `subucom@1` (`M2` `IC8008` `spidev`, `4 MHz`, `GPIO4_IO10`), `@0` (`M1` updater) omitted for `ZERO-FLASH` | Missing `GPIO5_IO30` / `GPIO5_IO31` (`XREADY1`/`XREADY2`); userspace must implement `3 ms` timer + `128 B` protocol + `Trap C` |
| **`&ecspi3` (`L117-130`)** | `strip@0` (`AD7147` touch strip, `SPI_MODE_3`, `6 MHz`, `GPIO4_IO24`) | Muxes `GPIO4_IO25` (`iMX_CDC_Pcon`) and `GPIO4_IO28` (`iMX_CDC_xINT`) in pinctrl without binding regulator/hog or IRQ |
| **`&ecspi5` (`L132-144`)** | `dac@0` (`DAC7811` analog filter cutoff, `4 MHz`, `GPIO1_IO17`) | Requires `0x1000 \| code` framing via `spidev` (`[4..3276]`) matching `sp16_rt_guard.c#sp16_dac7811_encode_word` |
| **`&uart2` (`L389-393`)** | Plain TTY `/dev/ttymxc1` (`R3`/`R5` `GPIO_7`/`GPIO_8` `QRT-ERR-01`) | Missing `GPIO1_IO05` (`MIDI_PASS`) control and `SND_SERIAL_GENERIC` / `serdev` `31,250` baud MIDI binding |
| **`&usbh1` (`L395-400`)** | `dr_mode = "host"; disable-over-current;` | Bypasses `IC502 TPS2557DRB` (`5V/500mA`) fault line `GPIO4_IO14` (`USBPWR_OC`, `PA-18`) |

---

## 4. `sp16-hal` (`Layer 2`) Linux `3.0.101` -> `6.12` Migration Contract (`NEW-1`)

`projects/sp16-hal/hal-contract.json` (`144` C11 functions, `10` C++20 wrappers, `17` ioctls, `27` devices) enforces strict hardware safety checks written against stock `3.0.101` kernel drivers. Integrating `newkernel` requires a dedicated `linux612` backend behind `sp16_io_ops_t`:

1. **Backlight (`INV-MS-BL`):** Rename `backlight: backlight` (`dts:57`) to `pwm_backlight: pwm-backlight` and bind it to `panel-lvds` under `&ldb/lvds-channel@0` (`HF-02`), eliminating `/sys/class/backlight/backlight/` so `sp16_backlight.c` never trips its `-16` kernel-Oops guard.
2. **GPIO (`H-05`):** Replace `/dev/gpiodrv` (`O_WRONLY` + RAM shadow) with `GPIO_CDEV` (`/dev/gpiochip*` / `libgpiod` v2), keeping pin `133` (`GPIO5_IO05` `SEL_xDSF_THRU = 0`, `ERR-11`) locked in DTS and `sp16-hal` shadows.
3. **SPI (`CDC-SPI-32`, `Trap A/B/C`, `DAC7811`):** Replace stock kernel-timer chardevs (`/dev/subucom_spi0.1`, `/dev/cdc_spi2.0` ioctls `0x40017001..0x40107000`) with userspace `SCHED_FIFO` `3 ms` timer + `spidev`, preserving `0..74` LED clamping (`SPI-LED-CLAMP`) and `TX[102]=1`/`TX[103]=1`/`>= 12 ms` `Trap C`. Unify `DAC7811` SPI word encoding: stock `3.0.101` `/dev/dac_spi4.0` expects `code & 0x0FFF` (`dac_spi.c` injects `CONTROL_DAC7811 << 4`), whereas `6.12` `spidev` requires `0x1000 | code` (`sp16_rt_guard.c#sp16_dac7811_encode_word`).
4. **Display / GPU (`ERR-12`):** Bridge `sp16_fb_paddr=` via `simple-framebuffer` into `imx-drm` + `DRM_ETNAVIV` KMS/GBM (zero `galcore.ko` / `libGAL-fb.so`), preserving `mlockall(MCL_CURRENT)`-only discipline (`ERR-12`).
