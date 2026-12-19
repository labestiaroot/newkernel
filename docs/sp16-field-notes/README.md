---
id: newkernel-sp16-field-notes
title: "SP-16 on Linux 6.12: field notes - hardware facts, gotchas, measurements and lessons"
type: field-notes
version: "1.0.0"
status: active
date: "2026-12-18"
repository: "labestiaroot/newkernel"
author: Tristantinus
covers:
  - "stock 3.0.101-2790-gc248ed7 (Pioneer firmware as shipped)"
  - "6.12.120-sp16 (our test images, 2026-12-17 and 2026-12-18)"
---

# SP-16 on Linux 6.12: field notes

These notes collect what we learned bringing the Pioneer TORAIZ SP-16 (i.MX6Q rev 1.5, 4 × Cortex-A9 at 996 MHz) up on Linux 6.12: hardware facts, traps, measurements, and the mistakes we made on the way. The goal is that nobody has to find any of it again.

They add to the repo's own documents; they don't replace them. Where a fact is already written down here (for example the audio clock in [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md) section 5.1), we link to it. Where our measurements disagree with a repo document, the disagreement is a note in [`corrections.md`](./corrections.md); we have not edited anyone else's files.

## Files

| File | Subsystem |
| :--- | :--- |
| [`boot-and-handover.md`](./boot-and-handover.md) | The stock side, kexec, watchdog behaviour, the 6.12 restart path, the eMMC, U-Boot |
| [`clocks-and-audio.md`](./clocks-and-audio.md) | Audio clock, SSI and codec registers, SDMA, measured rates, small periods |
| [`display-and-gpu.md`](./display-and-gpu.md) | LCD timing, fbcon, page flipping, etnaviv and Mesa, GPU power (VDD_PU) |
| [`panel-and-touch-strip.md`](./panel-and-touch-strip.md) | The front-panel MCU on ECSPI1, touch decode, POWER, the AD7147 touch strip |
| [`pins-and-usb.md`](./pins-and-usb.md) | Pins 133/134/MIDI_PASS, pin 93, other audio GPIOs, USB-A and USB-B |
| [`performance.md`](./performance.md) | Syscall cost, dynticks, HZ, hardening, L2, MMDC, PMU, IRQ placement, the audio thread |
| [`thermal-and-power.md`](./thermal-and-power.md) | Temperature scales, measured temperatures, cpuidle, cpufreq |
| [`network.md`](./network.md) | DHCP, routes, SSH host keys, stock dropbear quirks |
| [`testing-methods.md`](./testing-methods.md) | How we measured, the remote recipes, tool gaps on the unit |
| [`mistakes.md`](./mistakes.md) | What we got wrong, how we found out, what was corrected |
| [`corrections.md`](./corrections.md) | Places where a repo document disagrees with what we measured |

## How to read the evidence labels

Every fact has a label saying how we know it, and a date.

| Label | Meaning |
| :--- | :--- |
| **measured** | Measured on the real SP-16 (one unit), with the method in [`testing-methods.md`](./testing-methods.md). Single runs are marked as such. |
| **stock regs** | Read live from the running stock 3.0.101 kernel's registers (read-only `/dev/mem`, always-on blocks only) or from its `/proc` and `/sys` files. |
| **GPL** | Read in Pioneer's GPL source release for the SP-16 (version 1.30, 2017), cited by its path inside that release, for example `linux-3.0.101/arch/arm/mach-mx6/subucom_spi.c`. We describe what the code does in our own words; no Pioneer code is copied here. |
| **static** | Static analysis of stock binaries (the 1.60 kernel image or the stock application). Facts only, no code or addresses beyond what is needed. |
| **6.12 src** | Read in the mainline 6.12.120 source. |
| **inferred** | Reasoned from the above, not measured. Treat as a hypothesis. |
| **schematic** | From the repo owner's schematic cross-check, as posted on [#13](https://github.com/labestiaroot/newkernel/pull/13). |
| **observed** | Seen on the unit, but not as a controlled measurement (a log line, a one-off event). |
| **code** | Read in code we name: a PR here (for example "#26 code"), or our application. |

A few rows name their source directly instead: the boot contract, a repo rule, a build, a group decision.

