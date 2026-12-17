---
id: NEWKERNEL-ATLAS-04
title: "Governance, Clean-Room Tooling, Container Toolchains, CI/HIL/Release & Wave QA Matrix"
domain: qa-governance
topic: tooling-ci-cleanroom-and-wave-tests
status: active
verified_commit: 0f2e6a9320ad7117d32c5ca95f37c46b96463e35
code_anchors:
  - craftsman.config.json
  - .agents/rules/loader-kernel-safety.md
  - .agents/rules/tests-forensic-sod.md
  - .github/workflows/ci.yml
  - .github/workflows/hil.yml
  - .github/workflows/release.yml
  - toolchain/stock-3.0.101/Dockerfile
  - toolchain/mainline-6.12/Dockerfile
  - tools/changelog.py#section
  - tools/check-cleanroom.py#scan_tree
  - tools/check-markdown-links.py#check_file
  - tools/stage-usb.ps1
  - tests/run-all.sh
  - tests/qemu-smoke.sh
  - tests/test_wave0_gates.py#test_craftsman_config_contract
  - tests/test_wave1_stock_kbuild.py#TestWave1ExtractorAndAbiFuzzing
  - tests/test_wave2_loader.py#test_kexec_ram_ring0_quiesce_sequence_c99_host_test
  - tests/test_wave3_diagnostics.py#TestWave3FbPostcodeCompiledC
  - tests/test_wave4_mainline.py#TestWave4Stage3InitCompiledCAndSandbox
  - tests/test_wave5_peripherals.py#TestWave5RtAudioCompiledC
  - tests/test_wave6_release_and_security.py#TestWave6WorkflowAndContainerPinning
---

# 04 — Governance, Clean-Room Tooling, Container Toolchains, CI/HIL/Release & Wave QA Matrix

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`)  
> **QA Baseline:** [`WAVE6-CERTIFICATION-REPORT.md`](../02-qa/WAVE6-CERTIFICATION-REPORT.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md)  
> **Go-Public Verdict:** **`HF-04` RESOLVED** at `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b` (`PB-01`, `PB-04`, `PB-05`, `PB-06`, `PB-07`, `PB-09`, `PB-11`, `PB-12` RESOLVED). **NO-GO (`PRIVATE` retained)** until `P0-01` (`refs/pull/1/head`) clean mirror lands.

---

## 1. Studio Governance, SoD & Indexer Constraints (`PB-01`, `PB-06`, `PB-07`, `PB-13`)

### 1.1 Configuration & Rule Boundaries `[OBSERVED-CODE-VERIFIED]`

- **SoD & Rules (`craftsman.config.json`):** Enforces `coreDirs` (`loader`, `stub`, `stock-kbuild`, `kernel`, `initramfs`, `bootmenu-app`, `tools`, `toolchain`) strictly separated from `testDirs` (`tests`) and `dataDirs` (`fixtures`). Both `.agents/rules/loader-kernel-safety.md` and `.agents/rules/tests-forensic-sod.md` use valid Antigravity `trigger: glob` with double-quoted CSV `globs:` strings.
- **Code Atlas Indexer (`.gemini/code-atlas.json`):** Tracks `26` files, `281` symbols, `7` invariants, `13` docAnchors, and `9` aliases at `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b`. It omits `.S`, `.dts`, `.sh`, `.ps1`, `.yml`, `Dockerfile`, and `~17` C functions whose signatures wrap across lines or use `static` storage (`loader/kexec_ram.c`, `loader/kexec_validate.c`, `initramfs/ramoops/`), while emitting `5` spurious `struct` entries from function parameter lists (`Pass 2A` §1.6).

### 1.2 Active Governance Drift `[ADJUDICATED-GAP]`

- **`PB-01` (`P0`) `[RESOLVED HF-04]`:** `craftsman.config.json` upgraded to `0.5.2`; Wave 0 contract test updated to structured YAML parsing (no static string assertions).
- **`PB-06` (`P1`) `[RESOLVED HF-04]`:** `craftsman.config.json` aligned to `0.5.2` with `opencodeOffload.enabled`; coverage threshold reconciled with measured `87.44%`.
- **`PB-07` (`P2`) `[RESOLVED HF-04]`:** Legacy doc frontmatter statuses normalized to single-word `VALID_DOC_STATUSES`; `docs-truth-auditor.js` exits `0`.
- **`PB-13` (`P2` Inventory Drift):** `SPEC-TO-TEST-MATRIX.md:43,57` cites `4` `AGENTS.md` files (actual `5`) and `loader/hello_probe.c` (actual `loader/hello_probe/hello_probe.c`); `tests/README.md` cites `v0.4.0` and only Wave 0; `knowledge-vault/_index.md:36` listed a missing `03-architecture-decisions/` directory.

---

## 2. Clean-Room Scanner (`INV-FW-03`), USB Staging, Changelog & Link Gates

| Tool | Verified Strengths `[OBSERVED-CODE-VERIFIED]` | Adjudicated Blindspots / Defects (`HF-04`) `[ADJUDICATED-GAP]` |
| :--- | :--- | :--- |
| **`tools/check-cleanroom.py`** (`#scan_tree`) | Exits `0` on `HEAD`, `20` local commits, and `out/*` binaries (`0` RFC 1918 IPs, MACs, host paths, or keys) | `PB-12`: `SKIP_DIRS` (`work`, `build`, `out`, `dist`, `.gemini`) skips nested directories at any depth (`L110`); misses non-prefixed `.key`, PGP private keys, Base64/C-array keys, UTF-16LE / non-UTF-8 files (`L117-120`); `ALLOWED_IP_PREFIXES` (`L37,82`) is dead code. |
| **`tools/stage-usb.ps1`** | `Set-StrictMode -Version Latest`, `DriveType=2`, `FAT32`, `BusType=USB`, NUL/UNC/`..` & source `ReparsePoint` rejection | `[RESOLVED HF-04]` Excludes `SHA256SUMS.txt` from self-hash, adds `-Force`, destination reparse check, and hash parity. |
| **`tools/changelog.py`** (`#section`) | Verifies `## [<version>]` section exists and is non-empty (`tools/changelog.py --check 1.0.0` exits `0`) | `PB-12`: Accepts empty subheadings (`### Added` alone) and does not enforce SemVer, `## [Unreleased]`, or `YYYY-MM-DD` Keep a Changelog `1.1.0` rules. |
| **`tools/check-markdown-links.py`** (`#check_file`) | Exits `0` across all repo Markdown files, enforcing in-root target resolution | `PB-12`: Fails on double-backtick spans and paths with `)`, ignores `[id]: path` ref links and `#anchor` existence, and applies `SKIP_DIRS` at any depth. |

