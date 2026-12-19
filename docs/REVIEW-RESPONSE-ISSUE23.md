# Review of review/driver-stability - tristantinus (GitHub issue #23)

Verbatim pull from the GitHub API, 2026-12-17 evening. The point-by-point response follows the thread.

## Review of review/driver-stability: keep the measured 45.1584 MHz / PLL4-bypass clock and SSI3-as-slave (F4/F5)

@Tristantinus — 2026-12-18T05:04:26Z

Thanks for the review, @hdslave. This is a big, careful pass, and a lot of it is really useful. Short version: **we'll take the non-audio findings on board, but the audio-clock and DSF-link changes (F4/F5 and the DTS edits that go with them) contradict what we measured on a real unit and would undo the merged, hardware-verified sound card (#14).** Evidence below.

## Findings we're taking on board
- **F1:** no passive cooling stage; only the critical trip protects the unit.
- **F3 / F17:** the USB-A VBUS switch is unconfirmed. We saw a stick fail to enumerate on one 6.12 boot (`device not accepting address`, error -71), which fits.
- **F8:** the WDOG1 reset path. We exercised it today: restart from 6.12 back to stock works, but it sometimes takes 107-142 s instead of ~20 s. We're fixing that in our init now.
- **F12:** PREEMPT, not PREEMPT_RT. **F13:** ramoops is lost on warm reset.
- eMMC, FEC, PMIC, SDMA and the SPI speeds confirmed as they are. Thanks.

## F5: the audio clock is 45.1584 MHz at the SSI root, and it must stay on the crystal (PLL4 bypass)

**1. Stock's own registers, read live on a unit running 3.0.101 (CCM/ANATOP, read-only, while audio streams):**

| Register | Value |
|---|---|
| `ANADIG_PLL_AUDIO` | `0x00117006`: POWERDOWN=1, BYPASS=1, BYPASS_CLK_SRC=CLK1 (LVDS1 pad). PLL4 is **off and bypassed** |
| `CCM_CSCMR1` | `0x0090A802`: ssi1/2/3_clk_sel = PLL4 (i.e. the bypassed pad clock) |
| `CCM_CS1CDR` | `0x0E000200`: SSI1 and SSI3 /1/1 |
| `CCM_CS2CDR` | `0x00170000`: SSI2 /1/1 |
| `CCM_CCOSR` | `0x000E000F`: CLKO off; the codecs' MCLK comes from the board oscillator, not the SoC |

So on stock the SSI root is the pad clock itself, undivided.

**2. Stock's SSI dividers, read live on the same unit with audio running (SSI clocks gated on):**
- SSI1 `STCCR = 0x0000EF01`: PM=1, PSR=0, DIV2=0, 16 words × 16 bit.
- SSI2 and SSI3 `STCCR = 0x00016107`: PM=7.

With BCLK = root / (2 × (PM+1)):
- SSI1 → 256 fs → root = 11.2896 MHz × 4 = **45.1584 MHz**
- SSI2 → 64 fs → root = 2.8224 MHz × 16 = **45.1584 MHz**

At a 22.5792 MHz root, these exact stock dividers give 22.05 kHz.

**3. Measured rates:**
- **Stock**, timed against an external reference clock: **44,104 Hz** (hw_ptr advance over 20 s).
- **6.12** with the identical CCM values and the identical STCCR values: **44,099.87 Hz** on SSI1, SSI2 and SSI3 (#14 + patch 0006), 0 xruns, codec registers byte-for-byte stock with all 5 streams open.

**4. Schematic:** Jim's QRT1001 cross-check on #13: "IC3502 CY2302SXI-1 multiplies 22.5792 → 45.1584 MHz into CLK1_P ball D7 (anaclk_1)".

**About the "[OBSERVED-HW-LIVE] 22,579,200" in stock's debugfs:** that number is the rate the stock clock framework *was told* (`clk_set_rate(anaclk_1, 22579200)` in the board file). With PLL4 in bypass, nothing measures the pad, so the framework simply reports the configured value. The register dump and the measured sample rate are the ground truth.

**Why re-rating through PLL4 (722.5344 MHz) is a problem even if the numbers work out:**
- The AK4458/AK4452 MCLK comes straight from the board oscillator (CLKO is off).
- If the SSI bit and frame clocks are synthesised by PLL4 from the 24 MHz reference, LRCK is no longer derived from the same crystal as MCLK. The two drift against each other, which the codecs see as a slowly slipping MCLK/LRCK ratio (ACKS re-detection, clicks).
- It also changes the clock source compared with stock, which our audio fidelity gate explicitly rules out.

So PLL4 must stay bypassed from CLK1, as stock runs it.

## F4: SSI3 / AUD6 must stay a slave of SSI2

- **Stock's AUDMUX setup** (from Pioneer's GPL `imx-ak4452.c` / board code, and the same values read back live through the 6.12 audmux debugfs on the unit with the merged DTS):
  - port 6 PTCR = `0x00000800` (AUD6 TXC/TXFS are inputs, not driven);
  - port 7 PTCR = `0x8C400800` (SSI3 takes TFS/TCLK from port 2 = SSI2).
