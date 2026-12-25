# Time source: Cortex-A9 global timer instead of the GPT

The kernel reads the time in every context switch, interrupt, timer update,
idle entry and exit and `clock_gettime()`. On the i.MX6Q that was the GPT, a
3 MHz counter behind the peripheral bus. Patch 0094 lets the SP-16 use the
counter in the Cortex-A9 private region, next to the local timers. Patch 0095
reads its low word only, one access instead of three. The local timers keep
the clock events, and the GPT stays registered. Patch 0100 keeps the GPT when
the counter does not run, or when `arm_global_timer=off` is on the command line.

**Not yet run on a unit.** In QEMU the kernel selects the counter and the
time never went backwards. QEMU gives exact instruction and register-access
counts. It says nothing about how long a register read takes.

## When it is available

The counter runs from the ARM peripheral clock. `sp16.config` keeps cpuidle
and cpufreq off, and WFI leaves that clock running, which the local timers
already depend on. `SOC_IMX6Q_ARM_GLOBAL_TIMER` cannot be selected together
with `CPU_IDLE` or `ARM_IMX6Q_CPUFREQ`. Revisit it before enabling either.
NXP does not recommend this timer, "due to limitations of this timer
specifically in low power mode operation" ([errata list](https://www.nxp.com/docs/en/errata/IMX6DQCE.pdf),
ERR003717). The erratum itself concerns the timer's interrupt, which stays unused
here.

Suspend to RAM is not covered: it powers the counter down, and the wake-up
path calls `udelay()` before the driver restarts it. Nothing here suspends the
SP-16 today.

`udelay()` uses the counter as well and gets more exact: `udelay(1)` was two
GPT ticks, 0.33 to 0.67 µs.

The driver refuses Cortex-A9 revisions before r2p0. The i.MX6Q is r2p10.
QEMU's `sabrelite` is r0p0 by default, so the CI smoke test still runs on the
GPT. Add `-global cortex-a9-arm-cpu.midr=0x412fc09a` to test the counter.

## Compare on a unit

1. Boot the image and check
   `/sys/devices/system/clocksource/clocksource0/current_clocksource`. It must
   read `arm_global_timer`. The last `sched_clock` line of the boot log must be
   at about 498 MHz.
2. Pin [`sysbench`](evidence/audio-cpu-2026-12-18/scripts/sysbench.c) to
   CPU 1 and run it. The published `clock_gettime(MONOTONIC)` minimum on the
   GPT is 980 ns, and the null syscall is 470 ns. Then write `mxc_timer1` to
   `current_clocksource` and repeat in the same boot.
3. Compare this image with and without `arm_global_timer=off`, with the same project playing:
   time per block, late blocks, XRUNs and wake-to-run delay, at least two
   boots each, in both orders.
4. Check the rate. A wrong rate now shifts the time of day, not only timers.
   The measured sample rate must stay at 44,100 Hz within the
   earlier spread. Compare `date` with a reference over an hour, once idle
   and once playing.
5. Record power and temperature, idle and playing. A lower CPU load must not
   come with a higher idle draw.

## Going back to the GPT

`arm_global_timer=off` on the command line leaves the counter alone. The GPT then
serves everything, as before these patches, so one image can be compared with
itself.

`clocksource=mxc_timer1`, or writing it to `current_clocksource`, goes back only
in part: `sched_clock` and `udelay()` still read the counter.

If the counter stands still at boot, the driver prints a warning and leaves the
GPT in place. Without that check the first `udelay()` would never return. The
driver does not check the rate.

`SP16_CMDLINE` replaces the command line of the device tree. To add an option,
copy `/proc/cmdline` from a normal boot and give the launcher the complete
line.
