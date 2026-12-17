---
id: NEWKERNEL-ATLAS-03
title: "Zero-UART Diagnostics (fb_postcode / ramoops), Initramfs PID 1 & RT Audio/DSP Tuning"
domain: runtime-bringup
topic: zero-uart-diagnostics-initramfs-rt
status: active
verified_commit: e229c32b2ff8714ede894dd43b6c7277682564ad
code_anchors:
  - initramfs/init
  - initramfs/build-initramfs.sh
  - initramfs/stage3_init.c#sp16_mounts_have_rw_flash
  - initramfs/stage3_init.c#sp16_cmdline_has_flag
  - initramfs/stage3_init.c#reopen_console_stdio
  - initramfs/stage3_init.c#mount_early_filesystems
  - initramfs/stage3_init.c#paint_band4_if_available
  - initramfs/stage3_init.c#run_pid1_init
  - initramfs/fb_postcode/fb_postcode.h#sp16_fb_band
  - initramfs/fb_postcode/fb_postcode.c#sp16_fb_band_color
  - initramfs/fb_postcode/fb_postcode.c#sp16_fb_band_bounds
  - initramfs/fb_postcode/fb_postcode.c#sp16_fb_paint_band
  - initramfs/fb_postcode/fb_postcode.c#sp16_fb_format_paddr_cmdline
  - initramfs/fb_postcode/sp16-fb-postcode.c#is_forbidden_target
  - initramfs/fb_postcode/sp16-fb-postcode.c#run_query_paddr
  - initramfs/fb_postcode/sp16-fb-postcode.c#run_paint_fb
  - initramfs/ramoops/sp16_ramoops.h#sp16_ramoops_record_hdr
  - initramfs/ramoops/sp16_ramoops.c#sp16_ramoops_crc32
  - initramfs/ramoops/sp16_ramoops.c#sp16_ramoops_is_forbidden_path
  - initramfs/ramoops/sp16-ramoops-probe.c#check_dev_mem_window
  - initramfs/ramoops/sp16-ramoops-probe.c#main
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_fpscr_apply_fz_dn
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_fpscr_enable_current_thread
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_irq_affinity_mask_for_name
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_rt_check_cyclictest_p99
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_panel_clamp_rgb_frame
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dac7811_encode_word
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dac7811_clamp_code
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dac7811_encode_clamped_word
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dac7811_validate_slew_ms
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dsf_validate_relay_gpio_state
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dsf_is_forbidden_device_path
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_dsf_apply_phase_negate
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_ssi_validate_teardown_order
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_modules_has_galcore
  - initramfs/rt_audio/sp16-dsf-probe.c#main
  - initramfs/rt_audio/sp16-rt-tune.c#run_dry_run_interrupts
  - initramfs/rt_audio/sp16-rt-tune.c#run_check_no_galcore
---

# 03 — Zero-UART Diagnostics (`fb_postcode` / `ramoops`), Initramfs PID 1 & RT Audio/DSP Tuning

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`) · **Wave 7 HIL Report:** [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md)  
> **Governing Contracts:** [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`STAGE2-ZERO-UART-RUNBOOK.md`](../01-bringup/STAGE2-ZERO-UART-RUNBOOK.md) · [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](../01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md)  
> **HIL Readiness:** **`HF-03` + Wave 8 + Wave 7A/7B Real-Silicon `/init` Bring-Up VERIFIED (`[OBSERVED-HW-LIVE]`)** (PR #11 `181317d`, `10/10` CI green). Physical SP-16 PR #11 production boot confirmed: `SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up`, Dropbear SSH live in `4.47 s` (`${SP16_IP}/24`), 4-core SMP online (`0-3`, `nohz_full=3 rcu_nocbs=3`, `twd` ticks 60 s soak `CPU0=5235 CPU1=602 CPU2=368 CPU3=13`, `Err:0`), `WDOG1` soak `73.15 s` (no reset), clean `imx-drm`/`CWX4352`/`pwm-backlight 5/5`. **Stage 5B gap:** `CONFIG_IMX_SDMA` not enabled and `sdma-imx6q.bin` not bundled in initramfs, so SSI1..3 / ECSPI1..3 deferred (`Failed to init PCM DMA` / `can't get the TX DMA channel!`); `anatop:tempmon` defer expected with `CPUFREQ` disabled. See [`DEV-GROUP-ROADMAP.md`](../DEV-GROUP-ROADMAP.md).

