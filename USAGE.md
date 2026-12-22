# Using `newkernel` — Strategy A Zero-Flash Deployment & Build Guide

> **Target Hardware:** Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `DWX3864`, stock `Linux 3.0.101-2790-gc248ed7`)  
> **Release Baseline:** `v1.0.0` (`GPL-2.0-only`, [`CHANGELOG.md`](CHANGELOG.md), [`README.md`](README.md))  
> **Zero-Flash Safety Guarantee:** `newkernel` boots Mainline `Linux 6.12.120-sp16` strictly inside volatile DDR3 RAM (`0x12000000`) from a removable FAT32 USB stick. It **never** flashes or mounts `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. Unplugging the USB stick and power-cycling restores unmodified stock firmware immediately.

---

## 1. Overview: What's Included vs. What You Provide

### 1.1 What `newkernel` Provides
`newkernel` provides the complete **Strategy A** kernel loader, trampoline, mainline kernel build pipeline, embedded diagnostic `initramfs`, and USB staging tooling:
- **Release Bundle (`newkernel-live-kernel-1.0.0.zip`) / Build Outputs:**
  - `apps/live-kernel/app.ini` ([`bootmenu-app/app.ini`](bootmenu-app/app.ini)) and `apps/live-kernel/launch-kernel.sh` ([`bootmenu-app/launch-kernel.sh`](bootmenu-app/launch-kernel.sh))
  - `apps/live-kernel/hello_probe.ko` (Stage 0 `vermagic` smoke probe)
  - `apps/live-kernel/kexec_ram.ko` (Stage 1–3 volatile RAM kexec loader matching `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`)
  - `apps/live-kernel/zImage-sp16-dtb` (`<= 16 MiB` Mainline `6.12.120-sp16` with appended DTB and embedded `initramfs`)
  - `apps/live-kernel/imx6q-toraiz-sp16.dtb` (standalone Device Tree blob)
  - `apps/live-kernel/locks/` (`stock-kbuild` and `kernel` upstream lockfiles) and `apps/live-kernel/SHA256SUMS.txt`
- **Built-In Diagnostic CLI Binaries (inside `initramfs` `/bin` & `/sbin`):** `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, `sp16-dsf-probe`, `sp16-wdt-keeper`, plus static C PID 1 `/init` (`stage3_init.c`).
- **Windows Host USB Stager:** [`tools/stage-usb.ps1`](tools/stage-usb.ps1) (`DriveType=2`, `FAT32`, `BusType=USB` enforced).

### 1.2 What You Provide Separately
1. **`bootmenu 1.3.0` (`autoexec.bin` at USB root):** Required on the root of your FAT32 MBR USB stick so the stock SP-16 displays the launch menu and invokes `apps/live-kernel/launch-kernel.sh` (`BOOTMENU_UNIT=sp16`).
2. **Optional Static ARMv7 `busybox` + `dropbear` + `authorized_keys`:** Only needed if you want an interactive `eth0` SSH shell on top of the built-in minimal `initramfs` and diagnostic binaries (via `SP16_ARM_BUSYBOX` and `SP16_ARM_DROPBEAR` during `initramfs` build).

> [!NOTE]
> **Verification Scope (`v1.0.0` + Wave 7–9 on `main`):** Host/CI QA runs `10/10` CI checks (`109/109`+ executable host/contract tests via `sh tests/run-all.sh`, plus Wave 9 `sp16boot` contract tests), QEMU ARMv7 `sabrelite` boots 4-core SMP `6.12.120-sp16` cleanly (`2.09 s`), and physical SP-16 HIL (`[OBSERVED-HW-LIVE]`) verified RAM-only `6.12.120-sp16` boot, 4-core SMP (`nohz_full=3 rcu_nocbs=3`), `WDOG1` soak (`73.15 s`), `eth0` Dropbear SSH (`4.47 s`), `imx-drm`/`pwm-backlight`, and `PFUZE100` `1.25 V` LDO-bypass rails. See [`docs/HIL-WAVE7-REPORT.md`](docs/HIL-WAVE7-REPORT.md) and [`docs/DEV-GROUP-ROADMAP.md`](docs/DEV-GROUP-ROADMAP.md).

