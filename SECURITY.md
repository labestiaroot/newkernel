# Security & Hardware Survival Policy (`newkernel`)

`projects/newkernel` executes at Ring 0 (`root` shell and kernel module `kexec_ram.ko`) on physical Pioneer DJ TORAIZ SP-16 hardware (`MCIMX6Q5EYM10AD`). Security in this repository encompasses **software integrity, supply-chain provenance, clean-room IP hygiene (`INV-FW-03`), and physical hardware/storage survival**.

> **Threat Model & Certification References:** [`docs/00-inception/THREAT-MODEL.md`](docs/00-inception/THREAT-MODEL.md) · [`docs/00-inception/LOADER-ABI-CONTRACT.md`](docs/00-inception/LOADER-ABI-CONTRACT.md) · [`docs/02-qa/WAVE6-CERTIFICATION-REPORT.md`](docs/02-qa/WAVE6-CERTIFICATION-REPORT.md)

---

## 1. Supported Versions

| Release Series | Support Status | Notes |
| :---: | :---: | :--- |
| **`1.0.x`** (`1.0.0`) | **Supported** | Certified Wave 0–6 release (`65/65` host/QEMU tests, `12/12` mutants killed, `10/10` Red Team `RT-01..10` PASS). |
| `< 1.0.0` (`0.0.1`–`0.5.0`) | Unsupported | Pre-release wave milestones; upgrade to `1.0.0` or newer. |

---

## 2. Hardware & Storage Security Invariants

1. **Zero-Flash Storage Immunity (`INV-NK-01` / `ZERO-FLASH`):**
   - Production scripts, C tools, `kexec_ram.ko`, and Mainline `6.12.120` DTS (`&gpmi { status = "disabled"; }`, `usdhc3` `read-only;` / disabled) **never** write, erase, format, or mount read-write `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`.
   - [`bootmenu-app/launch-kernel.sh`](bootmenu-app/launch-kernel.sh) terminates `EP085_Main_R` strictly with `SIGTERM` (never `SIGSEGV`/`SIGABRT`, preventing `DebugSub::launchGdbserver` from formatting `/dev/mtd12`).
   - [`initramfs/init`](initramfs/init) and `initramfs/stage3_init.c` inspect `/proc/mounts` at PID 1 boot (`SP16_ZERO_FLASH_OK`) and abort if any `/dev/mtd*`, `/dev/ubi*`, or `/dev/mmcblk0*` device is mounted `rw`.
2. **Fail-Closed Unit Guard (`BOOTMENU_UNIT=sp16`, `INV-NK-05`):**
   - `launch-kernel.sh` enforces `BOOTMENU_UNIT == "sp16"` via literal POSIX `case` matching and exits `EXIT_UNIT_GUARD (1)` before touching daemons, mounts, or kernel modules if unset, empty, `djs1000`, or malformed.
3. **FAT32 `remount,ro` & Dirty-Stick Protection (`INV-NK-06`):**
   - Before `insmod kexec_ram.ko`, `launch-kernel.sh` validates payload SHA-256 digests (`openssl dgst -sha256`), redirects `$LOG_RUN` / stdio to `/dev/console`, stops daemons, runs `sync`, executes `mount -o remount,ro` (plus `umount` fallback) on `/mnt/emmc` and `/media/usb1/sda1`, and verifies no lingering `rw` mount remains (`is_mounted_rw` / `EXIT_RO_REMOUNT_FAIL = 3` abort before `insmod`).
4. **Windows USB Staging Hardening ([`tools/stage-usb.ps1`](tools/stage-usb.ps1)):**
   - Enforces `Win32_LogicalDisk` `DriveType -eq 2`, `FileSystem -eq 'FAT32'`, and `Get-Partition | Get-Disk` `BusType -eq 'USB'`.
   - Rejects NUL bytes, UNC paths, `..` traversal, `ReparsePoint` symlinks/junctions anywhere in the source hierarchy, files escaping canonical root prefix, and forbidden flash device strings.
