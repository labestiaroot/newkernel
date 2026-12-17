---
id: pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle
title: "Postmortem: Wave 7 Real-Silicon HIL (LDO-Bypass, FEC cpuidle Freeze, Ring-0 MMIO & WDOG1)"
type: postmortem
date: "2026-12-17"
status: active
resolution: "Resolved & Proven [OBSERVED-HW-LIVE] on physical SP-16 (PR #11 181317d, 10/10 CI green)"
tags:
  - sp16
  - postmortem
  - hil
  - imx6q
  - ldo-bypass
  - pfuzu100
  - fec
  - cpuidle
  - imx2-wdt
  - vmsplit-2g
  - imx-sdma
aliases:
  - pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle
proposedGates: [GATE-W7B-HIL-LIVE-PROOF, GATE-S5B-IMX-SDMA-DMA]
---

# Postmortem: Wave 7 Real-Silicon HIL (`LDO-Bypass`, `FEC cpuidle`, Ring-0 MMIO & `WDOG1`)

> **Vault Index:** [`_index.md`](../_index.md) ([[_index]]) · **Playbook:** [`pb-imx6q-mainline-kexec-zero-uart.md`](../01-playbooks/pb-imx6q-mainline-kexec-zero-uart.md) ([[01-playbooks/pb-imx6q-mainline-kexec-zero-uart]])  
> **Full Wave 7 HIL Chronicle:** [`HIL-WAVE7-REPORT.md`](../../docs/HIL-WAVE7-REPORT.md)  
> **Compliance:** `INV-FW-03` Clean-Room (`0` RFC 1918 IPs, `0` host paths, `0` real MACs, `0` `dm-crypt` material)

