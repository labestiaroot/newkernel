# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.0.1] - 2026-12-05

### Added
- Wave 0 repository foundation under `GPL-2.0-only` ([LICENSE](LICENSE), [VERSION](VERSION), `.gitignore`, `.gitattributes`, `.editorconfig`).
- GitHub governance and CI/CD workflows: `CODEOWNERS`, PR clean-room/safety checklist, bug & Zero-UART bringup issue templates, active Wave 0 `ci.yml` (`lint`, `cleanroom`, `tests`) with Wave 1–4 staged build/QEMU gates, `release.yml` with SPDX 2.3 SBOM and provenance attestation, and `hil.yml` for staged hardware bringup.
- Reproducible toolchain containers for stock `3.0.101` (`toolchain/stock-3.0.101/Dockerfile`) and mainline `6.12.y` (`toolchain/mainline-6.12/Dockerfile`).
- Pinned upstream reference locks for stock kbuild ([stock-kbuild/upstream-ref.lock.json](stock-kbuild/upstream-ref.lock.json)) and mainline `6.12.y` ([kernel/upstream-ref.lock.json](kernel/upstream-ref.lock.json)).
- `bootmenu` folder-app descriptor ([bootmenu-app/app.ini](bootmenu-app/app.ini)) for RAM-only execution (`run_from=stick`, `data=none`, `gui=none`).
- Host gate & staging tools: [tools/check-cleanroom.py](tools/check-cleanroom.py), [tools/changelog.py](tools/changelog.py), [tools/check-markdown-links.py](tools/check-markdown-links.py), and [tools/stage-usb.ps1](tools/stage-usb.ps1).
