## Summary

Describe the change, target wave (`Wave 0..4`), and affected subsystem(s).

> **External Contributors Notice:** Pull requests from external forks are reviewed internally by the core devteam before CI execution (`Approve and run`) and never auto-merge. Maintainers will respond once the team has evaluated the contribution.

## Mandatory Safety & Governance Checklist

- [ ] **Zero-Flash Invariant:** Zero writes to `/dev/mtd*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`; `/dev/watchdog` is never opened by userland code or diagnostic scripts.
- [ ] **Clean-Room & Secret Hygiene (`INV-FW-03`):** Zero official firmware binaries, `dm-crypt` key names/bytes, private RFC 1918 IP literals (use `${SP16_IP}`), real MAC addresses, or host user paths. `python3 tools/check-cleanroom.py --root .` passes.
- [ ] **Hardware Safety Preflight (`sp16_safety_preflight`):** Ran `sp16_safety_preflight` on all new/modified C, C++, and POSIX shell code targeting hardware; zero unresolved `BLOCK` or `WARN` findings.
- [ ] **Separation of Duties (SoD):** Production code (`stock-kbuild/`, `loader/`, `kernel/`, `tools/`) and test suites (`tests/`) respect Wave/SoD boundaries; no mocks/placeholders in production artifacts.
- [ ] **Versioning & Links:** `VERSION`, `CHANGELOG.md`, and relative Markdown links pass `python3 tools/changelog.py --check "$(cat VERSION)"` and `python3 tools/check-markdown-links.py --root .`.
- [ ] **Test Suite:** `sh tests/run-all.sh` passes 100% locally.
