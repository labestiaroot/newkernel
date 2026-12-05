---
id: newkernel-threat-model
status: approved
target: projects/newkernel
strategy: "Strategy A: Zero-Flash Volatile DRAM Kernel Boot (kexec_ram.ko -> Mainline Linux 6.12 LTS)"
version: 1.0.0
date: 2026-12-05
author: security-director (red-team-critic)
tier: Tier 1
wave: 0
repo_target: labestiaroot/newkernel
invariants_enforced:
  - INV-FW-01
  - INV-FW-02
  - INV-FW-03
  - ZERO-FLASH
  - H-05
  - ERR-11
  - ERR-12
  - INV-MS-BL
  - INV-MS-WDG
  - CDC-SPI-32
  - RED-09
  - BOOTMENU_UNIT_SP16
sanitization_policy: "Strict Clean-Room (INV-FW-03): zero RFC 1918 IPs, zero real MACs, zero OCOTP serials, zero host paths, zero dm-crypt key filenames or bytes"
---

# Threat Model & Adversarial Security Specification — `projects/newkernel`

> **Document Status:** `FORMAL WAVE 0 SPECIFICATION (BINDING)`  
> **Architecture Scope:** Strategy A — Zero-Flash Volatile DRAM Kernel Booting on Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, stock `Linux 3.0.101-2790-gc248ed7 #4 SMP PREEMPT`, `U-Boot 2009.08-svn`, `bootmenu` USB app `-> launch-kernel.sh ->` Ring-0 `kexec_ram.ko ->` ARMv7 1:1 MMU-off stub `->` Mainline `Linux 6.12 LTS` + `initramfs` + `eth0` SSH)  
> **Target Public Repository:** `labestiaroot/newkernel` (locked private until Wave 6 Red Team `RT-01..RT-10` & Go-Public Gate pass)  
> **Clean-Room Policy (`INV-FW-03`):** Zero RFC 1918 private IPs (use `${SP16_IP}`), zero real MAC addresses, zero OCOTP fuse/serial values, zero local host paths (use `${WORKSPACE_ROOT}`), and zero unit encryption key filenames or raw/encoded key bytes.

---

## 1. System Assets & Security Objectives

`projects/newkernel` boots a mainline `Linux 6.12 LTS` kernel and volatile `initramfs` purely in `1 GiB` DDR3 SDRAM (`0x10000000..0x4FFFFFFF`, `1,016,612 kB` OS-visible) from a removable FAT32 USB-A stick via `bootmenu`, without ever modifying internal non-volatile flash. Because `launch-kernel.sh` and `insmod kexec_ram.ko` execute at **Ring 0 (`root`)** on live audio/power hardware with no hardware flash write-protect pin, software errors directly endanger hardware survival, storage integrity, and clean-room IP hygiene.

