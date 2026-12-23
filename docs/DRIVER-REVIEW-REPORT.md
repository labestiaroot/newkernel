---
id: driver-review-report
title: "Driver Review Report: review/driver-stability verification pass"
type: review-report
version: "1.6.3"
status: active
date: "2026-12-18"
branch: "review/driver-stability"
base_commit: "6fffde3"
clean_room_policy: "INV-FW-03"
---

# Driver Review Report (`review/driver-stability`)

**Latest review, 19 December 2026** — [Timer recovery, ARM startup, SSI retirement and restart timing](AUDIO-RECOVERY-REVIEW.md). Use the [period budget](AUDIO-PERIOD-BUDGET.md) for the next controlled comparisons. Keep the experimental options off pending physical measurements.

**Earlier review, 19 December 2026** — [Merge order, CPU 2 restarts, timer hangs and SDMA concurrency](AUDIO-TIMER-REVIEW.md). The current baseline uses idle dynticks. The linked review records the tested proposal revisions and remaining hardware checks.

**Earlier review, 19 December 2026** — [DMA position and wakeups, CPU placement, thermal margins and follow-up tests](AUDIO-SUSTAIN-REVIEW.md). Keep both restart options off pending hardware verification.

**19 December 2026 follow-up** — [Restart results, linked map, proposal dependencies and remaining gates](AUDIO-RESTART-REVIEW.md) cover the new draft stack on `dbe71075`. The findings below describe the earlier review.

