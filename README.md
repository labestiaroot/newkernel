# newkernel — Volatile RAM Linux 6.12 LTS Bringup for TORAIZ SP-16

Certified **Zero-Flash** mainline Linux `6.12.120` LTS (`imx_v7_defconfig` + `PREEMPT_RT` + `etnaviv`) live-boot environment for the Pioneer DJ **TORAIZ SP-16** (`i.MX6Q`, stock `3.0.101-2790-gc248ed7`), launched purely into DRAM from a removable FAT32 USB stick via `bootmenu` and a stock-compatible `kexec_ram.ko` loader.

> **Safety & Zero-Flash Invariant:** `newkernel` never writes to `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`, and never opens `/dev/watchdog` in userland. Removing the USB stick and power-cycling restores stock firmware immediately.

## Repository Layout

| Path | Purpose | Status |
| --- | --- | --- |
| [VERSION](VERSION) | Semantic version (`1.0.0`) | Certified (`Wave 6`) |
| [CHANGELOG.md](CHANGELOG.md) | Release notes (Keep a Changelog 1.1.0, `0.0.1`–`1.0.0`) | Certified (`Wave 6`) |
| [LICENSE](LICENSE) | `GPL-2.0-only` license text | Certified (`Wave 0`) |
| [bootmenu-app/app.ini](bootmenu-app/app.ini) | `bootmenu` folder-app descriptor (`Live Kernel (RAM)`) | Certified (`Wave 0–2`) |
| [bootmenu-app/launch-kernel.sh](bootmenu-app/launch-kernel.sh) | `bootmenu 1.3.0` preflight, RO remount, `TX[102]=1` mute & kexec launcher | Certified (`Wave 2–3`) |
| [stock-kbuild/upstream-ref.lock.json](stock-kbuild/upstream-ref.lock.json) | Pinned stock `3.0.101` (`imx_3.0.101_4.1.1`) kbuild & `Module.symvers` (`5,099` exports) | Certified (`Wave 1`) |
| [loader/kexec_ram.c](loader/kexec_ram.c) | Stock-ABI `kexec_ram.ko` (`L1`/`L2` staging, `cpu_down(1..3)`, `PL310`, `WDOG1`, `ramoops`) | Certified (`Wave 2–3`) |
| [stub/kexec_trampoline.S](stub/kexec_trampoline.S) | ARMv7 1:1 identity-mapped MMU-off trampoline (`<= 4 KiB`) | Certified (`Wave 2`) |
| [kernel/upstream-ref.lock.json](kernel/upstream-ref.lock.json) | Pinned mainline `6.12.120` LTS (`imx6q-toraiz-sp16.dts`) upstream lock | Certified (`Wave 4–5`) |
| [kernel/dts/imx6q-toraiz-sp16.dts](kernel/dts/imx6q-toraiz-sp16.dts) | Mainline `i.MX6Q` DTS (`usdhc3` RO, `usbh1`, `i2c1`, `ssi1..3`, `ecspi1 @1` ONLY, `ecspi3`, `ecspi5`, `uart2`) | Certified (`Wave 4–5`) |
| [initramfs/build-initramfs.sh](initramfs/build-initramfs.sh) | Stage 3–5 `armhf` initramfs builder (`stage3_init`, `fb_postcode`, `ramoops`, `rt_audio`) | Certified (`Wave 3–5`) |
| [toolchain/stock-3.0.101/Dockerfile](toolchain/stock-3.0.101/Dockerfile) | Digest-pinned container for stock `3.0.101` out-of-tree `kexec_ram.ko` | Certified (`Wave 6`) |
| [toolchain/mainline-6.12/Dockerfile](toolchain/mainline-6.12/Dockerfile) | Digest-pinned container for mainline `6.12.120` `zImage` + DTB + QEMU | Certified (`Wave 6`) |
| [tools/check-cleanroom.py](tools/check-cleanroom.py) | `INV-FW-03` clean-room & secret-hygiene scanner | Certified (`Wave 0–6`) |
| [tools/changelog.py](tools/changelog.py) | `CHANGELOG.md` parser and version gate | Certified (`Wave 0–6`) |
| [tools/check-markdown-links.py](tools/check-markdown-links.py) | Relative Markdown link verifier | Certified (`Wave 0–6`) |
| [tools/stage-usb.ps1](tools/stage-usb.ps1) | Hardened removable-FAT32 USB-only (`DriveType=2`, `BusType=USB`) stager | Certified (`Wave 6`) |
| [docs/ROADMAP.md](docs/ROADMAP.md) | Wave 0–6 execution plan & Stage 0–5 bring-up runbooks | Certified (`Wave 0–6`) |
| [tests/run-all.sh](tests/run-all.sh) | Forensic QA verification harness (Waves 0–6 + QEMU smoke) | Certified (`Wave 0–6`) |

## Hardware & Bringup Constraints

- **No exposed UART on production PCBs:** Bringup diagnostics rely on `fb0` postcode rendering (`initramfs/fb_postcode/`), `ramoops`/`pstore` retention (`0x4FF00000..0x4FFFFFFF`), `imx2-wdt` recovery, and `eth0` (`LAN8720A-CP`, IPv4) SSH/netconsole capture (`${SP16_IP}`).
- **Exact stock vermagic:** Out-of-tree `kexec_ram.ko` targets `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`.
- **Safe handoff:** Before `kexec` execution, `$LOG_RUN` is redirected away from USB storage, filesystems are remounted read-only (`MS_REMOUNT | MS_RDONLY`), non-boot CPUs (`cpu_down(1..3)`) are parked, and `PL310` outer cache is disabled cleanly.
- **Clean-room rule (`INV-FW-03`):** Never commit official firmware binaries, `dm-crypt` key filenames/bytes, private RFC 1918 LAN IPs, non-placeholder MAC addresses, or local host paths.

## Local Verification (`v1.0.0`, Waves 0–6)

```sh
python3 -m py_compile tools/*.py stock-kbuild/*.py tests/*.py
python3 tools/changelog.py --check "$(cat VERSION)"
python3 tools/check-cleanroom.py --root .
python3 tools/check-markdown-links.py --root .
sh tests/run-all.sh
```

On Windows PowerShell, stage verified artifacts strictly onto a removable FAT32 USB drive (`DriveType -eq 2`, `BusType -eq 'USB'`):

```powershell
.\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -DryRun
```

## License

Licensed under the GNU General Public License v2.0 only (`GPL-2.0-only`). See [LICENSE](LICENSE).

This is an independent community project and is not affiliated with or endorsed by Pioneer DJ or AlphaTheta.
