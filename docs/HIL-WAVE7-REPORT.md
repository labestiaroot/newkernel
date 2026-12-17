---
id: newkernel-hil-wave7-report
title: "Wave 7A/7B Physical SP-16 Hardware-in-the-Loop (HIL) Report & Collaborator Handoff"
type: hil-report
version: "1.0.0"
status: active
date: "2026-12-17"
repository: "labestiaroot/newkernel"
verified_commits:
  - "5d18e50"
  - "e8da542"
  - "e1c6b4f"
  - "cdb979e"
  - "41a3187"
  - "e229c32"
  - "181317d"
clean_room_policy: "INV-FW-03"
---

# Wave 7A/7B Physical SP-16 HIL Report & Collaborator Handoff (`Tristantinus` & `hdslave`)

> **Target Hardware:** Pioneer DJ TORAIZ SP-16 (`DWX3864 MAIN ASSY`, NXP `MCIMX6Q5EYM10AD` i.MX6Quad Silicon Rev 1.5 / TO1.5, `1 GiB` DDR3 `0x10000000..0x4FFFFFFF`)  
> **Code Baseline:** PR #11 merged to `main` at `181317d` (Wave 7A/7B silicon fixes `41a3187` + forensic certification `e229c32`, **`97/97` host tests OK**, **`10/10` CI checks green** including Wave 4 QEMU auto-split smoke and full `out/` artifact certification).  
> **Boot Guarantee:** Strategy A Zero-Flash Volatile DRAM `kexec` (`0` writes to `/dev/mtd*`, `/dev/ubi*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`). Unplug the USB stick and power-cycle to return straight to unmodified stock firmware.  
> **Clean-Room Policy (`INV-FW-03`):** Zero RFC 1918 LAN IPs (use `${SP16_IP}` or `169.254.16.16/16`), zero host paths (use `${WORKSPACE_ROOT}` / `$HOME/builds/...`), zero real MACs (`XX:XX:XX:XX:XX:XX`), zero SSH keys, and zero `dm-crypt` key material.

---

## 1. Executive Summary for `Tristantinus` & `hdslave`

Across Wave 7A (`5d18e50` -> `cdb979e`) and Wave 7B (`41a3187` -> `e229c32`), `newkernel` achieved the **first-ever Mainline Linux `6.12.120-sp16` kernel and userspace `/init` boot on a real, unmodified physical Pioneer DJ TORAIZ SP-16**.

```mermaid
flowchart LR
    STOCK["Stock 3.0.101 + bootmenu 1.3.0"] -->|"launch-kernel.sh + kexec_ram.ko"| STUB["1:1 MMU-Off Stub (DCCISW + ACTLR + SCU=0)"]
    STUB -->|"r0=0, r1=0xFFFFFFFF, r2=dtb_dst"| LINUX["Linux 6.12.120-sp16 (TO1.5, LDO-Bypass, CPU_IDLE=n)"]
    LINUX -->|"imx-drm + panel-lvds CWX4352"| LCD["Tux + Band 4 Yellow + Band 5 Green"]
    LINUX -->|"Run /init as init process"| INIT["SP16_ZERO_FLASH_OK -> INIT_S1 lo -> INIT_S2 eth0"]
    INIT -.->|"Next Single HIL Boot (41a3187)"| SSH["Verify SSH + 4-Core SMP + Triple-SSI Audio"]
```

### What Works Today vs. What Awaits the Next HIL Boot