---

## 2. Exact USB Stick Layout (`FAT32 MBR`)

Format a removable USB flash drive with an **MBR** partition table and a single **FAT32** primary partition (`BOOTMENU_STICK`, mounted on the SP-16 at `/media/usb1/sda1`):

```text
<USB_ROOT>/                              (FAT32 MBR primary partition)
├── autoexec.bin                         (Provided by bootmenu 1.3.0)
└── apps/
    └── live-kernel/
        ├── LICENSE
        ├── VERSION
        ├── CHANGELOG.md
        ├── app.ini                      (exe=launch-kernel.sh, data=none, gui=none, run_from=stick)
        ├── launch-kernel.sh             (chmod 0755; POSIX ash preflight + RO remount + kexec)
        ├── hello_probe.ko               (Stage 0 vermagic smoke module)
        ├── kexec_ram.ko                 (Stage 1-3 volatile RAM kexec module)
        ├── zImage-sp16-dtb              (Mainline 6.12.120-sp16 + appended DTB + initramfs)
        ├── imx6q-toraiz-sp16.dtb        (Standalone SP-16 DTB)
        ├── locks/
        │   ├── stock-kbuild.upstream-ref.lock.json
        │   └── kernel.upstream-ref.lock.json
        └── SHA256SUMS.txt                (Verified via openssl dgst -sha256 before launch)
```

---

## 3. Option A — Deploy Prebuilt Release Bundle onto USB

1. **Extract Release Bundle onto the Removable USB Root:**
   Unzip `newkernel-live-kernel-1.0.0.zip` directly to the root of your FAT32 MBR USB drive (so `apps/live-kernel/` sits alongside your `autoexec.bin`), then verify the inner `SHA256SUMS.txt`:
   ```sh
   unzip -q newkernel-live-kernel-1.0.0.zip -d /mnt/usb_stick
   (cd /mnt/usb_stick/apps/live-kernel && sha256sum -c SHA256SUMS.txt)
   ```
2. **Stage from Windows PowerShell (`tools/stage-usb.ps1`):**
   If staging local build artifacts from `./out` (together with `./bootmenu-app` via `-BootmenuAppDir` and optional `-CleanTarget` pruning) onto drive letter `E:`, always dry-run first:
   ```powershell
   .\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -BootmenuAppDir .\bootmenu-app -CleanTarget -DryRun
   .\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -BootmenuAppDir .\bootmenu-app -CleanTarget
   ```
   [`tools/stage-usb.ps1`](tools/stage-usb.ps1) refuses fixed disks (`DriveType != 2`), non-FAT32 volumes, non-USB buses (`BusType != USB`), symlinks/junctions (`ReparsePoint`), path traversal (`..`), and any reference to `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`, and writes `SHA256SUMS.txt` atomically.

---

## 4. Option B — Build from Source (Linux / WSL2 / Digest-Pinned Docker)

Run from `${WORKSPACE_ROOT}/projects/newkernel` on Ubuntu/Debian/WSL2 (or inside the digest-pinned containers [`toolchain/stock-3.0.101/Dockerfile`](toolchain/stock-3.0.101/Dockerfile) and [`toolchain/mainline-6.12/Dockerfile`](toolchain/mainline-6.12/Dockerfile)):

```sh
# 1. Prepare stock 3.0.101 Kbuild headers and build Stage 0 out/hello_probe.ko
sh stock-kbuild/build-symvers.sh
python3 stock-kbuild/extract_symvers.py --check-abi out/hello_probe.ko --symvers stock-kbuild/Module.symvers

# 2. Build Stage 1-3 out/kexec_ram.ko and verify exact stock vermagic + symbol CRCs
sh loader/build-loader.sh
modinfo -F vermagic out/kexec_ram.ko
# Expected: 3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7
python3 stock-kbuild/extract_symvers.py --check-abi out/kexec_ram.ko --symvers stock-kbuild/Module.symvers

# 3. Build Mainline 6.12.120-sp16 (out/zImage-sp16-dtb <= 16 MiB + out/imx6q-toraiz-sp16.dtb)
WORK_DIR=/tmp/sp16-nk-work sh kernel/build.sh
ls -lh out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb

# 4. Verify locally in QEMU ARMv7 (sabrelite) without touching physical hardware
sh tests/qemu-smoke.sh
```

