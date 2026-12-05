# `projects/newkernel` — Engineering Roadmap (Waves 0–6)

> **Constitution:** Agentic Craftsman Suite v0.4.0 (`Zero-Touch` Orchestration, Strict SoD, 100% Gate)  
> **Hardware Baseline:** Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `1 GiB` DDR3, stock `Linux 3.0.101-2790-gc248ed7`)  
> **Governing Specs:** [`ADR-001`](./00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-002`](./00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](./00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`LOADER-ABI-CONTRACT.md`](./00-inception/LOADER-ABI-CONTRACT.md)

---

## Wave Overview

```mermaid
flowchart LR
    W0["Wave 0: Inception & Contracts"] --> W1["Wave 1: stock-kbuild & symvers"]
    W1 --> W2["Wave 2: kexec_ram.ko + stub + launcher"]
    W2 --> W3["Wave 3: Mainline 6.12 LTS + DTS + fb0 + initramfs"]
    W3 --> W4["Wave 4: bootmenu-app & Forensic/Mutation QA"]
    W4 --> W5["Wave 5: Physical SP-16 Hardware Bring-Up"]
    W5 --> W6["Wave 6: Red Team & Public Release Gate"]
```

---

## Wave Breakdown & Exit Criteria

| Wave | Scope & Deliverables | Mandatory Exit Gate |
| :---: | :--- | :--- |
| **Wave 0** | Seal `ADR-001..003`, `LOADER-ABI-CONTRACT.md`, `ROADMAP.md`, `FILE-MAP.md`, `craftsman.config.json`, scoped `AGENTS.md`, `.agents/rules/*.md`, directory `README.md` charters, `knowledge-vault/_index.md`, `PRD.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`. | `0` placeholders, valid JSON, all scoped `AGENTS.md` `501..5999` bytes, `sp16_safety_preflight` clean. |
| **Wave 1** | Implement `stock-kbuild/` (`uImage` unpacker, `__kcrctab` / `__ksymtab` extractor, `Module.symvers` + `symvers-manifest.json` emitter, 15-module CRC verifier) and `toolchain/` pinned `armel` + `armhf` build containers. | Extract CRCs from BYO-UPD `uImage` with `0` mismatches and `0` missing symbols across all `15` stock `.ko` files. |
| **Wave 2** | Implement `stub/` (ARMv7 1:1 MMU-off `SCTLR` trampoline), `loader/` (`kexec_ram.ko` L1/L2 `/proc/kexec_ram/*` + `PL310` `outer_flush_all`/`outer_disable` + `cpu_down(1..3)`), and `bootmenu-app/launch-kernel.sh` (`sp16_kexec_preflight`, exit codes `0..4`). | `kexec_ram.ko` compiles cleanly against `stock-kbuild` `Module.symvers` with exact `vermagic`; `modprobe`/`vermagic` metadata verified; `0` `sp16_safety_preflight` blocks. |
| **Wave 3** | Pin Mainline `6.12 LTS` (`kernel/upstream-ref.lock.json`), author `imx6q-toraiz-sp16.dts` (`LAN8720A` `RMII`, `LVDS0`, `PWM2`, `uSDHC3`, `anaclk_1`, `ramoops` `0x4FF00000`), `configs/sp16.config` (`PREEMPT_RT`, `etnaviv`, `CONFIG_ARM_APPENDED_DTB=y`), `fb0` `800x480` RGB565 6-band postcode patch, and embedded `initramfs/` (`eth0` `${SP16_IP}` + Dropbear SSH). | `zImage-dtb` cross-compiles cleanly; `dtbs_check` passes; `initramfs` boots in QEMU ARMv7 `virt`/Sabre simulation painting `fb0` bands. |
| **Wave 4** | Build `bootmenu-app/` folder package (`app.ini`, `launch-kernel.sh`) and full Forensic QA suite in `tests/` (unit, contract negative `-EINVAL`/`-ENOENT`/`-EBUSY` fuzzing, `fb0` postcode pixel tests, POSIX `ash` tests, sandboxed Mutation Testing). | `sh tests/run-all.sh` `100%` pass; `100%` mutants killed; `0` static source-string tests (`INV-14b`). |
| **Wave 5** | Execute on-device Strategy A boot via USB `bootmenu 1.3.0`: verify `fb0` bands `0..5`, `eth0` SSH login, `dmesg` / `etnaviv` / `libgpiod` / `spidev` enumeration, `imx2-wdt` `60 s` auto-recovery fallback, and `ramoops` retention across warm reset. | Live `dmesg` + `/proc/interrupts` + `fb0` visual postcode capture verified with zero NAND/eMMC corruption. |
| **Wave 6** | Run `security-director` Red Team sweep (`INV-FW-03` clean-room audit, `ZERO-FLASH` static/runtime verification, `H-05`/`ERR-11`/`INV-MS-BL`/`INV-MS-WDG` guards) and harvest telemetry/lessons into `knowledge-vault/`. | `0` Red Team findings; clean-room regex sweep `0` hits; approved to open repository visibility (`GPL-2.0-only`). |
