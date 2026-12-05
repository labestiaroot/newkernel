# `kernel/` — Mainline `6.12 LTS` Kernel Config, Device Tree & Patches

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`AGENTS.md`](./AGENTS.md)

## Charter & Scope
Houses all target kernel configuration, Device Tree sources, pinned upstream references, and minimal patches required to build a self-contained `zImage-dtb` for the Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `DWX3864`) on **Mainline Linux `6.12 LTS`**.

## Responsibilities
- **Pinned Upstream (`upstream-ref.lock.json`):** Locks upstream `kernel.org` `6.12.y` LTS series, architecture, and fragment/DTS pointers without vendoring kernel source trees.
- **Board Device Tree (`dts/imx6q-toraiz-sp16.dts`):** Models `DWX3864` hardware accurately (`LAN8720A-CP` `RMII` `PHYAD=1` overriding Sabre-SD `RGMII`, `LVDS0` `800x480` + `PWM2`, `PFUZE100` `i2c-1 @ 0x08`, `anaclk_1` `22.5792 MHz` Triple-SSI, `uSDHC3` 8-bit eMMC, `gpmi-nand` RO safe layout, `ECSPI1/3/5` `spidev`, `GPIO5_IO05=0`, and `reserved-memory` `ramoops` @ `0x4FF00000`).
- **Kernel Config (`configs/sp16.config` over `imx_v7_defconfig`):** Enables `CONFIG_PREEMPT_RT=y`, `CONFIG_DRM_ETNAVIV=y`, `CONFIG_GPIO_CDEV_V1=n` / `libgpiod` v2, `CONFIG_SPI_SPIDEV=y`, `CONFIG_ARM_APPENDED_DTB=y`, and `CONFIG_INITRAMFS_SOURCE`.
- **Zero-UART `fb0` Postcodes (`patches/`):** Implements `800x480` RGB565 postcode bands `1..3` and Fault Red (`0xF800`) across decompressor, `stext`, and `setup_arch`.
