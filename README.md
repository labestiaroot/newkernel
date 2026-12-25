# `newkernel` — Zero-Flash Mainline Linux 6.12 LTS for TORAIZ SP-16

> **Non-destructive, RAM-only live Linux `6.12.120` LTS (`ARMv7` + `PREEMPT` + IRQ threading + `etnaviv`/Mesa) for the Pioneer DJ TORAIZ SP-16 (`i.MX6Q`), launched from a removable FAT32 USB stick via `bootmenu 1.3.0` and `kexec_ram.ko`.**
>
> Unplug the USB stick and power-cycle the unit at any time to boot straight back into untouched stock firmware.

| Attribute | Specification |
| :--- | :--- |
| **Target Hardware** | Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `1 GiB` DDR3, stock `Linux 3.0.101-2790-gc248ed7`) |
| **Target Kernel** | Mainline Linux `6.12.120` LTS (`ARMv7`, `PREEMPT` + IRQ threading, `CWX4352` `imx-drm`, `etnaviv` deferred to Stage 5A, zero `galcore` blobs) |
| **Boot Mode** | Strategy A Zero-Flash Volatile DRAM `kexec` via `bootmenu 1.3.0` (`0` flash/NAND writes) |
| **Version & License** | `v1.0.0` · `GPL-2.0-only` ([`LICENSE`](LICENSE)) |
| **Verification Status** | Host/CI/QEMU **`97/97 OK`** (`e229c32`), PR #11 **`10/10` CI green** (`181317d`). **Physical SP-16 HIL `[OBSERVED-HW-LIVE]`:** `6.12.120-sp16 #22` booted RAM-only via `kexec_ram.ko` (`nohz_full=3 rcu_nocbs=3`), 4-core SMP online (`0-3`, `CPU3=13` twd/60 s), WDOG1 soak `73.15 s`, Dropbear SSH live `4.47 s`, clean `imx-drm`/`CWX4352`/`pwm-backlight 5/5`, PFUZE100 1.25 V LDO-bypass rails, I2C0 codecs present, eMMC read-only (ZERO-FLASH intact). Stage 5B (`imx-sdma`/`sdma-imx6q.bin`) is the next claimed step. See [`docs/HIL-WAVE7-REPORT.md`](docs/HIL-WAVE7-REPORT.md) and [`docs/DEV-GROUP-ROADMAP.md`](docs/DEV-GROUP-ROADMAP.md). |

---

## Boot Flow (`Strategy A` RAM Handoff)

```mermaid
flowchart LR
    USB["FAT32 USB Stick<br/>apps/live-kernel/"] --> BM["bootmenu 1.3.0<br/>autoexec.bin"]
    BM --> SH["launch-kernel.sh<br/>remount,ro + LOG_RUN -> /dev/console"]
    SH --> KO["kexec_ram.ko<br/>cpu_down(1..3) + PL310 off"]
    KO --> STUB["ARMv7 1:1 MMU-Off Stub<br/>SCTLR clear + relocate"]
    STUB --> LINUX["Linux 6.12.120 LTS + /init<br/>DTB + fb0 + eth0"]
```

---

## Does This Include Everything to Deploy? (In the Box vs. BYO)

| Component | Included / Source | Contents & Notes |
| :--- | :--- | :--- |
| **Included in `newkernel` / Release Zip (`apps/live-kernel/`)** | Built by [`.github/workflows/release.yml`](.github/workflows/release.yml) or local build | `app.ini`, `launch-kernel.sh`, `hello_probe.ko`, `kexec_ram.ko`, `zImage-sp16-dtb` (`Linux 6.12.120` + `imx6q-toraiz-sp16.dtb` + minimal `/init` + `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`), `imx6q-toraiz-sp16.dtb`, `locks/`, `SHA256SUMS.txt` |
| **Provided Separately (`bootmenu 1.3.0`)** | User-supplied on FAT32 USB root | `autoexec.bin` on the root of your FAT32 MBR USB stick to launch the `apps/live-kernel/` folder app |
| **Optional for Interactive SSH (`eth0`)** | BYO static `ARMv7` binaries at build time | Static `ARMv7` `busybox` (`/bin/sh`, `/sbin/ip`) & `dropbear` + your SSH public key passed via `SP16_ARM_BUSYBOX` / `SP16_ARM_DROPBEAR` when running [`kernel/build.sh`](kernel/build.sh) |