| Scope / Milestone | Status | Grounding Tag | Details |
| :--- | :--- | :---: | :--- |
| **Stock `3.0.101` `bootmenu 1.3.0` Handoff** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `launch-kernel.sh` detaches `$LOG_RUN` to `/dev/console`, stops `bootmenu` (`flush.stop`/`runner.done`), quiesces `eth0`, remounts `/mnt/emmc` and USB stick `ro`, offlines `cpu1..3`, and loads `kexec_ram.ko`. |
| **Ring-0 Quiesce & 1:1 MMU-Off Trampoline** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `kexec_ram.c` + `stub/kexec_trampoline.S` cleanly hand off from stock `3.0.101` (`VMSPLIT_2G`) into `6.12.120-sp16` without `PL310`/DMA/GIC/ATAG hangs. |
| **Mainline `6.12.120-sp16` Kernel & Core Silicon** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | Boots on `i.MX6Q` rev `1.5`, `PFUZE100` LDO-bypass (`1.25 V`), `8 GB` eMMC, `CAAM`, `SNVS RTC`, `USBH1`, `I2C1/2`, `LAN8720A-CP` PHY probe, `CWX4352` LVDS `800x480`, and `ramoops`. |
| **Userspace `/init` & Virtual-UART Bring-Up** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | Reached `Run /init as init process` -> `SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up` on live `800x480` LCD, plus Tux + Band 4 Yellow + Band 5 Green. |
| **4-Core SMP + `nohz_full=3 rcu_nocbs=3` RT Isolation** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `/sys/devices/system/cpu/online = 0-3` (`nproc=4`) with `Err: 0` in `/proc/interrupts`; `twd` ticks during a 60 s soak were `CPU0=5235`, `CPU1=602`, `CPU2=368`, `CPU3=13` (Core 3 effectively isolated). |
| **`WDOG1` Solved Live (`73.15 s` Soak)** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `imx2_wdt` + `0002-watchdog-imx2-wdt-ping-when-running.patch` + `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` kept the unit alive past both 30 s and 60 s WDOG1 hardware windows (`uptime 73.15 s`, zero reset). |
| **Network + Dropbear SSH Live (`4.47 s`)** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `SMSC LAN8710/LAN8720` attached (`irq=POLL`), `FEC eth0 Link is Up - 100Mbps/Full - flow control off` (`324` IRQs in soak), MAC preserved via `fec.macaddr=<SCRUBBED_MAC>`, `CPU_IDLE=n` eliminated the `FEC_OPEN_1` freeze; Dropbear SSH responsive over `eth0` at `${SP16_IP}/24`. |
| **Clean `imx-drm` / `CWX4352` / `pwm-backlight` (No Debug Hooks)** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `imx-ipuv3` probed (IPU1+IPU2), `imx-drm` bound `imx-ipuv3-crtc.{2,3,6,7}` + `ldb`, `card0-LVDS-1` connected (`800x480`, `303` IPU IRQs), `fb0` `imx-drmdrmfb` (`100x30` console), `pwm-backlight` brightness `5/5` (non-linear table). |
| **PFUZE100 PMIC + I2C0 Codecs + Storage/Peripherals** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `PFUZE100` on I2C1 `0x08` (Full `2`, Metal `1`, FAB `0`, FIN `0`) in LDO-bypass `1.25 V` (`SW1AB/SW1C/vddarm/vddsoc=1.25V`, `vddpu` disabled, `SW2=3.3V`, `SW3A/B=1.5V`, `SW4=3.15V`, `SWBST=5.0V`, `VSNVS=3.0V`, `VREFDDR=0.75V`, `VGEN1/2=1.5V`, `VGEN3=2.5V`, `VGEN4=1.8V`, `VGEN5=3.0V`, `VGEN6=3.3V`). I2C0 codecs present (`0x10 AK4458VN`, `0x12 AK4452 #1`, `0x13 AK4452 #2`). eMMC `mmcblk0` (`008G30`, `7.28 GiB`, `p1`, `boot0/1`, `rpmb`) enumerated read-only/unmounted (ZERO-FLASH intact); `CAAM` Era 4, `SNVS` `rtc0`, `ramoops` `0x100000@0x4ff00000` (ecc: 0), `USBH1` EHCI, `SerialMIDI0` (`/dev/snd/midiC0D0`). |
| **Stage 5B Audio/SPI DMA (`imx-sdma`) + `tempmon`** | **Root-Caused on Physical SP-16 (Not Yet Enabled)** | `[OBSERVED-HW-LIVE]` / `[PENDING-HIL-VERIFICATION]` | Live `dmesg` at `t=12.66s..12.72s` shows deferred probes: `fsl-ssi-dai` (`SSI1 0x02028000`, `SSI2 0x0202c000`, `SSI3 0x02030000`) `Failed to init PCM DMA` and `spi_imx` (`ECSPI1 0x02008000`, `ECSPI2 0x02010000`, `ECSPI3 0x02018000`) `can't get the TX DMA channel!` because `CONFIG_IMX_SDMA` / `sdma-imx6q.bin` are not yet enabled/bundled in initramfs. `anatop:tempmon` deferred with `imx_thermal: failed to register cpufreq cooling device` (expected while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled under fixed `996 MHz` / `1.25 V` LDO-bypass). |
| **Triple-SSI Audio ALSA (`AK4458`/`AK4452`/`AK5386`) & `cyclictest`** | **Host/DTS Certified (`97/97 OK`)** | `[PENDING-HIL-VERIFICATION]` | DTS/ASoC/IRQ-affinity/`sp16-dsf-probe` certified on host; awaits Stage 5B `imx-sdma` enablement + live ALSA loopback & `cyclictest p99 < 150 us` on Core 3. |

