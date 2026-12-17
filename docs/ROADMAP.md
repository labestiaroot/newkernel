# `projects/newkernel` — Engineering Roadmap (Waves 0–8)

> **Constitution:** Agentic Craftsman Suite v0.5.2 (`Zero-Touch` Orchestration, Strict SoD, 100% Gate)  
> **Hardware Baseline:** Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD` rev 1.5 / TO1.5, `1 GiB` DDR3, stock `Linux 3.0.101-2790-gc248ed7`)  
> **Release & QA Status:** **`v1.0.0` + Wave 7B/8 Certified (`97/97 OK`, `e229c32`)** ([`WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md) · [`HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md)) · **Wave 7A/7B Real-Silicon HIL:** First `6.12.120-sp16` kernel + `/init` (`SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up`, LCD Tux + Bands `4/5`) verified on unit; SSH + SMP + Audio awaiting next boot (`41a3187`) · Repo Visibility **`PRIVATE` Retained**  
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
    W6 --> W7["Wave 7A/7B: Physical SP-16 HIL + 11 Silicon Fixes"]
    W7 --> W8["Wave 8: Triple-SSI ASoC + ak4452 + dsf-probe"]
```

---

## Wave Breakdown, Exit Criteria & Verification Status

| Wave | Scope & Deliverables | Mandatory Exit Gate | Host / CI / QEMU Status | Physical SP-16 HIL Status |
| :---: | :--- | :--- | :---: | :---: |
| **Wave 0** | Seal `ADR-001..003`, `LOADER-ABI-CONTRACT.md`, `ROADMAP.md`, `FILE-MAP.md`, `craftsman.config.json`, scoped `AGENTS.md`, `.agents/rules/*.md`, directory `README.md` charters, `knowledge-vault/_index.md`, `PRD.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`. | `0` placeholders, valid JSON, all scoped `AGENTS.md` `501..5999` bytes, `sp16_safety_preflight` clean. | **Certified** (`19/19` `test_wave0_gates.py`) | N/A (Host/Spec) |
| **Wave 1** | Implement `stock-kbuild/` (`uImage` unpacker, `__kcrctab` / `__ksymtab` extractor, `Module.symvers` `5,099` exports + `symvers-manifest.json`, 15-module CRC verifier), `hello_probe.ko` (`3,664 B`), and `toolchain/` pinned containers. | Extract CRCs from BYO-UPD `uImage` with `0` mismatches and `0` missing symbols across all `15` stock `.ko` files. | **Certified** (`8/8` `test_wave1_stock_kbuild.py`, `out/hello_probe.ko` `ABI OK`) | **Pending HIL** (`insmod`/`rmmod` on stock `3.0.101`) |
| **Wave 2** | Implement `stub/kexec_trampoline.S` (`DCCISW`, `SCTLR`, `ACTLR`, `SCU_CTRL=0`, Band 1 Cyan), `loader/kexec_ram.ko` (`__get_free_pages`, `VMSPLIT_2G`, `+4 MiB` DTB pad, CCGR MMIO quiesce, `PL310` off), and `bootmenu-app/launch-kernel.sh` (`flush.stop`/`runner.done`, `eth0 down`, `fec.macaddr=`, exit `0..4`). | `kexec_ram.ko` compiles cleanly against `stock-kbuild` `Module.symvers` with exact `vermagic`; `0` `sp16_safety_preflight` blocks; physical RAM kexec cleanly jumps to `6.12.120`. | **Certified** (`test_wave2_loader.py`, `120` ASan+UBSan, `out/kexec_ram.ko` `ABI OK`) | **Verified Live** (`[OBSERVED-HW-LIVE]` boots `6.12.120` from `bootmenu 1.3.0`) |
| **Wave 3** | Zero-UART Stage 2 survival telemetry: `initramfs/fb_postcode/` (`sp16-fb-postcode` `800x480` RGB565 bands `0..5` + `ERR`), `initramfs/ramoops/` (`sp16-ramoops-probe` `0x4FF00000`), `kexec_ram.ko` `wdt_timeout_sec`/`ramoops_probe`, `0002-watchdog-imx2-wdt-ping-when-running.patch`, and [`STAGE2-ZERO-UART-RUNBOOK.md`](./01-bringup/STAGE2-ZERO-UART-RUNBOOK.md). | `fb0` pixel bounds, `ramoops` 32B `SP16` header + dual CRC32, `WDOG1` `10..128 s` reload ping, and `kexec_ram.ko` Wave 3 params verified. | **Certified** (`test_wave3_diagnostics.py`) | **Partial Live** (Bands `0/4/5` + `WDOG1` reset live; U-Boot overwrites `0x4FF00000` on warm reset) |
| **Wave 4** | Pin Mainline `6.12.120` (`kernel/upstream-ref.lock.json`), `imx6q-toraiz-sp16.dts` (`LDO-bypass` `1.25 V`, `/delete-node/ power-domain@1`, `LAN8720A` `RMII` `PHY_POLL`, `CWX4352` `PLL5_VIDEO_DIV`, `ramoops`), `sp16.config` (`CPU_IDLE=n`, `CPUFREQ=n`, `ATAG_DTB_COMPAT=n`), `initramfs/`, `tests/qemu-smoke.sh` (`2.09 s`), and [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](./01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md). | `zImage-sp16-dtb` cross-compiles (`<= 16 MiB`); DTB validates; `sh tests/qemu-smoke.sh` boots 4-core SMP `6.12.120-sp16` cleanly (`exit 0`). | **Certified** (`test_wave4_mainline.py`, `2.09 s` 4-core SMP QEMU) | **Verified Kernel + `/init` Live; SSH/SMP Pending** (`SP16_ZERO_FLASH_OK` -> `INIT_S2: eth0 up` live; `41a3187` SSH/SMP next boot) |
| **Wave 5** | Add Stage 4–5 peripherals (`usdhc3` `8 GB` eMMC, `usbh1`, `i2c1`, `audmux`/`ssi1..3`, `ecspi1 @1` without `@0`, `ecspi3`, `ecspi5`, `uart2`), `initramfs/rt_audio/` (`sp16-rt-tune`), and [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](./01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md). | RT/FPSCR/galcore/IRQ-plan guards (`sp16_rt_guard` + `sp16-rt-tune`) and Wave 5 DTB peripheral bindings verified cleanly. | **Certified** (`test_wave5_peripherals.py`) | **Pending HIL** (`cyclictest p99 < 150 us`, Stage 5A `pd_pu`/`etnaviv`, Triple-SSI `RED-09`, SPI/MIDI) |
| **Wave 6** | Forensic QA `L0..L4` (`65/65` baseline, `12/12` / `31/31` mutants killed, chaos/ASan/QEMU soak), `security-director` Red Team (`RT-01..RT-10`, `23/23` `sp16_safety_preflight` `PASS`, `0` `INV-FW-03` leaks, `20/20` GH Actions + `2/2` Dockerfiles SHA-pinned), and [`WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md). | `100%` suite pass, `100%` mutants killed, `0` Red Team `HIGH`/`CRITICAL` blockers, `0` `INV-FW-03` hits. | **Certified** (`test_wave6_release_and_security.py`, `12/12` killed) | **Go-Public on existing `origin`: NO-GO (`PRIVATE` retained)** due to `refs/pull/1/head` on `origin` |
| **Wave 7A/7B** | Real physical SP-16 HIL bring-up (`5d18e50` -> `41a3187` -> `e229c32`): 11 silicon bugs resolved (`subucom_spi0.1` `-c`, `alloc_page`, `PL310` order, `VMSPLIT_2G`, `+4 MiB` DTB pad, Ring-0 MMIO quiesce + `ACTLR`/`SCU=0`, ATAG clobber, `PFUZE100` LDO-bypass/`pd_pu`, **`FEC_OPEN_1` `cpuidle` freeze**, `imx2_wdt` ping, `CWX4352` `PLL5_VIDEO_DIV`), documented in [`HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md). | Host + QEMU regression suite `97/97 OK`; physical SP-16 boots `6.12.120-sp16` + `/init` + LCD Tux/Bands `4/5`. | **Certified** (`97/97 OK` at `e229c32`, QEMU `2.09 s`) | **Kernel + `/init` Live; SSH + 4-Core SMP Next Boot** (`[PENDING-HIL-VERIFICATION]`) |
| **Wave 8** | Triple-SSI ASoC (`0001-asoc-ak4458-add-ak4452-compatible.patch`, `ak4452@12/@13`, `ak5386_in/dsf`, `audmux` 6 ports, `sound_sp16`, `anaclk1` + `CLK_CONT`), DTS GPIOs (`XREADY1/2`, `MIDI_PASS`, `USBPWR_OC`), and `sp16-dsf-probe` CLI (`tests/test_wave8_silicon_audio.py`). | Host C99 + DTS + `sp16-dsf-probe` + `0001`/`0002` patch sandbox checks pass cleanly (`97/97 OK`). | **Certified** (`test_wave8_silicon_audio.py`) | **Pending HIL** (live ALSA Triple-SSI + `sp16-dsf-probe` validation after SSH) |