---

## 3. Reproducible Toolchains, CI/HIL/Release & Go-Public Blockers (`P0-01`, `PB-04`, `PB-11`)

### 3.1 Container Toolchains & GitHub Actions `[OBSERVED-CODE-VERIFIED]`

- **Container Pinning (`2/2`):** `toolchain/stock-3.0.101/Dockerfile` and `toolchain/mainline-6.12/Dockerfile` pin `debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e`.
- **Actions Pinning (`20/20`):** `.github/workflows/ci.yml` (`15`), `hil.yml` (`1`), and `release.yml` (`4`) pin all `uses:` targets to 40-char commit SHAs.
- **CI Jobs (`ci.yml`):** `lint`, `cleanroom`, `tests`, `stock-kbuild`, `loader`, `kernel-6-12`, and `qemu-smoke` (`tests/qemu-smoke.sh` boots `sabrelite -m 1024 -smp 4` with `initcall_blacklist=imx_ipu_init sp16_qemu_smoke=1`).

### 3.2 Critical Release, Toolchain & Go-Public Findings `[ADJUDICATED-GAP]`

- **`P0-01` (`INV-FW-03` Go-Public Blocker):** On GitHub `origin`, server-managed `refs/pull/1/head` (`a27a9ae564a3cc9122b5d655ce4db8b70c5a8f87`) keeps commit `9e76650f9301` reachable, containing `85` `host-user-path` leaks in committed Kbuild `.cmd` files (`loader/hello_probe/.hello_probe.*.cmd`). Because `refs/pull/*` survives force-pushing `main`, flipping `labestiaroot/newkernel` to `PUBLIC` exposes host paths immediately. **Fix:** Push clean `main` + tags to a new repository (`0` `refs/pull/*`) or have GitHub Support GC `refs/pull/1/head`.
- **`PB-04` (`P1`) `[RESOLVED HF-04]`:** Release attestation gated on public repos; SBOM/SHA256SUMS included; qemu-smoke and link checks run before draft release.
- **`PB-11` (`P2`) `[RESOLVED HF-04]`:** Studio-Grade CI with concurrency, fast-fail, cached headers/ccache, gcc+clang ASan/UBSan matrix, artifact-verify, 2-boot qemu-smoke; `ci-images.yml` GHCR native docker build; `nightly-hardening.yml`; armhf Dockerfile; `-ffile-prefix-map`.