---

## 2. Verified Live Physical Silicon Telemetry (`[OBSERVED-HW-LIVE]`)

Scrubbed live telemetry captured from physical TORAIZ SP-16 bring-up of the PR #11 production build (`181317d`, `10/10` CI checks green) booted RAM-only via `kexec_ram.ko` from `bootmenu`.

| Subsystem | Live Evidence (`[OBSERVED-HW-LIVE]`) |
| :--- | :--- |
| **Kernel / cmdline** | `Linux (none) 6.12.120-sp16 #22 SMP PREEMPT armv7l GNU/Linux`; `sp16_ip=${SP16_IP}/24 nohz_full=3 rcu_nocbs=3 fec.macaddr=<SCRUBBED_MAC> sp16_fb_paddr=0x18000000`. |
| **4-core SMP / RT isolation** | `/sys/devices/system/cpu/online = 0-3`; `Err: 0` in `/proc/interrupts`; `twd` ticks during 60 s soak: `CPU0=5235`, `CPU1=602`, `CPU2=368`, `CPU3=13` (`nohz_full=3 rcu_nocbs=3`). |
| **WDOG1 soak** | `uptime 73.15 s` (passed 30 s and 60 s WDOG1 hardware windows, zero reset) via `0002-watchdog-imx2-wdt-ping-when-running.patch` + `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`. |
| **Network / SSH** | `SMSC LAN8710/LAN8720` (`irq=POLL`) attached; `FEC eth0 Link is Up - 100Mbps/Full - flow control off` (`324` IRQs in soak); MAC preserved via `fec.macaddr=`; `CPU_IDLE=n` eliminated `FEC_OPEN_1` freeze; Dropbear SSH live/responsive in `4.47 s` over `eth0`. |
| **Display (clean, no debug hooks)** | `imx-ipuv3` IPUv3H probed (IPU1+IPU2); `imx-drm` bound `imx-ipuv3-crtc.{2,3,6,7}` + `ldb`; `card0-LVDS-1` connected `800x480` (`303` IPU IRQs); `fb0` `imx-drmdrmfb` (`100x30` console); `pwm-backlight` brightness `5/5` (non-linear table); bring-up in `2.07 s`. |
| **PMIC (PFUZE100, I2C1 `0x08`)** | Full layer `2`, Metal layer `1`, FAB `0`, FIN `0`; LDO-bypass `1.25 V` active: `SW1AB=1.25V`, `SW1C=1.25V`, `vddarm=1.25V`, `vddsoc=1.25V`, `vddpu` disabled at `1.25V`, `SW2=3.3V`, `SW3A/B=1.5V`, `SW4=3.15V`, `SWBST=5.0V`, `VSNVS=3.0V`, `VREFDDR=0.75V`, `VGEN1/2=1.5V`, `VGEN3=2.5V`, `VGEN4=1.8V`, `VGEN5=3.0V`, `VGEN6=3.3V`. |
| **Storage / ZERO-FLASH** | eMMC `mmcblk0` (`008G30`, `7.28 GiB`, `p1`, `boot0 8MiB`, `boot1 8MiB`, `rpmb 4MiB`) enumerated read-only/unmounted; only `rootfs/devtmpfs/tmpfs/proc/sys/pstore` mounted (ZERO-FLASH intact). |
| **Security / buses / peripherals** | `CAAM` Era 4 (`RNG4 SH0/SH1`, `2` job rings, `prng-caam`), `SNVS` RTC `rtc0`, `ramoops` `0x100000@0x4ff00000` (`ecc: 0`), `USBH1` EHCI (`usb1`), `SerialMIDI0` (`/dev/snd/midiC0D0`), I2C0 codecs present (`0x10 AK4458VN`, `0x12 AK4452 #1`, `0x13 AK4452 #2`). |

