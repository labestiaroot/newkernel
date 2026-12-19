# Front panel MCU and touch strip

Pads, buttons, encoders, pots, LEDs, the touch screen and the POWER key all go through one MCU on ECSPI1. The touch strip is a separate AD7147 on ECSPI3. On stock both are driven by Pioneer kernel drivers with their own timer threads; on 6.12 both are `spidev` and the application does the work. Labels are explained in the [README](./README.md).

## 1. Panel MCU: the link

| Fact | How we know | Date |
| :--- | :--- | :--- |
| ECSPI1 pads are **CSI0_DAT4-7** (select-input 3) with CS1 on **DISP0_DAT15**. An earlier 6.12 DTS used KEY_COL0/ROW0/COL1, which go nowhere on this board. | GPL (`linux-3.0.101/arch/arm/mach-mx6/board-mx6q_sabresd.h`) + stock regs (pad snapshot) | 2026-12-17 |
| SPI **mode 1** (CPOL 0, CPHA 1), **1.5 MHz**, **32-bit words**. Stock byte-swaps every 32-bit word in the driver (`swab32` when the app sets "endian 1"), and the controller sends each word MSB first, so the wire carries the frame in plain byte order. On `spidev`: 32 bits per word plus a word swap in userspace. | GPL (`subucom_spi.c`, `board-mx6q_sabresd.c`) | 2026-12-17 |
| One full-duplex 128-byte exchange every **3 ms** (333 per second). RX byte 0 = 0x01, TX byte 0 = 0x02; CRC-16/X-25 over bytes 0-123, little-endian at 124/125; TX 0x77 = 0xAA sync. | GPL + measured | 2026-12-17 |
| CS0 on the same bus is the updater MCU (used only for its firmware flashing). Never select it. | GPL | 2026-12-17 |
| **TX byte 0x67 bit 0 = standby: the MCU cuts the unit's power.** TX 0x66 bit 0 = hard mute. LED bytes must stay ≤ 74, the dimmer 1-4. Any test tool should refuse to send a frame that breaks these. | GPL + app code | 2026-12-17 |
| Stock's exchange thread is a kernel thread at SCHED_FIFO 98 bound to CPU 0. | GPL (`subucom_spi.c`) | 2026-12-17 |
| After kexec the panel works on 6.12 from the first frame (300/300 good CRC frames in the first test); stock's MCU state carries over. | measured | 2026-12-17 |

