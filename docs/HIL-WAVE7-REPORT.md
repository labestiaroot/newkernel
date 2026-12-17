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
clean_room_policy: "INV-FW-03"
---

# Wave 7A/7B Physical SP-16 HIL Report & Collaborator Handoff (`Tristantinus` & `hdslave`)

> **Target Hardware:** Pioneer DJ TORAIZ SP-16 (`DWX3864 MAIN ASSY`, NXP `MCIMX6Q5EYM10AD` i.MX6Quad Silicon Rev 1.5 / TO1.5, `1 GiB` DDR3 `0x10000000..0x4FFFFFFF`)  
> **Code Baseline:** `41a3187` (Wave 7B silicon fixes) + `e229c32` (Wave 7B forensic test certification, **`97/97 OK`**)  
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

### What Works Today vs. What Awaits the Next Single HIL Boot

| Scope / Milestone | Status | Grounding Tag | Details |
| :--- | :--- | :---: | :--- |
| **Stock `3.0.101` `bootmenu 1.3.0` Handoff** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `launch-kernel.sh` detaches `$LOG_RUN` to `/dev/console`, stops `bootmenu` (`flush.stop`/`runner.done`), quiesces `eth0`, remounts `/mnt/emmc` and USB stick `ro`, offlines `cpu1..3`, and loads `kexec_ram.ko`. |
| **Ring-0 Quiesce & 1:1 MMU-Off Trampoline** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | `kexec_ram.c` + `stub/kexec_trampoline.S` cleanly hand off from stock `3.0.101` (`VMSPLIT_2G`) into `6.12.120-sp16` without `PL310`/DMA/GIC/ATAG hangs. |
| **Mainline `6.12.120-sp16` Kernel & Core Silicon** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | Boots on `i.MX6Q` rev `1.5`, `PFUZE100` LDO-bypass (`1.25 V`), `8 GB` eMMC, `CAAM`, `SNVS RTC`, `USBH1`, `I2C1/2`, `Triple-SSI`, `LAN8720A-CP` PHY probe, `CWX4352` LVDS `800x480`, and `ramoops`. |
| **Userspace `/init` & Virtual-UART Bring-Up** | **Verified on Physical SP-16** | `[OBSERVED-HW-LIVE]` | Reached `Run /init as init process` -> `SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up` on live `800x480` LCD, plus Tux + Band 4 Yellow + Band 5 Green on earlier probe run. |
| **`CPU_IDLE=n` + `ethphy1` Reset + `imx2_wdt` Ping** | **Implemented & QEMU/Host Certified (`97/97 OK`)** | `[OBSERVED-CODE-VERIFIED]` / `[PENDING-HIL-VERIFICATION]` | Root-caused the `FEC_OPEN_1: clk_enable` hard freeze via `vmlinux` disassembly; fixed in `41a3187` and certified in `e229c32` (`97/97 OK`, QEMU 4-core SMP boot in `2.09 s`). **Awaiting next single HIL boot** to certify live `ssh root@${SP16_IP}` + 4-core SMP. |
| **Triple-SSI Audio (`AK4458`/`AK4452`/`AK5386`) & `cyclictest`** | **Host/DTS Certified (`97/97 OK`)** | `[PENDING-HIL-VERIFICATION]` | DTS/ASoC/IRQ-affinity/`sp16-dsf-probe` certified on host; awaits live ALSA loopback & `cyclictest p99 < 150 us` on Core 3 after SSH is open. |

---

## 2. Verified Live Physical Silicon Telemetry (`[OBSERVED-HW-LIVE]`)

The following observations were captured directly from the physical TORAIZ SP-16 `800x480` LCD during Wave 7A/7B zero-UART HIL boots (using the L1+L2-flushed RGB565 Virtual-UART technique described in Section 5):

