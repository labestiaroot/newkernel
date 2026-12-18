---
id: newkernel-stage4-5-peripherals-rt-runbook
title: "Stage 4 & 5 Peripherals, Triple-SSI Audio & Real-Time Bring-Up Runbook"
type: operational-runbook
version: "1.0.0"
status: active
date: "2026-12-06"
branch: "w5/peripherals-audio-panel-rt"
parent_specs:
  - "../00-inception/PRD.md"
  - "../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md"
  - "../00-inception/LOADER-ABI-CONTRACT.md"
clean_room_policy: "INV-FW-03"
---

# Stage 4 & 5 Peripherals, Triple-SSI Audio & Real-Time Bring-Up Runbook

> **Acceptance Anchors:** `CA-E5.1` (Stage 4 RT SLA) & `CA-E5.2` (Stage 5 Open Graphics, Audio & Panel Peripherals) in [`PRD.md`](../00-inception/PRD.md)  
> **Binding Contracts:** [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md)  
> **Kernel & Config Anchors:** [`sp16.config`](../../kernel/configs/sp16.config) · [`imx6q-toraiz-sp16.dts`](../../kernel/dts/imx6q-toraiz-sp16.dts) · [`kernel/build.sh`](../../kernel/build.sh) · [`initramfs/init`](../../initramfs/init)  
> **Prior Stages:** [`STAGE2-ZERO-UART-RUNBOOK.md`](./STAGE2-ZERO-UART-RUNBOOK.md) · [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](./STAGE3-MAINLINE-6-12-RUNBOOK.md)  
> **Clean-Room Law (`INV-FW-03`):** Use `${SP16_IP}` for target IPv4 endpoints and `${WORKSPACE_ROOT}` for host paths. Zero literal RFC 1918 IPs, real MAC addresses (`XX:XX:XX:XX:XX:XX`), OCOTP serials, host user paths, or `dm-crypt` key filenames/bytes are permitted.

---

## Purpose & 4-Core SMP Architecture Overview

Once Stage 3 ([`STAGE3-MAINLINE-6-12-RUNBOOK.md`](./STAGE3-MAINLINE-6-12-RUNBOOK.md)) achieves key-only SSH over `eth0` on Mainline Linux `6.12.120`, **Stage 4** certifies deterministic real-time scheduling (`p99 < 150 us`), 4-core SMP IRQ partitioning, and `VFPv3` `FPSCR.FZ | DN` DSP arithmetic; **Stage 5** enables open `etnaviv` DRM/KMS display, read-only storage protection, Triple-SSI `22.5792 MHz` ALSA audio (`RED-09`), and `spidev`/`libgpiod`/`UART2` panel and MIDI peripherals — all under strict **`INV-NK-01` (`ZERO-FLASH`)** isolation.

```mermaid
flowchart TD
    SSH["SSH Session (root@${SP16_IP}, 6.12.120-sp16)"] --> RT["Stage 4: sp16-rt-tune + cyclictest\n4-Core SMP IRQ Affinity + FPSCR.FZ|DN"]
    RT --> C0["Core 0 (Mask 0x1)\nFEC0, IPUv3, LDB, etnaviv"]
    RT --> C1["Core 1 (Mask 0x2)\nSDMA (IRQ 34)"]
    RT --> C2["Core 2 (Mask 0x4)\nECSPI1/3/5, UART2 (IRQ 59), EHCI"]
    RT --> C3["Core 3 (Mask 0x8)\nSSI1/2/3, AUDMUX, DSP Threads"]
    C0 --> S5A["Stage 5A: etnaviv GBM 800x480 + PWM2\nusdhc3 read-only; gpmi disabled"]
    C1 --> S5B["Stage 5B: Triple-SSI 22.5792 MHz\nAK4458VN TDM256 + AK4452/AK5386 + RED-09"]
    C2 --> S5C["Stage 5C: ECSPI1 CS1 (no CS0), ECSPI3 AD7147,\nECSPI5 DAC7811, libgpiod v2, UART2 MIDI"]
```

