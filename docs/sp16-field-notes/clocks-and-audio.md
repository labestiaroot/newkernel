# Clocks and audio

The audio setup that is merged on `main` came from [#14](https://github.com/labestiaroot/newkernel/pull/14), and the clock section of [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md) (5.1) already states the result. This file keeps the evidence and the traps around it. Labels are explained in the [README](./README.md).

## 1. The audio clock

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The audio PLL (PLL4) is **powered down and bypassed** to the external CLK1/LVDS1 input: `ANADIG_PLL_AUDIO = 0x00117006` (POWERDOWN, BYPASS, BYPASS_CLK_SRC = CLK1). | stock regs (live, while streaming) | 2026-12-17 |
| All three SSIs take PLL4 (that is, the bypassed pad clock) undivided: `CCM_CSCMR1 = 0x0090A802` (ssi1/2/3_clk_sel = 2), `CCM_CS1CDR = 0x0E000200` (SSI1 and SSI3 /1/1), `CCM_CS2CDR = 0x00170000` (SSI2 /1/1), `CCM_CCGR5 = 0x0FFC00C1` (SSI clocks on). | stock regs | 2026-12-17 |
| CLKO1/CLKO2 are off (`CCM_CCOSR = 0x000E000F`): the codecs' MCLK comes from the board oscillator, not from the SoC. | stock regs | 2026-12-17 |
| The SSI root is **45.1584 MHz (1024 fs)**, not 22.5792 MHz. Stock's SSI dividers prove it: SSI1 `STCCR = 0x0000EF01` (PM=1, 16 words × 16 bit), SSI2 and SSI3 `STCCR = 0x00016107` (PM=7). With BCLK = root / (2 × (PM+1)), SSI1 runs 256 fs and SSI2 64 fs only from a 45.1584 MHz root. From 22.5792 MHz the same dividers give 22.05 kHz. | stock regs (STCCR read live while audio ran) | 2026-12-17 |
| The board clock chip is a CY2302 that doubles the 22.5792 MHz crystal to 45.1584 MHz into CLK1 (`anaclk_1`); it is enabled by GPIO7_IO12 (`audclk_enable`). | schematic (#13) + GPL (`linux-3.0.101/arch/arm/mach-mx6/board-mx6q_sabresd.c`) | 2026-12-17 |
| Stock's board code calls `clk_set_rate(anaclk_1, 22579200)` and sets each SSI to that rate. With PLL4 in bypass these calls change nothing in hardware; they only store a number, which is why stock's clock debugfs reports 22,579,200. **The register dump and the measured rate are the ground truth, not that number.** | GPL + stock regs | 2026-12-17 |
| Measured rate on stock: **44,099.85 Hz** from `/proc/asound` (`hw_ptr` over elapsed time, both cards agree, -3.4 ppm against the system timer), and **44,104 Hz** timed against an external reference over 20 s. | measured | 2026-12-17 |
| Measured rate on 6.12 with #14 + patch 0006: **44,099.86-44,099.87 Hz on SSI1, SSI2 and SSI3, 0 xruns**, with CCM/ANATOP and SSI STCR/STCCR equal to stock while streaming. | measured | 2026-12-17 |
| Why PLL4 must stay bypassed (not re-rated to 722.5344 MHz from the 24 MHz reference, as proposed in the driver review): the codecs' MCLK comes straight from the board oscillator, so a PLL-made BCLK/LRCK would drift against MCLK (the codecs see a slipping MCLK/LRCK ratio). It would also change the clock source versus stock. | inferred (from the register facts) | 2026-12-17 |

## 2. SSI, AUDMUX and codecs

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Link 0: SSI1 → AK4458 (I2C 0x10), card `ak4458audio`, S16_LE **16 channels**, DSP_B, SSI master, BCLK 256 fs (16 slots × 16 bit). The AK4458 runs TDM256 with 8 slots × 32 bit, so each DAC channel is one 32-bit word: ALSA channel 2k = upper 16 bits, 2k+1 = lower 16 bits. | GPL (`sound/soc/imx/imx-ak4458.c`, `imx-ssi.c`) + static (1.60 kernel) | 2026-12-17 |
| Link 1: SSI2 → AK4452 #0 (I2C 0x12) TX and AK5386 (input ADC) RX, I2S, SSI master, 64 fs, S24_LE 2 ch. Link 2: SSI3 → AK4452 #1 (I2C 0x13) TX and AK5386 (filter return) RX, **SSI3 is a slave of SSI2** through the AUDMUX. | GPL (`imx-ak4452.c`) + schematic | 2026-12-17 |
| AUDMUX as stock (read back through the 6.12 audmux debugfs with #14): port 7 (SSI3) PTCR `0x8C400800` = TX FS/CLK from port 2 (SSI2); port 6 (AUD6) PTCR `0x00000800` = **the AUD6 clock pads are inputs**, never driven. Making SSI3 a master that drives AUD6 risks two drivers on one net. | GPL + measured | 2026-12-17 |
| **SSI3 needs SSI2 running.** A lone SSI3 stream blocks for ever, because its clocks come from SSI2. | measured | 2026-12-17 |
| Codec bytes on stock, registers 0x00-0x0E: AK4458 `8D 22 00 FF FF 00 00 02 00 00 8D 0C 00 00 50` (0x0F-0x14 `FF`); AK4452 #0 and #1 `87 22 00 FF FF 00 00 02 00 00 0D 0C 00`. Stock's codec drivers write only registers 0x00, 0x07 and 0x0A; every other register stays at the chip default after the shared reset pulse. No mixer controls, no volume, no mute. | static (1.60 kernel) + GPL (`sound/soc/codecs/ak4458.c`, `ak4452.c`) | 2026-12-17 |
| On 6.12 (#14) the codec bytes read back **byte-for-byte as stock with all five streams open** (read while open, because mainline DAPM changes power bits when idle). | measured | 2026-12-17 |
| Mainline exposes codec controls stock never had. The AK4458 "Digital Filter Setting" control reports "Sharp" while the chip holds "Short delay sharp"; an `alsactl store` + `restore` would change the filter. Don't restore mixer state. | 6.12 src | 2026-12-17 |
| Shared reset ADDA_xRST = GPIO4_IO30, active low, feeds all five converters. Stock pulses it low for 80 ms at boot, then holds it high for ever. | GPL + schematic | 2026-12-17 |
| AK5386 has no control port; its mode is set by pins. | GPL (no driver) | 2026-12-17 |
| Analog filter DAC = TI DAC7811 on ECSPI5 CS0, mode 1, 1.5 MHz, 16-bit words. Stock's `dac_spi` driver forces the top nibble of each word to `0001`, so the wire word is `0x1000 \| code`. A plain `spidev` user must set that nibble itself. | GPL (`linux-3.0.101/arch/arm/mach-mx6/dac_spi.c`) | 2026-12-17 |

## 3. The kexec trap: stale dual-FIFO bits (patch 0006)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The first 6.12 audio test measured **22,049.9 Hz**, half rate, although CCM and STCCR equalled stock. | measured | 2026-12-17 |
| Cause: stock's SSI driver always enables **dual FIFO** (`STCR` TFEN1, `SCR` TCH_EN; stock SSI1 `STCR = 0x3EA`). kexec leaves those bits set. 6.12's `fsl_ssi` only ever *sets* them (when it uses dual FIFO) and never clears them, and the DTS uses single-FIFO SDMA, so the stream drained at half rate. | measured + 6.12 src | 2026-12-17 |
| Fix: patch 0006 clears TFEN1/RFEN1/TCH_EN in `fsl_ssi_hw_init` when dual FIFO is not used. After it: 44,099.87 Hz on all three SSIs. | measured | 2026-12-17 |
| General lesson: **every block stock leaves running survives kexec with stock's settings.** A 6.12 driver that only sets bits it needs will inherit the rest. | inferred (this case + the #11 handover fixes) | 2026-12-17 |

## 4. SDMA

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Without `CONFIG_IMX_SDMA` and its firmware, the SSIs and ECSPIs defer for ever ("can't get the TX DMA channel"). #13 enables SDMA and fetches `sdma-imx6q.bin` at build time from linux-firmware with a SHA-256 check (no blob in git). | measured (#11 logs) + #13 | 2026-12-17 |
| The SDMA peripheral type numbers in 6.12 (`include/linux/dma/imx-dma.h`): **10 = `IMX_DMATYPE_ATA`**, **22 = `IMX_DMATYPE_SSI_DUAL`**. `fsl_ssi` turns on dual FIFO only when the third `dmas` cell is 22. A `dmas` cell of 10 on an SSI loads the ATA script, which the i.MX6Q doesn't have. (A change that did this was dropped before #24 merged.) | 6.12 src | 2026-12-18 |
| Dual FIFO, a different FIFO watermark and threaded IRQs each change the audio timing. Each needs its own measurement on the unit before it goes in; what is proven is single FIFO + patch 0006. | measured (what is proven) + inferred | 2026-12-18 |

## 5. Streams and periods

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock streams: `MasterOut` (AK4458) S16_LE 16 ch 44.1 kHz period 64 / buffer 128; `HeadphoneOut & Input` and `Send & Return` (AK4452) S24_LE 2 ch, period 64, buffer 256 (capture 128 on #0). Stock's codec DAIs offer no S32_LE (a Pioneer driver limit, not a chip limit). | stock regs (`/proc/asound`) + static | 2026-12-17 |
| Card numbers differ between kernels (in our 6.12 images the AK4458 card was card 1 and the AK4452 card card 2; on stock card 0 and card 1). Open cards by name: `hw:ak4458audio,0`, `hw:ak4452audio,0` and `,1`. | measured | 2026-12-18 |
| On 6.12 the driver grants **48-frame** periods (buffer 96 on the AK4458, 192 on the AK4452s) and **32-frame** periods (buffer 64 / 128). | measured | 2026-12-18 |
| 48 × 2 with a playing project: **0 xruns in 300 s** (one run). 32 × 2: **1-4 xruns per 5-10 minutes** (three runs: 2 in 600 s, 1 and 4 in 300 s); one 60 s run with the SDMA IRQ on CPU 2 had 0. Work in progress: single runs, no conclusion yet on what fixes 32. | measured | 2026-12-18 |
| Stock 3.0 also reported 32-frame `hw_params` in one test, so small periods are not 6.12-only. That stock run gave no xrun data (the script needed `pidof`, which stock BusyBox lacks). | measured (partial) | 2026-12-18 |

## 6. Never do this

- **Never read `codec_reg` on stock 3.0.101.** `cat /sys/devices/platform/soc-audio.*/AK44*/codec_reg` oopses the kernel: Pioneer's codec driver has no read callback, and the register dump calls a NULL pointer. We did it once (three oopses); the unit kept running but stayed tainted until restart. Codec values for stock must come from the driver code. (measured, 2026-12-17)
- **Never read SSI or AUDMUX registers on stock through `/dev/mem` unless audio is streaming.** The SSI clocks are gated otherwise, and a read of a gated block can fault. (inferred; the live STCCR read above was done while streaming)
- **Never re-rate PLL4 or make SSI3 a clock master** (section 1 and 2).
