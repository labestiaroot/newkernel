# `tools/` — Build, BYO-UPD Staging & Diagnostics Tooling Agent Rules

> **Scope:** `projects/newkernel/tools/` (`coreDirs` host build helpers and target BusyBox `ash` utilities).

## 1. SoD & Clean-Room Hygiene
- **SoD (INV-13):** NEVER edit `tests/`. Build/staging helpers expose clean CLI flags and deterministic exit codes so `tests/` can invoke them directly against `fixtures/`.
- **Clean-Room (`INV-FW-03`):** BYO-UPD stock files (`uImage`, `.ko`, `.UPD`) MUST be passed via CLI arguments or untracked staging paths — NEVER committed to Git. Never embed `dm-crypt` key filenames/bytes, literal RFC1918 LAN IPs (use `${SP16_IP}`), real MACs, or local host absolute paths.

## 2. BusyBox `1.20.2` `ash` & Shell Portability
Target shell scripts running on stock SP-16 BusyBox `1.20.2` MUST follow these invariants:
- **No `sha256sum`:** Stock BusyBox lacks `sha256sum`; use `openssl dgst -sha256` with normalized parsing.
- **Explicit `case` Literals:** Never expand a `$VAR` containing `|` inside `case "$x" in $VAR)` (`ash` treats `|` literally); write `case "$x" in a|b) ... ;; esac`.
- **128 MiB `tmpfs` Staging:** Never stage payloads or logs in stock `10 MiB` `/tmp`; mount or target a dedicated `128 MiB` `tmpfs` and redirect `$LOG_RUN` to `/dev/console` prior to RO remount.

## 3. Safety Preflight & Determinism
- Run `sp16_safety_preflight` on all target shell/C tools; zero `BLOCK` findings permitted.
- Never reference `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, `/dev/ttymxc1`, or `/sys/class/backlight/backlight*` for write/read operations.
- Avoid `node -e`, `python -c`, `rm -rf`, or non-portable GNU-only flags in target scripts; use atomic `.tmp` + `fsync` + `rename` for host manifest outputs.

## Studio v0.5.2 Reference
- **Atlas & Config:** Consult [`docs/atlas/INDEX.md`](../docs/atlas/INDEX.md) and [`craftsman.config.json`](../craftsman.config.json) (`v0.5.2`) before structural changes.
- **2-Pass SoD:** Run `opencode-qa-offload.js --model auto-free` (`--mode plan`, then `--mode build` after WIP commit) without crossing into `tests/`.