---

## 1. Stage 4 Real-Time Tuning & SLA (`PREEMPT` / `PREEMPT_RT`)

### 1.1 `cyclictest` Latency SLA (`p99 < 150 us`)

[`kernel/configs/sp16.config`](../../kernel/configs/sp16.config) enables `CONFIG_PREEMPT=y`, `CONFIG_HIGH_RES_TIMERS=y`, and `CONFIG_IRQ_FORCED_THREADING=y` (upgraded to `CONFIG_PREEMPT_RT=y` for Stage 4 RT certification per `CA-E5.1`). Execute a 60-second `cyclictest` soak under concurrent CPU/IO load over SSH (`root@${SP16_IP}`):

```sh
# 1. Inspect planned 4-core IRQ affinity & RT policy without mutating kernel state
sp16-rt-tune --dry-run

# 2. Apply SMP IRQ affinity & verify VFPv3 FPSCR.FZ|DN
sp16-rt-tune --verify-fpscr

# 3. Run 60 s RT latency soak under stress (background CPU/timer load)
cyclictest -Sp99 -i1000 -D60s -h400 -q > /tmp/cyclictest_stage4.txt

# 4. Certify p99 < 150 us against the Stage 4 SLA gate
sp16-rt-tune --check-p99 150 < /tmp/cyclictest_stage4.txt
```

- **Pass Criterion (`CA-E5.1`):** Observed `p99` wakeup latency MUST remain strictly **`< 150 us`** across all 4 Cortex-A9 cores (`996 MHz`) with zero missed timer intervals.

### 1.2 4-Core SMP IRQ Affinity Layout (`sp16-rt-tune --dry-run`)

| Core | Bitmask | Assigned Hardware IRQs & Domains | Real-Time Isolation Rationale |
| :---: | :---: | :--- | :--- |
| **`Core 0`** | `0x1` | `FEC0` (`eth0`), `IPUv3`, `LDB` (`LVDS0`), `etnaviv` | Isolates UI rendering, DRM/KMS scanout, and Ethernet packet IRQs on CPU0. |
| **`Core 1`** | `0x2` | `SDMA` (`IRQ 34`, Audio DMA engine) | Dedicates CPU1 to deterministic audio DMA buffer transfers (`44.1 kHz` periods). |
| **`Core 2`** | `0x4` | `ECSPI1`, `ECSPI3`, `ECSPI5`, `UART2` (`IRQ 59`), `EHCI` | Groups front-panel SPI (`3 ms`), `AD7147` strip, `DAC7811`, DIN MIDI, and USB-A host IRQs on CPU2. |
| **`Core 3`** | `0x8` | `SSI1`, `SSI2`, `SSI3`, `AUDMUX` | Pairs Triple-SSI audio peripheral interrupts with DSP worker threads away from UI/network/USB jitter. |

Verify live IRQ routing after `sp16-rt-tune` applies `/proc/irq/<N>/smp_affinity`:

```sh
cat /proc/interrupts
for irq_dir in /proc/irq/[0-9]*; do
    [ -r "$irq_dir/smp_affinity" ] && printf '%s: %s\n' "$irq_dir" "$(cat "$irq_dir/smp_affinity")"
done
```

### 1.3 `VFPv3` `FPSCR.FZ | DN` (`0x03000000`) Verification

Cortex-A9 `VFPv3-D32` traps or stalls heavily on IEEE-754 subnormal (denormal) floats in DSP filters unless both **Flush-to-Zero (`FZ`, bit `24`)** and **Default NaN (`DN`, bit `25`)** are enabled (`0x03000000`, matching stock `EP085_Main_R` `FPSCR=0x63000010`):

```sh
# Confirm FPSCR bits [25:24] (0x03000000) are set in RT/DSP thread context
sp16-rt-tune --verify-fpscr
```

