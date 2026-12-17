# `tests/` — Forensic QA, Boundary Fuzzing & SoD Agent Rules

> **Scope:** `projects/newkernel/tests/` (`testDirs` verification harness for Wave 0–8 gates, including integrated Wave 7B HIL regressions).

## 1. Separation of Duties (`INV-13` — `craftsman.config.json`)
- **Strict Boundary:** Only `qa-test-engineer` creates or modifies files in `tests/`. NEVER create or modify files in `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/`, or `docs/`.
- **Bug Escalation:** If a test fails because production code or documentation violates `LOADER-ABI-CONTRACT.md` or Wave gates, preserve the failing reproducible test and escalate to the Orchestrator. NEVER weaken assertions or edit production files.

## 2. Anti-Static-Test & Double-Impact Law (`INV-14`)
- **Zero Static Source-String Tests (`forbidStaticStringTests`):** NEVER validate runtime logic by reading production source files and matching substrings or regex patterns against source code. Always execute the real CLI tool, compiled module, shell script, or QEMU target.
- **Double-Impact Assertions:** Every rejection/negative test (`exit != 0` or negative `errno`) MUST snapshot SHA-256 digests and file listings of the sandbox directory before execution and assert 100% disk immutability (`0` mutated files, `0` residual `.tmp` files) afterward.
- **Sandbox Isolation:** Execute all destructive, negative, or staging tests inside `tempfile.TemporaryDirectory()` so `git status --short` stays clean after `sh tests/run-all.sh`.

## 3. Clean-Room & Hardware Survival (`INV-FW-03`)
- **Clean-Room Payloads:** `tools/check-cleanroom.py --root .` scans `tests/`. Construct adversarial RFC 1918 IPs, MACs, host user paths, and `dm-crypt` key strings dynamically at runtime inside sandboxes; NEVER commit literals in `tests/`.
- **Zero-Flash & Host Discipline:** Never target `/dev/mtd*`, `/dev/mmcblk0*`, or `/sys/class/backlight/backlight*`, and never invoke `node -e`, `python -c`, or `rm -rf`.

## Studio v0.5.2 Reference
- Consult `../docs/atlas/INDEX.md` and `../craftsman.config.json` (`v0.5.2`) for Wave 0–8 contracts, `federatedVaults`, and tree topology invariants.
- Enforce 2-pass SoD when offloading test generation via `opencode-qa-offload.js --mode build --role qa-test-engineer --model auto-free`.
