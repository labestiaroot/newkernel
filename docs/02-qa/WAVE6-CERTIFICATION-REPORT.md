---
id: newkernel-wave6-certification-report
title: "Wave 6 Forensic QA, Chaos, Mutation & Red Team Certification Report (v1.0.0)"
type: certification-report
version: "1.0.0"
status: "CERTIFIED (Host/CI/QEMU) — PRIVATE REPO RETAINED"
date: "2026-12-06"
branch: "w6/forensic-qa-redteam-release"
repository: "labestiaroot/newkernel"
license: "GPL-2.0-only"
clean_room_policy: "INV-FW-03"
---

# Wave 6 Forensic QA, Chaos, Mutation & Red Team Certification Report (`v1.0.0`)

> **Release Target:** `labestiaroot/newkernel` · **`VERSION = 1.0.0`** · **`GPL-2.0-only`** ([`LICENSE`](../../LICENSE))  
> **Architecture:** Strategy A — Zero-Flash Volatile DRAM Boot (`bootmenu` -> `launch-kernel.sh` -> `kexec_ram.ko` -> ARMv7 `1:1` stub -> Mainline `Linux 6.12.120-sp16` + embedded `initramfs`)  
> **Governance & Contracts:** [`PRD.md`](../00-inception/PRD.md) · [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md) · [`USER-WORKFLOW-MATRIX.md`](../00-inception/USER-WORKFLOW-MATRIX.md) · [`ROADMAP.md`](../ROADMAP.md)  
> **Clean-Room Law (`INV-FW-03`):** Zero RFC 1918 literal IPs, real MACs, OCOTP serials, local host paths, or `dm-crypt` key filenames/bytes anywhere in repo, history, or binaries.

---

## 1. Executive Certification Summary

Wave 6 forensic verification (`L0`–`L4`), chaos/ASan/QEMU soak testing, and Red Team hardware/clean-room audits completed on `v1.0.0` with **100% pass across all Host, CI, QEMU, Mutation, and Security gates**. Physical on-device SP-16 Hardware-in-the-Loop (`HIL`) execution remains **Pending On-Device Execution**, and the GitHub repository **remains `PRIVATE`** due to a server-managed pull request ref on `origin` (`refs/pull/1/head`).

```mermaid
flowchart TD
    G0["L0-L3 Suite (65/65 PASS)\n0 skips, 0 mocks, 0 static tests"] --> G1["L4 Mutation (qa-mutation-auditor)\n12/12 M-01..M-12 KILLED (31/31 sub-mutants)"]
    G1 --> G2["Chaos & QEMU Soak (qa-chaos-director)\n3/3 QEMU 6.12.120-sp16 + 120 ASan + 400 CLI"]
    G2 --> G3["Red Team & Safety (security-director)\n10/10 RT-01..10 + 23/23 sp16_safety_preflight\n0 INV-FW-03 leaks (HEAD, history, out/)"]
    G3 --> G4["Supply Chain Pinning\n20/20 GH Actions SHA + 2/2 Dockerfiles SHA-256"]
    G4 --> DEC["v1.0.0 Host/QEMU/CI: CERTIFIED\nPhysical SP-16 HIL: PENDING\nGo-Public on existing origin: NO-GO (PRIVATE retained)"]
```