### 4.1 `SP16_SDMA_FW` Firmware Build Option (`kernel/build.sh`)

To keep zero proprietary blobs in git (`INV-FW-03`), [`kernel/build.sh`](kernel/build.sh) provisions `imx/sdma/sdma-imx6q.bin` (`v3.6`) at build time into `CONFIG_EXTRA_FIRMWARE` for `CONFIG_IMX_SDMA=y`:

- **Default (automatic verified fetch):** Fetches `sdma-imx6q.bin` from the pinned `linux-firmware.git` commit and validates its SHA-256 digest before embedding into the kernel image.
- **`SP16_SDMA_FW=/path/to/sdma-imx6q.bin`:** Uses an offline local copy (still verified against the expected SHA-256 digest; mismatches abort the build).
- **`SP16_SDMA_FW=none`:** Skips bundling the RAM script so `imx-sdma` uses i.MX6Q ROM scripts only (SSI audio DMA uses ROM scripts; ECSPI TX DMA falls back to PIO without the `mcu_2_ecspi` RAM script).

> [!TIP]
> Setting `WORK_DIR=/tmp/sp16-nk-work` (or `$HOME/builds/...` in WSL2) keeps Linux kernel build trees on a fast native POSIX ext4 filesystem while outputting final binaries into `out/`.

---

## 5. Mainline 6.12 Hardware Interfaces: Audio, USB-A vs. USB-B & SSH

### 5.1 Triple-SSI Audio & Clocking (`anaclk1`, `imx-sp16`)

- **Root Clock (`anaclk1`):** `IC3502` (`CY2302SXI-1`, gated by `GPIO7_IO12` `CLK_CONT`) supplies **`anaclk1 = 45.1584 MHz`** (`45158400 Hz`, `1024 fs`) with `pioneer,fixed-baudclk` (`SSI1 PM=1`, `SSI2 PM=7`, matching stock).
- **Machine Driver (`imx-sp16`, `CONFIG_SND_SOC_IMX_SP16=y`):** Exposes two stock-compatible ALSA sound cards matching the stock codec register setup (`pioneer,stock-codec-setup`), with shared active-LOW `ADDA_xRST` (`GPIO4_IO30`) hogged `output-high` on `&gpio4`:
  - **`ak4458audio`** (`hw:ak4458audio,0`) — `SSI1 -> AK4458VN` (`DSP_B`, CPU `16x16` / codec `TDM256` `8x32`).
  - **`ak4452audio`** (`hw:ak4452audio,0`, `hw:ak4452audio,1`) — `SSI2 -> AK4452 #0 + AK5386VT` (clock provider) and `SSI3 -> AK4452 #1 + AK5386VT` (strictly clock consumer of `SSI2` via AUDMUX port 7 -> port 2).
- **Open ALSA Devices by Card ID (Not Card Index):** Always open **`hw:ak4458audio,0`**, **`hw:ak4452audio,0`**, and **`hw:ak4452audio,1`** by card ID rather than hardcoded numeric card indices (`hw:0,0` / `hw:1,0`), since probe order can vary. On `ak4452audio`, PCM 1 takes its clocks from PCM 0 and the kernel does not start them for it. Start PCM 0 first and keep it running while PCM 1 runs. Do not call `snd_pcm_link()`, and tear down Triple-SSI streams slave-first (`RED-09`: `pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`).

### 5.2 USB-A Host vs. USB-B Device Mapping

- **Front USB-A Stick Port (`&usbotg`):** Mapped to the i.MX6Q OTG core (`0x02184000`, `dr_mode = "host"`, `disable-over-current`). `&usbh1` (`0x02184200`) configures `IC502` (`TPS2557DRB`) `USBPWR_EN` (`GPIO4_IO15`) and `USBPWR_OC` (`GPIO4_IO14`, retained on `pinctrl_usbh1` with `disable-over-current`).
- **Rear USB-B Computer Port (Epson `S2R72V27`):** Wired to the external **Epson `S2R72V27`** (`IC4100`) USB device controller on the 16-bit **EIM** bus (`stock s1r72v27`), **not** i.MX OTG ConfigFS — so setting `&usbotg` to `host` has zero conflict with rear USB-B device mode.

