# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added
- **Audio-thread CPU evidence, stock 3.0.101 vs 6.12 (`docs/AUDIO_CPU_EVIDENCE.md`, `docs/evidence/audio-cpu-2026-12-18/`):** the pins behind the "6.12 audio thread costs more" numbers. Covers:
  - app builds (commit, toolchain, flags, sha256);
  - kernel images (commit, config/DTS delta, sha256);
  - the test project (structure and `.prj` hash, not the file);
  - the exact rule behind "busy blocks" (`render > 50 %` of the 1451.25 us period: wall clock from block start to just before the main `snd_pcm_writei`, playing blocks only);
  - the `/proc` utime+stime and per-stage profiler methods;
  - the static Engine bench and syscall costs;
  - repeat counts, boot-to-boot spread and known flaws;
  - raw on-unit output and capture scripts.
- **Stock audio cards on 6.12 (`kernel/patches/0003..0005`, DTS, `CONFIG_SND_SOC_IMX_SP16=y`):** `imx-sp16` machine driver registers `ak4458audio` (SSI1 -> AK4458, DSP_B, CPU 16x16 / codec TDM256 8x32) and `ak4452audio` (SSI2 -> AK4452 #0 + AK5386; SSI3 -> AK4452 #1 + AK5386 as clock consumer of SSI2). Codec registers match the stock kernel (`pioneer,stock-codec-setup`: AK4458 `8D 22 00 FF FF 00 00 02 00 00 8D 0C 00 00 50 FF...`, AK4452 `87 22 00 FF FF 00 00 02 00 00 0D 0C 00`). `anaclk1` = 45.1584 MHz with `pioneer,fixed-baudclk` (SSI1 PM=1, SSI2 PM=7, as stock). AUDMUX port 7 takes SSI3 clocks from port 2 and port 6 leaves the AUD6 clock pads as inputs (stock values). Replaces the `sound-sp16` simple-audio-card, which never probed on 6.12. `build.sh` re-extracts the source tree when the patch set changes.
- **PR #11 physical SP-16 HIL proof promoted to [OBSERVED-HW-LIVE] (181317d, 10/10 CI green):** 6.12.120-sp16 #22 booted RAM-only via kexec_ram.ko (sp16_ip=${SP16_IP}/24 nohz_full=3 rcu_nocbs=3 fec.macaddr=<SCRUBBED_MAC>). Live: 4-core SMP 0-3 (CPU3=13 twd ticks/60 s, Err:0), WDOG1 soak 73.15 s (no reset), Dropbear SSH live 4.47 s, clean imx-drm/CWX4352/pwm-backlight 5/5 (2.07 s), PFUZE100 1.25 V LDO-bypass rails, I2C0 codecs (0x10/0x12/0x13), CAAM/SNVS/USBH1/SerialMIDI0, eMMC read-only (ZERO-FLASH intact). Stage 5B root cause captured: SSI1..3/ECSPI1..3 deferred (Failed to init PCM DMA / can't get the TX DMA channel!) because CONFIG_IMX_SDMA is disabled and sdma-imx6q.bin is not bundled in initramfs; anatop:tempmon defer expected with CPUFREQ disabled.
- **English dev-group roadmap (`docs/DEV-GROUP-ROADMAP.md`):** Shareable handoff for Tristantinus/hdslave/contributors with done-vs-claimed scope, Stage 5B (`imx-sdma` + `sdma-imx6q.bin`) ownership, zero-overlap parallel workstreams, and non-negotiable hardware safety/clean-room guardrails.
- **Dev-group roadmap enriched (Pillar 1 + Pillar 2):** Added shared `sp16-hal` dual-kernel (`3.0.101` + `6.12 LTS`) C11 contract for SP16:LIVE, DriftOS, and Ember16 / sp16-app, plus the complete Tier 1/2/3 Mainline 6.12 driver matrix and phased Stage 5B/5C execution plan.
- **Dev-group roadmap enrichment:** Added universal `sp16-hal` dual-kernel architecture (Backend A Stock `3.0.101` / Backend B Mainline `6.12`, 12-header C11/C++20 contract) and the complete Mainline 6.12 driver matrix (out-of-the-box / wiring / clean-room) with Stage 5B/5C build order.- **Wave 7A/7B Physical SP-16 HIL Milestone & Collaborator Handoff (`docs/HIL-WAVE7-REPORT.md`, `knowledge-vault/01-playbooks/pb-imx6q-mainline-kexec-zero-uart.md`, `knowledge-vault/02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md`):** Documented the first-ever Mainline `6.12.120-sp16` kernel + `/init` boot on physical Pioneer DJ TORAIZ SP-16 hardware (`i.MX6Q rev 1.5`, `L2C-310`, `PFUZE100` LDO-bypass, `8 GB` eMMC, `CAAM`, `LAN8720A-CP` `PHYAD=1`, `CWX4352` LVDS Tux + Bands `4/5`, `SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up`), all 11 real-silicon root causes/fixes across `e8da542..41a3187..e229c32`, and the remaining single-boot HIL verification checklist (SSH + 4-core SMP + Triple-SSI audio).
- **Wave 7B `WDOG1` Probe Reload Patch (`kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch`):** Calls `imx2_wdt_ping(wdog)` inside `imx2_wdt_is_running()` during `imx2_wdt_probe()` plus `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` so pre-armed `WDOG1` reloads its `60 s` live down-counter cleanly.
- **Wave 7B Forensic Regression Suite (`e229c32`):** Extended `tests/test_wave0_gates.py`, `tests/test_wave2_loader.py`, `tests/test_wave3_diagnostics.py`, `tests/test_wave4_mainline.py`, and `tests/test_wave8_silicon_audio.py` to **`97/97` passing tests** (`+8` Wave 7B tests).
- Code-First Architecture Atlas (`docs/atlas/INDEX.md`, `docs/atlas/01..04.md`, and `docs/atlas/newkernel-atlas-index.json`) anchored to commit `e229c32b2ff8714ede894dd43b6c7277682564ad`, documenting the full boot handoff, Linux `6.12.120` DTS/`sp16-hal` silicon map, Zero-UART/RT runtime, QA/CI/Go-Public blockers (`HF-01..HF-04`), Wave 7A/7B HIL telemetry, and updated `docs/FILE-MAP.md` and `knowledge-vault/_index.md` references.
- Wave 8 Triple-SSI ASoC/ak4452: kernel patch `kernel/patches/0001-asoc-ak4458-add-ak4452-compatible.patch` (registered in `kernel/patches/series`, adds `asahi-kasei,ak4452` to `sound/soc/codecs/ak4458.c`), `CONFIG_SND_SOC_AK5386=y` in `kernel/configs/sp16.config`, DTS `ak4452_io@12`, `ak4452_dsf@13`, `ak5386_in`, `ak5386_dsf`, `&audmux` 6 port nodes (SSI1<->AUD4, SSI2<->AUD5, SSI3<->AUD6), `sound_sp16` simple-audio-card with 3 dai-links, `PLL4_AUDIO` via `anaclk1` (22579200 Hz) + `GPIO7_IO12` CLK_CONT.
- Wave 8 DTS GPIOs: `&ecspi1` XREADY1/2 (`GPIO5_IO30/31`), `&ecspi3` `GPIO4_IO25/28`, `&uart2` serial-midi 31250 + `GPIO1_IO05` MIDI_PASS, `&usbh1` over-current-active-low `GPIO4_IO14`.
- Wave 8 Prophet-6 CLI `initramfs/rt_audio/sp16-dsf-probe.c` installed at `/usr/bin/sp16-dsf-probe` via `initramfs/build-initramfs.sh` (`--encode-code`, `--write-sim` with O_NOFOLLOW + fstat + forbidden-path blacklist + 50 ms slew + [4..3276] clamp + 0x1000|code, `--check-relay` ERR-11 pin 133=0, `--check-teardown` RED-09 slave-first order).
- Wave 8 forensic suite `tests/test_wave8_silicon_audio.py` (89 total tests).
- **PR #13 merged (`3e53c7c`, `10/10` CI green): Stage 5B SDMA unblock landed:** `CONFIG_DMADEVICES=y` + `CONFIG_IMX_SDMA=y` with build-time SHA-256 verified fetch of `sdma-imx6q.bin` (v3.6, zero blobs in git, `CONFIG_EXTRA_FIRMWARE`), static `/dev/console` (5:1) in initramfs, shared `ADDA_xRST` (GPIO4_IO30 ball T25 pin 126, active-LOW HIGH=released for IC5400 AK4458VN, IC6600/IC6000 AK4452, IC5203/IC6001 AK5386VT) hogged output-high on `&gpio4`, `# CONFIG_CPU_FREQ is not set` + `CONFIG_IMX_THERMAL=y` for tempmon. USB-A front stick port mapped to `&usbotg` (0x02184000, host, disable-over-current) powered via IC502 TPS2557DRB; rear USB-B mapped to Epson IC4100 S2R72V27 on the 16-bit EIM bus (dedicated clean-room driver, not ConfigFS on i.MX OTG). Stage 5C audio prerequisites reconciled: IC3502 root clock is 45.1584 MHz (1024 fs), SSI3/AUD6 strictly SLAVE to SSI2/AUD5, `sound-sp16` simple-audio-card needs single codec child per dai-link + `sound-name-prefix` + AK4458/AK4452 register parity.
- **CD Auto-Merge & quality hardening (this PR):** `.github/workflows/cd-automerge.yml` squash-merges + deletes branches for co-maintainer PRs once all `10/10` CI checks pass (open as Draft or label `do-not-merge`/`hold`/`wip` to hold); `bootmenu-app/launch-kernel.sh` `is_forbidden_device_path()` anchored path/device globs; test suite now `109/109` executable tests.
- **Wave 9 BOOT-CONTRACT v0.2 initramfs bring-up (`initramfs/init`, `initramfs/stage3_init.c`, `initramfs/wdt_keeper/sp16_wdt_keeper.c`):** Implements BOOT-CONTRACT.md v0.2 Sections 6.4/6.5/6.6/7.1 early userspace: `sp16_wdt_keeper.c` watchdog keeper opening the watchdog device `O_WRONLY | O_CLOEXEC` and feeding `1` at a configurable interval until SIGTERM/SIGINT; `sp16_app`/`sp16_source`/`sp16_folder` dispatch mounting the selected stick/eMMC FAT32 volume; `app.ini` parser (exe/args/data/run_from/env/conf/prefix with BOM/CRLF stripping and length caps); udhcpc-first networking with static IPv4 fallback and carrier wait; `devaccess`/`devaccess.conf` gating of SSH (Dropbear), telnet, and HTTP monitor; `k612.boots` reset to `0` on launch; post-exit default `bootmenu.next` to `menu`, RO remount of the app volume, and `reboot -f`. Verified by 31 new tests in `tests/test_wave9_boot_contract_init.py`.

### Changed
- **Dev-group roadmap v1.3.0 pivot (`docs/DEV-GROUP-ROADMAP.md`):** Replaced the dual-kernel HAL framing in Pillar 1 with a Mainline 6.12-only shared userspace layer (`sp16-hal` targets Mainline 6.12 APIs only - `hw:ak4458audio,0` / `hw:ak4452audio,0/1`, `/dev/spidev0.1`, `/dev/spidev2.0`, `/dev/spidev4.0`, `libgpiod`, `pwm-backlight`, `imx-drm` + `etnaviv`, ALSA RawMIDI, `eth0`; zero legacy Pioneer ioctl emulation) plus the `sp16boot` Zero-Flash multi-app boot chain (stock-kernel apps run from the boot menu as today; 6.12 apps via `kexec_ram.ko` with `sp16_app=<id>`; per-app `app.ini` folders; 3-bad-start fallback to plain Stock) and a 3-item integration contract checklist. Pillar 2 driver matrix and the workstream table kept intact.
- **Wave 7A/7B Silicon Handoff & LDO-Bypass Alignment (`5d18e50..41a3187`):**
  - `loader/kexec_ram.c`: switched page allocation from `alloc_page()`/`__free_page()` (`stock-kbuild` `contig_page_data` mismatch) to `__get_free_pages()`/`free_pages()`, added explicit `VMSPLIT_2G` `sp16_va_to_phys()` (`0x80000000 -> 0x10000000`), added `+4 MiB` (`0x00400000U`) `dtb_dst` BSS padding, added CCGR-guarded Ring-0 MMIO quiesce (`FEC0`, `USBH1`/`USB_OTG`, `SDMA`, `GPC IMR1..4`, `GPT1`, `GICD`/`GICC`, `SRC`/`SCU`, `CCM_CLPCR=0x79`, `PL310` `INTR_CLEAR`), and removed C `g_proc_fin_fn()` in favor of stackless `stub/kexec_trampoline.S` (`DCCISW`, `ACTLR` clear, `SCU_CTRL=0`, Band 1 Cyan).
  - `bootmenu-app/launch-kernel.sh` & `tools/stage-usb.ps1`: added `-BootmenuAppDir`/`-CleanTarget`, `trap '' TERM HUP`, non-blocking `/dev/subucom_spi0.1` `-c` guard, `bootmenu` `flush.stop`/`runner.done`, `eth0 down`, `fec.macaddr=` forwarding, `atags_addr=0`, and `nohz_full=3 rcu_nocbs=3` preservation.
  - `kernel/dts/imx6q-toraiz-sp16.dts`, `kernel/configs/sp16.config`, & `kernel/build.sh`: locked `PFUZE100` `sw1ab`/`sw1c`/`reg_pu` to `1.25 V` LDO-bypass, deleted `&gpc/pgc/power-domain@1` (`pd_pu`) and disabled `&gpu_*`/`&vpu` until Stage 5A, capped `&cpu0 <= 996 MHz` without `pu-supply`, routed `LDB_DI0_SEL -> PLL5_VIDEO_DIV` for `TO1.5` `CWX4352`, moved `ethphy1` reset (`GPIO2_IO14`) to `PHY_POLL`, fixed `kernel/build.sh` patch-loop stamp caching, and added `SP16_NET_CARRIER` + `6 s` carrier wait in `initramfs/init`.
  - `tests/qemu-smoke.sh`: switched QEMU `sabrelite` smoke args to `drm_kms_helper.fbdev_emulation=0` (`2.09 s` 4-core SMP boot).
- Upgraded studio governance to `agentic-orchestrator v0.5.2` across `craftsman.config.json`, `AGENTS.md`, `.agents/rules/`, and normalized doc frontmatter statuses (`docs/FILE-MAP.md`, `knowledge-vault/_index.md`).
- Aligned internal 8 GB eMMC (`&usdhc3`, `mmc0` alias) to `status = okay` for internal user sample/project storage with ineffective `read-only;` removed, while `&gpmi` stays disabled and `!CONFIG_MTD` (ZERO-FLASH firmware protection) (`HF-02`).
- Upgraded CI to Studio-Grade: concurrency, fast-fail `needs: [lint, cleanroom]`, cached 3.0.101 headers, relocatable 6.12 ccache, gcc+clang ASan/UBSan sanitizers matrix, artifact-verify running `tests/run-all.sh` on live `out/*`, 2-boot `qemu-smoke`, plus `ci-images.yml` GHCR native docker build and `nightly-hardening.yml` (`HF-04`).

### Fixed
- **Wave 7A/7B Real-Silicon Bugs (`e8da542..41a3187`):** Resolved all 11 on-device hardware blockers discovered during physical SP-16 HIL bring-up, notably `FEC_OPEN_1: clk_enable` hard freeze (`# CONFIG_CPU_IDLE is not set` + `CCM_CLPCR=0x79` + `ethphy1` reset), `PFUZE100` LDO-bypass `pd_pu`/`cpufreq` brownout (`# CONFIG_ARM_IMX6Q_CPUFREQ is not set` + `/delete-node/ power-domain@1`), stale U-Boot ATAG clobbering (`# CONFIG_ARM_ATAG_DTB_COMPAT is not set`), `stock-kbuild` `PLAT_PHYS_OFFSET=0x60000000` & `contig_page_data` mismatch, `WDOG1` 30 s reload race, and blocking `/dev/subucom_spi0.1` writes.
- `HF-01`: FDT v17 validation + `sp16_fdt_patch_chosen()` (`/chosen` bootargs + initrd), `setup_mm_for_reboot(0)` -> final L1/PL310/cpu_v7_proc_fin + GIC mask + ARMv7 `DCCISW` in `stub/kexec_trampoline.S` (328 B, 0 relocs), `ramoops` tail `0x4FFFF000`, and fail-closed `launch-kernel.sh` (SHA256SUMS.txt, bootmenu stop, FDs >=3, TX[102]=1 Trap C, multi-token cmdline, 128m tmpfs, watchdog abort) (`PA-01`, `PA-02`, `PA-11`, `PB-02`, `PB-03`, `PB-10`, `NEW-3a`).
- `HF-02`: Backlight renamed `pwm_backlight: pwm-backlight` (`INV-MS-BL`) + `panel_cwx4352` (`panel-lvds`, `jeida-18`) + `CONFIG_DRM_PANEL_LVDS=y`; `&reg_vdd3p0` bound to `vgen6_reg`; honest vanilla 6.12.120 RT baseline (`PREEMPT` + `IRQ_FORCED_THREADING` + `nohz_full=3 rcu_nocbs=3`, `preemptRt=false`) (`PA-03`, `PA-04`, `PA-05`, `PA-09`, `NEW-1`, `NEW-2`).
- `HF-03`: `gpiodrv`/`watchdog`/`backlight*` blacklists + `O_NOFOLLOW` + `fstat()` in `sp16-fb-postcode` and `sp16-ramoops-probe`; CWE-190 `uint64_t` wraparound fix + control-char escaping; fail-closed `/proc/mounts` + `ubi0:` match + `/dev/pts` devpts + strict IPv4 `NET_CIDR` + bounded `eth0`/carrier wait + Dropbear `-s -g -j -k`; HAL-04 Core 1 (`0x2`) ssi/sdma IRQ affinity keeping Core 3 0-IRQ DSP (`PA-06`, `PA-07`, `PA-08`, `PA-13`, `P1-03`, `P1-06`, `NEW-3b`).
- `HF-04`: Studio-Grade CI, `stage-usb.ps1` excludes SHA256SUMS.txt + `-Force` + dest reparse + hash parity, armhf Dockerfile, structured YAML tests replacing `PB-05` static string test (`PB-01`, `PB-04`, `PB-05`, `PB-06`, `PB-07`, `PB-09`, `PB-11`, `PB-12`).

## [1.0.0] - 2026-12-06

### Added
- Wave 6 Strategy A v1.0.0 release certification and deterministic USB bundle pipeline in [.github/workflows/release.yml](.github/workflows/release.yml) building `out/hello_probe.ko`, `out/kexec_ram.ko`, `out/zImage-sp16-dtb` (`<= 16 MiB`), and `out/imx6q-toraiz-sp16.dtb`, staging `apps/live-kernel/` (`app.ini`, `launch-kernel.sh`, `locks/`, inner `SHA256SUMS.txt`), generating SPDX 2.3 SBOM, and attesting build provenance.
- Forensic QA, Chaos, Mutation & Red Team certification (`65/65` host/WSL tests PASS, `12/12` `M-01..M-12` / `31/31` sub-mutants KILLED, `10/10` Red Team `RT-01..10` + `23/23` `sp16_safety_preflight` PASS, `3/3` live QEMU `6.12.120` boots, `120` C99 ASan/UBSan + `400` CLI/sh chaos runs with `0` errors) documented in [docs/02-qa/WAVE6-CERTIFICATION-REPORT.md](docs/02-qa/WAVE6-CERTIFICATION-REPORT.md) and `knowledge-vault/`.
- Flagship user & contributor documentation suite: [README.md](README.md) (hardware/kernel summary, Mermaid boot flow, in-the-box vs. BYO matrix, 3-step quick start, Zero-UART `fb0` postcode cheat sheet) plus `USAGE.md`, `CONTRIBUTING.md`, and `SECURITY.md`.
- USB staging security hardening (`RT-04`, `RT-05`, `RT-08`) in [tools/stage-usb.ps1](tools/stage-usb.ps1): NUL/UNC/`..` path-traversal rejection, recursive `ReparsePoint`/symlink/junction blocking, canonical root prefix validation, `Set-StrictMode -Version Latest` single-file array safety, `FAT32` + `Get-Partition`/`Get-Disk` `BusType=USB` enforcement, and `sp16_safety_preflight` `PASS` compliance.
- Supply-chain SHA pinning (`RT-10`): pinned `FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e` in [toolchain/stock-3.0.101/Dockerfile](toolchain/stock-3.0.101/Dockerfile) and [toolchain/mainline-6.12/Dockerfile](toolchain/mainline-6.12/Dockerfile), and pinned all GitHub Actions `uses:` references across [.github/workflows/ci.yml](.github/workflows/ci.yml), [.github/workflows/hil.yml](.github/workflows/hil.yml), and [.github/workflows/release.yml](.github/workflows/release.yml) to immutable 40-character commit SHAs.
- Wave 0–6 complete Strategy A certification across `stock-kbuild/`, `loader/`, `stub/`, `bootmenu-app/`, `kernel/`, `initramfs/`, `tools/`, `docs/`, and `tests/`.

### Changed
- Added `gcc-arm-linux-gnueabi`, `binutils-arm-linux-gnueabi`, and `device-tree-compiler` installation to the `tests` job in [.github/workflows/ci.yml](.github/workflows/ci.yml) so ARMv7 stub disassembly and DTB tests execute natively in CI.
- Polished [README.md](README.md) for `v1.0.0` release readiness and bumped [VERSION](VERSION) to `1.0.0`.

## [0.5.0] - 2026-12-05

### Added
- Wave 5 Stage 4 & 5 hardware peripherals, ASoC audio routing, and PREEMPT_RT support in [kernel/dts/imx6q-toraiz-sp16.dts](kernel/dts/imx6q-toraiz-sp16.dts) and [kernel/configs/sp16.config](kernel/configs/sp16.config): `usdhc3` (`ro`), `usbh1`, `i2c1` (`ak4458`), `audmux`/`ssi1..3`, `ecspi1 @1` ONLY (`@0` omitted for `ZERO-FLASH` safety), `ecspi3`, `ecspi5`, `uart2`, and RT/ASoC/MMC/USB/SPI/I2C kconfig options.
- Wave 5 real-time audio tuning & guard CLI (`initramfs/rt_audio/`: [initramfs/rt_audio/sp16-rt-tune.c](initramfs/rt_audio/sp16-rt-tune.c), [initramfs/rt_audio/sp16_rt_guard.c](initramfs/rt_audio/sp16_rt_guard.c), [initramfs/rt_audio/sp16_rt_guard.h](initramfs/rt_audio/sp16_rt_guard.h), [initramfs/rt_audio/Makefile](initramfs/rt_audio/Makefile)) integrated into [initramfs/build-initramfs.sh](initramfs/build-initramfs.sh).
- Stage 4 & 5 Peripherals & RT bring-up runbook ([docs/01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md](docs/01-bringup/STAGE4-5-PERIPHERALS-RT-RUNBOOK.md)).
- Wave 5 forensic peripheral/DTS/RT verification suite (`tests/test_wave5_peripherals.py`).

### Changed
- Updated [.github/workflows/ci.yml](.github/workflows/ci.yml) `tests` job step `Build Stage 2-5 diagnostic and RT host tools` to build and verify `initramfs/rt_audio/` (`work/build-diag/sp16-rt-tune`) with clean `initramfs/` source tree enforcement.
- Bumped project version in [VERSION](VERSION) to `0.5.0`.

## [0.4.0] - 2026-12-05

### Added
- Wave 4 Stage 3 Mainline Linux `6.12.120` LTS (`PREEMPT_RT` + `etnaviv`) build system ([kernel/upstream-ref.lock.json](kernel/upstream-ref.lock.json), [kernel/configs/sp16.config](kernel/configs/sp16.config), [kernel/dts/imx6q-toraiz-sp16.dts](kernel/dts/imx6q-toraiz-sp16.dts), [kernel/build.sh](kernel/build.sh)) producing appended-DTB `out/zImage-sp16-dtb` and `out/imx6q-toraiz-sp16.dtb`.
- Minimal `armhf` Stage 3 initramfs runtime ([initramfs/stage3_init.c](initramfs/stage3_init.c), [initramfs/init](initramfs/init), [initramfs/build-initramfs.sh](initramfs/build-initramfs.sh)) mounting `/proc`/`/sys`/`/dev`, bringing up `eth0` (`LAN8720A-CP`), collecting `ramoops` retention logs, and painting Stage 3 `fb0` visual postcodes.
- Stage 3 Mainline `6.12 LTS` bring-up runbook ([docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md](docs/01-bringup/STAGE3-MAINLINE-6-12-RUNBOOK.md)).
- Wave 4 QEMU ARM boot smoke harness (`tests/qemu-smoke.sh`) and mainline kernel/DTS/initramfs verification suite (`tests/test_wave4_mainline.py`).

### Changed
- Activated native `ubuntu-24.04` `kernel-6-12` and `qemu-smoke` CI jobs in [.github/workflows/ci.yml](.github/workflows/ci.yml) with `arm-linux-gnueabihf` + `ccache` + kernel tarball caching, `<= 16 MiB` `zImage-sp16-dtb` gate, `stage3-mainline-6-12-zimage-dtb` artifact handoff, and `qemu-system-arm` boot verification.
- Bumped project version in [VERSION](VERSION) to `0.4.0`.

## [0.3.0] - 2026-12-05

### Added
- Wave 3 Stage 2 Zero-UART framebuffer postcode writer (`initramfs/fb_postcode/`: [initramfs/fb_postcode/fb_postcode.c](initramfs/fb_postcode/fb_postcode.c), [initramfs/fb_postcode/fb_postcode.h](initramfs/fb_postcode/fb_postcode.h), [initramfs/fb_postcode/sp16-fb-postcode.c](initramfs/fb_postcode/sp16-fb-postcode.c), [initramfs/fb_postcode/Makefile](initramfs/fb_postcode/Makefile)) driving deterministic `800x480` RGB565 diagnostic bands.
- Wave 3 Stage 2 Zero-UART `ramoops` / `pstore` retention probe (`initramfs/ramoops/`: [initramfs/ramoops/sp16_ramoops.c](initramfs/ramoops/sp16_ramoops.c), [initramfs/ramoops/sp16_ramoops.h](initramfs/ramoops/sp16_ramoops.h), [initramfs/ramoops/sp16-ramoops-probe.c](initramfs/ramoops/sp16-ramoops-probe.c), [initramfs/ramoops/Makefile](initramfs/ramoops/Makefile)) inspecting and validating the upper DDR3 retention window (`0x4FF00000..0x4FFFFFFF`).
- Stage 2 bring-up runbook ([docs/01-bringup/STAGE2-ZERO-UART-RUNBOOK.md](docs/01-bringup/STAGE2-ZERO-UART-RUNBOOK.md)) covering Band 0-5 visual postcodes, `WDOG1` recovery timing, and `ramoops` post-reboot retrieval.

### Changed
- Extended `loader/kexec_ram.ko` ([loader/kexec_ram.c](loader/kexec_ram.c)) with Band 0 Amber `fb0` postcode signaling, `sp16_fb_paddr` resolution, i.MX6 `WDOG1` MMIO dead-man timer arming (`wdt_timeout_sec`), and `ramoops` retention marker emission (`ramoops_probe`).
- Extended [bootmenu-app/launch-kernel.sh](bootmenu-app/launch-kernel.sh) to validate and forward `SP16_WDT_TIMEOUT_SEC` and `SP16_RAMOOPS_PROBE` parameters into `kexec_ram.ko` preflight and staging.
- Updated [.github/workflows/ci.yml](.github/workflows/ci.yml) `tests` job to build and verify `initramfs/fb_postcode/` and `initramfs/ramoops/` (`-std=c99 -Wall -Wextra -Werror` into `work/build-diag/` with clean source tree check) and updated `loader` job to verify `wdt_timeout_sec` and `ramoops_probe` module parameters via `modinfo`.
- Bumped project version in [VERSION](VERSION) to `0.3.0`.

## [0.2.0] - 2026-12-05

### Added
- Wave 2 ARMv7 1:1 identity-mapped MMU-off trampoline ([stub/kexec_trampoline.S](stub/kexec_trampoline.S), [stub/kexec_trampoline_abi.h](stub/kexec_trampoline_abi.h), [stub/Makefile](stub/Makefile)) clearing `SCTLR.M|C|I`, invalidating caches/TLB/branch predictor, relocating staged kernel chunks, and branching to `load_addr` under the ARM Linux entry ABI (`r0`/`r1`/`r2`).
- Volatile RAM kexec kernel module (`loader/kexec_ram.ko` from [loader/kexec_ram.c](loader/kexec_ram.c) and [loader/Kbuild](loader/Kbuild)) with `L1` module parameters, `L2` `/proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status}` staging ABI, `cpu_down(1..3)` + `PL310` `outer_flush_all()`/`outer_disable()` teardown, and [loader/build-loader.sh](loader/build-loader.sh) Kbuild driver against [stock-kbuild/Module.symvers](stock-kbuild/Module.symvers).
- Host-compilable kexec payload/bounds/ABI validator ([loader/kexec_validate.c](loader/kexec_validate.c), [loader/kexec_validate.h](loader/kexec_validate.h)) enforcing ARM `zImage` (`0x016F2818`) and FDT (`0xD00DFEED`) magics, DDR3 load bounds (`0x10008000..0x4BEFFFFF`), and `ramoops` (`0x4FF00000..0x4FFFFFFF`) protection.
- `bootmenu 1.3.0` RAM-only launcher ([bootmenu-app/launch-kernel.sh](bootmenu-app/launch-kernel.sh)) implementing unit/kernel preflight guards, `tmpfs` staging, read-only storage remount, `TX[102]=1` hard mute, and deterministic exit codes (`0..4`).
- Active `loader` CI job in [.github/workflows/ci.yml](.github/workflows/ci.yml) on `ubuntu-24.04` building `out/kexec_ram.ko`, verifying `stub/` (`<= 4096` bytes via `make -C stub`), running `modinfo` and `extract_symvers.py --check-abi`, and uploading `stage1-kexec-ram-ko`.
- Wave 2 forensic loader test suite ([tests/test_wave2_loader.py](tests/test_wave2_loader.py)) covering C validator boundary fuzzing, `bootmenu-app/launch-kernel.sh` preflight contracts, and `kexec_ram.ko` ABI invariants.

### Changed
- Bumped project version in [VERSION](VERSION) to `0.2.0`.

## [0.1.0] - 2026-12-05

### Added
- Wave 1 `stock-kbuild` symbol extractor (`stock-kbuild/extract_symvers.py`) generating `stock-kbuild/Module.symvers` with `15/15` stock `.ko` CRC parity and `vermagic` ABI validation (`--check-abi`).
- Minimal out-of-tree Kbuild `3.0.101` preparation and Stage 0 probe builder (`stock-kbuild/build-symvers.sh`) compiling `out/hello_probe.ko` under `arm-linux-gnueabi` (`softfp`).
- Active `stock-kbuild` CI job in [.github/workflows/ci.yml](.github/workflows/ci.yml) on `ubuntu-24.04` with direct `arm-linux-gnueabi` + Kbuild tooling, `work/cache` tarball caching, `modinfo` + `--check-abi` gates, and `stage0-hello-probe-ko` artifact upload; extended `lint` Python compilation and shell checks for `stock-kbuild/`.
- Git tracking exception `!stock-kbuild/Module.symvers` in [.gitignore](.gitignore) while keeping `work/` and `out/` `.symvers` artifacts ignored.

### Changed
- Upgraded Studio governance in [craftsman.config.json](craftsman.config.json) to `v0.4.1` (`testCommands`, `auditLedgerMaxBytes: 5242880`, and `orchestration.quotaProfile: "balanced"`).
- Bumped project version in [VERSION](VERSION) to `0.1.0`.

## [0.0.1] - 2026-12-05

### Added
- Wave 0 repository foundation under `GPL-2.0-only` ([LICENSE](LICENSE), [VERSION](VERSION), `.gitignore`, `.gitattributes`, `.editorconfig`).
- GitHub governance and CI/CD workflows: `CODEOWNERS`, PR clean-room/safety checklist, bug & Zero-UART bringup issue templates, active Wave 0 `ci.yml` (`lint`, `cleanroom`, `tests`) with Wave 1–4 staged build/QEMU gates, `release.yml` with SPDX 2.3 SBOM and provenance attestation, and `hil.yml` for staged hardware bringup.
- Reproducible toolchain containers for stock `3.0.101` (`toolchain/stock-3.0.101/Dockerfile`) and mainline `6.12.y` (`toolchain/mainline-6.12/Dockerfile`).
- Pinned upstream reference locks for stock kbuild ([stock-kbuild/upstream-ref.lock.json](stock-kbuild/upstream-ref.lock.json)) and mainline `6.12.y` ([kernel/upstream-ref.lock.json](kernel/upstream-ref.lock.json)).
- `bootmenu` folder-app descriptor ([bootmenu-app/app.ini](bootmenu-app/app.ini)) for RAM-only execution (`run_from=stick`, `data=none`, `gui=none`).
- Host gate & staging tools: [tools/check-cleanroom.py](tools/check-cleanroom.py), [tools/changelog.py](tools/changelog.py), [tools/check-markdown-links.py](tools/check-markdown-links.py), and [tools/stage-usb.ps1](tools/stage-usb.ps1).
