# Contributing to `newkernel`

Thank you for helping develop `newkernel` (**Strategy A: Zero-Flash Volatile Mainline Linux `6.12 LTS` for Pioneer DJ TORAIZ SP-16**, `GPL-2.0-only`). This guide is the permanent reference for all contributors, co-maintainers, and ecosystem integrators. Every contribution MUST uphold the hardware survival, clean-room, Separation of Duties (`SoD`), and forensic QA invariants defined in [`AGENTS.md`](AGENTS.md), [`craftsman.config.json`](craftsman.config.json), and [`docs/00-inception/THREAT-MODEL.md`](docs/00-inception/THREAT-MODEL.md).

---

## 1. Ecosystem Scope & Target Architecture

`newkernel` provides the shared **Mainline Linux `6.12 LTS` (`PREEMPT` + IRQ threading / `PREEMPT_RT` target + `etnaviv`/Mesa)** RAM-only `kexec` kernel and early userspace shared across the three SP-16 community applications:

- **SP16:LIVE** (`labestiaroot/livesp16`) — standalone multi-rack live performance OS, DSP, and CLAP host (`C++20`, `0% JUCE`).
- **DriftOS** (`hdslave/DriftOS`) — modular open-source sampler and groovebox (`C++`, `src/hal/` + `src/platform/`).
- **Ember16 / sp16-app** (`Tristantinus/sp16-app`) — lean pure-C SP-16 application.

**Kernel & Boot Scope:**
- Mainline `6.12` userspace (`sp16-hal` and `6.12`-targeted apps) targets **Mainline Linux `6.12 LTS` only** (zero legacy Pioneer ioctl emulation).
- Stock-kernel applications continue to boot directly under stock `3.0.101` via `sp16boot` / `bootmenu`; `6.12` applications launch via volatile `kexec_ram.ko` with `sp16_app=<id>`.

See [`docs/DEV-GROUP-ROADMAP.md`](docs/DEV-GROUP-ROADMAP.md) for active workstreams, parallel tracks, and the `sp16boot` integration contract.

---

## 2. Git & Branching Workflow

1. **Never push directly to `main`:** All changes land through Pull Requests so the full CI pipeline and clean-room gates validate every commit.
2. **Branch Naming:** Use descriptive prefixes:
   - `feat/<topic>` — new kernel, loader, initramfs, or tooling features
   - `fix/<topic>` — bug fixes, silicon quirks, or safety hardening
   - `docs/<topic>` — documentation, runbooks, and architecture atlas updates
   - `<handle>/<topic>` — scoped collaborator feature/experiment branches
3. **Sync Before Pushing:** Rebase onto or merge `origin/main` before pushing updates (`git fetch origin && git rebase origin/main` or `git merge origin/main`) so PRs stay fast-forwardable and free of stale CI results.
4. **Automatic Branch Cleanup:** Repository `delete_branch_on_merge` is enabled; feature branches on the upstream repository are deleted automatically after squash-merge.

---

## 3. Pull Requests, Drafts & GitHub Native Auto-Merge

`labestiaroot/newkernel` is a public repository using **GitHub Native Auto-Merge** (`allow_auto_merge: true`, `allow_update_branch: true`, `delete_branch_on_merge: true`), governed by the active **`main-protection`** Repository Ruleset (blocks direct pushes, force-pushes, and deletion of `main`, and requires a Pull Request plus the mandatory **`CI Gate`** status check):