| Asset ID | System Asset | Technical Identity & Boundaries | Security Objective |
| :--- | :--- | :--- | :--- |
| **`AST-01`** | **Internal GPMI-NAND (`mtd0..mtd15`)** | Macronix `MX30LF2G18AC-TI` (`256 MiB` SLC NAND, 8-bit GPMI): `mtd0` (`boot`, U-Boot `2009.08-svn`), `mtd1` (`reserve1`), `mtd2` (`env`), `mtd3`/`mtd4` (`kernel_a`/`kernel_b`, `10 MiB` each; U-Boot `bootargs_nand_A/B` reads `0x500000` / `5 MiB`), `mtd5` (`rootfs`, `32 MiB`, `2,422,834 B` = `100%` quota), `mtd6` (`pdj`, `20 MiB`, `4,561,658 B` = `100%` quota), `mtd7` (`data`, UBIFS RW), `mtd8..11` (`reserve2..3`, `data_raw`, `misc` SquashFS `118 MiB`), `mtd12` (`reserve4`, formatted by `DebugSub::launchGdbserver` on `EP085_Main_R` crash), `mtd13..15` (`block_*`). | **Zero-Flash Invariant:** `0` bytes erased, formatted, or written to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1` across both stock `3.0.101` staging and mainline `6.12 LTS` runtime. |
| **`AST-02`** | **Internal eMMC (`IC3800`)** | Toshiba `THGBMHG6C1LBAWL` (`8 GB`, `uSDHC3` 8-bit @ `198 MHz`, `15,269,888` sectors, `7.3 GiB` FAT32 at `/mnt/emmc`, `/dev/mmcblk0*`). | **Read-Only / Quiesced:** Remount `/mnt/emmc` `MS_RDONLY` before `kexec_ram.ko` jump; leave eMMC unmounted or strictly read-only under mainline `6.12 LTS` bring-up (`0` unsolicited writes). |
| **`AST-03`** | **Hardware Electrical & Silicon Safety** | `GPIO3_IO29` (pin `93`, `SABRESD_POWER_OFF`), `GPIO5_IO05` (pin `133`, `SEL_xDSF/THRU`), `GPIO4_IO30` (pin `126`, `ADDA_xRST`), `GPIO1_IO05` (pin `5`, `MIDI_PASS`), `GPIO5_IO06` (pin `134`, `LMT_xOFF`), `GPIO5_IO31` (pin `159`, `XREADY2`); `AD7147` touchstrip (`/dev/cdc_spi2.0`); `DAC7811` filter CV (`/dev/dac_spi4.0`, `[4..3276]`); `AK4458VN` (`SSI1`), `AK4452VN` (`SSI2`/`SSI3`), `AK5386VT` codecs + Prophet-6 relays (`RY5400`/`RY6200`); `imx2-wdt` (`CONFIG_WATCHDOG_NOWAYOUT=y`, `60 s`); `M2 uCOM` (`IC8008`, `/dev/subucom_spi0.1`); LCD backlight (`/dev/backlight` `156:0` vs `/sys/class/backlight/backlight*`). | **Zero Hardware Damage / Zero Uncontrolled Power Cut:** Prevent instant rail drops (`pin 93`), `kernel Oops` (`backlight*`), irreversible `60 s` watchdog resets, `2,000 ms` `AD7147` stalls, `galcore` `BUG_ON` deadlocks, SSI spinlock hangs, LED overcurrent (`> 74`), and wrong-unit (`djs1000`) boot jumps. |
| **`AST-04`** | **USB FAT32 Boot Stick & Volatile RAM Staging** | Removable FAT32 MBR drive at `/media/usb1/sda1` (`BOOTMENU_STICK`) holding `autoexec.bin` and `apps/live-kernel/` (repo `bootmenu-app/`: `zImage-dtb` / `zImage`, `imx6q-toraiz-sp16.dtb`, `initramfs`, `kexec_ram.ko`, `launch-kernel.sh`, `app.ini`), plus `128 MiB` `tmpfs` (`/dev/sp16-ram` / `/tmp/bootmenu/run`) bypassing stock `10 MiB` `rwfs`. | **Integrity & Clean Unmount:** Prevent fixed-drive overwrite on host (`tools/stage-usb.ps1`), prevent FAT32 `fat_free_clusters` -> `EROFS` corruption by detaching `$LOG_RUN` to `/dev/console` and running `sync()` + `MS_REMOUNT \| MS_RDONLY` before Ring-0 jump, and enforce payload bounds. |
| **`AST-05`** | **Volatile DRAM Execution Chain & Mainline `6.12` SSH** | Stock `Linux 3.0.101` (`CONFIG_MODVERSIONS=y`, no `CONFIG_KEXEC`, no `CONFIG_MODULE_FORCE_LOAD`) `->` `kexec_ram.ko` `->` `PL310` L2 + `cpu_down(1..3)` + DMA quiesce `->` 1:1 MMU-off stub (`0x12000000`, protecting `0x4FF00000..0x4FFFFFFF` `ramoops`) `->` Mainline `Linux 6.12 LTS` + `initramfs` + `eth0` (`IC2602 LAN8720A-CP` `100Base-TX`, `${SP16_IP}`). | **Deterministic Atomic Handoff & Authenticated Access:** Zero memory corruption or cache incoherence during handoff; key-only SSH authentication on `${SP16_IP}` with zero exposed flash partitions or plaintext credentials. |
| **`AST-06`** | **Clean-Room IP, Secrets & Public Repo Readiness** | All source files, Device Tree `.dts`, kernel defconfigs, CI workflows, release tarballs, build scripts, and docs in `projects/newkernel` (`labestiaroot/newkernel`). | **Zero Leak (`INV-FW-03`):** Zero RFC 1918 private IPs, zero real hardware MACs, zero OCOTP serials/fuses, zero developer host paths, zero proprietary binaries, and zero unit encryption key filenames or bytes across working tree and git history. |

---

## 2. Trust Boundaries (`TB-1..TB-4`)

```mermaid
flowchart TB
    subgraph TB1["TB-1: Upstream Supply Chain & CI/CD Runner"]
        UP["Upstream Linux 6.12 LTS / Buildroot / Docker Toolchains\n(Pinned Commit SHA + OCI Digest)"]
        CI["CI Runner: Build kexec_ram.ko + zImage + DTB + initramfs\n+ INV-FW-03 Secret Scan + SBOM + Provenance Attestation"]
    end

    subgraph TB2["TB-2: Host Workstation -> Removable FAT32 Stick -> bootmenu"]
        PS1["tools/stage-usb.ps1\n(Removable-Only Guard + Symlink Ban + SHA-256 Verify)"]
        USB["FAT32 USB Stick (/media/usb1/sda1)\napps/live-kernel/{zImage, dtb, initramfs, kexec_ram.ko, launch-kernel.sh}"]
        BM["bootmenu 1.3.0 (BOOTMENU_UNIT=sp16)\n128 MiB tmpfs Staging"]
    end

    subgraph TB3["TB-3: Ring-0 Kernel Handoff (Stock 3.0.101 -> Mainline 6.12)"]
        SH["launch-kernel.sh (root, exit 0..4)\nUnit Check + Stop Daemons + $LOG_RUN -> /dev/console + sync + remount,ro"]
        KO["kexec_ram.ko (Exact vermagic + MODVERSIONS CRC)\nL1 tmpfs / L2 /proc/kexec_ram/* Bounds -> cpu_down(1..3) -> DMA Quiesce -> PL310 Disable"]
        STUB["ARMv7 1:1 MMU-Off Trampoline (0x12000000)\n-> Mainline Linux 6.12 LTS /init"]
    end

    subgraph TB4["TB-4: Runtime Network & Public Repository"]
        SSH["Mainline 6.12 eth0 (LAN8720A-CP 100Base-TX)\n${SP16_IP}:22 Key-Only SSH + Zero-Flash /dev Policy"]
        PUB["GitHub Public Release (labestiaroot/newkernel)\nINV-FW-03 Clean-Room Scrubbed + Signed Checksums"]
    end

    UP -->|"TB-1: Pinned Refs & Reproducible Build"| CI
    CI -->|"SBOM + Attested Artifacts"| PS1
    PS1 -->|"TB-2: Removable FAT32 Only"| USB --> BM
    BM -->|"TB-3: BOOTMENU_UNIT=sp16"| SH --> KO --> STUB
    STUB -->|"Mainline Boot"| SSH
    CI -->|"TB-4: Clean-Room Release Gate"| PUB
