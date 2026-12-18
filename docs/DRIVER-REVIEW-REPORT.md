---
id: driver-review-report
title: "Driver Review Report: review/driver-stability verification pass"
type: review-report
version: "1.0.0"
status: active
date: "2026-12-17"
branch: "review/driver-stability"
base_commit: "973a691"
clean_room_policy: "INV-FW-03"
---

# Driver Review Report (`review/driver-stability`)

> **Scope:** every driver surface in [`kernel/dts/imx6q-toraiz-sp16.dts`](../kernel/dts/imx6q-toraiz-sp16.dts),
> [`kernel/configs/sp16.config`](../kernel/configs/sp16.config), the patch queue, and the runtime C —
> verified for maximum stability and performance on the physical SP-16, then stored here per the review
> branch contract. This pass re-verified the committed audio/SPI fixes **and** extended the sweep to every
> surface the first pass did not cover.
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
| `dai-link@0` (AK4458 TDM256) | **ACCURATE (slot mask fixed in round 3, F21)** | `fsl_ssi.h` `DC(x)=(x-1)<<8` → 16-word frame = stock's field 15; BCLK search exact at pm=1 from the 45.1584 MHz pad (stock's live STCCR `0xEF01`); chip regs = stock `0x8D`/`0x8D`; patch 0001 writes `DIF_32BIT_LSB` when TDM (Table 13 Note 32); even-slot pairing matches the atlas's slot map; slot masks now `0xffff0000`-equivalent (F21) |
| `dai-link@1` (stereo I/O) | **ACCURATE** | `DC(2)` → 2-word frame = stock; `WL(24)` field 11 = stock; forced-32 I2S-master rule → BCLK 64fs; chip `DIF_24BIT_I2S` = stock `0x87`; 2ch S24_LE contract preserved (upstream would `-EINVAL` it) |
| `dai-link@2` (DSF) | **PENDING REBASE onto PR #14 (F4)** | Stock runs the AK4452 as clock master (`CBM_CFM`); mainline `ak4458.c` refuses `CBP_CFP` (no provider mode), so this DTS keeps SSI3 as the clock master (the same 45.1584 MHz root, same 64fs rate) — but the merged `imx-sp16` machine driver (PR #14, hardware-verified) makes SSI3 + codecs consumers slaved to SSI2, which supersedes this arrangement on rebase. Stock's audmux values recorded verbatim (F4) |
| patch 0001 (AK4452 + hw_params) | **ACCURATE** | Regmap capped at 0x10 (Note 34), stock cache shape, DAC1-only controls; `ak4458.c` accepts `CBC_CFC` for all three links |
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
**Decision (this branch):** keep SSI3 as the clock master — mainline-native, internally consistent with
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

### F7 (MINOR) — two GPIO semantics unpinned
`LMT_xOFF` (GPIO5_IO06, T24) is not hogged and its boot state is unverified; `MIDI_PASS`
(GPIO1_IO05) is hogged low with its THRU-gate polarity unpinned. Both are candidates for the QRT1001
pass and possible hog additions for stock parity.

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

### F12 (NOTE) — PREEMPT=y, not PREEMPT_RT
The cyclictest p99 < 150 µs target on Core 3 is plausible with PREEMPT + `nohz_full=3 rcu_nocbs=3` but
the RT patch is the real guarantee. Evaluate with Stage 5B HIL numbers before considering the churn.

### F13 (NOTE) — ramoops warm-reset window
Stock U-Boot relocates over `0x4ff00000` on warm WDOG1 resets; the candidate window
`0x4f000000..0x4fefffff` (above stock MemTotal, below U-Boot relocation) is recorded in W7 for a future
wave.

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

### F17 (CORRECTED) — front USB-A invokes muxing, but so does the USB-B
The first-pass framed the USB-B as untouched by the stick port's host role. The KB (`FACT-05-07`) shows
the top USB-A host is driven by the i.MX6Q EHCI through the TPS2557DRB, and `USBPWR_EN` is **ball V5**
— the CEC maps V5 to `GPIO4_IO15` (ALT5 GPIO, input/PD). So the stick port's VBUS switch enable *is*
GPIO4_IO15 on KEY_COL5, available to the kernel; it is currently unmodeled in the DTS ("left as
stock/U-Boot set it"). The USB-B rear port (IC4100 Epson S2R72V27, 16-bit EIM, IRQ 381) is a separate
device controller — the i.MX's `dr_mode = "host"` does not take its role, exactly as the DTS comment
states. The F3 action narrows to: model GPIO4_IO15 as the stick port's `vbus-supply` fixed regulator (or
confirm the stock state still holds post-kexec).