> [!IMPORTANT]
> Set `FPSCR.FZ | DN` (`0x03000000`) on every newly spawned `SCHED_FIFO` audio/DSP pthread (`VFP` state is per-thread). Keep `mlockall(MCL_CURRENT)` only (`ERR-12`) when locking RT memory.

---

## 2. Stage 5A Display (`etnaviv` + `LVDS0` + `PWM2`) & Read-Only Storage (`uSDHC3` / `EHCI`)

### 2.1 `etnaviv` DRM/KMS + Mesa GBM `800x480` & Zero `galcore` Assertion

Per [`imx6q-toraiz-sp16.dts`](../../kernel/dts/imx6q-toraiz-sp16.dts) and [`sp16.config`](../../kernel/configs/sp16.config):
- **Display Chain:** `IPUv3` -> `LVDS0` (`&ldb`, `lvds-channel@0`, `spwg` `18`-bit, `33 MHz` pixel clock, `800x480` `CWX4352` timings — **never `LVDS1`** per `QRT-ERR-02`) + `PWM2` (`&pwm2`, `pwm-backlight`, brightness steps `<0 19 44 91 158 248>`).
- **Backlight Safety (`INV-MS-BL`):** Control LCD brightness exclusively via Mainline `pwm-backlight` (`/sys/class/backlight/backlight` in Mainline is mapped to `pwm-backlight` on `PWM2`; on stock `3.0.101`, `/sys/class/backlight/backlight*` triggers a `do_DataAbort` Kernel Oops and MUST NEVER be touched).
- **Open GPU Stack (`CA-E5.2`):** `CONFIG_DRM_ETNAVIV=y` drives Vivante `GC2000` with Mesa GBM/GLES2 and **zero proprietary `galcore` modules**.

```sh
# 1. Assert zero proprietary galcore module is loaded
sp16-rt-tune --check-no-galcore /proc/modules

# 2. Verify etnaviv DRM device and LVDS0 800x480 connector mode
ls -la /dev/dri/
cat /sys/class/drm/card*-LVDS-1/status
cat /sys/class/drm/card*-LVDS-1/modes

# 3. Verify Mesa GBM / kmscube 800x480 rendering (zero GPU hangs in dmesg)
kmscube -D /dev/dri/card0 -c 120
dmesg | grep -iE 'etnaviv|galcore|ipu|ldb'
```

### 2.2 Read-Only Storage (`uSDHC3` / `EHCI`) & Disabled `gpmi` NAND (`INV-NK-01`)

| Bus / Device | Silicon (`DWX3864`) | Stage 5 DT & Mount Policy | Verification Command |
| :--- | :--- | :--- | :--- |
| **`gpmi` NAND** | `IC2601` `MX30LF2G18AC-TI` (`256 MiB`) | `status = "disabled";` (`CONFIG_MTD` unset) — zero `/dev/mtd*` or `/dev/ubi*` exposed. | `ls /dev/mtd* /dev/ubi* 2>/dev/null \|\| echo "GPMI_DISABLED_OK"` |
| **`usdhc3` eMMC** | `IC3800` Toshiba `8 GB` eMMC (`8`-bit) | `disabled` in minimal Stage 3 DTS; when enabled for inspection in Stage 5, MUST declare **`read-only;`** in DTS and mount strictly `ro,noatime`. | `grep -E 'mmcblk0' /proc/mounts` (verify `ro` or unmounted) |
| **`EHCI` USB-A** | `JA7600` (`DWX3868`, `IC502 TPS2557`) | Removable FAT32 media mounted `ro` by default (`mount -o remount,ro` before exit/reset). | `lsusb` / `dmesg \| grep -i ehci` |

---

## 3. Stage 5B Triple-SSI Audio (`anaclk1` `45.1584 MHz`), `AK4458VN` / `AK4452` / `AK5386VT` & `RED-09`

### 3.1 Clock Domain & Triple-SSI Codec Topology