## 2. The XREADY gate and the 1 s all-00 blocks

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock transfers only after the MCU has toggled **XREADY2 = GPIO5_IO31** (CSI0_DAT13, "Panel uCOM2 INT") since the last transfer. The gate starts with "last level = 1". If the line has not toggled, stock re-checks every 100 µs, at most 11 times, then skips the tick. | GPL (`subucom_spi.c`, `CONFIG_SPI_RETRY_TRANSFER`) | 2026-12-17 |
| Without that gate, exchanges that come back to back (gap 0, or a late wake-up followed by an immediate exchange) make the MCU answer with **all-zero frames in blocks of about 1.01 s × n** (about 333 frames each, on the MCU's own clock, drifting about 1 % against ours). Inputs inside a block are lost or arrive late, and LEDs flicker. | measured | 2026-12-17/18 |
| The proof (arms on the unit): gap 0 with late wakes = blocks (12 blocks, about 50 % invalid); 1 ms minimum gap = one short block; **the stock XREADY gate = clean**; a stretched exchange with the gap = clean, without = blocks. Stock's own driver counters showed 0 failed transfers. | measured | 2026-12-18 |
| With the gate, XREADY2 toggles once per exchange. Our early reading "XREADY never toggles after kexec" was a test artifact: we read it while *not* transferring, and the line only answers exchanges (with "last = 1" and the line resting at 1, a gate that waits before the first transfer deadlocks by construction; prime it with one exchange). | measured | 2026-12-18 |
| Final setup: the stock gate as default, plus a minimum gap; the reader at SCHED_FIFO 90 on CPU 0 (as stock: CPU 0). In the application: **0 blocks, 1 bad frame in 11,752**. | measured | 2026-12-18 |
| Valid TX frames matter less than timing, but send a valid all-off frame (hard mute on) from the first tick: stock itself clocks out zeros until the app's first frame, and invalid frames are refused by the MCU. | measured + GPL | 2026-12-17/18 |

## 3. Chip select per word, and PIO

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock muxes DISP0_DAT15 as the **native ECSPI1_SS1** and lets the controller negate SS between 32-bit words (burst length 32, SS_CTL). The panel expects CS framed per word. | GPL (`board-mx6q_sabresd.h`, `drivers/spi/spi_imx.c`) | 2026-12-17 |
| With a GPIO chip select, a 128-byte frame on 6.12 is 32 separate 4-byte transfers: one interrupt and wake-up per word, about **10,000 SPI interrupts per second** on CPU 0, and the reader cost **37.5 %** of CPU 0. | measured | 2026-12-18 |
| Native SS1 plus `SPI_CS_WORD` (a small patch lets `spidev` pass it) makes the frame one transfer, framed per word in hardware: the reader drops to **6-8 %** of CPU 0. See [#29](https://github.com/labestiaroot/newkernel/pull/29). | measured | 2026-12-18 |
| In 6.12's `spi-imx`, a 4-byte transfer at 1.5 MHz is above the polling limit, so each word waits for an interrupt and wakes the calling thread. | 6.12 src | 2026-12-17 |
| **With the panel on SDMA the unit had audio xruns** (A/B runs: 7 / 0 / 4 per 30 s). In PIO: 0 since. Keep `ecspi1` without `dmas`. | measured | 2026-12-18 |
| With native SS1, the GPIO line that a `cs-gpios` entry would have held for CS0 (the updater MCU, "ucom1") must still be kept inactive: #29 holds it with a gpio-hog. | #29 + inferred | 2026-12-18 |

## 4. Decoding

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Touch screen: X = RX 0x2c/0x2d, Y = RX 0x2e/0x2f, each a big-endian 16-bit raw 10-bit resistive reading (0-1023), not screen coordinates. Raw X runs right to left, raw Y top to bottom. There is **no pen-down flag and no pressure value**: idle reads a small non-zero pair (about 4,3). | measured + app code | 2026-12-17 |
| So contact must be decided from the reading, as stock's app does: plausible range, inside the calibrated box, and several steady frames in a row. Treating any non-zero pair as a touch gives an endless stream of fake touches. | measured | 2026-12-17 |
| Touch works on 6.12 once decoded that way. Measured corners on this unit: 29,24 / 762,26 / 28,452 / 761,456 (screen px), centre 399,258. | measured | 2026-12-18 |
| **POWER key = RX[5] bit 4, active low.** It works on 6.12. (Our first runs missed it inside the all-00 blocks.) | measured | 2026-12-18 |
| All 32 RGB LEDs light. At low levels (10 of 74) some pads look dark; level 30 shows all. | measured | 2026-12-17 |
| Pot 2 (HP CUTOFF) sits near the rail and jumps by up to 160 while pads are hit. Stock's app averages it; check stock before calling it a 6.12 problem. | measured | 2026-12-17 |

## 5. Touch strip (AD7147)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| AD7147 on **ECSPI3 CS0** (DISP0_DAT0-3, CS = DISP0_DAT3 as native SS0 on stock), **SPI mode 3, 1.5 MHz**, 32-bit words. One register per CS frame: write word `(0xE000 \| addr) << 16 \| data`, read word `0xE400 \| addr` with the data on MISO. Holding CS across words makes reads skip registers and corrupts every second write. | GPL (`linux-3.0.101/arch/arm/mach-mx6/cdc_spi.c`, `board-mx6q_sabresd.c`) | 2026-12-17 |
| Power: GPIO4_IO25 (`cdc_pcon`) high = strip powered. Interrupt line GPIO4_IO28. | GPL | 2026-12-17 |
| Stock's driver does all the work in the kernel: a 3 ms timer wakes a FIFO 98 kthread on CPU 0 that reads the stages and computes the position. On 6.12 that work moves to userspace. | GPL | 2026-12-17 |
| Stock init values: 8 stages (CIN0-7, one per stage, others to bias), AFE offset 0x0100, sensitivity 0x2020, per-stage offset/clamp pairs (offset 2750-3100, clamp 80 % of offset), `PWR_CONTROL = 0x0270` (8 stages, decimation 64, full power), `AMB_COMP_CTRL0..2 = 0x32F2, 0x0119, 0x0832`, `STAGE_COMPLETE_INT_EN = 0x0080`, `STAGE_CAL_EN = 0x00FF` written last, then a forced calibration. | GPL (`cdc_spi.c`) | 2026-12-17 |
| On 6.12 after kexec the chip is **still configured by stock** (DEVID reads 0x1471; it works without re-running the init). Position 0-127, two-finger and "big touch" flags, **no pressure**, 0 SPI errors. | measured | 2026-12-17 |
| Never issue stock's CDC reset ioctl (a 2 s blocking stall in the stock driver; already a rule in this repo). | repo rule (`CDC-SPI-32`) | - |