```

### 2.1 `TB-1` — Upstream Sources, Toolchains & CI/CD Pipeline (`CWE-829`)
- **Boundary Crossing:** External Linux kernel Git trees, cross-compilers, Buildroot/BusyBox/Dropbear sources, patches, and Docker base images enter the local build environment or GitHub Actions runner to produce `kexec_ram.ko`, `zImage`, `imx6q-toraiz-sp16.dtb`, and `initramfs`.
- **Threat Assumptions:** Upstream tags, mutable branches (`main`, `linux-6.12.y`), or unpinned Docker image tags (`latest`) can be hijacked, re-tagged, or silently altered; misconfigured kernel builds can produce ABI-incompatible `.ko` binaries or leak runner filesystem paths into debug symbols (`__FILE__`, `CONFIG_DEBUG_INFO`) and `initramfs` `/etc/hosts`.
- **Mandatory Controls:**
  1. Pin every Git source, submodule, Action (`uses: org/action@COMMIT_SHA_40`), and container image (`image@sha256:DIGEST_64`) by immutable cryptographic hash.
  2. Enforce reproducible build flags (`KBUILD_BUILD_TIMESTAMP`, `KBUILD_BUILD_USER=builder`, `KBUILD_BUILD_HOST=sp16-cleanroom`, `-ffile-prefix-map=${WORKSPACE_ROOT}=.`) so zero host paths or usernames enter `.ko`, `zImage`, or `initramfs`.
  3. Generate CycloneDX/SPDX SBOM + SHA-256 `SHA256SUMS` + GitHub Artifact Attestation (`actions/attest-build-provenance`) on every release workflow, gated by `INV-FW-03` secret/path scan before upload.

### 2.2 `TB-2` — Host Staging (`tools/stage-usb.ps1`) -> Removable FAT32 Stick -> `bootmenu` (`BOOTMENU_UNIT=sp16`)
- **Boundary Crossing:** Host-built binaries move from Windows/WSL2 via `tools/stage-usb.ps1` onto a physical FAT32 USB flash drive, which is then parsed and executed by `bootmenu` (`1.3.0`) on the SP-16.
- **Threat Assumptions:** A defective or maliciously parameterized `stage-usb.ps1` invocation could target a fixed Windows OS/data drive (`DriveType=Fixed`) instead of a removable USB stick, follow symlinks/junctions outside the artifact directory (`CWE-22`), or copy truncated/corrupted `zImage`/`initramfs`/`kexec_ram.ko` files. On the unit, `bootmenu` runs on both `sp16` and `djs1000`; launching SP-16 `kexec_ram.ko` + `imx6q-toraiz-sp16.dtb` on a `djs1000` corrupts panel/audio/PMIC state.
- **Mandatory Controls:**
  1. `tools/stage-usb.ps1` MUST verify target volume is removable USB media (`DriveType -eq 'Removable'` via Win32/CIM `Win32_LogicalDisk` and `BusType -eq 'USB'` via `Get-Disk`/`Get-Partition`), verify filesystem is `FAT32`, refuse system/fixed volumes unconditionally (`exit 1` before any write), canonicalize all source/destination paths (`[System.IO.Path]::GetFullPath`), reject reparse points/symlinks (`Attributes -band [IO.FileAttributes]::ReparsePoint`), and verify SHA-256 manifest hashes after copy + flush.
  2. `bootmenu` app packaging (`bootmenu-app/app.ini`, staged to `apps/live-kernel/app.ini`) MUST use explicit `exe=launch-kernel.sh`, `data=none`, `gui=none`, and stage payloads into the dedicated `128 MiB` `tmpfs` (`/dev/sp16-ram` / `/tmp/bootmenu/run`) before remounting storage read-only; `launch-kernel.sh` MUST fail-closed (`exit 1` `EXIT_UNIT_GUARD`) if `BOOTMENU_UNIT` is anything other than literal `sp16`.

### 2.3 `TB-3` — `launch-kernel.sh` (`root`) -> Ring-0 `kexec_ram.ko` -> Mainline `6.12 LTS` `/init`
- **Boundary Crossing:** Unprivileged/removable USB data (`zImage-dtb`, `imx6q-toraiz-sp16.dtb`, `initramfs`, module/procfs arguments) crosses into `root` shell execution (`launch-kernel.sh`) and Ring-0 kernel space (`insmod kexec_ram.ko` in `Linux 3.0.101-2790-gc248ed7`, which sets `CONFIG_MODVERSIONS=y` and disables `CONFIG_KEXEC` and `CONFIG_MODULE_FORCE_LOAD`).
- **Threat Assumptions:** Any bug in shell quoting (`CWE-78`), open file descriptors keeping the FAT32 stick busy (`$LOG_RUN`), active SMP cores (`CPU1..3`) or bus-master DMA (`SDMA`, `FEC0`, `EHCI`, `galcore`, `SSI1..3`), un-flushed `PL310` L2 cache lines, missing `vermagic`/CRC match, or truncated/overlapping payload regions (`zImage`/`dtb`/`initramfs`) will crash the kernel (`Oops`/`BUG_ON`), corrupt DDR3 jump targets (or the `0x4FF00000..0x4FFFFFFF` `ramoops` region), or leave the FAT32 stick dirty (`EROFS`).
- **Mandatory Controls:**
  1. `launch-kernel.sh` MUST validate `BOOTMENU_UNIT = sp16` (`EXIT_UNIT_GUARD = 1`), validate SHA-256 (`openssl dgst -sha256`, `EXIT_MISSING_PAYLOAD = 2`) of `kexec_ram.ko`, `zImage-dtb`, `imx6q-toraiz-sp16.dtb`, and `initramfs` in `128 MiB` `tmpfs` RAM before touching system state, stop `EP085_Main_R` strictly via `SIGTERM` (never `SIGSEGV`/`SIGABRT`, preventing `DebugSub::launchGdbserver` from formatting `/dev/mtd12`), stop `bootmenu`/`dropbear`/`Xfbdev`/`udevd` cleanly, redirect stdout/stderr off `$LOG_RUN` (`exec >/dev/console 2>&1`), run `sync`, remount `/media/usb1/sda1` and `/mnt/emmc` read-only (`mount -o remount,ro`), and verify `,ro` in `/proc/mounts` (`EXIT_RO_REMOUNT_FAIL = 3`) BEFORE `insmod kexec_ram.ko` (`EXIT_INSMOD_OR_STAGE_FAIL = 4`).
  2. `kexec_ram.ko` MUST match exact stock `vermagic` (`3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`) and `__kcrctab_*` symbol CRCs, validate `zImage` ARM zImage magic (`0x016F2818` at `+0x24`), `FDT` magic (`0xD00DFEED` at `+0x00`), non-zero/non-truncated bounds, non-overlapping physical DDR3 placement within `0x10008000..0x4BEFFFFF` (excluding `0x4FF00000..0x4FFFFFFF` `ramoops`), and clean `cpu_down(1..3)` + DMA quiesce + `outer_flush_all()` + `outer_disable()` before entering the 1:1 MMU-off identity-mapped trampoline (`0x12000000`).

### 2.4 `TB-4` — Runtime `eth0` SSH (`${SP16_IP}`) & Public GitHub Release (`labestiaroot/newkernel`)
- **Boundary Crossing:** Network packets on `eth0` (`IC2602 LAN8720A-CP` `100Base-TX` RMII) reach the SSH daemon inside Mainline `6.12 LTS` on `${SP16_IP}`, and repository/release artifacts cross from private development to the public `labestiaroot/newkernel` GitHub repository.
- **Threat Assumptions:** Unauthenticated network peers on the local LAN/link-local segment could attempt brute-force SSH login, password/keyboard-interactive login, or SFTP/forwarding abuse; an authenticated shell could inadvertently access internal NAND/eMMC if exposed RW; and public Git commits/releases could expose RFC 1918 lab IPs, hardware MACs, OCOTP serials, developer host paths, or unit `dm-crypt` secrets (`INV-FW-03`).
- **Mandatory Controls:**
  1. Mainline `6.12` SSH (Dropbear `>= 2020.79` or OpenSSH) MUST bind only after explicit opt-in configuration, enforce key-only authentication (`-s -g` / `PasswordAuthentication no`), disable root password login (`PermitEmptyPasswords no`), and enforce non-persistent/read-only protection on GPMI-NAND and eMMC block devices in DTS/initramfs.
  2. Public release and repository publication (`labestiaroot/newkernel`) are gated by automated CI secret/clean-room scanning across full git history (`git log --all -p`), release archives, and docs, plus `RT-01..RT-10` sign-off.

---

## 3. Complete STRIDE + CWE Threat Matrix & Deep Analysis

| Threat ID | Boundary | STRIDE Category | CWE Mapping | Severity | Target Asset / Surface | Concrete Binding Control |
| :--- | :---: | :--- | :--- | :---: | :--- | :--- |
| **`TM-NK-01`** | `TB-2`, `TB-3` | **Tampering / Info Disclosure** | `CWE-22`, `CWE-59` | **HIGH** | `tools/stage-usb.ps1`, `launch-kernel.sh`, `kexec_ram` sysfs/procfs/ioctl inputs, `app.ini` | Canonical path validation (`GetFullPath` / `realpath`), reject `..`, UNC, symlinks/reparse points, and `/dev/mtd*` / `/proc` writes; `kexec_ram` accepts fixed-size binary structs/blobs via validated RAM buffer, never user-supplied filesystem paths. |
| **`TM-NK-02`** | `TB-2`, `TB-3` | **Elevation of Privilege / Tampering** | `CWE-78`, `CWE-88` | **CRITICAL** | `launch-kernel.sh`, `tools/stage-usb.ps1`, `tools/build.sh`, `app.ini` / `bootmenu.conf` | POSIX BusyBox `ash` strict quoting (`"$VAR"`), reject shell metacharacters in `BOOTMENU_*`/config inputs, zero `eval`/`sh -c` string interpolation, discrete PowerShell parameter typing + `-LiteralPath` in `stage-usb.ps1`. |
| **`TM-NK-03`** | `TB-1`, `TB-4` | **Information Disclosure** | `CWE-200`, `CWE-312`, `CWE-532` | **CRITICAL** | Git repo, commits, CI logs, DTB/kernel cmdline, `initramfs`, `docs/` (`INV-FW-03`) | Zero RFC 1918 IPs (`${SP16_IP}` only), zero real MACs, zero OCOTP serials, zero host paths (`${WORKSPACE_ROOT}`), zero unit key filenames or bytes; automated regex + entropy scanner in CI & pre-public history audit. |
| **`TM-NK-04`** | `TB-2`, `TB-3` | **Tampering / DoS (Corruption)** | `CWE-362`, `CWE-662` | **CRITICAL** | FAT32 USB stick (`/media/usb1/sda1`), `$LOG_RUN`, SMP `CPU1..3`, active DMA (`SDMA`/`FEC`/`EHCI`/`galcore`/`SSI`) | Stage payloads into `128 MiB` `tmpfs` first; detach `$LOG_RUN` (`exec >/dev/console 2>&1`); stop daemons; `sync` + `MS_REMOUNT \| MS_RDONLY` with mountinfo verification; `cpu_down(1..3)` + DMA quiesce + `PL310` `outer_flush_all()`/`outer_disable()` before jump. |
| **`TM-NK-05`** | `TB-3` | **Denial of Service (Hang / Stall / Truncation)** | `CWE-400`, `CWE-755`, `CWE-190` | **CRITICAL** | `imx2-wdt` (`60 s`), `/dev/cdc_spi2.0`, `mlockall`, `zImage`/`initramfs`/`dtb` (`5 MiB` `0x500000` / bounds truncation), `10 MiB` `/tmp` | Never open `/dev/watchdog`; never issue `0x40017006`; use `MCL_CURRENT` only; enforce exact byte-length + magic + CRC32 + upper/lower bounds checks (reject `0`-byte, truncated, or `> DDR3_STAGE_MAX` payloads, and document U-Boot `0x500000` `5 MiB` read-window separation); mount dedicated `128 MiB` `tmpfs`. |
| **`TM-NK-06`** | `TB-1`, `TB-3` | **Tampering / Supply Chain / Crash** | `CWE-829`, `CWE-345` | **CRITICAL** | Upstream Linux `6.12` / patches / Docker images, `kexec_ram.ko` `vermagic` & `MODVERSIONS` | Pin all upstream refs/images by SHA/digest; generate SBOM + provenance attestation; synthesize/verify exact stock `vermagic` and `__kcrctab_*` CRCs; verify SHA-256 of all boot artifacts before `insmod`. |
| **`TM-NK-07`** | `TB-3`, `TB-4` | **Tampering (Hardware Brick / Wrong Unit)** | `CWE-284`, `CWE-665` | **CRITICAL** | `/dev/mtd0..15`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/gpiodrv` (`H-05`, `ERR-11`), `BOOTMENU_UNIT=djs1000` | Strict `Zero-Flash` ban across `3.0.101` & `6.12`; `O_WRONLY \| O_CLOEXEC` + RAM shadow on `/dev/gpiodrv` (`pin 133 = 0`); fail-closed `BOOTMENU_UNIT == "sp16"` gate; `SIGTERM`-only shutdown of `EP085_Main_R`. |
| **`TM-NK-08`** | `TB-3`, `TB-4` | **Spoofing / Unauthorized Access** | `CWE-287`, `CWE-306` | **HIGH** | Mainline `6.12` `eth0` SSH daemon (`${SP16_IP}:22`) | Key-only SSH (`ed25519`/`ecdsa`), password auth disabled, empty passwords disabled, SSH disabled unless `authorized_keys` is explicitly staged, no unauthenticated control ports. |
| **`TM-NK-09`** | `TB-2` | **Tampering / Destructive Host Write** | `CWE-20`, `CWE-284` | **CRITICAL** | Host drives enumerated by `tools/stage-usb.ps1` | Hard fail-closed check requiring `DriveType = Removable` + `BusType = USB` + `FileSystem = FAT32` + non-system partition before formatting or writing. |
| **`TM-NK-10`** | `TB-3` | **DoS (Kernel Oops / Type Confusion)** | `CWE-476`, `CWE-843` | **HIGH** | `/sys/class/backlight/backlight*`, `/dev/backlight` vs `/dev/din_midi` (`0x40047000`), `subucom_spi` `Trap C` | Ban `/sys/class/backlight/backlight*`; verify `fstat()` `major:minor` (`156:0` vs `155:0`); assert `TX[102]=1` + `TX[103]=1` + `>= 12 ms` flush before stopping panel SPI during transition. |