### 2.1 Stage 5B Deferred-Probe Root Cause (`[OBSERVED-HW-LIVE]`)

Live `dmesg` at `t=12.66s..12.72s` (deferred-probe summary) exposed the remaining Stage 5B blockers:

- **`imx-sdma` missing (root cause):** `fsl-ssi-dai` for all 3 SSIs (`SSI1 0x02028000`, `SSI2 0x0202c000`, `SSI3 0x02030000`) deferred with `Failed to init PCM DMA`; `spi_imx` for all 3 ECSPIs (`ECSPI1 0x02008000`, `ECSPI2 0x02010000`, `ECSPI3 0x02018000`) deferred with `can't get the TX DMA channel!`. Both depend on SDMA DMA channels not being available because `CONFIG_IMX_SDMA` is not enabled and `sdma-imx6q.bin` is not bundled in the initramfs.
- **`anatop:tempmon` deferred (expected):** `imx_thermal: failed to register cpufreq cooling device` while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled (fixed `996 MHz` / `1.25 V` LDO-bypass policy).

**Stage 5B fix scope (next PR, claimed):** enable `CONFIG_IMX_SDMA` in `kernel/configs/sp16.config`, bundle `sdma-imx6q.bin` in `initramfs/` (and wire staging in `kernel/build.sh`), then verify ALSA Triple-SSI cards (`AK4458VN`/`AK4452`), `/dev/spidev*` (M1/M2 uCOM, `AD7147`, `DAC7811`), Prophet-6 `sp16-dsf-probe`, and RT Core-3 `cyclictest` latency on physical silicon. See [`DEV-GROUP-ROADMAP.md`](./DEV-GROUP-ROADMAP.md).

---

## 3. Complete Root-Cause & Fix Ledger (All 11 Real-Hardware Bugs, `e8da542` -> `41a3187` -> `e229c32`)

Every single issue below was uncovered on live SP-16 silicon (or QEMU regression check) and fixed cleanly in git without bypassing hardware safety invariants:

| # | Hardware Symptom | Verified Root Cause | Commit(s) | Exact Fix Implemented |
| :-: | :--- | :--- | :---: | :--- |
| **1** | `launch-kernel.sh` hung before `insmod` or hit USB `remount,ro` `EBUSY` / script abort | Writing raw bytes directly to `/dev/subucom_spi0.1` (`chardev` with SPI timer off) blocked indefinitely; `bootmenu 1.3.0` background flusher/watcher kept USB FDs open and exited with `TERM`/`HUP`; stock `eth0` remained up across handoff. | `5d18e50`, `e8da542`, `41a3187` | Skip raw `subucom_spi0.1` write on `-c` char device when no `$SP16_MUTE_TOOL` is active; `trap '' TERM HUP`; touch `$BOOTMENU_TMP_DIR/{flush.stop,runner.done}` and stop `bootmenu`/`run.sh`/`launcher.sh`/`httpd`/`nc`/`udhcpc`; run `ifconfig eth0 down` / `ip link set eth0 down` before `remount,ro`. |
| **2** | `kexec_ram.ko` panicked on `alloc_page()` / `free_page()` inside stock `3.0.101` | Out-of-tree `stock-kbuild` `contig_page_data` struct layout/offset diverged from stock `3.0.101` `vmlinux`, corrupting page allocation/freeing. | `e1c6b4f` | Replaced `alloc_page()`/`__free_page()` in [`loader/kexec_ram.c`](../loader/kexec_ram.c) with stock `vmlinux`-exported `__get_free_pages(GFP_KERNEL | __GFP_ZERO, order)` and `free_pages()`. |
| **3** | Cache corruption / stall during `kexec_ram` Ring-0 teardown | `outer_disable()` ran in the wrong order relative to `cpu_v7_proc_fin`, and calling `g_proc_fin_fn()` from C risked touching stack/DDR after cache disable. | `cdb979e`, `41a3187` | Removed C `g_proc_fin_fn()`, ordered `setup_mm_for_reboot(0)` -> `v7_flush_kern_cache_all()` -> `outer_flush_all()` -> `outer_disable()` -> `PL310` `INTR_CLEAR`, and moved stackless ARMv7 `DCCISW` + `SCTLR.M|C|I=0` into [`stub/kexec_trampoline.S`](../stub/kexec_trampoline.S) (plus Band 1 Cyan `0x07FF` diagnostic fill). |
| **4** | Wrong physical addresses passed to stub (`0x60000000` range instead of `0x10000000`) | `stock-kbuild` `PLAT_PHYS_OFFSET` defaulted to `0x60000000` instead of SP-16's `VMSPLIT_2G` (`PAGE_OFFSET=0x80000000`, `PHYS_OFFSET=0x10000000`). | `41a3187` | Added explicit `sp16_va_to_phys()` (`(va - 0x80000000UL) + 0x10000000UL`) in [`loader/kexec_ram.c`](../loader/kexec_ram.c). |
| **5** | Appended/staged DTB overwritten by `zImage` decompression & fatal `ioremap` failure | Placing `dtb_dst` immediately after `image_aligned` exposed the DTB to `zImage` `.bss` zeroing; `ioremap(0x4FFFF000)` returning `NULL` aborted handoff unnecessarily. | `41a3187` | Added `SP16_ZIMAGE_BSS_PAD_BYTES` (`0x00400000U`, `+4 MiB`) before `dtb_dst` in [`loader/kexec_ram.c`](../loader/kexec_ram.c); made `sp16_write_ramoops_marker()` non-fatal if `ioremap` returns `NULL`. |
| **6** | Random freezes / spurious IRQs / secondary-CPU lockups after jump into `6.12` | Stock `3.0.101` left `FEC0`, `USBH1`/`USB_OTG`, `SDMA`, `GPC IMR1..4`, `GPT1`, `GICD`/`GICC`, `SRC`/`SCU`, `CCM_CLPCR`, `PL310` interrupts, and Cortex-A9 `ACTLR` bits active across handoff. | `41a3187` | Added CCGR-guarded Ring-0 MMIO quiesce in `sp16_quiesce_silicon_pre_mm()` (`FEC0` ECR reset, `USBH1`/`USB_OTG` `USBCMD` halt, `SDMA` reset, `GPC IMR1..4=0xFFFFFFFF`, `GPT1` off, full `GICD`/`GICC` `IAR->EOIR` drain, `SRC_SCR` core1..3 disable + `GPR3..8=0`, `SCU` invalidate, `CCM_CLPCR=0x79`, `PL310` `L2X0_INTR_CLEAR=0x1FF`) plus MMU-off `ACTLR` clear (`bic 0x4F`) and `SCU_CTRL=0` (`0x00A00000`) in [`stub/kexec_trampoline.S`](../stub/kexec_trampoline.S). |
| **7** | Mainline `6.12` booted with stock Pioneer U-Boot cmdline (`root=/dev/mtdblock5 video=mxcfb0 ip=none`) | `CONFIG_ARM_ATAG_DTB_COMPAT=y` read stale U-Boot ATAGs when `r2` was non-zero or fell back to stock ATAGs; `atags_addr` defaulted non-zero in older flows. | `41a3187` | Set `# CONFIG_ARM_ATAG_DTB_COMPAT is not set` in [`kernel/configs/sp16.config`](../kernel/configs/sp16.config), set `r2_val = 0U` when `!have_dtb` in `loader/kexec_ram.c`, and passed `atags_addr=0` in `launch-kernel.sh` so patched DTB `/chosen/bootargs` is authoritative. |
| **8** | `imx-pgc-power-domain.1` (`pd_pu`) + `imx6q-cpufreq` brownout freeze | On real SP-16 `PFUZE100` LDO-bypass (`SW1AB=1.25V`, `SW1C=1.25V`, `vddpu=disabled`), `gpc.c` iterated `power-domain@1` (`for_each_child_of_node_scoped` ignoring `status="disabled"`) and `cpufreq` attempted illegal OPPs/`pu-supply` scaling. | `41a3187` | Locked `sw1ab`, `sw1c`, and `reg_pu` (`regulator-allow-bypass`) to `1250000 uV`; added `/delete-node/ power-domain@1` under `&gpc/pgc`; disabled `&gpu_3d`, `&gpu_2d`, `&gpu_vg`, and `&vpu` until Stage 5A; capped `&cpu0` at `996 MHz` with `/delete-property/ pu-supply`; set `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`. |
| **9** | **`FEC_OPEN_1: clk_enable` hard freeze** when `initramfs/init` brought `eth0` up | `vmlinux` ARMv7 disassembly proved `fec_probe()` gated off `PLL6_ENET`; then `fec_enet_open()` called `clk_prepare_enable()` -> `clk_pllv3_wait_lock()` -> `usleep_range()`. Entering **`cpuidle-imx6q` `WAIT_UNCLOCKED`** with dirty `CCM_CLPCR[31:2]` permanently trapped `CPU0` inside `WFI`. | `41a3187` | Disabled `cpuidle` completely (`# CONFIG_CPU_IDLE is not set`), normalized `CCM_CLPCR=0x79` in `kexec_ram.c`, moved PHY reset to `ethphy1` `reset-gpios = <&gpio2 14 GPIO_ACTIVE_LOW>` (`10000`/`1000 us`, `PHY_POLL`), added `SP16_NET_CARRIER` + `6 s` carrier wait in `initramfs/init`, and forwarded `fec.macaddr=` from stock `eth0/address` in `launch-kernel.sh`. |
| **10** | `WDOG1` (`imx2_wdt`) reset the unit ~30 s after boot despite `timeout-sec = <60>` | When `WDOG1` is already running from `kexec_ram.ko` (`30 s` / `60 s`), `imx2_wdt_probe()` updated `WCR.WT` without issuing a `WSR` service ping, so i.MX6Q hardware did not reload the live down-counter. | `41a3187` | Added [`kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch`](../kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch) (`imx2_wdt_ping(wdog)` inside `imx2_wdt_is_running()`) + `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` + fixed `kernel/build.sh` patch-loop caching bug. |
| **11** | `CWX4352` LVDS0 clock routing on `TO1.5` & QEMU `sabrelite` headless boot regression | `TO1.5` `imx-drm` LVDS0 requires `IMX6QDL_CLK_LDB_DI0_SEL -> IMX6QDL_CLK_PLL5_VIDEO_DIV`; adding `drm` framebuffer emulation broke headless QEMU `sabrelite` smoke unless disabled on QEMU cmdline. | `41a3187`, `e229c32` | Added `IMX6QDL_CLK_LDB_DI0_SEL -> IMX6QDL_CLK_PLL5_VIDEO_DIV` in `imx6q-toraiz-sp16.dts`; updated `tests/qemu-smoke.sh` to pass `drm_kms_helper.fbdev_emulation=0` (4-core SMP QEMU boot certified in `2.09 s`, `exit 0`). |

