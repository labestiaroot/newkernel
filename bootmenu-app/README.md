# `bootmenu-app/` — USB `bootmenu 1.3.0` Folder App & `launch-kernel.sh`

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Packages `projects/newkernel` as a non-destructive `bootmenu 1.3.0` folder application (`apps/newkernel/app.ini` + `launch-kernel.sh`) runnable directly from a FAT32 USB stick on stock TORAIZ SP-16 (`v1.60`). The DJS-1000 uses the same launcher with its own bundle.

## DJS-1000

Both units use the same launch path. The DJS differs only in what its hardware
and stock kernel need:

- **Bundle.** The launcher takes the
  [DJS bundle](../stock-kbuild/README.md#prepare-a-djs-bundle) in `djs1000/`
  inside the app directory and checks the digest of every file it uses.
- **Stock kernel check.** The bundle's `loader.abi` holds the stock release, the
  two loader lookups and three text offsets. They must match the running kernel.
  Missing, duplicate or masked symbols fail the check.
- **Mute.** The bundle carries its own mute helper with a DJS request, so the
  outputs must be muted before anything is shut down.
- **Boot arguments.** The DJS device tree has none, so none are repeated when
  the launcher adds the Ethernet address. With `--app` it gets the SP-16's.
- **Watchdog.** The DJS has no reachable console, so the launcher always asks the
  loader for a 60 second watchdog. A start that stalls resets to stock.
- **No overrides.** Every `SP16_*` override the launcher knows is refused,
  including the paths.

`--preflight-only` makes all the checks and changes nothing. A pass cannot
establish that controllers are idle. See the
[handoff constraints](../docs/01-bringup/DJS1000-DIAGNOSTIC.md).

[`panel-mute`](panel-mute/panel-mute.c) is a mute helper for `SP16_MUTE_TOOL`. It
sends the request, then waits for three valid frames that arrived after it. Build it with
`make -C bootmenu-app/panel-mute CROSS_COMPILE=arm-linux-gnueabi-`. It must be
static, since the stock userland has an older libc.

## Starting an app

`launch-kernel.sh --app ID` starts `apps/ID` of the session folder on Linux 6.12,
on either unit. The launcher finds the volume and folder from `BOOTMENU_STICK`
and passes them on the kernel command line, as described in
[Starting an app](../initramfs/README.md#starting-an-app-boot-contract-02).
The session must be on the first partition of a USB stick or on the internal
volume. Leave only one USB stick in the unit. When the app exits, the unit restarts to stock.

A boot menu that sets `SP16_CMDLINE` with `sp16_app=` itself does not need the
option. With bootmenu 1.3.0, an `app.ini` with `exe=/bin/sh` and
`args=launch-kernel.sh --app ID` makes a menu entry.

An app start does not paint the loader's progress bands. The new kernel keeps the
display running until its own first picture, for 5 seconds at most
(`imx_ipu_v3.boot_display_hold_ms=`). To show a picture while the app loads, put
an uncompressed 24 or 32-bit `splash.bmp`, at most 800x480, in the app's folder.
It appears once the volume is mounted.

For debugging, `--bands` brings the loader's bands back and leaves that hold off.
So does `sp16_dev=` in `SP16_CMDLINE`. A start without an app keeps the bands.

## Launch path
- **Unit & Payload Preflight (`launch-kernel.sh`):** Verifies `BOOTMENU_UNIT` is `sp16` or `djs1000` (exit `1`), validates `zImage-dtb` + `kexec_ram.ko` integrity via `openssl dgst -sha256` (exit `2`, never `sha256sum`), stages payloads in a dedicated `128 MiB` `tmpfs` (never `10 MiB` `/tmp`), and supports `--preflight-only` dry runs (exit `0`).
- **Board match.** After the digest check, the image's appended device tree must name the unit that bootmenu reported. A kernel image built for the other unit returns 2 before anything changes. After staging, the copies are checked again and a mismatch returns 4.
- **Mute helper.** With `SP16_MUTE_TOOL` set, preflight checks the executable and target without running the helper. Launch checks both again and sends the existing 128-byte request on standard input. The helper receives the target path as its only argument. It must reject an incomplete request and report failure with a nonzero exit code. An invalid helper or target at preflight returns 1. After RAM staging, a failed recheck, helper failure or failed settling delay returns 4 before daemon shutdown. Volatile staging files may remain and the mute state is unknown. The launcher does not bound a hung helper.
- **Physical isolation.** A helper exit code cannot confirm physical mute. The default path without a helper still skips raw writes to a character device. Neither preflight nor a successful launch qualifies a muted audio trial. That requires independent isolation and mute verification through handoff, abort and return.
- **Shutdown.** The launcher detaches the log, mutes, then asks the stock software to stop. It waits up to 10 seconds for the stock application to exit and for the panel to be free, and returns 4 otherwise, also when a live process cannot be read. It then mutes again, so that no other program can send the last request.
- **Read-only storage.** Every mounted filesystem that can write to storage is remounted read-only or unmounted. One that stays writable, unreadable mounts or active swap stop the handoff with exit 3. The one exception is the `ubi11:misc` volume, which holds the squashfs images both stock systems run from and can never be released. It may stay mounted only when every loop device in use has its file on that volume and is mounted as squashfs, and no process has a file open on it. An open MTD, UBI or loop device, or a missing or malformed swap table, also stops the handoff.
- **Internal flash.** On both units the module suspends the stock NAND driver before the jump. This waits for the running operation and holds back every later one, including UBI's own background writes. The launcher passes it the number of attached UBI devices. The module requires one idle thread for each and idle flash DMA, again right before the jump, and refuses the handoff otherwise.
- **Module load.** The launcher uses `insmod` with the staged image and returns exit 4 for a reported module load or staging failure. Keep the script compatible with BusyBox 1.20.2 ash.
