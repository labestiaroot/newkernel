---
id: ADR-003
title: "ADR-003: Monorepo Structure, Pinned Upstream Refs, Strict SoD & Clean-Room Hygiene"
type: architecture-decision
status: accepted
date: 2026-12-05
target_profile: sp16-1.60 / newkernel-v1 / craftsman-v0.4.0
tags:
  - adr
  - adr-003
  - monorepo
  - pinned-refs
  - sod
  - clean-room
  - inv-fw-03
---

# ADR-003: Monorepo Structure, Pinned Upstream Refs, Strict SoD & Clean-Room Hygiene

> **Decision ID:** `ADR-003`  
> **Status:** `Accepted (Binding — Wave 0)`  
> **Date:** `2026-12-05`  
> **Primary Author (Tier 1):** `chief-architect`  
> **Governance Anchors:** `craftsman.config.json` · [`FILE-MAP.md`](../FILE-MAP.md) · [`ROADMAP.md`](../ROADMAP.md)

---

## 1. Context & Governance Mandate

Building an out-of-tree Linux `3.0.101` kernel loader (`kexec_ram.ko`), ARMv7 assembly stub, Mainline `6.12 LTS` kernel customization, embedded `initramfs`, and `bootmenu` integration under **Agentic Craftsman Suite v0.4.0** introduces three repository risks:

1. **Upstream Bloat:** Vendoring full Linux `6.12` (`> 1.3 GiB`) or BusyBox/toolchain source trees would pollute Git history, break diffs, and exceed context budgets.
2. **Test/Production Collisions (SoD):** Allowing kernel/loader developers to modify test assertions (or QA engineers to modify kernel/loader code) masks ABI regressions, unsafe `GPIO`/`ioctl` paths, and static string-check tautologies.
3. **Clean-Room & Secret Leakage (`INV-FW-03`):** Committing Pioneer DJ `.UPD` binaries, extracted `uImage`/`rootfs` artifacts, `dm-crypt` volume keys, private RFC1918 LAN IPs, real MAC addresses, OCOTP unit serials, or developer host paths violates clean-room licensing (`GPL-2.0-only`) and security policy.

---

## 2. Architectural Decisions

### 2.1 Single Monorepo (`labestiaroot/newkernel`, `GPL-2.0-only`)
- All components (`loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/`, `tests/`, `docs/`) reside in a single monorepo under **`GPL-2.0-only`** matching Linux kernel module and kernel patch licensing.
- Repository visibility remains **private** until the Wave 6 Red Team & Clean-Room Gate certifies zero `INV-FW-03` violations, zero `ZERO-FLASH` gaps, and 100% test/mutation compliance.

### 2.2 Pinned Upstream Refs & Patch Queues (Zero Vendored Kernel Trees)
- **Forbidden:** Committing unpacked upstream kernel (`linux-6.12.*`), BusyBox, Dropbear, or `gcc` source trees into Git.
- **Required:**
  - `kernel/` stores ONLY `upstream-ref.lock.json` (exact upstream series, repo, architecture, and lock state), `configs/sp16.config` (fragment over `imx_v7_defconfig`), `dts/imx6q-toraiz-sp16.dts`, early postcode patch(es) in `patches/`, and minimal driver glue.
  - `stock-kbuild/` stores ONLY minimal Kbuild extraction tooling (`extract-symvers.py` / headers) operating at build time on user-supplied BYO-UPD `uImage` and stock `.ko` files placed in gitignored `build/` or external workspace paths.
  - `toolchain/` stores pinned container/cross-compiler definitions (`arm-linux-gnueabi` for `3.0.101` `kexec_ram.ko` matching stock `armel softfp`; `arm-linux-gnueabihf` / `musl` for `6.12 LTS` + `initramfs`) with SHA-256 verification.

### 2.3 Strict Separation of Duties (SoD — INV-13)
Enforced via `craftsman.config.json`, scoped `AGENTS.md`, and `.agents/rules/*.md` (`trigger: glob`):
- **Production Domains (`coreDirs`):** `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/`. Agents working here MUST NOT create or modify files in `tests/`.
- **Verification Domain (`testDirs`):** `tests/`. Only `qa-test-engineer` (audited by `qa-coverage-auditor`, `qa-mutation-auditor`, `security-director`) edits `tests/`. QA agents MUST NOT modify production files or weaken assertions to match buggy code.
- **Anti-Static Test Law (`INV-14b`):** Tests MUST execute real compiled binaries, host test harnesses, QEMU ARMv7 emulation, or real parser/validator functions against `fixtures/` — NEVER `fs.readFileSync` / `grep` source-code string assertions.

### 2.4 Clean-Room & Hardware-Safety Invariants (`INV-FW-03` & `sp16_safety_preflight`)
- **Prohibited in Git:** Official `.UPD` files, `uImage`, `.ko` binaries from stock rootfs, `dm-crypt` key filenames or key bytes, literal RFC1918 LAN IPs (always use `${SP16_IP}`), real device MACs (`XX:XX:XX:XX:XX:XX`), OCOTP UIDs, and absolute host paths (`${WORKSPACE_ROOT}`).
- **Preflight Gate:** Every C, C++, assembly, or POSIX shell artifact targeting SP-16 hardware MUST pass `sp16_safety_preflight` (`0` `BLOCK` findings) and respect BusyBox `1.20.2` `ash` portability (`case` literal patterns, no `sha256sum` dependency — use `openssl dgst -sha256`).

---

## 3. Consequences & Verification Criteria

- **Positive:** Reproducible, small, auditable Git history; legal clean-room safety for eventual public `GPL-2.0-only` release; deterministic SoD enforcement across waves.
- **Negative / Trade-offs:** Contributors must provide their own stock `.UPD` (`BYO-UPD`) locally to build `stock-kbuild` `Module.symvers` and `kexec_ram.ko`.
- **Verification Gate:** CI and Wave 6 Red Team audit verify clean-room regex sweeps (`0` leaked keys/IPs/paths), `craftsman.config.json` gate compliance, and `sh tests/run-all.sh` 100% pass rate.