---

## 3-Step Quick Start

1. **Stage onto a `bootmenu`-enabled FAT32 USB stick:**
   - **Option A (Release Zip):** Extract `newkernel-live-kernel-1.0.0.zip` (`apps/live-kernel/`) onto the root of your FAT32 MBR USB stick alongside `bootmenu 1.3.0` (`autoexec.bin`).
   - **Option B (Windows Stager):** Verify first with `-DryRun`, then stage onto your removable FAT32 USB drive (`DriveType=2`, `BusType=USB`):
     ```powershell
     .\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -DryRun
     .\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out
     ```
2. **Launch on SP-16:** Insert the USB stick, power on into `bootmenu`, and select **Live Kernel (RAM)**.
3. **Return to stock:** Unplug the USB stick and power-cycle the SP-16 to boot unmodified stock firmware.

> **First-Time Bring-Up & Full Build Guide:** See [USAGE.md](USAGE.md) for full cross-compilation instructions, USB directory layout, optional SSH setup, and staged safe bring-up (`Stage 0` -> `Stage 1` -> `Stage 2` -> `Stage 3`).

---

## Zero-UART Visual Diagnostics (`fb0` Postcodes)

Production SP-16 PCBs have no exposed UART header. Every stage paints an `800x480` RGB565 horizontal band on `fb0`, backed by `WDOG1` (`60 s` automatic recovery reset) and `ramoops` (`0x4FF00000..0x4FFFFFFF`):

| Band | Color | Stage / Meaning |
| :---: | :--- | :--- |
| **`0`** | **Amber** | `kexec_ram.ko` armed (`WDOG1` + `ramoops` marker written, pre-jump quiesce) |
| **`1`** | **Cyan** | `stub/kexec_trampoline.S` (`1:1` MMU-off stub relocating `zImage-sp16-dtb`) |
| **`2`** | **Blue** | Mainline `Linux 6.12.120` kernel `fb0` early boot |
| **`3`** | **Magenta** | `/init` (`stage3_init`) mounted `/proc`, `/sys`, `/dev` & collected `ramoops` |
| **`4`** | **Yellow** | `eth0` (`LAN8720A-CP`, `${SP16_IP}`) network interface configured |
| **`5`** | **Green** | Userspace ready (Dropbear SSH listening when bundled) |
| **`ERR`** | **Red** | Fatal preflight / mount / init failure (preserved in `ramoops`, `WDOG1` recovers) |

An app start shows no bands, so the user does not see debug output. `launch-kernel.sh --bands` shows the loader's bands again.

---

## Safety & Clean-Room Invariants

- **Zero-Flash (`ZERO-FLASH`):** `newkernel` never writes to `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`, and never opens `/dev/watchdog` in userland.
- **Exact Stock `vermagic`:** Out-of-tree `kexec_ram.ko` and `hello_probe.ko` match `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` against [`stock-kbuild/Module.symvers`](stock-kbuild/Module.symvers) (`5,099` exports).
- **Safe Handoff:** Before `kexec`, `$LOG_RUN` detaches to `/dev/console`, filesystems remount read-only (`MS_REMOUNT | MS_RDONLY`), `cpu_down(1..3)` parks secondary cores, and `PL310` outer cache flushes and disables cleanly.
- **Clean-Room (`INV-FW-03`):** Zero proprietary binaries, `dm-crypt` key filenames/bytes, private RFC 1918 LAN IPs, non-placeholder MAC addresses, OCOTP serials, or local host paths.

---

## Documentation & Governance