---

## 4. Open / Pending HIL Verification Checklist

The following items remain for the next physical SP-16 HIL boot(s):

1. **[OBSERVED-HW-LIVE] Live Interactive SSH (`ssh root@${SP16_IP}`):** Dropbear SSH was live and responsive over `eth0` in `4.47 s` on the PR #11 production build (see Section 2). **Follow-up:** re-confirm on any future image that bundles the intended `authorized_keys`/host key policy.
2. **[OBSERVED-HW-LIVE] Live 4-Core SMP Bring-Up (`/sys/devices/system/cpu/online`):** Confirmed `0-3` (`nproc=4`) with `nohz_full=3 rcu_nocbs=3` and `CPU3=13` `twd` ticks during a 60 s soak (`Err: 0`).
3. **[OBSERVED-HW-LIVE] Clean `imx-drm` / `CWX4352` 800x480 Display (No Debug Hooks):** Confirmed clean bring-up in `2.07 s` (`imx-ipuv3` IPU1+IPU2, `imx-drm` + `ldb`, `card0-LVDS-1` `800x480`, `fb0` `imx-drmdrmfb`, `pwm-backlight 5/5`).
4. **Post-Reset `ramoops` Window Note (`0x4FF00000` vs. `0x4F000000..0x4FEFFFFF`) `[OBSERVED-HW-LIVE]`:** Stock Pioneer `U-Boot 2009.08` relocates over `0x4FF00000` during a warm `WDOG1` reset, overwriting `0x4FF00000..0x4FFFFFFF` before stock `3.0.101` boots. If post-warm-reset `pstore`/`ramoops` survival across U-Boot is needed in a future wave, evaluate `0x4F000000..0x4FEFFFFF` (above stock `3.0.101` `MemTotal`, below U-Boot relocation).
5. **Stage 5A `pd_pu` / `etnaviv` GPU Bring-Up Requirement `[PENDING-HIL-VERIFICATION]`:** Before re-enabling `power-domain@1` (`pd_pu`), `&gpu_3d`, `&gpu_2d`, `&gpu_vg`, or `&vpu`, initialize `VDD_PU` in **`LDO_FET_FULL_ON` (`0x1F`) bypass mode at `1.25 V`** fed from `PFUZE100` `SW1C` so GPC power-gating never browns out the `PU` domain.
6. **Stage 5B SDMA + ALSA/SPI Bring-Up `[PENDING-HIL-VERIFICATION]` (next claimed PR):** Enable `CONFIG_IMX_SDMA` and bundle `sdma-imx6q.bin` in `initramfs/` (wire via `kernel/build.sh`) to resolve deferred probes (`fsl-ssi-dai` `Failed to init PCM DMA` on SSI1..3; `spi_imx` `can't get the TX DMA channel!` on ECSPI1..3). Then verify ALSA Triple-SSI cards (`AK4458VN`/`AK4452`), `/dev/spidev*` (`M1`/`M2` uCOM, `AD7147`, `DAC7811`), Prophet-6 `sp16-dsf-probe` (`ERR-11` pin `133 = 0`, `RED-09` slave-first teardown), `sp16-rt-tune` (Core 1 `0x2` `ssi`/`sdma` affinity), and `cyclictest p99 < 150 us` on Core 3 (`nohz_full=3 rcu_nocbs=3`).
7. **`tempmon` / Thermal Policy `[PENDING-HIL-VERIFICATION]`:** `anatop:tempmon` defers with `imx_thermal: failed to register cpufreq cooling device` while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled; define a safe cooling strategy compatible with fixed `996 MHz` / `1.25 V` LDO-bypass (no cpufreq OPP scaling).