All three SSI ports (`SSI1`/`AUD4`, `SSI2`/`AUD5`, `SSI3`/`AUD6`) lock synchronously to external **`anaclk1`** (`45,158,400 Hz` = `1024 * 44,100 Hz` at the SSIs, PLL4 bypass, undivided, from `IC3502 CY2302SXI-1`, gated by `GPIO7_IO12` `CLK_CONT`). Stock divides it with SSI1 `PM=1` (BCLK 256 fs) and SSI2 `PM=7` (BCLK 64 fs) and measures 44,099.85 Hz; 22.5792 MHz would give 22.05 kHz with those dividers. That the 2x is at the pads is an assumption until scoped. SSI3 is a clock consumer of SSI2 through the AUDMUX; the `AUD6_TXC`/`AUD6_TXFS` pads are inputs. Card **numbers** depend on probe order (the serial MIDI card can take index 1); always open the cards by id (`hw:ak4458audio,0`, `hw:ak4452audio,{0,1}`). The `pcmC1D*` names below are the stock numbering:

| ALSA Card / PCM Device | SSI / AUDMUX | I2C Control (`I2C0`) | Silicon & Role | Format & Slot Contract |
| :--- | :--- | :--- | :--- | :--- |
| `hw:ak4458audio,0` (`/dev/snd/pcmC0D0p`) | `SSI1` / `AUD4` | `i2c0 @ 0x10` | `IC5400 AK4458VN` (Playback only) | **`16ch S16_LE TDM256`** @ `44,100 Hz`; active even slots: **`12/14`** (`MAIN L/R`), **`8/10`** (`OUT 3/4`), **`4/6`** (`OUT 5/6`), **`0/2`** (`OUT 7/8`). Rejects `S24_LE`/`S32_LE`. |
| `hw:ak4452audio,0` (`/dev/snd/pcmC1D0p`, `pcmC1D0c`) | `SSI2` / `AUD5` | `i2c0 @ 0x12` | `IC6600 AK4452` (Phones/Line) + `IC5203 AK5386VT` (Input ADC, `ERR-02`) | **Clock Master (`CBM_CFM`)**. Raw **`S24_LE`** (24-bit), `S20_3LE`, or `S16_LE` — **NEVER `S32_LE` WAV container** (`ERR-04`). Apply `-6.02 dB` (`0.5f`) send gain for Phones (`IC6601`/`IC6602`). |
| `hw:ak4452audio,1` (`/dev/snd/pcmC1D1p`, `pcmC1D1c`) | `SSI3` / `AUD6` | `i2c0 @ 0x13` | `IC6000 AK4452VN` (DSF Send) + `IC6001 AK5386VT` (DSF Return ADC, `ERR-02`) | **Clock Slave (`CBS_CFS` to `SSI2`)**. Raw **`S24_LE`** (`never S32_LE`). Prophet-6 path inverts phase `180°` with `36`-sample net group delay (`0.816 ms`). |

### 3.2 `ERR-11` Relay Guard (`GPIO5_IO05=0`) & Mandatory `RED-09` Teardown Order

1. **Permanent `GPIO5_IO05 = 0` (`ERR-11`):** `GPIO5_IO05` (Linux pin `133`, `SEL_xDSF_THRU`) controls `RY6200`/`RY5400`. Value `0` maintains normal runtime routing (`AK4458 DRY` -> `MAIN OUT` and `AK4452 Send` -> Prophet-6 -> `AK5386 Return`); value `1` engages Factory Audio Test Mode. [`imx6q-toraiz-sp16.dts`](../../kernel/dts/imx6q-toraiz-sp16.dts) sets `output-low` at `gpio5` probe via `dsf-thru-init` (`pioneer,release-after-init`, patch `0007`) and then releases the line so the audio application can drive it (stock `EP085` writes `1` in filter `MASTER` + `ACTIVE`: the filter moves into the `MAIN` path). `LMT_xOFF_ON` (`GPIO5_IO06`, pin `134`) is set `0` (limiter off) the same way.
2. **Never `snd_pcm_link()` / Single-Process Rule:** Calling `snd_pcm_link()` or splitting `SSI2` and `SSI3` across separate processes triggers a fatal `spin_lock_irqsave` deadlock (`imx-ssi.c:384`). Open all 5 streams unlinked in one process (`SSI2` master opened before `SSI3` slave).
3. **Mandatory `RED-09` Slave-First Teardown Sequence:** Closing `SSI2` clock master while `SSI3` slave is still running deadlocks `imx-ssi`. Always stop/close PCM streams in this exact order:

