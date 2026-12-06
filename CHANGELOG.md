# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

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
