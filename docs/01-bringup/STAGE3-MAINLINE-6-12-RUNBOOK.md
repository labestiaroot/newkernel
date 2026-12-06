---
id: newkernel-stage3-mainline-6-12-runbook
title: "Stage 3 Mainline Linux 6.12.120 LTS Minimal Bring-Up Runbook"
type: operational-runbook
version: "1.0.0"
status: "Wave 4 Bring-Up"
date: "2026-12-06"
branch: "w4/mainline-6-12-lts-minimal"
parent_specs:
  - "../00-inception/LOADER-ABI-CONTRACT.md"
  - "../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md"
  - "../00-inception/USER-WORKFLOW-MATRIX.md"
clean_room_policy: "INV-FW-03"
---

# Stage 3 Mainline Linux 6.12.120 LTS Minimal Bring-Up Runbook

> **Workflow Anchor:** `WF-05` (Stage 3 / Epic `E4`) & `WF-05-BP1..BP3` in [`USER-WORKFLOW-MATRIX.md`](../00-inception/USER-WORKFLOW-MATRIX.md)  
> **Binding Contracts:** [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`ADR-001`](../00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](../00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md)  
> **Companion Bring-Up Guide:** [`STAGE2-ZERO-UART-RUNBOOK.md`](./STAGE2-ZERO-UART-RUNBOOK.md)  
> **Clean-Room Law (`INV-FW-03`):** Use `${SP16_IP}` (or RFC 5737 documentation examples such as `192.0.2.16/24` and link-local `169.254.16.16/16`) and `${WORKSPACE_ROOT}` for host paths. Zero literal RFC 1918 IPv4 addresses, real MACs (`XX:XX:XX:XX:XX:XX`), OCOTP serials, host user paths, or `dm-crypt` key filenames/bytes are permitted.

---

## Overview & Stage 3 (`WF-05`) Architecture

**Stage 3 (`WF-05`)** boots pinned **Mainline Linux `6.12.120`** (`PREEMPT_RT` + `etnaviv` + `imx6q-toraiz-sp16.dtb` appended via `CONFIG_ARM_APPENDED_DTB=y` + embedded `initramfs`) purely in volatile DDR3 RAM (`load_addr=0x12000000`) on the Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `DWX3864`), without writing a single byte to internal GPMI-NAND (`/dev/mtd*`) or eMMC (`/dev/mmcblk0*`).

```mermaid
flowchart TD
    BLD["1. Host Build (Pinned 6.12.120)\nsh initramfs/build-initramfs.sh\nsh kernel/build.sh -> out/zImage-sp16-dtb"] --> QMU["2. QEMU ARMv7 sabrelite Smoke\nsh tests/qemu-smoke.sh\nSP16_STAGE3_INIT_START .. SP16_QEMU_SMOKE_PASS"]
    QMU --> STG["3. Removable USB Staging\ntools/stage-usb.ps1 (DriveType=2 FAT32)\nGenerate SHA256SUMS.txt"]
    STG --> KEX["4. Target RAM Handoff\nbootmenu -> launch-kernel.sh -> kexec_ram.ko\nTX[102]=1 HardMute + remount,ro + 1:1 Jump"]
    KEX --> FB["5. Zero-UART /dev/fb0 Bands\nBand 0 Amber -> Band 4 Yellow (/init) -> Band 5 Green"]
    FB --> ETH["6. eth0 LAN8720A-CP RMII + SSH\nPHYAD=1, 50 MHz, GPIO2_IO14 reset\nssh root@${SP16_IP} (<= 15 s)"]
    KEX -.->|"Hang / WF-05-BP1 (WDT=60s)"| WDT["imx2-wdt (0x020BC000) <= 60 s Reset\nUnmodified U-Boot 2009.08 + NAND v1.60"]
```

---

## 1. Build & Artifacts Overview

Per [`kernel/upstream-ref.lock.json`](../../kernel/upstream-ref.lock.json), [`kernel/README.md`](../../kernel/README.md), and [`initramfs/README.md`](../../initramfs/README.md), `projects/newkernel` pins upstream `kernel.org` `6.12.y` (`linux-6.12.120.tar.xz`) with zero vendored Linux source trees (`INV-NK-09`).

### 1.1 Source & Build Inputs

