---
id: NEWKERNEL-ATLAS-03
title: "Zero-UART Diagnostics (fb_postcode / ramoops), Initramfs PID 1 & RT Audio/DSP Tuning"
domain: runtime-bringup
topic: zero-uart-diagnostics-initramfs-rt
status: active
verified_commit: 1b32ff5c92ff3360a607e303629e3fab96bdaa6a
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
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_ssi_validate_teardown_order
  - initramfs/rt_audio/sp16_rt_guard.c#sp16_modules_has_galcore
  - initramfs/rt_audio/sp16-rt-tune.c#run_dry_run_interrupts
  - initramfs/rt_audio/sp16-rt-tune.c#run_check_no_galcore
---

# 03 — Zero-UART Diagnostics (`fb_postcode` / `ramoops`), Initramfs PID 1 & RT Audio/DSP Tuning

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`)  
> **Governing Contracts:** [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`STAGE2-ZERO-UART-RUNBOOK.md`](../01-bringup/STAGE2-ZERO-UART-RUNBOOK.md) · [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](../01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md)  
> **HIL Readiness:** **NO-GO** until `HF-03` closes `PA-06`, `PA-07`, `PA-08`, `PA-13`, `P1-03`, `P1-06`, and `NEW-3b`.

---

## 1. Zero-UART Optical & Persistent DDR3 Telemetry

Production SP-16 hardware exposes no UART header. Bring-up observability relies on deterministic `800x480` RGB565 `/dev/fb0` horizontal bands (`128,000 B` each, stride `1600`, total `768,000 B`) paired with `WDOG1` (`60 s`) recovery and upper-DDR3 `ramoops` retention (`0x4FF00000..0x4FFFFFFF`, `1 MiB`).

### 1.1 `fb_postcode` Color & Geometry Contract `[OBSERVED-CODE-VERIFIED]`

| Enum (`sp16_fb_band`) | Color (RGB565) | Byte Offset (`128,000 B` band) | Pipeline Emitter | Runtime Status |
| :--- | :--- | :---: | :--- | :--- |
| `SP16_FB_BAND_0` (`0`) | Amber (`0xFC00`) | `0x00000` | `kexec_ram.ko` / `stub` | `[OBSERVED-CODE-VERIFIED]` Implemented (subject to `PA-15` order fix) |
| `SP16_FB_BAND_1` (`1`) | Cyan (`0x07FF`) | `0x1F400` | Early `6.12` arch boot | `[ADJUDICATED-GAP]` Unimplemented (`kernel/patches/series` empty, `PA-03b`) |
| `SP16_FB_BAND_2` (`2`) | Blue (`0x001F`) | `0x3E800` | `6.12` IRQ / clock init | `[ADJUDICATED-GAP]` Unimplemented (`PA-03b`) |
| `SP16_FB_BAND_3` (`3`) | Magenta (`0xF81F`) | `0x5DC00` | `6.12` driver / `fb0` probe | `[ADJUDICATED-GAP]` Unimplemented (`PA-03b`) |
| `SP16_FB_BAND_4` (`4`) | Yellow (`0xFFE0`) | `0x7D000` | `stage3_init` & `/etc/sp16-init.sh` | `[OBSERVED-CODE-VERIFIED]` Painted after `fb0` probe |
| `SP16_FB_BAND_5` (`5`) | Green (`0x07E0`) | `0x9C400` | `initramfs/init` after Dropbear | `[OBSERVED-CODE-VERIFIED]` Gated on Dropbear & keys (`PA-06`, `PA-07`) |
| `SP16_FB_BAND_ERR` (`6`) | Red (`0xF800`) | `0x9C400` | Fatal preflight / mount / init error | `[OBSERVED-CODE-VERIFIED]` Bounds-checked in `sp16_fb_paint_band` |

### 1.2 Diagnostic Path Safety & `ramoops` Gaps (`PA-08`, `PA-11`, `P1-03`) `[ADJUDICATED-GAP]`

- **Path Blacklist & Symlink Gaps (`PA-08` / `P1-02`):** `sp16-fb-postcode.c#is_forbidden_target` and `sp16_ramoops.c#sp16_ramoops_is_forbidden_path` block `mtd`, `ubi`, `mmcblk0`, `subucom_spi0.0`, and `ttymxc1`, **but omit `gpiodrv` (`H-05`), `watchdog` (`INV-MS-WDG`), and `/sys/class/backlight/backlight*` (`INV-MS-BL`)**. Neither `sp16-fb-postcode.c#run_paint_fb` / `run_paint_file` nor `sp16-ramoops-probe.c` passes `O_NOFOLLOW` or checks `S_ISREG(st.st_mode)` via `fstat()`.
- **`uint64_t` Window Wraparound (`P1-03`):** `sp16-ramoops-probe.c#check_dev_mem_window` checks `offset < 0x4FF00000ULL`, `len > (0x50000000ULL - offset)`, and `end > 0x50000000ULL`, **omitting `if (offset >= 0x50000000ULL) return -EINVAL;`**. A 64-bit input such as `0xFFFFFFFFFFFFFFF0ULL` with `len = 32` underflows `0x50000000ULL - offset` and wraps `end` to `0x10`, bypassing the window check (`CWE-190`). Non-JSON `--read` output also prints raw `payload=%s` without control-character escaping (`CWE-117`).
- **Pre-Jump Offset `0` Collision (`PA-11`):** `sp16_ramoops_record_hdr` (`32 B`, `SP16` magic `0x53503136U`, IEEE CRC-32 `sp16_ramoops_crc32`) collides with Linux `6.12` `ramoops` `record-size = <0x20000>` slot `0` at `0x4FF00000`.

