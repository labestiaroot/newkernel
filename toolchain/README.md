# `toolchain/` — Pinned Dual Cross-Compilation & Container Specs

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-003`](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md)

## Charter & Scope
Defines reproducible, pinned cross-compiler environments for the two distinct ABI targets in `projects/newkernel`:

1. **Stock `3.0.101` Loader Target (`armel softfp`):**
   - Compiles `loader/kexec_ram.ko`, `stub/`, and any stock-kernel `bootmenu-app` C helpers.
   - Enforces `armel` `softfp` (`-mfloat-abi=softfp`, `e_flags=0x05000002`, `<= GLIBC_2.13` or `-static` `musl` with `>= 1 MiB` stack) matching stock `EP085_Main_R` / `Linux 3.0.101` ABI.
2. **Mainline `6.12 LTS` & `initramfs` Target (`arm-linux-gnueabihf` / `musl`):**
   - Cross-compiles `kernel/` (`ARCH=arm`, `zImage-dtb`) and static `musl` BusyBox / Dropbear binaries embedded in `initramfs/`.
   - Pins exact container base image digests, compiler versions, and tarball SHA-256 checksums without vendoring binaries into Git.