| Document | Scope |
| :--- | :--- |
| [USAGE.md](USAGE.md) | End-to-end build, USB layout, SSH setup & safe staged bring-up (`Stage 0`–`Stage 3`) |
| [docs/HIL-WAVE7-REPORT.md](docs/HIL-WAVE7-REPORT.md) | Wave 7A/7B real-hardware SP-16 HIL report, 11 silicon root causes (`41a3187`), & collaborator handoff |
| [docs/DEV-GROUP-ROADMAP.md](docs/DEV-GROUP-ROADMAP.md) | Shareable English dev-group roadmap (done/proven, claimed Stage 5B scope, parallel zero-overlap workstreams, safety guardrails) |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Contributor workflow, clean-room `INV-FW-03`, SoD rules & local test gates |
| [SECURITY.md](SECURITY.md) | Hardware safety guardrails, vulnerability disclosure & supply-chain policy |
| [CHANGELOG.md](CHANGELOG.md) | Keep a Changelog `1.1.0` release history (`0.0.1`–`1.0.0` + `[Unreleased]`) |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Wave 0–8 roadmap, Stage 0–5 bring-up checkpoints & Wave 7 HIL status |
| [docs/FILE-MAP.md](docs/FILE-MAP.md) | Repository topology and directory ownership boundaries |
| [docs/atlas/INDEX.md](docs/atlas/INDEX.md) | Code-First Architecture Atlas (`01..04.md` + `newkernel-atlas-index.json`) |
| [docs/02-qa/WAVE6-CERTIFICATION-REPORT.md](docs/02-qa/WAVE6-CERTIFICATION-REPORT.md) | Forensic QA (`65/65`), Mutation (`12/12` / `31/31`), Chaos & Red Team (`10/10`) certification report |

---

## Repository Layout & Local Verification

| Path | Role |
| :--- | :--- |
| [`VERSION`](VERSION) / [`CHANGELOG.md`](CHANGELOG.md) | Semantic version (`1.0.0`) and release notes |
| [`bootmenu-app/`](bootmenu-app/README.md) | `bootmenu 1.3.0` folder-app descriptor (`app.ini`) and `launch-kernel.sh` preflight launcher |
| [`stock-kbuild/`](stock-kbuild/README.md) | Stock `3.0.101` `Module.symvers` (`5,099` symbols), Kbuild prep, and `hello_probe.ko` |
| [`loader/`](loader/README.md) & [`stub/`](stub/README.md) | `kexec_ram.ko` (`L1`/`L2` ABI, `WDOG1`, `ramoops`), C99 validator, and `<= 4 KiB` ARMv7 stub |
| [`kernel/`](kernel/README.md) & [`initramfs/`](initramfs/README.md) | Pinned `6.12.120` LTS config, `imx6q-toraiz-sp16.dts`, `/init`, `fb_postcode`, `ramoops`, `rt_audio` |
| [`userspace/`](userspace/README.md) | For apps on 6.12: drawing with the 2D core, colours of the whole screen |
| [`toolchain/`](toolchain/README.md) & [`tools/`](tools/AGENTS.md) | Digest-pinned Dockerfiles, clean-room/changelog/link gates, and `stage-usb.ps1` |
| [`tests/`](tests/README.md) | Forensic test suites (`Wave 0`–`Wave 6` + `qemu-smoke.sh`) |

Run the full host verification suite locally:

```sh
python3 -m py_compile tools/*.py stock-kbuild/*.py tests/*.py
python3 tools/changelog.py --check "$(cat VERSION)"
python3 tools/check-cleanroom.py --root .
python3 tools/check-markdown-links.py --root .
python3 -m unittest discover -s tests -v
sh tests/run-all.sh
sh tests/qemu-smoke.sh   # Requires built out/zImage-sp16-dtb + qemu-system-arm
```

---

## License & Affiliation

Licensed under the GNU General Public License v2.0 only (`GPL-2.0-only`). See [`LICENSE`](LICENSE).

This is an independent community project and is not affiliated with or endorsed by Pioneer DJ or AlphaTheta.