---

## 2. Initramfs PID 1 (`stage3_init.c`) & `/etc/sp16-init.sh` (`initramfs/init`)

### 2.1 Rootless CPIO & Console Recovery `[OBSERVED-CODE-VERIFIED]`

- `initramfs/build-initramfs.sh` compiles static/portable `stage3_init`, `sp16-fb-postcode`, `sp16-ramoops-probe`, and `sp16-rt-tune` out-of-tree and emits a rootless CPIO archive (`initramfs/init` installed as `/etc/sp16-init.sh`).
- `stage3_init.c#mount_early_filesystems` mounts `devtmpfs` on `/dev`, calls `reopen_console_stdio` to attach `/dev/console` onto FDs `0`/`1`/`2` with `_IONBF`, mounts `proc`, `sysfs`, `tmpfs` (`/run`), and `pstore` (`/sys/fs/pstore`), checks `sp16_mounts_have_rw_flash`, paints Band `4` via `paint_band4_if_available`, handles `sp16_qemu_smoke=1` cleanly (`SP16_QEMU_SMOKE_PASS`), and `execv("/bin/sh", ["/bin/sh", "/etc/sp16-init.sh", NULL])`.

### 2.2 Adjudicated Initramfs & SSH Operational Gaps (`PA-06`, `PA-07`, `P1-06`, `NEW-3b`) `[ADJUDICATED-GAP]`

| Finding | Sev | Exact Location | Adjudicated Defect & `HF-03` Fix |
| :--- | :---: | :--- | :--- |
| **`PA-06`** | `P1` | `stage3_init.c:264-277,416`; `build-initramfs.sh:109-128` | Never creates `/dev/pts` or mounts `devpts` (Dropbear PTY fails); omits BusyBox `mount`, `poweroff`, `ls`, `dmesg`, `scp` applets; never provisions `/etc/dropbear/authorized_keys`; `stage3_init.c:416` silently skips `/etc/sp16-init.sh` if `/bin/sh` is missing instead of signaling Band `ERR`. |
| **`NEW-3b`** | `P2` | `kernel/build.sh`; `initramfs/build-initramfs.sh:109` | `kernel/build.sh` fails to pass `SP16_ARM_BUSYBOX` / `SP16_ARM_DROPBEAR` into `build-initramfs.sh`, yielding default builds with no `/bin/sh`. |
| **`P1-06`** | `P1` | `stage3_init.c:39-63,383-391,425-432`; `initramfs/init:29-54` | Sets `zero_flash_bad = 0` (`SP16_ZERO_FLASH_OK`) when `/proc/mounts` is unreadable/truncated (fail-open); `is_flash_dev_node` requires `/dev/` prefix, missing `ubi0:data` (`ubifs`) and `mmcblk1+`; sleeps forever on violation instead of painting Band `ERR` and halting. |
| **`PA-07`** | `P1` | `initramfs/init:97-124` | `NET_CIDR` check `[!0-9./]` accepts malformed IPv4/CIDR strings (`ip addr add ... \|\| true`), emits `SP16_NET_UP` (`169.254.16.16/16` fallback or `${SP16_IP}`) without polling `/sys/class/net/eth0/carrier`, and launches `dropbear -s -g -R` with ephemeral `-R` host keys (no pinned host key / fingerprint display, no `-j -k` forwarding lock, silent `\|\| true` on key `cp`/`chmod`). |