---

## 1. Zero-UART Optical & Persistent DDR3 Telemetry

Production SP-16 hardware exposes no UART header. Bring-up observability relies on deterministic `800x480` RGB565 `/dev/fb0` horizontal bands (`128,000 B` each, stride `1600`, total `768,000 B`) paired with `WDOG1` (`60 s`) recovery and upper-DDR3 `ramoops` retention (`0x4FF00000..0x4FFFFFFF`, `1 MiB`).

### 1.1 `fb_postcode` Color & Geometry Contract `[OBSERVED-CODE-VERIFIED]`

| Enum (`sp16_fb_band`) | Color (RGB565) | Byte Offset (`128,000 B` band) | Pipeline Emitter | Runtime Status |
| :--- | :--- | :---: | :--- | :--- |
| `SP16_FB_BAND_0` (`0`) | Amber (`0xFC00`) | `0x00000` | `kexec_ram.ko` | `[OBSERVED-HW-LIVE]` Painted pre-jump (`sp16_fb0_prepare_and_band0`) |
| `SP16_FB_BAND_1` (`1`) | Cyan (`0x07FF`) | `0x1F400` | `stub/kexec_trampoline.S` (`cdb979e`) | `[OBSERVED-HW-LIVE]` Painted in 1:1 MMU-off stub (`fb_smem_start + 0x1F400`) |
| `SP16_FB_BAND_2` (`2`) | Blue (`0x001F`) | `0x3E800` | Early `6.12` arch boot | `[ADJUDICATED-GAP]` Unimplemented in kernel `patches/series` |
| `SP16_FB_BAND_3` (`3`) | Magenta (`0xF81F`) | `0x5DC00` | `6.12` driver / `fb0` probe | `[ADJUDICATED-GAP]` Unimplemented in kernel `patches/series` |
| `SP16_FB_BAND_4` (`4`) | Yellow (`0xFFE0`) | `0x7D000` | `stage3_init` & `initramfs/init` | `[OBSERVED-HW-LIVE]` Painted on real SP-16 LCD (`SP16_ZERO_FLASH_OK`) |
| `SP16_FB_BAND_5` (`5`) | Green (`0x07E0`) | `0x9C400` | `initramfs/init` after Dropbear | `[OBSERVED-HW-LIVE]` Observed on earlier probe LCD; `41a3187` Dropbear SSH awaits next HIL boot (`[PENDING-HIL-VERIFICATION]`) |
| `SP16_FB_BAND_ERR` (`6`) | Red (`0xF800`) | `0x9C400` | Fatal preflight / mount / init error | `[OBSERVED-CODE-VERIFIED]` Bounds-checked in `sp16_fb_paint_band` |

### 1.2 Diagnostic Path Safety & `ramoops` Gaps (`PA-08`, `PA-11`, `P1-03`) `[ADJUDICATED-GAP]`

- **Path Blacklist & Symlink Gaps (`PA-08` / `P1-02`) `[RESOLVED HF-03]`:** `sp16-fb-postcode.c#is_forbidden_target` and `sp16_ramoops.c#sp16_ramoops_is_forbidden_path` now block `gpiodrv` (`H-05`), `watchdog` (`INV-MS-WDG`), and `/sys/class/backlight/backlight*` (`INV-MS-BL`) plus existing targets; `O_NOFOLLOW` + `fstat()` `S_ISREG` enforced.
- **`uint64_t` Window Wraparound (`P1-03`) `[RESOLVED HF-03]`:** `sp16-ramoops-probe.c#check_dev_mem_window` now rejects `offset >= 0x50000000ULL` (`CWE-190`); non-JSON `--read` output escapes control characters (`CWE-117`).
- **Pre-Jump Offset `0` Collision & Warm-Reset Note (`PA-11`):** `sp16_write_ramoops_marker` writes the `SP16` marker at tail `0x4FFFF000` (and is non-fatal on `ioremap` `NULL` per `41a3187`). `[OBSERVED-HW-LIVE]` Pioneer `U-Boot 2009.08` relocates over `0x4FF00000` during warm `WDOG1` reset; evaluate `0x4F000000..0x4FEFFFFF` if cross-reset `pstore` retention is needed later.
- **Zero-UART `0x18000000` Virtual-UART Cache Rule:** Direct physical writes to `sp16_fb_paddr=0x18000000` require non-cacheable/`writecombine` mapping or explicit ARMv7 **L1 (`DCCMVAC`) + `dsb()` + PL310 L2 (`L2X0_CLEAN_LINE_PA`)** cache flushes so early freeze diagnostics stay visible on the LCD.