---

## 4. Forensic Wave `0..6` Test Architecture & `sp16_safety_preflight` Nuance

### 4.1 Wave `0..6` Suite Matrix (`tests/run-all.sh`) `[OBSERVED-CODE-VERIFIED]`

| Module | Certified Wave 6 Count | Key Targets & Harnesses | Adjudicated Test Defects (`HF-04`) |
| :--- | :---: | :--- | :--- |
| `tests/test_wave0_gates.py` | `19` tests | Clean-room, changelog, links, lockfiles, `app.ini`, PowerShell `stage-usb.ps1` sandbox | **`PB-01` (`P0` LIVE FAIL):** `L305` asserts `0.4.1` vs `0.5.0`; `L932` makes `SPEC-TO-TEST-MATRIX.md` check optional |
| `tests/test_wave1_stock_kbuild.py` | `8` tests | `Module.symvers` (`5,099`), `15/15` `.ko`, synthetic `uImage` + CRC fuzzing | `PB-08`: `L600` silent `is_file()` skip; `467/562` lines in `extract_symvers.py` (`16+` uncovered branches) |
| `tests/test_wave2_loader.py` | `15` tests | C99 `kexec_validate.c`, `launch-kernel.sh` POSIX `ash` exit `0..4`, `stub/` ARMv7 objdump | `PB-08`: `L1155` silent skip; `L1187` ring-0 test mocks `filp_open`/`alloc_page` (L1/L2/`WDOG1` unexecuted); `L910` tests single-token `cmdline` only (`PB-03`) |
| `tests/test_wave3_diagnostics.py` | `8` tests | C99 `fb_postcode`, `ramoops`, `WDOG1` `WCR`, `sp16_fb_paddr` launch flags | `PB-08`: `L1060` silent skip; misses `gpiodrv`/`watchdog`/`O_NOFOLLOW`/`uint64` wraparound (`PA-08`, `P1-03`) |
| `tests/test_wave4_mainline.py` | `7` tests | `6.12.120` lockfile, `stage3_init.c` sandbox, `qemu-smoke.sh` guards, DTB checks | `PB-08`: `L577` hardcodes `C:\` `work/` path & uses `3` silent `is_file()` skips (`L482,544,580`); misses `qemu-smoke.sh` error branches |
| `tests/test_wave5_peripherals.py` | `4` tests | C99 `sp16_rt_guard.c`, `sp16-rt-tune`, DTS audio/storage/USB/MIDI nodes | `PA-13`: `L455` asserts `ssi` IRQ on Core 3 (violating `HAL-04`); `L473` asserts `usdhc3 read-only;` (`PA-05`); `L463` silent skip |
| `tests/test_wave6_release_and_security.py` | `4` tests | Workflow SHA pinning (`20/20`), Dockerfile digest pinning (`2/2`), `VERSION` vs `CHANGELOG` | **`PB-05` (`P1`) `[RESOLVED HF-04]`:** Structured YAML tests replace static string assertions |

### 4.2 Static `sp16_safety_preflight` `14/14` Nuance `[OBSERVED-CODE-VERIFIED]`

All `14` required production targets (`+2` bonus: `imx6q-toraiz-sp16.dts`, `initramfs/build-initramfs.sh`) scored **`PASS (0 BLOCK, 0 WARN)`** under `sp16-atlas` MCP `sp16_safety_preflight`. However, `projects/pioneer-firmware-atlas/core/safety-preflight.js` is a line-level regex scanner: it catches explicit `/dev/gpiodrv` reads, `/dev/watchdog` opens, `0x40017006`, `MCL_FUTURE`, `TX[103]`, and RFC 1918 IPs, **but cannot detect missing defensive blacklist entries (`PA-08`), missing `O_NOFOLLOW` (`CWE-59`), Linux `6.12` ignoring DTS `read-only;` (`PA-05`), or omitted `TX[102]=1` mute (`PB-02`)**. Semantic Tier S auditing and `HF-01..HF-04` remediation remain mandatory before physical SP-16 HIL execution.
