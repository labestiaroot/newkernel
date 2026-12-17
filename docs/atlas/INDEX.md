---
id: NEWKERNEL-ATLAS-INDEX
title: "TORAIZ SP-16 NewKernel Architecture Atlas — Master Navigation & Telemetry Ledger"
domain: architecture
topic: atlas-index
status: active
verified_commit: 0f2e6a9320ad7117d32c5ca95f37c46b96463e35
code_anchors:
  - craftsman.config.json
  - bootmenu-app/app.ini
  - bootmenu-app/launch-kernel.sh
  - loader/kexec_ram.c#sp16_kexec_execute_handoff
  - stub/kexec_trampoline.S
  - kernel/dts/imx6q-toraiz-sp16.dts
  - kernel/configs/sp16.config
  - initramfs/stage3_init.c#run_pid1_init
  - tests/run-all.sh
---

# TORAIZ SP-16 `newkernel` Architecture Atlas (`v1.0.0`)

> **Repository Baseline:** `labestiaroot/newkernel` (`main` @ `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b`, tag `v1.0.0`, `GPL-2.0-only`, `INV-FW-03` Clean-Room)  
> **Target Silicon:** Pioneer DJ TORAIZ SP-16 (`DWX3864 MAIN ASSY`, NXP `MCIMX6Q5EYM10AD` i.MX6Quad, `1 GiB` DDR3 `0x10000000..0x4FFFFFFF`)  
> **Stock Firmware Baseline:** `Linux 3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` (`VMSPLIT_2G`, `PL310` L2, `galcore`, `bootmenu 1.3.0`)  
> **Mainline Target:** `Linux 6.12.120` LTS (`ARMv7`, `imx_v7_defconfig` + `sp16.config`, `etnaviv` DRM/KMS, embedded `initramfs`)  
> **Adjudication Status:** Host/QEMU/CI `v1.0.0` baseline verified; **`HF-01..HF-04` RESOLVED** at `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b`; Wave 8 (Triple-SSI ASoC, `ak4452` codec, DTS GPIOs `PA-03a`/`PA-10`/`PA-18`, `sp16-dsf-probe`) RESOLVED at `0b327b573c299746508813449958282fbfe1d42c`; retained open roadmap gaps: physical SP-16 HIL bring-up (Wave 7), `sp16-hal` linux612 backend (Wave 9), and future Go-Public clean mirror (`P0-01` `refs/pull/1/head`, `PRIVATE` retained). **Physical SP-16 HIL = NO-GO** and **Existing `origin` Go-Public = NO-GO (`PRIVATE` retained)** until HIL bring-up and clean mirror land.

---

## 1. End-to-End Strategy A Boot & Ring-0 Replacement Architecture

`newkernel` replaces the stock `3.0.101` kernel solely in volatile DDR3 (`ZERO-FLASH`) via a FAT32 USB stick (`apps/live-kernel/`). Unplugging the USB stick and power-cycling restores unmodified stock firmware.

```mermaid
flowchart TD
    USB["FAT32 USB Stick (apps/live-kernel/)"] --> BM["bootmenu 1.3.0 (autoexec.bin + app.ini)"]
    BM --> SH["launch-kernel.sh (Preflight + 64m/128m tmpfs + RO Remount + cpu_down 1..3)"]
    SH --> KO["kexec_ram.ko (L1 params / L2 /proc/kexec_ram/* + WDOG1 + Band 0 + PL310 off)"]
    KO --> STUB["stub/kexec_trampoline.S (1:1 VA==PA, SCTLR.M|C|I=0, Chunk Copy, r0/r1/r2)"]
    STUB --> K612["Linux 6.12.120 zImage-sp16-dtb (Appended DTB + Embedded Initramfs)"]
    K612 --> PID1["stage3_init.c PID 1 (devtmpfs/proc/sys/pstore + ZERO-FLASH + Band 4)"]
    PID1 --> USR["/etc/sp16-init.sh (eth0 LAN8720A + Dropbear SSH + sp16-rt-tune + Band 5)"]
```

### Verified vs. HIL-Pending Truth Table

