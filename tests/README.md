# `projects/newkernel/tests/` — Verification Suite Guide

Forensic black-box and boundary test suite for `projects/newkernel` under **Agentic Craftsman Suite v0.5.2** (`INV-13/14/INV-FW-03`).

## Running the Suite

From `projects/newkernel/`:

```sh
sh tests/run-all.sh
```

Or directly with Python's standard library test runner:

```sh
python3 -m unittest discover -s tests -v
```

In GitHub Actions (see [`.github/workflows/ci.yml`](../.github/workflows/ci.yml)), the `tests` job runs `sh tests/run-all.sh` on `ubuntu-24.04` on every push to `main` and every pull request.

## Suite Structure

- [`AGENTS.md`](AGENTS.md) — Path-scoped Separation of Duties (`SoD`) and forensic QA rules (`500 < bytes < 6000`).
- [`run-all.sh`](run-all.sh) — POSIX `#!/bin/sh` runner (`set -eu`) resolving Python 3 safely across Linux CI and Windows Git Bash.
- [`qemu-smoke.sh`](qemu-smoke.sh) — QEMU `sabrelite` headless smoke gate. It auto-splits an appended `zImage-sp16-dtb` into a raw `zImage` + `sp16.dtb` (ARM zImage header magic `0x016F2818`, `_start`/`_edata` size, trailing FDT `0xD00DFEED`) and launches QEMU with `-kernel <zImage> -dtb <sp16.dtb>` so QEMU patches `/chosen/bootargs` in RAM while `CONFIG_ARM_ATAG_DTB_COMPAT` remains disabled. Also accepts explicit `--dtb <path>`; a raw zImage without appended DTB and without `--dtb` fails closed with a clear error. Verifies `drm_kms_helper.fbdev_emulation=0`, `sp16_qemu_smoke=1`, and the expected console milestones.
- [`test_wave0_gates.py`](test_wave0_gates.py) (21) — Wave 0 black-box gate tests (clean-room tool, changelog gate, markdown-link checker, governance/lockfile invariants, bootmenu zero-flash descriptor contract, exit-gate integrity).
- [`test_wave1_stock_kbuild.py`](test_wave1_stock_kbuild.py) (8) — Wave 1 stock kernel build wrapper/Makefile/vermagic/ABI baseline contract tests.
- [`test_wave2_loader.py`](test_wave2_loader.py) (23) — Wave 2 loader ABI, cross-compile, and runtime-guard boundary tests (including integrated Wave 7B HIL handoff regressions).
- [`test_wave3_diagnostics.py`](test_wave3_diagnostics.py) (11) — Wave 3 diagnostics/ramoops/fb-postcode compiled-C and CLI tests (including integrated Wave 7B handoff regressions).
- [`test_wave4_mainline.py`](test_wave4_mainline.py) (15) — Wave 4 mainline 6.12 lockfile/DTS/initramfs/QEMU smoke-script guards (including integrated Wave 7B LDO-bypass/ATAG regressions).
- [`test_wave5_peripherals.py`](test_wave5_peripherals.py) (3) — Wave 5 RT/audio/peripheral guard and DTB artifact tests.
- [`test_wave6_release_and_security.py`](test_wave6_release_and_security.py) (4) — Wave 6 release workflow, version/changelog, and pinned-actions/container digest certification.
- [`test_wave8_silicon_audio.py`](test_wave8_silicon_audio.py) (12) — Wave 8 silicon audio/DTS/patch/config/DSF-probe tests (including integrated Wave 7B regressions).

**Total:** 97/97 OK (`python3 -m unittest discover -s tests -v`). Wave 7B silicon/handoff regressions are integrated across Waves 2/3/4/8.

## Sandbox Isolation & Clean-Room Rules

- Every negative or adversarial test operates strictly inside `tempfile.TemporaryDirectory()` and asserts identical pre/post SHA-256 file snapshots (`0` residual `.tmp` files).
- `tools/check-cleanroom.py --root .` scans `tests/` as well as production directories. Adversarial test vectors (IPs, MACs, host user paths, key-material patterns) are synthesized dynamically at runtime so no forbidden literals appear in repository files.
- `qa-test-engineer` edits strictly inside `tests/` and never modifies `coreDirs` or `docs/`.