| Gate / Audit Domain | Authority | Verified Result | Status |
| :--- | :--- | :--- | :---: |
| **L0 Anti-Mock & Anti-Static (`INV-14b`)** | `qa-coverage-auditor` | `craftsman_scan_mocks`: `PASS` (`0` violations across `4` Python core files); `0` static source-string tests (`forbidStaticStringTests: true`) | **PASS** |
| **L1–L3 Unit & Integration (`tests/run-all.sh`)** | `qa-test-engineer` / `qa-coverage-auditor` | **`65/65` tests PASS** (`100.911 s` Windows; `65/65` WSL Ubuntu), `0` skipped, `0` relaxed assertions | **PASS** |
| **Executable Python `trace` Coverage (Round 2)** | `qa-coverage-auditor` | **`87.44%`** aggregate (`89.03%` excl. `14` Python 3.14 lazy `__annotate__` lines) | **VERIFIED** |
| **L4 Sandboxed Mutation Testing** | `qa-mutation-auditor` | **`12/12` (`100%`)** `M-01..M-12` KILLED / **`31/31` (`100%`)** sub-mutants KILLED; `0` `SURVIVED`; clean tree | **PASS** |
| **Chaos, ASan/UBSan & QEMU ARMv7 Soak** | `qa-chaos-director` | **`3/3`** `sh tests/qemu-smoke.sh` PASS (`4.638 s` / `2.853 s` / `2.867 s`); **`120`** C99 ASan+LSan+UBSan (`3,359` ops) + **`400`** CLI/sh + **`32`** workers (`0` crashes/errors) | **PASS** |
| **Red Team (`RT-01..RT-10`) & Hardware Safety** | `security-director` | **`10/10` PASS** (`GO` for `v1.0.0`); **`23/23`** production files `sp16_safety_preflight` `PASS` (`0` Critical/High/Medium) | **PASS** |
| **`INV-FW-03` Clean-Room (Tree, History, Binaries)** | `security-director` | `0` leaks in `HEAD`, `0` leaks in local `git log --all -p` (`11` commits, `1,917,479 B`), `0` leaks in compiled `out/*` binaries | **PASS** |
| **Supply-Chain Pinning** | `security-director` / `test_wave6` | **`20/20`** GitHub Actions `uses:` pinned to 40-char commit SHAs; **`2/2`** Dockerfiles pinned by `sha256` digest | **PASS** |
| **Physical SP-16 Hardware-in-the-Loop (HIL)** | Hardware Bench (Pending) | Stage 0–5 physical device runs not yet executed on unit | **PENDING** |
| **Go-Public Visibility Flip (`origin`)** | `security-director` | `NO-GO` on existing `origin` solely due to GitHub server-managed `refs/pull/1/head` (`a27a9ae564a3cc9122b5d655ce4db8b70c5a8f87`, parent `9e76650f9301`) | **PRIVATE RETAINED** |

---

## 2. L0–L3 Unit, Integration & Python Coverage Metrics

### 2.1 Test Suite Execution (`tests/run-all.sh`)

