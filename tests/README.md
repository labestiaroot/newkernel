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

On pushes to `main` and pull requests, [CI](../.github/workflows/ci.yml) runs the full suite once for code changes. `artifact-verify` runs it when both the stock and mainline builds are required. Otherwise `tests` runs it. Both use [`run-suite.py`](../.github/run-suite.py), which rejects skipped tests.

When every changed file is a `.md` file or a `.txt` file under `docs/`, CI skips the builds and full suite. It still runs lint, checks relative links and the required [firmware README](../kernel/firmware/README.md), and enforces the clean-room gate. An empty or unknown change list triggers full certification.

## Suite Structure

- [`AGENTS.md`](AGENTS.md) — Path-scoped Separation of Duties (`SoD`) and forensic QA rules (`500 < bytes < 6000`).
- [`run-all.sh`](run-all.sh) — POSIX `#!/bin/sh` runner (`set -eu`) resolving Python 3 safely across Linux CI and Windows Git Bash.
- [`qemu-smoke.sh`](qemu-smoke.sh) — QEMU `sabrelite` headless smoke gate. It auto-splits an appended `zImage-sp16-dtb` into a raw `zImage` + `sp16.dtb` (ARM zImage header magic `0x016F2818`, `_start`/`_edata` size, trailing FDT `0xD00DFEED`) and launches QEMU with `-kernel <zImage> -dtb <sp16.dtb>` so QEMU patches `/chosen/bootargs` in RAM while `CONFIG_ARM_ATAG_DTB_COMPAT` remains disabled. Also accepts explicit `--dtb <path>`; a raw zImage without appended DTB and without `--dtb` fails closed with a clear error. Verifies `drm_kms_helper.fbdev_emulation=0`, `sp16_qemu_smoke=1`, and the expected console milestones.
- [`test_wave0_gates.py`](test_wave0_gates.py) (21) — Wave 0 black-box gate tests (clean-room tool, changelog gate, markdown-link checker, governance/lockfile invariants, bootmenu zero-flash descriptor contract, exit-gate integrity).
- [`test_wave1_stock_kbuild.py`](test_wave1_stock_kbuild.py) (10) — Wave 1 stock kernel build wrapper/Makefile/vermagic/ABI baseline contract tests.
- [`test_wave2_loader.py`](test_wave2_loader.py) (37) — Wave 2 loader ABI, cross-compile, and runtime-guard boundary tests (including integrated Wave 7B HIL handoff regressions).
- [`test_wave3_diagnostics.py`](test_wave3_diagnostics.py) (11) — Wave 3 diagnostics/ramoops/fb-postcode compiled-C and CLI tests (including integrated Wave 7B handoff regressions).
- [`test_wave4_mainline.py`](test_wave4_mainline.py) (20) — Wave 4 mainline 6.12 lockfile/DTS/initramfs/QEMU smoke-script guards (including integrated Wave 7B LDO-bypass/ATAG regressions).
- [`test_wave5_peripherals.py`](test_wave5_peripherals.py) (4) — Wave 5 RT/audio/peripheral guard and DTB artifact tests.
- [`test_wave6_release_and_security.py`](test_wave6_release_and_security.py) (47) — Wave 6 CI path filtering and gate decisions, release workflow, version/changelog, and pinned actions and container digests.
- [`test_wave8_silicon_audio.py`](test_wave8_silicon_audio.py) (14) — Wave 8 silicon audio/DTS/patch/config/DSF-probe tests (including integrated Wave 7B regressions).
- [`test_wave9_boot_contract_init.py`](test_wave9_boot_contract_init.py) (22) — Wave 9 boot contract and init script tests, with the loader's shutdown result in words and the internal storage mount.
- [`test_djs_launch.py`](test_djs_launch.py) (140) — The launcher run for a DJS-1000 with fake commands, under `sh` and BusyBox ash: the launch guard, the order of the shared steps, the storage, swap, raw flash and process checks, the backing files of the system images, the UBI device count handed to the loader, every refusal, and how an app start is told to stay quiet. Linux or WSL.
- [`test_panel_mute.py`](test_panel_mute.py) (8) — The panel mute helper compiled for the host against a scripted panel driver. Linux or WSL.
- [`test_loader_handoff.py`](test_loader_handoff.py) (90) — The shutdown in the RAM loader that both units share, built for the SP-16 and for the DJS-1000 and run against stand-ins for the stock kernel: the order of the steps, every refusal, what it gives back and the step its log line names, the hold on the flash, the controllers that are stopped, the result handed to the new kernel for each one that does not confirm and the bands it paints. Both builds make the same register writes, and both modules refuse another release. Linux or WSL.
- [`test_djs_layout.py`](test_djs_layout.py) (18) — The DJS-1000 memory, shutdown and bundle checks run on synthetic captures.
- [`test_djs_qemu.py`](test_djs_qemu.py) (7) — The DJS QEMU launcher with a simulated console.
- [`test_djs_peripherals.py`](test_djs_peripherals.py) (74) — The DJS-1000 screen, GPU, touch strip and internal storage as compiled, with the diagnostic tree and the wiring the SP-16 tree shares. Skipped unless the kernel headers (`SP16_WORK_DIR`) and `dtc` are available.
- [`test_board_image.py`](test_board_image.py) (23) — The board images: what `tools/check-board-image.py` accepts and refuses, and the launcher refusing the other unit's image, on built and compiled device trees.
- [`test_hw_check.py`](test_hw_check.py) (63) — The guided hardware check app: `run.sh` under `sh` and BusyBox ash on a fake `/sys` and `/proc` and with only the commands the image has, the refusals of `hw-check`, when its guided flow (compiled with fake sound calls) lets sound out and drives the OUTPUT 2 mute, how it reads the pad words, the choice of its tests, the read test that leaves the internal storage as it was, its `app.ini` and splash picture and the panel frames of `initramfs/djs_panel.h`. Linux or WSL.
- The remaining `test_*.py` files hold audio route, board, kernel config, thermal and timer checks (45).

**Total:** 655 tests (`python3 -m unittest discover -s tests -v`). Wave 7B silicon/handoff regressions are integrated across Waves 2/3/4/8.

## Sandbox Isolation & Clean-Room Rules

- Every negative or adversarial test operates strictly inside `tempfile.TemporaryDirectory()` and asserts identical pre/post SHA-256 file snapshots (`0` residual `.tmp` files).
- `tools/check-cleanroom.py --root .` scans `tests/` as well as production directories. Adversarial test vectors (IPs, MACs, host user paths, key-material patterns) are synthesized dynamically at runtime so no forbidden literals appear in repository files.
- `qa-test-engineer` edits strictly inside `tests/` and never modifies `coreDirs` or `docs/`.
