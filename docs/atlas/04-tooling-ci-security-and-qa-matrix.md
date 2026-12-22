---
id: NEWKERNEL-ATLAS-04
title: "Governance, Clean-Room Tooling, Container Toolchains, CI/HIL/Release & Wave QA Matrix"
domain: qa-governance
topic: tooling-ci-cleanroom-and-wave-tests
status: active
verified_commit: e229c32b2ff8714ede894dd43b6c7277682564ad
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

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`) · **Wave 7 HIL Report:** [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md)  
> **QA Baseline:** [`WAVE6-CERTIFICATION-REPORT.md`](../02-qa/WAVE6-CERTIFICATION-REPORT.md) · [`SPEC-TO-TEST-MATRIX.md`](../00-inception/SPEC-TO-TEST-MATRIX.md) · [`THREAT-MODEL.md`](../00-inception/THREAT-MODEL.md)  
> **Go-Public Verdict:** **`HF-04` + Wave 7B/Stage 5B QA (`109/109 OK`, `3e53c7c`) RESOLVED.** PR #11 merged to `main` at `181317d` and PR #13 merged at `3e53c7c` with **`10/10` CI checks green** (including Wave 4 QEMU auto-split smoke test and Full `out/` artifact certification) + **live physical SP-16 HIL pass** (SSH `4.47 s`, 4-core SMP, WDOG1 `73.15 s`, clean `imx-drm`/`pwm-backlight 5/5`, PFUZE100/I2C0 codecs, ZERO-FLASH intact). PR automation uses GitHub Native Auto-Merge and active Repository Rulesets (no custom automerge workflow). **NO-GO (`PRIVATE` retained)** on existing `origin` until `P0-01` (`refs/pull/1/head`) clean mirror lands.

---

## 1. Studio Governance, SoD & Indexer Constraints (`PB-01`, `PB-06`, `PB-07`, `PB-13`)

### 1.1 Configuration & Rule Boundaries `[OBSERVED-CODE-VERIFIED]`

- **SoD & Rules (`craftsman.config.json`):** Enforces `coreDirs` (`loader`, `stub`, `stock-kbuild`, `kernel`, `initramfs`, `bootmenu-app`, `tools`, `toolchain`) strictly separated from `testDirs` (`tests`) and `dataDirs` (`fixtures`). Both `.agents/rules/loader-kernel-safety.md` and `.agents/rules/tests-forensic-sod.md` use valid Antigravity `trigger: glob` with double-quoted CSV `globs:` strings.
- **Code Atlas Indexer (`.gemini/code-atlas.json`):** Tracks `26` files, `281` symbols, `7` invariants, `13` docAnchors, and `9` aliases at `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b`. It omits `.S`, `.dts`, `.sh`, `.ps1`, `.yml`, `Dockerfile`, and `~17` C functions whose signatures wrap across lines or use `static` storage (`loader/kexec_ram.c`, `loader/kexec_validate.c`, `initramfs/ramoops/`), while emitting `5` spurious `struct` entries from function parameter lists (`Pass 2A` §1.6).

### 1.2 Active Governance Drift `[ADJUDICATED-GAP]`

- **`PB-01` (`P0`) `[RESOLVED HF-04]`:** `craftsman.config.json` upgraded to `0.5.2`; Wave 0 contract test updated to structured YAML parsing (no static string assertions).
- **`PB-06` (`P1`) `[RESOLVED HF-04]`:** `craftsman.config.json` aligned to `0.5.2` with `opencodeOffload.enabled`; coverage threshold reconciled with measured `87.44%`.
- **`PB-07` (`P2`) `[RESOLVED HF-04]`:** Legacy doc frontmatter statuses normalized to single-word `VALID_DOC_STATUSES`; `docs-truth-auditor.js` exits `0`.
- **`PB-13` (`P2` Inventory Synced):** `docs/FILE-MAP.md`, `tests/README.md`, `docs/ROADMAP.md`, and `knowledge-vault/_index.md` updated to reflect Wave 7A/7B (`41a3187` / `e229c32`), Wave 8 (`sp16-dsf-probe`), Stage 5B (`3e53c7c`), and `109/109` tests.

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
- **CI Jobs (`ci.yml`):** `lint`, `cleanroom`, `tests`, `stock-kbuild`, `loader`, `kernel-6-12`, and `qemu-smoke` (`tests/qemu-smoke.sh` boots `sabrelite -m 1024 -smp 4` with `console=ttymxc0,115200 earlycon drm_kms_helper.fbdev_emulation=0 panic=-1 sp16_qemu_smoke=1`, verified in `2.09 s` at `e229c32`).
- **Native Auto-Merge & Repository Rulesets:** `main-protection` (PR + required `CI Gate`, no direct pushes/force-push/deletion, admin-only bypass) and `release-tags-protection` (`refs/tags/v*`, admin-only bypass) are active. GitHub Native Auto-Merge (`allow_auto_merge: true`, `allow_update_branch: true`, `delete_branch_on_merge: true`) is restricted to the write/admin core devteam (`labestiaroot`, `hdslave`, `Tristantinus`, `jpanneton`); fork PR workflows require `fork-pr-contributor-approval = all_external_contributors` before CI runs, and no custom write-privileged `workflow_run` automerge workflow exists.

### 3.2 Critical Release, Toolchain & Go-Public Findings `[ADJUDICATED-GAP]`

- **`P0-01` (`INV-FW-03` Go-Public Blocker):** On GitHub `origin`, server-managed `refs/pull/1/head` (`a27a9ae564a3cc9122b5d655ce4db8b70c5a8f87`) keeps commit `9e76650f9301` reachable, containing `85` `host-user-path` leaks in committed Kbuild `.cmd` files (`loader/hello_probe/.hello_probe.*.cmd`). Because `refs/pull/*` survives force-pushing `main`, flipping `labestiaroot/newkernel` to `PUBLIC` exposes host paths immediately. **Fix:** Push clean `main` + tags to a new repository (`0` `refs/pull/*`) or have GitHub Support GC `refs/pull/1/head`.
- **`PB-04` (`P1`) `[RESOLVED HF-04]`:** Release attestation gated on public repos; SBOM/SHA256SUMS included; qemu-smoke and link checks run before draft release.
- **`PB-11` (`P2`) `[RESOLVED HF-04]`:** Studio-Grade CI with concurrency, fast-fail, cached headers/ccache, gcc+clang ASan/UBSan matrix, artifact-verify, 2-boot qemu-smoke; `ci-images.yml` GHCR native docker build; `nightly-hardening.yml`; armhf Dockerfile; `-ffile-prefix-map`.

### 3.3 QEMU Smoke `zImage`/DTB Split Contract (`CONFIG_ARM_ATAG_DTB_COMPAT=n`) `[OBSERVED-CODE-VERIFIED]`

- **Root cause (production config intentional):** `kernel/configs/sp16.config` intentionally disables `CONFIG_ARM_ATAG_DTB_COMPAT` (`# CONFIG_ARM_ATAG_DTB_COMPAT is not set`) so stale Pioneer U-Boot ATAGs cannot clobber `/chosen/bootargs` on physical SP-16 hardware.
- **QEMU delivery mismatch:** When QEMU is given `-kernel zImage-sp16-dtb -append ...` without `-dtb`, QEMU delivers `-append` via ATAGs. Linux `6.12` (with `CONFIG_ARM_ATAG_DTB_COMPAT=n`) ignores those ATAGs, so the kernel never sees `sp16_qemu_smoke=1` and the smoke run times out (for example, waiting on `imx-drm` fbdev) instead of exiting cleanly.
- **Implemented contract (`tests/qemu-smoke.sh`, empirically verified: `qemu-smoke PASS` in ~2 s):** `tests/qemu-smoke.sh` inspects the ARM zImage header (`0x016F2818`, `_start`/`_edata`) and the appended FDT magic (`0xD00DFEED`), splits `zImage-sp16-dtb` in a temporary directory into a raw `zImage` + `sp16.dtb` (or accepts an explicit `--dtb <path>`), then launches `qemu-system-arm -M sabrelite -m 1024 -smp 4 -kernel <zImage> -dtb <sp16.dtb> -append ...`. This lets QEMU patch `/chosen/bootargs` directly in RAM while preserving `CONFIG_ARM_ATAG_DTB_COMPAT=n` in the production binary.
- **Manual invocation rule:** Do **not** pass an appended `zImage-sp16-dtb` alone to QEMU with `-append`. Use an unappended `zImage` plus `-dtb imx6q-toraiz-sp16.dtb` (or let `tests/qemu-smoke.sh --image zImage-sp16-dtb` perform the split automatically).

---

## 4. Forensic Wave `0..8` Test Architecture (`109/109 OK` at `3e53c7c`) & `sp16_safety_preflight`

### 4.1 Wave `0..8` Suite Matrix (`tests/run-all.sh`) `[OBSERVED-CODE-VERIFIED]`

At commit `3e53c7c`, `sh tests/run-all.sh` passes **`109/109` tests (`0` skipped)** across all forensic test modules (`test_wave0_gates.py`, `test_wave1_stock_kbuild.py`, `test_wave2_loader.py`, `test_wave3_diagnostics.py`, `test_wave4_mainline.py`, `test_wave5_peripherals.py`, `test_wave6_release_and_security.py`, `test_wave8_silicon_audio.py`, plus Stage 5B SDMA/USB-A/tempmon/console and CD Auto-Merge anchored `is_forbidden_device_path()` regression tests), including Wave 7B regression tests for silicon MMIO quiesce, `ACTLR`/`SCU_CTRL=0`, `VMSPLIT_2G` (`sp16_va_to_phys`), `+4 MiB` `dtb_dst` padding, `LDO-bypass` DTS (`sw1ab`/`sw1c`/`reg_pu`, `/delete-node/ power-domain@1`), `# CONFIG_CPU_IDLE is not set`, `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`, `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`, `ethphy1` `reset-gpios` (`PHY_POLL`), `LDB_DI0_SEL -> PLL5_VIDEO_DIV`, `0002-watchdog-imx2-wdt-ping-when-running.patch`, `fec.macaddr=` forwarding, `SP16_NET_CARRIER`, and `stage-usb.ps1 -BootmenuAppDir -CleanTarget`.

### 4.2 Static `sp16_safety_preflight` `14/14` Nuance `[OBSERVED-CODE-VERIFIED]`

All `14` required production targets (`+2` bonus: `imx6q-toraiz-sp16.dts`, `initramfs/build-initramfs.sh`) scored **`PASS (0 BLOCK, 0 WARN)`** under `sp16-atlas` MCP `sp16_safety_preflight`. However, `projects/pioneer-firmware-atlas/core/safety-preflight.js` is a line-level regex scanner: it catches explicit `/dev/gpiodrv` reads, `/dev/watchdog` opens, `0x40017006`, `MCL_FUTURE`, `TX[103]`, and RFC 1918 IPs, **but cannot detect missing defensive blacklist entries (`PA-08`), missing `O_NOFOLLOW` (`CWE-59`), Linux `6.12` ignoring DTS `read-only;` (`PA-05`), or omitted `TX[102]=1` mute (`PB-02`)**. Semantic Tier S auditing and `HF-01..HF-04` remediation remain mandatory before physical SP-16 HIL execution.