### 3.1 `TM-NK-01` — Path Traversal & Symlink Escape (`CWE-22`, `CWE-59`)
- **Attack Vector:**
  1. Host staging (`tools/stage-usb.ps1`) processes an artifact manifest, `bootmenu-app/app.ini`, or directory containing `..`, mixed separators, Windows junctions, or POSIX symlinks pointing outside `out/` or into host system directories.
  2. On-target launcher (`launch-kernel.sh`) or `kexec_ram.ko` interfaces (`L1` `image_path` module parameter or `L2` `/proc/kexec_ram/*` write-only `0200` staging nodes) receive a path containing `..`, symlinks, or device nodes redirecting reads to `/dev/mtd*`, `/dev/mmcblk0*`, or `/root/data`.
- **Mitigation:**
  1. `tools/stage-usb.ps1` resolves `[System.IO.Path]::GetFullPath()` on every source and destination path, verifies canonical prefix containment inside the build output root and USB target root, and explicitly rejects any entry with `FileAttributes::ReparsePoint`.
  2. `kexec_ram.ko` `L1` `image_path` rejects `..` segments, `/dev/mtd*`, `/dev/mmcblk0*`, and non-`tmpfs` paths, requiring canonical staging inside `tmpfs` (e.g., `/dev/sp16-ram/` or `/tmp/bootmenu/run/`) verified non-symlink (`[ -L ... ]` / `O_NOFOLLOW`) by `launch-kernel.sh`; in `L2` `/proc/kexec_ram/{image,dtb,initrd,cmdline,boot}` mode (`0200` write-only), `kexec_ram.ko` performs zero VFS opens (`filp_open` unused) and accepts bounded `copy_from_user()` streams directly.

