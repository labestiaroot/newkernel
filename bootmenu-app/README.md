# `bootmenu-app/` — USB `bootmenu 1.3.0` Folder App & `launch-kernel.sh`

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Packages `projects/newkernel` as a non-destructive `bootmenu 1.3.0` folder application (`apps/newkernel/app.ini` + `launch-kernel.sh`) runnable directly from a FAT32 USB stick on stock TORAIZ SP-16 (`v1.60`).

## Responsibilities
- **Unit & Payload Preflight (`launch-kernel.sh`):** Verifies `BOOTMENU_UNIT == "sp16"` (exit `1`), validates `zImage-dtb` + `kexec_ram.ko` integrity via `openssl dgst -sha256` (exit `2`, never `sha256sum`), stages payloads in a dedicated `128 MiB` `tmpfs` (never `10 MiB` `/tmp`), and supports `--preflight-only` dry runs (exit `0`).
- **Safe Shutdown & RO Remount:** Redirects `$LOG_RUN` to `/dev/console`, stops `EP085_Main_R` via `SIGTERM` (never `SIGSEGV`/`SIGABRT`), stops `bootmenu`/`dropbear`/`Xfbdev`/`udevd`, asserts `TX[102]=1` HardMute, queries `fb0` `smem_start` + resets `FBIOPAN_DISPLAY(0,0)`, and runs `sync` + `mount -o remount,ro` on `/mnt/emmc` and the USB stick (exit `3` on failure).
- **Module Load & Handover:** Executes `insmod kexec_ram.ko` and `/proc/kexec_ram/boot` (exit `4` on `vermagic`/staging failure). Written strictly in BusyBox `1.20.2` `ash`-portable POSIX shell (`case` literal patterns only).