- **Windows Host:** `65/65` tests `PASS` in `100.911 s` (`0` skipped, `0` relaxed assertions).
- **WSL Ubuntu Host:** `65/65` tests `PASS` (`0` skipped, `0` relaxed assertions).
- **Suite Breakdown (`7` Forensic Modules):**
  - [`tests/test_wave0_gates.py`](../../tests/test_wave0_gates.py) (`19` tests): clean-room regex & sandbox gates, `VERSION`/`CHANGELOG`, Markdown link verifier, JSON lockfile schema, `app.ini` zero-flash contract, PowerShell `stage-usb.ps1` guards (`DriveType=2`, `BusType=USB`, reparse-point/symlink block), inception completeness, and `AGENTS.md` byte budgets.
  - [`tests/test_wave1_stock_kbuild.py`](../../tests/test_wave1_stock_kbuild.py) (`8` tests): `Module.symvers` (`5,099` exports), `symvers-manifest.json` (`15/15` stock `.ko`), synthetic `uImage` extraction, ABI/CRC corruption fuzzing, and `out/hello_probe.ko` ABI check.
  - [`tests/test_wave2_loader.py`](../../tests/test_wave2_loader.py) (`15` tests): C99 bounds validator (`kexec_validate.c`), `launch-kernel.sh` POSIX `ash` exit codes `0..4`, `$LOG_RUN` FD detachment, `remount,ro` `EBUSY` aborts, traversal/symlink rejection, `kexec_ram.ko` Ring-0 quiesce sequence, and `stub/kexec_trampoline.S` (`SCTLR` `0x1005` clear + zero relocations).
  - [`tests/test_wave3_diagnostics.py`](../../tests/test_wave3_diagnostics.py) (`8` tests): `fb_postcode` C99 pixel bounds & `sp16-fb-postcode` CLI, `sp16_ramoops` C99 region/CRC32/CLI (`--write`, `--read --json`, `--verify`), `wdt_timeout_sec` & `sp16_fb_paddr` validation, and `kexec_ram.ko` Wave 3 parameter ABI.
  - [`tests/test_wave4_mainline.py`](../../tests/test_wave4_mainline.py) (`8` tests): `kernel/upstream-ref.lock.json` (`6.12.120`), zero vendored kernel trees, C99 `stage3_init`, `/init` sandbox fallback/RW rejection, `tests/qemu-smoke.sh` guards, DTB properties, `out/zImage-sp16-dtb` appended FDT, and DTS compilation invariants.
  - [`tests/test_wave5_peripherals.py`](../../tests/test_wave5_peripherals.py) (`3` tests): C99 `sp16_rt_guard`, `sp16-rt-tune` CLI (`--verify-fpscr`, `--check-p99`, `--check-no-galcore`, `--dry-run`), and Wave 5 DTB peripherals (`usdhc3` `ro`, `usbh1`, `i2c1`, `ssi1..3`, `ecspi1 @1` without `@0`, `ecspi3`, `ecspi5`, `uart2`).
  - [`tests/test_wave6_release_and_security.py`](../../tests/test_wave6_release_and_security.py) (`4` tests): 40-char SHA action pinning (`ci.yml`, `hil.yml`, `release.yml`), `sha256` digest Dockerfile pinning (`stock-3.0.101`, `mainline-6.12`), release bundle/SPDX 2.3 SBOM/attestation/draft workflow contract, and `VERSION 1.0.0` changelog gate.

### 2.2 Executable Python `trace` Coverage (`qa-coverage-auditor` Round 2)

| Python Production File | Executed / Total Lines | Coverage % | Notes |
| :--- | :---: | :---: | :--- |
| [`tools/changelog.py`](../../tools/changelog.py) | `39 / 39` | **`100.00%`** | Full branch & CLI coverage |
| [`tools/check-cleanroom.py`](../../tools/check-cleanroom.py) | `97 / 99` | **`97.98%`** | Covered across `TestCleanRoomGate` |
| [`tools/check-markdown-links.py`](../../tools/check-markdown-links.py) | `79 / 80` | **`98.75%`** | Covered across `TestMarkdownLinksGate` |
| [`stock-kbuild/extract_symvers.py`](../../stock-kbuild/extract_symvers.py) | `467 / 562` | **`83.10%`** (`85.22%` excl. `__annotate__`) | `467 / 548` excluding `14` Python 3.14 lazy `__annotate__` lines |
| **Aggregate Python Core** | **`682 / 780`** | **`87.44%`** (**`89.03%`** excl. `__annotate__`) | `craftsman_scan_mocks`: `PASS` (`0` violations across `4` scanned Python core files) |

---

## 3. L4 Sandboxed Mutation Testing (`qa-mutation-auditor` Final Sign-Off)

All 12 catalog mutant families (`M-01..M-12`, decomposed into `31` concrete sub-mutants) defined in [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md) were injected individually inside an isolated temporary sandbox and verified against the live test suite:

| Metric | Result | Verification Guarantee |
| :--- | :---: | :--- |
| **Catalog Mutant IDs (`M-01..M-12`)** | **`12 / 12` (`100%`) KILLED** | `0` `SURVIVED` |
| **Granular Sub-Mutants Executed** | **`31 / 31` (`100%`) KILLED** | `0` `SURVIVED` |
| **Workspace Hygiene** | **Clean** | Temporary mutation sandbox deleted cleanly; `git status` unmodified |

---

## 4. Chaos Engineering, ASan/UBSan & QEMU ARMv7 Soak (`qa-chaos-director`)

