# `stub/` — ARMv7 1:1 Identity-Mapped MMU-Off Trampoline

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Contains the minimal, position-independent ARMv7 assembly trampoline executed on `CPU0` inside a 1:1 (`VA == PA`) identity-mapped `4 KiB` DDR3 page after `loader/kexec_ram.ko` completes `cpu_down(1..3)` and `PL310` `outer_disable()`.

## Responsibilities
- **Zero C-Runtime / Stack / DDR Reliance:** Runs strictly with registers and a flat physical chunk descriptor table (`phys_src`, `phys_dst`, `word_count`) — zero kernel stack dereferences once MMU is disabled.
- **MMU & Cache Teardown:** Clears `SCTLR.M` (`bit 0`), `SCTLR.C` (`bit 2`), and `SCTLR.I` (`bit 12`) (`0x1005`), executes `ISB`, `ICIALLU`, `TLBIALL`, `BPIALL`, `DSB`, and `ISB`.
- **Relocation & Optional Early Band-0 Feedback:** Copies staged `zImage-dtb` chunks to `load_addr` (`0x12000000`), executes `DSB`/`ISB`, and paints optional `fb0` postcode feedback when configured.
- **ARM Linux Entry ABI:** Sets `r0 = 0x00000000`, `r1 = 0xFFFFFFFF` (DTB) or `0x00000F8C` (ATAGs), `r2 = phys_dtb_or_atags`, `CPSR = 0xD3` (`SVC`, IRQ/FIQ masked), and branches to `load_addr`.