---

## 2. Initramfs PID 1 (`stage3_init.c`) & `/etc/sp16-init.sh` (`initramfs/init`)

### 2.1 Rootless CPIO & Console Recovery `[OBSERVED-CODE-VERIFIED]`

- `initramfs/build-initramfs.sh` compiles static/portable `stage3_init`, `sp16-fb-postcode`, `sp16-ramoops-probe`, and `sp16-rt-tune` out-of-tree and emits a rootless CPIO archive (`initramfs/init` installed as `/etc/sp16-init.sh`).
- `stage3_init.c#mount_early_filesystems` mounts `devtmpfs` on `/dev`, calls `reopen_console_stdio` to attach `/dev/console` onto FDs `0`/`1`/`2` with `_IONBF`, mounts `proc`, `sysfs`, `tmpfs` (`/run`), and `pstore` (`/sys/fs/pstore`), checks `sp16_mounts_have_rw_flash`, paints Band `4` via `paint_band4_if_available`, handles `sp16_qemu_smoke=1` cleanly (`SP16_QEMU_SMOKE_PASS`), and `execv("/bin/sh", ["/bin/sh", "/etc/sp16-init.sh", NULL])`.

### 2.2 Adjudicated Initramfs & SSH Operational Gaps (`PA-06`, `PA-07`, `P1-06`, `NEW-3b`) `[ADJUDICATED-GAP]`

| Finding | Sev | Exact Location | Adjudicated Defect & `HF-03` Fix |
| :--- | :---: | :--- | :--- |
| **`PA-06`** | `P1` | `stage3_init.c`; `build-initramfs.sh` | `[RESOLVED HF-03]` Creates `/dev/pts` + mounts `devpts`; provisions BusyBox `mount`/`poweroff`/`ls`/`dmesg`/`scp` applets and `/etc/dropbear/authorized_keys`; no silent skip of `/etc/sp16-init.sh`. |
| **`NEW-3b`** | `P2` | `kernel/build.sh`; `initramfs/build-initramfs.sh` | `[RESOLVED HF-03/HF-04]` `kernel/build.sh` forwards `SP16_ARM_BUSYBOX`/`SP16_ARM_DROPBEAR`/`SP16_ARM_KEYS` + out-of-tree `WORK_DIR`. |
| **`P1-06`** | `P1` | `stage3_init.c`; `initramfs/init` | `[RESOLVED HF-03]` Fail-closed `/proc/mounts` read; `ubi0:` prefixless match + `mmcblk1+`; paints Band `ERR` and halts on violation. |
| **`PA-07`** | `P1` | `initramfs/init` | `[RESOLVED HF-03 + 41a3187]` Strict IPv4 `NET_CIDR` validation; `6 s` bounded `eth0`/carrier wait + `SP16_NET_CARRIER: eth0 <0|1|unknown>` telemetry (`41a3187`); Dropbear `-s -g -j -k` (`-R` fallback if host key absent). |

---

## 3. RT Audio, VFPv3 & SMP Partitioning (`sp16_rt_guard.c`, `sp16-rt-tune.c`)

### 3.1 Implemented RT & Hardware Safety Primitives `[OBSERVED-CODE-VERIFIED]`