---

## 5. Zero-UART Early-Boot Debugging Recipe (`0x18000000` Virtual-UART)

Because production SP-16 PCBs have no exposed UART header, early kernel and `/init` stalls before SSH are invisible unless rendered to the live `IPUv3` scanout framebuffer (`fb0` physical address `0x18000000` handed off from stock `3.0.101` as `sp16_fb_paddr=0x18000000`).

> [!IMPORTANT]
> **Critical ARMv7 Cache Lesson:** Writing pixels to `0x18000000` with normal cacheable writes (`ioremap` / `mmap` / cached RAM) stays trapped inside Cortex-A9 **L1 D-cache + PL310 L2 cache** if the CPU freezes before eviction — leaving the LCD blank or showing stale bands. Always either map `0x18000000` non-cacheable / `writecombine` (`pgprot_writecombine`), OR explicitly clean L1 (`DCCMVAC`) + `dsb()` + `PL310` L2 (`L2X0_CLEAN_LINE_PA`) after every glyph/line flush.

### Minimal Hardware-Safe Virtual-UART Pattern (Temporary Local Debug Only)
1. **Reserve or Map `sp16_fb_paddr` (`0x18000000`, `800x480` RGB565, `768,000 B`):**
   - Pass `sp16_fb_paddr=0x18000000` (forwarded automatically by `launch-kernel.sh` via `sp16-fb-postcode --query-paddr --pan-reset`).