### 4.1 Consecutive QEMU ARMv7 `sabrelite` Boot Soak (`sh tests/qemu-smoke.sh`)

| Run | Kernel Banner & Arch | Elapsed Time | Initramfs Serial Milestones | Panics / Oops / Hangs | Verdict |
| :---: | :--- | :---: | :---: | :---: | :---: |
| **Run 1** | `Linux 6.12.120-sp16 armv7l` | `4.638 s` | `9 / 9` | `0` | **PASS** |
| **Run 2** | `Linux 6.12.120-sp16 armv7l` | `2.853 s` | `9 / 9` | `0` | **PASS** |
| **Run 3** | `Linux 6.12.120-sp16 armv7l` | `2.867 s` | `9 / 9` | `0` | **PASS** |

### 4.2 Adversarial Concurrency & Sanitizer Fuzzing

- **C99 AddressSanitizer + LeakSanitizer + UndefinedBehaviorSanitizer (`ASan+LSan+UBSan`):** `120` concurrent iterations executing `3,359` operations across `kexec_validate`, `fb_postcode`, `sp16_ramoops`, and `sp16_rt_guard` — **`0` crashes, `0` ASan/LSan/UBSan errors**.
- **CLI & POSIX Shell Fault Injection:** `400` fault-injection iterations + `32` parallel workers targeting `launch-kernel.sh`, `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, and `stage-usb.ps1` — **`0` crashes, `0` false accepts**.

---

## 5. Red Team Security, Hardware Safety & Supply-Chain Audit (`security-director` Round 2)

### 5.1 Threat & Hardware Safety Verification (`RT-01..RT-10` & `sp16_safety_preflight`)

- **Red Team Local Sweep (`RT-01..RT-10`):** **`10 / 10` PASS** (`GO` for `v1.0.0`).
- **`sp16_safety_preflight` Hardware Survival Scanner:** **`23 / 23` production files PASS** (`0 CRITICAL`, `0 HIGH`, `0 MEDIUM`), certifying compliance with `ZERO-FLASH` (`INV-NK-01`), `H-05` (`/dev/gpiodrv` read ban), `ERR-11` (`GPIO5_IO05=0`), `ERR-12` (`MCL_CURRENT` only), `INV-MS-BL` (`/sys/class/backlight/backlight*` ban), `INV-MS-WDG` (`/dev/watchdog` userland ban), `CDC-SPI-32` (`0x40017006` ban), and `RED-09` teardown order.

### 5.2 Clean-Room (`INV-FW-03`) Binary & Git History Scan

| Inspection Surface | Scope / Size | `INV-FW-03` Leaks | Verdict |
| :--- | :--- | :---: | :---: |
| **Working Tree (`HEAD`)** | All tracked text & doc files | `0` | **PASS** |
| **Local Git History (`git log --all -p`)** | `11` commits (`1,917,479` bytes) | `0` | **PASS** |
| **Compiled `out/hello_probe.ko`** | `3,664` bytes (`vermagic` + symbol CRC check) | `0` | **PASS** |
| **Compiled `out/kexec_ram.ko`** | `28,628` bytes (`ABI OK`, `wdt_timeout_sec`, `ramoops_probe`) | `0` | **PASS** |
| **Compiled `out/imx6q-toraiz-sp16.dtb`** | `38,933` bytes | `0` | **PASS** |
| **Compiled `out/zImage-sp16-dtb`** | `8,066,765` bytes (`<= 16 MiB`, incl. piggy + embedded cpio) | `0` | **PASS** |

### 5.3 Supply-Chain Pinning

- **GitHub Actions Workflows:** **`20 / 20`** `uses:` directives pinned to 40-character commit SHAs across [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml), [`.github/workflows/hil.yml`](../../.github/workflows/hil.yml), and [`.github/workflows/release.yml`](../../.github/workflows/release.yml).
- **Toolchain Dockerfiles:** **`2 / 2`** Dockerfiles ([`toolchain/stock-3.0.101/Dockerfile`](../../toolchain/stock-3.0.101/Dockerfile) and [`toolchain/mainline-6.12/Dockerfile`](../../toolchain/mainline-6.12/Dockerfile)) pinned to `debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e`.

### 5.4 Go-Public Visibility Decision (`NO-GO` on Existing `origin` — `PRIVATE` Retained)

> [!CAUTION]
> **Visibility Status: `PRIVATE` RETAINED (`NO-GO` for flipping existing `origin` public directly).**  
> Although `HEAD`, all `11` local commits, and all compiled `out/` binaries contain `0` `INV-FW-03` leaks, the existing GitHub remote `origin` (`labestiaroot/newkernel`) retains a server-managed pull-request ref **`refs/pull/1/head`** pointing to commit **`a27a9ae564a3cc9122b5d655ce4db8b70c5a8f87`** (parent **`9e76650f9301`**), which cannot be deleted by force-pushing local branches.

**Mandatory Remediation Before Making Repository Public:**
1. **Option A (Recommended Clean Cut):** Create a fresh repository (`0` `refs/pull/*` history) and push only the verified clean `main` branch and `v1.0.0` tag.
2. **Option B (GitHub Support GC):** Request GitHub Support to remove/garbage-collect server-managed PR ref `refs/pull/1/head` on `labestiaroot/newkernel`, verify `git ls-remote origin` returns zero `refs/pull/*`, and only then flip repository visibility to public.

---

## 6. Pending Physical SP-16 Hardware-in-the-Loop (HIL) & Workspace `ATLAS-SYNC`

### 6.1 Physical HIL Execution Status (Pending On-Device Bench)

All host, QEMU, and CI prerequisites are complete; physical SP-16 device verification remains **Pending** until executed on target hardware using the Wave 2–5 runbooks and [`.github/workflows/hil.yml`](../../.github/workflows/hil.yml):

| Bring-Up Stage | Host / QEMU / CI Gate | Physical SP-16 HIL Gate | Runbook Reference |
| :--- | :---: | :---: | :--- |
| **Stage 0 (`hello_probe.ko`)** | **Certified** (`vermagic` + `15/15` CRC) | **Pending HIL** (`insmod`/`rmmod` on stock `3.0.101`) | [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md) (`W1-04`) |
| **Stage 1 (`kexec_ram.ko` + `stub/`)** | **Certified** (`ABI OK` + C99/ASan) | **Pending HIL** (self-kexec `< 5 s` via `bootmenu 1.3.0`) | [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) (`W2-09`) |
| **Stage 2 (`fb0` + `WDOG1` + `ramoops`)** | **Certified** (`fb_postcode` + `ramoops` C99) | **Pending HIL** (`WDOG1 <= 60 s` reset + `ramoops` retention) | [`STAGE2-ZERO-UART-RUNBOOK.md`](../01-bringup/STAGE2-ZERO-UART-RUNBOOK.md) |
| **Stage 3 (`6.12.120-sp16` + `eth0` SSH)** | **Certified** (`3/3` QEMU `sabrelite` PASS) | **Pending HIL** (`LAN8720A-CP` RMII + key-only SSH `<= 15 s`) | [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](../01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md) |
| **Stage 4–5 (RT SLA + Peripherals)** | **Certified** (`sp16_rt_guard` + DTB gates) | **Pending HIL** (`cyclictest p99 < 150 us` + `etnaviv` + Triple-SSI `RED-09`) | [`STAGE4-5-PERIPHERALS-RT-RUNBOOK.md`](../01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md) |

### 6.2 Parent Workspace `ATLAS-SYNC` Status

- Verified read-only against parent workspace **`sp16-atlas`** (`sp16_hardware_query`, `sp16_hal_query`, `sp16_safety_preflight`) and `build-livesp16-corpus.py --check` (`projects/sp16-hal/` and `projects/livesp16/` remain clean and unmodified).
