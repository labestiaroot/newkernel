---
id: newkernel-user-workflow-matrix
title: "1:1 End-to-End Wire-to-Glass Workflow Matrix — Project newkernel"
version: "1.0.0"
status: "SEALED FOR WAVE 1"
date: "2026-12-05"
owner: "product-director (Tier 1)"
parent_prd: "./PRD.md"
clean_room_policy: "INV-FW-03"
---

# 1:1 End-to-End Wire-to-Glass Workflow Matrix (`USER-WORKFLOW-MATRIX`)

> **Document Status:** `SEALED FOR WAVE 1` (Wave 0 Inception & Spec-First)  
> **Owner (Tier 1):** `product-director` (aligned with `chief-architect`, `security-director`, and `qa-chaos-director`)  
> **Parent Specification:** [`PRD.md`](./PRD.md) · [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md) · [`THREAT-MODEL.md`](./THREAT-MODEL.md) · [`ADR-001-strategy-a-zero-flash-ram-kexec.md`](./ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ROADMAP.md`](../ROADMAP.md) · [`FILE-MAP.md`](../FILE-MAP.md) · `docs/00-inception/SPEC-TO-TEST-MATRIX.md` (Wave 0 QA Matrix)  
> **Clean-Room Policy (`INV-FW-03`):** Zero RFC 1918 literal IPs (use `${SP16_IP}`), zero real MACs (`XX:XX:XX:XX:XX:XX`), zero OCOTP serials, zero host absolute paths (use `${WORKSPACE_ROOT}`), and zero `dm-crypt` key filenames/bytes.

---

## 1. Five-Phase Bare-Metal Wire-to-Glass Lifecycle (`ADR-011`)

Every workflow in `projects/newkernel` (`WF-01` through `WF-06`) MUST be verified end-to-end across all five observable phases — from operator/hardware trigger down to real memory, storage, bus, framebuffer, and SSH verification, with **zero mocks or simulated outputs in production** (`INV-NK-09`, `INV-NK-10`):

```mermaid
flowchart LR
    P1["1. Trigger / Gesture\nHost CLI, bootmenu Encoder/Touch,\nlaunch-kernel.sh, POWER/WDT"] --> P2["2. Pre-flight / State\nBOOTMENU_UNIT=sp16, vermagic,\nsp16_kexec_preflight, INV-FW-03"]
    P2 --> P3["3. Wire / Payload\nPinned SHA + patches, FAT32 USB,\ninsmod kexec_ram.ko, 1:1 Jump, eth0"]
    P3 --> P4["4. Hardware / Target Effect\nHardMute TX[102], FD detach, remount,ro,\ncpu_down(1..3), PL310 off, WDT/fb0"]
    P4 --> P5["5. Observable Output\n/dev/fb0 RGB565 Postcodes, SSH uname -a,\npstore ramoops, Exit Code, 0 NAND writes"]
```

### Non-Negotiable Observable Guarantees
1. **Zero Silent Failures:** Every preflight rejection (`BOOTMENU_UNIT` mismatch, missing payload, open `$LOG_RUN` FD, `remount,ro` `EBUSY`, `vermagic`/CRC mismatch) MUST abort before kernel jump, preserve stock `v1.60` / `bootmenu` state, and surface a deterministic exit code plus human-readable diagnostic banner on `/dev/fb0` or RAM log.
2. **Zero-Flash Invariant (`INV-NK-01`):** No happy path or bad path ever opens `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1` for writing.
3. **Zero-Brick Recovery Guarantee (`INV-NK-04`):** Any Stage 2+ kernel hang after `imx2-wdt` arming triggers an unconditional hardware reset in `<= 60 s` back to unmodified stock `U-Boot 2009.08` + NAND `v1.60`.

---

## 2. Master 1:1 Workflow Matrix (`WF-01` .. `WF-06`)

| Workflow ID | Stage / Epic | 1. Trigger / Gesture | 2. Pre-flight / State | 3. Wire / Payload | 4. Hardware / Target Effect | 5. Observable Output (`fb0` / SSH / Exit Code) |
| :--- | :---: | :--- | :--- | :--- | :--- | :--- |
| **`WF-01`** | Host & Staging (`E1..E4`) | Operator runs host build & USB stage CLI from `${WORKSPACE_ROOT}` with pinned refs and local `uImage` + `15` `.ko` inputs. | Verify pinned upstream SHA + `patches/` integrity (`INV-NK-09`); run `INV-FW-03` clean-room scanner (`INV-NK-08`); verify `sp16_safety_preflight` (`PASS`). | Extract `__kcrctab`/`__kcrctab_gpl` -> `Module.symvers` (100% CRC match vs `15` `.ko`); build `.ko` / `zImage` / `.dtb` / `initramfs`; stage `apps/live-kernel/` atomically onto FAT32 stick. | No target hardware mutation; staging directory on `${BOOTMENU_STICK}` receives checksummed `app.ini`, `launch-kernel.sh`, `kexec_ram.ko`, `zImage`, `imx6q-toraiz-sp16.dtb`, `SHA256SUMS`. | Host CLI exits `rc=0`; `0` `INV-FW-03` violations; `100%` `Module.symvers` CRC parity; atomic staging manifest verified. |
| **`WF-02`** | Stage 0 (`E1`) | Operator selects `hello_probe` in `bootmenu` (encoder push / touch row) or executes probe launcher over SSH. | Check `BOOTMENU_UNIT == "sp16"` (`INV-NK-05`); verify `modinfo -F vermagic hello_probe.ko == "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"` (`INV-NK-02`). | `insmod /tmp/newkernel/hello_probe.ko` into running stock `Linux 3.0.101` -> kernel `modversions` verifies `vermagic` and symbol CRCs -> `rmmod hello_probe`. | `hello_probe.ko` executes benign `init_module()` / `cleanup_module()`, logs non-destructive probe banner, paints Stage 0 green postcode bar on `/dev/fb0`, `0` flash/GPIO writes. | `insmod` and `rmmod` both exit `rc=0`; `/dev/fb0` shows Stage 0 green band (`#00E070`); `dmesg` confirms load/unload; returns cleanly to `bootmenu`. |
| **`WF-03`** | Stage 1 (`E2`) | Operator selects `Live Kernel (Stage 1)` in `bootmenu` (`apps/live-kernel/app.ini`, `run_from=stick`) using SELECT push or touchscreen tap. | `launch-kernel.sh` validates `BOOTMENU_UNIT=sp16` (`INV-NK-05`), verifies `SHA256SUMS` of `kexec_ram.ko` + `3.0.101-kexec-test` `zImage`, asserts `sp16_kexec_preflight` preconditions (`INV-NK-07`). | Assert `TX[102]=1` HardMute (`>= 12 ms` SPI flush); detach `$LOG_RUN` (`exec >/dev/console 2>&1`); stop `bootmenu`/`dropbear`/`Xfbdev`/`udevd`/`EP085_Main_R` (`SIGTERM`); `sync()` + `mount -o remount,ro` `/mnt/emmc` & stick; `insmod kexec_ram.ko`. | `kexec_ram.ko` runs `cpu_down(1..3)`, quiesces DMA (`SDMA`/`APBH`/`IPUv3`/`FEC0`/`EHCI`), disables local IRQs, flushes L1, runs `PL310` `outer_flush_all()` + `outer_disable()`, disables MMU via 1:1 stub, jumps to `3.0.101-kexec-test` in DDR3 (`0x12000000`+ staging). | `/dev/fb0` transitions cleanly through Stage 1 cyan/green postcode bands in `< 5 s`; `3.0.101-kexec-test` boots in RAM; `0` NAND writes; `0` FAT32 `EROFS` errors on next stick inspection. |
| **`WF-04`** | Stage 2 (`E3`) | Operator launches Stage 2 Diagnostic Kernel (`WDT_HANG_TEST=1` or normal diagnostic run) from `bootmenu`. | Preflight validates non-overlapping DDR3 physical reservation for `ramoops` (`pstore`, `0x4FF00000..0x4FFFFFFF`, `1 MiB`) away from `zImage` (`0x10008000..0x4BEFFFFF`), `DTB`, DMA rings, and `16 MiB` GPU region (`INV-NK-04`, `INV-NK-07`). | `kexec_ram.ko` arms `/dev/watchdog` (`imx2-wdt`, `60 s` `NOWAYOUT`) right before 1:1 MMU-off jump; Stage 2 kernel initializes early `/dev/fb0` (`800x480` `RGB565`) and reserved DDR3 `ramoops` buffer. | Stage 2 paints deterministic horizontal postcode color bands directly to `/dev/fb0`, writes diagnostic trace + timestamp marker into DDR3 `ramoops`, and (in hang-test mode) stops petting `imx2-wdt`. | `/dev/fb0` shows exact Stage 2 postcode bands; `imx2-wdt` resets SoC in `<= 60 s` back to stock `U-Boot 2009.08` + NAND `v1.60`; post-reboot DDR3 `ramoops` probe reads `100%` intact trace (`rc=0`). |
| **`WF-05`** | Stage 3 (`E4`) | Operator selects `Mainline 6.12 LTS` in `bootmenu` with Ethernet cable plugged into `eth0` (`IC2602 LAN8720A-CP`). | Preflight verifies `BOOTMENU_UNIT=sp16`, `imx6q-toraiz-sp16.dtb` checksum, `zImage` (`6.12.x`) + `initramfs` checksums, FD detach, daemon shutdown, `HardMute`, and `remount,ro` (`INV-NK-05..07`). | `insmod kexec_ram.ko` jumps via 1:1 MMU-off stub passing `r0=0`, `r1=0xFFFFFFFF`, `r2=dtb_phys` to `6.12` `zImage` + `initramfs`. | `6.12` boots 4x Cortex-A9 SMP, `PFUZE100` (`i2c-1 0x08`), `LVDS0` (`800x480`) + `PWM2`, `imx2-wdt` petter, `FEC0` (`phy-mode="rmii"`, `PHYAD=1`, `GPIO2_IO14` reset, `50 MHz` refclk), brings `eth0` up at `${SP16_IP}`, starts key-only SSH (`PasswordAuthentication no`). | `/dev/fb0` displays `6.12` Ready band; operator SSH (`ssh root@${SP16_IP}`) succeeds in `<= 15 s` (`rc=0`); `uname -r` reports `6.12.x`; `4` CPUs online; `~1 GiB` DDR3; `0` writes to `mtd*`/`mmcblk0*`. |
| **`WF-06`** | Error & Abort Bad Paths (`E0..E6`) | Adversary / QA injects fault conditions across host, `launch-kernel.sh`, `.ko` loader, `/dev/watchdog`, and physical `POWER` / FAT32 paths. | Preflight / HAL guard (`sp16_kexec_preflight`, `sp16_safety_preflight`, `bootmenu` watcher) intercepts invalid state before destructive step. | See detailed Bad-Path Matrix in Section 3 covering all 6 mandatory error classes (`BP-01` .. `BP-06`) plus hardware survival traps (`BP-07`). | Zero partial writes, zero kernel hangs without recovery, zero FAT32 cluster corruption, zero `H-05` power cuts or `INV-MS-BL` Oops. | Deterministic non-zero exit code / `SP16_HAL_ERR_*` status, clear `/dev/fb0` or RAM log error code, clean return to `bootmenu` or `<= 60 s` `imx2-wdt` auto-recovery. |

---

## 3. Mandatory Happy Path & Bad Path Verification Details

### 3.1 `WF-01` — Host Clean-Room Build & USB Staging
- **Happy Path (`WF-01-HP`):**
  1. Operator invokes build pipeline from `${WORKSPACE_ROOT}` supplying external stock `uImage` + `15` `.ko` path via untracked env var.
  2. Toolchain fetches pinned upstream `6.12 LTS` SHA, applies `patches/*.patch`, builds `hello_probe.ko` / `kexec_ram.ko` / `zImage` / `imx6q-toraiz-sp16.dtb` / `initramfs`, and stages `apps/live-kernel/` onto `${BOOTMENU_STICK}`.
  3. Clean-room verifier passes with `0` hits (`INV-FW-03`), `0` vendored Linux sources (`INV-NK-09`), and `100%` `Module.symvers` CRC parity (`INV-NK-02`).
- **Bad Paths (`WF-01-BP`):**
  - **`WF-01-BP1` (Vendored Upstream Source):** Attempting to commit or stage an unpinned/vendored kernel tree fails CI gate (`ERR_VENDORED_SOURCE_FORBIDDEN`).
  - **`WF-01-BP2` (`INV-FW-03` Leak):** Literal RFC 1918 IP, real MAC, OCOTP serial, host path, or `dm-crypt` key reference in staged config/patches aborts staging (`ERR_CLEANROOM_VIOLATION`) with `0` bytes written to USB.
  - **`WF-01-BP3` (`Module.symvers` CRC Mismatch):** Altered/corrupt `uImage` yielding CRC divergence vs any of the `15` stock `.ko` modules aborts before packaging (`ERR_SYMVERS_CRC_MISMATCH`).

### 3.2 `WF-02` — Stage 0 `hello_probe.ko` Vermagic Smoke
- **Happy Path (`WF-02-HP`):** `insmod hello_probe.ko` loads cleanly into `3.0.101-2790-gc248ed7` (`rc=0`), emits `dmesg` confirmation + `/dev/fb0` green bar, and `rmmod hello_probe` unloads cleanly (`rc=0`).
- **Bad Paths (`WF-02-BP`):**
  - **`WF-02-BP1` (Vermagic Mismatch):** Module built with wrong `EXTRAVERSION` or `PREEMPT`/`SMP` flag is rejected by kernel `init_module()` (`-ENOEXEC`, `Invalid module format`); launcher logs error to RAM and returns cleanly to `bootmenu`.
  - **`WF-02-BP2` (Symbol CRC Mismatch):** Module referencing mismatched symbol CRC is rejected (`disagrees about version of symbol`) with `0` kernel oops.

### 3.3 `WF-03` — Stage 1 `bootmenu` -> `launch-kernel.sh` -> `kexec_ram.ko` -> `3.0.101-kexec-test`
- **Happy Path (`WF-03-HP`):** `bootmenu` launches `apps/live-kernel/launch-kernel.sh` (`BOOTMENU_UNIT=sp16`), completes HardMute (`TX[102]=1`), detaches `$LOG_RUN` -> `/dev/console`, stops daemons, executes `sync()` + `mount -o remount,ro`, loads `kexec_ram.ko`, quiesces `cpu_down(1..3)` + DMA + `PL310`, and boots `3.0.101-kexec-test` in `< 5 s`.
- **Bad Paths (`WF-03-BP`):**
  - **`WF-03-BP1` (Wrong `BOOTMENU_UNIT`):** `djs1000` or empty string aborts before stopping any daemon (`EXIT_UNIT_GUARD = 1`).
  - **`WF-03-BP2` (Open `$LOG_RUN` FD on `/media/*`):** `sp16_kexec_preflight` returns `SP16_HAL_ERR_KEXEC_PREFLIGHT (-19)` and `launch-kernel.sh` exits `EXIT_RO_REMOUNT_FAIL (3)` blocking `insmod`.
  - **`WF-03-BP3` (Secondary Core Offline Failure):** If `cpu_down(1..3)` fails in `kexec_ram.ko`, module aborts load with `-EBUSY` (`EXIT_INSMOD_OR_STAGE_FAIL = 4`) before touching `PL310` or MMU, restoring system control.

### 3.4 `WF-04` — Stage 2 `/dev/fb0` Postcodes + `imx2-wdt` `60 s` Auto-Recovery + `ramoops`
- **Happy Path (`WF-04-HP`):** Stage 2 renders deterministic `800x480` `RGB565` postcode bands, writes `ramoops` diagnostic frame to reserved DDR3, simulates hang by withholding watchdog pet, resets automatically via `imx2-wdt` in `<= 60 s`, and stock `3.0.101` recovers intact `ramoops` payload from physical DDR3.
- **Bad Paths (`WF-04-BP`):**
  - **`WF-04-BP1` (`ramoops` Memory Overlap):** DTB/config placing `ramoops` inside `zImage`, `initramfs`, or Vivante `16 MiB` pool is rejected at preflight (`ERR_RAMOOPS_OVERLAP`).
  - **`WF-04-BP2` (Early Hang Before `/dev/fb0`):** Even if Stage 2 stalls immediately after jump, armed `imx2-wdt` forces clean hardware reset in `<= 60 s`.

### 3.5 `WF-05` — Stage 3 Mainline `6.12 LTS` Minimal Boot -> `eth0` SSH (`${SP16_IP}`)
- **Happy Path (`WF-05-HP`):** `6.12` boots from DDR3 via `kexec_ram.ko`, initializes `LAN8720A-CP` (`rmii`, `PHYAD=1`, `50 MHz`), configures `${SP16_IP}`, pets `imx2-wdt`, displays Ready band on `/dev/fb0`, and accepts key-only SSH in `<= 15 s`.
- **Bad Paths (`WF-05-BP`):**
  - **`WF-05-BP1` (`ERR-05` RGMII Misconfiguration):** Incorrect `phy-mode="rgmii"` prevents PHY link; `/dev/fb0` shows amber `NET_LINK_FAIL` postcode band and `imx2-wdt` recovers in `<= 60 s` if health-check fails.
  - **`WF-05-BP2` (Ethernet Cable Disconnected):** Kernel boots local `initramfs` + `/dev/fb0` cleanly without panic and brings up `${SP16_IP}` on cable plug-in.
  - **`WF-05-BP3` (Unauthorized SSH Password / Missing Key):** Dropbear/OpenSSH rejects unauthenticated sessions while keeping serial-less `/dev/fb0` status active.

### 3.6 `WF-06` — Mandatory Error & Abort Bad Paths (`BP-01` .. `BP-07`)

| Bad Path ID | Injected Fault Condition | Guard / Component Triggered | Expected Safe Outcome (Observable) |
| :--- | :--- | :--- | :--- |
| **`BP-01`** | **Wrong or Unset `BOOTMENU_UNIT`** (`BOOTMENU_UNIT=djs1000` or `""`) | `launch-kernel.sh` + `sp16_kexec_preflight()` (`INV-NK-05`) | Returns `SP16_HAL_ERR_KEXEC_PREFLIGHT (-19)` / launcher abort `EXIT_UNIT_GUARD (1)`; `0` daemons stopped, `0` `insmod`, `bootmenu` displays `UNIT_MISMATCH` error. |
| **`BP-02`** | **Missing or Corrupt Payload** (`zImage-dtb`, or `kexec_ram.ko` missing / bad `openssl dgst -sha256`) | `launch-kernel.sh` checksum & file gate (`INV-NK-06`) | Exits `EXIT_MISSING_PAYLOAD (2)` cleanly before `SIGTERM`, `HardMute`, or `remount,ro`; returns to `bootmenu` with `PAYLOAD_MISSING_OR_CORRUPT`. |
| **`BP-03`** | **`vermagic` or Symbol CRC Mismatch** (`kexec_ram.ko` / `hello_probe.ko` from mismatched build) | Kernel `CONFIG_MODVERSIONS=y` + build parity gate (`INV-NK-02`) | Build gate blocks generation; on target `insmod` fails with `-ENOEXEC` (`EXIT_INSMOD_OR_STAGE_FAIL = 4`); launcher recovers cleanly to `bootmenu`. |
| **`BP-04`** | **RW Stick / `remount,ro` Failure or Open `$LOG_RUN` FD** (`EBUSY` on `/media/*`, `$LOG_RUN` not `/dev/console`) | `launch-kernel.sh` + `sp16_kexec_preflight()` (`INV-NK-06`) | Bounded `EBUSY` retry fails safe -> exits `EXIT_RO_REMOUNT_FAIL (3)` and refuses `insmod kexec_ram.ko` (`SP16_HAL_ERR_KEXEC_PREFLIGHT`); **0** `fat_free_clusters` / `EROFS` stick corruption. |
| **`BP-05`** | **Open `/dev/watchdog` Without Petting** (`INV-MS-WDG` violation vs Stage 2 hang recovery) | `sp16_safety_preflight` (`BLOCK`) / Stage 2 `imx2-wdt` (`INV-NK-04`) | Non-kexec tools attempting `open("/dev/watchdog")` are statically blocked (`BLOCK`). Deliberate Stage 2 open without petting triggers clean hardware reset in `<= 60 s` to stock NAND. |
| **`BP-06`** | **Dirty Power-Cut / `POWER` Button (`RX[5] bit 4`) & `FAT32` Protection** | `bootmenu` (`rc=9` / `rc=76` `BOOTMENU_STANDBY_READY`) + `TX[102]/TX[103]` (`INV-NK-06`) | `RX[5] bit 4` (`>= 50 ms` debounce, ignoring `RX[62]`) executes `TX[102]=1` HardMute -> `sync()` -> `umount` / `remount,ro` -> `TX[103]=1` + `TX[119]=0xAA` (`>= 12 ms`). Prior `,ro,` `EROFS` mount detected via `/proc/self/mountinfo` blocks unsafe RW staging. |
| **`BP-07`** | **Hardware Survival Traps (`H-05`, `ERR-11`, `ERR-12`, `INV-MS-BL`)** | `sp16_safety_preflight` + `sp16-hal` guards (`INV-NK-03`, `INV-NK-04`) | `read()` on `/dev/gpiodrv` `{5,93,126,133,134,159}`, setting pin `133=1`, `mlockall(MCL_FUTURE)`, or touching `/sys/class/backlight/backlight*` returns `BLOCK` / `SP16_HAL_ERR_*` (`-2`, `-15`, `-16`, `-17`) with `0` unit power-cuts or Kernel Oops. |

---

## 4. L3 Forensic Certification Rules (`qa-test-engineer`)
1. **Strict SoD (`INV-NK-10`):** All automated tests simulating or validating `WF-01`..`WF-06` (including fault injection for `BP-01`..`BP-07`, `sp16_io_ops_t` transport mocks, and synthetic ELF/`.ko`/`uImage` fixtures in `fixtures/`) live strictly in `projects/newkernel/tests/` and are authored exclusively by `qa-test-engineer` without editing production code.
2. **Zero-Ghost Production (`INV-NK-09` & `ADR-011`):** `craftsman_scan_mocks` MUST return `0` violations across all production files (`loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`).
3. **Hardware Safety Preflight:** Every C/C++/POSIX shell artifact targeting SP-16 hardware MUST pass `sp16_safety_preflight` = `PASS` before Wave gate sign-off.
