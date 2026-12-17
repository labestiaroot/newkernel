# `kernel/` — Mainline `6.12 LTS` Kernel, DTS & Postcode Agent Rules

> **Scope:** `projects/newkernel/kernel/` (`coreDirs` production kernel config, Device Tree, and patches).

## 1. Pinned Upstream & Clean-Room Law (`ADR-002`, `ADR-003`)
- **Zero Vendored Kernel Trees:** NEVER commit unpacked Linux source trees into Git. Pin upstream `6.12 LTS` series/repo/metadata in `upstream-ref.lock.json` and keep customizations strictly in `configs/sp16.config`, `dts/imx6q-toraiz-sp16.dts`, and `patches/`.
- **SoD (INV-13):** NEVER edit `tests/`.
- **Clean-Room (`INV-FW-03`):** Never embed literal RFC1918 LAN IPs (use `${SP16_IP}` or runtime kernel cmdline), real MACs, OCOTP serials, or host paths in `.dts` or `configs/sp16.config`.

## 2. `imx6q-toraiz-sp16.dts` Hardware Truth Guardrails
Override Freescale Sabre-SD defaults with verified SP-16 (`DWX3864`) silicon truth:
- **Ethernet (`ERR-05`):** `IC2602 LAN8720A-CP` is `100Base-TX` RMII ONLY (`phy-mode = "rmii"`, `PHYAD = 1`, `50 MHz` refclk, `GPIO2_IO14` reset) — NEVER `rgmii` or `AR8031`.
- **Display & Backlight (`QRT-ERR-02`, `ERR-06`):** `CWX4352` `800x480` WVGA via `LVDS0` (`33 MHz` pixel clock, NEVER `LVDS1`) + `PWM2` backlight (`22 MHz`).
- **Audio (`ERR-02`):** External `IC3502` `anaclk_1` (`22.5792 MHz`), `SSI1` (`AK4458VN`), `SSI2`/`SSI3` (`AK4452` + `AK5386VT`), `GPIO5_IO05` (`pin 133`) defaulted LOW (`0` per `ERR-11`).
- **Storage & Power (`ZERO-FLASH`):** `&usdhc3` 8-bit `198 MHz` eMMC must enforce `ZERO-FLASH` (`status = "disabled"` or explicit RO enforcement, as `read-only;` is ignored in Linux `6.12`); `&gpmi { status = "disabled"; }` (`# CONFIG_MTD is not set`); `reserved-memory` `ramoops` node at `0x4FF00000` (`1 MiB`); `CONFIG_PREEMPT_RT=y`, `CONFIG_DRM_ETNAVIV=y`, `CONFIG_ARM_APPENDED_DTB=y`.

## 3. Zero-UART `fb0` Postcode Contract
- Early postcode patch MUST paint `800x480` `RGB565` (`stride = 1600`, `smem_len = 768000`) bands `1..3` (Cyan/Blue/Magenta) and Fault Red (`0xF800`) per [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md) without touching `/sys/class/backlight/backlight*`.

## Studio v0.5.2 Reference
- **Atlas & Config:** Consult [`docs/atlas/INDEX.md`](../docs/atlas/INDEX.md) and [`craftsman.config.json`](../craftsman.config.json) (`v0.5.2`) before structural changes.
- **2-Pass SoD:** Run `opencode-qa-offload.js --model auto-free` (`--mode plan`, then `--mode build` after WIP commit) without crossing into `tests/`.