### F18 (NEW) — MIDI THRU polarity resolved; the hog's low is safe
The KB (`FACT-05-03`, `[OBSERVED-HW-LIVE]`): IC3201 `DIN_MIDI_THRU_GATE` muxes DIN OUT between
`UART2_TX_DATA` and post-optocoupler `MIDI_RXD` via `/proc/midi_through` (`1` = THRU, `0` = UART2),
controlling GPIO1_IO05. Our hog drives it `output-low` = UART2 (the serial MIDI driver) — the safe
default for this kernel, and consistent with the H-05 contract (reads float the gate). The THRU mode
is simply not modeled here; nothing to change. (This also pins F7's `MIDI_PASS` half.)

### F19 (NEW) — the only [OBSERVED-HW-LIVE] watchdog fact is a test point
WDOG1's ball is **T2 = GPIO1_IO09** (CEC: `GPIO_9 T2 NVCC_GPIO`, ALT5 `GPIO1_IO09`; the KB's test-point
map independently lists `T2 (GPIO1_IO09 wdog1)`). So the watchdog's B pad *is* muxable to a GPIO for
monitoring, and the reset path can be probed without guessing. The H-05 forbidden set {5, 93, 126, 133,
134, 159} is untouched by this (GPIO1_IO09 is not in it). F8 stands as recorded; a HIL scope on T2
during a forced hang is the concrete verification.

### F20 (NEW) — eMMC reset ball identified; slot is 8-bit at 198 MHz live
`SD3_RST` = ball **D15 = GPIO7_IO08** (CEC: `SD3_RST D15 NVCC_SD3 GPIO ALT5 GPIO7_IO08`). Neither the
DTS nor the esdhc properties drive a reset line (`mmc-hs400-xenon`/`reset-gpios` absent), and the live
root is `usdhc3_clk = 198 MHz` with a clean read-only enumeration — consistent with either a hardware
tied reset or a power-on-only flow. No action required; recorded because the pin is now named if a
future mode ever needs a hard card reset.

### F21 (FIXED this pass — would have been silent) — TDM256 slot mask missing: every slot masked
**New in round 3.** Stock's machine driver calls
`snd_soc_dai_set_tdm_slot(cpu_dai, 0xffff0000, 0xffff0000, 16, 16)` (`imx-ak4458.c:95`) and the stock
driver writes that value **verbatim** to `SSI_STMSK` (`imx-ssi.c:94` `writel(tx_mask, …)`). Stock's
hardware plays with the register at `0xffff0000` on a DC = 15 (16-word) frame — the low 16 slots
active, the high 16 silent. That pins the register polarity empirically: **bit 1 = slot masked**.
Mainline `fsl_ssi_set_dai_tdm_slot()` writes `~tx_mask` (`fsl_ssi.c` STMSK write), so the same register
is reproduced by passing `tx_mask = 0xffff0000` — but simple-card defaults both masks to 0 when the DT
carries no mask properties, which writes `STMSK = 0xFFFFFFFF`: **all 32 slots masked, a silent link
with no error anywhere**. Our DTS carried no mask properties, so `dai-link@0` would have been silent
at the first audio HIL under an otherwise-perfect configuration.
**Fix (this commit):** `dai-tdm-slot-tx-mask`/`rx-mask = <0xff 0xff 0x00 0x00>` on the CPU node
(little-endian cell mask — `snd_soc_of_get_slot_mask` sets bit *i* for each non-zero cell; cells 0–15
set gives `tx_mask = 0xffff0000`, which mainline inverts to the stock register value `0xffff0000`).
Codec-side masks are stored-and-ignored by `ak4458_set_tdm_slot()` (it keeps slots/width only), so
the CPU node alone carries them. The stereo links call no `set_tdm_slot` on mainline (plain I2S, no
`dai-tdm-slot-num`) and keep stock's inert `0xfffffffc` intent by never entering the masked path.
Note the first-pass report's claim "simple-card writes the codec's TDM bits from BOTH nodes" was
imprecise here: `simple_util_init_dai()` runs per DAI, and the mask now lives on the CPU DAI where it
is consumed; slot num/width stay on both nodes as before.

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

### F27 (NEW, round 5) — patch 0004 (fixed-baudclk) is correct and load-bearing, with one honest caveat
Reviewing tristantinus's `pioneer,fixed-baudclk` against the pristine `fsl_ssi_set_bclk()`: forcing
`baudclk_is_used` makes the search compute every candidate from the fixed 45.1584 MHz rate, so SSI1
lands on pm=1 (256fs) and SSI2 on pm=7 (64fs) — stock's live dividers — and never re-rates the shared
clock. This is the correct mechanism (stock's `STCCR 0xEF01`/`0x16107` are the dividers the hardware
measured at 44,099.87 Hz). Caveat, recorded once: the patch's comment says "SSI2 (I2S master, 64 fs)
would pick PM = 1" — true only because the search prefers the smallest exact pm; the hardware fact
(PM=7 at a fixed 45.1584 root) is what matters and the patch lands it. No change requested.

