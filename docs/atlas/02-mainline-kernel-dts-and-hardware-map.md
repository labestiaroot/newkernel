---
id: NEWKERNEL-ATLAS-02
title: "Mainline Linux 6.12 LTS Build, i.MX6Q Device Tree & sp16-hal Silicon Map"
domain: mainline-kernel
topic: linux612-dts-and-sp16hal-alignment
status: active
verified_commit: 3e53c7c
code_anchors:
  - kernel/upstream-ref.lock.json
  - kernel/build.sh
  - kernel/patches/series
  - kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch
  - kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch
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

### 1.2 Kconfig Fragment (`kernel/configs/sp16.config`) & Wave 7B Silicon Fixes `[OBSERVED-HW-LIVE]` / `[OBSERVED-CODE-VERIFIED]`

- **Verified Config Highlights (`sp16.config`):** `CONFIG_LOCALVERSION="-sp16"`, `CONFIG_ARM_APPENDED_DTB=y`, `# CONFIG_ARM_ATAG_DTB_COMPAT is not set` (`41a3187`), `# CONFIG_CPU_IDLE is not set` (`41a3187`), `# CONFIG_CPU_FREQ is not set` + `CONFIG_IMX_THERMAL=y` (PR #13 tempmon, passive policy), `# CONFIG_ARM_IMX6Q_CPUFREQ is not set` (`41a3187`), `CONFIG_DMADEVICES=y` + `CONFIG_IMX_SDMA=y` (PR #13 SDMA unblock), `CONFIG_EXTRA_FIRMWARE` bundles `sdma-imx6q.bin` (v3.6, build-time SHA-256 verified, zero blobs in git), `CONFIG_DRM_ETNAVIV=y`, `CONFIG_DRM_IMX=y`, `CONFIG_DRM_IMX_LDB=y`, `CONFIG_DRM_PANEL_LVDS=y`, `CONFIG_FB_SIMPLE=y`, `CONFIG_IMX2_WDT=y`, `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` (`41a3187`), `CONFIG_PSTORE_RAM=y`, `CONFIG_GPIO_CDEV=y`, `CONFIG_FEC=y`, `CONFIG_SMSC_PHY=y`, `CONFIG_SND_SOC_AK4458=y`, `CONFIG_SND_SOC_AK5386=y`, `CONFIG_SND_SIMPLE_CARD=y`, `# CONFIG_MTD is not set`, `# CONFIG_IPV6 is not set`. Initramfs now ships a static `/dev/console` (5:1).
- **`PA-04` (`P1`, Preemption & Core 3 Isolation) `[RESOLVED HF-02 + 41a3187]`:** Honest vanilla `6.12.120` RT baseline: `CONFIG_PREEMPT=y` + `CONFIG_IRQ_FORCED_THREADING=y` + `CONFIG_NO_HZ_FULL=y` with `nohz_full=3 rcu_nocbs=3` bootargs; `CPU_IDLE=n` and `ARM_IMX6Q_CPUFREQ=n` lock deterministic `996 MHz` under fixed `1.25 V` LDO-bypass rails; `upstream-ref.lock.json` sets `preemptRt: false`.
- **`PA-03a` (`P0`, Triple-SSI ASoC) `[RESOLVED Wave 8]`:** `kernel/patches/series` applies `0001-asoc-ak4458-add-ak4452-compatible.patch`; `sp16.config` sets `CONFIG_SND_SOC_AK5386=y`; DTS adds `ak4452_io@12`, `ak4452_dsf@13`, `ak5386_in`, `ak5386_dsf`, and `sound_sp16` simple-audio-card with 3 dai-links.
- **Wave 7B Watchdog & Patch-Loop Fix (`41a3187`):** `kernel/patches/series` now also applies `0002-watchdog-imx2-wdt-ping-when-running.patch` (`imx2_wdt_ping(wdog)` inside `imx2_wdt_is_running()` so running `WDOG1` reloads `60 s` at probe time), and `kernel/build.sh` drops the stale `.sp16-patches.ok` gate so new series patches always apply on cached `$KSRC_DIR`.
- **`PA-09` (`P2`, Panel LVDS Kconfig) `[RESOLVED HF-02 + 41a3187]`:** `CONFIG_DRM_PANEL_LVDS=y` enabled; `&ldb` uses `panel_cwx4352` (`panel-lvds`, `jeida-18`, `backlight = <&pwm_backlight>`) and `&clks` routes `IMX6QDL_CLK_LDB_DI0_SEL -> IMX6QDL_CLK_PLL5_VIDEO_DIV` for `TO1.5` LVDS0 display timing (`[OBSERVED-HW-LIVE]`).

---

## 2. Device Tree Silicon Map (`DWX3864`..`DWX3878`) vs. `QRT1001` & `Megasonda`

| Silicon / Board Node | `imx6q-toraiz-sp16.dts` State | Layer 1 (`QRT1001` / `Megasonda` / Errata) Truth | Status / Gap |
| :--- | :--- | :--- | :--- |
| **SoC, L2 & Memory** | `MCIMX6Q5EYM10AD`, `memory@10000000` (`1 GiB`), `&cpu0` capped `<= 996 MHz` (`/delete-property/ pu-supply`) | `[OBSERVED-HW-LIVE]` `i.MX6Q rev 1.5 (TO1.5)`, `L2C-310` `16-way 1024 kB` (`CACHE_ID 0x410000c7`, `AUX_CTRL 0x76470001`), `CAAM Era 4`, `SNVS RTC` | `[OBSERVED-HW-LIVE]` Match (`41a3187`) |
| **`ramoops@4ff00000`** | `0x4ff00000..0x4fffffff` (`record=0x20000`, `console=0x40000`, `ftrace=0x20000`, `pmsg=0x20000`) | `[OBSERVED-HW-LIVE]` Registers in `6.12`; however Pioneer `U-Boot` relocates over `0x4ff00000` on warm `WDOG1` reset (untouched candidate: `0x4f000000..0x4fefffff`) | `[OBSERVED-HW-LIVE]` `ramoops` active |
| **`backlight` (`L60-65`)** | `pwm_backlight: pwm-backlight`, `&pwm2` `50 kHz`, levels `0, 19, 44, 91, 158, 248` | `[OBSERVED-HW-LIVE]` `imx-drm` + `panel-lvds` `CWX4352` + `pwm-backlight` rendered Tux + Bands `4/5` on real LCD (`INV-MS-BL` clean) | `[OBSERVED-HW-LIVE]` Match |
| **`&ldb` (`CWX4352`, `L67-92,620-636`)** | `lvds-channel@0` (`panel-lvds`, `jeida-18`, `33 MHz`, `800x480`), `LDB_DI0_SEL -> PLL5_VIDEO_DIV` | `[OBSERVED-HW-LIVE]` Matches `QRT-ERR-02` (`LVDS0`, `TO1.5` `PLL5_VIDEO_DIV` clock routing added in `41a3187`) | `[OBSERVED-HW-LIVE]` Match |
| **`&fec` (`IC2602`, `L366-393`)** | `rmii`, `phy-handle = <&ethphy1>` (`reg=<1>`, `reset-gpios = <&gpio2 14>`, `PHY_POLL`), `50 MHz` `ENET_REF_CLK` | `[OBSERVED-HW-LIVE]` `SMSC LAN8710/LAN8720` `PHYAD=1` probed; `eth0` Link Up `100Mbps/Full` (`flow control off`, `324` IRQs in soak), MAC preserved via `fec.macaddr=<SCRUBBED_MAC>`; `CPU_IDLE=n` + `ethphy1` reset eliminated `FEC_OPEN_1` freeze; Dropbear SSH live in `4.47 s` on PR #11 production build. | `[OBSERVED-HW-LIVE]` |
| **`&pmic` (`PFUZE100`) & `&gpc`** | `i2c2` (`0x08`), `sw1ab`/`sw1c`/`reg_pu` locked `1250000 uV` (`regulator-allow-bypass`); `&gpc/pgc /delete-node/ power-domain@1`; `&gpu_*`/`&vpu` disabled | `[OBSERVED-HW-LIVE]` `PFUZE100` (Full `2`, Metal `1`, FAB `0`, FIN `0`) LDO-bypass `1.25 V` active: `SW1AB/SW1C/vddarm/vddsoc=1.25V`, `vddpu` disabled at `1.25V`, `SW2=3.3V`, `SW3A/B=1.5V`, `SW4=3.15V`, `SWBST=5.0V`, `VSNVS=3.0V`, `VREFDDR=0.75V`, `VGEN1/2=1.5V`, `VGEN3=2.5V`, `VGEN4=1.8V`, `VGEN5=3.0V`, `VGEN6=3.3V`. Stage 5A must set `VDD_PU` `LDO_FET_FULL_ON` (`0x1F`) before re-enabling `pd_pu`. | `[OBSERVED-HW-LIVE]` |
| **`&usdhc3` (`8 GB` eMMC) & `&usbh1`** | `usdhc3` `status = "okay"` (`8-bit`, `non-removable`), `&usbh1` `disable-over-current` + `GPIO4_IO14` pinctrl | `[OBSERVED-HW-LIVE]` `mmcblk0: mmc0:0001 008G30 7.28 GiB` (`p1`/`boot0`/`boot1`/`rpmb`), `USBH1 EHCI` `ci_hdrc.0` probed cleanly | `[OBSERVED-HW-LIVE]` Match |
| **`&gpio5` (`ERR-11`) & `&gpmi`** | `dsf-thru-init` + `input-limiter-init` (`GPIO5_IO05=0`, `GPIO5_IO06=0` at probe, then released: `pioneer,release-after-init`, patch `0007`; `gpio-line-names` `SEL_xDSF_THRU`, `LMT_xOFF_ON`), `&gpmi` `status = "disabled"` + `!CONFIG_MTD` | Boot level `SEL_xDSF_THRU = 0` (filter on the send/return loop, `MAIN` direct; `1` = filter in the `MAIN` path, app-driven); zero NAND exposure (`ZERO-FLASH`) | `[OBSERVED-CODE-VERIFIED]` Match |
| **`ADDA_xRST` (shared codec reset)** | `GPIO4_IO30` (ball T25, pin 126) hogged output-high on `&gpio4` (PR #13) | Active-LOW HIGH=released, confirmed by QRT1001 for all 5 converters (IC5400 AK4458VN, IC6600/IC6000 AK4452, IC5203/IC6001 AK5386VT) | `[OBSERVED-HW-LIVE]` (PR #13) |
| **`&wdog1` (`L740-743`)** | `status = "okay"; timeout-sec = <60>;` + `0002-watchdog-imx2-wdt-ping-when-running.patch` | Hardware `60 s` rescue; `41a3187` forces `WSR` service ping in `imx2_wdt_probe()` when already running | `[OBSERVED-CODE-VERIFIED]` Fixed (`41a3187`) |

---

## 3. Audio, Storage & Peripheral Bus Bring-Up (`PA-03a`, `PA-05`, `PA-10`, `PA-18`)

### 3.1 Triple-SSI Audio & `CY2302SXI-1` Clocking (`PA-03a` `P0`) `[RESOLVED Wave 8; Stage 5B DMA pending]`

- **Wave 8 Bring-Up (Resolved):** `anaclk1: anaclk1` (audio root clock from IC3502 CY2302SXI-1 gated by GPIO7_IO12 CLK_CONT is **45.1584 MHz (1024 fs)**, NOT 22.5792 MHz; using 22579200 in DTS would run fsl_ssi at 88.2 kHz), `&i2c1` (`ak4458: dac@10` with `GPIO4_IO30` reset, `L186-201`, now `#sound-dai-cells = <0>`), plus `ak4452_io: dac@12` (`IC6600` Send/Return / Phones) and `ak4452_dsf: dac@13` (`IC6000` Prophet-6 DSF Send) under `&i2c1` (`i2c-0` alias); `ak5386_in` (`IC5203` Input ADC) and `ak5386_dsf` (`IC6001` Prophet-6 DSF Return ADC) nodes; `&audmux` (`status = "okay"`, `L100`) with 6 port nodes (`mux-ssi1`/`mux-aud4` SSI1<->AUD4, `mux-ssi2`/`mux-aud5` SSI2<->AUD5, `mux-ssi3`/`mux-aud6` SSI3<->AUD6); `&ssi1..&ssi3` (`status = "okay"`, `L371-381`); `sound_sp16` `simple-audio-card` with 3 dai-links (ak4458 TDM 16ch, ak4452-io, ak4452-dsf), single codec child per dai-link + `sound-name-prefix` + AK4458/AK4452 register parity; `&clks` routes `PLL4_AUDIO` via `IMX6QDL_CLK_LVDS1_IN` (`anaclk1`); `&gpio7` `audio-clk-gate-hog` drives `GPIO7_IO12` `CLK_CONT` high to enable `IC3500`/`IC3502`. **SSI3/AUD6 is strictly SLAVE to SSI2/AUD5** (fix DTS master/slave before booting audio). Shared `ADDA_xRST`: GPIO4_IO30 (ball T25, pin 126) active-LOW HIGH=released, hogged output-high on `&gpio4` for all 5 converters.
- **Kconfig:** `CONFIG_SND_SOC_AK4458=y` + `CONFIG_SND_SOC_AK5386=y` + `CONFIG_SND_SIMPLE_CARD=y`.
- **Codec Patch:** `kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch` adds `asahi-kasei,ak4452` compatible + 2-channel `ak4452-aif` DAI to `sound/soc/codecs/ak4458.c`.
- **[OBSERVED-HW-LIVE] I2C0 codec presence:** PR #11 production boot confirmed `0x10 AK4458VN`, `0x12 AK4452 #1`, `0x13 AK4452 #2` present on I2C0 bus 0.
- **[OBSERVED-HW-LIVE] Stage 5B blocker (deferred probes, `t=12.66s..12.72s`):** `fsl-ssi-dai` for SSI1 `0x02028000`, SSI2 `0x0202c000`, SSI3 `0x02030000` deferred with `Failed to init PCM DMA`; `spi_imx` for ECSPI1 `0x02008000`, ECSPI2 `0x02010000`, ECSPI3 `0x02018000` deferred with `can't get the TX DMA channel!`. Root cause: `CONFIG_IMX_SDMA` not enabled and `sdma-imx6q.bin` not bundled in initramfs. **Next PR scope:** enable `CONFIG_IMX_SDMA`, bundle `sdma-imx6q.bin` in `initramfs/` (wire via `kernel/build.sh`), then verify ALSA cards, `/dev/spidev*`, `sp16-dsf-probe`, and Core-3 `cyclictest`. `anatop:tempmon` defer (`imx_thermal: failed to register cpufreq cooling device`) is expected while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled under fixed `996 MHz` / `1.25 V` LDO-bypass.

### 3.2 `eMMC` (`&usdhc3`) `ZERO-FLASH` Alignment (`PA-05` / `P0-02`) `[RESOLVED HF-02]`

`imx6q-toraiz-sp16.dts` keeps internal `8 GB` eMMC (`&usdhc3`, `mmc0` alias; Toshiba `IC3800 THGBMHG6C1LBAWL`, `8`-bit, `non-removable`) at `status = "okay"` for internal user sample/project storage; the ineffective `read-only;` property (ignored by `linux-6.12.120` `mmc_of_parse()`) is removed, and `&gpmi` stays `status = "disabled"` with `# CONFIG_MTD is not set` (ZERO-FLASH firmware protection). `/dev/mmcblk0` remains block-layer RW for sample/project data only; firmware partitions are never mounted or written.

### 3.3 SPI, DIN MIDI & USB Host Gaps (`PA-10`, `PA-18`) `[ADJUDICATED-GAP]`

| Bus / Controller | Current DTS (`imx6q-toraiz-sp16.dts`) | Missing Silicon Binding (`QRT1001` / `HF-02`) |
| :--- | :--- | :--- |
| **`&ecspi1` (`L103-115`)** | `subucom@1` (`M2` `IC8008` `spidev`, `4 MHz`, `GPIO4_IO10`), `@0` (`M1` updater) omitted for `ZERO-FLASH`; pinctrl now binds `GPIO5_IO30`/`GPIO5_IO31` (`XREADY1`/`XREADY2`, `H-05` safe inputs) `[RESOLVED Wave 8]` | Userspace must implement `3 ms` timer + `128 B` protocol + `Trap C` |
| **`&ecspi3` (`L117-130`)** | `strip@0` (`AD7147` touch strip, `SPI_MODE_3`, `6 MHz`, `GPIO4_IO24`); pinctrl now documents `GPIO4_IO25` (`cdc_pcon`, Q8043 `V+3R3D`) and `GPIO4_IO28` (`cdc_int`, active-LOW IRQ) `[RESOLVED Wave 8]` | Regulator/hog or IRQ binding still pending userspace |
| **`&ecspi5` (`L132-144`)** | `dac@0` (`DAC7811` analog filter cutoff, `4 MHz`, `GPIO1_IO17`) | Requires `0x1000 \| code` framing via `spidev` (`[4..3276]`) matching `sp16_rt_guard.c#sp16_dac7811_encode_word` |
| **`&uart2` (`L389-393`)** | Plain TTY `/dev/ttymxc1` (`R3`/`R5` `GPIO_7`/`GPIO_8` `QRT-ERR-01`); now binds `serdev` `serial-midi` at `31250` baud and `&gpio1` `midi-pass-hog` (`GPIO1_IO05` `MIDI_PASS`, output-low) `[RESOLVED Wave 8]` | `MIDI_PASS` THRU gate control in userspace |
| **`&usbh1` (`L712-719`)** | `dr_mode = "host"`; `pinctrl_usbh1` binds `GPIO4_IO14` (`USBPWR_OC`, `IC502 TPS2557DRB`), while `disable-over-current;` prevents spurious EHCI OC trips (`KEY_COL4` cannot mux to `USB_H1_OC`) (`5d18e50`) `[OBSERVED-HW-LIVE]` | `IC502` `5V/500mA` fault monitoring via `GPIO4_IO14` in userspace |
| **`&usbotg` (0x02184000) front USB-A stick** | `dr_mode = "host"`, `disable-over-current`; powered via `IC502 TPS2557DRB` (`USBPWR_EN` ball V5 `KEY_ROW4`/GPIO4_IO15, `USBPWR_OC` ball T6 `KEY_COL4`/GPIO4_IO14 pin 110) (PR #13) | Front USB-A stick port; zero conflict with rear USB-B |
| **Rear USB-B (Epson IC4100 S2R72V27)** | External Epson USB device chip on the 16-bit EIM bus (stock driver `s1r72v27`, IRQ 381, `EIM_xINT` R22, `EIM_xDREQ` R21, `USBB_xRST` N19) (PR #13) | Requires dedicated clean-room S2R72V27 EIM driver; **NOT** ConfigFS on i.MX OTG |

---

## 4. `sp16-hal` (`Layer 2`) Linux `3.0.101` -> `6.12` Migration Contract (`NEW-1`)

`projects/sp16-hal/hal-contract.json` (`144` C11 functions, `10` C++20 wrappers, `17` ioctls, `27` devices) enforces strict hardware safety checks written against stock `3.0.101` kernel drivers. Integrating `newkernel` requires a dedicated `linux612` backend behind `sp16_io_ops_t`:

1. **Backlight (`INV-MS-BL`):** Rename `backlight: backlight` (`dts:57`) to `pwm_backlight: pwm-backlight` and bind it to `panel-lvds` under `&ldb/lvds-channel@0` (`HF-02`), eliminating `/sys/class/backlight/backlight/` so `sp16_backlight.c` never trips its `-16` kernel-Oops guard.
2. **GPIO (`H-05`):** Replace `/dev/gpiodrv` (`O_WRONLY` + RAM shadow) with `GPIO_CDEV` (`/dev/gpiochip*` / `libgpiod` v2), keeping pin `133` (`GPIO5_IO05` `SEL_xDSF_THRU = 0`, `ERR-11`) locked in DTS and `sp16-hal` shadows.
3. **SPI (`CDC-SPI-32`, `Trap A/B/C`, `DAC7811`):** Replace stock kernel-timer chardevs (`/dev/subucom_spi0.1`, `/dev/cdc_spi2.0` ioctls `0x40017001..0x40107000`) with userspace `SCHED_FIFO` `3 ms` timer + `spidev`, preserving `0..74` LED clamping (`SPI-LED-CLAMP`) and `TX[102]=1`/`TX[103]=1`/`>= 12 ms` `Trap C`. Unify `DAC7811` SPI word encoding: stock `3.0.101` `/dev/dac_spi4.0` expects `code & 0x0FFF` (`dac_spi.c` injects `CONTROL_DAC7811 << 4`), whereas `6.12` `spidev` requires `0x1000 | code` (`sp16_rt_guard.c#sp16_dac7811_encode_word`).
4. **Display / GPU (`ERR-12`):** Bridge `sp16_fb_paddr=` via `simple-framebuffer` into `imx-drm` + `DRM_ETNAVIV` KMS/GBM (zero `galcore.ko` / `libGAL-fb.so`), preserving `mlockall(MCL_CURRENT)`-only discipline (`ERR-12`).
