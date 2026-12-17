---
id: NEWKERNEL-ATLAS-02
title: "Mainline Linux 6.12 LTS Build, i.MX6Q Device Tree & sp16-hal Silicon Map"
domain: mainline-kernel
topic: linux612-dts-and-sp16hal-alignment
status: active
verified_commit: 0f2e6a9320ad7117d32c5ca95f37c46b96463e35
code_anchors:
  - kernel/upstream-ref.lock.json
  - kernel/build.sh
  - kernel/patches/series
  - kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch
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

- **`kernel/upstream-ref.lock.json`:** Pins `linux-6.12.120.tar.xz` (`sha256: 00cef364529fbbb19aa0b69b28292af615d60d395caff411c76c753e3292ac24`), `arch: arm`, `defconfig: imx_v7_defconfig`, `appendedDtb: true`, `preemptRt: false`, `gpuStack: etnaviv`.
- **Zero-Vendoring (`kernel/build.sh`):** Downloads and SHA-256-verifies upstream `6.12.120` into `$WORK_DIR`, applies `kernel/patches/series`, merges `imx_v7_defconfig` + `kernel/configs/sp16.config`, embeds `initramfs` (`SKIP_INITRAMFS=0`), and appends `imx6q-toraiz-sp16.dtb` to emit `out/zImage-sp16-dtb` (`<= 16 MiB`) + `out/imx6q-toraiz-sp16.dtb`.
- `[RESOLVED HF-04]` **`PA-17` (WSL2 / `D:\` Policy):** `kernel/build.sh` defaults out-of-tree `WORK_DIR`/`CACHE_DIR`/`OUT_DIR` (no `C:\` build trees) per `wsl2-d-drive-build-policy.md`.
- `[RESOLVED HF-03]` **`NEW-3b` (BusyBox/Dropbear Env Wiring):** `kernel/build.sh` forwards `SP16_ARM_BUSYBOX`/`SP16_ARM_DROPBEAR`/`SP16_ARM_KEYS` + out-of-tree `WORK_DIR` + `-ffile-prefix-map` into `initramfs/build-initramfs.sh`.

### 1.2 Kconfig Fragment Drift (`kernel/configs/sp16.config`) `[ADJUDICATED-GAP]`

- **Verified Config Highlights `[OBSERVED-CODE-VERIFIED]`:** `CONFIG_LOCALVERSION="-sp16"`, `CONFIG_ARM_APPENDED_DTB=y`, `CONFIG_ARM_ATAG_DTB_COMPAT=y`, `CONFIG_DRM_ETNAVIV=y`, `CONFIG_DRM_IMX=y`, `CONFIG_DRM_IMX_LDB=y`, `CONFIG_FB_SIMPLE=y`, `CONFIG_IMX2_WDT=y`, `CONFIG_PSTORE_RAM=y`, `CONFIG_GPIO_CDEV=y`, `CONFIG_FEC=y`, `CONFIG_SMSC_PHY=y`, `CONFIG_SND_SOC_AK4458=y`, `CONFIG_SND_SOC_AK5386=y`, `CONFIG_SND_SIMPLE_CARD=y`, `# CONFIG_MTD is not set`, `# CONFIG_IPV6 is not set`.
- **`PA-04` (`P1`, Preemption & Core 3 Isolation) `[RESOLVED HF-02]`:** Honest vanilla `6.12.120` RT baseline adopted: `CONFIG_PREEMPT=y` + `CONFIG_IRQ_FORCED_THREADING=y` + `CONFIG_NO_HZ_FULL=y` with `nohz_full=3 rcu_nocbs=3` bootargs; `upstream-ref.lock.json` updated to `preemptRt: false` (no `CONFIG_PREEMPT_RT=y`).
- **`PA-03a` (`P0`, Triple-SSI ASoC) `[RESOLVED Wave 8]`:** `kernel/patches/series` now applies `kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch` (registers `asahi-kasei,ak4452` in `sound/soc/codecs/ak4458.c` with a 2-channel `ak4452-aif` DAI, `S16_LE`/`S20_3LE`/`S24_LE`/`S32_LE`); `kernel/configs/sp16.config` adds `CONFIG_SND_SOC_AK5386=y`; DTS adds `ak4452_io@12`, `ak4452_dsf@13`, `ak5386_in`, `ak5386_dsf`, and `sound_sp16` simple-audio-card with 3 dai-links.
- **`PA-03b` (`P0`, Empty Patch Series):** `kernel/patches/series` (`L1-2`) now contains `0001-asoc-ak4458-add-ak4452-compatible.patch` (1 patch); kernel-side `fb_postcode` writer for Bands `1..3` / `ERR` remains unimplemented (empty beyond this patch).
- **`PA-09` (`P2`, Panel LVDS Kconfig):** `CONFIG_DRM_PANEL_LVDS` is unset in `sp16.config` (`&ldb` relies on legacy inline `display-timings`).

---

## 2. Device Tree Silicon Map (`DWX3864`..`DWX3878`) vs. `QRT1001` & `Megasonda`

| Silicon / Board Node | `imx6q-toraiz-sp16.dts` State | Layer 1 (`QRT1001` / `Megasonda` / Errata) Truth | Status / Gap |
| :--- | :--- | :--- | :--- |
| **SoC & Memory** | `MCIMX6Q5EYM10AD`, `memory@10000000` (`1 GiB`) | `i.MX6Q` `996 MHz` (`1,016,612 KiB` RAM, `0` swap) | `[OBSERVED-HW-LIVE]` Match |
| **`ramoops@4ff00000`** | `0x4ff00000..0x4fffffff` (`record=0x20000`, `console=0x40000`, `ftrace=0x20000`, `pmsg=0x20000`) | Upper `1 MiB` DDR3 retention ring; `kexec_ram.c` marker relocated to tail `0x4FFFF000` (`HF-01` RESOLVED) | `[RESOLVED HF-01]` `PA-11` |
| **`backlight` (`L57-62`)** | `pwm_backlight: pwm-backlight`, `&pwm2` `50 kHz`, levels `0, 19, 44, 91, 158, 248` | Steps match `INV-MS-BL` (`0x13, 0x2c, 0x5b, 0x9e, 0xf8`); renamed to `pwm_backlight: pwm-backlight` (`INV-MS-BL`), bound to `panel-lvds` under `&ldb/lvds-channel@0` (`HF-02` RESOLVED) | `[RESOLVED HF-02]` **`NEW-1`** |
| **`&ldb` (`CWX4352`, `L319-343`)** | `lvds-channel@0` (`panel-lvds`, `jeida-18`, `33 MHz`, `800x480`) | Matches `QRT-ERR-02` (`LVDS0`, `59.53 Hz` live); `panel_cwx4352` (`panel-lvds`) + `backlight` phandle (`HF-02` RESOLVED); `simple-framebuffer` early handoff retained Wave 8 | `[RESOLVED HF-02]` `PA-03b`, `PA-09` |
| **`&fec` (`IC2602`, `L146-168`)** | `rmii`, `phy-handle = <&ethphy1>` (`reg=<1>`), `GPIO2_IO14` reset, `GPIO2_IO13` IRQ, `ENET_REF_CLK` `SION` | Matches `ERR-05` (`LAN8720A-CP`, `PHYAD=1`, `100Base-TX`, IPv4-only) | `[OBSERVED-HW-LIVE]` Match |
| **`&pmic` (`PFUZE100`, `L209-316`)** | `i2c2` (`0x08`), `GPIO7_IO13` IRQ (`461`), `15` regulator nodes; `&reg_vdd3p0` bound to `vgen6_reg` (`3.3 V`) | `SW1AB`/`SW1C` constrained to `1.25 V`; `vdd1p1`/`vdd2p5` re-bound | `[RESOLVED HF-02]` **`NEW-2`** |
| **`&gpio5` (`ERR-11`, `L170-180`)** | `dsf-thru-hog`: `GPIO5_IO05` `output-low` (`0`) | Locks `SEL_xDSF_THRU = 0` runtime mode (`1` = Factory Audio Test Mode) | `[OBSERVED-HW-LIVE]` Match |
| **`&gpmi` (`L182-184`)** | `status = "disabled";` + `# CONFIG_MTD is not set` | Eliminates NAND (`MTD`/`UBI`) writes in `6.12` | `[OBSERVED-CODE-VERIFIED]` Match |
| **`&wdog1` (`L412-415`)** | `status = "okay"; timeout-sec = <60>;` | Hardware `60 s` rescue; userland must NEVER open `/dev/watchdog` (`INV-MS-WDG`) | `[OBSERVED-HW-LIVE]` Match |

---

## 3. Audio, Storage & Peripheral Bus Bring-Up (`PA-03a`, `PA-05`, `PA-10`, `PA-18`)

### 3.1 Triple-SSI Audio & `CY2302SXI-1` Clocking (`PA-03a` `P0`) `[RESOLVED Wave 8]`

- **Wave 8 Bring-Up (Resolved):** `anaclk1: anaclk1` (`22,579,200 Hz`, `L50-54`), `&i2c1` (`ak4458: dac@10` with `GPIO4_IO30` reset, `L186-201`, now `#sound-dai-cells = <0>`), plus `ak4452_io: dac@12` (`IC6600` Send/Return / Phones) and `ak4452_dsf: dac@13` (`IC6000` Prophet-6 DSF Send) under `&i2c1` (`i2c-0` alias); `ak5386_in` (`IC5203` Input ADC) and `ak5386_dsf` (`IC6001` Prophet-6 DSF Return ADC) nodes; `&audmux` (`status = "okay"`, `L100`) with 6 port nodes (`mux-ssi1`/`mux-aud4` SSI1<->AUD4, `mux-ssi2`/`mux-aud5` SSI2<->AUD5, `mux-ssi3`/`mux-aud6` SSI3<->AUD6); `&ssi1..&ssi3` (`status = "okay"`, `L371-381`, now with `assigned-clocks`/`assigned-clock-rates = 22579200`); `sound_sp16` `simple-audio-card` with 3 dai-links (ak4458 TDM 16ch, ak4452-io, ak4452-dsf); `&clks` routes `PLL4_AUDIO` via `IMX6QDL_CLK_LVDS1_IN` (`anaclk1`); `&gpio7` `audio-clk-gate-hog` drives `GPIO7_IO12` `CLK_CONT` high to enable `IC3500`/`IC3502`.
- **Kconfig:** `CONFIG_SND_SOC_AK4458=y` + `CONFIG_SND_SOC_AK5386=y` + `CONFIG_SND_SIMPLE_CARD=y`.
- **Codec Patch:** `kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch` adds `asahi-kasei,ak4452` compatible + 2-channel `ak4452-aif` DAI to `sound/soc/codecs/ak4458.c`.

### 3.2 `eMMC` (`&usdhc3`) `ZERO-FLASH` Alignment (`PA-05` / `P0-02`) `[RESOLVED HF-02]`

`imx6q-toraiz-sp16.dts` keeps internal `8 GB` eMMC (`&usdhc3`, `mmc0` alias; Toshiba `IC3800 THGBMHG6C1LBAWL`, `8`-bit, `non-removable`) at `status = "okay"` for internal user sample/project storage; the ineffective `read-only;` property (ignored by `linux-6.12.120` `mmc_of_parse()`) is removed, and `&gpmi` stays `status = "disabled"` with `# CONFIG_MTD is not set` (ZERO-FLASH firmware protection). `/dev/mmcblk0` remains block-layer RW for sample/project data only; firmware partitions are never mounted or written.

### 3.3 SPI, DIN MIDI & USB Host Gaps (`PA-10`, `PA-18`) `[ADJUDICATED-GAP]`

| Bus / Controller | Current DTS (`imx6q-toraiz-sp16.dts`) | Missing Silicon Binding (`QRT1001` / `HF-02`) |
| :--- | :--- | :--- |
| **`&ecspi1` (`L103-115`)** | `subucom@1` (`M2` `IC8008` `spidev`, `4 MHz`, `GPIO4_IO10`), `@0` (`M1` updater) omitted for `ZERO-FLASH`; pinctrl now binds `GPIO5_IO30`/`GPIO5_IO31` (`XREADY1`/`XREADY2`, `H-05` safe inputs) `[RESOLVED Wave 8]` | Userspace must implement `3 ms` timer + `128 B` protocol + `Trap C` |
| **`&ecspi3` (`L117-130`)** | `strip@0` (`AD7147` touch strip, `SPI_MODE_3`, `6 MHz`, `GPIO4_IO24`); pinctrl now documents `GPIO4_IO25` (`cdc_pcon`, Q8043 `V+3R3D`) and `GPIO4_IO28` (`cdc_int`, active-LOW IRQ) `[RESOLVED Wave 8]` | Regulator/hog or IRQ binding still pending userspace |
| **`&ecspi5` (`L132-144`)** | `dac@0` (`DAC7811` analog filter cutoff, `4 MHz`, `GPIO1_IO17`) | Requires `0x1000 \| code` framing via `spidev` (`[4..3276]`) matching `sp16_rt_guard.c#sp16_dac7811_encode_word` |
| **`&uart2` (`L389-393`)** | Plain TTY `/dev/ttymxc1` (`R3`/`R5` `GPIO_7`/`GPIO_8` `QRT-ERR-01`); now binds `serdev` `serial-midi` at `31250` baud and `&gpio1` `midi-pass-hog` (`GPIO1_IO05` `MIDI_PASS`, output-low) `[RESOLVED Wave 8]` | `MIDI_PASS` THRU gate control in userspace |
| **`&usbh1` (`L395-400`)** | `dr_mode = "host"`; now wires `pinctrl_usbh1` binding `GPIO4_IO14` (`USBPWR_OC`, `IC502 TPS2557DRB`), `over-current-active-low` replaces `disable-over-current` (`PA-18`) `[RESOLVED Wave 8]` | `IC502` `5V/500mA` fault handling in userspace |

---

## 4. `sp16-hal` (`Layer 2`) Linux `3.0.101` -> `6.12` Migration Contract (`NEW-1`)

`projects/sp16-hal/hal-contract.json` (`144` C11 functions, `10` C++20 wrappers, `17` ioctls, `27` devices) enforces strict hardware safety checks written against stock `3.0.101` kernel drivers. Integrating `newkernel` requires a dedicated `linux612` backend behind `sp16_io_ops_t`:

1. **Backlight (`INV-MS-BL`):** Rename `backlight: backlight` (`dts:57`) to `pwm_backlight: pwm-backlight` and bind it to `panel-lvds` under `&ldb/lvds-channel@0` (`HF-02`), eliminating `/sys/class/backlight/backlight/` so `sp16_backlight.c` never trips its `-16` kernel-Oops guard.
2. **GPIO (`H-05`):** Replace `/dev/gpiodrv` (`O_WRONLY` + RAM shadow) with `GPIO_CDEV` (`/dev/gpiochip*` / `libgpiod` v2), keeping pin `133` (`GPIO5_IO05` `SEL_xDSF_THRU = 0`, `ERR-11`) locked in DTS and `sp16-hal` shadows.
3. **SPI (`CDC-SPI-32`, `Trap A/B/C`, `DAC7811`):** Replace stock kernel-timer chardevs (`/dev/subucom_spi0.1`, `/dev/cdc_spi2.0` ioctls `0x40017001..0x40107000`) with userspace `SCHED_FIFO` `3 ms` timer + `spidev`, preserving `0..74` LED clamping (`SPI-LED-CLAMP`) and `TX[102]=1`/`TX[103]=1`/`>= 12 ms` `Trap C`. Unify `DAC7811` SPI word encoding: stock `3.0.101` `/dev/dac_spi4.0` expects `code & 0x0FFF` (`dac_spi.c` injects `CONTROL_DAC7811 << 4`), whereas `6.12` `spidev` requires `0x1000 | code` (`sp16_rt_guard.c#sp16_dac7811_encode_word`).
4. **Display / GPU (`ERR-12`):** Bridge `sp16_fb_paddr=` via `simple-framebuffer` into `imx-drm` + `DRM_ETNAVIV` KMS/GBM (zero `galcore.ko` / `libGAL-fb.so`), preserving `mlockall(MCL_CURRENT)`-only discipline (`ERR-12`).
