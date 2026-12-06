---
title: "Wave 0–6 Execution Ledger & QA Certification Summary"
type: telemetry
date: "2026-12-06"
tags: [sp16, telemetry, wave0-wave6, forensic-qa, mutation-testing, red-team, qemu]
aliases: [wave0-to-wave6-summary]
---

# Wave 0–6 Execution Ledger & QA Certification Summary

> **Vault Index:** [`_index.md`](../_index.md) · **Roadmap:** [`ROADMAP.md`](../../docs/ROADMAP.md) · **Changelog:** [`CHANGELOG.md`](../../CHANGELOG.md)  
> **Release Target:** `v1.0.0` (`GPL-2.0-only`, Strategy A Zero-Flash RAM Kexec)

---

## 1. Wave-by-Wave Delivery & PR Progression

| Wave | Release / PR | Key Deliverables | CI / Verification Gate |
| :---: | :--- | :--- | :--- |
| **Wave 0** | Foundation (`v0.0.1`) | Sealed `PRD`, `ADR-001..003`, `LOADER-ABI-CONTRACT.md`, `THREAT-MODEL.md`, [`SPEC-TO-TEST-MATRIX.md`](../../docs/00-inception/SPEC-TO-TEST-MATRIX.md), `check-cleanroom.py`, `check-markdown-links.py`, [`ci.yml`](../../.github/workflows/ci.yml). | `0` placeholders, clean-room & markdown link gates green. |
| **Wave 1** | **PR `#1`** (`v0.1.0`) | `stock-kbuild/extract_symvers.py`, `Module.symvers` (`5,099` exports, `15/15` `.ko` parity), `hello_probe.ko`. | `7/7` CI checks green; `0` missing symbols, `0` CRC mismatches. |
| **Wave 2** | **PR `#2`** (`v0.2.0`) | `loader/kexec_ram.ko` (`L1`/`L2` ABI, `PL310` teardown, `cpu_down(1..3)`), `stub/kexec_trampoline.S` (`<= 4 KiB`), `bootmenu-app/launch-kernel.sh`. | `7/7` CI checks green; `vermagic` & C validator boundary fuzzing green. |
| **Wave 3** | **PR `#3`** (`v0.3.0`) | Zero-UART `fb_postcode` (Bands `0..5`), `WDOG1` MMIO dead-man timer, `ramoops` (`0x4FF00000`) probe & retention marker. | `7/7` CI checks green; `-Wall -Wextra -Werror` host & ARM builds green. |
| **Wave 4** | **PR `#4`** (`v0.4.0`) | Mainline Linux `6.12.120` LTS (`PREEMPT_RT` + `etnaviv`), `imx6q-toraiz-sp16.dts`, embedded `stage3_init` initramfs, `tests/qemu-smoke.sh`. | `7/7` CI checks green; `qemu-system-arm -M sabrelite` `SP16_QEMU_SMOKE_PASS`. |
| **Wave 5** | **PR `#5`** (`v0.5.0`) | Stage 4–5 peripherals (`usdhc3` RO, `usbh1`, `i2c1`, `audmux`/`ssi1..3`, `ecspi1 @1` only, `ecspi3`, `ecspi5`, `uart2`), `initramfs/rt_audio/` (`sp16-rt-tune`). | `7/7` CI checks green; DTS/RT black-box & host C builds green. |
| **Wave 6** | Release (`v1.0.0`) | Supply-chain SHA pinning (`ci.yml`, `hil.yml`, [`release.yml`](../../.github/workflows/release.yml), `Dockerfile`s), hardened `stage-usb.ps1`, SPDX 2.3 SBOM & provenance attestation, Tier-3 vault harvest. | All Wave 6 QA, Red Team, Chaos, Mutation & QEMU gates green. |

---

## 2. Wave 6 Forensic QA, Red Team & Mutation Metrics

| Gate / Discipline | Observed Metric | Notes |
| :--- | :---: | :--- |
| **Full Automated Test Suite (`tests/run-all.sh`)** | **`65/65` PASS** | Covers Waves 0–6 (`test_wave0` .. `test_wave6`), `0` skipped, `forbidStaticStringTests: true`. |
| **L4 Mutation Testing (`qa-mutation-auditor`)** | **`31/31` & `12/12` Mutants Killed (`100%`)** | Zero surviving mutants across audited loader/launcher/validation paths (`M-05b`, `M-08a1` closed). |
| **Local Red Team Sweep (`security-director`)** | **`10/10` PASS** | Covers USB traversal/junctions (`RT-04`/`05`/`08`), SHA pinning (`RT-10`), `RT-09` PR ref disposition, and `ZERO-FLASH`. |
| **Hardware Safety Preflight (`sp16_safety_preflight`)** | **`23/23` PASS** | Zero `BLOCK` or `WARN` findings across target C, ARM assembly, and POSIX shell files. |
| **QEMU ARMv7 `sabrelite` Emulation (`6.12.120-sp16`)** | **`3/3` Boots PASS** | Deterministic `SP16_STAGE3_INIT_START` .. `SP16_QEMU_SMOKE_PASS` with zero disk mutations. |
| **Clean-Room & Link Hygiene** | **PASS (`0` violations)** | `python tools/check-cleanroom.py --root knowledge-vault` and `python tools/check-markdown-links.py --root .`. |