```text
pcmC1D1c (DSF Return Capture, SSI3)
  -> pcmC1D1p (DSF Send Playback, SSI3)
  -> pcmC1D0c (Line-In Capture, SSI2)
  -> pcmC1D0p (Phones Playback, SSI2)
  -> pcmC0D0p (Main 16ch TDM256 Playback, SSI1)
```

Verify clock lock, codecs, and audio streams on target:

```sh
cat /sys/kernel/debug/clk/clk_summary | grep -E 'anaclk1|ssi|pll4'
aplay -l
arecord -l
# Test AK4458VN TDM256 playback (16ch S16_LE @ 44100 Hz, never S24_LE/S32_LE on pcmC0D0p)
speaker-test -D hw:ak4458audio,0 -c 16 -r 44100 -F S16_LE -t sine -l 1
```

---

## 4. Stage 5C Front-Panel SPI, Capacitive Strip, DAC & DIN MIDI (`spidev`, `libgpiod` v2, `UART2`)

### 4.1 SPI Bus Peripheral Contracts (`ECSPI1`, `ECSPI3`, `ECSPI5`)

| Bus / CS | Target Silicon | Mainline Node & Parameters | Safety & Clamping Invariants |
| :--- | :--- | :--- | :--- |
| **`ECSPI1 CS1`** | Renesas `M2` (`IC8008`) & `M1` (`IC8005`) | `spidev` (`subucom_spi0.1` equivalent): `128 B` full-duplex frame every `3 ms`, `CRC-16/X-25` (`0x8408` LE at `[124..125]`), `Trap A/B/C`. | **ZERO `CS0` (`subucom_spi0.0`) node exposed in DTS (`INV-NK-01` updater lockout)!** Clamp `TX[1..96]` RGB LEDs strictly to **`0..74`** (`0x4A`), `TX[110]` brightness **`1..4`**, `TX[119]=0xAA`, `TX[102]=1` HardMute (`>= 12 ms` flush before close), `RX[5] bit 4` active-LOW POWER (`>= 50 ms` debounce). |
| **`ECSPI3 CS0`** | `AD7147` Touch Strip (`DWX3873`) | `spidev` (`cdc_spi2.0` equivalent): `BPW=32`, `4`-byte transfer, `3 ms` poll interval, `GPIO4_IO25` (`Pcon`) & `GPIO4_IO28` (`xINT`). | **`CDC-SPI-32`:** **NEVER** send reset ioctl `0x40017006UL` (`CDC_IOC_WR_RESET` triggers a `2,000 ms` blocking kernel `msleep` stall). |
| **`ECSPI5 CS0`** | `IC6400 TI DAC7811IDGS` (HPF CV) | `spidev` (`dac_spi4.0` equivalent): `SPI_MODE_1`, `<= 1.5 MHz`, `16`-bit word. | **Clamped strictly to `[4..3276]`** (`0.10%..79.98%` FS). Format 16-bit command word as **`0x1000 \| val`** (control nibble `0x1` in bits `[15:12]` + 12-bit DAC code in `[11:0]`). |

### 4.2 `libgpiod` v2 (`/dev/gpiochip*`) & Zero `/dev/gpiodrv`

