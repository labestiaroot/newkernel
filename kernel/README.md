# `kernel/` — Mainline `6.12 LTS` Kernel Config, Device Tree & Patches

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`AGENTS.md`](./AGENTS.md)

## Charter & Scope
Houses all target kernel configuration, Device Tree sources, pinned upstream references, and minimal patches required to build a self-contained `zImage-dtb` for the Pioneer DJ TORAIZ SP-16 (`MCIMX6Q5EYM10AD`, `DWX3864`) on **Mainline Linux `6.12 LTS`**.

## Device trees

The build makes one zImage and appends each board's tree to it: `zImage-sp16-dtb` and `zImage-djs1000-dtb`.
[`check-board-image.py`](../tools/check-board-image.py) checks them. The release bundle holds only the SP-16 one.
`zImage-djs1000-dtb` takes the diagnostic tree. `zImage-djs1000-peripherals-dtb` is the one that starts apps.
Its [DJS-1000 tree](dts/imx6q-djs1000-peripherals.dts) enables the screen, touch strip, audio, Ethernet, USB and DIN MIDI.
A guided check ran on it on one unit.
The [DJS-1000 diagnostic boot](../docs/01-bringup/DJS1000-DIAGNOSTIC.md) runs in QEMU.
The [launcher](../bootmenu-app/README.md#djs-1000) starts them from a bundle built for the unit.

The [shared include](dts/imx6q-pioneer-sampler.dtsi) describes matching pin assignments
and bus settings. Each board enables its own controllers. Keep power, DMA policy, clock
routing and memory reservations in the board files.

| Interface | [SP-16](dts/imx6q-toraiz-sp16.dts) | [DJS-1000](dts/imx6q-djs1000.dts) |
|---|---|---|
| Panel and touch strip | ECSPI1 CS1 for the panel, ECSPI3 CS0 through a GPIO for the strip | Same buses. Stock uses native SS0 for the strip. Neither tree exposes the panel updater. |
| Ethernet | FEC over RMII to a LAN8720A PHY | FEC over RMII to an RTL8304E switch. The USB Ethernet bridge is a separate path to the switch. |
| USB | OTG hosts USB-A. USB-B uses an external controller. | H1 hosts USB-A. OTG serves USB-B through a hub that is configured over I2C. |
| DIN MIDI | [Shared wiring](dts/imx6q-pioneer-midi.dtsi) on UART2 with a THRU gate | The same wiring. |
| Display | [Shared panel](dts/imx6q-pioneer-cwx4352.dtsi) on LVDS0, PWM2 backlight | The same panel and PWM. A constant-current driver adds an enable line and four select lines. |
| Audio | [Shared wiring](dts/imx6q-pioneer-audio.dtsi) on SSI2 and SSI3 from 45.1584 MHz. AUD4 drives the multichannel DAC. | The same wiring from 22.5792 MHz. SSI3 feeds the master output. The backlight uses an AUD4 pad, so AUD4 stays off. |
| Power | The board sets its own regulator and clock sequence. | Matching PMIC hardware does not establish safe voltages or startup timing. |

## Responsibilities
- **Pinned Upstream (`upstream-ref.lock.json`):** Locks upstream `kernel.org` `6.12.y` (`6.12.120`) LTS series, architecture, and fragment/DTS pointers without vendoring kernel source trees (`kernel/build.sh` always applies `patches/series` cleanly even on cached source trees).
- **Board Device Tree (`dts/imx6q-toraiz-sp16.dts`):** Models `DWX3864` hardware accurately (`LAN8720A-CP` `RMII` `PHYAD=1` with `ethphy1` `GPIO2_IO14` reset & `PHY_POLL`, `LVDS0` `CWX4352` `PLL5_VIDEO_DIV` + `PWM2`, `PFUZE100` `1.25 V` LDO-bypass `sw1ab`/`sw1c`/`reg_pu`, `/delete-node/ power-domain@1` until Stage 5A, `anaclk1` `45.1584 MHz` (1024 fs) Triple-SSI + `ak4452@12/@13` + `ak5386` + the two stock ALSA cards `ak4458audio` / `ak4452audio`, `uSDHC3` 8-bit eMMC, `&gpmi` disabled, `ECSPI1/3/5` `spidev`, `GPIO5_IO05=0`, and `reserved-memory` `ramoops` @ `0x4FF00000`).
- **Kernel Config (`configs/sp16.config` over `imx_v7_defconfig`):** Sets `CONFIG_PREEMPT=y`, `CONFIG_IRQ_FORCED_THREADING=y`, `CONFIG_NO_HZ_FULL=y`, `# CONFIG_CPU_IDLE is not set`, `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`, `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`, `CONFIG_DRM_PANEL_LVDS=y`, `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`, `CONFIG_GPIO_CDEV=y`, `CONFIG_SPI_SPIDEV=y`, `CONFIG_ARM_APPENDED_DTB=y`, and `CONFIG_INITRAMFS_SOURCE` (`# CONFIG_MTD is not set`).
- **Kernel Patches (`patches/`):** `0001-asoc-ak4458-add-ak4452-compatible.patch` (Wave 8 Triple-SSI `AK4452` support) `0002-watchdog-imx2-wdt-ping-when-running.patch` (Wave 7B `WDOG1` `imx2_wdt_ping` reload on probe), and the stock audio setup: `0003-asoc-ak4458-sp16-stock-codec-setup.patch` (`pioneer,stock-codec-setup`: SYNCE=0, DACs always powered, no soft-mute ramp, AK4458 16-channel TDM256 with DCHAIN=0, AK4452 24-bit I2S DIF and DAC1-only controls, Digital Filter Setting starts at Short delay Sharp), `0004-asoc-fsl-ssi-fixed-baudclk.patch` (`pioneer,fixed-baudclk`: SSI divides the 45.1584 MHz clock with PM only, as stock: SSI1 PM=1, SSI2 PM=7), `0005-asoc-fsl-add-toraiz-sp16-machine-driver.patch` (`CONFIG_SND_SOC_IMX_SP16`: cards `ak4458audio` and `ak4452audio`, SSI3 as clock consumer of SSI2), `0012-usb-gadget-udc-add-epson-s1r72v27.patch` (`CONFIG_USB_S1R72V27=y`: Epson S1R72V27 high-speed device controller on EIM CS0, adopted from PR #20 with F40 hardening; `&weim` enabled after the EIM HIL checks), and USB audio on it: `0050-usb-gadget-u_audio-larger-pcm-buffer.patch` (u_audio PCM buffer 256 KiB, periods up to 16 KiB, for many channels), `0051-usb-gadget-f_uac2-more-than-27-playback-channels.patch` (configfs `p_nchannels`: a playback stream of more than the 27 spatial channels, `bmChannelConfig` 0), `0052-usb-gadget-s1r72v27-iso-in-rearm-stats.patch` (sysfs `iso_stats` for isochronous IN timing; an IN endpoint left IDLE is re-armed at the next TranACK), and `0058-asoc-imx-sp16-add-djs1000-card.patch` (the DJS-1000's `ak4452audio` card, with the master output on PCM 1).
- **Patch cache:** `build.sh` stores a hash of `patches/series` + all listed patches in the source tree and extracts a fresh tree when the set changes (stacked patches on one file cannot be detected by the per-patch dry run).
