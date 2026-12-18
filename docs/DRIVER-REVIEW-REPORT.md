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
| `dai-link@0` (AK4458 TDM256) | **ACCURATE** | `fsl_ssi.h` `DC(x)=(x-1)<<8` → 16-word frame = stock's field 15; BCLK search exact at pm=1 from 45.1584 MHz; chip regs = stock `0x8D`/`0x8D`; patch 0001 writes `DIF_32BIT_LSB` when TDM (Table 13 Note 32); even-slot pairing matches the atlas's slot map |
| `dai-link@1` (stereo I/O) | **ACCURATE** | `DC(2)` → 2-word frame = stock; `WL(24)` field 11 = stock; forced-32 I2S-master rule → BCLK 64fs; chip `DIF_24BIT_I2S` = stock `0x87`; 2ch S24_LE contract preserved (upstream would `-EINVAL` it) |
| `dai-link@2` (DSF) | **ACCURATE, with a documented stock-parity path** | Stock runs the AK4452 as clock master (`CBM_CFM`); mainline `ak4458.c` refuses `CBP_CFP` (no provider mode), so SSI3-master is the mainline-native equivalent — same 45.1584 root, same 64fs rate, return loop-synced on SSI3's own BICK. Stock's audmux values recorded verbatim (F4) |
| patch 0001 (AK4452 + hw_params) | **ACCURATE** | Regmap capped at 0x10 (Note 34), stock cache shape, DAC1-only controls; `ak4458.c` accepts `CBC_CFC` for all three links |
| ECSPI1/3/5 (`subucom@1`, `strip@0`, `dac@0`) | **ACCURATE** | Stock speeds/modes; AD7147 Table 4; spidev binds: `{ .compatible = "rohm,dh2228fv" }` present in v6.12 `spidev.c` line 740; `cs-gpios = <0>, ...` native-CS pattern leaves CS0 unmapped (ZERO-FLASH-friendly) |
| `sp16-dsf-probe` | **ACCURATE** | Preflight PASS ×2; stock chardev default preserved; `--msb-first` for spidev |
| FEC + `ethphy1` (LAN8720A) | **ACCURATE** | RMII; `GPIO_16` refclk pad `0x4001b0a8` (SION) + `ENET_REF` = 50 MHz (matches live `enet_clk 50 MHz useCount=2`); PHYAD=1 = W7's `PHYAD=1`; PHY_POLL = stock `irq=-1`; 10 ms/1 ms reset; `smsc,disable-energy-detect` = no power-save link bounce; live-proven at W7 (`FEC_OPEN_1` fixed via CPU_IDLE=n + CLPCR=0x79) |
| `usdhc3` (eMMC) | **ACCURATE with one open pin (F2)** | 8-bit, non-removable, 3.3 V fixed; live-proven enumeration read-only; **signaling not pinned** — see F2 |
| `usbh1` / `usbotg` | **ACCURATE with one open pin (F3)** | Stick on the OTG core (stock-verified address); OC not muxed → `disable-over-current` documented; `GPIO4_IO14` (IC502 TPS2557 OC) kept as GPIO; `CONFIG_USB_CHIPIDEA*` + `USB_MXS_PHY` (phy-mxs-usb covers `fsl,imx6q-usbphy`) |
| PFUZE100 PMIC | **ACCURATE** | On `&i2c2` = the alias `i2c1` = the W7 "I2C1 0x08" bus; every observed live rail sits inside its DTS range so nothing is disturbed; SW1AB/SW1C fixed 1.25 V = W7's LDO-bypass rails; `reg_arm` default range (0.725–1.45 V) includes 1.25 V and nothing sets it (CPUFREQ off) |
| `wdog1` + patch 0002 | **ACCURATE** | 73.15 s soak, zero reset, live-proven; `timeout-sec = 60`; the reset *path itself* never fired in tests (F8) |
| `pwm_backlight` + panel | **ACCURATE** | Live-proven 5/5 non-linear; 20 kHz PWM above the audio band; SD1 pad conflict check: PWM2 uses `SD1_DAT2`, ECSPI5 uses CLK/CMD/DAT0/DAT1 — disjoint |
| GPIO hogs | **ACCURATE** | GPIO5_IO05=0 (ERR-11), GPIO7_IO12=1 (ERR-07 clock enable), GPIO4_IO30 HIGH (shared ADDA reset, protected from codec runtime-suspend and userspace), GPIO1_IO05 low — all consistent with the H-05/ERR-11 runtime contract |
| `uart1`/`uart2` | **ACCURATE** | uart1 = stdout-path console; uart2 = 31250 DIN MIDI (`serial-midi` child; live `SerialMIDI0`); the ZERO-FLASH `/dev/ttymxc1` rule is a runtime-script rule, not a DTA conflict |
| SDMA (Stage 5B) | **ACCURATE** | `CONFIG_IMX_SDMA=y`; firmware fetched at a pinned commit with SHA-256 check and a hard refusal on mismatch; ROM-script fallback documented (SSI uses ROM scripts; ECSPI TX needs the RAM script, PIO fallback otherwise); SSI/ECSPI `dmas`/`dma-names` inherited from `imx6qdl.dtsi` |
| `anaclk1` + SSI rates (45.1584 MHz) | **ACCURATE** | KB `[OBSERVED-SCHEMATIC]`: CY2302SXI-1 is a 22.5792 → 45.1584 MHz multiplier feeding the `anaclk_1` pad; the live debugfs `anaclk_1 = 22,579,200` is stock's *software-registered* rate (my DTS comment documents exactly this); mainline's divider model (`÷2×(PM+1)`) reconciles stock's own "BCLK = 22.5792/2 = 256fs" comment only at a 45.1584 MHz pad — and the PLL path cannot synthesize it (post-div max ÷4, AV PLL floor 650 MHz), making the 45.1584 pad **required**. One scope probe at HIL closes it (F5) |
| OPPs / cpufreq / cpuidle | **ACCURATE with findings** | 1200 MHz OPP removed + `pu-supply` deleted (W7 #8 live-proven); CPU_IDLE=n and CPUFREQ=n are live-proven fixes — but see F1 (no thermal monitoring) and F10 (no WFI) |
| `ramoops@4ff00000` | **ACCURATE, with the known warm-reset caveat** | Live-proven; U-Boot relocates over the window on warm WDOG1 reset — candidate window recorded in W7 (F13) |
| kconfig fragment | **ACCURATE** | `PREEMPT=y`, `NO_HZ_FULL=y`, ZERO-FLASH MTD absent, ATAG-DTB-compat off (W7 #7), audio/SPI/I2C/USB built-in; PREEMPT vs PREEMPT_RT noted (F12) |

---

## 2. Findings

### F1 (MAJOR, stability) — no thermal monitoring while CPUFREQ is disabled
`CONFIG_IMX_THERMAL=y` with `# CONFIG_ARM_IMX6Q_CPUFREQ is not set` leaves `anatop:tempmon` deferred
(W7 dmesg: `failed to register cpufreq cooling device`) — **the unit runs with no thermal zone, no
passive cooling and no critical-trip shutdown**. Stock 3.0.101 monitors the die.
**Recommended fix (next PR on this branch):** enable `CONFIG_ARM_IMX6Q_CPUFREQ=y` *and* reduce the
`&cpu0` OPP table to the single 996 MHz entry — the policy registers (giving `imx_thermal` its cooling
device) while frequency scaling is impossible. Note the current table also lists 852/792/396 MHz with
`fsl,soc-operating-points` values that the fixed SW1C rail cannot honor; a single-OPP table makes that
moot. Until then the failure mode is "runs unmonitored", matching neither stock nor intent.

### F2 (MEDIUM, HIL) — eMMC signaling is not pinned
`&usdhc3` has no `no-1-8-v` and no `vqmmc-supply`. In v6.12 the imx6q usdhc entry carries
`ESDHC_FLAG_HS200` and `sdhci-esdhc-imx.c:1641` honors `no-1-8-v`, so the host **offers 1.8 V signaling
(HS200) against an unverified VCCQ rail**. W7 proved enumeration works, not which speed was chosen.
**Action:** at the next HIL read the live dmesg (`new HS200 MMC card` vs high-speed), or check
QRT1001 for IC3800's VCCQ rail; pin `no-1-8-v` (3.3 V-only rail) or `vqmmc-supply` accordingly. Read-only
usage bounds the blast radius; a wrong-signaling attempt can still hang the card enumeration.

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
the master-pattern audmux, same 45.1584 MHz root, same 64fs rate, Prophet-6 return loop-synced on SSI3's
own BICK. The stock-parity path (accept `CBP_CFP` + stock's audmux values verbatim) is recorded in the
DTS comment for the HIL to invoke if the DSF path misbehaves. The KB mermaid's
"SSI2 → bit-clock/frame-sync master → SSI3" matches stock's audmux fields once the 0-based decoding is
applied; the DT macros are 0-based (`MX51_AUDMUX_PORT1_SSI0 = 0`).

### F5 (VERIFIED, one probe pending) — the 45.1584 MHz anaclk1 decision survived a real audit
The live debugfs shows `anaclk_1 = 22,579,200`, which briefly contradicted the committed 45.1584 MHz
fixed-clock. Resolution: that is stock's *software-registered* rate (the crystal), while the KB's
`[OBSERVED-SCHEMATIC]` entry documents the CY2302SXI-1 as a 22.5792 → 45.1584 MHz multiplier feeding the
pad. The decisive cross-check: mainline's BCLK divider model (`bitclk = sysclk / (2×(PM+1)×(7PSR+1)×(DIV2+1))`)
plus stock's own "BCLK = 22.5792/2 = 256fs" comment can only both be true at a 45.1584 MHz pad
(pm=1 for 256fs, pm=7 for 64fs — both from stock's PM register values), and the PLL path cannot
synthesize 45.1584 MHz (post-div table max ÷4, AV PLL floor 650 MHz), so the pad rate is load-bearing.
**Action:** one scope probe on the CY2302 output at HIL confirms; if the pad is actually 22.5792 MHz,
ALSA fails to open loudly (the `-EINVAL` path), which is the safe failure mode.

### F6 (MINOR) — panel mapping documented two ways
`panel_cwx4352` declares `data-mapping = "jeida-18"` (the value `panel-lvds.c` validates) while
`&ldb`'s channel declares `fsl,data-mapping = "spwg"` (the hardware truth). Display is live-proven;
do not "fix" either side blindly — the strings serve different parsers.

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

### F11 (NOTE) — DAC7811 SPI runs at 1.5 MHz with large headroom
The DAC7811 tolerates up to 50 MHz; stock-parity 1.5 MHz is kept. If the DSF slew simulation ever needs
faster settles, raising this one node is a safe, isolated change.

### F12 (NOTE) — PREEMPT=y, not PREEMPT_RT
The cyclictest p99 < 150 µs target on Core 3 is plausible with PREEMPT + `nohz_full=3 rcu_nocbs=3` but
the RT patch is the real guarantee. Evaluate with Stage 5B HIL numbers before considering the churn.

### F13 (NOTE) — ramoops warm-reset window
Stock U-Boot relocates over `0x4ff00000` on warm WDOG1 resets; the candidate window
`0x4f000000..0x4fefffff` (above stock MemTotal, below U-Boot relocation) is recorded in W7 for a future
wave.

### F14 (INFO) — USB-B device MIDI is not served by this kernel
The rear USB-B runs through the external Epson S2R72V27 device controller (stock `g_midi`); the i.MX
core is host-only here. DIN MIDI (`uart2` serial-midi, live `SerialMIDI0`) works. Documented as the
roadmap workstream it already is.

### F15 (RESOLVED) — core rails stay untouched
`reg_arm`/`reg_soc`/`reg_pu` constraints include the observed 1.25 V rails and no consumer re-sets them
with CPUFREQ off; every observed live PMIC rail sits inside its DTS range, so the regulator framework
changes nothing at boot.

### F16 (RESOLVED) — SDMA firmware hygiene
Pinned URL + commit id + SHA-256 with a hard build refusal on mismatch; ROM-script fallback documented;
`EXTRA_FIRMWARE` embeds the blob so the initramfs carries no userspace firmware path.

---

## 3. HIL checklist (consolidated: W7 open items + this pass)

1. Stage 5B: SSI1..3 / ECSPI1..3 DMA probes clear; ALSA Triple-SSI cards; `/dev/spidev*`;
   `sp16-dsf-probe` (`ERR-11` pin 133 = 0, `RED-09` teardown); `sp16-rt-tune` Core-1 affinity;
   `cyclictest p99 < 150 µs` on Core 3.
2. Audio wire truth (F5): scope the CY2302 output (45.1584 expected), then SSI1 BICK (11.2896 = 256fs)
   and SSI2/3 BICK (2.8224 = 64fs).
3. eMMC speed at enumeration (F2) and the VCCQ rail.
4. Front USB-A stick re-enumeration post-kexec (F3) and the VBUS switch line.
5. Thermal policy decision (F1) before or with the Stage 5B boot.
6. DSF link behavior (F4): if anything is off, apply the stock-parity path recorded in the DTS comment.
7. `LMT_xOFF` / `MIDI_PASS` boot states (F7) against QRT1001.

## 4. Bottom line

Every committed fix on `review/driver-stability` re-verified as accurate against datasheet, stock-GPL and
mainline-source evidence, with two surfaces (thermal monitoring, eMMC signaling) promoted to concrete
pre-HIL actions and the DSF topology question closed by the stock audmux decode. The audio clocking
conclusion survived a genuine adversarial audit (the debugfs-vs-schematic contradiction) because the
committed value is the only one that satisfies mainline's divider model, stock's own register values, and
the schematic observation simultaneously.
