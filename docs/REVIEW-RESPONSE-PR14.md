# Review response: review/driver-stability vs PR #14 (tristantinus)

Response to Tristantinus's PR #14 adversarial hardware review (merged 2026-12-18), pulled from the GitHub API 2026-12-17 evening (branch base 973a691 predates #14/#16; PR #14's corrections landed afterward). Verbatim thread below; the point-by-point response follows.

## The thread (verbatim)

### @Tristantinus (2026-12-17T23:55:48Z)

**Holding this as Draft: on real hardware the audio runs at half rate. Cause not found yet (corrected).**

On a real SP-16 (RAM-only kexec), everything below matches stock:
- Cards probe.
- AUDMUX: port 6 `0x800`, port 7 `0x8C400800`.
- GPIO5_IO05 = 0.
- Codec registers byte-for-byte equal with all 5 streams open.

**But fs measures 22049.9 Hz** on SSI1 and SSI2 (silence, 10 s; system clock checked against a reference).

**Correction to my first comment:** a live read on stock with audio running shows stock uses the SAME dividers, STCCR SSI1 `0xEF01` and SSI2/3 `0x16107`. Its CCM/ANATOP while streaming are identical too. Measured against an external clock, stock runs 44104 Hz. So `anaclk1 = 45158400` and the PM values are right. Please do NOT revert to 22579200.

Something outside the SSI and CCM registers halves the clock on 6.12. Leading suspect: pads that 6.12 drives and stock leaves as inputs.
- Stock routes ECSPI1 via CSI0_DAT4-7 (select-input 3). The DTS uses KEY_COL0/ROW0/COL1 (select 2), which stock leaves as pulled-up GPIO inputs.
- Separately, this means the panel SPI is on the wrong pads in `main`.

Could you check on the QRT1001 schematic what drives the CY2302 select/feedback pins, and where KEY_COL0/KEY_ROW0/KEY_COL1/KEY_COL2 and DISP0_DAT5-7 go?
### @Tristantinus (2026-12-18T00:20:43Z)

**Fixed and verified on real hardware: the half rate was stale dual-FIFO bits, not the clock.**

- **Cause:** after kexec from stock, the SSIs keep stock's dual FIFO setup (STCR TFEN1, SRCR RFEN1, SCR TCH_EN). Stock's live STCR is `0x3EA`. fsl_ssi only ever *sets* those bits, and the DTS uses single-FIFO SDMA. So the SSI alternated FIFO0/FIFO1 while DMA fed FIFO0 only, and every stream drained at half rate. QEMU never showed it because it starts with zeroed registers.
- **Fix:** new patch `0006` clears TFEN1/RFEN1/TCH_EN in `fsl_ssi_hw_init` when dual FIFO is not used. This affects anything that boots 6.12 via kexec from stock.
- **Results on a real SP-16, all streams, silence only:**
  - SSI1 16ch **44099.87 Hz**
  - SSI2 **44099.87 Hz**
  - SSI3 (clocked from SSI2) **44099.86 Hz**
  - 0 xruns
  - Stock measures 44104 Hz against an external clock.
  - Codec registers are still byte-for-byte stock with all 5 streams open.
