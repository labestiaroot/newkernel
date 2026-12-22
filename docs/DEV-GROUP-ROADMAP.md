---
id: newkernel-dev-group-roadmap
title: "SP-16 Mainline 6.12 (newkernel) - Dev Group Roadmap & Workstream Claims"
type: roadmap
version: "1.3.0"
status: active
date: "2026-12-17"
repository: "labestiaroot/newkernel"
audience:
  - Tristantinus (Ember16 / sp16-app)
  - hdslave (DriftOS)
  - labestiaroot (SP16:LIVE + newkernel)
  - community-contributors
clean_room_policy: "INV-FW-03"
---

# SP-16 Mainline 6.12 (`newkernel`) - Dev Group Roadmap & Workstream Claims

> **Purpose:** Shareable, no-ambiguity engineering roadmap for the SP-16 developer group (Tristantinus, hdslave, and contributors) so we collaborate fast without duplicating effort. Stock-kernel apps (Ember16, current SP16:LIVE, current DriftOS) keep running directly under Stock Linux `3.0.101` from the boot menu as today; 6.12 apps gain a clean Mainline Linux `6.12` path through `sp16boot` + `kexec_ram.ko` and a Mainline-6.12-only shared userspace layer.
>
> **Current baseline:** `main` includes PR #11 (`181317d`) + PR #13 (`3e53c7c`, `10/10` CI green): **Stage 5B SDMA unblock merged** (`CONFIG_IMX_SDMA=y`, `sdma-imx6q.bin` v3.6 build-time fetched, static `/dev/console` (5:1), shared `ADDA_xRST`, `CONFIG_IMX_THERMAL=y`), USB-A front stick mapped to `&usbotg` host, rear USB-B mapped to Epson S2R72V27 EIM, Stage 5C audio-clock/SSI-slave/card-prereq truth reconciled. Forensic certification now **`109/109` host tests**. This PR migrates PR automation to GitHub Native Auto-Merge (active Repository Rulesets + protected environments, no custom automerge workflow) and keeps the anchored `is_forbidden_device_path()` globs.
>
> **Live proof (`[OBSERVED-HW-LIVE]`, physical SP-16, PR #11 production build):** `Linux 6.12.120-sp16 #22 SMP PREEMPT armv7l` booted cleanly on a real TORAIZ SP-16 via **RAM-only** `kexec_ram.ko` from `bootmenu` (ZERO-FLASH, no internal storage writes). Cmdline: `sp16_ip=${SP16_IP}/24 nohz_full=3 rcu_nocbs=3 fec.macaddr=<SCRUBBED_MAC> sp16_fb_paddr=0x18000000`.

---

## 1. What Is Already Done & Proven `[OBSERVED-HW-LIVE]` (Do Not Duplicate)

These items are verified on physical SP-16 hardware (or host/QEMU where noted). Please do not re-open them unless you have a regression with logs/evidence.

| Area | Proven status | Evidence (scrubbed) |
| :--- | :--- | :--- |
| **RAM-only kexec boot (ZERO-FLASH)** | DONE | Stock `3.0.101` + `bootmenu 1.3.0` -> `kexec_ram.ko` + 1:1 MMU-off trampoline -> Linux `6.12.120-sp16` on physical SP-16; no `/dev/mtd*`/`/dev/ubi*`/`/dev/mmcblk0*` writes; only `rootfs/devtmpfs/tmpfs/proc/sys/pstore` mounted. |
| **4-core SMP + RT isolation** | DONE | `/sys/devices/system/cpu/online = 0-3`; `/proc/interrupts` `Err: 0`; 60 s soak `twd` ticks `CPU0=5235, CPU1=602, CPU2=368, CPU3=13` (`nohz_full=3 rcu_nocbs=3`). |
| **WDOG1 (no 30/60 s reset)** | DONE | `uptime 73.15 s` (passed 30 s and 60 s WDOG1 windows, zero reset) via `0002-watchdog-imx2-wdt-ping-when-running.patch` + `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`. |
| **Network + SSH** | DONE | `SMSC LAN8710/LAN8720` (irq=POLL), FEC `eth0` link up `100Mbps/Full` (flow control off, 324 IRQs in soak), MAC preserved via `fec.macaddr=<SCRUBBED_MAC>`, `CPU_IDLE=n` removed FEC freeze; Dropbear SSH live/responsive in `4.47 s` at `${SP16_IP}`. |
| **Display (clean, no debug hooks)** | DONE | `imx-ipuv3` (IPU1+IPU2) probed, `imx-drm` bound `imx-ipuv3-crtc.{2,3,6,7}` + `ldb`, `card0-LVDS-1` connected `800x480` (303 IPU IRQs), `fb0` `imx-drmdrmfb` (`100x30` console), `pwm-backlight` brightness `5/5` (non-linear table), bring-up `2.07 s`. |
| **PFUZE100 PMIC (LDO-bypass)** | DONE | I2C1 `0x08` (Full 2, Metal 1, FAB 0, FIN 0). `SW1AB/SW1C/vddarm/vddsoc=1.25V`, `vddpu` disabled at `1.25V`, `SW2=3.3V`, `SW3A/B=1.5V`, `SW4=3.15V`, `SWBST=5.0V`, `VSNVS=3.0V`, `VREFDDR=0.75V`, `VGEN1/2=1.5V`, `VGEN3=2.5V`, `VGEN4=1.8V`, `VGEN5=3.0V`, `VGEN6=3.3V`. |
| **Storage (ZERO-FLASH intact)** | DONE | eMMC `mmcblk0` (`008G30`, `7.28 GiB`, `p1`, `boot0 8MiB`, `boot1 8MiB`, `rpmb 4MiB`) enumerated read-only/unmounted. |
| **Core peripherals present** | DONE | CAAM Era 4 (`RNG4 SH0/SH1`, 2 job rings, `prng-caam`), SNVS RTC `rtc0`, `ramoops` `0x100000@0x4ff00000` (`ecc: 0`), USBH1 EHCI (`usb1`), `SerialMIDI0` (`/dev/snd/midiC0D0`), I2C0 codecs present (`0x10 AK4458VN`, `0x12 AK4452 #1`, `0x13 AK4452 #2`). |
| **Host/QEMU/CI certification** | DONE | `109/109` host tests pass (`sh tests/run-all.sh`), QEMU 4-core SMP smoke `2.09 s`, PR #11 + PR #13 `10/10` CI checks green, CD Auto-Merge workflow added. |

---

## 2. Pillar 1 - Mainline 6.12-Only Shared Userspace Layer + sp16boot Multi-App Boot Architecture

**We are explicitly NOT pursuing dual-kernel (Stock `3.0.101` + Mainline `6.12`) compatibility inside `sp16-hal`.** Stock-kernel apps (Ember16, the current SP16:LIVE, and the current DriftOS) already boot and run directly under Stock Linux `3.0.101` from the boot menu exactly as they do today. Only 6.12 apps are launched into a pure Mainline Linux `6.12` environment through `kexec_ram.ko`. Therefore the shared layer is a **Mainline 6.12-only** userspace library: it targets Mainline Linux `6.12` APIs exclusively and contains **zero** legacy Pioneer ioctl emulation.

This pillar defines (A) that shared Mainline-6.12-only userspace layer that lets **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app** consume SP-16 hardware on Mainline `6.12` without duplicating hardware code, and (B) the `sp16boot` Zero-Flash multi-app boot chain that selects between stock-kernel apps and 6.12 apps.

### 2.1 Authoritative `sp16-hal` Architecture (Pure `-std=c11` Static Library)

| Property | Canonical contract |
| :--- | :--- |
| **Core library** | Pure `-std=c11` static library **`libsp16_hal.a`** |
| **API surface** | **`12`** hardware subsystems, **`144`** C11 functions, **`17`** ioctls, **`27`** device contracts |
| **Concurrency / ownership** | `flock` multi-process ownership locks (safe shared access across cooperating processes) |
| **Transport model** | Injectable **`sp16_io_ops_t`** transport (test/mocking seam; production backend is Mainline `6.12` only) |
| **RT behavior** | **Zero RT heap allocations** in the hot path |
| **Optional C++ layer** | **`10`** header-only C++20 RAII wrappers (`sp16::hal::*`) for C++ consumers |
| **Dependency rule** | **Zero upstream dependencies** on any single app (`sp16-hal` is the shared layer, not an app fork) |
| **Kernel target** | **Mainline Linux `6.12` ONLY** (no Stock `3.0.101` backend, no dual-kernel compatibility) |

### 2.2 Why Pure C11 Matters for All 3 Codebases

| App (canonical name) | Codebase reality | How it consumes `sp16-hal` on Mainline `6.12` |
| :--- | :--- | :--- |
| **SP16:LIVE** (`labestiaroot/livesp16`) | C++20 standalone multi-rack performance OS, DSP & CLAP host (`0% JUCE`) | Links `libsp16_hal.a` directly and uses optional `sp16::hal::*` C++20 RAII wrappers where ergonomic |
| **DriftOS** (`hdslave/DriftOS`) | Modular C++ open-source sampler & groovebox with `src/hal/` + `src/platform/` (plus `hdslave/sp16plugins` CLAP standard & `hdslave/DriftNet`) | Backs its `src/hal/` / `src/platform/` layer with `libsp16_hal.a` or the `sp16::hal::*` C++20 wrappers |
| **Ember16 / sp16-app** (`Tristantinus/sp16-app`) | Ultra-lean pure-C application (`src/audio.c`, `panel.c`, `touchcal.c`, `gpufb.c`, `gles.c`, `midi_in.c`, `midi_out.c`, `threads.c`) | Links `libsp16_hal.a` directly with **zero C++ runtime overhead** and keeps a pure-C build |

**Result:** one hardware contract, one safety policy, three apps, one kernel target (Mainline Linux `6.12`).

### 2.3 The 12 Subsystem Headers (Canonical Contract Surface)

| Header | Subsystem responsibility |
| :--- | :--- |
| `sp16_hal_rt.h` | RT thread policy, affinity helpers, scheduler/clock primitives, and RT-safe guardrails |
| `sp16_hal_power.h` | Power/standby handoff primitives and safe shutdown sequencing contracts |
| `sp16_hal_gpio.h` | GPIO access policy, pin-safety enforcement, and forbidden-pin protection |
| `sp16_hal_panel.h` | Front-panel M1/M2 SPI frame protocol, LEDs/buttons/encoders/power-key handling |
| `sp16_hal_touch.h` | DSX1128 resistive touch decode, debounce, calibration, and coordinate mapping |
| `sp16_hal_display.h` | Framebuffer/display/backlight control and safe present/blank contracts |
| `sp16_hal_audio.h` | ALSA/PCM device mapping, buffer/period contracts, and teardown ordering |
| `sp16_hal_dsf.h` | Prophet-6 DSF path control (DAC7811, relays, gain/phase/calibration contract) |
| `sp16_hal_midi.h` | DIN MIDI and MIDI device access contract (no unsafe ioctl collisions) |
| `sp16_hal_network.h` | Network device/control contract for bring-up and runtime services |
| `sp16_hal_storage.h` | Storage identity/mount policy helpers with ZERO-FLASH enforcement |
| `sp16_hal_board.h` | Board identity, revision/capability probes, and platform constants |

### 2.4 Mainline 6.12-Only Backend (Zero Legacy Pioneer ioctl Emulation)

The application-facing API stays stable. The single backend targets Mainline Linux `6.12` APIs directly; there is no Stock `3.0.101` backend and no `sp16_io_ops_t` backend swap to a legacy path.

| `sp16-hal` surface | Mainline `6.12` API / device | Notes |
| :--- | :--- | :--- |
| Audio (AK4458 / AK4452) | Standard ALSA open-by-ID: `hw:ak4458audio,0`, `hw:ak4452audio,0`, `hw:ak4452audio,1` | Triple-SSI via `fsl-ssi` + `imx-sdma` + codec drivers; `RED-09` slave-first teardown |
| Front panel (M1/M2 uCOM + DSX1128 touch) | `/dev/spidev0.1` | ECSPI1 CS1, 120-byte cyclic protocol; touch `RX[0x2C..0x2F]` |
| Capacitive touchstrip (AD7147) | `/dev/spidev2.0` | ECSPI3 CS0; `BPW=32`, 4-byte RX @ `3 ms`; never `CDC_IOC_WR_RESET` |
| Prophet-6 analog filter (DAC7811) | `/dev/spidev4.0` | ECSPI5 CS0; DAC7811 `[4..3276]` clamp, `50 ms` slew |
| GPIO / pins | `libgpiod` on `/dev/gpiochip*` | Pin-safety policy; forbidden pins `{5, 93, 126, 133, 134, 159}` never read; pin `93` cuts power |
| Backlight | `/sys/class/backlight/pwm-backlight` | Calibrated steps `{0x13, 0x2c, 0x5b, 0x9e, 0xf8}`; never `/sys/class/backlight/backlight*` |
| Display / GPU | `imx-drm` + Mesa `etnaviv` EGL/GLES2 on `card0-LVDS-1` (`800x480`) | Replaces proprietary `galcore`/`libEGL-fb`; `FBIOPAN_DISPLAY(0,0)` on exit |
| DIN MIDI | ALSA RawMIDI (UART2) | Eliminates `0x40047000` ioctl collision with backlight |
| Network | Standard `eth0` (`fec` + LAN8720A-CP, 100Base-TX) | IPv4; `${SP16_IP}` placeholder only |
| Power / standby | `sp16-hal` power handoff primitives | `rc=76` bootmenu contract or standalone Trap C shutdown |

**Portability contract:** app code targets `sp16-hal` only; the single Mainline `6.12` backend is selected at build time. No legacy Pioneer chardev/ioctl emulation is exposed to apps.

### 2.5 How SP16:LIVE, DriftOS, and Ember16 / sp16-app Consume the Clean 6.12-Only Layer

All three apps link the same `libsp16_hal.a` (and optionally the `sp16::hal::*` C++20 wrappers) and call only the 12-header C11 contract. Hardware-specific knowledge (device paths, ioctl numbers, pin maps, teardown order, safety invariants) lives **once** inside the `sp16-hal` Mainline `6.12` backend. An app never opens `/dev/spidev*`, `/dev/gpiochip*`, or ALSA devices directly, and never re-implements `RED-09`, `H-05`, `ERR-11`, `CDC-SPI-32`, `INV-MS-BL`, or `Trap C`. Adding a new 6.12 capability means extending `sp16-hal` once; all three apps inherit it on their next link. Ember16 keeps a pure-C build (zero C++ runtime), SP16:LIVE and DriftOS use the C++20 wrappers ergonomically, but all three share identical hardware semantics.

### 2.6 Explicit Collaboration Callout (Tristantinus / hdslave / labestiaroot)

**Invitation:** Tristantinus (**Ember16 / sp16-app**, `Tristantinus/sp16-app`) and hdslave (**DriftOS**, `hdslave/DriftOS`) are invited to review and co-shape the 12-header `sp16-hal` C11 contract with the **SP16:LIVE** (`labestiaroot/livesp16`) and `newkernel` maintainers.

- **Goal:** one shared hardware layer for all three apps on Mainline Linux `6.12`, with stock-kernel apps continuing to run from the boot menu as today.
- **Review focus:** header names/ABI stability, struct/enum packing, error codes, ownership/locking rules, RT constraints, and backend-neutral device semantics.
- **Safety focus:** confirm the contract makes the critical invariants unbreakable by construction (`H-05`, `ERR-11`, `CDC-SPI-32`, `INV-MS-BL`, `INV-MS-WDG`, `RED-09`, `ZERO-FLASH`).
- **Suggested first review pass:** `sp16_hal_audio.h`, `sp16_hal_panel.h`, `sp16_hal_touch.h`, `sp16_hal_dsf.h`, `sp16_hal_gpio.h`, and `sp16_hal_power.h` (highest hardware-risk surfaces).

### 2.7 sp16boot Zero-Flash Multi-App Boot Chain (Agreed with the Team)

`sp16boot` is the Zero-Flash multi-app launcher. It runs from `/mnt/emmc/sp16boot` (or a USB stick) and lets the user pick which app to run, without ever writing to NAND or internal storage.

**Boot chain:**

1. Power on -> Stock U-Boot -> Stock Linux `3.0.101` kernel from NAND (untouched).
2. Stock `apl_start` hook (or USB `autoexec.bin`) -> `sp16boot` menu from `/mnt/emmc/sp16boot` (or USB stick).
3. Menu lists apps: **EMBER16**, **SP16:LIVE**, **DriftOS**, plus **Stock**.
4. Stock-kernel apps (kernel = stock) launch immediately, exactly as Ember16 does today.
5. 6.12 apps (kernel = `6.12`) -> menu stops the running app, runs `sync`, remounts eMMC + USB read-only, offlines secondary CPUs and brings `eth0` down, runs `insmod kexec_ram.ko image_path=... cmdline='... sp16_app=<id>' wdt_timeout_sec=60`; then the Mainline `6.12` `/init` mounts app storage and starts the app from its folder.

**App-per-folder manifest model (`app.ini`, key=value):**

```ini
name = DriftOS
kernel = 6.12
start = bin/driftos
image = kernel/zImage-sp16-dtb
```

(`kernel = stock` apps omit `image`.) Updating an app or its kernel is a plain file copy: no NAND flash, no UPD, no cross-app folder collisions.

**Fallback and safety:** a power cycle returns to Stock + menu. A fail counter tracks bad starts; after 3 bad starts the unit boots plain Stock via `bootfail`.

**Why NAND/U-Boot direct boot is parked for later:** zero flash writes for users, Stock software reboot (`reboot -f`) hangs in Stock `3.0.101`, and a watchdog reset clears the SNVS register (while a WDOG reset works cleanly as a restart). Hence `sp16boot` + `kexec_ram.ko` from the Stock kernel is the chosen path.

### 2.8 Integration Contract Checklist (Align Before Implementing 6.12 `/init` App Dispatch)

Three contracts to agree across **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app** before implementing Mainline `6.12` `/init` app dispatch:

1. **Contract 1 - Manifest filename and cmdline keys:** exact manifest filename `app.ini`; cmdline keys `sp16_app=<id>`; storage origin resolution USB-first, then `/mnt/emmc/sp16boot/apps/<id>`, or explicit `sp16_root=emmc|usb`.
2. **Contract 2 - Shared pre-kexec handoff parity:** `bootmenu` `runner.sh` and `bootmenu-app/launch-kernel.sh` must agree on `sync`, `MS_REMOUNT | MS_RDONLY` on FAT32 eMMC + USB, offline CPUs 1..3, `eth0` down, audio mute, and Trap C safety.
3. **Contract 3 - 6.12 watchdog handoff:** `wdt_timeout_sec=60` -> the Mainline `6.12` `/init` starts the `imx2_wdt` keeper before launching the target app, so the unit does not reset at 60 s.

---

## 3. Pillar 2 - Complete Mainline 6.12 Driver Matrix (Out-of-the-Box In-Tree vs. Wiring/SDMA vs. Clean-Room From-Scratch Drivers)

This is the shared map for 100% machine control on Mainline `6.12 LTS`: what already works, what only needs wiring/firmware/config, and what must be built as clean-room SP-16-specific drivers.

### 3.1 Tier 1 - In-Tree Out-of-the-Box Drivers ALREADY PROVEN `[OBSERVED-HW-LIVE]` on `6.12.120-sp16` (Zero Custom Driver Needed)

| Subsystem | Mainline 6.12 driver / component | Live proof (scrubbed) | Custom driver needed |
| :--- | :--- | :--- | :--- |
| **CPU / SMP / RT isolation / crash store** | ARMv7 Cortex-A9 SMP (`0-3`), `nohz_full=3 rcu_nocbs=3`, `ramoops`/`pstore` at `0x4ff00000` | 4 cores online; 60 s soak `twd` ticks `CPU0=5235, CPU1=602, CPU2=368, CPU3=13`; `ramoops` `0x100000@0x4ff00000` (`ecc: 0`) | No |
| **PMIC** | `pfuze100-regulator` (I2C1 `0x08`) | PFUZE100 `1.25V` LDO-bypass rails live (SW1AB/SW1C/vddarm/vddsoc stable) | No |
| **Watchdog** | `imx2_wdt` + minimal 33-line `0002-watchdog-imx2-wdt-ping-when-running.patch` (already merged on `main`) | `73.15 s+` zero-reset soak proven (passed 30 s and 60 s WDOG1 windows) | No (patch already merged) |
| **Display & backlight** | `imx-ipuv3` + `imx-drm` + `panel-simple` (CWX4352 `800x480` LVDS) + `ldb` + `pwm-backlight` | `card0-LVDS-1` connected `800x480`, `fb0` `imx-drmdrmfb`, `pwm-backlight` brightness `5/5` non-linear steps live, bring-up `2.07 s` | No |
| **Ethernet** | `fec` + SMSC PHY (`LAN8720A-CP`) | Link up `100Mbps/Full`, `irq=POLL`, Dropbear SSH live in `4.47 s` at `${SP16_IP}` | No |
| **Crypto / RNG / RTC** | `caam` Era 4 (RNG4 SH0/SH1, 2 job rings) + `snvs_rtc` | `rtc0` present; CAAM RNG/job rings live | No |
| **Storage & USB-A host (front stick)** | `sdhci-esdhc-imx` (eMMC `mmcblk0`, ZERO-FLASH) + `&usbotg` (0x02184000, `dr_mode = host`, `disable-over-current`) powered via `IC502 TPS2557DRB` (`USBPWR_EN` GPIO4_IO15, `USBPWR_OC` GPIO4_IO14 pin 110) | `mmcblk0` `7.28 GiB` enumerated read-only/unmounted; front USB-A stick on `&usbotg` host (zero conflict with rear USB-B) | No |
| **I2C bus masters** | `i2c-imx` (I2C0/I2C1) | I2C0 detects AK4458VN `0x10`, AK4452 #1 `0x12`, AK4452 #2 `0x13`; I2C1 detects PFUZE100 `0x08` | No |
| **GPU kernel driver** | `etnaviv` in-tree for Vivante GC2000/GC320/GC355 (replaces proprietary `galcore` kernel side) | In-tree driver available for `imx-drm`/Vivante path (userspace bring-up is Track A) | No (kernel-side) |

### 3.2 Tier 2 - In-Tree Drivers Exist, Need Config / Firmware / DTS Wiring (Stage 5B - Actively Claimed by Us Next)

| Subsystem | In-tree driver(s) | What is missing now | Planned Stage 5B action / outcome |
| :--- | :--- | :--- | :--- |
| **DMA engine (SDMA unblock)** | `imx-sdma` | **MERGED (PR #13):** `CONFIG_DMADEVICES=y` + `CONFIG_IMX_SDMA=y` + build-time SHA-256 verified fetch of `sdma-imx6q.bin` (v3.6, zero blobs in git, `CONFIG_EXTRA_FIRMWARE`); static `/dev/console` (5:1) in initramfs | Live silicon HIL verification of ALSA/SPI/cyclictest still pending |
| **SPI bus masters** | `spi-imx` (ECSPI1, ECSPI2/ECSPI3, ECSPI5) + `spidev` | Deferred probes resolved by SDMA landing; userspace protocol still pending | Validate `/dev/spidev*` for M1/M2 uCOM, AD7147, DAC7811 on live silicon |
| **Audio DAIs & codecs** | `fsl-ssi-dai` (SSI1/SSI2/SSI3), `snd-soc-ak4458`, AK4452 codec support (patch on `main`), `snd-soc-ak5386` | SSI1..3 deferred probes resolved by SDMA landing; Triple-SSI card wiring still pending | Probe ALSA Triple-SSI cards and run `sp16-dsf-probe` (`ERR-11` pin 133=0, `RED-09` teardown); **SSI3/AUD6 is strictly SLAVE to SSI2/AUD5** |
| **GPIO controller** | `gpio-mxc` exposing `/dev/gpiochip*` (`libgpiod`) | Needs safe userspace policy/wiring for SP-16 pin constraints | Use as mainline control path behind the `sp16-hal` Mainline `6.12` backend with forbidden-pin/power-pin protection |
| **Thermal sensor** | `imx_thermal` (`anatop:tempmon`) | **MERGED (PR #13):** `# CONFIG_CPU_FREQ is not set` + `CONFIG_IMX_THERMAL=y` for tempmon (passive policy, fixed 996 MHz / 1.25 V LDO-bypass) | Define passive thermal policy compatible with fixed-voltage/LDO-bypass mode (no unsafe OPP scaling) |

**Stage 5B live root cause (`[OBSERVED-HW-LIVE]`, `dmesg` `t=12.66s..12.72s`):** `fsl-ssi-dai` deferred on all 3 SSIs (`SSI1 0x02028000`, `SSI2 0x0202c000`, `SSI3 0x02030000`) with `Failed to init PCM DMA`; `spi_imx` deferred on all 3 ECSPIs (`ECSPI1 0x02008000`, `ECSPI2 0x02010000`, `ECSPI3 0x02018000`) with `can't get the TX DMA channel!`.

### 3.3 Tier 3 - Clean-Room Drivers & Protocol Layers To Build From Scratch (Stage 5C - Full 100% Machine Control on 6.12)

Each item below is implemented clean-room and exposed behind the `sp16-hal` Mainline `6.12` backend so **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app** gain the same capability.

| # | Driver / protocol layer | Stock 3.0.101 interface (reference) | Mainline 6.12 clean-room implementation path | Mandatory hardware safety invariants |
| :---: | :--- | :--- | :--- | :--- |
| 1 | **Triple-SSI ASoC Machine Driver** (`snd-soc-sp16` or DT `audio-graph` card) | Stock ALSA `hw:ak4458audio,0` and `hw:ak4452audio,{0,1}` | Glue SSI1 (AK4458VN 16ch `S16_LE` `TDM256` even slots `12/14, 8/10, 4/6, 0/2` @ `44.1 kHz`), SSI2 (AK4452 #1 + AK5386VT clock master raw `S24_LE`), SSI3 (AK4452 #2 slave / Prophet-6 DSF send-return) via `fsl-ssi` + `imx-sdma` + codec drivers | Slave-first teardown (`RED-09`: `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`), forbid `snd_pcm_link()`, keep `GPIO5_IO05` pin `133 = 0` (`ERR-11`) |
| 2 | **Front Panel M1/M2 MCU Driver** (ECSPI1 CS1) | `/dev/subucom_spi0.1` proprietary 120-byte cyclic protocol | Clean-room userspace `spidev` protocol behind `sp16-hal` first (fast safe iteration), optional kernel `input/led/chardev` later; covers 16 velocity pads, RGB LEDs, buttons/encoders, DSX1128 touch, power key, standby ACK | RGB LEDs clamp `TX[1..96]` to `0..74` (`0x4A`) and `TX[110]` to `1..4`; `TX[119]=0xAA` sync; touch `RX[0x2C..0x2F]` 4-sample `12 ms` debounce, `jumpMax=48`, affine calibration; power button `RX[5] bit 4` active-LOW (`>= 50 ms` debounce); standby ACK `TX[103]=1` held `>= 12 ms` (`Trap C`); **never touch CS0** (`ZERO-FLASH`) |
| 3 | **Capacitive Touchstrip AD7147 Driver** (ECSPI3 CS0) | `/dev/cdc_spi2.0` | Clean-room `spidev` or `IIO/input` driver with `BPW=32`, 4-byte RX @ `3 ms` interval | **Never send** `CDC_IOC_WR_RESET` `0x40017006UL` (`CDC-SPI-32`, 2000 ms blocking kernel stall) |
| 4 | **Prophet-6 Analog Filter (DSF) DAC7811 + Relay Driver** (ECSPI5 CS0 + GPIOs) | `/dev/dac_spi4.0` + `/dev/gpiodrv` | Clean-room `spidev` + `libgpiod` driver for 12-bit DAC7811 (`[4..3276]` clamp, calibration LUT, `50 ms` slew), analog bypass/drive relays, 180-degree return phase inversion and gain calibration (`sendGain=0.5f`, `returnGain=2.1672f`) | Keep `GPIO5_IO05` pin `133 = 0` unless factory-test explicitly unlocked (`ERR-11`); enforce `DAC7811-CLAMP`; no raw `gpiodrv` reads (`H-05`) |
| 5 | **DIN MIDI (UART2) & USB-B Device (Epson S2R72V27)** | `/dev/din_midi` + `/proc/midi_through` + legacy USB gadget | Clean-room mainline UART2 ALSA RawMIDI bridge + dedicated clean-room Epson `S2R72V27` USB device driver on the 16-bit EIM bus (stock driver `s1r72v27`, IRQ 381, `EIM_xINT` R22, `EIM_xDREQ` R21, `USBB_xRST` N19); **NOT** ConfigFS on i.MX OTG (`&usbotg` host has zero conflict with USB-B) | Eliminate stock `0x40047000` ioctl collision with backlight and `ttymxc1` contention (`DIN-MIDI-ORDER`); internal eMMC remains ZERO-FLASH |
| 6 | **Safe Power, Standby & GPIO Policy Layer** | Lethal `/dev/gpiodrv` + stock shutdown path | Clean-room `libgpiod` safety policy + `sp16-hal` power/bootmenu handoff (`rc=76`) and standalone `Trap C` shutdown sequence | Protect power-off pin `93` (`GPIO3_IO29`) and forbidden read pins `{5, 93, 126, 133, 134, 159}` (`H-05`); never open `/dev/watchdog` (`INV-MS-WDG`); clean handoff: mute, drain ALSA, pan `fb0(0,0)`, `fsync()` receipt, then exit `rc=76` or hold `Trap C` timing |
| 7 | **Open-Source GPU Userspace Layer** | Proprietary `galcore` / `libEGL-fb` | Mesa `etnaviv` + DRM/KMS/GBM/EGL on `imx-drm` (`card0-LVDS-1` `800x480`) | Lifts legacy `armel softfp <= GLIBC_2.13` lock-in and avoids `ERR-12` `mlockall(MCL_FUTURE)` `galcore` deadlock; preserve safe display handoff/blanking rules |

---

## 4. Phased Execution Plan (Clear Ownership, No Overlap)

### 4.1 Stage 5B (MERGED on main, PR #13 `3e53c7c`) - SDMA / USB-A / tempmon / console unblock

**Status: MERGED on `main` (`3e53c7c`, `10/10` CI green).** Live silicon HIL verification still outstanding. Tristantinus is taking or collaborating on `sound-sp16` / Triple-SSI next (Stage 5C).

Landed in PR #13:
- `CONFIG_DMADEVICES=y` + `CONFIG_IMX_SDMA=y`; build-time SHA-256 verified fetch of `sdma-imx6q.bin` (v3.6, zero blobs in git, `CONFIG_EXTRA_FIRMWARE`).
- Static `/dev/console` (5:1) in initramfs.
- Shared `ADDA_xRST`: GPIO4_IO30 (ball T25, pin 126), confirmed active-LOW HIGH=released by QRT1001 for all 5 converters (IC5400 AK4458VN, IC6600/IC6000 AK4452, IC5203/IC6001 AK5386VT), hogged output-high on `&gpio4`.
- `# CONFIG_CPU_FREQ is not set` + `CONFIG_IMX_THERMAL=y` for tempmon (passive policy, fixed 996 MHz / 1.25 V LDO-bypass).
- USB-A front stick port mapped to `&usbotg` (0x02184000, host, disable-over-current) powered via IC502 TPS2557DRB.
- Rear USB-B mapped to Epson S2R72V27 EIM (dedicated clean-room driver, not ConfigFS on i.MX OTG).

| Step | Exact action | Expected result / acceptance |
| :--- | :--- | :--- |
| **5B.1** | `CONFIG_IMX_SDMA=y` + `CONFIG_DMADEVICES=y` in `kernel/configs/sp16.config` | **DONE (PR #13)** |
| **5B.2** | Bundle `sdma-imx6q.bin` (v3.6) via build-time SHA-256 verified fetch (`CONFIG_EXTRA_FIRMWARE`) | **DONE (PR #13)** |
| **5B.3** | Boot physical SP-16 with Stage 5B image (RAM-only kexec, ZERO-FLASH) | `imx-sdma` probes; SSI1..3 and ECSPI1..3 deferred-probe errors gone |
| **5B.4** | Validate raw mainline consumers on live silicon | ALSA Triple-SSI cards (`AK4458VN`, `AK4452` #1/#2) probe and play/capture; `/dev/spidev*` present for M1/M2 uCOM, AD7147, DAC7811 |
| **5B.5** | Run hardware-safety runtime checks | Prophet-6 `sp16-dsf-probe` passes (`ERR-11` pin 133=0, `RED-09` slave-first teardown); RT Core-3 `cyclictest` latency measured on silicon (`nohz_full=3 rcu_nocbs=3`) |

**Files/directories claimed for Stage 5B (avoid collisions):**

- `kernel/configs/sp16.config` (enable `CONFIG_IMX_SDMA` / firmware loading options as needed)
- `kernel/dts/imx6q-toraiz-sp16.dts` (only if SDMA/audio/SPI DT wiring needs adjustment)
- `initramfs/` (bundle `sdma-imx6q.bin` + ensure firmware path is available at boot)
- `kernel/build.sh` (stage firmware into initramfs/build inputs)
- `tests/` (matching forensic tests for config/firmware staging/contract; no source-string-only tests)

**If you want to work on Stage 5B, please ping in the group first** so we do not duplicate patches.

### 4.2 Stage 5C (From-Scratch Drivers + `sp16-hal` Mainline 6.12 Backend) - Full Mainline 6.12 Parity

After Stage 5B unblocks SDMA/SPI/SSI on real silicon, implement the 7 clean-room drivers/protocol layers from Tier 3 directly behind the **`sp16-hal` Mainline `6.12` backend**. Tristantinus (Ember16 / sp16-app) is taking or collaborating on `sound-sp16` / Triple-SSI next.

**Stage 5C Audio Card prerequisites (reconciled, PR #13):**
- Audio root clock from IC3502 CY2302SXI-1 (gated by GPIO7_IO12 CLK_CONT) is **45.1584 MHz (1024 fs)**, NOT 22.5792 MHz (using 22579200 in DTS runs fsl_ssi at 88.2 kHz).
- SSI3/AUD6 is strictly **SLAVE** to SSI2/AUD5 (fix DTS master/slave before booting audio to avoid clock contention on AUD6 TXC/TXFS).
- `sound-sp16` simple-audio-card needs **single codec child per dai-link** + `sound-name-prefix` + AK4458/AK4452 register parity.

| Stage 5C principle | Rule |
| :--- | :--- |
| **Userspace-first** | Prefer `spidev`/`libgpiod`/ALSA userspace implementations behind `sp16-hal` for fast, safe iteration |
| **Kernel driver only when required** | Move to kernel drivers only when RT/IRQ latency, scheduling, or kernel subsystem integration requires it |
| **One contract, three apps** | Every Stage 5C driver lands behind the same `sp16-hal` C11 contract so **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app** gain Mainline 6.12 support simultaneously |
| **Safety by construction** | Mainline `6.12` backend must preserve all invariants from Section 5 (no raw lethal paths exposed to apps) |
| **Evidence required** | Every driver claim needs scrubbed `[OBSERVED-HW-LIVE]` logs, `sp16_safety_preflight` PASS, and deterministic tests |

### 4.3 Parallel Zero-Overlap Tracks for Tristantinus, hdslave & Contributors

These tracks are valuable and intentionally separated from the claimed Stage 5B files above. Coordinate in the group and announce the files you will touch before starting.

| Track | Goal | Suggested starting points (avoid Stage 5B claim files unless coordinated) | Notes / dependencies |
| :--- | :--- | :--- | :--- |
| **A. Etnaviv GPU / Mesa / DRM-KMS userspace** | Bring up Etnaviv 3D/2D/VG on `imx-drm` `card0-LVDS-1` (`800x480`) and run benchmarks/userspace rendering for **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app**. | `kernel/configs/sp16.config` (GPU options, coordinate), `kernel/dts/imx6q-toraiz-sp16.dts` (`pd_pu`/GPU nodes, coordinate), userspace/bench docs | **Depends on Stage 5A safety:** before re-enabling `power-domain@1` (`pd_pu`)/`&gpu_3d`/`&gpu_2d`/`&gpu_vg`/`&vpu`, initialize `VDD_PU` in `LDO_FET_FULL_ON` (`0x1F`) bypass at `1.25 V` fed from `PFUZE100 SW1C` (LDO-bypass board). |
| **B. `sp16-hal` contract review & Mainline 6.12 consumer bridge** | Co-review the 12-header C11 contract and map `sp16-hal` backends to mainline `spidev`, ALSA, DRM, `pwm-backlight` (Linux 6.12 consumers) for **SP16:LIVE** (`labestiaroot/livesp16`), **DriftOS** (`hdslave/DriftOS`), and **Ember16 / sp16-app** (`Tristantinus/sp16-app`). | `sp16-hal` contract/docs (external/shared layer), bridge docs/tests, app-side adapter notes | Keep `sp16-hal` decoupled; no vendoring of upstream trees; preserve safety semantics (`O_WRONLY` gpiodrv rule, no watchdog open, backlight guard, SPI clamp, `RED-09`). |
| **C. USB host/gadget & network userspace services** | Validate front USB-A (`&usbotg` host) mass storage / USB-MIDI / USB-audio; rear USB-B device mode via dedicated clean-room Epson S2R72V27 EIM driver (not ConfigFS on i.MX OTG); improve mDNS/Link/SSH ergonomics, add RAM/USB persistence (no internal eMMC). | `initramfs/` userspace services (coordinate), docs/tests; USB gadget DTS/config only by explicit claim | Must not mount/write internal eMMC partitions; persistence must target RAM disk or external USB only. |
| **D. Thermal / OPP policy & clean standby handoff** | `tempmon` landed (PR #13: `CONFIG_IMX_THERMAL=y` with `# CONFIG_CPU_FREQ is not set`, passive policy, fixed `996 MHz` / `1.25 V` LDO-bypass); clean power-button standby handoff with `bootmenu`. | `kernel/configs/sp16.config` / `kernel/dts/imx6q-toraiz-sp16.dts` (coordinate), `bootmenu-app/` (coordinate), docs | Respect `CPUFREQ` disabled policy unless a reviewed LDO-bypass-safe OPP plan is agreed; power button is `RX[5] bit 4` active-LOW (`>= 50 ms` debounce). |
| **E. Multi-unit HIL & automated test expansion** | Test on additional SP-16 hardware revisions and expand QEMU/contract test coverage for kernel + `sp16-hal` backend behavior. | `tests/` (QA-owned), `docs/02-qa/`, `docs/HIL-WAVE7-REPORT.md` appendices | QA SoD applies: test changes in `tests/` only; no source-string-only tests; scrub all logs (no IP/MAC/serial/host paths). |

---

## 5. Non-Negotiable Hardware Safety & Repo Hygiene Guardrails

These are hard rules. A change that violates them must not be merged.

- **`ZERO-FLASH`:** NEVER write to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. RAM-only (`tmpfs` / `kexec_ram`) execution only.
- **`H-05` / gpiodrv:** Open `/dev/gpiodrv` **`O_WRONLY | O_CLOEXEC`** only. NEVER `read()` pins `{5, 93, 126, 133, 134, 159}` (pin 93 cuts unit power).
- **`ERR-11` (Prophet-6 / SEL_xDSF_THRU):** Keep `GPIO5_IO05` (pin 133) at **`0`** in runtime (factory-audio-test mode is `1`; never enable except explicit hardware-test procedure).
- **ALSA teardown (`RED-09`):** Slave-first teardown order: `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`.
- **CDC / SPI:** NEVER send `CDC_IOC_WR_RESET` `0x40017006UL` to `/dev/cdc_spi2.0` (2000 ms blocking kernel stall). Clamp panel RGB bytes to `0..74` (`0x4A`) and dimmer to `1..4`.
- **Watchdog / backlight traps:** NEVER open `/dev/watchdog` in normal userland (`60 s` unstoppable reset). NEVER touch `/sys/class/backlight/backlight*` (kernel Oops); use the safe `pwm-backlight` interface only.
- **Standby / Trap C:** Power button is `RX[5] bit 4` active-LOW (`>= 50 ms` debounce). For clean handoff: mute, drain ALSA, pan `fb0(0,0)`, `fsync()` receipt, then exit `rc=76` (bootmenu 1.3.0 contract) or follow Trap C hold/resend timing for standalone shutdown.
- **`INV-FW-03` clean-room hygiene:** ZERO proprietary firmware blobs, ZERO `dm-crypt` key names/bytes, ZERO real RFC1918 LAN IPs (use `${SP16_IP}`), ZERO real MACs/serials, ZERO local host paths/usernames. Scrub logs before sharing.
- **Build policy:** WSL2/out-of-tree builds on native Linux ext4 (`$HOME/builds/...`) only. No builds on Windows-mounted source checkout paths; no host-OS dump artifacts.

---

## 6. Quick Links

- Live HIL report (scrubbed telemetry): [`docs/HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md)
- Architecture atlas index: [`docs/atlas/INDEX.md`](./atlas/INDEX.md)
- Roadmap (waves/status): [`docs/ROADMAP.md`](./ROADMAP.md)
- Stage 2 Zero-UART runbook: [`docs/01-bringup/STAGE2-ZERO-UART-RUNBOOK.md`](./01-bringup/STAGE2-ZERO-UART-RUNBOOK.md)
- Stage 3 mainline runbook: [`docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md`](./01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md)
- Stage 4/5 peripherals & RT runbook: [`docs/01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](./01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md)
- Wave 6 certification report: [`docs/02-qa/WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md)
- File map: [`docs/FILE-MAP.md`](./FILE-MAP.md)

*If you pick up a workstream, reply in the group with: track letter, exact files you will touch, and expected HIL evidence. That keeps us moving without stepping on each other.*
