# `stub/` — ARMv7 1:1 Identity-Mapped MMU-Off Trampoline

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Contains the minimal, position-independent ARMv7 assembly trampoline executed on `CPU0` inside a 1:1 (`VA == PA`) identity-mapped `4 KiB` DDR3 page after `loader/kexec_ram.ko` completes `cpu_down(1..3)` and `PL310` `outer_disable()`.

## Responsibilities
- **Zero C-Runtime / Stack / DDR Reliance:** Runs strictly with registers and a flat physical chunk descriptor table (`phys_src`, `phys_dst`, `word_count`) — zero kernel stack dereferences once MMU is disabled.
- **MMU, Cache & SMP/SCU Teardown (`41a3187`):** Executes stackless ARMv7 L1 D-cache clean/invalidate (`DCCISW`), clears `SCTLR.M` (`bit 0`), `SCTLR.C` (`bit 2`), and `SCTLR.I` (`bit 12`) (`0x1005`), issues `ICIALLU`, `BPIALL`, `TLBIALL`, sanitizes Cortex-A9 `ACTLR` (`bic #0x4F`), disables `SCU` (`SCU_CTRL` bit 0 at `0x00A00000`), and executes `DSB`/`ISB`.
- **Relocation & Band-1 Cyan Feedback (`cdb979e`):** Copies staged `zImage-dtb` chunks to `load_addr` (`0x12000000`), optionally paints Band `1` Cyan (`0x07FF07FF` at `fb_smem_start + 0x1F400`), executes `DSB`/`ISB`, and jumps.
- **ARM Linux Entry ABI:** Sets `r0 = 0x00000000`, `r1 = 0xFFFFFFFF`, `r2 = dtb_dst` (or `0` when `!have_dtb`), and branches to `load_addr` (`bx r3`).
