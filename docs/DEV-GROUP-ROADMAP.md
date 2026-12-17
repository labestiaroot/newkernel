---
id: newkernel-dev-group-roadmap
title: "SP-16 Mainline 6.12 (newkernel) - Dev Group Roadmap & Workstream Claims"
type: roadmap
version: "1.0.0"
status: active
date: "2026-12-17"
repository: "labestiaroot/newkernel"
audience:
  - Tristantinus
  - hdslave
  - community-contributors
clean_room_policy: "INV-FW-03"
---

# SP-16 Mainline 6.12 (`newkernel`) - Dev Group Roadmap & Workstream Claims

> **Purpose:** Shareable, no-ambiguity status handoff for the SP-16 developer group (Tristantinus, hdslave, and contributors) so we collaborate fast without duplicating effort.
>
> **Current baseline:** `main` commit `181317d` (PR #11 merged) = Wave 7A/7B silicon fixes + forensic certification (`e229c32`, `97/97` host tests) with **`10/10` CI checks green** (including Wave 4 QEMU auto-split smoke and full `out/` artifact certification).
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
| **Host/QEMU/CI certification** | DONE | `97/97` host tests pass (`sh tests/run-all.sh`), QEMU 4-core SMP smoke `2.09 s`, PR #11 `10/10` CI checks green. |

---

## 2. What We Are Actively Claiming Next (Stage 5B / Next PR - Avoid Overlap Here)

**Owner claim (current): `newkernel` maintainers (this repo, next PR).** Please coordinate before touching the same files.

### Stage 5B scope (exact)
Enable SDMA so the audio and SPI stacks can actually probe on real silicon:

1. **Root cause (live `dmesg` `t=12.66s..12.72s`, `[OBSERVED-HW-LIVE]`):**
   - `fsl-ssi-dai` deferred on **all 3 SSIs** (`SSI1 0x02028000`, `SSI2 0x0202c000`, `SSI3 0x02030000`): `Failed to init PCM DMA`.
   - `spi_imx` deferred on **all 3 ECSPIs** (`ECSPI1 0x02008000`, `ECSPI2 0x02010000`, `ECSPI3 0x02018000`): `can't get the TX DMA channel!`.
   - Cause: `CONFIG_IMX_SDMA` is not enabled and `sdma-imx6q.bin` is not bundled in the initramfs.
   - Also observed (expected, not a regression): `anatop:tempmon` deferred with `imx_thermal: failed to register cpufreq cooling device` while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled (fixed `996 MHz` / `1.25 V` LDO-bypass policy).
2. **Planned fix:** enable `CONFIG_IMX_SDMA=y` and bundle `sdma-imx6q.bin` in the initramfs (wire staging in `kernel/build.sh`).
3. **Physical HIL acceptance:** ALSA Triple-SSI cards (`AK4458VN`, `AK4452` #1/#2) probe and play/capture; `/dev/spidev*` present for M1/M2 uCOM, `AD7147`, `DAC7811`; Prophet-6 `sp16-dsf-probe` passes (`ERR-11` pin 133=0, `RED-09` slave-first teardown); RT Core-3 `cyclictest` latency measured on silicon (`nohz_full=3 rcu_nocbs=3`).

### Files/directories we are touching next (to avoid collisions)
- `kernel/configs/sp16.config` (enable `CONFIG_IMX_SDMA` / firmware loading options as needed)
- `kernel/dts/imx6q-toraiz-sp16.dts` (only if SDMA/audio/SPI DT wiring needs adjustment)
- `initramfs/` (bundle `sdma-imx6q.bin` + ensure firmware path is available at boot)
- `kernel/build.sh` (stage firmware into initramfs/build inputs)
- `tests/` (matching forensic tests for config/firmware staging/contract; no source-string-only tests)

**If you want to work on Stage 5B, please ping in the group first** so we do not duplicate patches.

---

## 3. Open Parallel Workstreams (Zero File-Collision Overlap - Ready to Pick Up)

These tracks are valuable and intentionally separated from the claimed Stage 5B files above. Coordinate in the group and announce the files you will touch before starting.

| Track | Goal | Suggested starting points (avoid Stage 5B claim files unless coordinated) | Notes / dependencies |
| :--- | :--- | :--- | :--- |
| **A. Etnaviv GPU / Mesa / DRM-KMS userspace** | Bring up Etnaviv 3D/2D/VG on `imx-drm` `card0-LVDS-1` (`800x480`) and run benchmarks/userspace rendering. | `kernel/configs/sp16.config` (GPU options, coordinate), `kernel/dts/imx6q-toraiz-sp16.dts` (`pd_pu`/GPU nodes, coordinate), userspace/bench docs | **Depends on Stage 5A safety:** before re-enabling `power-domain@1` (`pd_pu`)/`&gpu_3d`/`&gpu_2d`/`&gpu_vg`/`&vpu`, initialize `VDD_PU` in `LDO_FET_FULL_ON` (`0x1F`) bypass at `1.25 V` fed from `PFUZE100 SW1C` (LDO-bypass board). |
| **B. sp16-hal & LiveSP16 Mainline 6.12 consumer bridge** | Map HAL C11/C++20 backends to mainline `spidev`, ALSA, DRM, `pwm-backlight` (Linux 6.12 consumers). | `projects/sp16-hal/` (separate layer/consumers), bridge docs/tests | Keep `sp16-hal` decoupled; no vendoring of upstream trees; preserve safety semantics (`O_WRONLY` gpiodrv rule, no watchdog open, backlight guard, SPI clamp, RED-09). |
| **C. USB host/gadget & network userspace services** | Validate USBH1 mass storage / USB-MIDI / USB-audio, evaluate USB OTG gadget mode, improve mDNS/Link/SSH ergonomics, add RAM/USB persistence (no internal eMMC). | `initramfs/` userspace services (coordinate), docs/tests; USB gadget DTS/config only by explicit claim | Must not mount/write internal eMMC partitions; persistence must target RAM disk or external USB only. |
| **D. Thermal / OPP policy & clean standby handoff** | Safe `tempmon`/cooling strategy compatible with fixed `996 MHz` / `1.25 V` LDO-bypass (no cpufreq OPP scaling); clean power-button standby handoff with `bootmenu`. | `kernel/configs/sp16.config` / `kernel/dts/imx6q-toraiz-sp16.dts` (coordinate), `bootmenu-app/` (coordinate), docs | Respect `CPUFREQ` disabled policy unless a reviewed LDO-bypass-safe OPP plan is agreed; power button is `RX[5] bit 4` active-LOW (`>= 50 ms` debounce). |
| **E. Multi-unit HIL & automated test expansion** | Test on additional SP-16 hardware revisions and expand QEMU/contract test coverage. | `tests/` (QA-owned), `docs/02-qa/`, `docs/HIL-WAVE7-REPORT.md` appendices | QA SoD applies: test changes in `tests/` only; no source-string-only tests; scrub all logs (no IP/MAC/serial/host paths). |

---

## 4. Non-Negotiable Hardware Safety & Repo Hygiene Guardrails

These are hard rules. A change that violates them must not be merged.

- **`ZERO-FLASH`:** NEVER write to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. RAM-only (`tmpfs` / `kexec_ram`) execution only.
- **`H-05` / gpiodrv:** Open `/dev/gpiodrv` **`O_WRONLY | O_CLOEXEC`** only. NEVER `read()` pins `{5, 93, 126, 133, 134, 159}` (pin 93 cuts unit power).
- **`ERR-11` (Prophet-6 / SEL_xDSF_THRU):** Keep `GPIO5_IO05` (pin 133) at **`0`** in runtime (factory-audio-test mode is `1`; never enable except explicit hardware-test procedure).
- **ALSA teardown (`RED-09`):** Slave-first teardown order: `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`.
- **CDC / SPI:** NEVER send `CDC_IOC_WR_RESET` `0x40017006UL` to `/dev/cdc_spi2.0` (2,000 ms blocking kernel stall). Clamp panel RGB bytes to `0..74` (`0x4A`) and dimmer to `1..4`.
- **Watchdog / backlight traps:** NEVER open `/dev/watchdog` in normal userland (`60 s` unstoppable reset). NEVER touch `/sys/class/backlight/backlight*` (kernel Oops); use the safe `pwm-backlight` interface only.
- **Standby / Trap C:** Power button is `RX[5] bit 4` active-LOW (`>= 50 ms` debounce). For clean handoff: mute, drain ALSA, pan `fb0(0,0)`, `fsync()` receipt, then exit `rc=76` (bootmenu 1.3.0 contract) or follow Trap C hold/resend timing for standalone shutdown.
- **`INV-FW-03` clean-room hygiene:** ZERO proprietary firmware blobs, ZERO `dm-crypt` key names/bytes, ZERO real RFC1918 LAN IPs (use `${SP16_IP}`), ZERO real MACs/serials, ZERO local host paths/usernames. Scrub logs before sharing.
- **Build policy:** WSL2/out-of-tree builds on native Linux ext4 (`$HOME/builds/...`) only. No builds on `/mnt/c`/`C:\` source paths; no `C:\` dump artifacts.

---

## 5. Quick Links

- Live HIL report (scrubbed telemetry): [`docs/HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md)
- Architecture atlas index: [`docs/atlas/INDEX.md`](./atlas/INDEX.md)
- Roadmap (waves/status): [`docs/ROADMAP.md`](./ROADMAP.md)
- Stage 3 mainline runbook: [`docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md`](./01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md)
- File map: [`docs/FILE-MAP.md`](./FILE-MAP.md)

*If you pick up a workstream, reply in the group with: track letter, exact files you will touch, and expected HIL evidence. That keeps us moving without stepping on each other.*