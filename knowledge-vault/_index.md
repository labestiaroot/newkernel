---
id: newkernel-moc
title: "projects/newkernel — Local Knowledge Vault Index (Tier 3)"
type: moc
date: 2026-12-17
status: active
tags:
  - knowledge-vault
  - moc
  - newkernel
  - linux-6-12
  - kexec-ram
  - strategy-a
  - inv-19
aliases:
  - "newkernel Sovereign Vault MOC"
  - "projects/newkernel Knowledge Vault Index"
---

# `projects/newkernel` — Local Knowledge Vault Index (Tier 3)

> **Governance:** Agentic Craftsman Suite v0.5.2 (`INV-19` Tier 3 Sovereign Vault)  
> **Architecture Atlas:** [`docs/atlas/INDEX.md`](../docs/atlas/INDEX.md) · [`newkernel-atlas-index.json`](../docs/atlas/newkernel-atlas-index.json) · [`HIL-WAVE7-REPORT.md`](../docs/HIL-WAVE7-REPORT.md)  
> **Inception Specs:** [`PRD.md`](../docs/00-inception/PRD.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`ROADMAP.md`](../docs/ROADMAP.md) · [`FILE-MAP.md`](../docs/FILE-MAP.md)

This vault records `projects/newkernel`-specific architectural notes, kexec/ABI lessons learned, kernel bring-up postmortems, and physical/emulated SP-16 telemetry captured across Waves 0–8 (including Wave 7A/7B physical-silicon HIL).

---

## Vault Structure & Seeded Notes

| Section | Directory | Purpose & Notes |
| :--- | :--- | :--- |
| **Playbooks** | `01-playbooks/` | [`pb-imx6q-mainline-kexec-bringup.md`](./01-playbooks/pb-imx6q-mainline-kexec-bringup.md) ([[01-playbooks/pb-imx6q-mainline-kexec-bringup]]) — Strategy A `3.0.101` symvers, `launch-kernel.sh` safety sequence, `kexec_ram.ko` Ring-0 quiesce, and `stage-usb.ps1` hardening.<br>[`pb-imx6q-mainline-kexec-zero-uart.md`](./01-playbooks/pb-imx6q-mainline-kexec-zero-uart.md) ([[01-playbooks/pb-imx6q-mainline-kexec-zero-uart]]) — Wave 7B physical-silicon Ring-0 MMIO quiesce, `VMSPLIT_2G`, `+4 MiB` DTB BSS pad, LDO-bypass DTS, `CPU_IDLE=n`, `imx2_wdt` ping, and `0x18000000` Virtual-UART recipe. |
| **Forensics** | `02-forensics/` | [`w1-stock-uimage-and-ko-abi-dossier.md`](./02-forensics/w1-stock-uimage-and-ko-abi-dossier.md) ([[02-forensics/w1-stock-uimage-and-ko-abi-dossier]]) — Wave 1 read-only ELF, `uImage`, `__kcrctab` (`5,099` symbols), and `15/15` stock `.ko` ABI dossier. |
| **Postmortems** | `02-postmortems/` | [`pm-w4-dt-anaclk1-and-initramfs-console.md`](./02-postmortems/pm-w4-dt-anaclk1-and-initramfs-console.md) ([[02-postmortems/pm-w4-dt-anaclk1-and-initramfs-console]]) — Wave 4 `anaclk1` DT panic, QEMU `imx_ipu_init` stall, rootless CPIO `/dev/console` stdio reopen, and Wave 6 Red Team / L4 mutation catches.<br>[`pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md`](./02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md) ([[02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle]]) — Wave 7A/7B real-silicon HIL postmortem (`FEC_OPEN_1` `cpuidle` freeze, `PFUZE100` LDO-bypass `pd_pu` brownout, `VMSPLIT_2G`, ATAG clobber, `WDOG1` ping). |
| **Architecture Decisions** | `03-architecture-decisions/` | Cross-links to sealed Wave 0 ADRs in `docs/00-inception/` (`ADR-001`, `ADR-002`, `ADR-003`). |
| **Agent & HW Telemetry** | `04-agent-telemetry/` | [`wave0-to-wave6-summary.md`](./04-agent-telemetry/wave0-to-wave6-summary.md) ([[04-agent-telemetry/wave0-to-wave6-summary]]) — Wave 0–6 execution ledger, PRs `#1..#5` CI status, and Wave 6 QA / Red Team / Chaos / Mutation certification metrics.<br>[`harvest-2026-12-06.md`](./04-agent-telemetry/harvest-2026-12-06.md) ([[04-agent-telemetry/harvest-2026-12-06]]) — Retro-harvest `2026-12-05..06` (Strategy A, `kexec_ram.ko`, Rule #14a). |

---

## Core Governing Decisions
- [`ADR-001`: Strategy A — Zero-Flash Volatile RAM Kexec](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md)
- [`ADR-002`: Mainline Linux 6.12 LTS (`PREEMPT_RT` + `etnaviv`) and Zero-UART Diagnostics](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md)
- [`ADR-003`: Monorepo Structure, Pinned Upstream Refs, Strict SoD & Clean-Room Hygiene](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md)
- [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)