**Resolution:** Resolved & Proven `[OBSERVED-HW-LIVE]` on physical SP-16 (PR #11 `181317d`, `10/10` CI green). Production boot (`6.12.120-sp16 #22`, `sp16_ip=${SP16_IP}/24 nohz_full=3 rcu_nocbs=3 fec.macaddr=<SCRUBBED_MAC>`) proved: 4-core SMP `0-3` (`CPU3=13` `twd` ticks/60 s, `Err:0`), WDOG1 soak `73.15 s` (no reset), Dropbear SSH live `4.47 s`, clean `imx-drm`/`CWX4352`/`pwm-backlight 5/5`, PFUZE100 1.25 V LDO-bypass rails, I2C0 codecs (`0x10/0x12/0x13`), CAAM/SNVS/USBH1/SerialMIDI0, eMMC read-only (ZERO-FLASH intact).

**Tracked gates:**
- `GATE-W7B-HIL-LIVE-PROOF` (passed) — Physical SP-16 PR #11 boot proves 4-core SMP, WDOG1 73.15s soak, SSH 4.47s, clean imx-drm/CWX4352/backlight 5/5, PFUZE100 1.25V LDO-bypass rails, I2C0 codecs, ZERO-FLASH intact.
- `GATE-S5B-IMX-SDMA-DMA` (pending) — Enable `CONFIG_IMX_SDMA` and bundle `sdma-imx6q.bin` in initramfs; verify SSI1..3/ECSPI1..3 DMA probes clear and ALSA/spidev/sp16-dsf-probe/cyclictest pass on physical SP-16.

This postmortem records the 11 real-hardware failures uncovered during Wave 7A/7B on-device SP-16 (`i.MX6Q` TO1.5) HIL bring-up (`e8da542` -> `41a3187` -> `e229c32`) so future `newkernel` and Stage 5A (`etnaviv`) evolutions never regress them.

---

## 1. Critical Silicon Failure #1: `FEC_OPEN_1: clk_enable` Hard Freeze (`cpuidle-imx6q` + `PLL6_ENET`)

- **Symptom:** Mainline `6.12.120-sp16` booted cleanly through `/init` (`SP16_ZERO_FLASH_OK`, `INIT_S1: lo up`) and froze dead inside `INIT_S2: eth0 up` right at `FEC_OPEN_1: clk_enable`.
- **Root Cause (Proved via `vmlinux` ARMv7 Disassembly):**
  1. `fec_probe()` succeeded (`SMSC LAN8710/LAN8720` `PHYAD=1`, `of_mdiobus_register err=0`), then turned off `PLL6_ENET` (`ENET_REF`) until interface open.
  2. When `/init` ran `ip link set eth0 up`, `fec_enet_open()` called `clk_prepare_enable()` -> `clk_pllv3_wait_lock()` -> `usleep_range()`.
  3. Sleeping inside `usleep_range()` caused `CPU0` to enter **`cpuidle-imx6q` `WAIT_UNCLOCKED` (`WFI`)** while `CCM_CLPCR[31:2]` still held dirty low-power state across kexec, trapping `CPU0` permanently.
- **Resolution (`41a3187`):**
  1. Set `# CONFIG_CPU_IDLE is not set` in [`kernel/configs/sp16.config`](../../kernel/configs/sp16.config) (also required for deterministic `NO_HZ_FULL` RT audio).
  2. Reset `CCM_CLPCR = 0x00000079U` (`SP16_CCM_CLPCR_SAFE_RUN`) in [`loader/kexec_ram.c`](../../loader/kexec_ram.c).
  3. Moved PHY reset to `ethphy1` `reset-gpios = <&gpio2 14 GPIO_ACTIVE_LOW>` (`10000`/`1000 us`, `PHY_POLL`), added `6 s` carrier polling + `SP16_NET_CARRIER` in [`initramfs/init`](../../initramfs/init), and forwarded stock `eth0/address` via `fec.macaddr=` in [`bootmenu-app/launch-kernel.sh`](../../bootmenu-app/launch-kernel.sh).

---

## 2. Critical Silicon Failure #2: `PFUZE100` LDO-Bypass Brownout (`pd_pu` + `imx6q-cpufreq`)

- **Symptom:** Boot stalled during early regulator/power-domain/cpufreq initialization on real SP-16 hardware.
- **Root Cause (`[OBSERVED-HW-LIVE]`):** Real SP-16 `PFUZE100` (`i2c-1 @ 0x08`, `Full layer: 2, Metal layer: 1`) runs in **LDO-bypass mode** with `SW1AB = 1.25 V`, `SW1C = 1.25 V`, and `vddpu = disabled`. Mainline `drivers/pmdomain/imx/gpc.c` iterates `&gpc/pgc` children using `for_each_child_of_node_scoped()` (ignoring `status = "disabled"`), toggling `pd_pu` (`power-domain@1`) against a disabled `VDD_PU` LDO; meanwhile `imx6q-cpufreq` attempted illegal OPPs (`1200 MHz`) and `pu-supply` voltage scaling.
- **Resolution (`41a3187`):**
  1. Constrained `sw1ab`, `sw1c`, and `reg_pu` (`regulator-allow-bypass`) to `1250000 uV` in [`kernel/dts/imx6q-toraiz-sp16.dts`](../../kernel/dts/imx6q-toraiz-sp16.dts).
  2. Deleted `power-domain@1` under `&gpc/pgc` (`/delete-node/ power-domain@1`) and disabled `&gpu_3d`/`&gpu_2d`/`&gpu_vg`/`&vpu` until Stage 5A initializes `VDD_PU` in `LDO_FET_FULL_ON` (`0x1F`) bypass at `1.25 V` on `SW1C`.
  3. Removed `pu-supply` and `1200 MHz` from `&cpu0` and set `# CONFIG_ARM_IMX6Q_CPUFREQ is not set`.

---

## 3. Critical Loader & Handoff Catches (`e8da542` -> `41a3187`)

1. **Stock `contig_page_data` & `VMSPLIT_2G` (`e1c6b4f`, `41a3187`):** `stock-kbuild` headers miscomputed `contig_page_data` (`alloc_page()`) and defaulted `PLAT_PHYS_OFFSET = 0x60000000`. Switched to `vmlinux` `__get_free_pages()`/`free_pages()` and explicit `sp16_va_to_phys()` (`(va - 0x80000000) + 0x10000000`).
2. **Stale U-Boot ATAGs & `zImage` `.bss` Overlap (`41a3187`):** Stock U-Boot ATAGs (`root=/dev/mtdblock5 video=mxcfb0 ip=none`) clobbered `/chosen/bootargs` via `CONFIG_ARM_ATAG_DTB_COMPAT`, and placing `dtb_dst` right after `image_aligned` exposed it to `zImage` `.bss` zeroing. Fixed via `# CONFIG_ARM_ATAG_DTB_COMPAT is not set`, `atags_addr=0`, `r2_val=0U` when `!have_dtb`, and `+4 MiB` (`0x00400000U`) `SP16_ZIMAGE_BSS_PAD_BYTES`.
3. **Ring-0 MMIO & SMP Teardown (`cdb979e`, `41a3187`):** Added CCGR-guarded `FEC0`, `USBH1`/`USB_OTG`, `SDMA`, `GPC IMR1..4`, `GPT1`, `GICD`/`GICC` drain, `SRC_SCR`/`GPR3..8`/`SCU` cold reset, `CCM_CLPCR=0x79`, and `PL310 L2X0_INTR_CLEAR`, plus MMU-off `DCCISW`, `ACTLR` sanitize (`bic 0x4F`), and `SCU_CTRL=0` in [`stub/kexec_trampoline.S`](../../stub/kexec_trampoline.S).
4. **`WDOG1` Live Timeout Reload (`41a3187`):** `imx2_wdt_probe()` updated `WCR.WT` without `WSR` service ping when already running, causing ~30 s resets. Fixed via [`0002-watchdog-imx2-wdt-ping-when-running.patch`](../../kernel/patches/0002-watchdog-imx2-wdt-ping-when-running.patch) + `kernel/build.sh` patch-loop stamp fix.
5. **Warm-Reset `ramoops` Window & Virtual-UART Cache Flushes:** Observed that Pioneer U-Boot relocates over `0x4FF00000` on warm `WDOG1` reset (candidate untouched window `0x4F000000..0x4FEFFFFF`), and documented that `0x18000000` Virtual-UART writes require non-cacheable mapping or explicit L1+L2 cache flushes.

---

## 4. Stage 5B Deferred-Probe Finding (`imx-sdma` / `sdma-imx6q.bin`) `[OBSERVED-HW-LIVE]`

- **Symptom (PR #11 live `dmesg`, `t=12.66s..12.72s`):** `fsl-ssi-dai` for SSI1 `0x02028000`, SSI2 `0x0202c000`, SSI3 `0x02030000` deferred with `Failed to init PCM DMA`; `spi_imx` for ECSPI1 `0x02008000`, ECSPI2 `0x02010000`, ECSPI3 `0x02018000` deferred with `can't get the TX DMA channel!`.
- **Root Cause:** `CONFIG_IMX_SDMA` is not enabled in `kernel/configs/sp16.config` and `sdma-imx6q.bin` is not bundled in the initramfs, so SDMA DMA channels are unavailable to SSI/ECSPI drivers.
- **Expected companion defer:** `anatop:tempmon` deferred with `imx_thermal: failed to register cpufreq cooling device` while `CONFIG_ARM_IMX6Q_CPUFREQ` is disabled (fixed `996 MHz` / `1.25 V` LDO-bypass policy) — not a regression.
- **Next PR scope (claimed, no overlap):** enable `CONFIG_IMX_SDMA`, bundle `sdma-imx6q.bin` in `initramfs/` (wire staging in `kernel/build.sh`), then verify ALSA Triple-SSI (`AK4458VN`/`AK4452`), `/dev/spidev*` (`M1`/`M2` uCOM, `AD7147`, `DAC7811`), Prophet-6 `sp16-dsf-probe`, and RT Core-3 `cyclictest` on physical silicon. See [[_index|knowledge-vault index]] and [`docs/DEV-GROUP-ROADMAP.md`](../../docs/DEV-GROUP-ROADMAP.md).