---

## 3. RT Audio, VFPv3 & SMP Partitioning (`sp16_rt_guard.c`, `sp16-rt-tune.c`)

### 3.1 Implemented RT & Hardware Safety Primitives `[OBSERVED-CODE-VERIFIED]`

- **VFPv3 Denormal Elimination:** `sp16_fpscr_apply_fz_dn` sets `SP16_FPSCR_FZ | SP16_FPSCR_DN` (`0x03000000`, matching `FPSCR 0x63000010` requirement in `sp16-hal`).
- **Front-Panel RGB LED Clamp (`SPI-LED-CLAMP`):** `sp16_panel_clamp_rgb_frame` clamps `128 B` TX bytes `TX[1..96]` to `<= 74` (`0x4A`) and `TX[110]` dimmer to `[1..4]`.
- **Prophet-6 `DAC7811` Framing (`DAC7811-CLAMP`):** `sp16_dac7811_encode_word` clamps 12-bit codes to `[4..3276]` (`SP16_DAC7811_MIN..MAX`) and sets command nibble `0x1000 | clamped` (`SP16_DAC7811_CMD_WRITE`) for `6.12` `spidev` (`ecspi5`).
- **Triple-SSI Slave-First Teardown (`RED-09`):** `sp16_ssi_validate_teardown_order` enforces exact `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p` ordering.
- **GPU & Latency Guards (`ERR-12`):** `sp16_modules_has_galcore` rejects `galcore` in `/proc/modules`; `sp16_rt_check_cyclictest_p99` enforces `p99 < 150 us`.

### 3.2 `HAL-04` Core 3 IRQ Violation & CLI Scope Gaps (`PA-13`) `[ADJUDICATED-GAP]`

1. **Core 3 IRQ Affinity Violation (`sp16_rt_guard.c:77-101`):** `sp16_irq_affinity_mask_for_name` currently matches `ssi`, `audmux`, `audio`, `ak4458` against `core3_names[]` and returns `SP16_IRQ_MASK_CORE3` (`0x8`), which `tests/test_wave5_peripherals.py:455` also asserts. This directly contradicts `sp16-hal` `HAL-04`: **Core 3 MUST remain `0-IRQ` for ForkJoin DSP worker threads; Core 1 (`0x2`) handles SDMA audio DMA; Core 2 (`0x4`) handles `ecspi`/`uart2`/`ehci`; Core 0 (`0x1`) handles general/FEC/IPU/DRM.**
2. **Transient Self-Process `FPSCR` & Dry-Run Only (`sp16-rt-tune.c:292-299`):** `sp16-rt-tune` is not invoked from `stage3_init.c` or `initramfs/init`, `--verify-fpscr` reads/writes `FPSCR` only in its own exiting CLI process (`FPSCR` is per-thread), and `run_dry_run_interrupts` only prints recommendations without writing `/proc/irq/<n>/smp_affinity`.
3. **`HF-03` Required Remediation:** Update `sp16_irq_affinity_mask_for_name` (and `test_wave5_peripherals.py:455`) to route audio/SDMA IRQs to Core 1 (`0x2`) and leave Core 3 IRQ-free; add `--apply-irqs` mode in `sp16-rt-tune` and wire per-thread `sp16_fpscr_enable_current_thread()` directly into RT audio threads via `sp16-hal`.
