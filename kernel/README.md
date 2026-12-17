# `kernel/` — Mainline `6.12 LTS` Kernel Config, Device Tree & Patches

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`AGENTS.md`](./AGENTS.md)

## Charter & Scope
Houses all target kernel configuration, Device Tree sources, pinned upstream references, and minimal patches required to build a self-contained `zImage-dtb` for the Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `DWX3864`) on **Mainline Linux `6.12 LTS`**.

## Responsibilities
- **Pinned Upstream (`upstream-ref.lock.json`):** Locks upstream `kernel.org` `6.12.y` (`6.12.120`) LTS series, architecture, and fragment/DTS pointers without vendoring kernel source trees (`kernel/build.sh` always applies `patches/series` cleanly even on cached source trees).
- **Board Device Tree (`dts/imx6q-toraiz-sp16.dts`):** Models `DWX3864` hardware accurately (`LAN8720A-CP` `RMII` `PHYAD=1` with `ethphy1` `GPIO2_IO14` reset & `PHY_POLL`, `LVDS0` `CWX4352` `PLL5_VIDEO_DIV` + `PWM2`, `PFUZE100` `1.25 V` LDO-bypass `sw1ab`/`sw1c`/`reg_pu`, `/delete-node/ power-domain@1` until Stage 5A, `anaclk1` `22.5792 MHz` Triple-SSI + `ak4452@12/@13` + `ak5386`, `uSDHC3` 8-bit eMMC, `&gpmi` disabled, `ECSPI1/3/5` `spidev`, `GPIO5_IO05=0`, and `reserved-memory` `ramoops` @ `0x4FF00000`).
- **Kernel Config (`configs/sp16.config` over `imx_v7_defconfig`):** Sets `CONFIG_PREEMPT=y`, `CONFIG_IRQ_FORCED_THREADING=y`, `CONFIG_NO_HZ_FULL=y`, `# CONFIG_CPU_IDLE is not set`, `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`, `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`, `CONFIG_DRM_PANEL_LVDS=y`, `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`, `CONFIG_GPIO_CDEV=y`, `CONFIG_SPI_SPIDEV=y`, `CONFIG_ARM_APPENDED_DTB=y`, and `CONFIG_INITRAMFS_SOURCE` (`# CONFIG_MTD is not set`).
- **Kernel Patches (`patches/`):** `0001-asoc-ak4458-add-ak4452-compatible.patch` (Wave 8 Triple-SSI `AK4452` support) and `0002-watchdog-imx2-wdt-ping-when-running.patch` (Wave 7B `WDOG1` `imx2_wdt_ping` reload on probe).
