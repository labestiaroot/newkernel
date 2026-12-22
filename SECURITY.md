# Security & Hardware Survival Policy (`newkernel`)

`projects/newkernel` executes at Ring 0 (`root` shell and kernel module `kexec_ram.ko`) on physical Pioneer DJ TORAIZ SP-16 hardware (`MCIMX6Q5EYM10AD`). Security in this repository encompasses **software integrity, supply-chain and CI/CD provenance, clean-room IP hygiene (`INV-FW-03`), and physical hardware/storage survival**.

> **Threat Model & Certification References:** [`docs/00-inception/THREAT-MODEL.md`](docs/00-inception/THREAT-MODEL.md) · [`docs/00-inception/LOADER-ABI-CONTRACT.md`](docs/00-inception/LOADER-ABI-CONTRACT.md) · [`docs/02-qa/WAVE6-CERTIFICATION-REPORT.md`](docs/02-qa/WAVE6-CERTIFICATION-REPORT.md)

---

## 1. Supported Versions

| Release Series | Support Status | Notes |
| :---: | :---: | :--- |
| **`1.0.x`** (`1.0.0`) | **Supported** | Certified Wave 0–6 release (`65/65` baseline, expanded to `109/109`+ executable host/QEMU/contract tests on `main`, `12/12` mutants killed, `10/10` Red Team `RT-01..10` PASS, `10/10` CI green). |
| `< 1.0.0` (`0.0.1`–`0.5.0`) | Unsupported | Pre-release wave milestones; upgrade to `1.0.0` or newer. |

---

## 2. Hardware & Storage Security Invariants

