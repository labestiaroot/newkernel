# `bootmenu-app/` — USB `bootmenu 1.3.0` Folder App & `launch-kernel.sh`

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Packages `projects/newkernel` as a non-destructive `bootmenu 1.3.0` folder application (`apps/newkernel/app.ini` + `launch-kernel.sh`) runnable directly from a FAT32 USB stick on stock TORAIZ SP-16 (`v1.60`). The DJS-1000 uses the same launcher, with preflight only for now.

## DJS-1000

Both units use the same launch path. The DJS differs only in what its hardware
and stock kernel need:

- **Bundle.** The launcher takes the
  [DJS bundle](../stock-kbuild/README.md#prepare-a-djs-preflight) in `djs1000/`
  inside the app directory and checks the digest of every file it uses.
- **Stock kernel check.** The bundle's `loader.abi` holds the stock release, the
  two loader lookups and three text offsets. They must match the running kernel.
  Missing, duplicate or masked symbols fail the check.
- **Mute.** The bundle carries its own mute helper with a DJS request, so the
  outputs must be muted before anything is shut down.
- **Boot arguments.** The DJS device tree has none, so none are repeated when
  the launcher adds the Ethernet address.
- **No overrides.** The payload, tool, command line, kernel release, watchdog
  and `ramoops` overrides are refused.

`--preflight-only` makes all the checks and changes nothing. Plain launch is
disabled by `DJS_LAUNCH_APPROVED=0` in the launcher. The environment cannot
change it, and the DJS module also refuses insertion. A pass cannot establish
that controllers are idle or authorize a kernel jump. See the
[handoff constraints](../docs/01-bringup/DJS1000-DIAGNOSTIC.md).

[`panel-mute`](panel-mute/panel-mute.c) is a mute helper for `SP16_MUTE_TOOL`. It
sends the request, then waits until the panel answers. Build it with
`make -C bootmenu-app/panel-mute CROSS_COMPILE=arm-linux-gnueabi-`. It must be
static, since the stock userland has an older libc. It has not been tried on a
unit.

## Launch path
- **Unit & Payload Preflight (`launch-kernel.sh`):** Verifies `BOOTMENU_UNIT` is `sp16` or `djs1000` (exit `1`), validates `zImage-dtb` + `kexec_ram.ko` integrity via `openssl dgst -sha256` (exit `2`, never `sha256sum`), stages payloads in a dedicated `128 MiB` `tmpfs` (never `10 MiB` `/tmp`), and supports `--preflight-only` dry runs (exit `0`).
- **Mute helper.** With `SP16_MUTE_TOOL` set, preflight checks the executable and target without running the helper. Launch checks both again and sends the existing 128-byte request on standard input. The helper receives the target path as its only argument. It must reject an incomplete request and report failure with a nonzero exit code. An invalid helper or target at preflight returns 1. After RAM staging, a failed recheck, helper failure or failed settling delay returns 4 before daemon shutdown. Volatile staging files may remain and the mute state is unknown. The launcher does not bound a hung helper.
- **Physical isolation.** A helper exit code cannot confirm physical mute. The default path without a helper still skips raw writes to a character device. Neither preflight nor a successful launch qualifies a muted audio trial. That requires independent isolation and mute verification through handoff, abort and return.
- **Shutdown and read-only remount.** The launcher detaches the log, requests graceful stock shutdown and checks the storage remounts before module loading. A failed remount and unmount, or a remaining writable mount, stops the handoff with exit 3.
- **Module load.** The launcher uses `insmod` with the staged image and returns exit 4 for a reported module load or staging failure. Keep the script compatible with BusyBox 1.20.2 ash.
