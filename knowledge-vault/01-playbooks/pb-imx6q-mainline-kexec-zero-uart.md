---
id: pb-imx6q-mainline-kexec-zero-uart
title: "i.MX6Q Zero-UART Silicon Kexec Handoff & Virtual-UART Playbook"
type: playbook
date: "2026-12-17"
status: active
tags:
  - sp16
  - imx6q
  - kexec
  - zero-uart
  - virtual-uart
  - mmio-quiesce
  - ldo-bypass
  - pl310
aliases:
  - pb-imx6q-mainline-kexec-zero-uart
---

# i.MX6Q Zero-UART Silicon Kexec Handoff & Virtual-UART Playbook

> **Vault Index:** [`_index.md`](../_index.md) ([[_index]]) · **Companion Playbook:** [`pb-imx6q-mainline-kexec-bringup.md`](./pb-imx6q-mainline-kexec-bringup.md) ([[pb-imx6q-mainline-kexec-bringup]])  
> **Wave 7 HIL Report & Postmortem:** [`HIL-WAVE7-REPORT.md`](../../docs/HIL-WAVE7-REPORT.md) · [`pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md`](../02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md) ([[02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle]])  
> **Compliance:** `INV-FW-03` Clean-Room (`0` RFC 1918 IPs, `0` host paths, `0` real MACs, `0` `dm-crypt` material)

This playbook documents the Wave 7B physical-silicon handoff rules (`41a3187` / `e229c32`) verified on real Pioneer DJ TORAIZ SP-16 (`i.MX6Q` TO1.5) hardware, plus the Zero-UART `0x18000000` Virtual-UART diagnostic pattern.

---

## 1. Stock `3.0.101` Pre-Handoff Quiesce Rules (`launch-kernel.sh` + `kexec_ram.ko`)

1. **Non-Blocking `/dev/subucom_spi0.1` & `bootmenu 1.3.0` Teardown (`bootmenu-app/launch-kernel.sh`):**
   - Never write raw bytes directly to `/dev/subucom_spi0.1` (`-c` char device) when no `$SP16_MUTE_TOOL` is supplied; raw writes block indefinitely if the SPI timer is stopped (`e8da542`).
   - Install `trap '' TERM HUP` before killing daemons so `bootmenu`/`run.sh` exit traps do not abort `launch-kernel.sh`.
   - Touch `$BOOTMENU_TMP_DIR/flush.stop` and `$BOOTMENU_TMP_DIR/runner.done`, terminate `EP085_Main_R` strictly via `SIGTERM` (never `SIGKILL`), stop `bootmenu`/`run.sh`/`launcher.sh`/`httpd`/`nc`/`udhcpc`, and execute `ifconfig eth0 down` / `ip link set eth0 down` before `mount -o remount,ro`.
2. **Stock `3.0.101` Allocator & `VMSPLIT_2G` Translation (`loader/kexec_ram.c`):**
   - Use stock `vmlinux`-exported `__get_free_pages(GFP_KERNEL | __GFP_ZERO, order)` / `free_pages()` instead of `alloc_page()` / `__free_page()` (`contig_page_data` layout mismatch in `stock-kbuild`, `e1c6b4f`).
   - Translate kernel virtual addresses explicitly via `sp16_va_to_phys()`: `((va - 0x80000000UL) + 0x10000000UL)` (`VMSPLIT_2G`), overriding `stock-kbuild`'s `0x60000000` `PLAT_PHYS_OFFSET`.
   - Pad `dtb_dst` by `SP16_ZIMAGE_BSS_PAD_BYTES` (`0x00400000U`, `+4 MiB`) after `image_aligned` so `zImage` decompression `.bss` zeroing cannot overwrite the staged DTB.
   - Treat `ioremap(0x4FFFF000)` `NULL` in `sp16_write_ramoops_marker()` as non-fatal.
3. **CCGR-Guarded Ring-0 MMIO Quiesce & Stackless Trampoline (`loader/kexec_ram.c` + `stub/kexec_trampoline.S`):**
   - Check `CCM_CCGR*` clock gates before touching peripheral MMIO (`FEC0` `ECR=1` reset, `USBH1`/`USB_OTG` `USBCMD` halt, `SDMA` reset, `GPT1` stop/clear), mask `GPC IMR1..4=0xFFFFFFFF`, drain `GICD`/`GICC` (`IAR -> EOIR`), disable `SRC_SCR` secondary cores + clear `GPR3..8`, invalidate `SCU` tags, and reset `CCM_CLPCR = 0x79`.
   - Run `setup_mm_for_reboot(0)` -> `v7_flush_kern_cache_all()` -> `outer_flush_all()` -> `outer_disable()` -> `PL310 L2X0_INTR_CLEAR = 0x1FF`, then enter [`stub/kexec_trampoline.S`](../../stub/kexec_trampoline.S) to execute `DCCISW`, clear `SCTLR.M|C|I`, sanitize `ACTLR` (`bic #0x4F`), clear `SCU_CTRL` bit 0 (`0x00A00000`), paint Band `1` Cyan (`0x07FF`), and jump with `r2_val = 0U` when `!have_dtb` (`atags_addr=0`, `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`).

---

## 2. Mainline `6.12.120-sp16` Silicon Bring-Up Constraints

1. **PFUZE100 LDO-Bypass Rails & `pd_pu` Gating:**
   - Real SP-16 units run `PFUZE100` in LDO-bypass (`SW1AB = 1.25 V`, `SW1C = 1.25 V`, `vddpu = disabled`). Lock `sw1ab`, `sw1c`, and `reg_pu` (`regulator-allow-bypass`) to `1250000 uV`, delete `power-domain@1` (`pd_pu`) under `&gpc/pgc`, disable `&gpu_3d`/`&gpu_2d`/`&gpu_vg`/`&vpu`, cap `&cpu0` at `996 MHz` without `pu-supply`, and keep `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`.
2. **`CPU_IDLE=n` + `FEC0` `LAN8720A-CP` + `imx2_wdt` Ping:**
   - Keep `# CONFIG_CPU_IDLE is not set` so `fec_enet_open()` -> `clk_pllv3_wait_lock()` -> `usleep_range()` never hits `cpuidle-imx6q` `WAIT_UNCLOCKED`.
   - Wire `ethphy1` `reset-gpios = <&gpio2 14 GPIO_ACTIVE_LOW>` (`10000`/`1000 us`, `PHY_POLL`) and forward stock `eth0/address` via `fec.macaddr=`.
   - Keep `0002-watchdog-imx2-wdt-ping-when-running.patch` in `kernel/patches/series` so running `WDOG1` reloads its live `60 s` counter at probe time.

---

## 3. Zero-UART `0x18000000` Virtual-UART Debugging Recipe

When debugging early-boot or pre-SSH hangs with the SP-16 chassis closed:

1. Forward `sp16_fb_paddr=0x18000000` (`800x480` RGB565, `1600 B/line`, `768,000 B`).
2. Render 8x8 ASCII glyphs directly into the `0x18000000` scanout buffer using `pgprot_writecombine` / `O_SYNC` or explicit ARMv7 **L1 (`DCCMVAC`) + `dsb()` + PL310 L2 (`L2X0_CLEAN_LINE_PA`)** cache flushes after each printed line.
3. Pair every experimental USB stick run with `SP16_WDT_TIMEOUT_SEC=60` so `WDOG1` recovers the unit automatically on hang.
4. Keep temporary Virtual-UART debug instrumentation strictly out of committed production branches.