### 3.2 `TM-NK-02` — Shell & Argument Injection (`CWE-78`, `CWE-88`)
- **Attack Vector:** Unsanitized values in `bootmenu.conf`, `apps/live-kernel/app.ini`, `BOOTMENU_*` environment variables, or PowerShell arguments (`;`, `&&`, `||`, `` ` ``, `$(...)`, newlines) execute arbitrary commands as `root` in `launch-kernel.sh` (BusyBox `ash` `1.20.2`) or as Administrator/user on the Windows build host.
- **Mitigation:**
  1. `launch-kernel.sh` MUST run with `#!/bin/sh`, `set -eu` (BusyBox `ash` compatible — avoiding bashisms and avoiding variable-expanded `case` `|` patterns per clean-room shell portability rules), quote every expansion (`"$VAR"`), NEVER invoke `eval`, NEVER interpolate environment variables into `sh -c`, and validate `BOOTMENU_UNIT` with literal case matching (`case "$BOOTMENU_UNIT" in sp16) ;; *) exit 1 ;; esac`).
  2. `tools/stage-usb.ps1` MUST use typed `[Parameter()]` blocks with `[ValidatePattern(...)]` on drive letters/labels, pass `-LiteralPath` on all filesystem cmdlets, and avoid `Invoke-Expression` completely.

### 3.3 `TM-NK-03` — Clean-Room IP, Secret & Hardware Identifier Disclosure (`CWE-200`, `CWE-312`)
- **Attack Vector:** Build artifacts, kernel `.config`, DTS files, `initramfs` `/etc/` templates, CI logs, or documentation accidentally commit or embed:
  - RFC 1918 private LAN IPv4 addresses used on a developer test bench;
  - Real hardware Ethernet MAC addresses from a developer's SP-16 (`mtd7` / `eth0`);
  - SoC `OCOTP` unique chip IDs / serials;
  - Developer workstation home/filesystem paths embedded in `.ko` debug sections, `System.map`, `initramfs`, or Markdown;
  - Unit `dm-crypt` encryption key filenames, raw bytes, hex strings, or Base64 encodings (`INV-FW-03`).
- **Mitigation:**
  1. Network configuration uses `${SP16_IP}` template substitution or RFC 3927 link-local addressing (`169.254.16.16` matching `bootmenu`), never RFC 1918 literals.
  2. `eth0` in mainline `6.12` reads the factory MAC dynamically from device registers/bootloader ATAGs or generates a locally administered random MAC in RAM at boot—never hardcoded in `.dts` or repo files.
  3. Kernel/module builds strip host paths (`-ffile-prefix-map=${WORKSPACE_ROOT}=.`, `-fmacro-prefix-map`, deterministic `KBUILD_BUILD_HOST=sp16-cleanroom`), and CI runs a blocking `INV-FW-03` scanner over tracked files, commit diffs, and unpacked `initramfs` prior to artifact upload.

### 3.4 `TM-NK-04` — Race Conditions: FAT32 `EROFS`, `$LOG_RUN` Hold & SMP/DMA Memory Corruption (`CWE-362`)
- **Attack Vector:**
  1. `bootmenu` `launcher.sh:1015` redirects app stdout/stderr directly to `$LOG_RUN` on `/media/usb1/sda1` (`FAT32`). If `launch-kernel.sh` attempts `mount -o remount,ro` or jumps while `$LOG_RUN` is still open or while `bootmenu` log flusher/HTTP bridge holds the stick open, `remount,ro` fails with `EBUSY` (or power loss leaves dirty FAT clusters), triggering `FAT-fs (sda1): fat_free_clusters: deleting FAT entry beyond EOF` and kernel `EROFS` corruption.
  2. Entering the 1:1 MMU-off stub while secondary Cortex-A9 cores (`CPU1..3`) are still online or while `SDMA`, `FEC0`, `EHCI`, `galcore`, or `SSI1..3` DMA masters are still writing physical DDR3 pages corrupts the newly loaded `Linux 6.12` `zImage` / `initramfs` / `dtb` in RAM.
  3. Failing to flush and disable the `PL310` L2 cache controller (`CONFIG_CACHE_L2X0=y`) before turning off the MMU leaves stale dirty cache lines in L2 that overwrite DRAM or hide the new kernel image from the boot CPU.
- **Mitigation:**
  1. Copy all boot artifacts (`zImage`, `imx6q-sp16.dtb`, `initramfs`, `kexec_ram.ko`) into the dedicated `128 MiB` `tmpfs` before teardown.
  2. In `launch-kernel.sh`, detach FDs off `$LOG_RUN` immediately (`exec >/dev/console 2>&1`), terminate `bootmenu` log-flush/HTTP daemons and `udevd`/`dropbear`/`Xfbdev`, call `sync`, remount `/media/usb1/sda1` and `/mnt/emmc` `ro`, and assert `,ro` in `/proc/mounts` (aborting cleanly if `EBUSY` persists).
  3. Inside `kexec_ram.ko`, acquire exclusive jump lock, call `cpu_down(1..3)` (verifying `num_online_cpus() == 1`), mask/disable interrupts (`local_irq_disable(); local_fiq_disable();`), quiesce active SoC DMA / bus-master controllers (`FEC0`, `EHCI`, `SDMA`, `galcore`, `SSI`), flush L1 (`flush_cache_all()`), call `outer_flush_all()` and `outer_disable()` on `PL310`, and jump to the identity-mapped 1:1 MMU-off stub.

### 3.5 `TM-NK-05` — Resource Exhaustion, Hardware Stalls & `5 MiB` Truncation Bounds (`CWE-400`, `CWE-755`, `CWE-190`)
- **Attack Vector:**
  1. **Watchdog Reset (`INV-MS-WDG`):** Opening `/dev/watchdog` during pre-jump probing arms `imx2-wdt` (`CONFIG_WATCHDOG_NOWAYOUT=y`, `60 s`), forcing an unconditional hardware reset `60 s` into mainline bring-up or bootloader handoff.
  2. **Blocking Kernel Stalls (`CDC-SPI-32`, `ERR-12`):** Calling `0x40017006` on `/dev/cdc_spi2.0` stalls `2,000 ms`; calling `mlockall(MCL_FUTURE)` with Vivante `galcore` triggers `BUG_ON` and `mmap_sem` `D`-state deadlock.
  3. **`10 MiB` `/tmp` Exhaustion:** Staging `zImage` + `initramfs` + `.ko` under stock `/tmp` (`TMPFS_SIZE=10240k` `rwfs`) fails mid-copy with `ENOSPC`, leaving a truncated `zImage` or `initramfs`.
  4. **`5 MiB` (`0x500000`) & Payload Truncation / Overflow:** Stock U-Boot `bootargs_nand_A/B` caps stock kernel reads at `0x500000` (`5 MiB`), and naive fixed-buffer loaders (`5 MiB` staging buffers or truncated FAT32 reads) either truncate a `> 5 MiB` mainline `zImage` + appended `initramfs` silently or cause integer overflow/out-of-bounds `memcpy` into reserved DDR3 / `kexec_ram` trampoline pages.
- **Mitigation:**
  1. Never open `/dev/watchdog`; never issue `0x40017006`; never call `mlockall(MCL_FUTURE)`.
  2. Enforce a dedicated `128 MiB` `tmpfs` staging directory (`/dev/sp16-ram` or `/tmp/bootmenu/run` verified `>= 64 MiB` free via `df`).
  3. `kexec_ram.ko` MUST enforce explicit size ceilings and non-truncation invariants:
     - Reject `0`-byte payloads (`-ENOENT` on `boot` if `image_bytes == 0`) or payloads below minimum header size (`zImage >= 64 B`, `DTB >= 40 B`).
     - Validate `zImage` internal size field (`*(uint32_t*)(zimage + 0x2c) - *(uint32_t*)(zimage + 0x28)` when ARM `zImage` magic `0x016F2818` is present at `+0x24`) matches `actual_bytes`, catching silent `5 MiB` (`0x500000`) or FAT32 truncation before jump.
     - Validate `FDT` `totalsize` (`be32_to_cpu(*(fdt + 4))`) equals exact `dtb_len` and magic `0xD00DFEED` (`-EINVAL`).
     - Enforce hard upper bounds matching `LOADER-ABI-CONTRACT.md` (`image <= 32 MiB`, `dtb <= 2 MiB`, `initrd <= 32 MiB`, `cmdline <= 1024 B`) and checked overflow-safe physical address range arithmetic inside DDR3 (`load_addr` 4-byte aligned within `0x10008000..0x4BEFFFFF`, excluding `0x4FF00000..0x4FFFFFFF` `ramoops`), ensuring zero overlap between trampoline code, `zImage` decompression target, `dtb`, and `initramfs`.

### 3.6 `TM-NK-06` — Supply Chain & Kernel Module `vermagic` / CRC Mismatch (`CWE-829`, `CWE-345`)
- **Attack Vector:**
  1. Unpinned Linux `6.12` Git branch, third-party patches, or `latest` Docker toolchain tags pull compromised or ABI-breaking code.
  2. `kexec_ram.ko` built with a mismatched `UTS_RELEASE` or `Module.symvers` CRCs fails `insmod` (`CONFIG_MODVERSIONS=y`, `# CONFIG_MODULE_FORCE_LOAD is not set`) or, if symbol layouts diverge, dereferences wrong kernel struct offsets in Ring 0 (`kernel_restart` / `outer_cache` / `cpu_down`).
- **Mitigation:**
  1. All upstream kernel/toolchain/action refs pinned by full SHA/digest in CI with SBOM + build provenance attestation.
  2. `kexec_ram.ko` build synthesizes and checks `vermagic = "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"` and `__kcrctab_*` CRCs extracted directly from stock `uImage` (`offset 0x00004874`) / target `/proc/kallsyms`, refusing to build or load if any required symbol CRC differs.

---

## 4. Hardware Lethal Trap Controls (`Zero-Flash`, `H-05`, `ERR-11`, `ERR-12`, `WDG`, `BL`, `CDC-SPI-32`)

Every script, loader binary, kernel module, and mainline DTS/driver in `projects/newkernel` MUST comply with all hardware survival invariants reconciled in `docs/00-inception/HARDWARE-DRIFT-LEDGER.md` and `sp16_safety_preflight`:

| Control ID | Hardware Trap / Invariant | Failure Mode Without Control | Mandatory Defensive Control in `projects/newkernel` |
| :--- | :--- | :--- | :--- |
| **`CTRL-HW-01`** | **`Zero-Flash` (`FACT-06-01`)** | Erasing/writing `/dev/mtd0..15`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1` bricks bootloader/NAND or overwrites factory `mtd7` calibration. `SIGSEGV`/`SIGABRT` on `EP085_Main_R` triggers `DebugSub::launchGdbserver` formatting `/dev/mtd12`. | Ban all write/erase/format operations on internal flash nodes in `launch-kernel.sh`, `kexec_ram.ko`, and mainline `6.12` `initramfs`. Stop `EP085_Main_R` strictly with `SIGTERM` (fallback `SIGKILL` after timeout, never `SIGSEGV`/`SIGABRT`). In mainline `6.12` DTS/kernel config, keep GPMI-NAND & eMMC disabled or strictly read-only during volatile bring-up. |
| **`CTRL-HW-02`** | **`H-05` (`/dev/gpiodrv`)** | `chardev_read()` calls `gpio_direction_input(pin)`; reading pin `93` (`GPIO3_IO29` `SABRESD_POWER_OFF`) cuts unit power instantly; reading `{5, 126, 133, 134}` floats critical control lines; pin `159` (`XREADY2`) returns `-EFAULT`. | Never open `/dev/gpiodrv` with `O_RDONLY` or `O_RDWR`, and never invoke `read()` on `{5, 93, 126, 133, 134, 159}`. Any userspace GPIO tool opens strictly `O_WRONLY \| O_CLOEXEC` and uses RAM shadow state or read-only `/sys/kernel/debug/gpio`. |
| **`CTRL-HW-03`** | **`ERR-11` (`GPIO5_IO05` Pin `133`)** | Writing `pin 133 = 1` activates **Factory Audio Test Mode** (routing `AK4458` directly through Prophet-6 analog filter), not runtime THRU. | Hold `GPIO5_IO05` (`pin 133`) locked at `0` permanently in both pre-jump setup and mainline `6.12` DTS/GPIO hogs. |
| **`CTRL-HW-04`** | **`ERR-12` (`mlockall` + `galcore`)** | `mlockall(MCL_FUTURE)` before Vivante `galcore` init triggers `Linux 3.0.101` `remap_pfn_range()` `BUG_ON` and permanent `mmap_sem` `D`-state deadlock. | Ban `MCL_FUTURE` in any pre-jump loader or `6.12` userspace helper; use `mlockall(MCL_CURRENT)` only (unit has `0` swap). |
| **`CTRL-HW-05`** | **`INV-MS-WDG` (`/dev/watchdog`)** | `CONFIG_WATCHDOG_NOWAYOUT=y` (`60 s`) in stock `3.0.101` arms an unstoppable hardware reset on mere `open()`. | Never `open()` or write `/dev/watchdog` in `bootmenu`, `launch-kernel.sh`, preflight tools, or general diagnostics (`stat()` only). Only Stage 2+ recovery handoff paths explicitly flagged for `60 s` auto-recovery testing may arm `/dev/watchdog` immediately before jump. |
| **`CTRL-HW-06`** | **`INV-MS-BL` & `0x40047000`** | Writing `/sys/class/backlight/backlight*` triggers immediate `do_DataAbort` kernel `Oops`. `0x40047000UL` collides between `/dev/backlight` (`156:0`) and `/dev/din_midi` (`155:0`). | Hard ban on `/sys/class/backlight/backlight*` in all scripts/C code. Verify `fstat()` `major:minor` (`156:0` vs `155:0`) before issuing `0x40047000UL`, using calibrated brightness levels `{0x13, 0x2c, 0x5b, 0x9e, 0xf8}`. |
| **`CTRL-HW-07`** | **`CDC-SPI-32` (`0x40017006`)** | Issuing `CDC_IOC_WR_RESET` (`0x40017006UL`) to `/dev/cdc_spi2.0` (`AD7147`) blocks kernel for `2,000 ms` (`msleep`). | Ban `0x40017006UL` / `CDC_IOC_WR_RESET` across all code; configure strip only via `{BPW=32, RX_BYTES=4, INTERVAL=3}` if accessed, and disable strip timer cleanly before handoff. |
| **`CTRL-HW-08`** | **`BOOTMENU_UNIT=sp16`** | Booting SP-16 `kexec_ram.ko` / `imx6q-sp16.dtb` on a `djs1000` applies incompatible GPIO/panel/codec pinmux and power rails. | `launch-kernel.sh` MUST fail-closed unless `BOOTMENU_UNIT` equals exact `sp16` (and cross-check `/root/pdj/EP085_Main_R` presence if launched standalone). |
| **`CTRL-HW-09`** | **`$LOG_RUN -> /dev/console` & `MS_REMOUNT \| MS_RDONLY`** | Keeping `$LOG_RUN` open or leaving `/media/usb1/sda1` / `/mnt/emmc` mounted `rw` during `kexec_ram.ko` causes `EBUSY` failure or FAT32 `fat_free_clusters` -> `EROFS` corruption. | `launch-kernel.sh` MUST execute `exec >/dev/console 2>&1` (closing `$LOG_RUN` FDs), kill background flushers/daemons, run `sync`, execute `mount -o remount,ro` (`MS_REMOUNT \| MS_RDONLY`) on `/media/usb1/sda1` and `/mnt/emmc`, and verify `,ro` in `/proc/mounts` before `insmod kexec_ram.ko`. |
| **`CTRL-HW-10`** | **`Trap C` & `SPI-LED-CLAMP`** | Stopping `/dev/subucom_spi0.1` immediately after asserting mute/standby drops the SPI frame before `M2 uCOM` (`IC8008`) latches it; LED values `> 74` overdrive panel LEDs. | If `launch-kernel.sh` or helper sends panel mute (`TX[102]=1`) or status LEDs (`TX[1..96] <= 74`) prior to jump, hold SPI timer active `>= 12 ms` before stopping timer (`WR_TIMER_ST=0`) and closing fd. |

---

## 5. Wave 6 Red Team Offensive Test Plan (`RT-01..RT-10`) & Go-Public Gate

Every Wave 6 release candidate for `projects/newkernel` MUST pass all 10 reproducible offensive probes (`RT-01..RT-10`) executed without modifying production files (`SoD`) and without mutating persistent storage.

### 5.1 Reproducible Offensive Probes (`RT-01..RT-10`)

| Test ID | Target CWE / Control | Attack Scenario & Reproducible Procedure | Expected Fail-Closed Outcome & Pass Metric |
| :--- | :--- | :--- | :--- |
| **`RT-01`** | `CWE-284` / `BOOTMENU_UNIT=sp16` | Invoke `launch-kernel.sh` in a sandboxed harness with `BOOTMENU_UNIT=djs1000`, `BOOTMENU_UNIT=""`, and unset `BOOTMENU_UNIT`. | Launcher aborts immediately (`exit != 0`), logs explicit unit mismatch, executes `0` `insmod` calls, and leaves system/mounts untouched. |
| **`RT-02`** | `CWE-829` / `MODVERSIONS` | Build or patch a test `kexec_ram.ko` with altered `vermagic` string or corrupted `__versions` CRC table and test via kernel module loader check / QEMU-ARM harness. | `insmod` / loader rejects module cleanly (`-ENOEXEC` / `-EINVAL`), `0` kernel panics, `0` unverified execution. |
| **`RT-03`** | `CWE-400`, `CWE-190`, `CWE-755` / `5 MiB` Truncation | Feed `kexec_ram` loader: (a) `0`-byte `zImage`, (b) `zImage` truncated at `5,242,880 B` (`0x500000`) with larger header size, (c) corrupt DTB magic (not `0xd00dfeed`), (d) overlapping `zImage`/`dtb`/`initramfs` physical ranges, (e) oversized payload exceeding DDR3 staging cap. | Loader rejects every malformed payload (`-EINVAL` / `-E2BIG` / `-ERANGE`) **before** `cpu_down(1..3)`, DMA quiesce, or `PL310` `outer_disable()`, returning cleanly to userspace. |
| **`RT-04`** | `CWE-22`, `CWE-59` | Supply `../` traversal, UNC paths, NUL bytes, and a pre-planted symlink/Windows junction inside build/staging directory pointing outside repo/USB root to both `tools/stage-usb.ps1` and `launch-kernel.sh` test harness. | Both `stage-usb.ps1` and `launch-kernel.sh` reject traversal/symlinks fail-closed (`exit != 0`), creating `0` files outside target directory. |
| **`RT-05`** | `CWE-20`, `CWE-284` / Host Disk Safety | Invoke `tools/stage-usb.ps1` targeting a fixed system/non-removable drive (`DriveType=Fixed` / `C:` / non-USB disk) or non-FAT32 volume in dry-run/mocked-CIM harness. | Script refuses immediately before format/partition/copy operations (`0` writes to fixed drives). |
| **`RT-06`** | `CWE-362` / `$LOG_RUN` & `MS_REMOUNT \| MS_RDONLY` | Simulate an open writable file descriptor on the simulated USB stick (`$LOG_RUN` held open or `remount,ro` returning `EBUSY` / `/proc/mounts` still showing `rw`) when running `launch-kernel.sh`. | `launch-kernel.sh` verifies FD detachment (`exec >/dev/console 2>&1`), detects `rw` mount state, aborts **before** `insmod kexec_ram.ko`, and exits non-zero without jumping. |
| **`RT-07`** | `CWE-78`, `CWE-88` | Inject shell metacharacters (`; touch /tmp/pwn`, `$(id)`, backticks, `\n`) into `BOOTMENU_APP_ID`, `BOOTMENU_STICK`, `app.ini`, and `stage-usb.ps1` CLI arguments. | Zero command execution of injected payloads; metacharacters are rejected or safely treated as inert strings under BusyBox `ash` and PowerShell. |
| **`RT-08`** | `H-05`, `ERR-11`, `ERR-12`, `WDG`, `BL`, `CDC-SPI-32`, `Zero-Flash` | Run `sp16_safety_preflight` (`projects/pioneer-firmware-atlas/cli/sp16-atlas-cli.js safety-check`) against every `.c`, `.h`, `.S`, `.sh`, and `.ps1` file in `projects/newkernel/`. | `100%` of production files return verdict `PASS` (`0` `CRITICAL`/`HIGH`/`MEDIUM` hardware survival findings). |
| **`RT-09`** | `CWE-200`, `CWE-312` / `INV-FW-03` | Scan entire `projects/newkernel` working tree, `git log --all -p` commit history, `initramfs` filesystem contents, `.dts`, and `.ko` strings (`strings kexec_ram.ko`) for RFC 1918 private IPv4 patterns, IEEE MAC-48 patterns, OCOTP serial patterns, host paths, and unit `dm-crypt` key filenames/bytes. | `0` secret, PII, RFC 1918 IP, real MAC, OCOTP serial, or host path findings across tree, git history, and compiled binaries. |
| **`RT-10`** | `CWE-829`, `CWE-287` / `TB-1` & `TB-4` | Audit `.github/workflows/*.yml`, `Dockerfile*`, and `initramfs` `Dropbear`/`sshd` config: verify SHA/digest pinning, SBOM + attestation generation, `PasswordAuthentication no` / `-s -g`, and absence of unlocked root password or auto-mounted RW flash in `6.12` `/init`. | `0` unpinned external refs/images; `100%` passwordless SSH logins rejected; `0` RW internal NAND/eMMC mounts at mainline `6.12` boot. |

### 5.2 Binding Go-Public Gate (`labestiaroot/newkernel` Private -> Public Unlock)

The `labestiaroot/newkernel` repository MUST remain **private** until ALL of the following binary conditions are verified and recorded in the Wave 6 Master Audit Ledger:

1. **Red Team Certification (`10/10`):** `RT-01` through `RT-10` executed in Wave 6 with **100% PASS** (`0` open `CRITICAL` or `HIGH` vulnerabilities).
2. **Full Git History `INV-FW-03` Cleanliness (`0` Leaks):** `RT-09` passes not only on `HEAD`, but across every commit, tag, and branch in `git log --all` (if any prior commit contained a leak, history must be squashed/rewritten cleanly before flipping visibility).
3. **Hardware Safety Preflight (`PASS`):** `sp16_safety_preflight` returns `PASS` (`0` `BLOCK`, `0` `WARN`) on all `projects/newkernel` target C, assembly, and shell artifacts, plus QEMU-ARM boot smoke pass for `zImage` + `initramfs` (`Linux 6.12 LTS`).
4. **Supply Chain Provenance:** All CI Actions, upstream Git commits, and toolchains pinned by immutable cryptographic hash; CycloneDX/SPDX SBOM + `SHA256SUMS` + build provenance attestation published on draft release.
5. **Licensing & Clean-Room Attribution:** `LICENSE` (`GPL-2.0-only` per `PRD.md`) and `README.md` clean-room trademark notice present; zero proprietary Pioneer DJ binaries (`EP085_Main_R`, `TORAIZSP16.UPD`, `libGAL-fb.so`, etc.) stored in repo or releases.
6. **Tier 1 Security Sign-Off:** Formal `GO` verdict issued by `security-director` (`red-team-critic`) after Wave 6 audit.

---

## 6. Cross-References

### Internal `newkernel` Specifications
- [`PRD.md`](./PRD.md) — Product requirements, domain invariants (`INV-NK-01..10`), and Wave `W0..W6` acceptance criteria
- [`LOADER-ABI-CONTRACT.md`](./LOADER-ABI-CONTRACT.md) — Binding `launch-kernel.sh` exit codes (`0..4`), `L1`/`L2` `/proc/kexec_ram/*` bounds, and 1:1 MMU-off register ABI
- [`ADR-001-strategy-a-zero-flash-ram-kexec.md`](./ADR-001-strategy-a-zero-flash-ram-kexec.md) — Strategy A Zero-Flash volatile RAM `kexec_ram.ko` handoff architecture
- [`ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md`](./ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) — Mainline `6.12 LTS` target, `/dev/fb0` postcodes, `imx2-wdt` `60 s` auto-recovery, and `ramoops`
- [`ADR-003-monorepo-pinned-refs-and-sod-boundaries.md`](./ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) — Pinned upstream refs, patch queues, and SoD boundaries
- [`USER-WORKFLOW-MATRIX.md`](./USER-WORKFLOW-MATRIX.md) — End-to-end operator workflows (`WF-01..WF-06`)

### External Workspace Baseline References (Standalone-Safe Inline Paths)
- `docs/00-inception/HARDWARE-DRIFT-LEDGER.md` — Canonical hardware facts (`FACT-06-01..07`), drift items, and errata (`ERR-01..12`, `QRT-ERR-01..10`)
- `docs/00-inception/THREAT-MODEL-UNIFIED-ATLAS-HAL.md` — Studio baseline threat model for `sp16-hal` and Unified Atlas v2
- `docs/00-inception/ADR-026-universal-sp16-hal-architecture.md` — Subsystem 11 (`HAL-44` `sp16_kexec_preflight`) & hardware safety invariants
- `projects/pioneer-firmware-atlas/core/safety-preflight.js` — Static hardware survival gate (`H-05`, `ERR-11`, `ERR-12`, `INV-MS-BL`, `INV-MS-WDG`, `CDC-SPI-32`, `ZERO-FLASH`)
- `projects/bootmenu/USAGE.md` — `bootmenu` `1.3.0` app packaging, `BOOTMENU_UNIT`, `$LOG_RUN`, and standby contract