- **VFPv3 Denormal Elimination:** `sp16_fpscr_apply_fz_dn` sets `SP16_FPSCR_FZ | SP16_FPSCR_DN` (`0x03000000`, matching `FPSCR 0x63000010` requirement in `sp16-hal`).
- **Front-Panel RGB LED Clamp (`SPI-LED-CLAMP`):** `sp16_panel_clamp_rgb_frame` clamps `128 B` TX bytes `TX[1..96]` to `<= 74` (`0x4A`) and `TX[110]` dimmer to `[1..4]`.
- **Prophet-6 `DAC7811` Framing (`DAC7811-CLAMP`):** `sp16_dac7811_encode_word` clamps 12-bit codes to `[4..3276]` (`SP16_DAC7811_MIN..MAX`) and sets command nibble `0x1000 | clamped` (`SP16_DAC7811_CMD_WRITE`) for `6.12` `spidev` (`ecspi5`).
- **Wave 8 Prophet-6 `DAC7811` Helpers (`sp16_rt_guard.{h,c}`):** `sp16_dac7811_clamp_code` clamps raw codes to `[4..3276]` (`SP16_DAC7811_MIN_CODE..MAX_CODE`); `sp16_dac7811_encode_clamped_word` emits `0x1000 | clamped` (`SP16_DAC7811_CMD_WRITE_LOAD`); `sp16_dac7811_validate_slew_ms` enforces `>= 50 ms` slew (`SP16_DAC7811_SLEW_MIN_MS`); `sp16_dsf_validate_relay_gpio_state` enforces `ERR-11` (pin `133 = 0` unless factory-test unlocked); `sp16_dsf_is_forbidden_device_path` blacklist (`mtd`/`ubi`/`mmcblk0`/`subucom_spi0.0`/`ttymxc1`/`gpiodrv`/`watchdog`/`backlight*`); `sp16_dsf_apply_phase_negate` applies `180°` phase inversion (`-sample`, with `INT32_MIN` saturation).
- **Triple-SSI Slave-First Teardown (`RED-09`):** `sp16_ssi_validate_teardown_order` enforces exact `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p` ordering.
- **GPU & Latency Guards (`ERR-12`):** `sp16_modules_has_galcore` rejects `galcore` in `/proc/modules`; `sp16_rt_check_cyclictest_p99` enforces `p99 < 150 us`.

### 3.2 Wave 8 `sp16-dsf-probe` CLI (`initramfs/rt_audio/sp16-dsf-probe.c`) `[OBSERVED-CODE-VERIFIED]`

- **Install Path:** `initramfs/build-initramfs.sh` compiles `sp16_rt_guard.c` + `sp16-dsf-probe.c` (`-static -std=c99 -Wall -Wextra -Werror`) and installs the binary at `/usr/bin/sp16-dsf-probe`.
- **Modes:**
  - `--encode-code <N>`: prints `code=<clamped> word=0xXXXX` using `sp16_dac7811_clamp_code` + `sp16_dac7811_encode_clamped_word`.
  - `--write-sim <path> --code <N> [--slew-ms <M>]`: validates slew `>= 50 ms`, forbidden device path blacklist, opens with `O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK`, `fstat()` requires regular file or char device, writes 2-byte little-endian payload, `fsync()` on regular files; prints `WRITE_SIM_OK`.
  - `--check-relay <0|1> [--allow-factory-test]`: enforces `ERR-11` (pin `133 = 0` unless factory-test unlocked).
  - `--check-teardown <dev1,..,dev5>`: enforces `RED-09` slave-first order `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`.

### 3.3 `HAL-04` Core 3 IRQ Violation & CLI Scope Gaps (`PA-13`) `[ADJUDICATED-GAP]`

1. **Core 3 IRQ Affinity (`sp16_rt_guard.c`) `[RESOLVED HF-03]`:** `sp16_irq_affinity_mask_for_name` now routes `ssi`/`sdma` IRQs to Core 1 (`0x2`), keeping Core 3 (`0x8`) 0-IRQ for ForkJoin DSP worker threads (Core 2 `0x4` handles `ecspi`/`uart2`/`ehci`; Core 0 `0x1` handles general/FEC/IPU/DRM).
2. **Transient Self-Process `FPSCR` & Dry-Run Only (`sp16-rt-tune.c:292-299`):** `sp16-rt-tune` is not invoked from `stage3_init.c` or `initramfs/init`, `--verify-fpscr` reads/writes `FPSCR` only in its own exiting CLI process (`FPSCR` is per-thread), and `run_dry_run_interrupts` only prints recommendations without writing `/proc/irq/<n>/smp_affinity`.
3. **`HF-03` Required Remediation:** Update `sp16_irq_affinity_mask_for_name` (and `test_wave5_peripherals.py:455`) to route audio/SDMA IRQs to Core 1 (`0x2`) and leave Core 3 IRQ-free; add `--apply-irqs` mode in `sp16-rt-tune` and wire per-thread `sp16_fpscr_enable_current_thread()` directly into RT audio threads via `sp16-hal`.