1. **Zero-Flash Storage Immunity (`INV-NK-01` / `ZERO-FLASH`):**
   - Production scripts, C tools, `kexec_ram.ko`, and Mainline `6.12.120` DTS (`&gpmi { status = "disabled"; }`, `!CONFIG_MTD`) **never** write, erase, format, or auto-mount `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. Internal eMMC (`&usdhc3`, `mmc0`) remains unmounted by bring-up `initramfs` unless explicitly dispatched by `sp16boot` app manifests.
   - [`bootmenu-app/launch-kernel.sh`](bootmenu-app/launch-kernel.sh) validates device paths against anchored globs (`is_forbidden_device_path()`) and terminates `EP085_Main_R` strictly with `SIGTERM` (never `SIGSEGV`/`SIGABRT`, preventing `DebugSub::launchGdbserver` from formatting `/dev/mtd12`).
   - [`initramfs/init`](initramfs/init) and `initramfs/stage3_init.c` inspect `/proc/mounts` at PID 1 boot (`SP16_ZERO_FLASH_OK`) and fail closed if any `/dev/mtd*`, `/dev/ubi*`, or `/dev/mmcblk0*` device is mounted `rw`.
2. **Fail-Closed Unit Guard & FAT32 `remount,ro` (`INV-NK-05`, `INV-NK-06`):**
   - `launch-kernel.sh` enforces `BOOTMENU_UNIT == "sp16"` via literal POSIX `case` matching and exits `EXIT_UNIT_GUARD (1)` before touching daemons, mounts, or kernel modules if unset, empty, or malformed.
   - Before `insmod kexec_ram.ko`, `launch-kernel.sh` validates payload SHA-256 digests (`openssl dgst -sha256`), redirects `$LOG_RUN` / stdio to `/dev/console`, stops daemons, runs `sync`, executes `mount -o remount,ro` (plus `umount` fallback) on `/mnt/emmc` and `/media/usb1/sda1`, and aborts (`EXIT_RO_REMOUNT_FAIL = 3`) if any lingering `rw` mount remains.
3. **GPIO, Watchdog & Analog Filter Survival (`H-05`, `ERR-11`, `ADDA_xRST`, `INV-MS-WDG`):**
   - **`H-05` (`/dev/gpiodrv`):** Open strictly `O_WRONLY | O_CLOEXEC`; **never `read()` pins `{5, 93, 126, 133, 134, 159}`** (reading pin `93` `SABRESD_POWER_OFF` cuts `12 V` power immediately; pin `159` returns `-EFAULT`). On Mainline `6.12`, use `libgpiod` (`/dev/gpiochip*`) behind `sp16-hal` pin-safety policy.
   - **`ERR-11` (`GPIO5_IO05` Pin `133`):** Hold pin `133 = 0` permanently at runtime (`1` engages Factory Audio Test Mode, routing `AK4458` directly through the analog filter).
   - **`ADDA_xRST` (`GPIO4_IO30` Pin `126`):** Shared active-LOW converter reset (`AK4458VN`, both `AK4452`s, and both `AK5386VT`s) is hogged `output-high` on `&gpio4` in DTS rather than owned by a single codec driver, preventing `ak4458` runtime suspend from asserting reset across the `AK4452` audio I/O and DSF cards.
   - **`INV-MS-WDG` (`/dev/watchdog`):** Stock `imx2-wdt` compiles `CONFIG_WATCHDOG_NOWAYOUT=y`; normal userland and diagnostic tools must **never** open `/dev/watchdog` (`60 s` irrevocable reset). Only the Stage 3 `sp16_wdt_keeper` (`O_WRONLY | O_CLOEXEC`) feeds the active `60 s` watchdog during Mainline `6.12` `sp16boot` handoff.
4. **SPI, Backlight, USB Power & Triple-SSI Audio Safety (`CDC-SPI-32`, `IC502`, `RED-09`):**
   - **`CDC-SPI-32` (`AD7147`):** Never send `CDC_IOC_WR_RESET` (`0x40017006UL`) to `/dev/cdc_spi2.0` (`2,000 ms` blocking kernel stall). Clamp front-panel RGB bytes to `0..74` (`0x4A`) and dimmer to `1..4`.
   - **`INV-MS-BL`:** Never access `/sys/class/backlight/backlight*` on stock `3.0.101` (`do_DataAbort` Oops); verify `fstat()` `major:minor` before `0x40047000UL` (`156:0` backlight vs `155:0` `din_midi`); use `pwm-backlight` (`PWM2`) on `6.12`.
   - **`IC502` (`TPS2557DRB` `USBPWR_EN` / `USBPWR_OC`):** `&usbh1` wires `USBPWR_EN` (`GPIO4_IO15`) and `USBPWR_OC` (`GPIO4_IO14` pin `110`) with `disable-over-current` (pin `110` cannot mux to `USB_H1_OC`, retained on `pinctrl_usbh1` for GPIO monitoring); front USB-A stick uses `&usbotg` (`dr_mode = "host"`, `disable-over-current`) without touching unknown VBUS pins or conflicting with rear USB-B (Epson `S2R72V27` on 16-bit EIM).
   - **Open-by-ID ALSA & `RED-09` Teardown:** Applications must open ALSA cards by ID (`hw:ak4458audio,0`, `hw:ak4452audio,0`, `hw:ak4452audio,1`) rather than hardcoded numeric indices, forbid `snd_pcm_link()`, and tear down Triple-SSI streams slave-first (`pcmC1D1c -> pcmC1D1p -> pcmC1D0c -> pcmC1D0p -> pcmC0D0p`).
5. **Windows USB Staging & Key-Only Network Telemetry (`eth0`):**
   - [`tools/stage-usb.ps1`](tools/stage-usb.ps1) enforces `DriveType -eq 2`, `FileSystem -eq 'FAT32'`, `BusType -eq 'USB'`, and rejects NUL bytes, UNC paths, `..` traversal, `ReparsePoint` symlinks/junctions, root-escape paths, and forbidden flash device strings.
   - Stage 3 Dropbear SSH starts exclusively with key-only flags (`-s -g -j -k` / `-R`), disabling password logins and empty-password root access.
6. **Clean-Room & Preflight Certification (`INV-FW-03`):**
   - All `coreDirs` hardware-targeting code passes `sp16_safety_preflight` (`0` `BLOCK` findings) and `INV-FW-03` (zero proprietary blobs, zero `dm-crypt` keys, zero RFC 1918 private IPs, zero real MACs/serials, zero local host paths). See [`CONTRIBUTING.md`](CONTRIBUTING.md) for contributor rules.

---

## 3. CI/CD Security Model & Supply-Chain Verification

Every build, pull request, and release of `newkernel` enforces strict CI isolation and cryptographic pinning:

| Layer | Security & Pinning Mechanism |
| :--- | :--- |
| **Native Auto-Merge & Repository Rulesets** | Governed natively by GitHub without `workflow_run` `write`-permission workflows (`0` `workflow_run` workflows with `write` permissions): **`main-protection`** ruleset requires a PR plus the **`CI Gate`** status check, blocks direct pushes, force-pushes, and branch deletion (admin-only bypass); **`release-tags-protection`** protects `refs/tags/v*` (admin-only bypass); **GitHub Native Auto-Merge** is restricted to the core devteam (`write`/`admin`); `fork-pr-contributor-approval = all_external_contributors`; protected environments **`release`** (`v*` tags, admin reviewer) and **`hardware`** (`main` branch, devteam reviewers); **Secret Scanning**, **Push Protection**, and **Private Vulnerability Reporting** enabled; public GHCR CI images built by `ci-images.yml` restricted to `branches: [main]`. |
| **Zero Blobs in Git (`sdma-imx6q.bin`)** | Proprietary/binary firmware is **never** committed to git (`INV-FW-03`). [`kernel/build.sh`](kernel/build.sh) fetches `sdma-imx6q.bin` (`v3.6`) at build time from a pinned `linux-firmware.git` commit (`100fdccfa910d30b5cdf62a85e016687b45ca270`) and verifies exact SHA-256 (`8295b3a4e1aa7b41cabca166da2357848fd172203893e94ecb84fe42143f495e`) before embedding via `CONFIG_EXTRA_FIRMWARE` (or `SP16_SDMA_FW=<file>|none`). |
| **GitHub Actions Workflows** | All `uses:` steps across [`.github/workflows/ci.yml`](.github/workflows/ci.yml), [`.github/workflows/hil.yml`](.github/workflows/hil.yml), and [`.github/workflows/release.yml`](.github/workflows/release.yml) are pinned to immutable 40-character commit SHAs (`permissions: contents: read` least privilege on `CI`). |
| **Toolchain Dockerfiles** | [`toolchain/stock-3.0.101/Dockerfile`](toolchain/stock-3.0.101/Dockerfile) and [`toolchain/mainline-6.12/Dockerfile`](toolchain/mainline-6.12/Dockerfile) pin `FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e`. |
| **Upstream Kernel Tarballs** | [`stock-kbuild/upstream-ref.lock.json`](stock-kbuild/upstream-ref.lock.json) (`linux-3.0.101.tar.xz`) and [`kernel/upstream-ref.lock.json`](kernel/upstream-ref.lock.json) (`linux-6.12.120.tar.xz`) verify exact `tarballSha256` before unpacking. |
| **SBOM & Provenance Attestation** | `.github/workflows/release.yml` emits `newkernel-<version>.spdx.json` (**SPDX 2.3**), `SHA256SUMS`, and GitHub Artifact Provenance (`actions/attest-build-provenance`) on draft tag releases. |
| **Clean-Room Gate (`INV-FW-03`)** | [`tools/check-cleanroom.py`](tools/check-cleanroom.py) certifies `0` RFC 1918 IPs, real MACs, OCOTP serials, host user paths, or `dm-crypt` key material across `HEAD`, git history, and compiled `out/` binaries. |

---

## 4. Reporting a Vulnerability or Hardware Safety Issue

> [!IMPORTANT]
> **Private Vulnerability Reporting:** Security and hardware-safety issues (such as flash-write regressions, bricking traps, or privilege bypasses) should be reported privately via **GitHub Security Advisories (Private Vulnerability Reporting)** rather than public Issues.

If you discover a hardware-damaging trap, flash-write regression, privilege/staging bypass, or `INV-FW-03` clean-room leak:
1. **Do NOT post** exploit payloads, proprietary firmware extracts, private LAN IPs, real MACs, OCOTP serials, or `dm-crypt` material in public issues.
2. Open a confidential **Security Advisory** (if enabled on the repository host) or report privately to the core devteam maintainers (`@labestiaroot`, `@hdslave`, `@Tristantinus`, `@jpanneton`) using the sanitized template structure from [`.github/ISSUE_TEMPLATE/bug_report.md`](.github/ISSUE_TEMPLATE/bug_report.md).
3. Include affected component/commit SHA, reproduction steps under QEMU or sandboxed tests, observed vs. expected invariant (`INV-NK-*` / `H-05` / `INV-FW-03`), and proposed mitigation.
4. Maintainers will acknowledge receipt, reproduce in isolated sandboxes (`0` hardware mutations), and coordinate a fix + regression test under strict `SoD` before any public disclosure.