| Layer / Stage | Implementation Status `[OBSERVED-CODE-VERIFIED]` | Hardware / Runtime Truth `[OBSERVED-HW-LIVE]` / `[ADJUDICATED-GAP]` |
| :--- | :--- | :--- |
| **Stock Kbuild & ABI (`stock-kbuild/`)** | `Module.symvers` (`5,099` CRCs), `15/15` stock `.ko` parity, `hello_probe.ko` exact `vermagic` | `[OBSERVED-CODE-VERIFIED]` ABI parity certified; `build-symvers.sh` defaults `WORK_DIR` inside `C:\` unless overridden (`PA-17`). |
| **`bootmenu` Launcher (`bootmenu-app/`)** | `BOOTMENU_UNIT=sp16` gate, `SIGKILL`-safe `EP085_Main_R` `SIGTERM`, RO remount, `cpu1..3` offline | `[RESOLVED HF-01]` Fail-closed `SHA256SUMS.txt` + `bootmenu` kill + `TX[102]=1` `Trap C` + FDs `>=3` + multi-token `cmdline` + `128m` tmpfs + watchdog abort; `sp16_fb_paddr` forwarded (`PB-02`, `PB-03`, `PB-10`, `NEW-3a` RESOLVED). |
| **Ring-0 Loader & Stub (`loader/`, `stub/`)** | Stackless `<= 4 KiB` ARMv7 trampoline (`0x53503136`), DDR3 collision relocation, `WDOG1` arming | `[RESOLVED HF-01]` FDT v17 validation + `sp16_fdt_patch_chosen()` (`/chosen` bootargs + initrd); `setup_mm_for_reboot(0)` -> final `cpu_v7_proc_fin` + PL310 + L1 D-cache clean (`DCCISW`) + GIC mask in `stub/kexec_trampoline.S` (`328 B`, `0` relocs); `ramoops` tail `0x4FFFF000` (`PA-01`, `PA-02`, `PA-11` RESOLVED). |
| **Mainline Kernel & DTS (`kernel/`)** | `linux-6.12.120` SHA-256 lock, `QRT-ERR-01/02`, `ERR-05/11`, `anaclk1`, `PFUZE100` `i2c2` | `[RESOLVED HF-02 + Wave 8]` Internal 8 GB eMMC (`&usdhc3`, `mmc0` alias) intentionally `status = okay` (dead read-only; removed) for internal user sample/project storage while `&gpmi` disabled + `!CONFIG_MTD` (ZERO-FLASH); backlight renamed `pwm_backlight: pwm-backlight` (`INV-MS-BL`) + `panel_cwx4352` (`panel-lvds`, `jeida-18`) + `CONFIG_DRM_PANEL_LVDS=y`; `&reg_vdd3p0` bound to `vgen6_reg`; honest vanilla `6.12.120` RT baseline (`PREEMPT` + `IRQ_FORCED_THREADING` + `nohz_full=3 rcu_nocbs=3`, `preemptRt=false` in `upstream-ref.lock.json`); Wave 8 Triple-SSI ASoC RESOLVED: `ak4452@12/@13`, `ak5386_in/dsf`, `audmux` 6 ports, `sound_sp16` 3 dai-links, `PLL4_AUDIO` via `anaclk1`, `GPIO7_IO12` CLK_CONT, `ecspi1` XREADY1/2, `ecspi3` GPIO4_IO25/28, `uart2` serial-midi 31250 + MIDI_PASS, `usbh1` OC GPIO4_IO14, `CONFIG_SND_SOC_AK5386=y`, ak4452 patch (`PA-03a`, `PA-10`, `PA-18` RESOLVED). |
| **Initramfs & RT Runtime (`initramfs/`)** | `stage3_init` console reopen, `fb_postcode` (`800x480`), `ramoops` CRC32, `sp16_rt_guard`, `sp16-dsf-probe` | `[RESOLVED HF-03 + Wave 8]` `gpiodrv`/`watchdog`/`backlight*` blacklists + `O_NOFOLLOW` + `fstat()` in `sp16-fb-postcode` & `sp16-ramoops-probe`; `CWE-190` `uint64_t` wraparound fix + control-char escaping; fail-closed `/proc/mounts` + `ubi0:` match + `/dev/pts` `devpts` + strict IPv4 `NET_CIDR` + bounded `eth0`/carrier wait + Dropbear `-s -g -j -k`; HAL-04 Core 1 (`0x2`) `ssi`/`sdma` IRQ affinity keeping Core 3 0-IRQ DSP (`PA-06`, `PA-07`, `PA-08`, `PA-13`, `P1-03`, `P1-06`, `NEW-3b` RESOLVED); Wave 8 `sp16-dsf-probe` CLI at `/usr/bin/sp16-dsf-probe` (DAC7811 clamp/encode/slew, ERR-11 relay, RED-09 teardown, forbidden-path blacklist). |
| **QA, Clean-Room & CI/CD (`tests/`, `tools/`, `.github/`)** | `20/20` GHA SHA-pinned, `2/2` Docker digests, `check-cleanroom.py` `exit 0` on `HEAD` & `out/` | `[RESOLVED HF-04]` Studio-Grade CI (`.github/workflows/ci.yml`: concurrency, fast-fail `needs: [lint, cleanroom]`, cached `3.0.101` headers, relocatable `6.12` ccache, gcc+clang ASan/UBSan sanitizers matrix, artifact-verify running `tests/run-all.sh` on live `out/*`, 2-boot `qemu-smoke`); `ci-images.yml` GHCR native docker build; `nightly-hardening.yml`; `stage-usb.ps1` excludes `SHA256SUMS.txt` + `-Force` + dest reparse + hash parity; armhf Dockerfile; structured YAML tests replacing `PB-05` static string test; `PB-01`/`PB-04`/`PB-05`/`PB-06`/`PB-07`/`PB-09`/`PB-11`/`PB-12` RESOLVED. Retained: `P0-01` Go-Public clean mirror. |

---

## 2. Document Catalog & Epistemic Legend

### 2.1 Atlas Files

| Document | ID | Domain / Topic | Scope |
| :--- | :--- | :--- | :--- |
| [`01-stock-kbuild-loader-and-trampoline.md`](./01-stock-kbuild-loader-and-trampoline.md) | `NEWKERNEL-ATLAS-01` | `boot-handoff` / `stock-kbuild-loader-trampoline` | `3.0.101` ABI extraction, `bootmenu-app/`, `kexec_ram.ko` `L1`/`L2` & Ring-0 teardown, `stub/kexec_trampoline.S` |
| [`02-mainline-kernel-dts-and-hardware-map.md`](./02-mainline-kernel-dts-and-hardware-map.md) | `NEWKERNEL-ATLAS-02` | `mainline-kernel` / `linux612-dts-and-sp16hal-alignment` | Linux `6.12.120` build, `sp16.config`, `imx6q-toraiz-sp16.dts` vs `QRT1001`/`Megasonda`, `sp16-hal` 6.12 contract |
| [`03-zero-uart-initramfs-and-rt-runtime.md`](./03-zero-uart-initramfs-and-rt-runtime.md) | `NEWKERNEL-ATLAS-03` | `runtime-bringup` / `zero-uart-diagnostics-initramfs-rt` | `fb_postcode`, `ramoops` `0x4FF00000`, `stage3_init` PID 1, `/etc/sp16-init.sh`, `sp16_rt_guard` & `HAL-04` |
| [`04-tooling-ci-security-and-qa-matrix.md`](./04-tooling-ci-security-and-qa-matrix.md) | `NEWKERNEL-ATLAS-04` | `qa-governance` / `tooling-ci-cleanroom-and-wave-tests` | `craftsman.config.json`, `INV-FW-03`, `stage-usb.ps1`, Dockerfiles, GH Actions, Wave 0..6 tests & Go-Public blockers |
| [`newkernel-atlas-index.json`](./newkernel-atlas-index.json) | `schemaVersion: 1.0.0` | Machine-readable Atlas Contract | Canonical JSON catalog, module inventory, safety invariants, adjudication tallies, `sp16-hal` alignment & gaps |

### 2.2 Epistemic Tagging Legend

- `[OBSERVED-CODE-VERIFIED]`: Directly confirmed in `projects/newkernel` source, `code-atlas.json` (`26` files, `281` symbols), `linux-6.12.120` kernel source, or live tool execution at commit `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b`.
- `[OBSERVED-HW-LIVE]`: Grounded in `sp16-atlas` Layer 1 live hardware telemetry (`Megasonda` `45/46`, `--dsi-probe v2`, live `fb0`/`AK4458`/`PFUZE100` measurements).
- `[OBSERVED-SCHEMATIC]`: Grounded in `QRT1001` schematic & BOM truth (`14` PCBs, `97` BOM entries, `20` `CN*` connectors).
- `[ADJUDICATED-GAP]`: Verified defect, omission, or drift adjudicated across Tier S Architecture/Security reviews and Pass 2A/2B audits, mapped to `HF-01..HF-04`.

---

## 3. Master Adjudicated Findings Ledger (`PA-01..18`, `PB-01..13`, `NEW-1..3` -> `HF-01..04`)

### 3.1 Pass 2A Findings — Kernel, Loader, Stub, DTS, Initramfs & Silicon (`18/18` Confirmed)

| ID | Sev | Location & Symbol | Adjudicated Defect | Hotfix |
| :--- | :---: | :--- | :--- | :---: |
| `PA-01` | `P0` | `loader/kexec_ram.c#sp16_kexec_execute_handoff` (`L830-835`) | Never injects `cmdline` (`sp16_fb_paddr=`) or `initrd` into FDT `/chosen` or ATAGS; `r2=0` skips `CONFIG_ARM_ATAG_DTB_COMPAT` patching | `HF-01` |
| `PA-02` | `P0` | `loader/kexec_ram.c:645-660`, `stub/kexec_trampoline.S:31-45` | `outer_disable()` runs before `setup_mm_for_reboot(0)`; omits `cpu_v7_proc_fin`, bus-master DMA/GIC quiesce & L1 D-cache clean before `SCTLR.C=0` | `HF-01` |
| `PA-03` | `P0` | `kernel/dts/imx6q-toraiz-sp16.dts:186-201,371-381`, `kernel/patches/series` | (a) Omits `ak4452@12/@13`, `AUDMUX` routing, `anaclk1`/`GPIO7_IO12`, ASoC card; (b) empty `series` + no `simple-framebuffer` (Bands `1..3` blind) | `HF-02` |
| `PA-04` | `P1` | `kernel/configs/sp16.config:13` | `CONFIG_PREEMPT=y` instead of `CONFIG_PREEMPT_RT=y`; `CONFIG_NO_HZ_FULL=y` enabled without `nohz_full=`/`rcu_nocbs=` bootargs | `HF-02` |
| `PA-05` | `P1` | `kernel/dts/imx6q-toraiz-sp16.dts:402-410` (`&usdhc3`) | `read-only;` is NOT parsed by Linux `6.12.120` `mmc_of_parse()`, leaving `8 GB` eMMC `/dev/mmcblk0` RW at block layer (`ZERO-FLASH` hazard) | `HF-02` |
| `PA-06` | `P1` | `initramfs/stage3_init.c:264-277,416`, `build-initramfs.sh:109-128` | Missing `/dev/pts` `devpts` mount, BusyBox `mount`/`poweroff` applets, `authorized_keys` staging & silent `/bin/sh` skip | `HF-03` |
| `PA-07` | `P1` | `initramfs/init:104-124` | Configures `eth0` & emits `SP16_NET_UP` / Band `5` without waiting for `/sys/class/net/eth0/carrier` link-up | `HF-03` |
| `PA-08` | `P1` | `sp16-fb-postcode.c`, `sp16_ramoops.c`, `kexec_validate.c` | Path blacklists omit `gpiodrv` (`H-05`), `watchdog` (`INV-MS-WDG`), `/sys/class/backlight/backlight*` (`INV-MS-BL`); CLIs lack `O_NOFOLLOW`/`S_ISREG` | `HF-03` |
| `PA-09` | `P2` | `kernel/dts/imx6q-toraiz-sp16.dts:319-343` (`&ldb`) | Legacy inline `display-timings` without `panel-lvds` (`CONFIG_DRM_PANEL_LVDS`) and `backlight` phandle (decoupled DPMS/backlight) | `HF-02` |
| `PA-10` | `P2` | `kernel/dts/imx6q-toraiz-sp16.dts` (`ecspi1`, `ecspi3`, `uart2`) | Omits `GPIO4_IO25/28` (`ecspi3`), `GPIO5_IO30/31` `XREADY1/2` (`ecspi1`), and `GPIO1_IO05 MIDI_PASS` + `serdev` (`uart2`) | `HF-02` |
| `PA-11` | `P2` | `loader/kexec_ram.c#sp16_write_ramoops_marker`, `dts:42` | `ioremap` on Normal cacheable DDR3 `0x4FF00000` (ARMv7 attribute alias) and collides at offset `0` with `ramoops` `record` zone `0` | `HF-02` |
| `PA-12` | `P2` | `loader/kexec_ram.c:1050,1129,1149` | `sp16_proc_staging_write` rejects `<64 B`/`<40 B` initial chunks; `mutex_trylock` causes transient `-EBUSY` vs `status` reads | `HF-01` |
| `PA-13` | `P2` | `initramfs/rt_audio/sp16_rt_guard.c:79-81`, `sp16-rt-tune.c` | Routes `ssi` IRQs to Core 3 (`0x8`), violating `HAL-04` (Core 3 is 0-IRQ DSP); `sp16-rt-tune` mutates only self `FPSCR` and dry-runs only | `HF-03` |
| `PA-14` | `P2` | `loader/kexec_ram.c:371-405` | `SP16_MAX_HOLD_PAGES` (`16,384`) is unscaled by `order` (up to `order=6`), risking OOM under `1 GiB` RAM fragmentation | `HF-01` |
| `PA-15` | `P3` | `loader/kexec_ram.c:489-510` | Assigns `*out_fb_paddr` and `sp16_fb_paddr=` before checking `800x480@16bpp` geometry (`L499-504`) | `HF-01` |
| `PA-16` | `P3` | `loader/hello_probe/Makefile:3` | Hardcodes stale `KDIR ?= ../../work/linux-3.0.101` inside `C:\` tree instead of `$SP16_WORK_DIR/src/linux-3.0.101` | `HF-04` |
| `PA-17` | `P3` | `kernel/build.sh`, `build-symvers.sh`, `build-loader.sh`, `build-initramfs.sh` | Build scripts default `WORK_DIR` inside repo unless overridden, risking `wsl2-d-drive-build-policy.md` violation | `HF-04` |
| `PA-18` | `P3` | `kernel/dts/imx6q-toraiz-sp16.dts:398` (`&usbh1`) | Uses `disable-over-current;` instead of wiring `IC502 TPS2557DRB` `GPIO4_IO14` (`USBPWR_OC`) | `HF-02` |

### 3.2 Pass 2B Findings — Governance, Security, Tooling, CI/CD & Tests (`13` Confirmed, `1` Elevated)

| ID | Sev | Location & Symbol | Adjudicated Defect | Hotfix |
| :--- | :---: | :--- | :--- | :---: |
| `PB-01` | `P0` | `tests/test_wave0_gates.py:305` vs `craftsman.config.json:2` | **Live suite failure:** asserts `0.4.1` while `craftsman.config.json` is `0.5.0` | `HF-04` |
| `PB-02` | `P1` | `bootmenu-app/launch-kernel.sh:289,293` | Omits `bootmenu` from `killall` and omits `TX[102]=1` HardMute (`Trap C`) prior to stopping daemons | `HF-01` |
| `PB-03` | `P1` | `bootmenu-app/launch-kernel.sh:332` *(Elevated `P2 -> P1`)* | Unquoted multi-word `"cmdline=$CMDLINE"` breaks BusyBox `insmod` `parse_args()` when `>1` token is passed | `HF-01` |
| `PB-04` | `P1` | `.github/workflows/release.yml:53-60,166` | Skips `attest-build-provenance` on private repos; omits `.spdx.json`/`SHA256SUMS` attestation, `qemu-smoke.sh`, and `check-markdown-links.py` | `HF-04` |
| `PB-05` | `P1` | `tests/test_wave6_release_and_security.py:87-120` | Static string matching (`assertIn` on raw YAML) violates `forbidStaticStringTests: true` | `HF-04` |
| `PB-06` | `P1` | `craftsman.config.json:2,43` vs `WAVE6-CERTIFICATION-REPORT.md` | Version `0.5.0` vs Studio `0.5.2`, `opencodeOffload` omitted, `lines: 95` vs `87.44%` measured Python `trace` coverage | `HF-04` |
| `PB-07` | `P2` | `docs/00-inception/*`, `docs/01-bringup/*`, `docs/02-qa/*` | `8` docs fail `docs-truth-auditor.js` (`INVALID_DOC_STATUS` due to multi-word status strings) | `HF-04` |
| `PB-08` | `P2` | `tests/test_wave4_mainline.py:577` & `*_when_present` tests | Hardcodes `C:\` `work/` path and uses `6` silent `if ...is_file():` no-ops in CI `tests` job | `HF-04` |
| `PB-09` | `P2` | `tools/stage-usb.ps1` | Self-hashes existing `SHA256SUMS.txt`, omits `-Force` on file enum, omits destination reparse check & `bootmenu-app/` bundling | `HF-04` |
| `PB-10` | `P2/P3` | `bootmenu-app/launch-kernel.sh:99-136,230,255,286` | Fail-open `SHA256SUMS.txt` (`L230`), FDs `3..9` only (`L286`), stacked `is_mounted_rw`, warn-only watchdog, `64m` vs `128m` `tmpfs` | `HF-01` |
| `PB-11` | `P2` | `.github/workflows/{ci,hil}.yml`, `toolchain/mainline-6.12/Dockerfile` | `ci.yml` excludes `initramfs/init` from shellcheck; `hil.yml` is a stub; Dockerfile sets `arm-linux-gnueabi-` instead of `armhf` | `HF-04` |
| `PB-12` | `P2/P3` | `tools/check-cleanroom.py#scan_tree`, `tools/changelog.py` | `SKIP_DIRS` deep-match, UTF-16/keyfile gaps, dead `ALLOWED_IP_PREFIXES`; `changelog.py` lacks full Keep a Changelog `1.1.0` check | `HF-04` |
| `PB-13` | `P2` | `docs/FILE-MAP.md`, `SPEC-TO-TEST-MATRIX.md`, `knowledge-vault/_index.md`, `tests/README.md` | Stale inventories, `extract-symvers.py` typo, missing `03-architecture-decisions/` dir | `HF-04` |

### 3.3 New Silicon, `sp16-hal` & Pipeline Findings (`NEW-1..3`) + Security/Go-Public Blockers

| ID | Sev | Location & Symbol | Adjudicated Defect | Hotfix |
| :--- | :---: | :--- | :--- | :---: |
| `NEW-1` | `P1` | `kernel/dts/imx6q-toraiz-sp16.dts:57-62`; `projects/sp16-hal/src/` | `backlight: backlight` creates `/sys/class/backlight/backlight/` colliding with `sp16-hal` `INV-MS-BL` (`-16`); `sp16-hal` lacks Linux 6.12 backend (`libgpiod` v2, `spidev`, `etnaviv` GBM, `0x1000\|code` `DAC7811`) | `HF-02` / `HF-03` |
| `NEW-2` | `P2` | `kernel/dts/imx6q-toraiz-sp16.dts:363-369` (`PFUZE100`) | Binds `reg_vdd1p1`/`reg_vdd2p5` to `vgen5_reg`, omits `&reg_vdd3p0` (`vgen6_reg`), leaves `SW1AB`/`SW1C` unconstrained (`0.3..1.875 V`) | `HF-02` |
| `NEW-3` | `P2` | `launch-kernel.sh:272`; `kernel/build.sh`; `build-initramfs.sh:109` | (a) Discards `fb_out` instead of forwarding `sp16_fb_paddr=`; (b) `kernel/build.sh` fails to pass `SP16_ARM_BUSYBOX`/`DROPBEAR` (`stage3_init` skips `/etc/sp16-init.sh` silently) | `HF-01` / `HF-03` |
| `P0-01` | `P0` | GitHub `origin` `refs/pull/1/head` (`9e76650f9301`) | Server-managed `refs/pull/1/head` keeps `85` `host-user-path` leaks in Kbuild `.cmd` files reachable (**Go-Public Blocker**) | `HF-04` |
| `P1-03` | `P1` | `initramfs/ramoops/sp16-ramoops-probe.c:96-112` | `check_dev_mem_window` omits `offset >= 0x50000000ULL`, allowing `uint64_t` wraparound (`0xFFFFFFFFFFFFFFF0 + 32 -> 0x10`) | `HF-03` |
| `P1-06` | `P1` | `initramfs/stage3_init.c:39-63,383-391,425-432`, `initramfs/init:29-54` | Fail-open `/proc/mounts` read (`zero_flash_bad = 0`), misses `ubi0:` prefixless mounts & `mmcblk1+`, sleeps instead of Band `ERR` on violation | `HF-03` |

---

## 4. `sp16-hal` (`Layer 2`) vs. `newkernel` (`Linux 6.12`) Alignment Summary

`sp16-hal` (`projects/sp16-hal/hal-contract.json`, `144` C11 functions, `10` C++20 wrappers, `17` ioctls, `27` devices, `45` HAL requirements) currently targets stock `3.0.101` interfaces under `src/imx6/`. Bridging `newkernel` onto `sp16-hal` requires a `linux612` backend behind `sp16_io_ops_t` without relaxing `3.0.101` safety invariants:

| `sp16-hal` Subsystem | Stock `3.0.101` Interface | Mainline `6.12.120` Target (`newkernel`) | Required Alignment Action |
| :--- | :--- | :--- | :--- |
| **`01` RT/SMP** (`HAL-01..05`) | Softfp `<= GLIBC_2.13`, `MCL_CURRENT`, `FPSCR 0x63000010` | `PREEMPT_RT` + vDSO + Core 1 SDMA / Core 2 SPI / Core 3 0-IRQ DSP | Fix `sp16_rt_guard.c#sp16_irq_affinity_mask_for_name` (`ssi` off Core 3); enable `CONFIG_PREEMPT_RT=y` + `nohz_full=3` |
| **`03` GPIO/BL/WDG** (`HAL-10..12`) | `/dev/gpiodrv` `O_WRONLY`, `/dev/backlight` `156:0`, `pwm-backlight.1`, `/dev/watchdog` blocked | `GPIO_CDEV` (`/dev/gpiochip*`, `libgpiod` v2), DTS `backlight` node (`NEW-1`!) | Rename DTS node `pwm_backlight: pwm-backlight` (`INV-MS-BL`); implement `libgpiod` v2 shadow keeping `ERR-11` (`pin 133=0`) |
| **`04/05` Panel & Strip SPI** (`HAL-13..17`) | `/dev/subucom_spi0.1` (`153:1`), `/dev/cdc_spi2.0` (`152:0`) timer ioctls (`!= 0x40017006`) | `ecspi1`/`ecspi3` `spidev` + DT GPIOs (`XREADY1/2`, `cdc_int`, `cdc_pcon` missing `PA-10`) | Wire missing DT GPIOs; implement userspace `3 ms` timer + `spidev` preserving `Trap A/B/C` & `SPI-LED-CLAMP` (`0..74`) |
| **`06` Display & GPU** (`HAL-18..20`) | `/dev/fb0` `800x480`, `galcore.ko` `SZ_16M` `-fb` `dlopen` | `imx-drm` + `DRM_ETNAVIV` + `panel-lvds` + `simple-framebuffer` | Bridge `sp16_fb_paddr=` via `simple-framebuffer`; add `etnaviv` KMS/GBM backend in `sp16-hal` |
| **`07/08` Audio & Prophet-6** (`HAL-21..29`) | `ak4458`/`ak4452` Triple-SSI, `/dev/dac_spi4.0` (`0x0000 \| code`) | Missing Triple-SSI DTS/ASoC (`PA-03a`); `ecspi5` `spidev` needs `0x1000 \| code` | Add `ak4452@12/@13`, `audmux`, `anaclk1`/`GPIO7_IO12`, ASoC card; unify `DAC7811` framing in `sp16_io_ops_t` |
| **`09/10/11` MIDI, Net & Kexec** (`HAL-30..44`) | `uart2` `/dev/din_midi` (`155:0`), `eth0`, `kexec_ram.ko` | `uart2` (`MIDI_PASS` missing `PA-10`), `fec` `LAN8720A`, `usdhc3` (`PA-05`) | Wire `MIDI_PASS` + serdev; disable/protect `usdhc3`; fix `kexec_ram.c` `/chosen` + DMA/PL310 handoff |

---

## 5. Cross-Document Navigation

- Wave 0 Contracts & ADRs: [`PRD.md`](../00-inception/PRD.md) · [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md)
- Bring-Up & QA Reports: [`ROADMAP.md`](../ROADMAP.md) · [`FILE-MAP.md`](../FILE-MAP.md) · [`WAVE6-CERTIFICATION-REPORT.md`](../02-qa/WAVE6-CERTIFICATION-REPORT.md)
- Institutional Memory: [`knowledge-vault/_index.md`](../../knowledge-vault/_index.md)