### 5.3 Optional Interactive `eth0` SSH Setup

The default [`initramfs/build-initramfs.sh`](initramfs/build-initramfs.sh) builds static `/init` (`stage3_init.c`) and the diagnostic CLI tools (`sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, `sp16-dsf-probe`, `sp16-wdt-keeper`). To embed an interactive shell and key-only SSH server inside `zImage-sp16-dtb`:

1. Supply static 32-bit ARM EABI (`armhf`) binaries for BusyBox and Dropbear (`dropbearmulti` / `dropbear`):
   ```sh
   SP16_ARM_BUSYBOX=/path/to/busybox-armv7 \
   SP16_ARM_DROPBEAR=/path/to/dropbear-armv7 \
   sh initramfs/build-initramfs.sh
   ```
2. Place your SSH public key(s) in `/etc/dropbear/authorized_keys` (or `SP16_DROPBEAR_KEYS`) inside the initramfs rootfs before running `WORK_DIR=/tmp/sp16-nk-work sh kernel/build.sh`.
3. [`initramfs/init`](initramfs/init) brings `eth0` up using `sp16_ip=${SP16_IP}/24` from the kernel command line (or `${SP16_IP}`, defaulting to link-local **`169.254.16.16/16`** if unset), waits up to `6 s` for `eth0` carrier (`SP16_NET_CARRIER`), and launches Dropbear with **`-s -g -j -k`** (key-only authentication; `-R` auto-generates host keys when absent; password and empty-password root logins disabled). `launch-kernel.sh` also forwards the stock `eth0` MAC automatically via `fec.macaddr=`.
4. Connect from your workstation:
   ```sh
   ssh -i "${SP16_SSH_KEY}" -o IdentitiesOnly=yes "root@${SP16_IP}"
   ```

---

## 6. Safe Staged First-Time Bring-Up Sequence

Execute stages sequentially on the SP-16, verifying each stage before advancing:

1. **Stage 0 (`hello_probe.ko` Vermagic Smoke):** Verify `insmod out/hello_probe.ko` -> `dmesg` -> `rmmod hello_probe` (`rc=0`) on stock `3.0.101`.
2. **Dry-Run Preflight (`--preflight-only`):** Confirm `BOOTMENU_UNIT=sp16`, `SHA256SUMS.txt` parity, and passive `/proc/[0-9]*/fd` watchdog cleanliness before any live kexec:
   ```sh
   BOOTMENU_UNIT=sp16 sh /media/usb1/sda1/apps/live-kernel/launch-kernel.sh --preflight-only
   ```
3. **Stage 2 (Zero-UART Watchdog & `ramoops` Verification):** Run with `SP16_WDT_TIMEOUT_SEC=60` and `SP16_RAMOOPS_PROBE=1`, confirm `/dev/fb0` bands, verify `<= 60 s` `WDOG1` reset back to unmodified stock `v1.60`, and validate `0x4FF00000` retention — follow [`docs/01-bringup/STAGE2-ZERO-UART-RUNBOOK.md`](docs/01-bringup/STAGE2-ZERO-UART-RUNBOOK.md).
4. **Stage 3 (Mainline `6.12.120-sp16` + `eth0` SSH):** Launch `zImage-sp16-dtb`, observe `/dev/fb0` transition to Band `5` (`Green`), and log in over `eth0` (`LAN8720A-CP` RMII) — follow [`docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md`](docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md).
5. **Stage 4–5 (RT SLA & Peripherals):** Certify `cyclictest` `p99 < 150 us`, `etnaviv` DRM/KMS, Triple-SSI `45.1584 MHz` (`anaclk1`) audio (`hw:ak4458audio,0` / `hw:ak4452audio,0`/`1`, `RED-09`), and `spidev`/`libgpiod`/`UART2` — follow [`docs/01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](docs/01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md).

---

## 7. Zero-UART `/dev/fb0` Postcodes, Exit Codes & Instant Recovery

