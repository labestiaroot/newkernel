# `projects/newkernel` — Project Agent Constitution

Mandatory rules for all AI agents and subagents operating inside `projects/newkernel/`.

## 1. Authoritative Specifications & `sp16-atlas` MCP-First Policy
- **Consult `sp16-atlas` MCP First:** Query `sp16_hardware_query`, `sp16_hal_query`, `sp16_vault_search`, and `sp16_safety_preflight` before inventing hardware addresses or writing C, C++, assembly, or POSIX shell code.
- **Sealed Contracts (`docs/00-inception/`):** All behavior MUST obey [`ADR-001`](./docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md), [`ADR-002`](./docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md), [`ADR-003`](./docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md), and [`LOADER-ABI-CONTRACT.md`](./docs/00-inception/LOADER-ABI-CONTRACT.md).

## 2. Separation of Duties (SoD — `craftsman.config.json`)
- **Production (`coreDirs`):** `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, `toolchain/`. Agents editing these directories MUST NOT create or modify files in `tests/`.
- **Verification (`testDirs`):** `tests/`. Only `qa-test-engineer` edits `tests/` and MUST NOT modify production code or use static source-string tests (`code.includes(...)`, `grep` assertions on source code).
- **Double Deliverable:** Every agent closes via `send_message` with a Checklist (`[COMPLETADO]`, absolute path, line range) and Technical Report (`QUÉ`, `POR QUÉ`, `EVIDENCIA`).

## 3. Hardware Survival & Zero-Flash Invariants
- **`ZERO-FLASH`:** Never write to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`. All execution runs from volatile DDR3 (`tmpfs` / `kexec_ram`).
- **`H-05` & `ERR-11`:** Open `/dev/gpiodrv` strictly `O_WRONLY | O_CLOEXEC`; never `read()` pins `{5, 93, 126, 133, 134, 159}` (`pin 93` cuts unit power); keep `GPIO5_IO05` (`pin 133`) at `0`.
- **`INV-MS-BL` & `INV-MS-WDG`:** Never write `/sys/class/backlight/backlight*` (`do_DataAbort` Oops); never open `/dev/watchdog` in normal userland (`60 s` unstoppable reset).
- **`sp16_safety_preflight`:** Run `sp16_safety_preflight` before finalizing any target C, assembly, or shell code; zero `BLOCK` findings allowed.

## 4. Clean-Room & Pinned-Ref Law (`INV-FW-03`)
- Never commit `.UPD` images, extracted `uImage` / `.ko` binaries, `dm-crypt` key names/bytes, literal RFC1918 LAN IPs (use `${SP16_IP}`), real MACs, OCOTP serials, host paths, or vendored upstream Linux/BusyBox source trees.
- Never leave unresolved placeholder markers or stub tags in any file.
