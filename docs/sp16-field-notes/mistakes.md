# Mistakes we made, and the corrections

Written down so the same mistakes are not made twice. Each entry says what we believed or did, how we found out, and what is true now. Labels are explained in the [README](./README.md).

## 1. 22.5792 MHz vs 45.1584 MHz (2026-12-17)

- **What we believed:** our first clock notes read stock's live CCM/ANATOP correctly (PLL4 bypassed, SSIs undivided) but concluded the SSI root was the 22.5792 MHz crystal, and the first 6.12 DTS used 22579200.
- **How we found out:** stock's SSI dividers (PM=1 on SSI1, PM=7 on SSI2) give 44.1 kHz only from 45.1584 MHz, and stock measures 44,099.85 Hz. The schematic later showed the CY2302 doubler.
- **Then a second wrong turn:** the first 6.12 run measured 22,049.9 Hz with the clock and dividers equal to stock. We suspected the clock again. The real cause was stale dual-FIFO bits from stock (patch 0006, see [`clocks-and-audio.md`](./clocks-and-audio.md)).
- **The same question came up again in review** and was settled with the register dump, the measured rates and the schematic ([#23](https://github.com/labestiaroot/newkernel/issues/23)); `main` has 45.1584 MHz with PLL4 bypassed.
- **Lesson:** a clock rate reported by a clock framework is the number it was told, not a measurement. Measure the sample rate.

## 2. The engine bench without samples (2026-12-18)

- **What happened:** the first 6.12 run of the static engine bench gave 143 µs per block, "2.5 × faster than stock". The project's sample paths did not resolve on 6.12 (the eMMC was mounted elsewhere), so no samples loaded and the engine rendered almost nothing.
- **Correction:** re-run with the eMMC bound where the paths expect it: 365 µs vs stock's 372, i.e. the same speed. One arm (stock-like L2 settings alone) was never re-run and has no valid result ([#25](https://github.com/labestiaroot/newkernel/pull/25), flaw F1).
- **Lesson:** check the bench's "missing samples" line before reading its numbers.

## 3. Reading the GPC PGC registers (2026-12-18)

- **What we did:** our GPU power plan listed `PGC_GPU` at `0x020DC260`-`0x020DC26C` among "always-on registers safe to read" and planned to check them through `/dev/mem`. A read of `0x020DC260` on stock, while the app drew, raised an "external abort on non-linefetch"; the reading process died with a bus error.
- **Correction:** never read the PGC block from user space. Use genpd's debugfs on 6.12 and the regulator state. Reads of anatop `REG_CORE`, `MISC0`, `MISC2`, `ANADIG_PLL_AUDIO` and the CCM gave no trouble.
- **Lesson:** "always-on" in the reference manual's power tree does not mean "readable from user space at any time". Keep a short whitelist of registers actually read without trouble, and stay inside it.

## 4. A real-time test tool starved the watchdog keeper (2026-12-18)

- **What happened:** a panel timing test (`--inject gap` arm) ran a SCHED_FIFO 90 busy loop on CPU 0. The 6.12 watchdog keeper could not run, WDOG1 expired, and the unit reset by itself. After the reset the menu also picked a plugged-in stick as the session, so our eMMC test apps were "not found".
- **Correction:** don't run unbounded RT loops on the keeper's CPU; give RT test loops a sleep in every iteration. Know which session folder the menu chose before running anything.
- **Lesson:** the keeper is an ordinary thread; any RT thread can starve it. That is the watchdog doing its job, but it costs a reset.

## 5. Reading `codec_reg` on stock (2026-12-17)

- **What happened:** we read `/sys/devices/platform/soc-audio.*/AK44*/codec_reg` on stock to get the codec registers. Pioneer's codec driver has no read callback, so each read oopsed (three oopses). The unit kept running, tainted until restart.
- **Correction:** stock's codec values come from the driver code (static analysis plus Pioneer's GPL source). On 6.12 the mainline driver reads them safely.

## 6. "XREADY never toggles", and "the MCU doesn't report touch or POWER" (2026-12-17)

- **What we believed:** after kexec, XREADY2 rests at 1 and never toggles, so we turned the gate off and exchanged every 3 ms. Then touch and POWER seemed missing, and we guessed the MCU stopped reporting them.
- **How we found out:** XREADY2 answers exchanges; we had read it while not transferring. Without the gate, back-to-back exchanges caused the 1 s all-00 blocks, and touches and the POWER tap fell into the blocks (plus our first touch decoder treated idle noise as touches).
- **Correction:** stock's gate (primed with one exchange) and a minimum gap: 0 blocks. Touch and POWER work ([`panel-and-touch-strip.md`](./panel-and-touch-strip.md)).
- **Lesson:** measure a handshake line while the handshake is happening.

## 7. Panel on SDMA (2026-12-18)

- **What we did:** put ECSPI1 on SDMA to save CPU.
- **Result:** audio xruns (7 / 0 / 4 per 30 s in A/B runs). Back to PIO; the CPU saving came from the native chip select instead.

## 8. `reboot -f` as the first restart step (2026-12-17)

- **What we did:** our first 6.12 restart path called `reboot -f` first: 107-142 s back to stock instead of about 20 s.
- **Correction:** flush the eMMC cache, then a 1 s watchdog reset, with `sysrq b` and `reboot -f` as fallbacks: 25-39 s every time ([`boot-and-handover.md`](./boot-and-handover.md)).
- **Also:** the original contract text expected 12-15 s. Nobody had measured it; the real figure includes stock's own boot.

## 9. A test image with an init that hangs (2026-12-17/18)

- **What happened:** an image built from `main` for reviewing another change still carried the #21 app path, which stops before the eMMC mount and network on hardware ([#22](https://github.com/labestiaroot/newkernel/issues/22)). The unit sat in 6.12 until a power cycle.
- **Lesson:** every hardware test image needs a known-good init, whatever else it tests.

## 10. fsck on a mounted volume (2026-12-17)

- **What happened:** repairing the FAT after unclean resets, `umount` silently failed (processes had their cwd on the volume), and fsck ran on the volume while it was still mounted read-only. We restarted at once and repaired it properly afterwards.
- **Lesson:** check that `umount` succeeded before fsck.

## 11. Measurement flaws we caught later (2026-12-18)

- The first stock-vs-6.12 app A/B used two different app commits and PLAY by hand. Repeated with one source tree and self-play ([#25](https://github.com/labestiaroot/newkernel/pull/25) F2).
- A "CPU drawing on stock" run used a switch compiled only into the 6.12 build, so it was really a GPU-drawing repeat (F4).
- Part of the hardening-off gain was the profiler's own clock marks getting cheaper (`ARM_PAN`); compare net figures.
- Moving the SDMA interrupt to the audio core looked like a good idea and made it worse.
- A stock 32-frame test relied on `pidof`, which stock BusyBox doesn't have, so it produced no xrun data.

## 12. Things we still don't know

- The stock thermal formula (see [`thermal-and-power.md`](./thermal-and-power.md)).
- Why one forced exit took 69 s.
- Whether USB-B enumerates under 6.12.
- The audio routing with pin 133 = 1, the limiter with pin 134 = 1, and DIN THRU on 6.12.
- What fixes the remaining xruns at 32-frame periods.
