# `bootmenu-app/` — USB `bootmenu 1.3.0` Folder App & `launch-kernel.sh`

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Packages `projects/newkernel` as a non-destructive `bootmenu 1.3.0` folder application (`apps/newkernel/app.ini` + `launch-kernel.sh`) runnable directly from a FAT32 USB stick on stock TORAIZ SP-16 (`v1.60`).

## DJS read-only preflight

When bootmenu reports `djs1000`, only `--preflight-only` is accepted. The
launcher selects the [DJS bundle](../stock-kbuild/README.md#prepare-a-djs-preflight)
inside the app directory. It checks the three file digests, compares the actual
kernel release with the profile, verifies the two loader lookups and compares
three stock text offsets against live kallsyms. Missing, duplicate or masked
symbols fail the check. It exits before staging, audio control or module loading.
A pass cannot establish that controllers are idle or authorize a kernel jump.

## SP-16 responsibilities
- **Unit & Payload Preflight (`launch-kernel.sh`):** Verifies `BOOTMENU_UNIT == "sp16"` (exit `1`), validates `zImage-dtb` + `kexec_ram.ko` integrity via `openssl dgst -sha256` (exit `2`, never `sha256sum`), stages payloads in a dedicated `128 MiB` `tmpfs` (never `10 MiB` `/tmp`), and supports `--preflight-only` dry runs (exit `0`).
- **Mute helper.** With `SP16_MUTE_TOOL` set, preflight checks the executable and target without running the helper. Launch checks both again and sends the existing 128-byte request on standard input. The helper receives the target path as its only argument. It must reject an incomplete request and report failure with a nonzero exit code. An invalid helper or target at preflight returns 1. After RAM staging, a failed recheck, helper failure or failed settling delay returns 4 before daemon shutdown. Volatile staging files may remain and the mute state is unknown. The launcher does not bound a hung helper.
- **Physical isolation.** A helper exit code cannot confirm physical mute. The default path without a helper still skips raw writes to a character device. Neither preflight nor a successful launch qualifies a muted audio trial. That requires independent isolation and mute verification through handoff, abort and return.
- **Shutdown and read-only remount.** The launcher detaches the log, requests graceful stock shutdown and checks the storage remounts before module loading. A failed remount and unmount, or a remaining writable mount, stops the handoff with exit 3.
- **Module load.** The launcher uses `insmod` with the staged image and returns exit 4 for a reported module load or staging failure. Keep the script compatible with BusyBox 1.20.2 ash.