- **Core Devteam Workflow (`write` / `admin` Only):** Only the core devteam (`labestiaroot`, `hdslave`, `Tristantinus`, `jpanneton`) holds `write`/`admin` permissions. Core maintainers open PRs from branches in the main repository and click **Enable auto-merge** (or run `gh pr merge --auto --squash`) so GitHub automatically squash-merges and deletes the branch once **`CI Gate`** passes.
- **Draft PRs & Immediate Merge:** Open work-in-progress PRs as **Draft PRs** to hold them. Transitioning a Draft PR to **Ready for review** while **`CI Gate`** is already green triggers an immediate native merge without re-running CI, and the native merge automatically dispatches `on: push` on `main`, keeping `ccache` warm.
- **External / Fork Contribution Policy:** External contributors cannot push to the main repository and cannot enable auto-merge. Workflows on fork PRs require manual maintainer approval (*Require approval for all outside collaborators*) before CI runs, and external submissions are reviewed privately by the core devteam before any CI execution or manual merge.
- **PR Checklist:** Complete all items in [`.github/PULL_REQUEST_TEMPLATE.md`](.github/PULL_REQUEST_TEMPLATE.md), ensure `git status` leaves zero untracked build artifacts (`work/`/`out/`), and link relevant runbooks or HIL reports.

---

## 4. 10-Job CI/CD Pipeline & Test Maintenance

Every push to `main` and every PR runs the **10-job CI pipeline** in [`.github/workflows/ci.yml`](.github/workflows/ci.yml):