### 7.1 `/dev/fb0` `800x480` RGB565 Visual Postcode Bands ([`LOADER-ABI-CONTRACT.md`](docs/00-inception/LOADER-ABI-CONTRACT.md))

| Band | Row Range (`y`) | RGB565 Hex | Colour | Boot Checkpoint |
| :---: | :---: | :---: | :--- | :--- |
| **`0`** | `0 .. 79` | `0xFC00` | **Amber** | Pre-handoff / `kexec_ram.ko` quiesce (`cpu_down(1..3)`, `PL310` disable) |
| **`1`** | `80 .. 159` | `0x07FF` | **Cyan** | `stub/kexec_trampoline.S` (`1:1` MMU-off chunk relocation before jump) |
| **`2`** | `160 .. 239` | `0x001F` | **Blue** | Kernel `stext` / Early MMU bring-up |
| **`3`** | `240 .. 319` | `0xF81F` | **Magenta** | `setup_arch` / Device Tree (`imx6q-toraiz-sp16.dtb`) parse |
| **`4`** | `320 .. 399` | `0xFFE0` | **Yellow** | Embedded `initramfs` `/init` userspace start |
| **`5`** | `400 .. 479` | `0x07E0` | **Green** | `eth0` (`LAN8720A-CP`) + Dropbear SSH ready (`WF-05`) |
| **`ERR`** | `400 .. 479` | `0xF800` | **Red** | Panic / Fatal boot fault override |

### 7.2 `launch-kernel.sh` Exit Codes (`0..4`)

| Exit Code | Symbol | Meaning & Recovery |
| :---: | :--- | :--- |
| **`0`** | `EXIT_OK` | Preflight passed (`--preflight-only`) or `kexec_ram.ko` staged cleanly. |
| **`1`** | `EXIT_UNIT_GUARD` | `BOOTMENU_UNIT != "sp16"`, unsupported `uname -r`, or invalid `SP16_WDT_TIMEOUT_SEC` / `SP16_RAMOOPS_PROBE`. Zero daemons stopped; zero disk changes. |
| **`2`** | `EXIT_MISSING_PAYLOAD` | Missing `kexec_ram.ko` / `zImage-sp16-dtb` or `SHA256SUMS.txt` mismatch (`openssl dgst -sha256`). Re-stage USB bundle cleanly. |
| **`3`** | `EXIT_RO_REMOUNT_FAIL` | `/mnt/emmc` or USB stick failed `mount -o remount,ro` (`EBUSY` / open `$LOG_RUN`). Aborts safely **before** `insmod` to prevent FAT32 `EROFS` corruption. |
| **`4`** | `EXIT_INSMOD_OR_STAGE_FAIL` | `insmod kexec_ram.ko` failed (`vermagic`/CRC mismatch) or staging rejected; storage remains `ro` and control unwinds cleanly. |

### 7.3 Instant Recovery to Unmodified Stock Firmware

If any experiment stalls or you wish to return to Pioneer DJ stock `v1.60`:
1. If `SP16_WDT_TIMEOUT_SEC=60` was armed, wait **`<= 60 s`** for `imx2-wdt` (`WDOG1` `0x020BC000`) to reset the unit automatically.
2. Otherwise disconnect the `12 V` DC power adapter, **unplug the USB stick**, and power the SP-16 back on — stock `U-Boot 2009.08` boots unmodified `mtd3` NAND `v1.60` immediately.

---

## 8. Related Documentation

- [`CONTRIBUTING.md`](CONTRIBUTING.md) — Branching, 10-job CI/CD, CD auto-merge, and contributor workflow
- [`SECURITY.md`](SECURITY.md) — Hardware survival traps, CI/CD security model, and vulnerability reporting
- [`docs/DEV-GROUP-ROADMAP.md`](docs/DEV-GROUP-ROADMAP.md) — Shared `sp16-hal` (`6.12`-only), `sp16boot`, and driver workstreams for **SP16:LIVE**, **DriftOS**, and **Ember16 / sp16-app**
- [`docs/HIL-WAVE7-REPORT.md`](docs/HIL-WAVE7-REPORT.md) — Physical SP-16 HIL telemetry and silicon root causes