### F28 (NEW, round 5) — patch 0006 (stale dual-FIFO clear) is the right class of fix; one residual worth a note
The stale-bit clear (TFEN1/RFEN1/TCH_EN) at `fsl_ssi_hw_init` is correct and hardware-proven
(22,049.9 Hz → 44,099.87 Hz). For the record: the same kexec-carries-state class applies to every
SSI register the driver only *sets* — the SFCSR watermark fields (`TFWM1`/`RFWM1`) and the SCR
`TE`/`RE` enables are worth one read-back at the next HIL to confirm they match the single-FIFO
expectations. No defect asserted; a checklist line, not a change.

### F29 (NEW, round 5) — Wave 9 initramfs (PR #21) vs issue #22's open hang
Tristantinus's issue #22 reports the BOOT-CONTRACT v0.2 init "never reaches the eMMC/network,
keeper keeps the unit stuck until power cycle" on real hardware. Static review of the shipped
keeper: `open(dev, O_WRONLY | O_CLOEXEC)`, feeds `'1'` at a 10 s default interval (CLI-capped
1..30) against the DTS's `timeout-sec = 60` with `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y` — the
feeding side is on-spec and cannot itself hang (a hung keeper would reset at 60 s, not stick). The
`stage3_init.c` mount flow is sequential and fail-closed (each `ensure_dir_and_mount` logs and the
verifier refuses prefixless-UBI/RW-flash mounts). The hang therefore sits in the *sequencing* (what
runs before the keeper exits, or a mount/network wait that never times out), not in the watchdog
contract — consistent with the keeper doing exactly its job (keeping the unit alive) while init
stalls behind it. No code change proposed from here; the finding is that #22's fix should time-box
the pre-keeper waits, not touch the keeper.

### F30 (NEW, round 5) — his two open PRs check out against the findings
PR #19 (`tristan/panel-pads`, DTS-only + docs) is exactly the F26 correction — CSI0_DAT4-7 with
CS1 = DISP0_DAT15 — and its branch tips confirm the SPI rate/mode fixes (1.5 MHz, mode 1) ride along.
PR #20 (`tristan/usb-b`) adds the Epson S1R72V27 UDC (patch 0007, compatible `epson,s1r72v27`) —
which also settles F14's spelling against my S2R72V27 detour. Both are the right shape; neither is
this branch's to take.

---

## 3. HIL checklist (consolidated: W7 open items + this pass)

1. Stage 5B: SSI1..3 / ECSPI1..3 DMA probes clear; ALSA Triple-SSI cards; `/dev/spidev*`;
   `sp16-dsf-probe` (`ERR-11` pin 133 = 0, `RED-09` teardown); `sp16-rt-tune` Core-1 affinity;
   `cyclictest p99 < 150 µs` on Core 3.
2. Audio wire truth (F5/F21): scope the CY2302 output (timed against an external reference:
   44,099.87 Hz measured on all three SSIs in PR #14's hardware run, stock at 44,104 Hz — the pad
   rate is settled at 45.1584 MHz, PLL4 bypassed), then SSI1 BICK (11.2896 = 256fs) and
   SSI2/3 BICK (2.8224 = 64fs); confirm SSI1's STMSK reads `0xffff0000` (slots 0–15 active)
   before the first tone.
3. eMMC negotiated mode at enumeration (F2, residual only): which 3.3 V mode the card took.
4. Front USB-A stick re-enumeration post-kexec (F3) and the VBUS switch line.
5. Thermal (F1, downgraded): confirm the zone registers and trips read correctly; the optional
   single-OPP cpufreq hardening is a later wave, not a pre-HIL blocker.
6. DSF link behavior (F4): if anything is off, apply the stock-parity path recorded in the DTS comment.
7. `LMT_xOFF` / `MIDI_PASS` boot states (F7) against QRT1001.
8. Wave 9 hang (F29): time-box the pre-keeper waits in `initramfs/init` (issue #22) — the keeper
   contract itself is on-spec; read back SFCSR watermarks + SCR TE/RE on SSI after the patch-0006
   clear (F28).

## 4. Bottom line

Every committed fix on `review/driver-stability` re-verified against datasheet, stock-GPL and
mainline-source evidence. The adversarial audit corrected three findings of the first pass: the
thermal zone registers without cpufreq (F1 — only passive cooling is inert, the critical-trip shutdown
protects), the eMMC host cannot offer 1.8 V signaling at all (F2 — withdrawn), and the anaclk1 node
carried the observed 22.5792 MHz pad value in round 2 — **reversed in round 4 by tristantinus's live
register dump** (F5: the pad is 45.1584 MHz, PLL4 bypassed; the debugfs is the configured software
rate). A second KB sweep added
F17–F20 (VBUS enable = GPIO4_IO15, MIDI_PASS low = UART2-safe, WDOG1 pad = T2/GPIO1_IO09,
`SD3_RST` = D15/GPIO7_IO08) and live-reverified the pinned SDMA firmware (F16). The DSF topology question
is closed by the stock audmux decode (F4, decision recorded). Remaining pre-HIL actions are the Stage 5B
boot itself plus the VBUS-stick check (F3/F17) and the scope confirmation in F5.