- **SoC & L2 Cache:** `i.MX6Q silicon rev 1.5 (TO1.5)`, ARM `L2C-310` `16-way 1024 kB` (`CACHE_ID 0x410000c7`, `AUX_CTRL 0x76470001`).
- **PMIC (`PFUZE100` on `i2c-1 @ 0x08`):** `Full layer: 2, Metal layer: 1, FAB: 0, FIN: 0`, operating in **LDO-bypass mode** with `SW1AB = 1.25 V`, `SW1C = 1.25 V`, and `vddpu = disabled`.
- **Internal Storage (`uSDHC3`):** `8 GB` eMMC `mmcblk0: mmc0:0001 008G30 7.28 GiB` exposing `p1`, `boot0`, `boot1`, and `rpmb` (`gpmi` NAND remains disabled and `!CONFIG_MTD` per `ZERO-FLASH`).
- **Security, Clocks & Buses:** `CAAM Era 4` (`RNG4 SH0/SH1`, `2 job rings`), `SNVS RTC` (`rtc0`), `USBH1 EHCI` (`ci_hdrc.0`), `I2C1` / `I2C2`, and `Triple-SSI` (`2028000.ssi`, `202c000.ssi`, `2030000.ssi`).
- **Ethernet (`IC2602 LAN8720A-CP`):** Detected as `SMSC LAN8710/LAN8720` at `PHYAD=1` (`of_mdiobus_register err=0`, `eth0: registered PHC device 0`).
- **Display & Reserved Memory:** `ramoops` reserved memory registered; `imx-drm` + `panel-lvds` (`CWX4352` `800x480` RGB565) + `pwm-backlight` rendered Tux, Band `4` Yellow (`SP16_ZERO_FLASH_OK`), and Band `5` Green (`SP16_SSH_READY`) on real LCD.
- **Userspace Execution (`L1+L2` Virtual-UART Boot):** Reached `Run /init as init process` -> `SP16_ZERO_FLASH_OK` -> `INIT_S1: lo up` -> `INIT_S2: eth0 up` directly on physical SP-16 hardware.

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

## 4. Open / Pending HIL Verification Checklist (`[PENDING-HIL-VERIFICATION]`)

The following items are **ready on `41a3187` / `e229c32`** and await live on-device verification by **Tristantinus**, **hdslave**, or the next bench run:

1. **Live Interactive SSH (`ssh root@${SP16_IP}`):**
   - Build clean production artifacts (`kexec_ram.ko` + `zImage-sp16-dtb` with your static `busybox`, `dropbear`, and `authorized_keys`), boot via `bootmenu 1.3.0`, observe Band `5` Green (`0x07E0`), and verify `ssh -i "${SP16_SSH_KEY}" -o IdentitiesOnly=yes "root@${SP16_IP}"` succeeds in `<= 15 s`.
2. **Live 4-Core SMP Bring-Up (`/sys/devices/system/cpu/online`):**
   - Confirm `cat /sys/devices/system/cpu/online` reports `0-3` (`nproc == 4`) on real silicon after `kexec_ram.ko` clears `SRC_SCR` + `SCU` + `ACTLR`.
   - **Known Safe Fallback:** If secondary core wakeup on physical `i.MX6Q` requires `SCU_PM_NORMAL` synchronization from `headsmp.S`, pass `maxcpus=1` via `SP16_CMDLINE` in `launch-kernel.sh` as a zero-rebuild single-core fallback while diagnosing `SRC_GPR1..8`.
3. **Live `imx-drm` / `CWX4352` 800x480 Display Without Virtual-UART Hooks:**
   - Verify clean production `41a3187` `zImage-sp16-dtb` paints Tux + Bands `0..5` cleanly on the physical `CWX4352` panel with zero virtual-UART debug patches.
4. **Post-Reset `ramoops` Window Note (`0x4FF00000` vs. `0x4F000000..0x4FEFFFFF`):**
   - `[OBSERVED-HW-LIVE]` Stock Pioneer `U-Boot 2009.08` relocates over `0x4FF00000` during a warm `WDOG1` reset, overwriting `0x4FF00000..0x4FFFFFFF` before stock `3.0.101` boots.
   - **Candidate Untouched Window:** If post-warm-reset `pstore`/`ramoops` survival across U-Boot is needed in a future wave, evaluate `0x4F000000..0x4FEFFFFF` (above stock `3.0.101` `MemTotal` and below U-Boot's relocation region).
5. **Stage 5A `pd_pu` / `etnaviv` GPU Bring-Up Requirement:**
   - Before re-enabling `power-domain@1` (`pd_pu`), `&gpu_3d`, `&gpu_2d`, `&gpu_vg`, or `&vpu` in Stage 5A, firmware/DT must initialize `VDD_PU` in **`LDO_FET_FULL_ON` (`0x1F`) bypass mode at `1.25 V`** fed from `PFUZE100` `SW1C` so GPC power-gating never browns out the `PU` domain.
6. **Live Triple-SSI Audio, `sp16-dsf-probe`, `sp16-rt-tune` & `cyclictest`:**
   - Once SSH is live, verify `AK4458VN` (`SSI1`), `AK4452`/`AK5386VT` (`SSI2`/`SSI3`), `sp16-dsf-probe` (`ERR-11` pin `133 = 0`, `RED-09` slave-first teardown), `sp16-rt-tune` (Core 1 `0x2` `ssi`/`sdma` affinity), and `cyclictest p99 < 150 us` on Core 3 (`nohz_full=3 rcu_nocbs=3`).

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