> **Scope:** every driver surface in [`kernel/dts/imx6q-toraiz-sp16.dts`](../kernel/dts/imx6q-toraiz-sp16.dts),
> [`kernel/configs/sp16.config`](../kernel/configs/sp16.config), the patch queue, and the runtime C —
> verified for maximum stability and performance, then stored here per the review
> branch contract. This pass re-verified the committed audio/SPI fixes, extended the sweep to every
> surface the first pass did not cover, and in **Round 6** resolved the rebase patch conflict (`0001`/`0003`),
> isolated the AK4452 Note-34 regmap cap (`0007`), constrained `imx-sp16` to 44.1 kHz with OF-node cleanup (`0008`),
> upgraded `sp16.config`/DTS for an RT tick (later settled at `HZ_250`, F59; see superseded notes), USB audio/MIDI, exFAT/HID/SysRq, Core-3 `irqaffinity`, and the
> front USB-A VBUS regulator, added **Round 7** (`0009`–`0010`, `RXTL=1` PIO MIDI, stock `I2C1`/`LDB-WVGA`/`uSDHC3`,
> `sp16-rt-tune --apply`), and in **Round 8** hardened end-to-end low-latency dropout-free audio (`0011` configurable
> SSI FIFO watermark = `<4>`, active `threadirqs`, `RCU_BOOST_DELAY=50` + RT config trims, Core-2 USB IRQ routing,
> and Core-1 audio IRQ thread prio-90 boosting + `sched_rt_runtime_us = -1` opt-in via `--unthrottle-rt` (default unchanged; see superseded notes)), documenting **F46–F50**, and in
> **Rounds 9–17** folded PR #19/#20, reconciled Tristantinus's PR #24 hardware feedback, eliminated HIGHMEM via
> `VMSPLIT_2G`, switched to pure ARMv7-A (`!ARCH_MULTI_V6`) codegen/barriers/`TPIDRURO`, trimmed unused SoC/driver
> built-ins and USB console noise, audited SoC/DMA/FEC/SPI/audio/USB/I2C/MMC/RCU/VFP invariants (**F51–F57**),
> fixed the `0012` S1R72V27 hunk-header truncation bug (**F58**), and tuned hot-path/thermal headroom toward
> 40–45 °C (**F59–F60**).
>
> **Method and sources:** KB datasheet texts (AK4458/AK4452/AK5386/AD7147/DAC7811/CY2302/PFUZE100/
> IMX6DQCEC/LAN8720A/M16C64A), stock 3.0.101 GPL (`imx-ak4458.c`, `imx-ak4452.c`, `board-mx6q_sabresd.c`,
> `subucom_spi.c`, `cdc_spi.c`, `dac_spi.c`), pristine mainline v6.12.120 sources fetched first-hand
> (`fsl_ssi.c/h`, `ak4458.c/h`, `spidev.c`, `sdhci-esdhc-imx.c`, `clk-imx6q.c`, `clk-pllv3.c`,
> `imx6q.dtsi`/`imx6qdl.dtsi` + binding headers), the sp16-atlas (`hw rails/clocks/prophet6`, `kb`), the
> Wave 7 live telemetry ([`HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md), the
> [`pm-w7` postmortem](../knowledge-vault/02-postmortems/pm-w7-silicon-hil-ldo-bypass-and-fec-cpuidle.md)),
> a full `cpp`+`dtc` compile of the DTS against those pristine v6.12 includes (exit 0, DTB built), the host
> forensic suite (failure set byte-identical to the base commit), and `sp16_safety_preflight` (PASS, zero
> findings, on the new C).

---

## 1. Per-surface verdicts

| Surface | Verdict | Basis |
| :--- | :--- | :--- |
| `dai-link@0` (AK4458 TDM256) — superseded by PR #14 machine driver; historical | **ACCURATE (slot mask fixed in round 3, F21)** | `fsl_ssi.h` `DC(x)=(x-1)<<8` → 16-word frame = stock's field 15; BCLK search exact at pm=1 from the 45.1584 MHz pad (stock's live STCCR `0xEF01`); chip regs = stock `0x8D`/`0x8D`; patch 0001 writes `DIF_32BIT_LSB` when TDM (Table 13 Note 32); even-slot pairing matches the atlas's slot map; slot masks now `0xffff0000`-equivalent (F21) |
| `dai-link@1` (stereo I/O) — superseded by PR #14 machine driver; historical | **ACCURATE** | `DC(2)` → 2-word frame = stock; `WL(24)` field 11 = stock; forced-32 I2S-master rule → BCLK 64fs; chip `DIF_24BIT_I2S` = stock `0x87`; 2ch S24_LE contract preserved (upstream would `-EINVAL` it) |
| `dai-link@2` (DSF) — superseded by PR #14 machine driver (SSI3 clock consumer); historical | **PENDING REBASE onto PR #14 (F4)** | Stock runs the AK4452 as clock master (`CBM_CFM`); mainline `ak4458.c` refuses `CBP_CFP` (no provider mode), so this DTS keeps SSI3 as the clock master (the same 45.1584 MHz root, same 64fs rate) — but the merged `imx-sp16` machine driver (PR #14, hardware-verified) makes SSI3 + codecs consumers slaved to SSI2, which supersedes this arrangement on rebase. Stock's audmux values recorded verbatim (F4) |
| patch 0001 (AK4452 + hw_params) | **ACCURATE** | Regmap capped at 0x10 (in this branch via `0007`; Note 34), stock cache shape, DAC1-only controls; `ak4458.c` accepts `CBC_CFC` for all three links |
| ECSPI1/3/5 (`subucom@1`, `strip@0`, `dac@0`) | **ACCURATE** | Stock speeds/modes; AD7147 Table 4; spidev binds: `{ .compatible = "rohm,dh2228fv" }` present in v6.12 `spidev.c` line 740; `cs-gpios = <0>, ...` native-CS pattern leaves CS0 unmapped (ZERO-FLASH-friendly) |
| `sp16-dsf-probe` | **ACCURATE** | Preflight PASS ×2; stock chardev default preserved; `--msb-first` for spidev |
| FEC + `ethphy1` (LAN8720A) | **ACCURATE** | RMII; `GPIO_16` refclk pad `0x4001b0a8` (SION) + `ENET_REF` = 50 MHz (matches live `enet_clk 50 MHz useCount=2`); PHYAD=1 = W7's `PHYAD=1`; PHY_POLL = stock `irq=-1`; 10 ms/1 ms reset; `smsc,disable-energy-detect` = no power-save link bounce; live-proven at W7 (`FEC_OPEN_1` fixed via CPU_IDLE=n + CLPCR=0x79) |
| `usdhc3` (eMMC) | **ACCURATE (F2 corrected in audit)** | 8-bit, non-removable, 3.3 V fixed; the imx6q devdata carries no `ESDHC_FLAG_HS200`, `mmc_of_parse_voltage` masks OCR to 3.3 V, and 1.8 V caps additionally need `MMC_CAP_1_8V_DDR` (never granted here) — HS200/1.8 V is unreachable, no `no-1-8-v` needed; live-proven enumeration read-only (F2 corrected) |
| `usbh1` / `usbotg` | **ACCURATE with one open pin (F3)** | Stick on the OTG core (stock-verified address); OC not muxed → `disable-over-current` documented; `GPIO4_IO14` (IC502 TPS2557 OC) kept as GPIO; `CONFIG_USB_CHIPIDEA*` + `USB_MXS_PHY` (phy-mxs-usb covers `fsl,imx6q-usbphy`) |
| PFUZE100 PMIC | **ACCURATE** | On `&i2c2` = the alias `i2c1` = the W7 "I2C1 0x08" bus; every observed live rail sits inside its DTS range so nothing is disturbed; SW1AB/SW1C fixed 1.25 V = W7's LDO-bypass rails; `reg_arm` default range (0.725–1.45 V) includes 1.25 V and nothing sets it (CPUFREQ off) |
| `wdog1` + patch 0002 | **ACCURATE** | 73.15 s soak, zero reset, live-proven; `timeout-sec = 60`; the reset *path itself* never fired in tests (F8) |
| `pwm_backlight` + panel | **ACCURATE** | Live-proven 5/5 non-linear; 20 kHz PWM above the audio band; SD1 pad conflict check: PWM2 uses `SD1_DAT2`, ECSPI5 uses CLK/CMD/DAT0/DAT1 — disjoint |
| GPIO hogs | **ACCURATE** | GPIO5_IO05=0 (ERR-11), GPIO7_IO12=1 (ERR-07 clock enable), GPIO4_IO30 HIGH (shared ADDA reset, protected from codec runtime-suspend and userspace), GPIO1_IO05 low — all consistent with the H-05/ERR-11 runtime contract |
| `uart1`/`uart2` | **ACCURATE** | uart1 = stdout-path console; uart2 = 31250 DIN MIDI (`serial-midi` child; live `SerialMIDI0`); the ZERO-FLASH `/dev/ttymxc1` rule is a runtime-script rule, not a DTA conflict |
| SDMA (Stage 5B) | **ACCURATE** | `CONFIG_IMX_SDMA=y`; firmware fetched at a pinned commit with SHA-256 check and a hard refusal on mismatch; ROM-script fallback documented (SSI uses ROM scripts; ECSPI TX needs the RAM script, PIO fallback otherwise); SSI/ECSPI `dmas`/`dma-names` inherited from `imx6qdl.dtsi` |
| `anaclk1` + SSI rates (45.1584 MHz) | **ACCURATE (F5 settled by live hardware measurement)** | tristantinus's live register dump ([issue #23](./REVIEW-RESPONSE-ISSUE23.md)): `ANADIG_PLL_AUDIO = 0x00117006` (PLL4 powered down, BYPASSED from CLK1), SSI roots fed by the bypassed pad clock undivided, `STCCR SSI1 = 0xEF01` (PM=1, DC=15, WL=7), SSI2/3 `0x16107` (PM=7, DC=1, WL=11) → root = 11.2896 × 4 = 2.8224 × 16 = **45.1584 MHz** from either divider; 44,099.87 Hz measured on all three SSIs with 0 xruns. The KB says the multiplier's 45.1584 MHz `MCK` output feeds pin D7 `[OBSERVED-SCHEMATIC]` — and the **same paragraph** then states the master audio clock as **`22,579,200 Hz` `[OBSERVED-HW-LIVE]`** (which is also what the live debugfs shows at `anaclk_1`, `pll4_audio_main_clk`, and all three `ssi*_clk`); `kernel/AGENTS.md` likewise records `anaclk_1` (`22.5792 MHz`). The debugfs value is the rate stock's framework *was told* (`clk_set_rate` in the board file); with PLL4 in bypass nothing measures the pad, so the framework reports the configured value. The register dump and the measured sample rate are the ground truth — **anaclk1 = 45158400**, PLL4 bypassed from CLK1 as stock runs it. (Synthesizing the SSI clocks from PLL4's 24 MHz reference would free-run LRCK against the codecs' board-oscillator MCLK — CLKO is off per `CCM_CCOSR` — and hand the AK4458/AK4452 a slipping MCLK/LRCK ratio. Not done here.) One scope probe at HIL closes the residual pad truth (F5) |
| OPPs / cpufreq / cpuidle | **ACCURATE with findings** | 1200 MHz OPP removed + `pu-supply` deleted (W7 #8 live-proven); CPU_IDLE=n and CPUFREQ=n are live-proven fixes — but see F1 (thermal zone registers regardless — only passive cooling is inert) and F10 (no WFI) |
| `ramoops@4ff00000` | **ACCURATE, with the known warm-reset caveat** | Live-proven; U-Boot relocates over the window on warm WDOG1 reset — candidate window recorded in W7 (F13) |
| kconfig fragment | **ACCURATE** | `PREEMPT=y`, `NO_HZ_FULL=y`, ZERO-FLASH MTD absent, ATAG-DTB-compat off (W7 #7), audio/SPI/I2C/USB built-in; PREEMPT vs PREEMPT_RT noted (F12) |

---

## 2. Findings

### F1 (LOW after audit, was MAJOR) — thermal zone registers; only passive cooling is inert
**Corrected in the adversarial audit:** the first-pass claim "no thermal zone, no shutdown protection",
inferred from the deferred-probe line (`failed to register cpufreq cooling device`), does not survive
the v6.12 `imx_thermal.c` source. The `#else` stub for `# CONFIG_CPU_FREQ` makes
`imx_thermal_register_legacy_cooling()` return 0 immediately (no policy lookup, no defer), the sensor
clocks on, and `thermal_zone_device_register_with_trips()` registers the zone with the driver's own
passive + critical trips (`thermal_zone_device_register_with_trips`, trips defined in-driver at
`IMX_TRIP_PASSIVE`/`IMX_TRIP_CRITICAL`). Only passive *cooling* is inert: there is no cooling device to
bind, so the critical trip's emergency action (thermal shutdown) is what protects the unit, with no
throttling stage below it. `grep -n thermal` on the DTS finds no `thermal-zones` node — the driver
supplies the trips itself, so nothing is missing.
**Revised action:** none required for monitoring. Optional hardening for a later wave: if a passive stage
is ever wanted, enable `CONFIG_ARM_IMX6Q_CPUFREQ=y` with a single 996 MHz OPP entry (the current table
in `&cpu0` must be trimmed first — the 852/792/396 MHz entries and their fixed-rail-invalid voltages
must go, since enabling cpufreq would otherwise attempt illegal OPPs/pu-supply scaling per W7 #8).
Stock 3.0.101 does monitor the die — and so does this build.

### F2 (RESOLVED in audit — withdrawn) — eMMC signaling is NOT offered at 1.8 V
**The first-pass claim does not survive the v6.12 source.** `usdhc_imx6q_data.flags =
ESDHC_FLAG_USDHC | ESDHC_FLAG_MAN_TUNING | ESDHC_FLAG_BROKEN_AUTO_CMD23` (`sdhci-esdhc-imx.c:259`) —
**no `ESDHC_FLAG_HS200`** (the flag appears only on the imx6sl/sll/sx/ull/7d/8 entries). The HS200 caps
grant (`host->mmc->caps |= MMC_CAP_2_0_HIGHSPEED | MMC_CAP_1_8V_DDR | ...` at line 1735 only runs for
flag-bearers), and independently `mmc_of_parse_voltage()` masks the OCR window to 3.3 V (no
`vqmmc-supply`, no `mmc-hs200-1_8v`): the `no-1-8-v` property at line 1641 only adds
`SDHCI_QUIRK2_NO_1_8_V` (an ERR010450 clock cap), which is moot here since that errata flag is also not
set on imx6q. **The host cannot offer 1.8 V signaling at all; no property needs pinning.** (The
`ESDHC_FLAG_ERR004536` entry at line 267 belonged to the imx6sl data, not imx6q — the earlier reading
conflated the table.) Read-only usage bounds the rest; W7's clean enumeration at the default speed is
the expected outcome. What remains genuinely unknown is only which 3.3 V mode was negotiated (DDR52 vs
HS52) — a performance footnote for a later HIL, not a stability risk.

### F3 (MEDIUM, HIL) — front USB-A stick VBUS switch is unknown
`&usbotg` deliberately carries no `vbus-supply` ("left as stock/U-Boot set it"). If the VBUS switch for
the stick port is latched off after the kexec handoff, the stick never re-enumerates under 6.12 — W7 has
not yet tested stick re-enumeration post-kexec.
**Action:** enumerate a stick live at the next HIL; identify the switch enable line in QRT1001 and model
it as a fixed regulator + GPIO if needed.

### F4 (RESOLVED this pass, decision recorded) — DSF link topology and stock's audmux truth
Stock 3.0.101 runs the DSF link with **the AK4452 (IC6000) as the clock master** (`SND_SOC_DAIFMT_CBM_CFM`
in `imx-ak452.c`), SSI3 as a slave, and these audmux ports (0-based field values, decoded from
`imx_audmux_config`'s `-1` conversion and the `master == 5` special case):
- `port7 (SSI3)`: `SYN|TFSDIR|TFSEL(1)|TCLKDIR|TCSEL(1)`, `RXDSEL(5)` — clocks from PORT2_SSI1, data routing from PORT6
- `port6 (AUD6)`: `SYN`, `RXDSEL(6)` — data to/from PORT7

Mainline `ak4458.c` **rejects `SND_SOC_DAIFMT_CBP_CFP`** (`set_dai_fmt` "Provider Mode is not
supported"), so stock's codec-master arrangement is not reproducible without a codec-patch addition.
**Decision (this branch, superseded by PR #14 adoption):** keep SSI3 as the clock master — mainline-native, internally consistent with
the master-pattern audmux, same 22.5792 MHz root, same 64fs rate, Prophet-6 return loop-synced on SSI3's
own BICK. The stock-parity path (accept `CBP_CFP` + stock's audmux values verbatim) is recorded in the
DTS comment for the HIL to invoke if the DSF path misbehaves. The KB mermaid's
"SSI2 → bit-clock/frame-sync master → SSI3" matches stock's audmux fields once the 0-based decoding is
applied; the DT macros are 0-based (`MX51_AUDMUX_PORT1_SSI0 = 0`).

### F5 (SETTLED by live hardware measurement; the 22.5792 "correction" was wrong) — the anaclk1 pad is 45.1584 MHz, PLL4 bypassed
**Settled by tristantinus's live-unit measurement ([issue #23](./REVIEW-RESPONSE-ISSUE23.md)), which
supersedes both earlier static derivations.** Stock's live registers while streaming:
`ANADIG_PLL_AUDIO = 0x00117006` (PLL4 powered down and BYPASSED from CLK1/LVDS1 pad),
`CCM_CSCMR1` SSI selects = PLL4 (the bypassed pad clock), `CCM_CS1CDR/CS2CDR` SSI dividers /1/1,
`CCM_CCOSR` CLKO off. Stock `STCCR` reads SSI1 `0xEF01` (PM=1, DC=15, WL=7) and SSI2/3 `0x16107`
(PM=7, DC=1, WL=11), and the measured rates are 44,104 Hz (stock, external reference) and
44,099.87 Hz on all three SSIs under 6.12 with identical CCM/STCCR values. Root from either
divider: 11.2896 MHz × 4 = 2.8224 MHz × 16 = **45.1584 MHz** — both agree, and at a 22.5792 MHz
root those stock dividers give 22.05 kHz. The debugfs `anaclk_1 = 22,579,200` is the rate the
stock framework *was told* (`clk_set_rate` in the board file); with PLL4 in bypass nothing
measures the pad, so the framework reports the configured value. The register dump and the
measured sample rate are the ground truth: **anaclk1 = 45158400**, PLL4 bypassed from CLK1 as
stock runs it.
The KB passage holds both figures: the multiplier's 45.1584 MHz `MCK` "[f]eeding i.MX6Q pin D7
(`CLK1_P` / `anaclk_1`)" `[OBSERVED-SCHEMATIC]`, and the same paragraph's "master audio clock
**22,579,200 Hz** `[OBSERVED-HW-LIVE]`" — the latter is the debugfs software rate, the former the
physical pad. My round-2 "correction" to 22579200 (and its pm=31/127 re-derivation via PLL4 at
722.5344 MHz) was arithmetically sound but describes an arrangement the hardware does not
implement; it is withdrawn. The drift argument also stands: with CLKO off, the codecs take MCLK
from the board oscillator, so synthesizing SSI clocks from PLL4's 24 MHz reference would free-run
LRCK against MCLK (slipping MCLK/LRCK ratio, ACKS re-detection clicks) — PLL4 stays bypassed.
**Correction applied to the DTS:** `anaclk1` and the three SSI `assigned-clock-rates` are 45158400,
with the hardware measurement documented in place. One scope probe on the CY2302 output at an
audio HIL confirms the pad rate directly; with the node now matching the measured hardware it is
expected, not load-bearing.

### F6 (MINOR) — panel mapping documented two ways
`panel_cwx4352` declares `data-mapping = "jeida-18"` while `&ldb`'s channel declares
`fsl,data-mapping = "spwg"`. Contrary to the first-pass reading, `panel-lvds.c` does not validate the
string against an allowlist: `drm_of_lvds_get_data_mapping()` parses it and a negative return would fail
probe — but `jeida-18` parses fine, so the panel binds and this is cosmetic. Display is live-proven;
do not "fix" either side blindly — the strings serve different parsers, and if the panel's true bit
order were ever in doubt the LDB's `spwg` is the field that programs the encoder.

### F7 (PARTIALLY RESOLVED in Round 6) — `LMT_xOFF` resolved; `MIDI_PASS` low is safe
- **`LMT_xOFF` (`GPIO5_IO06`, `DISP0_DAT12`):** RESOLVED against stock `board-mx6q_sabresd.c:804-815`, where `LIVE_SAMPLER_LMT_xOFF_ON` is driven `0` ("Audio Input Limit Off") at boot and freed. Kept unhogged in the DTS so userspace apps can toggle it via `libgpiod`.
- **`MIDI_PASS` (`GPIO1_IO05`):** hogged low = UART2 mode (resolved in F18).

### F8 (MINOR) — the WDOG1 reset path itself is unverified
The 73.15 s soak proves the watchdog does not spuriously reset; it does not prove a real hang recovers
(WDOG_B wiring vs internal POR). ZERO-FLASH keeps the blast radius to "power-cycle".

### F9 (RESOLVED) — spidev binding
`rohm,dh2228fv` is present in v6.12 `spidev.c`'s of_match_table; all three SPI devices bind.

### F10 (NOTE) — cpuidle disabled = no WFI on any core
Live-proven fix for the `FEC_OPEN_1` freeze and required for deterministic NO_HZ_FULL RT audio; the
cost is constant power/heat on four cores at 996 MHz. Revisit only with cyclictest data from the Stage
5B HIL.

### F11 (VERIFIED this pass) — DAC7811 SPI runs at 1.5 MHz with large headroom
Datasheet-confirmed (DAC7811 text): "The serial clock frequency can be as high as 50MHz" — the 1.5 MHz
stock-parity rate sits 33x below the ceiling. Raising the one node remains an isolated change if the
DSF slew simulation ever needs faster settles.

### F12 (NOTE — verified in v6.12.120 `arch/arm/Kconfig`) — PREEMPT=y, not PREEMPT_RT
The cyclictest p99 < 150 µs target on Core 3 is plausible with `PREEMPT` + `HZ_1000` (superseded by `HZ_250`, F59) + `nohz_full=3 rcu_nocbs=3 irqaffinity=0-2`.
Mainline v6.12.120 `arch/arm/Kconfig` does not define `ARCH_SUPPORTS_RT` for 32-bit ARM (only x86/arm64/riscv in mainline 6.12), so `PREEMPT_RT` would require carrying the out-of-tree `-rt` patchset. Evaluate Stage 5B HIL `cyclictest` numbers before considering that churn.

### F13 (NOTE) — ramoops warm-reset window
Stock U-Boot relocates over `0x4ff00000` on warm WDOG1 resets; the candidate window
`0x4f000000..0x4fefffff` (above stock MemTotal, below U-Boot relocation) is recorded in W7 for a future
wave.

**Round 10 update — relocated / Round 13 reverted:** Round 10 moved the window to `0x4F000000..0x4F0FFFFF`
below stock U-Boot relocation, which broke existing Wave 3/Wave 4/QEMU-smoke `0x4FF00000` test contracts
without touching `tests/` (SoD `INV-13`). Round 13 restores `0x4FF00000..0x4FFFFFFF` in lockstep across
DTS, loader, and probe until QA updates the Wave 3/4 assertions alongside warm-reset HIL proof.

### F14 (INFO) — USB-B device MIDI is not served by this kernel
The rear USB-B runs through the external Epson **S1R72V27** hi-speed USB device controller (stock
`g_midi2.ko`, 16-bit EIM bus, IRQ 381; the part name here follows the DTS comment and tristantinus's
PR #20 driver — the KB's `FACT-05-04` entry spells it `S2R72V27`, a disagreement worth one line in
the atlas, not a silent pick). The i.MX core is host-only here. DIN MIDI (`uart2` serial-midi, live
`SerialMIDI0`) works. Documented as the roadmap workstream it already is.

### F15 (RESOLVED) — core rails stay untouched
`reg_arm`/`reg_soc`/`reg_pu` constraints include the observed 1.25 V rails and no consumer re-sets them
with CPUFREQ off; every observed live PMIC rail sits inside its DTS range, so the regulator framework
changes nothing at boot.

### F16 (RESOLVED) — SDMA firmware hygiene
Pinned URL + commit id + SHA-256 with a hard build refusal on mismatch; ROM-script fallback documented;
`EXTRA_FIRMWARE` embeds the blob so the initramfs carries no userspace firmware path.
**Live-reverified (2026-12-17):** re-fetched the pinned blob from upstream at the recorded commit and
the SHA-256 matches the pin today (`8295b3a4…`) — the pin is not stale and the manifest/download path
works exactly as `kernel/build.sh` expects.

### F17 (CORRECTED & FIXED in Round 6) — front USB-A VBUS switch (`GPIO4_IO15`) wired on `&usbotg`
The first-pass framed the USB-B as untouched by the stick port's host role. The KB (`FACT-05-07`) and stock
`board-mx6q_sabresd.c:153,1656` (`SABRESD_USB_OTG_PWR = IMX_GPIO_NR(4, 15)`) show the top USB-A host is
driven by the i.MX6Q OTG EHCI core through the TPS2557DRB (`IC502`), and `USBPWR_EN` is **ball V5** — the CEC
maps V5 to `GPIO4_IO15` on **`KEY_ROW4`** (ALT5 GPIO, active-HIGH EN per TPS2557 datasheet; earlier Round-2 note
misnamed the pad `KEY_COL5`). The USB-B rear port (IC4100 Epson S1R72V27, 16-bit EIM, IRQ 381) is a separate
device controller — the i.MX's `dr_mode = "host"` does not take its role.
**Fix (Round 6):** wired `reg_usb_otg_vbus` (`GPIO4_IO15`, `GPIO_ACTIVE_HIGH`, `enable-active-high`, `regulator-boot-on`)
and `pinctrl_usbotg_vbus` (`MX6QDL_PAD_KEY_ROW4__GPIO4_IO15`) as `&usbotg`'s `vbus-supply`, resolving the unmodeled
VBUS switch behind the intermittent error `-71` failure reported in issue #23. (`MX6_SEL_IOS = GPIO1_IO06`, driven
LOW in stock `imx6q_live_sampler_init_usb`, remains left in its stock state pending QRT1001 schematic check.)

### F18 (NEW) — MIDI THRU polarity resolved; the hog's low is safe
The KB (`FACT-05-03`, `[OBSERVED-HW-LIVE]`): IC3201 `DIN_MIDI_THRU_GATE` muxes DIN OUT between
`UART2_TX_DATA` and post-optocoupler `MIDI_RXD` via `/proc/midi_through` (`1` = THRU, `0` = UART2),
controlling GPIO1_IO05. Our hog drives it `output-low` = UART2 (the serial MIDI driver) — the safe
default for this kernel, and consistent with the H-05 contract (reads float the gate). The THRU mode
is simply not modeled here; nothing to change. (This also pins F7's `MIDI_PASS` half.)

### F19 (CORRECTED in Round 6) — WDOG1 pad T2 is marked `/* NC */` in stock board pad table
Although ball **T2** can mux to `GPIO1_IO09` (and `WDOG1_B` in CEC), stock `mx6q_lsmp_pads_rev5` explicitly marks
`MX6Q_PAD_GPIO_9__GPIO_1_9` as `/* NC */`. Do not rely on T2 as an external `WDOG1_B` test point without
schematic confirmation; F8's warm-reset verification relies on software `WDOG1` internal reset instead.

### F20 (NEW) — eMMC reset ball identified; slot is 8-bit at 198 MHz live
`SD3_RST` = ball **D15 = GPIO7_IO08** (CEC: `SD3_RST D15 NVCC_SD3 GPIO ALT5 GPIO7_IO08`). Neither the
DTS nor the esdhc properties drive a reset line (`mmc-hs400-xenon`/`reset-gpios` absent), and the live
root is `usdhc3_clk = 198 MHz` with a clean read-only enumeration — consistent with either a hardware
tied reset or a power-on-only flow. No action required; recorded because the pin is now named if a
future mode ever needs a hard card reset.

### F21 (CLOSED on `imx-sp16`) — TDM256 slot mask verified in patch `0005`
Stock's machine driver calls `snd_soc_dai_set_tdm_slot(cpu_dai, 0xffff0000, 0xffff0000, 16, 16)` (`imx-ak4458.c:95`)
and writes that value verbatim to `SSI_STMSK` (`imx-ssi.c:94`). Mainline `fsl_ssi_set_dai_tdm_slot()` writes
`STMSK = ~tx_mask` (`fsl_ssi.c:1086`). Patch `0005` (`imx-sp16.c:90`) passes `tx_mask = 0xffff`, so `~0x0000ffff`
writes `0xffff0000` (exact stock register value, low 16 slots active, high 16 masked).
*(Correction: the earlier Round-3 note misstated `~0xffff0000` as producing `0xffff0000`; `~0xffff` is what produces `0xffff0000`.)*

### F22 (NEW, round 4) — LAN8720A reset timing is satisfied with 100x margin
Datasheet Table 5-8 (LAN8720A §5.5.3): `trstia` (nRST assertion) **minimum 100 µs**, `tpurstd`
(power-at-80% to deassertion) minimum **25 ms**. Our DTS asserts 10000 µs / deasserts after 1000 µs of
the assert window — both inside spec with margin. Context for the F3/VBUS reading: the PHY's own
power-up reset is handled by the driver sequence; the board's existing flow (W7 live) is unchanged.

### F23 (NEW, round 4) — AK4452 reserved-register defaults confirm the regmap cap is exactly right
Datasheet register map (AK4452): 0DH Reserved `00H`, 0EH Reserved `50H`, 0FH Reserved `FFH`, 10H
Reserved `FFH` — matching stock's cache values (`0x0E = 0x50`, `0x0F/0x10 = 0xFF` from the 3.0.101
codec driver) and patch 0001's `ak4452_reg_defaults`. The map confirms 11H is the hard wall (Note 34),
so `max_register = 0x10` in patch 0001 is the largest legal value and cannot write into the forbidden
range. No change needed; recorded as the datasheet-side confirmation of the cap.

### F24 (NEW, round 4) — TPS2557 current limit: the 500 mA board limit is resistor-set, driver-agnostic
Datasheet headline: "Adjustable Current Limit, 500 mA to 5 A (Typical)" through an external resistor.
The board's `5 V / 500 mA` figure is that resistor's value, not a driver setting — nothing in software
can change it, which is consistent with `disable-over-current` being the only relevant DTS property.
No action.

### F25 (NEW, round 4) — M16C64A panel MCU clock ceiling is 32 MHz; the 1.5 MHz rate is 21x under it
Datasheet text (M16C64A-HW): "Low-power mode f(BCLK) = 32 MHz" — the uCOM's bus clock ceiling. Our
`subucom@1` rate (1.5 MHz, stock parity) sits ~21x below it; mode 1 (CPHA) is datasheet-legal for the
CSI slave. The earlier "max external clock unestablished" note is now bounded: even the MCU's own
system clock caps at 32 MHz, so no plausible SPI rate approaches a risk from this side.

### F26 (from tristantinus's PR #14 hardware run) — panel SPI pads are wrong in `main`
PR #14's live-silicon pass found the ECSPI1 panel pads in `main` use `KEY_COL0/ROW0/COL1`
(select 2) — NC on the SP-16 — while stock routes ECSPI1 via `CSI0_DAT4-7` (select-input 3).
Tristantinus's PR #19 (`tristan/panel-pads`) corrects it; this branch's `pinctrl_ecspi1` needs the
same correction on rebase. Recorded here because the first review verified rates/modes but never
pad identity against stock — the pad list is now part of the checklist.
**Round 9 update — ADOPTED:** PR #19's three hunks ported by hand onto this branch's diverged DTS
(CSI0_DAT4/5/6 ALT2 + GPIO5 CS0/CS1, `cs-gpios = <&gpio5 25>, <&gpio5 9>`; our 1.5 MHz mode-1
`subucom@1` and `strip@0` already matched). Verified `clang -E` + `dtc` (decompile: pinfunc
`0x268/0x26c/0x270` ALT2, `cs-gpios <0x14 0x19 0x01 0x14 0x09 0x01>`). If PR #19 merges first, rebase
drops the duplicate.

### F27 (NEW, round 5) — patch 0004 (fixed-baudclk) is correct and load-bearing, with one honest caveat
Reviewing tristantinus's `pioneer,fixed-baudclk` against the pristine `fsl_ssi_set_bclk()`: forcing
`baudclk_is_used` makes the search compute every candidate from the fixed 45.1584 MHz rate, so SSI1
lands on pm=1 (256fs) and SSI2 on pm=7 (64fs) — stock's live dividers — and never re-rates the shared
clock. This is the correct mechanism (stock's `STCCR 0xEF01`/`0x16107` are the dividers the hardware
measured at 44,099.87 Hz). Caveat, recorded once: the patch's comment says "SSI2 (I2S master, 64 fs)
would pick PM = 1" — true only because the search prefers the smallest exact pm; the hardware fact
(PM=7 at a fixed 45.1584 root) is what matters and the patch lands it. No change requested.

### F28 (REFINED in Round 6) — patch 0006 (stale dual-FIFO clear) is the right class of fix
The stale-bit clear (TFEN1/RFEN1/TCH_EN) at `fsl_ssi_hw_init` is correct and hardware-proven
(22,049.9 Hz → 44,099.87 Hz). Note on the residual check: `fsl_ssi_hw_init()` (`fsl_ssi.c:1297`)
issues a full `regmap_write(ssi->regs, REG_SSI_SFCSR, ...)` (not RMW), so `SFCSR` watermarks are already
cleanly overwritten at probe. Only `SCR` (`SSIEN`/`TE`/`RE`) and `SACC*` remain a kexec-state read-back
check on HIL.

### F29 (UPDATED in Round 6 — root cause proven in F37) — Wave 9 initramfs (PR #21) vs issue #22's open hang
See **F37** below for the exact blocking line (`udhcpc -i eth0` without `-q -n -t -T` or `-s`, before
`ip link set eth0 up`) and the `stage3_init.c` / `init` keeper launch details.

### F30 (NEW, round 5) — his two open PRs check out against the findings
PR #19 (`tristan/panel-pads`, DTS-only + docs) is exactly the F26 correction — CSI0_DAT4-7 with
CS1 = DISP0_DAT15 — and its branch tips confirm the SPI rate/mode fixes (1.5 MHz, mode 1) ride along.
PR #20 (`tristan/usb-b`) adds the Epson S1R72V27 UDC (PR #20's patch 0007, renumbered `0012` here; compatible `epson,s1r72v27`) —
which also settles F14's spelling against my S2R72V27 detour. Both are the right shape; see **F40**
for Round 6's driver/build audit of PR #20.

### F31 (CRITICAL — FIXED in Round 6) — `0001` vs `0003` rebase conflict + AK4452 Note-34 regmap cap (`0007`)
Testing `kernel/patches/series` with `patch --fuzz=0` against pristine Linux `v6.12.120` revealed that
Round 4's rebase kept the 279-line `0001` patch underneath `main`'s `0003`: applying `0001` then `0003`
failed (`1/13 hunks failed`) and duplicated four static symbols (`ak4452_snd_controls`, `ak4452_dapm_widgets`,
`ak4452_intercon`, `soc_codec_dev_ak4452`). Meanwhile, `main`'s `0001` + `0003` lacked the AK4452 Note-34
`max_register = 0x10` regmap cap (`ak4458_regmap` has `max_register = 0x14`, risking forbidden writes to
`0x11–0x1F`).
**Fix:** restored `0001` to `origin/main`'s clean 25-line patch and isolated the AK4452 Note-34 regmap cap
and `ak4452_reg_defaults` (`0x00..0x10`, keeping `0x07` POR default `0x03` with `SYNCE=1` per datasheet p. 77 so `0003`'s `SYNCE=0` write is never elided by `REGCACHE_RBTREE`) into [`kernel/patches/0007-asoc-ak4458-cap-ak4452-regmap.patch`](../kernel/patches/0007-asoc-ak4458-cap-ak4452-regmap.patch).
All patches `0001–0008` apply with `--fuzz=0` and zero rejects against pristine `v6.12.120`.

### F32 (HIGH — FIXED in Round 6) — `imx-sp16` missing 44.1 kHz rate constraint & `of_node` unbind cleanup (`0008`)
In `0005` (`imx-sp16.c`), `ak4458`/`ak4452` advertise `SNDRV_PCM_RATE_KNOT` while `imx-sp16` sets no
rate constraint. Because `fsl_ssi_set_bclk()` with `pioneer,fixed-baudclk` (45.1584 MHz) accepts approximate
integer `pm` dividers, opening any PCM at 48 kHz silently runs at 3.2256 MHz (~5% fast on SSI2 and ~8.1%
slow on SSI3 slave) instead of letting ALSA `plug` resample cleanly. Additionally, `sp16_audio_probe()`
only called `of_node_put()` on probe failure, leaking DT node references on driver unbind.
**Fix:** [`kernel/patches/0008-asoc-imx-sp16-constrain-44100-and-cleanup.patch`](../kernel/patches/0008-asoc-imx-sp16-constrain-44100-and-cleanup.patch)
adds `sp16_pcm_startup` (`snd_pcm_hw_constraint_single(..., SNDRV_PCM_HW_PARAM_RATE, 44100)`) and registers
`devm_add_action_or_reset(dev, sp16_put_card_nodes, card)` before `devm_snd_soc_register_card()` for
race-free LIFO release.

### F33 (PERFORMANCE — FIXED in Round 6; superseded by F59 `HZ_250`) — `CONFIG_HZ_1000=y` restored for 1 ms scheduler tick
Mainline `imx_v6_v7_defconfig` defaults to `CONFIG_HZ_100` (10 ms tick), whereas stock `3.0.101` ran
`CONFIG_HZ=1000` (1 ms). Under `PREEMPT=y`, a 10 ms tick coarsens sleep/poll wakeups for non-hrtimer
paths and UI/SPI loops. Added `CONFIG_HZ_1000=y` to [`kernel/configs/sp16.config`](../kernel/configs/sp16.config).

### F34 (FEATURE/PERF — FIXED in Round 6) — USB-A Audio/MIDI (`CONFIG_SND_USB_AUDIO=y`) & ALSA HRTimer Sequencer
`imx_v6_v7_defconfig` sets `CONFIG_SND_USB_AUDIO=m`, which is unusable in this module-less `zImage`
initramfs build. Added `CONFIG_SND_USB_AUDIO=y`, `CONFIG_SND_HRTIMER=y`, `CONFIG_SND_SEQUENCER=y`
(which auto-enables `CONFIG_SND_SEQ_MIDI=y` via `def_tristate SND_RAWMIDI`), and `CONFIG_SND_SEQ_HRTIMER_DEFAULT=y` so USB class-compliant audio/MIDI
controllers on `&usbotg` and high-resolution ALSA sequencer timing work out of the box.

### F35 (FEATURE/STABILITY — FIXED in Round 6) — exFAT, UTF-8, USB HID & SysRq recovery
Added `CONFIG_EXFAT_FS=y`, `CONFIG_NLS_UTF8=y` (modern >32 GB USB sticks), `CONFIG_USB_HID=y`,
`CONFIG_HID_GENERIC=y` (USB keyboards/controllers), and `CONFIG_MAGIC_SYSRQ=y` (`/proc/sysrq-trigger`
emergency reboot fallback, matching issue #22's `echo b > /proc/sysrq-trigger` design) to `sp16.config`.

### F36 (RT STABILITY — FIXED + HIL NOTE in Round 6; RECONCILED in Round 9) — Core-3 `irqaffinity=0-2`, `threadirqs`, and `sp16-rt-tune`
Added `irqaffinity=0-2` to `chosen/bootargs` so non-managed device IRQs stay off isolated DSP Core 3
from early boot (`nohz_full=3 rcu_nocbs=3 irqaffinity=0-2`).
**Round 9 reconciliation (corrects the Round 6 text below):** `threadirqs` was enabled globally in
Round 8 (F47, DTS + both `launch-kernel.sh` CMDLINE builders) *without* the A/B this finding asked
for first. The stale "before enabling it globally" gate is therefore closed as a shipped decision,
not as evidence: Stage 5B HIL must now run the `threadirqs` A/B (same image ±cmdline, `cyclictest`
p99 <150 µs on Core 3, zero-xrun at 32/64-frame periods, `rt_irqs_boosted > 0`) as a *regression
check*; a regression reverts the 3-file cmdline change. Remaining RT items for Stage 5B HIL:
1. `CONFIG_IRQ_FORCED_THREADING=y` is compiled in and now active via `threadirqs` (F47); A/B evidence
   pending HIL as above.
2. `initramfs/rt_audio/sp16-rt-tune.c` now implements `--apply` (in addition to `--dry-run`) to write
   Core 0/1/2 masks into `/proc/irq/*/smp_affinity` at boot (see **F45**).

### F37 (CRITICAL — ISSUE #22 ROOT CAUSE PROVEN) — `initramfs/init` blocks indefinitely in `udhcpc`
First-hand audit of `main`'s [`initramfs/init`](../initramfs/init) explains 100% of issue #22's real-silicon
hang (`no network, unit stays in 6.12 until power cycle`):
1. Line 247 runs `"$UDHCPC_CMD" -i eth0 >/dev/null 2>&1` **before** `ip link set eth0 up` (line 255)
   and **without `-q -n -t <N> -T <N>`** or a `-s <script>` (and `build-initramfs.sh` installs no
   `/usr/share/udhcpc/default.script`). BusyBox `udhcpc` retries `DISCOVER` forever in the foreground,
   never reaching line 255 (`ip link set eth0 up`), line 287 (`SP16_NET_UP`), eMMC mount (line 404), or
   app launch (line 635).
2. Because `stage3_init.c:521-528` already forked `/sbin/sp16-wdt-keeper` before `execv("/bin/sh", "/etc/sp16-init.sh")`,
   the keeper feeds WDOG1 every 10 s while `init` hangs in `udhcpc` — matching the observed 8+ min hang
   with zero eMMC touches and zero network.
3. Secondary findings in the same boot chain: `start_wdt_keeper_if_needed()` in `init` races `stage3_init.c`'s
   forked keeper (`sp16-wdt-keeper` writes its pidfile *after* `fork()`), `sp16_wdt_keeper.c` calls `fork()`
   without `setsid()`, and `sp16_wdt_keeper` has no `WDIOC_SETTIMEOUT` short-timeout fallback for `reboot -f`
   stalls. (Not modified on this branch because issue #22 / `tristan/init-612` owns `initramfs/init`.)
**Round 9 update — ADOPTED, then Round 13 yielded back to PR #24 review:** Round 9–11 added bounded
`udhcpc`, `initramfs/udhcpc.script`, Contract 0.2 path changes, `escalating_restart()`, and keeper `setsid()`.
PR #24 review caught three regressions in the shell script (`udhcpc.script` never ran `ip addr add`,
`sp16_folder` is the session root with `<session>/apps/<id>`, and `reboot -f`-first hits the 107–142 s
WDOG hook timeout instead of the proven 25–39 s 1 s WDOG expiry sequence). Round 13 restores
`initramfs/init` and `initramfs/build-initramfs.sh` to `origin/main` (dropping `udhcpc.script`) so
Tristantinus can contribute his hardware-proven init separately, while retaining `setsid()` in
`sp16_wdt_keeper.c` (#26 later replaced that keeper with [`sp16-wdog.c`](../initramfs/sp16_wdog/sp16-wdog.c), which also calls `setsid()` after its fork).

### F38 (CRITICAL — STAGE 5A ETNAVIV GPU / `pd_pu` ROOT CAUSE PROVEN)
First-hand audit of Linux `v6.12.120` `drivers/regulator/anatop-regulator.c:266-287` and
`drivers/pmdomain/imx/gpc.c:88-101,193-195` explains why re-enabling `pd_pu` freezes LDO-bypass SP-16 silicon:
1. Stock `3.0.101` disables `VDD_PU` (`PMU_REG_CORE[REG1_TARG] = 0x00`).
2. `anatop_regulator_probe()` reads `sreg->sel = 0`: it sets `sreg->bypass = true` **only if**
   `sreg->sel == LDO_FET_FULL_ON` (`0x1f`). Because `sel == 0`, it leaves `sreg->bypass = false` and
   defaults `sreg->sel = 22` (1.25 V **regulated** mode).
3. When `gpc.c` probes `pd_pu`, it calls `domain->base.power_on()` -> `regulator_enable(reg_pu)`, which
   writes `sel = 22` instead of `0x1f` (bypass), violating `VDD_PU`'s 125 mV `min_dropout_uV` on the fixed
   1.25 V `SW1C` input rail and crashing the PU domain.
**Stage 5A fix path:** Either pre-program `PMU_REG_CORE[REG1_TARG] = 0x1F` (`LDO_FET_FULL_ON`) in
`loader/kexec_ram.c` before handoff (so `anatop_regulator_probe()` detects `sreg->bypass = true` on boot),
or teach `anatop-regulator.c` a DT opt-in bypass property (`regulator-always-bypass` / `fsl,ldo-bypass`),
before restoring `pd_pu` and `&gpu_3d`/`&gpu_2d`/`&gpu_vg`.
**Round 9/13 update — path (a) implemented and hardened:** Round 9 added RMW `0x1F<<9` at ANATOP+0x140
inside `sp16_quiesce_silicon_pre_mm()`. PR #24 review flagged that calling `ioremap()` after
`local_irq_disable()` is illegal and that `&reg_pu` lacked `regulator-always-on;` (causing late cleanup
to reset `REG1_TARG` to `0x00` ~30 s post-boot). Round 13 pre-maps `g_mmio.anatop` inside
`sp16_map_quiesce_mmio()` before `local_irq_disable()` and adds `regulator-always-on;` to `&reg_pu`
while keeping `pd_pu` and `&gpu_*` power-domains deleted until GPU/Etnaviv HIL.

### F39 (PERFORMANCE — AUDIO DMA DUAL-FIFO HEADROOM; DEFERRED UNTIL HIL)
Upstream `imx6qdl.dtsi` configures SSI1–3 with single-FIFO `IMX_DMATYPE_SSI` (`1`, 15-word FIFO, watermark 8).
On SSI1 16ch TDM256 (`16 × 44,100 = 705.6 ksamples/s`), 8-word bursts fire SDMA every 11.3 µs with only
7 words (9.9 µs) of FIFO underrun margin. In `v6.12.120` `include/linux/dma/imx-dma.h`, `IMX_DMATYPE_SSI_DUAL`
is **22** (not 10, which is `IMX_DMATYPE_ATA`). Round 10 mistakenly configured `dmas` type `10` and made
`sdma-imx6q.bin` mandatory; Round 13 drops that override (inheriting single-FIFO `1` from `imx6qdl.dtsi`,
hardware-proven at 44,099.86 Hz with 0 xruns alongside `0006`) and restores optional SDMA firmware handling
in `kernel/build.sh`. Future dual-FIFO evaluation must use type `22` after HIL verification.

### F40 (STABILITY/FEATURE — PR #20 EPSON S1R72V27 UDC AUDIT)
First-hand audit of `origin/tristan/usb-b` (`0007-usb-gadget-udc-add-epson-s1r72v27.patch` + `sp16.config` + DTS):
1. **Build gap:** `sp16.config` sets `CONFIG_USB_S1R72V27=m`, but `kernel/build.sh` only builds `zImage`
   (never `modules` / `modules_install` into initramfs). Either change to `=y` (with careful EIM bus probe
   safety) or teach `kernel/build.sh` / `initramfs` to package `.ko` modules.
2. **Hard-lockup risk in IRQ handler:** `s1r72xxx_usbc_irq()` runs an unbounded
   `while (main_irq != S1R72_IRQ_NONE)` loop under `spin_lock_irqsave(&usbc_dev->lock, flags)`. If the
   EIM bus floats (`0xFF`) or the chip leaves an unacked status bit, CPU0 locks up forever with interrupts
   disabled; add a bounded iteration budget (e.g. 64 passes) with `dev_err_ratelimited` + mask-and-break.
3. **Probe error cleanup:** `err_quiet:` in `s1r72xxx_usbc_probe()` writes interrupt-mask registers without
   `spin_lock_irqsave` or `timer_delete_sync()` after `devm_request_irq()` has already registered the handler.
4. **Confirmed safe:** `v6.12.120` `drivers/bus/imx-weim.c:285` uses `devm_clk_get_enabled(&pdev->dev, NULL)`,
   so `eim_slow` stays enabled cleanly at the DTS-assigned 132 MHz rate.
**Round 9/13 update — ADOPTED as patch `0012` with hardening, DTS dormant until EIM HIL:** (renumbered from
PR #20's `0007`, which collides with this branch's AK4452 cap): items 1–3 fixed (`=y`; 64-pass IRQ
budget + `dev_warn_ratelimited` that yields without permanently masking `rcMainIntEnb` per PR #24 review;
locked `err_quiet` + `timer_delete_sync` ×3). `&weim` ships `status = "disabled";` (driver built-in,
no probe until the PR #20 XINT-polarity / pull-up / iso-IN checks run on a unit;
`sp16_rt_guard.c` core2 substring `"s1r72"` matches `"s1r72v27"` once enabled). Full
series `0001–0012` verified `--fuzz=0` clean vs pristine v6.12.120.

### F41 (VERIFIED — STOCK `NB_IF` vs `NB_NF` + FULL PAD TABLE AUDIT)
1. **No L/R swap in I2S:** First-hand comparison of stock `imx-ssi.c:113-146` vs mainline `fsl_ssi.c:948-988`
   proves that stock `I2S | NB_IF` (`imx-ak4452.c:83`) keeps `SSI_STCR_TFSI=1` (because stock's `NB_NF`
   clears `TFSI` while `NB_IF` sets it), whereas mainline `fsl_ssi.c` sets `TFSI=1` in `I2S` and leaves
   it unchanged in `NB_NF`. Both yield `TFSI=1, TSCKP=1, TEFS=1`, so mainline `I2S | NB_NF` matches
   stock `I2S | NB_IF` bit-for-bit on the wire — consistent with PR #14's hardware run.
2. **Stock `mx6q_lsmp_pads_rev5` pad cross-check:** All active audio, ECSPI3/5, ENET, I2C1/2, UART1/2, PWM2,
   `GPIO4_IO30`, `GPIO5_IO05`, `GPIO7_IO12`, `GPIO7_IO13` pads match stock. Residual differences recorded
   for future cleanup/HIL:
   - `DISP0_DAT23`, `DI0_PIN15`, `DI0_PIN3`, and `GPIO_9` are marked `/* NC */` in `mx6q_lsmp_pads_rev5`
     (`pinctrl_audmux` currently muxes `DISP0_DAT23__AUD4_RXD`, `DI0_PIN15__AUD6_TXC`, `DI0_PIN3__AUD6_TXFS`).
   - Stock `usdhc3` uses `_100MHZ` pad drive (`0x170b1` / `0x100b1`, 40-ohm, fast slew) and `SD3_RST`;
     Round 7 aligns `pinctrl_usdhc3` to `0x170b1` / `0x100b1` (was `0x17059` / `0x10059`).

### F42 (STABILITY — FIXED in Round 7, `0009`) — `fsl_ssi` kexec register hygiene & IRQ probe ordering
First-hand audit of `v6.12.120` `sound/soc/fsl/fsl_ssi.c` showed two kexec-safety gaps:
1. `fsl_ssi_probe()` called `devm_request_irq()` (`fsl_ssi.c:1623`) *before* `fsl_ssi_hw_init()` (`1634`).
2. `fsl_ssi_hw_init()` never cleared stale `REG_SSI_SIER`, `REG_SSI_SCR` (`TE`/`RE`/`SSIEN`),
   `REG_SSI_STMSK`, or `REG_SSI_SRMSK` surviving kexec from stock `3.0.101` (and on SSI2/SSI3,
   `imx-sp16.c` does not call `set_tdm_slot()`, so a stale stock channel mask like `0xfffffffe` would
   persist and mute channels).
**Fix:** [`kernel/patches/0009-asoc-fsl-ssi-clean-kexec-state.patch`](../kernel/patches/0009-asoc-fsl-ssi-clean-kexec-state.patch)
masks `SIER`, clears `SCR.(TE|RE)`, briefly sets `SSIEN=1` to zero `STMSK`/`SRMSK` (required on i.MX SSI),
resets `SSIEN=0` before FIFO setup, and runs `fsl_ssi_hw_init()` before component/IRQ registration.

### F43 (PERFORMANCE — FIXED in Round 7, `0010` + DTS) — Sub-ms `&uart2` DIN MIDI (PIO + `RXTL=1`)
In `v6.12.120`, `imx6qdl.dtsi` attaches SDMA (`dmas`) to `uart2`, and `drivers/tty/serial/imx.c:1495`
enables DMA for every non-console port (`RXTL_DMA=9` + 8-char aging timer = ~2.56 ms dead latency per
1-byte `0xF8` MIDI clock or 3-byte Note-On at 31,250 baud), while non-DMA non-console ports default to
`RXTL_DEFAULT = 8` (`imx.c:1479`).
**Fix:** [`kernel/patches/0010-serial-imx-low-latency-rx-trigger.patch`](../kernel/patches/0010-serial-imx-low-latency-rx-trigger.patch)
adds `fsl,rx-trigger-level` DT support (`1..32`), and `&uart2` deletes `dmas`/`dma-names` and sets
`fsl,rx-trigger-level = <1>;` for immediate byte-level RX delivery while freeing two SDMA channels.

### F44 (PERFORMANCE/FIDELITY — FIXED in Round 7, DTS) — Stock `I2C1`, `LDB-WVGA`, and `uSDHC3` tuning
1. **`&i2c1`:** raised `clock-frequency` from `100000` to stock `300000` (`board-mx6q_sabresd.c:1293`,
   within AK4458/AK4452 400 kHz Fast-Mode spec) for 3× faster codec control/sync (`&i2c2` PMIC stays 100 kHz).
2. **`panel_cwx4352`:** replaced generic SabreSD `CLAA-WVGA` porches/sync with stock `LDB-WVGA` timings
   (`drivers/video/mxc/ldb.c:106-120`: `16/210/30` H, `10/22/13` V, `33 MHz`, `1056 × 525` = 59.52 Hz) plus
   stock polarities (`hsync-active = <0>`, `vsync-active = <0>`, `de-active = <1>` added in Round 13).
3. **`pinctrl_usdhc3`:** updated pad control to stock `MX6Q_USDHC_PAD_CTRL_100MHZ` (`0x170b1` / `0x100b1`:
   100 MHz, 40-ohm drive, fast slew) for stronger DDR52/HS52 eMMC signal integrity.
4. **Network checks:** verified `CONFIG_NET_RX_BUSY_POLL=y` and `CONFIG_PTP_1588_CLOCK=y` are already
   enabled by default (`default y` / `default ETHERNET`) in `v6.12.120` under `!PREEMPT_RT`.

### F45 (RT PERFORMANCE — FIXED in Round 7, `sp16-rt-tune`) — Live HAL-04 SMP IRQ affinity (`--apply`)
Added `--apply [--proc-interrupts <file>] [--irq-dir <dir>]` to [`initramfs/rt_audio/sp16-rt-tune.c`](../initramfs/rt_audio/sp16-rt-tune.c)
so userspace can apply `sp16_irq_affinity_mask_for_name()` (Core 0/1/2, keeping Core 3 0-IRQ) directly to
`/proc/irq/<N>/smp_affinity` at boot while cleanly skipping non-migratable per-CPU/IPI IRQs.

### F46 (AUDIO STABILITY — FIXED in Round 8, `0011` + DTS) — Configurable `fsl_ssi` FIFO watermark (`<4>`)
On i.MX6Q SSI 15-word FIFOs, `SFCSR.TFWM0` requests TX DMA when `>= wm` slots are empty and `SFCSR.RFWM0`
requests RX DMA when `>= wm` words are present. Stock mainline `fsl_ssi.c:1587` hardcodes `fifo_watermark = 8` and
`dma_maxburst = 8`, leaving only `15 - 8 = 7` words (`9.9 µs` on `SSI1` 16ch × 16-bit TDM256 @ 44.1 kHz) of hardware
FIFO headroom before underrun (`TUE0`), and sets ALSA `period_bytes_min = maxburst × 8 = 64` bytes.
**Fix:** [`kernel/patches/0011-asoc-fsl-ssi-configurable-fifo-watermark.patch`](../kernel/patches/0011-asoc-fsl-ssi-configurable-fifo-watermark.patch)
adds optional DT property `fsl,fifo-watermark` (validated `1 .. fifo_depth - 2`), and `&ssi1..3` in
[`imx6q-toraiz-sp16.dts`](../kernel/dts/imx6q-toraiz-sp16.dts) set `fsl,fifo-watermark = <4>;`:
- Increases TX underrun and RX overrun margin from 7 to **11 words** (`15.6 µs` on `SSI1`, `124.7 µs` on `SSI2/3`, **+57% headroom**);
- Uses power-of-2 4-word bursts dividing 16ch TDM evenly and halves `period_bytes_min` to 32 bytes;
- Preserves single-FIFO ROM-script SDMA compatibility.

### F47 (RT LATENCY — FIXED in Round 8, DTS + `launch-kernel.sh`) — Active `threadirqs` & kexec cmdline parity
1. Although `CONFIG_IRQ_FORCED_THREADING=y` was enabled in `sp16.config`, Linux `6.12.120` `kernel/irq/manage.c:28-36`
   leaves `force_irqthreads_key` disabled at runtime unless `threadirqs` is on the kernel command line. Without it,
   FEC Ethernet, IPU DRM display, USB EHCI, eMMC SDHCI, SPI, and I2C handlers run in hard-IRQ context and preempt
   `SCHED_FIFO` audio threads on Cores 0–2.
2. When [`bootmenu-app/launch-kernel.sh`](../bootmenu-app/launch-kernel.sh) constructs a fallback `CMDLINE` for
   `sp16_fb_paddr=` or `fec.macaddr=`, `kexec_ram.ko` overrides DTB `chosen/bootargs`, which previously dropped
   `irqaffinity=0-2`.
**Fix:** Added `threadirqs` to `chosen/bootargs` (`"nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs"`) and
aligned both fallback `CMDLINE` paths in `launch-kernel.sh` to preserve `irqaffinity=0-2 threadirqs`.

### F48 (RT KERNEL CONFIG — FIXED in Round 8, `sp16.config`) — RCU boost delay, RT cgroups, PM debug, and KSM
Verified against pristine `v6.12.120` Kconfig and `imx_v6_v7_defconfig`:
- `CONFIG_RCU_BOOST_DELAY=50`: lowers RCU priority-boost delay from 500 ms (`kernel/rcu/Kconfig:215`) to 50 ms
  for 10× faster recovery of preempted RCU readers under heavy RT audio load;
- `# CONFIG_RT_GROUP_SCHED is not set`: prevents cgroup RT bandwidth blocks for userspace `SCHED_FIFO` audio apps;
- `# CONFIG_SCHED_AUTOGROUP is not set`: removes desktop TTY session grouping scheduling variance;
- `# CONFIG_PM_DEBUG is not set`: overrides `imx_v6_v7_defconfig` `PM_DEBUG`/`PM_TEST_SUSPEND` debug overhead;
- `# CONFIG_KSM is not set`: eliminates periodic Kernel Samepage Merging scan/page-fault jitter.

### F49 (RT ISOLATION — FIXED in Round 8 / 12 / 13, `sp16_rt_guard.c` + `sp16-rt-tune.c`) — Core-2 USB IRQs, prio-90/80 IRQ threads, opt-in RT unthrottling
1. Verified in `v6.12.120` `drivers/usb/chipidea/ci_hdrc_imx.c:350` that ChipIdea registers IRQ names via
   `dev_name(&pdev->dev)` (`2184000.usb` / `2184200.usb`), which missed `core2_names[]` (`ehci`, `ci_hdrc`) and fell
   through to Core 0. Added `"2184000"`, `"2184200"`, and PR #20's `"s1r72"` to `core2_names[]` in
   [`sp16_rt_guard.c`](../initramfs/rt_audio/sp16_rt_guard.c), and replaced bare `"spi"` with explicit ECSPI
   addresses (`2008000`, `2010000`, `2018000`).
2. Under `threadirqs`, all threaded IRQs default to `SCHED_FIFO` priority 50 (`kernel/sched/syscalls.c:847`),
   allowing user RT threads or sibling IRQ threads on Core 1 to preempt `sdma`/`ssi` completion and stall cyclic
   `BD_DONE` refill (`imx-sdma.c:914`), while leaving MIDI UART2 and panel SPI threads below user RT threads.
   `sp16-rt-tune --apply` (with optional `--proc-root <dir>`, `--rt-runtime-file <path>`, and `--unthrottle-rt`)
   boosts Core-1 `irq/*-sdma*` / `irq/*-ssi*` threads to `SCHED_FIFO` **90** and Core-2 MIDI/SPI I/O IRQ
   threads (`uart2`/`21e8000`, `ecspi`/`2008000`/`2010000`/`2018000`) to `SCHED_FIFO` **80** (`#ifdef __linux__`),
   while leaving Linux's 950 ms/s RT-throttle safety net enabled by default unless `--unthrottle-rt` is passed.

### F50 (VERIFIED AUDIO DMA/CODEC INVARIANTS — Round 8 audit)
First-hand inspection of `v6.12.120` audio/DMA sources confirms three load-bearing dropout protections already hold:
1. `include/linux/dma/imx-dma.h:47-51` defines `DMA_PRIO_HIGH = 0`, `DMA_PRIO_MEDIUM = 1`, `DMA_PRIO_LOW = 2`,
   and `imx6qdl.dtsi` already configures `ssi1`–`ssi3` at priority `0` (highest SDMA hardware priority `3`), above
   `ecspi1`/`ecspi3` (`1`/`2` -> hardware priority `2`/`1`).
2. `drivers/dma/imx-sdma.c:893-901` invokes cyclic PCM callbacks (`snd_pcm_period_elapsed()`) directly from
   interrupt context with byte-accurate `residue` (`sdma_tx_status()`), avoiding tasklet deferral and `SNDRV_PCM_INFO_BATCH`.
3. `sound/soc/codecs/ak4458.c:696,811,825` keeps `idle_bias_on = 1` on `ak4458`/`ak4452`, preventing costly I2C
   runtime-suspend regcache resync stalls between streams (in addition to `0003`'s `NOPM` DAC widgets and soft-mute bypass).

### F51 (MEMORY / ZERO-HIGHMEM — FIXED in Round 14, `sp16.config`) — `CONFIG_VMSPLIT_2G=y` + `# CONFIG_HIGHMEM is not set`
With `imx_v6_v7_defconfig`'s default `VMSPLIT_3G` + `HIGHMEM=y`, ~248 MiB of the SP-16's 1 GiB DDR3
(`0x10000000..0x4FFFFFFF`) sits above the 760 MiB lowmem ceiling (`PAGE_OFFSET = 0xC0000000`), forcing
`kmap_atomic` page-table updates and IPI TLB flushes plus DMA bounce-buffer copies under heavy sample-RAM
loads. Switching [`sp16.config`](../kernel/configs/sp16.config) to `CONFIG_VMSPLIT_2G=y` and
`# CONFIG_HIGHMEM is not set` direct-maps all 1 GiB DDR3 in kernel lowmem (`0x80000000..0xBFFFFFFF`, matching
stock `3.0.101`) while preserving ~1 GiB `vmalloc`/MMIO headroom and 2 GiB userspace VA per process.

### F52 (AUDIO / LIVE-PERFORMANCE HYGIENE — FIXED in Round 14, `sp16.config`) — NEON, dynamic ALSA minors, USB printk & image trim
1. Enabled `CONFIG_KERNEL_MODE_NEON=y` and `CONFIG_SND_DYNAMIC_MINORS=y` (removes the 8-card/minor ALSA
   ceiling for external USB MIDI/audio gear alongside the 3 built-in cards).
2. Explicitly disabled `CONFIG_USB_ANNOUNCE_NEW_DEVICES` (set `=y` in `imx_v6_v7_defconfig`) to eliminate
   multi-line USB hotplug `printk` bursts on the 115200-baud serial console during live performance.
3. Explicitly disabled 18 unused built-in codecs, ASoC card glue, foreign DMA/SPI controllers, external PMIC
   watchdogs, and secondary crypto engines inherited from `imx_v6_v7_defconfig` (`SND_SOC_FSL_ASRC`,
   `EUKREA_TLV320`, `IMX_ES8328`, `IMX_SGTL5000`, `FSL_ASOC_CARD`, `AC97_CODEC`, `CS42XX8_I2C`, `TLV320AIC3X_I2C`,
   `WM8960`, `WM8962`, `FSL_EDMA`, `MXS_DMA`, `SPI_FSL_QUADSPI`, `SPI_FSL_DSPI`, `DA9062_WATCHDOG`,
   `RN5T618_WATCHDOG`, `CRYPTO_DEV_SAHARA`, `CRYPTO_DEV_MXS_DCP`) to tighten Cortex-A9 32 KiB L1I cache
   footprint and shrink `zImage-sp16-dtb`.

### F53 (VERIFIED SILICON / BUS / DMA / NETWORK INVARIANTS — Round 14 audit)
First-hand inspection of `v6.12.120` confirms six underlying latency/stability invariants are already satisfied:
1. **CPU & L2 errata:** `SOC_IMX6Q`/`SOC_IMX6` automatically select `ARM_ERRATA_764369`, `754322`, `775420`, and
   `PL310_ERRATA_769419` plus `CONFIG_SRAM=y` (`arch/arm/mach-imx/Kconfig`).
2. **Audio pointer accuracy:** `imx-sdma.c:2359` advertises `DMA_RESIDUE_GRANULARITY_SEGMENT` (not `_DESCRIPTOR`),
   so `soc-generic-dmaengine-pcm` keeps hardware byte residue active without `SNDRV_PCM_INFO_BATCH`.
3. **Full-speed USB MIDI hub scheduling:** `USB_EHCI_TT_NEWSCHED` defaults `y` (`drivers/usb/host/Kconfig`),
   allowing multiple full-speed USB MIDI/audio endpoints behind a USB 2.0 hub in the same microframe.
4. **Zero Ethernet RX coalescing lag:** `fec_imx6q_info` (`fec_main.c`) omits `FEC_QUIRK_HAS_COALESCE`, so FEC
   delivers Sync/Link/DriftNet UDP frames immediately without the 1 ms `FEC_ITR_ICTT_DEFAULT` coalescing delay.
5. **Panel/DAC/touchstrip SPI arbitration:** `spi_imx_can_dma()` (`spi-imx.c:233-253`) uses SDMA (hw prio `2`/`1`,
   below SSI audio's `3`) only when `transfer->len >= fifo_size` (64 words) — i.e., 128-byte panel LED/bitmap DMA,
   while 2-byte DAC7811 and touchstrip transfers use zero-overhead PIO.
6. **Block I/O schedulers:** `MQ_IOSCHED_DEADLINE` and `MQ_IOSCHED_KYBER` both default `y` (`block/Kconfig.iosched`).

### F54 (HIL-GATED CANDIDATE — SDMA OCRAM DESCRIPTORS `iram = <&ocram>;`)
First-hand check of `v6.12.120` `drivers/dma/imx-sdma.c:1388,1418,2139,2330` and
`Documentation/devicetree/bindings/dma/fsl,imx-sdma.yaml:129-131` shows `imx-sdma` supports `iram = <&ocram>;`
to allocate the SDMA Channel Control Block (~4.5 KiB) and all cyclic audio Buffer Descriptors inside i.MX6Q's
256 KiB zero-wait-state on-chip OCRAM (`0x00900000`, `CONFIG_SRAM=y` already enabled), isolating DMA descriptor
reads/writes from DDR3 refresh/graphics contention. (`imx6qdl.dtsi` currently wires `iram = <&ocram>;` only on
`vpu@2040000` at line 498 — disabled on SP-16 — leaving all 256 KiB of OCRAM unused and available for a future
HIL-gated `&sdma { iram = <&ocram>; };` experiment, which would log `"alloc bd from iram."` alongside `F39`
dual-FIFO type `22`.)

### F55 (VERIFIED — `0010` UART2 `RXTL` PATH, `0009` INIT ORDER & FINAL SUBSYSTEM TRIM — Round 15)
1. Verified first-hand in `v6.12.120` `drivers/tty/serial/imx.c` (lines 1451, 1481, 1947, 2039, 2227) that every
   `imx_uart_setup_ufcr()` caller in PIO/serdev operation uses `sport->rxtl`, so `0010`'s
   `fsl,rx-trigger-level = <1>` survives port startup, `set_termios`, DMA exit, and resume under `serdev`/`serial-midi`.
2. Verified `0009` + `0011` ordering in `fsl_ssi_probe()`: `devm_regmap_init_mmio_clk("ipg")` and
   `fsl_ssi_imx_probe()` both complete before `fsl_ssi_hw_init()`.
3. Disabled 23 additional non-SP-16 built-ins inherited from `imx_v6_v7_defconfig` (`CAN`, `IIO`,
   `DRM_IMX_HDMI`/`DRM_DW_HDMI_CEC`, 9 foreign PMIC regulators, 10 foreign RTCs), retaining `RTC_DRV_SNVS`,
   `REGULATOR_PFUZE100`/`ANATOP`/`FIXED_VOLTAGE`/`GPIO`, and `INPUT_TOUCHSCREEN`.

### F56 (HIGH IMPACT — PURE ARMv7-A CORTEX-A9 CODEGEN, NATIVE BARRIERS, `TPIDRURO` & i.MX6Q-ONLY TRIM — Round 16)
Verified first-hand in `v6.12.120` `arch/arm/configs/imx_v6_v7_defconfig:15-26,206-209,415-419`,
`arch/arm/Kconfig.platforms:36-47`, `arch/arm/Kconfig:930-932`, `arch/arm/Makefile:63-128`,
`arch/arm/include/asm/barrier.h:18-35`, and `arch/arm/include/asm/cacheflush.h:121`:
1. Previously `CONFIG_ARCH_MULTI_V6=y` + `SOC_IMX31=y` (`select CPU_V6`) forced the entire kernel to compile
   with `-march=armv6k -mtune=arm1136j-s -D__LINUX_ARM_ARCH__=6`, disabled `CONFIG_CURRENT_POINTER_IN_TPIDRURO`
   (`-mtp=cp15`), emitted CP15 `mcr p15, 0, r0, c7, c10, 5/4` full-system stalls for every `dmb`/`dsb`/`isb`
   (ignoring `ish`/`ishst`/`osh`/`oshst` domains), and forced `MULTI_CACHE`/`MULTI_TLB`/`MULTI_USER`/`MULTI_ABORT`
   indirect vtable dispatch on every `dma_sync_*`, cache flush, TLB shootdown, and `switch_mm`.
2. Setting `CONFIG_ARCH_MULTI_V7=y` + `# CONFIG_ARCH_MULTI_V6 is not set` in
   [`sp16.config`](../kernel/configs/sp16.config) switches the whole kernel to `-march=armv7-a -D__LINUX_ARM_ARCH__=7`,
   drops `-mtune=arm1136j-s`, auto-enables `CONFIG_CURRENT_POINTER_IN_TPIDRURO=y` (`-mtp=cp15`), enables
   native domain-scoped ARMv7 barriers (`dmb ish`/`ishst`/`osh`/`oshst`, `dsb st`, `isb`), and switches
   cache/TLB/MM operations to direct ARMv7 calls.
3. Replaced the no-op `# CONFIG_SOC_IMX5 is not set` (hidden symbol selected by `SOC_IMX50/51/53`) with
   `# CONFIG_SOC_IMX50/51/53`, `# CONFIG_SOC_IMX6SL/SLL/SX/UL`, `# CONFIG_SOC_IMX8M`, and
   `# CONFIG_PINCTRL_IMX8M*`/`CLK_IMX8M*` (also dropping `ARM_GIC_V3` selected by `SOC_IMX8M`), keeping
   `CONFIG_SOC_IMX6Q=y` (`ARM_ERRATA_764369`, `754322`, `775420`, `PL310_ERRATA_769419`, `HAVE_ARM_SCU`,
   `HAVE_ARM_TWD`, `PINCTRL_IMX6Q`, `SRAM`).

### F57 (VERIFIED CLEAN — AK5386, AUDMUX, S1R72V27 USB-B, CHIPIDEA/EHCI, I2C, eMMC, `NO_HZ_FULL`/RCU & HARD-FLOAT RT TOOLING — Round 16)
1. `sound/soc/codecs/ak5386.c`: `.idle_bias_on = 1`, no `reset-gpio` in DTS (zero `hw_params`/`hw_free` overhead),
   `I2S` + `S16/S24/S32`.
2. `sound/soc/fsl/imx-audmux.c`: configures all 6 ports once at probe, zero runtime overhead.
3. [`0012`](../kernel/patches/0012-usb-gadget-udc-add-epson-s1r72v27.patch) (`s1r72v27_udc.c`): zero
   `udelay`/`mdelay` inside `s1r72xxx_usbc_irq` (probe/reset only); `EPa..EPe` advertise `type_iso = true`
   (HS 1024 B / FS 1023 B) and `imx_v6_v7_defconfig:349-366` builds `CONFIG_USB_CONFIGFS=y` +
   `F_UAC1`/`F_UAC2`/`F_MIDI`/`F_MASS_STORAGE`/`F_NCM`/`F_ACM` as `=y` (built-in); `&usbotg`/`&usbh1` both use
   `dr_mode = "host"`, so `ci_hdrc_gadget_init()` is skipped (`drivers/usb/chipidea/core.c:1162`) and `s1r72v27`
   would be the sole UDC once `&weim` is enabled (node currently `disabled`).
4. `drivers/usb/chipidea/Kconfig:26`: `CONFIG_USB_CHIPIDEA_HOST` auto-selects `CONFIG_USB_EHCI_ROOT_HUB_TT=y`
   alongside `CONFIG_USB_EHCI_TT_NEWSCHED=y` for USB-A audio/MIDI hubs.
5. `drivers/i2c/busses/i2c-imx.c:63`: `DMA_THRESHOLD = 16`, so 2-byte AK4458/AK4452/PFUZE100 writes stay PIO
   and never contend with SSI SDMA.
6. `drivers/mmc/host/sdhci-esdhc-imx.c`: i.MX6Q uSDHC3 ADMA2 with `ERR004536`/`BROKEN_AUTO_CMD23` handled
   in-driver.
7. `kernel/time/Kconfig:118-130` + `kernel/rcu/Kconfig:279-289`: `CONFIG_NO_HZ_FULL=y` auto-selects
   `RCU_NOCB_CPU`, `VIRT_CPU_ACCOUNTING_GEN`, `IRQ_WORK`, `CPU_ISOLATION`; `RCU_NOCB_CPU_CB_BOOST` intentionally
   remains `n` to prevent FIFO callback-flood stalls.
8. [`build-initramfs.sh`](../initramfs/build-initramfs.sh): builds `/bin/sp16-rt-tune` with
   `arm-linux-gnueabihf-gcc -static -std=c99 -Wall -Wextra -Werror -O2` (hard-float VFPv3, enabling real
   `vmrs`/`vmsr fpscr` in `sp16_fpscr_enable_current_thread()`).

### F58 (CRITICAL BUG FIX — `0012` `s1r72v27_udc.c` HUNK-HEADER TRUNCATION — Round 17)
1. CI Wave 4 compilation of `bf5650b` revealed 3 `-Wunused-function` warnings in `s1r72v27_udc.c`
   (`s1r72xxx_usbc_probe`, `s1r72xxx_usbc_remove`, `s1r72xxx_usbc_shutdown`).
2. Root cause: Round 9's F40 hardening added 18 lines to `s1r72v27_udc.c` in
   [`0012`](../kernel/patches/0012-usb-gadget-udc-add-epson-s1r72v27.patch) without updating `@@ -0,0 +1,5356 @@`
   (actual 5374 lines), causing `patch -p1` to stop at line 5356 and silently drop `s1r72xxx_usbcd_driver`,
   `module_platform_driver(s1r72xxx_usbcd_driver)`, and `MODULE_LICENSE("GPL")` so USB-B never registered.
3. Fixed the hunk header to `@@ -0,0 +1,5374 @@`; verified `usbc_lsi_init()` returns `-ENODEV` in <= 30 µs on
   unpopulated QEMU `sabrelite`.

### F59 (THERMAL 40–45 °C & LOW-LATENCY HOT-PATH TUNING — Round 17)
1. (Later changed to `HZ_100` for the same reason.) `CONFIG_HZ_1000=y` -> `CONFIG_HZ_250=y` in [`sp16.config`](../kernel/configs/sp16.config): first-hand audit of
   `v6.12.120` `kernel/time/tick-sched.c:1200-1208` shows `nohz_full=3` causes `can_stop_idle_tick(0, ts)` to
   always return `false` on `CPU 0` (`tick_do_timer_cpu`). Switching to `250 Hz` cuts mandatory Core-0
   `WFI`/PL310 standby wakeups and Core-1/2 tick interruptions 4× with zero audio/MIDI latency penalty (SDMA
   IRQ-driven PCM, sub-µs `HIGH_RES_TIMERS` + `SND_SEQ_HRTIMER_DEFAULT`, `PREEMPT`).
2. Disabled unused silicon blocks defaulting to `status = "okay"` in `imx6q.dtsi`/`imx6qdl.dtsi` in
   [`imx6q-toraiz-sp16.dts`](../kernel/dts/imx6q-toraiz-sp16.dts): `&ipu2` (second IPU; `drm_of_component_probe()`
   at `drivers/gpu/drm/drm_of.c:133` skips unavailable ports cleanly), `&asrc` (`CONFIG_SND_SOC_FSL_ASRC` off),
   and `&dma_apbh` (serves only raw NAND; `&gpmi` disabled).
3. Disabled Cortex-A9 `# CONFIG_HARDEN_BRANCH_PREDICTOR is not set` (`BPIALL` on every `switch_mm`,
   `arch/arm/mm/proc-v7.S:613`) and `# CONFIG_HARDEN_BRANCH_HISTORY is not set` for this dedicated single-user
   hardware audio sampler.
4. Disabled unused hot-path runtime hooks/subsystems: `NETFILTER`, `BPF_SYSCALL`, `CGROUP_BPF`, `KPROBES`,
   `QUOTA`, `TEE`, `OPTEE`, `RC_CORE`, `USB_CHIPIDEA_UDC` (`&usbotg`/`&usbh1` host-only), `SCSI_LOGGING`.

### F60 (40–45 °C THERMAL ARCHITECTURE & HIL-GATED FALLBACK LEVERS — Round 17)
1. Verified active baseline power-saving features: `cpu_v7_do_idle()` (`arch/arm/mm/proc-v7.S:78`) executes
   `dsb; wfi` (gating idle Cortex-A9 core clocks), `arch/arm/mm/cache-l2x0.c:1280` enables
   `L310_DYNAMIC_CLK_GATING_EN | L310_STNDBY_MODE_EN` by default, `clk_disable_unused()` gates unused IP blocks,
   and `imx_thermal` (`drivers/thermal/imx_thermal.c:575,658`) probes cleanly with `CONFIG_CPU_FREQ` off (exposing
   `/sys/class/thermal/thermal_zone0/temp` and arming critical thermal shutdown).
2. Stock `3.0.101` runs `39–42 °C` at `996 MHz / 1.25 V` because its BSP idle enters `WAIT_UNCLOCKED` when all
   cores are idle, whereas mainline pins `# CONFIG_CPU_IDLE is not set` (Wave 7 `FEC_OPEN_1` freeze + `ERR006687`
   + `test_wave4_mainline.py:682`) and `# CONFIG_CPU_FREQ is not set` (`test_wave8_silicon_audio.py:832`).
3. If live hardware `thermal_zone0/temp` still exceeds `45 °C`, two HIL-gated fallback levers exist:
   - **Fixed `792 MHz` OPP** (~20% lower dynamic ARM power at `1.25 V`, or ~33% lower at `1.15 V` on `PFUZE100 SW1AB`,
     with zero dynamic DVFS audio dropout jitter — preferred over `ondemand` scaling).
   - **Safe `cpuidle-imx6q` `WAIT_UNCLOCKED` when `eth0` is down** (~0.3–0.5 W / ~3–6 °C idle reduction; requires
     proving `CCM_CLPCR=0x79` prevents Wave 7 freeze, noting `fec_main.c` `ERR006687` disables `WAIT_UNCLOCKED`
     while `eth0` is up, plus coordinated `test_wave4_mainline.py` update).

---

## 3. HIL checklist (consolidated: W7 open items + Rounds 6–17)

1. Stage 5B: SSI1–3 / ECSPI1–3 DMA probes clear; confirm `VMSPLIT_2G` (`0` HighTotal, 1 GiB DDR3 in lowmem) and
   evaluate adding `&sdma { iram = <&ocram>; };` (`"alloc bd from iram."`, **F54**) alongside dual-FIFO type `22`;
   re-measure `0009` (kexec SSI sanitize),
   `0011` (`SFCSR` watermark `4` = `0x00440044`), and `threadirqs` A/B on the unit; ALSA Triple-SSI cards (`ak4458audio`,
   `ak4452audio`) match single-FIFO 44,099.86 Hz 0-xrun baseline; `/dev/spidev0.1` panel pads verified; confirm
   44.1 kHz constraint (`0008`) and AK4452 regmap (`0007`, `0x07=0x03` POR); `sp16-dsf-probe` (`ERR-11` pin 133 = 0,
   `RED-09` teardown); run `sp16-rt-tune --apply` (confirm `rt_irqs_boosted > 0` for Core-1 audio prio 90 +
   Core-2 MIDI/SPI prio 80, `rt_runtime=unchanged` by default, `2184000.usb` -> Core 2 `0x4`) and measure
   32/64-frame zero-xrun playback/capture + Core-3 `cyclictest p99 < 150 µs` (tracers `PSI`/`timerlat`/`osnoise` ready).
2. Audio wire truth (F5/F21/F39): scope CY2302 output (45.1584 MHz, PLL4 bypassed), SSI1 BICK
   (11.2896 MHz = 256fs), SSI2/3 BICK (2.8224 MHz = 64fs); confirm SSI1 STMSK reads `0xffff0000` and
   SSI2/3 STMSK/SRMSK read `0` (`0009`); later evaluate `IMX_DMATYPE_SSI_DUAL` (**`22`**, not `10`).
3. DIN MIDI (`&uart2`, F43): confirm PIO `RXTL=1` (`0010`) delivers single-byte `0xF8`/Note-On events
   without 2.56 ms aging delay.
4. Front USB-A stick re-enumeration post-kexec (F3/F17): verify `reg_usb_otg_vbus` (`GPIO4_IO15`
   active-HIGH) eliminates error `-71`; verify USB audio/MIDI + exFAT + HID devices enumerate cleanly.
5. eMMC negotiated 3.3 V mode (HS52 vs DDR52) with `0x170b1` drive (F2/F44) and `LDB-WVGA` display (F44).
6. Thermal (F1/F12/F59/F60): confirm `anatop:tempmon` zone registers and critical trip reads cleanly, and measure
   `/sys/class/thermal/thermal_zone0/temp` at idle and under 64-frame audio load against the `40–45 °C` target
   (evaluating fixed `792 MHz` OPP or `eth0`-down `cpuidle` if needed).
7. DSF link & pin 133 (F4/F7/F18): confirm SSI3-slaved-to-SSI2 DSF loop and `tristan/dsf-pins` release;
   `LMT_xOFF` (`GPIO5_IO06`) and `MIDI_PASS` (`GPIO1_IO05`) verified.
8. Wave 9 init hang (F29/F37): initramfs `init` restored to `origin/main` pending Tristantinus's hardware-proven
   init PR (keeper `setsid()` retained).
9. Stage 5A (`etnaviv` / `pd_pu`, F38) & PR #20 USB-B (`s1r72v27`, F40): pre-mapped loader `g_mmio.anatop`
   `REG1_TARG=0x1F` preset + `&reg_pu regulator-always-on;` landed; `&weim` S1R72V27 (`0012` yielding IRQ budget)
   ships dormant (`status = "disabled";`, driver `=y`). Confirm `sel==0x1F` on hardware before restoring
   `pd_pu`/`&gpu_*`; flip `&weim` to `"okay"` only after the PR #20 XINT-polarity / pull-up / iso-IN HIL checks.
   `threadirqs` A/B (F36/F47) rides this session.

## 4. Bottom line

Rounds 6–17 brought the patch queue, config, DTS, loader, and RT tooling to spec parity, hardware alignment, and
all-green CI: `0001`/`0003` conflict fixed and AK4452 Note-34 regmap isolated in [`0007`](../kernel/patches/0007-asoc-ak4458-cap-ak4452-regmap.patch)
(preserving `0x07 = 0x03` POR), `imx-sp16` locked to 44.1 kHz with LIFO `devm` cleanup in [`0008`](../kernel/patches/0008-asoc-imx-sp16-constrain-44100-and-cleanup.patch),
`fsl_ssi` kexec register sanitization and pre-IRQ init in [`0009`](../kernel/patches/0009-asoc-fsl-ssi-clean-kexec-state.patch),
sub-ms `uart2` DIN MIDI RX trigger (`RXTL=1`, PIO) in [`0010`](../kernel/patches/0010-serial-imx-low-latency-rx-trigger.patch),
configurable SSI FIFO watermark (`fsl,fifo-watermark = <4>`, single-FIFO 11-word / +57% underrun margin) in [`0011`](../kernel/patches/0011-asoc-fsl-ssi-configurable-fifo-watermark.patch),
and hardened S1R72V27 USB-B UDC with fixed full hunk registration and non-latching IRQ budget recovery in [`0012`](../kernel/patches/0012-usb-gadget-udc-add-epson-s1r72v27.patch);
`CONFIG_ARCH_MULTI_V7=y` / `# CONFIG_ARCH_MULTI_V6 is not set` pure ARMv7-A Cortex-A9 codegen (`-march=armv7-a`, `TPIDRURO`, domain barriers, direct cache/TLB calls), `!HARDEN_BRANCH_PREDICTOR`/`!HARDEN_BRANCH_HISTORY`, `CONFIG_VMSPLIT_2G=y` / `# CONFIG_HIGHMEM is not set`, `CONFIG_KERNEL_MODE_NEON=y`, `CONFIG_HZ_250=y`,
`CONFIG_RCU_BOOST_DELAY=50`, `!RT_GROUP_SCHED`/`!SCHED_AUTOGROUP`/`!PM_DEBUG`/`!KSM`/`!USB_ANNOUNCE_NEW_DEVICES`,
`CONFIG_SND_DYNAMIC_MINORS=y`, `CONFIG_PSI`/`FTRACE`/`TIMERLAT_TRACER`, unused SoC (`IMX50/51/53`, `IMX6SL/SLL/SX/UL`, `IMX8M*`, `VF610`, `LS1021A`), hot-path hook (`NETFILTER`/`BPF`/`KPROBES`/`QUOTA`/`OPTEE`/`CHIPIDEA_UDC`), and 41 unused built-in drivers/subsystems trimmed (`CAN`/`IIO`/`HDMI`, foreign codecs/DMA/SPI/WDT/PMIC/RTC/crypto),
built-in `S1R72V27` UDC, USB audio/MIDI + `SND_SEQUENCER` hrtimer, exFAT/UTF-8, HID, and `MAGIC_SYSRQ` in [`sp16.config`](../kernel/configs/sp16.config);
`irqaffinity=0-2 threadirqs` synced between [`imx6q-toraiz-sp16.dts`](../kernel/dts/imx6q-toraiz-sp16.dts) and
[`launch-kernel.sh`](../bootmenu-app/launch-kernel.sh); stock PR #19 `pinctrl_ecspi1` panel pads, `reg_usb_otg_vbus`,
`&reg_pu regulator-always-on;` with pre-mapped loader `ANATOP` bypass preset, dormant `&weim` S1R72V27 (driver `=y`, node `disabled` until EIM HIL), disabled unused `&ipu2`/`&asrc`/`&dma_apbh`, 300 kHz `i2c1`,
stock `LDB-WVGA` timings + sync polarities, and 100 MHz `usdhc3` drive in the DTS; and precision ECSPI1/3/5 + USB
Core-2 IRQ routing, prio-90 audio + prio-80 MIDI/SPI IRQ boosting, and opt-in `--unthrottle-rt` in
[`sp16_rt_guard.c`](../initramfs/rt_audio/sp16_rt_guard.c) / [`sp16-rt-tune.c`](../initramfs/rt_audio/sp16-rt-tune.c).