# `projects/newkernel` — Repository File & Ownership Map (`FILE-MAP`)

> **Governance:** `craftsman.config.json` (v0.5.2) · [`ADR-003`](./00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md)  
> **SoD Boundary:** Production code lives in `coreDirs` (`loader`, `stub`, `stock-kbuild`, `kernel`, `initramfs`, `bootmenu-app`, `tools`, `toolchain`); verification suites live exclusively in `testDirs` (`tests`).

---

## Directory & Artifact Topology

| Path | Role / Scope | Governance Boundary | Charter / Rule Anchor |
| :--- | :--- | :--- | :--- |
| `craftsman.config.json` | Studio v0.5.2 SoD, coverage, mutation, and quality gate config | Tier 1 Architect (`Wave 0`) | [`craftsman.config.json`](../craftsman.config.json) |
| `AGENTS.md` | Project-wide hardware survival, clean-room, and SoD constitution | Tier 1 Architect | [`AGENTS.md`](../AGENTS.md) |
| `.agents/rules/loader-kernel-safety.md` | Antigravity glob rule for `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/` | Tier 1 Architect | [`.agents/rules/loader-kernel-safety.md`](../.agents/rules/loader-kernel-safety.md) |
| `.agents/rules/tests-forensic-sod.md` | Antigravity glob rule enforcing QA SoD and anti-static testing in `tests/` | Tier 1 Architect | [`.agents/rules/tests-forensic-sod.md`](../.agents/rules/tests-forensic-sod.md) |
| `docs/00-inception/` | Sealed Wave 0 specs (`ADR-001..003`, `LOADER-ABI-CONTRACT.md`, `PRD.md`, `THREAT-MODEL.md`, `SPEC-TO-TEST-MATRIX.md`) | Tier 1 Directors | [`LOADER-ABI-CONTRACT.md`](./00-inception/LOADER-ABI-CONTRACT.md) |
| `docs/01-bringup/` | Zero-UART, Mainline `6.12`, and Stage 4–5 Peripherals/RT bring-up runbooks | Docs / Bring-Up | [`STAGE3-MAINLINE-6-12-RUNBOOK.md`](./01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md) |
| `docs/02-qa/` | Wave 6 Forensic QA, Chaos, Mutation, and Red Team certification report | Tier S QA / Security | [`WAVE6-CERTIFICATION-REPORT.md`](./02-qa/WAVE6-CERTIFICATION-REPORT.md) |
| `docs/HIL-WAVE7-REPORT.md` | Wave 7A/7B real-hardware SP-16 HIL chronicle, 11 silicon fixes (`41a3187`), & collaborator handoff | Tier B `docs-architect` | [`HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md) |
| `docs/DEV-GROUP-ROADMAP.md` | Shareable English dev-group roadmap (done/proven, claimed Stage 5B scope, parallel zero-overlap workstreams, safety guardrails) | Tier B `docs-architect` | [`DEV-GROUP-ROADMAP.md`](./DEV-GROUP-ROADMAP.md) |
| `docs/AUDIO_CPU_EVIDENCE.md`, `docs/evidence/audio-cpu-2026-12-18/` | Audio-thread CPU evidence, stock 3.0.101 vs 6.12: builds, images, project, method, raw data | Contributor evidence (Tristantinus) | [`AUDIO_CPU_EVIDENCE.md`](./AUDIO_CPU_EVIDENCE.md) |
| `docs/AUDIO-PERIOD-BUDGET.md` | Audio accounting, placement experiments and ARM status ABI | Driver review | [Period budget](AUDIO-PERIOD-BUDGET.md) |
| `docs/AUDIO-RECOVERY-REVIEW.md` | Timer delivery, early IRQ threading, SSI restart timing and integration checks | Driver review | [Recovery review](AUDIO-RECOVERY-REVIEW.md) |
| `docs/AUDIO-TIMER-REVIEW.md` | Combined PR checks, CPU 2 timer traces, SDMA handoffs and remaining gates | Driver review | [Timer review](AUDIO-TIMER-REVIEW.md) |
| `docs/AUDIO-SUSTAIN-REVIEW.md` | PCM work, timer placement, thermal protection and updated kernel map | Driver review | [Sustained audio review](AUDIO-SUSTAIN-REVIEW.md) |
| `docs/AUDIO-RESTART-REVIEW.md` | Audio restart experiments, DMA ordering, linked map and remaining hardware checks | Driver review | [Audio restart review](AUDIO-RESTART-REVIEW.md) |
| `docs/KERNEL-PROCESSES.md` | BOOT-CONTRACT v0.2 processes P0–P4 expanded against the merged tree (keeper-first init, mute-before-stop, devaccess, crash/fallback matrix); kernel-only companion to the driver review | Tier B `docs-architect` | [`KERNEL-PROCESSES.md`](./KERNEL-PROCESSES.md) |
| `docs/sp16-field-notes/` | SP-16 on 6.12 field notes: hardware facts, gotchas, measurements and lessons per subsystem, mistakes log, corrections to repo docs | Docs / Bring-Up (Tristantinus) | [`README.md`](./sp16-field-notes/README.md) |
| `docs/DJS-1000.md` | Pioneer DJS-1000 against the SP-16 (CONFIRMED / ASSUMED per fact), the stock boot route, what a 6.12 DJS bring-up would need, the read-only capture kit, how the 6.12 path starts on a DJS | Docs / Bring-Up | [`DJS-1000.md`](./DJS-1000.md) |
| `docs/atlas/` | Code-First Architecture Atlas (`INDEX.md`, `01..04.md`, `newkernel-atlas-index.json`) & adjudicated gap ledger | Tier B `docs-architect` | [`docs/atlas/INDEX.md`](./atlas/INDEX.md) |
| `.github/` | SHA-pinned CI, HIL stub, Release SBOM/provenance, and image build workflows (`ci.yml`, `ci-images.yml`, `hil.yml`, `release.yml`); PR merges use GitHub Native Auto-Merge + Repository Rulesets (no custom automerge workflow) | Governance / CI | [`.github/workflows/ci.yml`](../.github/workflows/ci.yml) · [`.github/workflows/release.yml`](../.github/workflows/release.yml) |
| `docs/ROADMAP.md` | Wave 0–6 execution plan and exit gates | Tier 1 Architect | [`ROADMAP.md`](./ROADMAP.md) |
| `docs/FILE-MAP.md` | Canonical repository map (this file) | Tier 1 Architect | [`FILE-MAP.md`](./FILE-MAP.md) |
| `loader/` | Out-of-tree `kexec_ram.ko` kernel module (`L1` params, `L2` `/proc/kexec_ram/*`, `cpu_down`, `PL310` teardown) | `coreDirs` (Production) | [`loader/README.md`](../loader/README.md) · [`loader/AGENTS.md`](../loader/AGENTS.md) |
| `stub/` | Position-independent ARMv7 1:1 MMU-off assembly trampoline (`SCTLR` clear, `TLBIALL`/`BPIALL`, copy, `r0/r1/r2` jump) | `coreDirs` (Production) | [`stub/README.md`](../stub/README.md) |
| `stock-kbuild/` | Stock `3.0.101` `uImage` `__kcrctab` extractor (`extract_symvers.py`), `Module.symvers` generator, 15-module `.ko` CRC verifier, minimal Kbuild shim | `coreDirs` (Production) | [`stock-kbuild/README.md`](../stock-kbuild/README.md) |
| `kernel/` | Pinned Mainline `6.12 LTS` ref (`upstream-ref.lock.json`), `imx6q-toraiz-sp16.dts`, `imx6q-djs1000.dts` and `imx6q-djs1000-peripherals.dts`, shared `imx6q-pioneer-sampler.dtsi`, `imx6q-pioneer-cwx4352.dtsi`, `imx6q-pioneer-audio.dtsi` and `imx6q-pioneer-midi.dtsi`, `configs/sp16.config`, `0001` ak4452 + `0002` `imx2_wdt` patches | `coreDirs` (Production) | [`kernel/README.md`](../kernel/README.md) · [`kernel/AGENTS.md`](../kernel/AGENTS.md) |
| `initramfs/` | Minimal `musl`/BusyBox `/init`, `eth0` (`LAN8720A` `${SP16_IP}`), Dropbear SSH, `fb0` band `4/5` writer, `ramoops` reader | `coreDirs` (Production) | [`initramfs/README.md`](../initramfs/README.md) |
| `bootmenu-app/` | `bootmenu 1.3.0` folder app (`app.ini`, `launch-kernel.sh` preflight, `panel-mute/` helper, `hw-check/` guided hardware check app, `128 MiB` `tmpfs` staging, RO remount, `TX[102]=1` mute) | `coreDirs` (Production) | [`bootmenu-app/README.md`](../bootmenu-app/README.md) |
| `tools/` | Build orchestration, clean-room BYO-UPD staging helpers, `fb0` image/postcode tools, QEMU launch helpers | `coreDirs` (Production) | [`tools/AGENTS.md`](../tools/AGENTS.md) |
| `userspace/` | Libraries and small programs for apps on 6.12, not part of the image: `blit2d` (drawing with the GC320) and `screen-color` | Contributor code | [`userspace/README.md`](../userspace/README.md) |
| `toolchain/` | Pinned Docker/cross-toolchain specs (`armel softfp` for `3.0.101` `kexec_ram.ko`; `armhf`/`musl` for `6.12 LTS` & `initramfs`) | `coreDirs` (Production) | [`toolchain/README.md`](../toolchain/README.md) |
| `fixtures/` | Synthetic non-proprietary test fixtures (synthetic FDT blobs, mock `/proc/kallsyms` & ELF headers, test configs) | `dataDirs` (Fixtures) | Read-only during `tests/` runs |
| `tests/` | Forensic QA suites (`sh tests/run-all.sh`): ABI negative fuzzing, `Module.symvers` tests, `fb0` pixel tests, QEMU boot tests | `testDirs` (QA Only — SoD) | `.agents/rules/tests-forensic-sod.md` |
| `knowledge-vault/` | Tier 3 local project vault (`_index.md`, playbooks, postmortems, hardware bring-up telemetry) | Institutional Memory | [`knowledge-vault/_index.md`](../knowledge-vault/_index.md) |

---

## Wave 7B & Wave 8 Artifacts (`2026-12-17`)

| Path | Role / Scope | Governance Boundary |
| :--- | :--- | :--- |
| `kernel/firmware/README.md` | Provenance of the NXP SDMA RAM-script firmware (`imx/sdma/sdma-imx6q.bin`). Not stored in the repo: `kernel/build.sh` fetches it from linux-firmware.git at a pinned commit, checks its SHA-256 and builds it into the zImage via `CONFIG_EXTRA_FIRMWARE` (optional: ROM scripts if absent) | `coreDirs` (Production) |
| `kernel/firmware/LICENSE.sdma-firmware` | NXP redistribution licence for `sdma-imx6q.bin` (upstream `LICENSES/LICENSE.sdma-firmware`) | `coreDirs` (Production) |
| `kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch` | ASoC patch registering `asahi-kasei,ak4452` compatible + 2-channel `ak4452-aif` DAI in `sound/soc/codecs/ak4458.c` (registered in `kernel/patches/series`) | `coreDirs` (Production) |
| `kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch` | Wave 7B `imx2_wdt_probe()` patch calling `imx2_wdt_ping(wdog)` when `WDOG1` is already running (`41a3187`) | `coreDirs` (Production) |
| `kernel/patches/0003-asoc-ak4458-sp16-stock-codec-setup.patch` | `pioneer,stock-codec-setup` for AK4458/AK4452 (SYNCE=0, DACs always powered, no soft-mute ramp, 16-ch TDM256 DAI, AK4452 24-bit I2S DIF + DAC1-only controls, Digital Filter Setting starts at Short delay Sharp) | `coreDirs` (Production) |
| `kernel/patches/0004-asoc-fsl-ssi-fixed-baudclk.patch` | `pioneer,fixed-baudclk` for `fsl_ssi`: divide the 45.1584 MHz SSI clock with PM only, never re-rate it (stock SSI1 PM=1, SSI2 PM=7) | `coreDirs` (Production) |
| `kernel/patches/0005-asoc-fsl-add-toraiz-sp16-machine-driver.patch` | `imx-sp16` machine driver (`CONFIG_SND_SOC_IMX_SP16`): cards `ak4458audio` and `ak4452audio`, SSI3 as clock consumer of SSI2 | `coreDirs` (Production) |
| `kernel/patches/0058-asoc-imx-sp16-add-djs1000-card.patch` | `imx-sp16` card for the DJS-1000 (`pioneer,djs1000-io-audio`): `ak4452audio` with the master output on PCM 1 | `coreDirs` (Production) |
| `kernel/patches/0162-asoc-ak4452-swap-left-and-right-on-request.patch` | `pioneer,swap-outputs` for the AK4452: left and right trade places inside the DAC, for the DJS-1000 board that crosses them | `coreDirs` (Production) |
| `kernel/patches/0012-usb-gadget-udc-add-epson-s1r72v27.patch` | Epson S1R72V27 USB-B device controller (`CONFIG_USB_S1R72V27=y`), adopted from PR #20 with F40 hardening (bounded IRQ budget, locked err_quiet); `&weim` enabled after the EIM HIL checks | `coreDirs` (Production) |
| `kernel/patches/0050-usb-gadget-u_audio-larger-pcm-buffer.patch` | u_audio PCM buffer 256 KiB / 16 KiB periods (many-channel UAC2 streams) | `coreDirs` (Production) |
| `kernel/patches/0051-usb-gadget-f_uac2-more-than-27-playback-channels.patch` | f_uac2 configfs `p_nchannels`: playback streams of more than 27 channels (`bmChannelConfig` 0) | `coreDirs` (Production) |
| `kernel/patches/0052-usb-gadget-s1r72v27-iso-in-rearm-stats.patch` | S1R72V27 sysfs `iso_stats` (isochronous IN timing) and IN endpoint re-arm | `coreDirs` (Production) |
| `kernel/patches/0016-gpiolib-of-hog-release-after-init.patch` | gpiolib-of: `pioneer,release-after-init` hogs set the level at probe and then free the line for a gpio-cdev consumer | `coreDirs` (Production) |
| `kernel/patches/0013-regulator-anatop-pioneer-force-ldo-bypass.patch` | anatop `pioneer,force-ldo-bypass`: hold the PU LDO in bypass (FET full on) whenever enabled | `coreDirs` (Production) |
| `kernel/patches/0014-pmdomain-imx-gpc-pioneer-always-on.patch` | gpc `pioneer,always-on`: the PU domain is powered once at probe and never gated (GENPD_FLAG_ALWAYS_ON) | `coreDirs` (Production) |
| `kernel/patches/0019-pmdomain-imx-gpc-pioneer-stock-pu-gating.patch` | gpc `pioneer,stock-gating`: wait for the PGC before cutting VDDPU, power-cycle counters in debugfs `pioneer_PU_stats`; anatop `pioneer,brownout-enable-bit`: brownout detector off at probe | `coreDirs` (Production) |
| `kernel/patches/0017-arm-imx-mmdc-keep-power-saving-off-sp16.patch` | mmdc: `pioneer,mmdc-no-power-saving` keeps MAPSR.PSD=1 (DDR automatic power saving off, as stock) | `coreDirs` (Production) |
| `kernel/patches/0015-spi-spidev-allow-cs-word.patch` | spidev: let userspace set `SPI_CS_WORD` so a 128-byte panel frame is one transfer with the chip select framed per word | `coreDirs` (Production) |
| `initramfs/sp16-app-init.sh` | 6.12 app start per boot contract 0.2 (6.4-6.6): mounts, splash, network, `sp16_dev=` services, `app.ini`, exit and restart | `coreDirs` (Production) |
| `initramfs/sp16-tools.c` | `/init`, `sp16-wdog`, `sp16-splash` and the diagnostic tools as one static program with a hard link for each name | `coreDirs` (Production) |
| `initramfs/sp16_wdog/sp16-wdog.c` | The single WDOG1 keeper for `sp16_app=` starts (restart by 1 s time-out, deadline, per-CPU heartbeats) | `coreDirs` (Production) |
| `initramfs/selftest-init612.sh` | Host self-test of the app-start scripts (dash / BusyBox ash) | `coreDirs` (Production) |
| `tools/qemu-init612.sh` | QEMU sabrelite check of the app start and restart path | `coreDirs` (Production) |
| `kernel/configs/sp16-min.config` | Opt-in trimmed config (`SP16_KCONFIG=min`): SP-16 platform, drivers and userspace ABI on `allnoconfig`; `sp16.config` is applied after it | `coreDirs` (Production) |
| `tools/sp16-min-kconfig.py` | `SP16_KCONFIG=min` fragment merge and must-keep check (fails the build when an asked symbol is dropped) | `coreDirs` (Production) |
| `tools/sp16-dt-driver-check.py` | Static DT driver coverage: maps enabled DT nodes to the Kconfig symbols that build their drivers and compares configs | `coreDirs` (Production) |
| `tools/check-board-image.py` | Checks the packaged board images: one shared zImage, each with its own board's tree appended | `coreDirs` (Production) |
| `docs/MIN-CONFIG.md` | What the trimmed config keeps and drops, how to build and check it, results and known issues | Docs |
| `tests/test_config_min.py` | Executable checks of the min merge/check tool, the DT coverage tool, the `SP16_KCONFIG` switch, and (with kernel source) the `allnoconfig` resolve | `testDirs` (QA Only — SoD) |
| `initramfs/rt_audio/sp16-dsf-probe.c` | Prophet-6 `DAC7811` safe bring-up & Triple-SSI CLI (`--encode-code`, `--write-sim`, `--check-relay`, `--check-teardown`), installed at `/usr/bin/sp16-dsf-probe` via `initramfs/build-initramfs.sh` | `coreDirs` (Production) |
| `tests/test_wave8_silicon_audio.py` | Wave 8 & Wave 7B patch/DTS forensic suite (`97/97` total tests across `tests/run-all.sh`) | `testDirs` (QA Only — SoD) |
| `knowledge-vault/01-playbooks/pb-imx6q-mainline-kexec-zero-uart.md` | Wave 7B Zero-UART silicon handoff & `0x18000000` Virtual-UART debugging playbook | Institutional Memory |
| `knowledge-vault/02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md` | Wave 7A/7B real-hardware postmortem (`FEC_OPEN_1` `cpuidle`, `PFUZE100` LDO-bypass, Ring-0 MMIO, `WDOG1`) | Institutional Memory |