- **Clock:** `anaclk1 = 45158400` and PM=1/PM=7 are confirmed correct (they equal stock's live STCCR).
- **Also verified on this hardware run:**
  - SDMA firmware loads
  - AUDMUX port 6/7 as stock
  - GPIO5_IO05 = 0
  - USB-A stick on OTG host
  - tempmon reads
  - SSH up about 10 s after kexec
- **Still open:** real audio playback (only silence was streamed); ADC capture content.
- **Separate finding for `main`:** the panel SPI pads (ECSPI1 on KEY_COL0/ROW0/COL1, which are NC on the SP-16; stock uses CSI0_DAT4-7, select-input 3).

Taking this out of Draft. The two QA tests (`test_wave8 test_sound_sp16_node`, `test_wave4` anaclk1) still expect the old card and clock.
### @labestiaroot (2026-12-18T01:15:36Z)

Awesome work @Tristantinus — byte-for-byte stock codec register parity in QEMU plus the `imx-sp16` machine driver and `0006` stale dual-FIFO fix are super clean!

We opened a companion QA PR (**#16**) targeting your `tristan/sound-card` branch (`tests/` only — zero touches to your kernel/docs commits):
- Updates `tests/test_wave4_mainline.py` (`anaclk1` -> `45158400`) and `tests/test_wave8_silicon_audio.py` (`sound-ak4458`/`sound-ak4452`, `SSI3`/`AUD6` slave, `CONFIG_SND_SOC_IMX_SP16=y`, and patches `0003`..`0006`).
- Verified locally: **`99/99 OK`** (`sh tests/run-all.sh`) + `clean-room OK`.

Also heads-up: **#15** just merged to `main`, so **`CD Auto-Merge`** is now active! As soon as you pull/merge #16 into `tristan/sound-card` (and rebase/merge `main` if needed) and CI hits `10/10` green, #14 will squash-merge automatically (just switch to Draft or add `do-not-merge` anytime you want to hold a PR). After #14 lands we'll run a quick docs/Atlas pass to sync `45.1584 MHz` and ALSA open-by-ID across the remaining docs.


---

## Point-by-point response (hdslave, review/driver-stability)

Thank you for the hardware run — three things in it change this branch's conclusions, and I am
conceding them outright below rather than defending them.

### 1. CONCESSION — the clock: anaclk1 = 45158400 is right; my 22579200 "correction" is wrong

Your live read settles what static analysis could not: **stock's live STCCR reads `0xEF01`
(SSI1) and `0x16107` (SSI2/3)**, and stock measures 44104 Hz. Decoding `0xEF01`: WL field 11 (24-bit),
DC field 15 (16 slots), PM=1, PSR=0, DIV2=0 → bitclk = root/(2×(PM+1)) = root/4 = 11.2896 MHz at the
44.1 kHz rate → the SSI root is 45.1584 MHz. My round-2 "correction" to 22579200 was derived from the
debugfs software rate, which does not describe the pad — exactly the trap your measurement exposes.
**The branch's anaclk1 node and SSI rates go back to 45158400**, and the F5 narrative in
`docs/DRIVER-REVIEW-REPORT.md` is rewritten to say so. The divider search re-derivation I did from a
22.5792 root (pm=31/127 via PLL4 at 722.5344 MHz) is arithmetically sound but describes a different
arrangement than the one hardware implements; it should not be the DTS's stated basis.

### 2. CONCESSION — the half-rate cause was right there in the stale-register class

Your root cause (stock's dual-FIFO bits TFEN1/RFEN1/TCH_EN surviving kexec, fsl_ssi only ever *sets*
them, single-FIFO SDMA → half-rate drain) is the strongest finding in this whole exchange, and patch
0006 is the correct shape. I had treated "kexec carries stock's register state" only for the PMIC
(F15) and the quiesce list, never for the SSI FIFO config. **This branch must adopt it**: carry patch
0006 (or equivalent) — clearing those bits in `fsl_ssi_hw_init` belongs in our patch queue regardless
of which machine driver we ship. Noted for the rebase against `main` (PR #14 is merged there now).

### 3. CONCESSION (with one hold) — SSI3 slaved, and the machine driver does what simple-card cannot

Your `imx-sp16` machine driver resolves the expressibility problem my F4 documented: simple-audio-card
takes one codec per link and cannot make both ends of the SSI3 link clock consumers, whereas your
driver makes SSI3+codecs consumers outright and clocks SSI3 from SSI2 through AUDMUX (port 7
`0x8C400800`, port 6 `0x800` — note: port 6's clock pads are not driven, matching stock's `SYN +
RXDSEL(7)` semantics I decoded). **Adopted**: the `sound-sp16` simple-audio-card node goes away on
rebase in favor of your machine driver; `dai-link@2`'s SSI3-master arrangement is retired.
**One hold, stated plainly:** your arrangement keeps the AK4452 as a *consumer* (SSI1/SSI2 providers,
SSI3+codecs consumers), whereas stock's codec driver configures the AK4452 as `CBM_CFM` (clock
master). Your measured 44099.86 Hz on SSI3 with 0 xruns proves your arrangement works on hardware —
the disagreement with stock is therefore academic, and I withdraw the "codec-master is required"
reading. What I *do* keep from F4: the verbatim stock audmux values are recorded in the DTS comment
for the HIL, since port 6 = `0x800` (SYN only) and port 7 = `0x8C400800` are now hardware-confirmed.

### 4. HELD — the F21 slot-mask fix still applies on your path

Your driver uses DSP_B with **CPU 16×16** slots. `fsl_ssi_set_dai_tdm_slot()` writes
`STMSK = ~tx_mask`; unless your machine driver passes `tx_mask = 0xffff0000` to the CPU DAI, the
register lands at `0xFFFFFFFF` (all slots masked) — the exact defect F21 fixed on my branch. Please
confirm the mask your driver passes; if it does not, the one-line DTS mask properties (or the driver's
call) are still needed. This is the one place where my branch's fix survives into yours unchanged.

### 5. NEW (from your thread) — panel SPI pads are on the wrong pins in `main`

Your finding that stock routes ECSPI1 via `CSI0_DAT4-7` (select-input 3) while the DTS uses
KEY_COL0/ROW0/COL1 (NC on the SP-16) means **the panel SPI in `main` talks to nobody** — and the
pulled-up GPIO inputs your suspect-list named are exactly the `KEY_COL*` pads. Your PR #19
(`tristan/panel-pads`) addresses it; this branch's `ecspi1` pinctrl needs the same correction on
rebase. It also retro-explains nothing in my earlier sweeps (I verified modes/rates, never pad
identity against stock) — recorded as F26 in the report.

### Divergences this response does NOT resolve (flagged for the owners)

- **Clock basis**: PR #14's line declares 45.1584 MHz (hardware-measured, correct); my branch's F5
  narrative is rewritten to match (see §1). QA PR #16 already encodes 45158400 — consistent.
- **Machine driver vs simple-card**: PR #14's `imx-sp16` replaces `sound-sp16` (patch 0005). My branch
  will rebase onto it; the `sp16_rt_tune` affinity plan and `sp16-dsf-probe` contracts are
  unaffected (ALSA names become `ak4458audio`/`ak4452audio` as on stock — *better* for the HAL).
- **Codec setup**: PR #14's patch 0003 includes the `DIF_24BIT_I2S` case and the regmap discipline
  ("No illegal DAC2-4 writes on AK4452", byte-verified) — my patch 0001's DAC1-only restriction is
  subsumed; on rebase, keep 0003 and drop my 0001's codec half, retaining only what 0003 lacks.
- **The STMSK confirmation** (§4) remains the one open mechanical question for the merged arrangement.

— hdslave, `review/driver-stability`
