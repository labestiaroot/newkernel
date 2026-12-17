# `initramfs/` — Embedded Minimal Userspace (`/init`, `eth0` SSH & Postcode Bands 4–5)

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Defines the minimal `musl` / BusyBox rootfs embedded directly inside `kernel/` `zImage-dtb` via `CONFIG_INITRAMFS_SOURCE` so early userspace operates deterministically in RAM without depending on NAND or external USB mounts.

## Responsibilities
- **`/init` Bring-Up:** Mounts `devtmpfs`, `proc`, `sysfs`, `devpts`, and `pstore` (`ramoops` @ `0x4FF00000`), enforces `ZERO-FLASH` (aborts with Band `ERR` if `/dev/mtd*`, `ubi*`, or `/dev/mmcblk0*` is mounted RW), and paints `/dev/fb0` Band `4` (`Yellow`, `0xFFE0`).
- **Network & SSH Telemetry (`eth0`):** Brings up `lo` and `LAN8720A-CP` `eth0` using configured `sp16_ip=` (`${SP16_IP}` or `169.254.16.16/16` fallback), waits up to `6 s` for carrier (`SP16_NET_CARRIER`), starts key-only Dropbear SSH (`-s -g -j -k`), and paints `/dev/fb0` Band `5` (`Green`, `0x07E0`).
- **Safe Hardware Tooling:** Includes `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, and Wave 8 `sp16-dsf-probe` (`/usr/bin/sp16-dsf-probe`); enforces `ZERO-FLASH` and `INV-MS-WDG` / `H-05` / `INV-MS-BL` blacklists.