- [`kernel/configs/sp16.config`](../../kernel/configs/sp16.config) enables `CONFIG_GPIO_CDEV=y` (standard Mainline **`libgpiod` v2** `/dev/gpiochip0..6`) and omits the legacy stock `/dev/gpiodrv` trap (`H-05`, where reading pin `93` `GPIO3_IO29` cuts unit power immediately).
- Verify safe GPIO enumeration (`GPIO5_IO05` `SEL_xDSF_THRU` held `output-low` by kernel hog):

```sh
ls /dev/gpiodrv 2>/dev/null && echo "ERROR: legacy gpiodrv present" || echo "H05_GPIODRV_ABSENT_OK"
gpiodetect
gpioinfo | grep -E 'SEL_xDSF_THRU|ENET_xRST|PMIC_xINT'
```

### 4.3 `UART2` (`31,250` Baud) DIN MIDI & `/dev/ttymxc1` Ban

- **Hardware Truth (`QRT-ERR-01`, `ERR-08`):** 5-pin DIN MIDI (`JA3200`/`JA3201`) runs on **`UART2`** (`0x021E8000`, `80 MHz` `uart_clk`, `IRQ 59`, balls `R3`/`R5`, isolated by `IC3203 TLP2368`), **not** `UART3` as misprinted in `QRT1001 p.9`.
- **Baud & Framing:** `31,250` baud (`8N1`, `3,125 B/s`, `320 us/byte`). `GPIO1_IO05` (`pin 5`, `MIDI_PASS`) switches `IC3201` between `UART2` TX (`0`) and hardware MIDI THRU (`1`).
- **Zero-Flash Guard (`INV-NK-01`):** **Never** open `/dev/ttymxc1` directly as a runtime factory-updater channel (`FactoryUartSync`); access DIN MIDI exclusively through the Mainline `UART2` / `serdev` / RawMIDI MIDI driver path.

```sh
# Verify ECSPI1 CS1 only (no CS0), ECSPI3, ECSPI5, and UART2 IRQ 59 affinity
ls -la /dev/spidev*
# Expected: spidev0.1 (CS1 ONLY — zero spidev0.0!), spidev2.0, spidev4.0
cat /proc/tty/driver/IMX-uart | grep -E '0:.*|1:.*'
```

---

## Verification Checklist (`CA-E5.1` & `CA-E5.2` Sign-Off)

- [ ] `python3 tools/check-cleanroom.py --root .` exits `0` (`0` `INV-FW-03` violations).
- [ ] `python3 tools/check-markdown-links.py --root .` exits `0` (`0` broken or out-of-root links).
- [ ] `sp16-rt-tune --dry-run` confirms Core `0..3` IRQ layout; `cyclictest -Sp99 -i1000 -D60s` + `sp16-rt-tune --check-p99 150` certifies `p99 < 150 us`; `sp16-rt-tune --verify-fpscr` confirms `FPSCR.FZ | DN` (`0x03000000`).
- [ ] `sp16-rt-tune --check-no-galcore /proc/modules` confirms `0` `galcore` modules; `etnaviv` + Mesa GBM renders `800x480` on `LVDS0`; `&gpmi` is disabled and `&usdhc3` enforces `read-only;`.
- [ ] Triple-SSI ALSA locks to `anaclk1` (`45.1584 MHz` at the SSIs, STCCR SSI1 `0xEF01` / SSI2 `0x16107`), drives `AK4458VN` `16ch S16_LE TDM256` + `AK4452`/`AK5386VT` `S24_LE` with `GPIO5_IO05=0` (`ERR-11`), and tears down in `RED-09` order (`pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`).
- [ ] `/dev/spidev*` exposes `ECSPI1 CS1` without `CS0` (`subucom_spi0.0` absent), `ECSPI3` `AD7147` omits `0x40017006`, `ECSPI5` `DAC7811` clamps `[4..3276]` (`0x1000 | val`), `libgpiod` v2 replaces `/dev/gpiodrv`, and `UART2` runs `31,250` baud DIN MIDI.