| Artifact / Path | Purpose | Key Invariants |
| :--- | :--- | :--- |
| [`kernel/upstream-ref.lock.json`](../../kernel/upstream-ref.lock.json) | Pinned Mainline `6.12.y` (`6.12.120`) metadata | `arch: arm`, `defconfig: imx_v7_defconfig`, `preemptRt: true`, `gpuStack: etnaviv`, `appendedDtb: true`. |
| `kernel/configs/sp16.config` | SP-16 kernel config fragment | Enables `PREEMPT_RT`, `DRM_ETNAVIV`, `CONFIG_ARM_APPENDED_DTB=y`, `CONFIG_INITRAMFS_SOURCE`, `pstore`/`ramoops`, `libgpiod` v2, `spidev`. |
| `kernel/dts/imx6q-toraiz-sp16.dts` | SP-16 `DWX3864` Device Tree | `FEC0` `phy-mode = "rmii"` (`LAN8720A-CP` `PHYAD=1`), `LVDS0` (`33 MHz`), `PWM2`, `PFUZE100` (`i2c-1 @ 0x08`), `uSDHC3`, `gpmi-nand` RO/disabled, `reserved-memory` `ramoops` (`0x4FF00000`, `1 MiB`). |
| `initramfs/stage3_init.c` & `initramfs/init` | Embedded Stage 3 `/init` userspace | Mounts `proc`, `sysfs`, `devtmpfs`, `debugfs`, `pstore`, paints Band `4`/`5`, configures `eth0`, starts key-only Dropbear SSH. |
| `initramfs/build-initramfs.sh` | Reproducible `initramfs` builder | Compiles static `musl`/BusyBox/Stage 3 initramfs archive (`CPIO`) for `CONFIG_INITRAMFS_SOURCE`. |
| `kernel/build.sh` | Reproducible `6.12.120` kernel & DTB builder | Fetches/verifies pinned `linux-6.12.120.tar.xz`, builds DTB + `zImage`, appends DTB -> `out/zImage-sp16-dtb` (`<= 16 MiB`). |

### 1.2 Host Build & Pinned SHA-256 Verification

Run from `${WORKSPACE_ROOT}/projects/newkernel` inside the Linux/WSL2 host or [`toolchain/mainline-6.12`](../../toolchain/mainline-6.12/Dockerfile) container:

```sh
# 1. Build embedded Stage 3 initramfs payload
sh initramfs/build-initramfs.sh

# 2. Fetch/verify pinned linux-6.12.120.tar.xz, check DTS, and build kernel + appended DTB
sh kernel/build.sh

# 3. Verify output artifacts, size ceiling (<= 16 MiB), ARM zImage magic, and SHA-256 digests
ls -lh out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb
test "$(wc -c < out/zImage-sp16-dtb)" -le 16777216
sha256sum out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb > out/SHA256SUMS.txt
sha256sum -c out/SHA256SUMS.txt
```

> [!NOTE]
> Verify that `out/zImage-sp16-dtb` embeds the ARM `zImage` magic (`0x016F2818` at offset `0x24`), stays strictly `<= 16 MiB` (`16,777,216` bytes, comfortably below `kexec_ram.ko`'s `32 MiB` hard cap), and that `out/SHA256SUMS.txt` uses lowercase hex hashes matching `openssl dgst -sha256` on the target unit.

---

## 2. QEMU ARMv7 `sabrelite` Emulation Verification

Before touching physical SP-16 hardware, certify the compiled `out/zImage-sp16-dtb` and embedded Stage 3 `/init` under `qemu-system-arm -M sabrelite` using `tests/qemu-smoke.sh`:

```sh
sh tests/qemu-smoke.sh
```

### 2.1 Expected Console Milestones & Immutability Guarantees

| Milestone Token | Stage / Subsystem | Verification Meaning |
| :--- | :--- | :--- |
| `Linux version 6.12.120` | Kernel decompressor + `stext` | Confirms `zImage-sp16-dtb` decompression, appended DTB parse, and `6.12.120` early boot under ARMv7 `sabrelite`. |
| `SP16_STAGE3_INIT_START` | Embedded `/init` (`initramfs/stage3_init.c`) | Confirms embedded `initramfs` executed `/init` cleanly without external USB/NAND rootfs. |
| `SP16_STAGE3_MOUNTS_OK` | `proc` / `sysfs` / `devtmpfs` / `pstore` | Confirms virtual filesystems and `pstore` (`ramoops`) mount cleanly with zero `/dev/mtd*` or `/dev/mmcblk0*` RW mounts. |
| `SP16_STAGE3_NET_READY` | Network / SSH initialization | Confirms `eth0` configuration parser (`sp16_ip=` / fallback) and SSH daemon readiness path. |
| `SP16_QEMU_SMOKE_PASS` | End of smoke harness | Confirms clean end-to-end boot and bounded shutdown (`rc=0`). |

- **Zero Persistent Disk Writes:** `tests/qemu-smoke.sh` runs purely against volatile RAM (`-M sabrelite` with `-nographic` / `-snapshot` and no writable NAND/eMMC block images), leaving `git status --short` completely clean.

---

## 3. Hardware Staging & Zero-Flash Boot Workflow (`WF-05`)

### 3.1 Stage Verified Payloads onto Removable FAT32 USB Stick

On Windows PowerShell, use [`tools/stage-usb.ps1`](../../tools/stage-usb.ps1), which enforces `Win32_LogicalDisk` `DriveType -eq 2` (removable USB media only) and writes `SHA256SUMS.txt` atomically into `<Drive>:\apps\live-kernel\`:

```powershell
# Ensure out/ contains launch-kernel.sh, app.ini, kexec_ram.ko, zImage-sp16-dtb, and sp16-fb-postcode
.\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -DryRun
.\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out
```

Confirm the removable stick (`BOOTMENU_STICK`, mounted on unit at `/media/usb1/sda1`) contains under `apps/live-kernel/`:
- [`app.ini`](../../bootmenu-app/app.ini) (`exe=launch-kernel.sh`, `data=none`, `gui=none`, `run_from=stick`)
- [`launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh)
- `kexec_ram.ko` (compiled against stock `3.0.101-2790-gc248ed7` `Module.symvers`)
- `zImage-sp16-dtb` (`6.12.120` + appended `imx6q-toraiz-sp16.dtb` + embedded `initramfs`)
- `sp16-fb-postcode` (optional pre-handoff `smem_start` query & pan reset helper)
- `SHA256SUMS.txt`