**Dates** are the local day of the unit session. Our evidence PR [#25](https://github.com/labestiaroot/newkernel/pull/25) uses UTC, so a late-evening run can carry the next day's date there.

**One unit.** Every measurement here comes from one SP-16. Where a number could depend on the unit (fuses, temperature, clock trim), the text says "on this unit".

## Related pull requests

| PR | What it carries | State when written |
| :--- | :--- | :--- |
| [#13](https://github.com/labestiaroot/newkernel/pull/13) | SDMA (firmware fetched, no blob), console, shared codec reset, USB-A host, tempmon | merged |
| [#14](https://github.com/labestiaroot/newkernel/pull/14) | Stock sound cards: `imx-sp16` machine driver, 45.1584 MHz SSI clock, SSI3 slaved to SSI2, stock codec bytes, patch 0006 | merged |
| [#20](https://github.com/labestiaroot/newkernel/pull/20) | USB-B Epson S1R72V27 device controller port (compile-tested) | draft |
| [#22](https://github.com/labestiaroot/newkernel/issues/22) | Issue: the #21 app start on hardware | issue |
| [#23](https://github.com/labestiaroot/newkernel/issues/23) | Issue: audio clock and SSI3 role in the driver review (settled on 45.1584 MHz, SSI3 slaved) | issue |
| [#25](https://github.com/labestiaroot/newkernel/pull/25) | Evidence: audio-thread CPU, stock vs 6.12 (builds, project, method, raw data) | draft |
| [#26](https://github.com/labestiaroot/newkernel/pull/26) | Init: hardware-proven app start, restart and exit | draft |
| [#27](https://github.com/labestiaroot/newkernel/pull/27) | Display: stock LCD timing, no fbcon | draft |
| [#28](https://github.com/labestiaroot/newkernel/pull/28) | GPU power held on (PU LDO bypass, PU domain always on), etnaviv cores | draft |
| [#29](https://github.com/labestiaroot/newkernel/pull/29) | Panel on the native ECSPI1 SS1, CS per word in hardware, PIO | draft |
| [#30](https://github.com/labestiaroot/newkernel/pull/30) | Pins 133/134/MIDI_PASS app-switchable, boot level 0 | draft |
| [#31](https://github.com/labestiaroot/newkernel/pull/31) | No full dynticks (`NO_HZ_IDLE`) | draft |
| [#32](https://github.com/labestiaroot/newkernel/pull/32) | Exploit hardening off (security trade-off, maintainer decision) | draft |
| [#33](https://github.com/labestiaroot/newkernel/pull/33) | PMU on all cores, MMDC power saving as stock | draft |
| [#36](https://github.com/labestiaroot/newkernel/pull/36) | PU power gating as stock (patch 0019), replaces "held on" from #28 | draft |

## The short list: things that hang, reset or damage

Read these before touching the unit. Each one is explained in its subsystem file.

1. **Never read `codec_reg` on stock 3.0.101** (`/sys/devices/platform/soc-audio.*/AK44*/codec_reg`): kernel oops, the unit stays tainted until restart. See [`clocks-and-audio.md`](./clocks-and-audio.md).
2. **Never read the GPC PGC registers (`0x020DC260` and up) from user space.** On stock a read raised an external abort. See [`display-and-gpu.md`](./display-and-gpu.md).
3. **Never read GPU/VPU registers while the PU domain is off or clock-gated**, and never read SSI/AUDMUX on stock unless audio is streaming (clock-gated blocks can fault or hang the bus).
4. **Stock `reboot -f` freezes the unit.** Use a watchdog reset on stock. See [`boot-and-handover.md`](./boot-and-handover.md).
5. **Pin 93 (GPIO3_IO29) is the power latch.** Never touch it.
6. **Panel TX byte 0x67 bit 0 = the MCU cuts the power.** Never set it from a test tool.
7. **A SCHED_FIFO busy loop on CPU 0 can starve the 6.12 watchdog keeper and reset the unit.** See [`mistakes.md`](./mistakes.md).
8. **Unclean resets with files open for writing corrupt the eMMC FAT** (two logs, once). Stop the app and sync first.
