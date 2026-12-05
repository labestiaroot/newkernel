# `projects/newkernel` — Local Knowledge Vault Index (Tier 3)

> **Governance:** Agentic Craftsman Suite v0.4.0 (`INV-19` Tier 3 Sovereign Vault)  
> **Inception Specs:** [`PRD.md`](../docs/00-inception/PRD.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`ROADMAP.md`](../docs/ROADMAP.md) · [`FILE-MAP.md`](../docs/FILE-MAP.md)

This vault records `projects/newkernel`-specific architectural notes, kexec/ABI lessons learned, kernel bring-up postmortems, and physical SP-16 telemetry captured across Waves 0–6.

---

## Vault Structure & Seeded Anchors

| Section | Directory | Purpose |
| :--- | :--- | :--- |
| **Playbooks** | `01-playbooks/` | Reusable procedures for BYO-UPD `__kcrctab` extraction, `fb0` postcode debugging, and Strategy A safe testing. |
| **Postmortems** | `02-postmortems/` | Root-cause analyses of any `kexec_ram` hang, `PL310` cache fault, `MODVERSIONS` drift, or DTS bring-up trap. |
| **Architecture Decisions** | `03-architecture-decisions/` | Cross-links to sealed Wave 0 ADRs in `docs/00-inception/` (`ADR-001`, `ADR-002`, `ADR-003`). |
| **Agent & HW Telemetry** | `04-agent-telemetry/` | Wave execution metrics, QEMU verification logs, and sanitized on-device `dmesg` / `ramoops` bring-up reports. |

---

## Core Governing Decisions
- [`ADR-001`: Strategy A — Zero-Flash Volatile RAM Kexec](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md)
- [`ADR-002`: Mainline Linux 6.12 LTS (`PREEMPT_RT` + `etnaviv`) and Zero-UART Diagnostics](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md)
- [`ADR-003`: Monorepo Structure, Pinned Upstream Refs, Strict SoD & Clean-Room Hygiene](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md)
- [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)