| Job(s) | Count | Scope |
| :--- | :---: | :--- |
| `lint` | `1` | `VERSION` vs `CHANGELOG.md` (`1.1.0`), `py_compile`, JSON locks, `sh -n` + `shellcheck`, relative Markdown links |
| `cleanroom` | `1` | `INV-FW-03` clean-room scanner (`tools/check-cleanroom.py`) |
| `tests` | `1` | Host C99 diagnostic builds (`work/build-diag`) + `sh tests/run-all.sh` |
| `sanitizers` (`gcc`, `clang`) | `2` | ASan + UBSan C99 compilation and smoke runs (`kexec_validate.o`, `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, `stage3_init`) |
| `stock-kbuild` | `1` | Stock `3.0.101` Kbuild headers + Stage 0 `hello_probe.ko` + `extract_symvers.py --check-abi` |
| `loader` | `1` | `kexec_ram.ko` + `<= 4096 B` ARMv7 `stub/` + `modinfo` + symbol CRC parity |
| `kernel-6-12` | `1` | Mainline `6.12.120` `zImage-sp16-dtb` (`<= 16 MiB`) + `imx6q-toraiz-sp16.dtb` + embedded `initramfs` |
| `artifact-verify` | `1` | Downloads staged `out/` artifacts, runs `sh tests/run-all.sh` live artifact checks + `INV-FW-03` scan |
| `qemu-smoke` | `1` | `2` consecutive ARMv7 `sabrelite` QEMU boots (`tests/qemu-smoke.sh`) |

### Test Maintenance Rule
- **Keep `tests/` in sync** whenever behavior, DTS nodes, kernel configs, boot contracts, or CLI flags change — **OR explicitly flag in the PR description** that a companion QA PR will follow.
- **No shallow string-only checks (`forbidStaticStringTests: true`):** Tests in `tests/` must compile and/or execute real C, POSIX shell, PowerShell, or Python behavior against synthetic sandboxes or compiled artifacts (never `fs.readFileSync`/`grep` matching production source text).

### Mandatory Local Pre-Push Checks

Run these checks from `${WORKSPACE_ROOT}/projects/newkernel` (inside WSL2/Linux ext4 for native builds; `ulimit -c 0` before ASan/QEMU runs):

```sh
# 1. Clean-room, Markdown links, and Keep a Changelog 1.1.0 parity
python3 tools/check-cleanroom.py --root .
python3 tools/check-markdown-links.py --root .
python3 tools/changelog.py --check 1.0.0

# 2. Full repository test suite (executable sandbox & contract tests)
sh tests/run-all.sh

# 3. Optional QEMU ARMv7 sabrelite smoke check (when out/zImage-sp16-dtb is built)
sh tests/qemu-smoke.sh
```

- **WSL2 / Native Linux Builds:** Execute native C/kernel builds on Linux ext4 (e.g., `WORK_DIR=/tmp/sp16-nk-work` or `$HOME/builds/...`), never leaving build trees inside `initramfs/` or Windows-mounted paths.

---

## 5. Non-Negotiable Safety, Clean-Room & SoD Summary

1. **Zero-Flash Storage Immunity (`ZERO-FLASH` / `INV-NK-01`):**
   - Never write, erase, format, or auto-mount `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. All payloads boot from volatile DDR3 (`tmpfs` / `kexec_ram.ko`) and removable FAT32 USB media.
2. **Hardware Survival Traps (`sp16_safety_preflight`):**
   - **`H-05` (`/dev/gpiodrv`):** Open `O_WRONLY | O_CLOEXEC` only; never `read()` pins `{5, 93, 126, 133, 134, 159}` (pin `93` cuts `12 V` power).
   - **`ERR-11` (`GPIO5_IO05`):** Keep pin `133 = 0` at runtime (`1` triggers Factory Audio Test Mode).
   - **`ADDA_xRST` (`GPIO4_IO30`):** Hold pin `126` released (`output-high` hog on `&gpio4`) so `AK4458` runtime suspend never resets both `AK4452`s.
   - **`RED-09` (Triple-SSI ALSA):** Never `snd_pcm_link()`; tear down slave-first (`pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`); open cards by ID (`hw:ak4458audio,0`, `hw:ak4452audio,0`/`1`).
   - **`CDC-SPI-32` & Panel Clamp:** Never send `0x40017006UL` to `/dev/cdc_spi2.0` (`2,000 ms` stall); clamp panel RGB bytes to `0..74` (`0x4A`) and dimmer to `1..4`.
   - **`INV-MS-WDG` & `INV-MS-BL`:** Never open `/dev/watchdog` in normal userland/diagnostics (`60 s` unstoppable reset); never touch `/sys/class/backlight/backlight*` on stock `3.0.101`; stop `EP085_Main_R` via `SIGTERM` only.
3. **Clean-Room Hygiene (`INV-FW-03`):**
   - **Zero** proprietary firmware blobs committed to git (e.g., `sdma-imx6q.bin` is fetched at build time with SHA-256 verification), **zero** `dm-crypt` key filenames/bytes, **zero** RFC 1918 private IPs (use `${SP16_IP}`), **zero** real MACs (`XX:XX:XX:XX:XX:XX`), **zero** OCOTP serials, **zero** local host paths (use `${WORKSPACE_ROOT}`), and **zero** unfinished placeholder markers.
4. **Separation of Duties (`SoD`, `INV-NK-10`):**
   - Production code resides in `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, and `toolchain/`; tests reside in `tests/`.
5. **Changelog (`Keep a Changelog 1.1.0`):**
   - Document notable changes in [`CHANGELOG.md`](CHANGELOG.md) under `## [Unreleased]` (`### Added`, `### Changed`, `### Fixed`) and verify with `python3 tools/changelog.py --check 1.0.0`.

---

## 6. Key Project Documents

- [`SECURITY.md`](SECURITY.md) — Hardware survival invariants, CI/CD & supply-chain security model, vulnerability reporting
- [`USAGE.md`](USAGE.md) — End-to-end build (`SP16_SDMA_FW`), USB layout, Mainline `6.12` audio/USB notes, and staged bring-up
- [`docs/DEV-GROUP-ROADMAP.md`](docs/DEV-GROUP-ROADMAP.md) — Shared `sp16-hal` (`6.12`-only), `sp16boot` contracts, driver matrix, and parallel tracks
- [`docs/HIL-WAVE7-REPORT.md`](docs/HIL-WAVE7-REPORT.md) — Physical SP-16 HIL boot telemetry, silicon root causes, and collaborator handoff
- [`docs/atlas/INDEX.md`](docs/atlas/INDEX.md) — Code-First Architecture Atlas (`01..04.md` + index)
- [`docs/FILE-MAP.md`](docs/FILE-MAP.md) — Repository topology and directory ownership boundaries