### 3.2 Network Cmdline & Pre-Boot Preflight

Configure target IPv4 via kernel `cmdline` (`SP16_CMDLINE`) using either `${SP16_IP}` (provided at runtime from your workstation environment, e.g. `192.0.2.16/24` in clean-room docs) or rely on the link-local fallback (`169.254.16.16/16`):

```sh
# Optional preflight dry-run on unit before live kexec (exits 0 with zero mounts/kills)
BOOTMENU_UNIT=sp16 \
SP16_IMAGE_NAME=zImage-sp16-dtb \
SP16_CMDLINE="sp16_ip=${SP16_IP}/24" \
sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh --preflight-only
```

### 3.3 Live Strategy A Execution & `/dev/fb0` Progression

Plug an Ethernet cable into the rear `eth0` RJ45 jack (`IC2602 LAN8720A-CP`), insert the FAT32 USB stick into `JA7600`, and launch `Live Kernel (RAM)` from `bootmenu 1.3.0` (or via recovery shell):

```sh
BOOTMENU_UNIT=sp16 \
SP16_IMAGE_NAME=zImage-sp16-dtb \
SP16_WDT_TIMEOUT_SEC=60 \
SP16_CMDLINE="sp16_ip=${SP16_IP}/24" \
sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh
```

1. **Launcher Quiesce (`launch-kernel.sh`):** Validates `BOOTMENU_UNIT=sp16` + `SHA256SUMS.txt`, stages into `64 MiB` `tmpfs` (`/dev/kexec-stage`), queries `fb0` `smem_start` + pan reset, detaches `$LOG_RUN` to `/dev/console`, stops `EP085_Main_R` strictly with `SIGTERM` (plus `bootmenu`/`dropbear`/`Xfbdev`/`udevd`), asserts `TX[102]=1` HardMute, runs `sync` + `mount -o remount,ro` on `/mnt/emmc` and `/media/usb1/sda1`, offlines `cpu1..cpu3`, and executes `insmod kexec_ram.ko`.
2. **Ring-0 Trampoline (`kexec_ram.ko` + `stub/`):** Flushes L1 caches, executes `PL310` `outer_flush_all()` + `outer_disable()`, disables MMU in 1:1 stub, and branches to `0x12000000` (`r0=0`, `r1=0xFFFFFFFF`, `r2=0` for appended DTB).
3. **Observable `/dev/fb0` Postcode Progression (`800x480` `RGB565`):**

| Step | Band | Row Range (`y`) | Colour (`RGB565`) | Meaning |
| :---: | :---: | :---: | :--- | :--- |
| `1` | **`0`** | `0 .. 79` | Amber (`0xFC00`) | `kexec_ram.ko` pre-jump quiesce completed (`sp16_fb_paddr=0x...` handed off). |
| `2` | **`1..3`** | `80 .. 319` | Cyan (`0x07FF`) -> Blue (`0x001F`) -> Magenta (`0xF81F`) | `6.12.120` decompressor, `stext` MMU bring-up, and `imx6q-toraiz-sp16.dtb` parse. |
| `3` | **`4`** | `320 .. 399` | Yellow (`0xFFE0`) | Embedded Stage 3 `/init` (`initramfs/stage3_init.c`) executing in RAM. |
| `4` | **`5`** | `400 .. 479` | **Green (`0x07E0`)** | `eth0` (`LAN8720A-CP`) configured and key-only Dropbear SSH listening (`WF-05` ready in `<= 15 s`). |