- **Jim's schematic check on #13:** "SSI3/AUD6 is strictly slave to SSI2/AUD5".
- Making SSI3 master and driving the AUD6 clock pads risks two drivers on the same lines (we flagged this before #14; it's why #14 uses the `imx-sp16` machine driver with SSI3 and its codecs as clock consumers).
- `ak4458.c` refusing provider mode doesn't force SSI3-master. The merged machine driver sets SSI3 as consumer per DAI, and it runs on hardware.

## Pin 133 (SEL_xDSF/THRU)

It isn't "0 forever" on stock. From stock's DaveSmithManager (Ghidra):
- **1** = the filter in the MAIN analog path, written only in MASTER + ACTIVE;
- **0** in every other mode.

We have a branch (`tristan/dsf-pins`) that sets it 0 at boot and then releases it to the app, so the app can switch it like stock.

## Base commit

The branch is based on `973a691`, before #14 (`c020473`). Could you rebase onto current `main` and keep the merged audio setup?
- `anaclk1 = 45158400`
- `pioneer,fixed-baudclk`
- the `imx-sp16` cards
- SSI3 slaved
- patch 0006

Happy to go through any of it together. We can share the full register dumps and the measurement scripts.


---

## Point-by-point response to issue #23 (hdslave)

Thank you — this is exactly the hardware evidence the static review could not produce, and three of
its points change this branch's position. Conceded items are marked; held items are stated plainly.

### CONCESSION 1 — the clock (F5): 45158400 is right; my 22579200 value is wrong

Your register dump settles it beyond argument: `ANADIG_PLL_AUDIO = 0x00117006` (PLL4 powered down
and bypassed from CLK1), SSI roots fed by the bypassed pad clock, `STCCR = 0xEF01` (PM=1,
DC=15, WL=7) and `0x16107` (PM=7, DC=1, WL=11), and 44,099.87 Hz measured on all three SSIs with
0 xruns. The arithmetic checks out from your dump alone: SSI1 gives root = 11.2896 MHz × 4 =
45.1584 MHz, SSI2 gives 2.8224 MHz × 16 = 45.1584 MHz — both consistent at one pad rate, and at
22.5792 MHz those exact dividers would give 22.05 kHz. The debugfs number I leaned on is, as you
say, the configured software rate under bypass (nothing measures the pad). **The branch's anaclk1
node and SSI assigned rates revert to 45158400**, and the F5 narrative is rewritten to record this
hardware measurement as the authority. My "pm = 31/127 via PLL4 at 722.5344 MHz" derivation was
arithmetically real but describes an arrangement the hardware does not implement — and your drift
point kills it as a design choice anyway: with `CCM_CCOSR` showing CLKO off, the codecs take MCLK
from the board oscillator, so an SSI clock synthesized from the 24 MHz reference would free-run
against MCLK and hand the AK4458/AK4452 a slipping MCLK/LRCK ratio. PLL4 stays bypassed from CLK1,
as stock runs it. (Also conceded: my "the PLL path could not synthesize it" objection in round 1 was
wrong on its own terms — the AV PLL's `round_rate` clamps to 27x/54x the 24 MHz reference, and
722.5344 MHz is an exact multiple; the fractional grid reaches it. The conclusion survives on your
drift argument, not on my reachability argument.)

### CONCESSION 2 — SSI3 stays a slave of SSI2 (F4): machine driver adopted

Your port reads (`port 6 PTCR = 0x00000800`, `port 7 PTCR = 0x8C400800`, TFSEL field 1 = PORT2_SSI1
in the 0-based layout) match the stock values I decoded, with one refinement I had wrong: port 6's
TXC/TXFS are **inputs** (not driven) — my "mirror" reading of the wire port was backwards. And the
two-drivers-on-one-line risk is real: my SSI3-master arrangement drove the AUD6 clock pads while the
codec side could also drive them. **Adopted wholesale**: the merged `imx-sp16` machine driver
(SSI3 + codecs as clock consumers), `pioneer,fixed-baudclk`, patch 0006's stale dual-FIFO clear,
and patch 0003's stock codec setup. The `sound-sp16` simple-audio-card node and my patch 0001's
codec half are superseded by PR #14's patches 0003–0006 on rebase.

### CONCESSION 3 — the stale dual-FIFO bits (already adopted in the PR #14 response; restated for the record)

TFEN1/RFEN1/TCH_EN surviving kexec halved every stream (22049.9 Hz → 44099.87 Hz with patch 0006).
Fsl_ssi only ever sets those bits, and QEMU starts from zeroed registers, which is why no host test
could see it. Carried into this branch via the rebase.

### HELD (one point) — the F21 slot mask on your CPU-16x16 path

Your driver uses DSP_B with CPU 16×16 slots. `fsl_ssi_set_dai_tdm_slot()` writes
`STMSK = ~tx_mask`; unless the machine driver passes `tx_mask = 0xffff0000`, the register lands at
`0xFFFFFFFF` (all slots masked) — the exact defect F21 fixed on this branch. Your measured audio says
the path works on hardware, so either the driver passes the mask or the AUDMUX/SSI state already
carries it; either way, please confirm which, because it is the one mechanical property my static
pass could not settle from your description alone. If your driver already passes the mask, F21 is
closed on your path too and this branch simply drops its DTS mask properties on rebase (they would
double-apply if the driver also sets them — worth one shared note).

### Pin 133 (SEL_xDSF/THRU) — conceded, with a boundary note

Your DaveSmithManager reading (1 = filter in the MAIN analog path in MASTER+ACTIVE, 0 otherwise) is
the stock truth, and my hog (`output-low`) therefore matches stock's *default-off* state without
being a permanent fixture. The runtime contract in `kernel/AGENTS.md` (§3, H-05/ERR-11: keep pin 133
at 0) is a kernel-side guardrail for the kexec/initramfs context; your `tristan/dsf-pins` approach
(set 0 at boot, release to the app) is the correct shape and this branch adopts it on rebase — the
hog stays until the release lands, then the app owns it like stock.

### Accepted without argument

F1 (no passive cooling stage — critical trip only), F3/F17 (VBUS switch unconfirmed; your `-71`
observation fits the unmodeled enable), F8 (your 107–142 s warm-restart measurement is new evidence
for the reset-path item), F12, F13, and the eMMC/FEC/PMIC/SDMA/SPI confirmations. F26 (panel pads)
is already recorded.

### Rebase plan (this branch onto current `main`)

1. `anaclk1` + SSI rates → 45158400; F5 narrative rewritten around the hardware measurement.
2. Drop `sound-sp16` simple-audio-card → `imx-sp16` machine driver (patch 0005) + `pioneer,fixed-baudclk`
   (0004) + patch 0006 + patch 0003's codec setup; my patch 0001's regmap/hw_params work is subsumed
   (keep only what 0003 lacks, if anything).
3. `dai-link@2` SSI3-master → slave arrangement per the machine driver; audmux port 6/7 to your
   hardware-verified values.
4. F21 slot mask: keep the DTS properties only if the machine driver does not set the mask itself (§4).
5. `pinctrl_ecspi1` → stock pads (CSI0_DAT4-7, CS1 = DISP0_DAT15) per F26/PR #19.
6. Pin-133 hog → boot-default + release per `tristan/dsf-pins`.

— hdslave, `review/driver-stability`
