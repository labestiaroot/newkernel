# newkernel — Volatile RAM Linux 6.12 LTS Bringup for TORAIZ SP-16

Experimental, **Zero-Flash** mainline Linux `6.12.y` (`imx_v7_defconfig` + `PREEMPT_RT` + `etnaviv`) live-boot environment for the Pioneer DJ **TORAIZ SP-16** (`i.MX6Q`, stock `3.0.101-2790-gc248ed7`), launched purely into DRAM from a FAT32 USB stick via `bootmenu` and a stock-compatible `kexec_ram.ko` loader.

> **Safety & Zero-Flash Invariant:** `newkernel` never writes to `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`, and never opens `/dev/watchdog` in userland. Removing the USB stick and power-cycling restores stock firmware immediately.

## Repository Layout

| Path | Purpose | Status |
| --- | --- | --- |
| [VERSION](VERSION) | Semantic version (`0.0.1`) | Wave 0 |
| [CHANGELOG.md](CHANGELOG.md) | Release notes (Keep a Changelog 1.1.0) | Wave 0 |
| [LICENSE](LICENSE) | `GPL-2.0-only` license text | Wave 0 |
| [bootmenu-app/app.ini](bootmenu-app/app.ini) | `bootmenu` folder-app descriptor (`Live Kernel (RAM)`) | Wave 0 |
| [stock-kbuild/upstream-ref.lock.json](stock-kbuild/upstream-ref.lock.json) | Pinned stock `3.0.101` (`imx_3.0.101_4.1.1`) kbuild & vermagic lock | Wave 0 |
| [kernel/upstream-ref.lock.json](kernel/upstream-ref.lock.json) | Pinned mainline `6.12.y` (`imx6q-toraiz-sp16.dts`) upstream lock | Wave 0 |
| [toolchain/stock-3.0.101/Dockerfile](toolchain/stock-3.0.101/Dockerfile) | Cross-compile container for stock `3.0.101` out-of-tree `kexec_ram.ko` | Wave 0 |
| [toolchain/mainline-6.12/Dockerfile](toolchain/mainline-6.12/Dockerfile) | Cross-compile & QEMU container for mainline `6.12.y` `zImage` + DTB | Wave 0 |
| [tools/check-cleanroom.py](tools/check-cleanroom.py) | `INV-FW-03` clean-room & secret-hygiene scanner | Wave 0 |
| [tools/changelog.py](tools/changelog.py) | `CHANGELOG.md` parser and version gate | Wave 0 |
| [tools/check-markdown-links.py](tools/check-markdown-links.py) | Relative Markdown link verifier | Wave 0 |
| [tools/stage-usb.ps1](tools/stage-usb.ps1) | Windows removable-USB-only (`DriveType=2`) payload stager | Wave 0 |

Additional directories (`docs/`, `tests/`, `stock-kbuild/`, `loader/`, `kernel/`) are populated across Waves 0–4.

## Hardware & Bringup Constraints

- **No exposed UART on production PCBs:** Bringup diagnostics rely on `fb0` postcode rendering (`boot-postcode`), `imx2-wdt` recovery, and `eth0` (`LAN8720A-CP`, IPv4) SSH/netconsole capture (`${SP16_IP}`).
- **Exact stock vermagic:** Out-of-tree `kexec_ram.ko` targets `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`.
- **Safe handoff:** Before `kexec` execution, `$LOG_RUN` is redirected away from USB storage, filesystems are remounted read-only (`MS_REMOUNT | MS_RDONLY`), non-boot CPUs (`cpu_down(1..3)`) are parked, and `PL310` outer cache is disabled cleanly.
- **Clean-room rule (`INV-FW-03`):** Never commit official firmware binaries, `dm-crypt` key filenames/bytes, private RFC 1918 LAN IPs, non-placeholder MAC addresses, or local host paths.

## Local Verification (Wave 0)

```sh
python3 -m py_compile tools/*.py
python3 tools/changelog.py --check "$(cat VERSION)"
python3 tools/check-cleanroom.py --root .
python3 tools/check-markdown-links.py --root .
sh tests/run-all.sh
```

On Windows PowerShell, stage verified artifacts strictly onto a removable FAT32 USB drive (`DriveType -eq 2`):

```powershell
.\tools\stage-usb.ps1 -DriveLetter E -SourceDir .\out -DryRun
```

## License

Licensed under the GNU General Public License v2.0 only (`GPL-2.0-only`). See [LICENSE](LICENSE).

This is an independent community project and is not affiliated with or endorsed by Pioneer DJ or AlphaTheta.