---

## 4. `eth0` `LAN8720A-CP` RMII & Key-Only SSH Bring-Up

### 4.1 `ERR-05` Hardware Truth (RMII Only — NO Gigabit / RGMII)

Per [`ADR-002`](../00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) and [`PRD.md`](../00-inception/PRD.md), the SP-16 Ethernet hardware diverges sharply from NXP Sabre-SD (`RGMII AR8031`):

| Parameter | Verified SP-16 Silicon (`IC2602`) | Forbidden Sabre-SD Drift (`ERR-05`) |
| :--- | :--- | :--- |
| **PHY Silicon** | Microchip/SMSC `LAN8720A-CP` (`100Base-TX` Fast Ethernet) | `AR8031` (`1000Base-T` Gigabit) |
| **MAC-to-PHY Mode** | `phy-mode = "rmii"` (`FEC0`) | `phy-mode = "rgmii"` / `rgmii-id` |
| **MDIO Address** | `PHYAD = 1` (`reg = <1>`) | `PHYAD = 0` or `4` |
| **Reference Clock** | `50 MHz` RMII reference clock (`ENET_REF_CLK`) | `125 MHz` RGMII GTX clock |
| **Reset & IRQ GPIOs** | `GPIO2_IO14` (`ENET_xRST`), `GPIO2_IO13` (`ENET_ETHER_INT`), `IRQ 150` | Sabre-SD `GPIO1_IO25` / `RGMII` pinmux |

### 4.2 Key-Only SSH Login & Live Verification (`<= 15 s`)

Once `/dev/fb0` reaches **Band `5` Green (`0x07E0`)**, connect from the host workstation using an authorized SSH private key (password authentication is disabled):

```sh
# Connect via configured ${SP16_IP} (or 169.254.16.16 if using link-local fallback)
ssh -i "${SP16_SSH_KEY}" -o IdentitiesOnly=yes "root@${SP16_IP}"
```

Execute the mandatory Stage 3 acceptance checks inside the SSH session:

```sh
# 1. Verify Mainline 6.12.120 kernel release & SMP CPU bring-up (4 CPUs online)
uname -r
# Expected: 6.12.120-sp16
cat /sys/devices/system/cpu/online
# Expected: 0-3
nproc
# Expected: 4

# 2. Verify ~1 GiB DDR3 memory window (0x10000000..0x4FFFFFFF minus 1 MiB ramoops)
head -n 3 /proc/meminfo
free -m

# 3. Verify eth0 LAN8720A-CP RMII link state & IPv4 address
ip -4 addr show dev eth0
ethtool eth0 || cat /sys/class/net/eth0/speed /sys/class/net/eth0/duplex
# Expected: 100Mb/s Full (never 1000Mb/s), link detected

# 4. ZERO-FLASH verification: 0 RW mounts on /dev/mtd* or /dev/mmcblk0*
cat /proc/mounts
grep -E '/dev/(mtd|ubi|mmcblk0)' /proc/mounts || echo "ZERO-FLASH_MOUNTS_OK"

# 5. Verify pstore / ramoops (0x4FF00000..0x4FFFFFFF, 1 MiB) mount & retention
mount | grep pstore
ls -la /sys/fs/pstore
```

---

## 5. Bad-Path Recovery & Troubleshooting (`WF-05-BP1..BP3`)

All recovery steps preserve **`INV-NK-01` (`ZERO-FLASH`)**: internal GPMI-NAND (`mtd0..mtd15`) and eMMC (`/dev/mmcblk0*`) remain unmodified at all times.

