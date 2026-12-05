# `initramfs/` — Embedded Minimal Userspace (`/init`, `eth0` SSH & Postcode Bands 4–5)

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Defines the minimal `musl` / BusyBox rootfs embedded directly inside `kernel/` `zImage-dtb` via `CONFIG_INITRAMFS_SOURCE` so early userspace operates deterministically in RAM without depending on NAND or external USB mounts.

## Responsibilities
- **`/init` Bring-Up:** Mounts `devtmpfs`, `proc`, `sysfs`, `debugfs`, and `pstore` (`ramoops` @ `0x4FF00000`), and paints `/dev/fb0` Band 4 (`Yellow`, `0xFFE0`).
- **Network & SSH Telemetry (`eth0`):** Brings up `LAN8720A-CP` `eth0` using configured `${SP16_IP}` (or runtime kernel cmdline parameter — zero hardcoded RFC1918 IPs), starts Dropbear SSH, and paints `/dev/fb0` Band 5 (`Green`, `0x07E0`).
- **Safe Hardware Tooling:** Uses `libgpiod` v2 (`/dev/gpiochip*`) and `spidev` cleanly; enforces `ZERO-FLASH` (never mounts `/dev/mtd*` RW) and `INV-MS-WDG` controlled watchdog kick policy.
