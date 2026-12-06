# `projects/newkernel` — Engineering Roadmap (Waves 0–6)

> **Constitution:** Agentic Craftsman Suite v0.4.1 (`Zero-Touch` Orchestration, Strict SoD, 100% Gate)  
> **Hardware Baseline:** Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `1 GiB` DDR3, stock `Linux 3.0.101-2790-gc248ed7`)  
> **Release & QA Status:** **`v1.0.0` Host/CI/QEMU Certified** ([`WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md)) · Physical SP-16 HIL **Pending On-Device Bench** · Repo Visibility **`PRIVATE` Retained**  
> **Governing Specs:** [`ADR-001`](./00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-002`](./00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](./00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`LOADER-ABI-CONTRACT.md`](./00-inception/LOADER-ABI-CONTRACT.md)

---

## Wave Overview

```mermaid
flowchart LR
    W0["Wave 0: Inception & Contracts"] --> W1["Wave 1: stock-kbuild & symvers"]
    W1 --> W2["Wave 2: kexec_ram.ko + stub + launcher"]
    W2 --> W3["Wave 3: Zero-UART fb0 + WDT + ramoops"]
    W3 --> W4["Wave 4: Mainline 6.12.120 + DTS + QEMU"]
    W4 --> W5["Wave 5: Peripherals + Triple-SSI + RT"]
    W5 --> W6["Wave 6: Forensic QA + Red Team (v1.0.0)"]
```

---

## Wave Breakdown, Exit Criteria & Verification Status

| Wave | Scope & Deliverables | Mandatory Exit Gate | Host / CI / QEMU Status | Physical SP-16 HIL Status |
| :---: | :--- | :--- | :---: | :---: |
| **Wave 0** | Seal `ADR-001..003`, `LOADER-ABI-CONTRACT.md`, `ROADMAP.md`, `FILE-MAP.md`, `craftsman.config.json`, scoped `AGENTS.md`, `.agents/rules/*.md`, directory `README.md` charters, `knowledge-vault/_index.md`, `PRD.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`. | `0` placeholders, valid JSON, all scoped `AGENTS.md` `501..5999` bytes, `sp16_safety_preflight` clean. | **Certified** (`19/19` `test_wave0_gates.py`) | N/A (Host/Spec) |
| **Wave 1** | Implement `stock-kbuild/` (`uImage` unpacker, `__kcrctab` / `__ksymtab` extractor, `Module.symvers` `5,099` exports + `symvers-manifest.json`, 15-module CRC verifier), `hello_probe.ko` (`3,664 B`), and `toolchain/` pinned containers. | Extract CRCs from BYO-UPD `uImage` with `0` mismatches and `0` missing symbols across all `15` stock `.ko` files. | **Certified** (`8/8` `test_wave1_stock_kbuild.py`, `out/hello_probe.ko` `ABI OK`) | **Pending HIL** (`insmod`/`rmmod` on stock `3.0.101`) |
| **Wave 2** | Implement `stub/kexec_trampoline.S` (ARMv7 1:1 MMU-off `SCTLR` trampoline), `loader/kexec_ram.ko` (`28,628 B`, L1/L2 `/proc/kexec_ram/*`, `PL310` `outer_flush_all`/`outer_disable`, `cpu_down(1..3)`), and `bootmenu-app/launch-kernel.sh` (`sp16_kexec_preflight`, exit codes `0..4`). | `kexec_ram.ko` compiles cleanly against `stock-kbuild` `Module.symvers` with exact `vermagic`; `modprobe`/`vermagic` metadata verified; `0` `sp16_safety_preflight` blocks. | **Certified** (`15/15` `test_wave2_loader.py`, `120` ASan+UBSan, `out/kexec_ram.ko` `ABI OK`) | **Pending HIL** (self-kexec `< 5 s` via `bootmenu 1.3.0`) |
| **Wave 3** | Zero-UART Stage 2 survival telemetry: `initramfs/fb_postcode/` (`sp16-fb-postcode` `800x480` RGB565 bands `0..5` + `ERR`), `initramfs/ramoops/` (`sp16-ramoops-probe` `0x4FF00000`), `kexec_ram.ko` `wdt_timeout_sec`/`ramoops_probe`, and [`STAGE2-ZERO-UART-RUNBOOK.md`](./01-bringup/STAGE2-ZERO-UART-RUNBOOK.md). | `fb0` pixel bounds, `ramoops` 32B `SP16` header + dual CRC32, and `WDOG1` `10..128 s` bounds verified; `kexec_ram.ko` Wave 3 params verified via `modinfo`. | **Certified** (`8/8` `test_wave3_diagnostics.py`) | **Pending HIL** (`WDOG1 <= 60 s` auto-recovery + `ramoops` retention) |
| **Wave 4** | Pin Mainline `6.12.120` (`kernel/upstream-ref.lock.json`), author `imx6q-toraiz-sp16.dts` (`LAN8720A` `RMII`, `LVDS0`, `PWM2`, `ramoops` `0x4FF00000`), `sp16.config`, embedded `initramfs/` (`stage3_init.c`), `out/zImage-sp16-dtb` (`8,066,765 B` `<= 16 MiB`), `tests/qemu-smoke.sh`, and [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](./01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md). | `zImage-sp16-dtb` cross-compiles cleanly (`<= 16 MiB`); DTB compiles & validates; `sh tests/qemu-smoke.sh` boots `6.12.120-sp16` cleanly with `0` disk writes. | **Certified** (`8/8` `test_wave4_mainline.py`, `3/3` consecutive QEMU `sabrelite` boots PASS) | **Pending HIL** (`LAN8720A-CP` RMII `eth0` + key-only SSH `<= 15 s`) |
| **Wave 5** | Add Stage 4–5 peripherals (`usdhc3` `ro`, `usbh1`, `i2c1`, `audmux`/`ssi1..3`, `ecspi1 @1` ONLY without `@0`, `ecspi3`, `ecspi5`, `uart2`), `initramfs/rt_audio/` (`sp16-rt-tune`), and [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](./01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md). | RT/FPSCR/galcore/IRQ-plan guards (`sp16_rt_guard` + `sp16-rt-tune`) and Wave 5 DTB peripheral bindings verified cleanly. | **Certified** (`3/3` `test_wave5_peripherals.py`) | **Pending HIL** (`cyclictest p99 < 150 us`, `etnaviv`, Triple-SSI `RED-09`, SPI/MIDI) |
| **Wave 6** | Forensic QA `L0..L4` (`65/65` tests, `12/12` / `31/31` mutants killed, chaos/ASan/QEMU soak), `security-director` Red Team (`RT-01..RT-10`, `23/23` `sp16_safety_preflight` `PASS`, `0` `INV-FW-03` leaks in `HEAD`/history/binaries, `20/20` GH Actions + `2/2` Dockerfiles SHA-pinned), and [`WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md). | `100%` suite pass, `100%` mutants killed, `0` Red Team `HIGH`/`CRITICAL` blockers, `0` `INV-FW-03` hits. | **Certified** (`4/4` `test_wave6_release_and_security.py`, `65/65` total, `12/12` killed) | **Go-Public on existing `origin`: NO-GO (`PRIVATE` retained)** due to `refs/pull/1/head` on `origin` |