| Bad Path / Symptom | Root Cause / Invariant | Observable State | Safe Recovery & Corrective Action |
| :--- | :--- | :--- | :--- |
| **`WF-05-BP1`: No `eth0` link or early kernel stall** | `ERR-05` DTS misconfiguration (`phy-mode="rgmii"` instead of `"rmii"`, wrong `PHYAD != 1`, or missing `50 MHz` refclk / `GPIO2_IO14` reset), or early driver panic. | `/dev/fb0` stalls on Band `1..4` or shows Band `ERR` (`Red`, `0xF800`); `ssh root@${SP16_IP}` times out. | If `SP16_WDT_TIMEOUT_SEC=60` was armed, `imx2-wdt` (`WDOG1` `0x020BC000`) resets the unit automatically in `<= 60 s` back to unmodified stock `U-Boot 2009.08` + NAND `v1.60` (see [`STAGE2-ZERO-UART-RUNBOOK.md`](./STAGE2-ZERO-UART-RUNBOOK.md)). Otherwise disconnect `12 V` DC, pull the USB stick, and inspect `kernel/dts/imx6q-toraiz-sp16.dts` (`phy-mode = "rmii"`, `reg = <1>`). |
| **`WF-05-BP2`: Ethernet cable disconnected at boot** | Physical link absent on `JA2600` / `IC2602` during `/init`. | Kernel boots `initramfs` cleanly without panic; `/dev/fb0` stays on Band `4` (`Yellow`) or reaches Band `5` (`Green`) with `NO-CARRIER` on `eth0`. | Plug in `100Base-TX` Ethernet cable; `LAN8720A-CP` auto-negotiates `100/Full` and brings `${SP16_IP}` (or `169.254.16.16/16` link-local fallback) up without rebooting. |
| **`WF-05-BP3`: SSH rejected (`Permission denied`)** | Missing/unmatched client key, or password login attempted against key-only Dropbear (`PasswordAuthentication no`). | `/dev/fb0` shows Band `5` (`Green`), `eth0` responds to ping, but `ssh -o BatchMode=yes` fails with `Permission denied (publickey)`. | Add the operator public key to `initramfs` `authorized_keys`, re-run `sh initramfs/build-initramfs.sh` and `sh kernel/build.sh`, re-stage via `tools/stage-usb.ps1`, and re-boot. Never enable root password login. |
| **Launcher aborts with `rc=1..4`** | `EXIT_UNIT_GUARD` (`1`: `BOOTMENU_UNIT != sp16`), `EXIT_MISSING_PAYLOAD` (`2`: missing file or `SHA256SUMS.txt` mismatch), `EXIT_RO_REMOUNT_FAIL` (`3`: `EBUSY` on `/media/*` or `/mnt/emmc`), `EXIT_INSMOD_OR_STAGE_FAIL` (`4`: `vermagic` mismatch). | `launch-kernel.sh` exits cleanly before `kexec` jump; stock `v1.60` / `bootmenu` remains intact with `0` disk corruption. | Run `launch-kernel.sh --preflight-only` to isolate the failing guard; verify `SHA256SUMS.txt` (`openssl dgst -sha256`), detach `$LOG_RUN` -> `/dev/console`, and confirm `kexec_ram.ko` `vermagic` matches `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`. |
| **Backlight oops or dirty USB `EROFS` risk** | `INV-MS-BL` (`/sys/class/backlight/backlight*` write) or `INV-NK-06` skipping `remount,ro`. | Stock `3.0.101` `do_DataAbort` Oops or FAT32 `EROFS` mount errors. | Never touch `/sys/class/backlight/backlight*` (Mainline `6.12` uses `pwm-backlight` on `PWM2`); never bypass `launch-kernel.sh` `sync` + `mount -o remount,ro`. |

---

## Verification Checklist (`WF-05` Sign-Off)

- [ ] `python3 tools/check-cleanroom.py --root .` exits `0` (`0` `INV-FW-03` violations).
- [ ] `python3 tools/check-markdown-links.py --root .` exits `0` (`0` broken or out-of-root links).
- [ ] `sh initramfs/build-initramfs.sh` and `sh kernel/build.sh` produce `out/zImage-sp16-dtb` (`<= 16 MiB`) and `out/imx6q-toraiz-sp16.dtb` with verified SHA-256 checksums.
- [ ] `sh tests/qemu-smoke.sh` passes (`SP16_STAGE3_INIT_START` .. `SP16_QEMU_SMOKE_PASS`) with `0` persistent disk writes.
- [ ] Hardware boot via `tools/stage-usb.ps1` + `bootmenu` -> `launch-kernel.sh` -> `kexec_ram.ko` transitions `/dev/fb0` through Bands `0 -> 4 -> 5` (`Green`, `0x07E0`).
- [ ] `ssh root@${SP16_IP}` connects in `<= 15 s` (key-only), reporting `uname -r` = `6.12.120-sp16`, `4` online CPUs, `~1 GiB` DDR3, `0` RW mounts on `/dev/mtd*`/`/dev/mmcblk0*`, and mounted `/sys/fs/pstore`.
