# `projects/newkernel/tests/` — Verification Suite Guide

Forensic black-box and boundary test suite for `projects/newkernel` under **Agentic Craftsman Suite v0.4.0** (`INV-13`, `INV-14`, `INV-FW-03`).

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
- [`test_wave0_gates.py`](test_wave0_gates.py) — Wave 0 black-box gate tests covering:
  1. `tools/check-cleanroom.py` live pass + adversarial sandbox rejections with SHA-256 disk-immutability checks.
  2. `tools/changelog.py` `--check` and section extraction + sandbox rejection of missing/malformed semver.
  3. `tools/check-markdown-links.py` live pass + sandbox broken vs. valid relative Markdown link checks.
  4. Governance & pinned lockfiles (`craftsman.config.json`, `stock-kbuild/upstream-ref.lock.json`, `kernel/upstream-ref.lock.json`).
  5. `bootmenu-app/app.ini` zero-flash RAM descriptor contract (`data=none`, `gui=none`, `exe=launch-kernel.sh`, `run_from=stick`).
  6. Wave 0 exit-gate integrity (required `docs/00-inception/` specs, zero placeholder markers, and byte budgets for all 5 `AGENTS.md` files).

## Sandbox Isolation & Clean-Room Rules

- Every negative or adversarial test operates strictly inside `tempfile.TemporaryDirectory()` and asserts identical pre/post SHA-256 file snapshots (`0` residual `.tmp` files).
- `tools/check-cleanroom.py --root .` scans `tests/` as well as production directories. Adversarial test vectors (IPs, MACs, host paths, key-material patterns) are synthesized dynamically at runtime so no forbidden literals appear in repository files.
- `qa-test-engineer` edits strictly inside `tests/` and never modifies `coreDirs` or `docs/`.