2. **Render an 8x8 Bitmap Font Directly to Physical `0x18000000`:**
   - Map `0x18000000` in early `printk`/console hook or userspace `/dev/mem` (`O_RDWR | O_SYNC` only in temporary local debug builds — **never commit** temporary `/dev/mem` console hacks to `main`).
   - Use `RGB565` high-contrast colors (`0xFFFF` white on `0x0000` black) with explicit `dsb()` / cache-line clean (`L1 + L2`) after every line so even a hard silicon lockup at the very next instruction (like `FEC_OPEN_1: clk_enable`) stays visible on the physical LCD until `WDOG1` resets the unit.
3. **Always Pair with `SP16_WDT_TIMEOUT_SEC=60`:**
   - `WDOG1` guarantees automatic recovery to unmodified stock `v1.60` within `60 s` whenever a debug kernel hangs.

---

## 6. Clean-Room & Host/QEMU Verification Ledger (`e229c32`)

| Verification Gate | Command (WSL2 `ulimit -c 0`) | Verified Result |
| :--- | :--- | :--- |
| **Clean-Room (`INV-FW-03`)** | `python3 tools/check-cleanroom.py --root .` | `clean-room OK (.)` (`exit 0`) |
| **Markdown Links** | `python3 tools/check-markdown-links.py --root .` | `0` broken or out-of-root links (`exit 0`) |
| **Changelog Gate** | `python3 tools/changelog.py --check "$(cat VERSION)"` | `exit 0` (`VERSION = 1.0.0`) |
| **Full Automated Test Suite** | `sh tests/run-all.sh` | **`97/97 OK`** (`0` skipped, `0` failures) |
| **QEMU 4-Core SMP Smoke** | `sh tests/qemu-smoke.sh` | `PASS` (`2.09 s`, `SP16_CPUS_ONLINE: 0-3` .. `SP16_QEMU_SMOKE_PASS`) |

### 6.1 QEMU / Collaborator Reproduction Note (`-kernel` + `-dtb` contract)

- `kernel/configs/sp16.config` intentionally keeps `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`, so Linux `6.12` ignores QEMU `-append` delivered via ATAGs. Passing `-kernel zImage-sp16-dtb -append ...` without `-dtb` can therefore miss `sp16_qemu_smoke=1` and time out.
- `tests/qemu-smoke.sh --image zImage-sp16-dtb` handles this automatically: it inspects the ARM zImage header (`0x016F2818`, `_start`/`_edata`) and appended FDT (`0xD00DFEED`), splits into a raw `zImage` + `sp16.dtb` in a temporary directory, and runs `qemu-system-arm -M sabrelite ... -kernel <zImage> -dtb <sp16.dtb> -append ...` (passes in ~2 s).
- Manual QEMU rule: always pass an unappended `zImage` plus `-dtb imx6q-toraiz-sp16.dtb`; do **not** pass appended `zImage-sp16-dtb` alone with `-append`.