5. **Key-Only Network Telemetry (`eth0`):**
   - Stage 3 Dropbear SSH starts exclusively with **`-s -g -R`** (disabling password logins and empty-password root access) and requires explicit authorized public keys.
6. **Hardware Survival Traps (`H-05`, `ERR-11`, `ERR-12`, `INV-MS-BL`, `INV-MS-WDG`, `CDC-SPI-32`):**
   - All `coreDirs` code passes `sp16_safety_preflight` (`23/23` files PASS, `0` Critical/High/Medium findings). See [`CONTRIBUTING.md`](CONTRIBUTING.md) for the full trap table.

---

## 3. Supply-Chain & Artifact Verification

Every release of `newkernel` enforces cryptographic pinning and provenance:

| Layer | Pinning & Verification Mechanism |
| :--- | :--- |
| **GitHub Actions Workflows** | **`20/20`** `uses:` steps across [`.github/workflows/ci.yml`](.github/workflows/ci.yml), [`.github/workflows/hil.yml`](.github/workflows/hil.yml), and [`.github/workflows/release.yml`](.github/workflows/release.yml) are pinned to immutable 40-character commit SHAs. |
| **Toolchain Dockerfiles** | [`toolchain/stock-3.0.101/Dockerfile`](toolchain/stock-3.0.101/Dockerfile) and [`toolchain/mainline-6.12/Dockerfile`](toolchain/mainline-6.12/Dockerfile) pin `FROM debian:bookworm-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e`. |
| **Upstream Kernel Tarballs** | [`stock-kbuild/upstream-ref.lock.json`](stock-kbuild/upstream-ref.lock.json) (`linux-3.0.101.tar.xz`) and [`kernel/upstream-ref.lock.json`](kernel/upstream-ref.lock.json) (`linux-6.12.120.tar.xz`) verify exact `tarballSha256` before unpacking. |
| **SBOM & Provenance Attestation** | `.github/workflows/release.yml` emits `newkernel-<version>.spdx.json` (**SPDX 2.3**), `SHA256SUMS`, and GitHub Artifact Provenance (`actions/attest-build-provenance`) on draft tag releases. |
| **Clean-Room Gate (`INV-FW-03`)** | [`tools/check-cleanroom.py`](tools/check-cleanroom.py) certifies `0` RFC 1918 IPs, real MACs, OCOTP serials, host user paths, or `dm-crypt` key material across `HEAD`, git history, and compiled `out/` binaries. |

---

## 4. Reporting a Vulnerability or Hardware Safety Issue

> [!IMPORTANT]
> **Repository Privacy Notice:** `labestiaroot/newkernel` is currently **retained as `PRIVATE`**. Although `HEAD`, all `11` local commits, and all compiled `out/` binaries pass `INV-FW-03` with zero leaks, the existing GitHub remote retains a server-managed pull-request ref (`refs/pull/1/head`) that must be cleaned up (via fresh clean repository push or GitHub Support garbage collection) prior to flipping visibility to public. See [`docs/02-qa/WAVE6-CERTIFICATION-REPORT.md`](docs/02-qa/WAVE6-CERTIFICATION-REPORT.md).

If you discover a hardware-damaging trap, flash-write regression, privilege/staging bypass, or `INV-FW-03` clean-room leak:
1. **Do NOT post** exploit payloads, proprietary firmware extracts, private LAN IPs, real MACs, OCOTP serials, or `dm-crypt` material in public issues.
2. Open a confidential **Security Advisory** (if enabled on the repository host) or report privately to the maintainers listed in [`.github/CODEOWNERS`](.github/CODEOWNERS) using the sanitized template structure from [`.github/ISSUE_TEMPLATE/bug_report.md`](.github/ISSUE_TEMPLATE/bug_report.md).
3. Include affected component/commit SHA, reproduction steps under QEMU or sandboxed tests, observed vs. expected invariant (`INV-NK-*` / `H-05` / `INV-FW-03`), and proposed mitigation.
4. Maintainers will acknowledge receipt, reproduce in isolated sandboxes (`0` hardware mutations), and coordinate a fix + regression test under strict `SoD` before any public disclosure.
