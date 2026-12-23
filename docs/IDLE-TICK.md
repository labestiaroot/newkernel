# Keep the scheduler tick through short sleeps

An idle CPU stops its scheduler tick so that it can sleep longer. Linux
6.12.120 waits for one tick to land in the sleep before it does that.

The audio CPU wakes for every 64-frame period, 1.45 ms. The tick is 4 ms. When
a tick lands in its sleep, the kernel stops the tick, and the next period
starts it again. The CPU never sleeps long enough for that to pay off. Each
round trip looks up the next timer, leaves and joins the timer migration
hierarchy, updates the idle balancing state and programs the timer twice. It
also brings that code into an instruction cache the audio engine needs.

`nohz_idle_ticks` is the number of ticks one sleep must see before it stops
the tick:

| Value | Audio CPU | CPU that stays idle |
| :--- | :--- | :--- |
| `1` (default) | stops and restarts the tick when one lands in its sleep | stops after the first tick, as today |
| `2` | keeps the tick | takes one more tick per sleep, then stops |

**The default is the present behaviour, and `2` has not run on a unit.** The
setting is unrelated to `nohz=off`, which keeps the tick on every CPU all the
time.

## Measured in QEMU

One kernel image, the audio CPU, a synthetic five-stream 64-frame period:

| | `1` | `2` |
| :--- | ---: | ---: |
| Periods in which the tick was stopped and restarted | 12 to 29 % | none in 1,200 |
| Kernel instructions per period | 27,567 | 27,163 |
| Kernel code lines (32 bytes) per period | 1,296 | 1,309 |
| Kernel data lines per period | 651 | 675 |
| Median wake latency, normal speed, 14 runs | 20.6 us | 17.9 us |
| p99 wake latency, same runs | 24.6 us | 27.4 us |

The first four rows are means of three runs of 400 periods at half speed, where
a period sees twice its usual share of ticks. The setting works as intended, but
**it saves no cache lines**, and the p99 does not improve. Latencies are virtual
time, not SP-16 time.

`CONFIG_HZ_100` instead of `CONFIG_HZ_250` did more in the same test: 1,133 code
lines and 620 data lines, against 1,333 and 667 for the same kernel at 250. It
also makes ordinary timeouts coarser, 10 ms instead of 4 ms.

## Compare on one boot

The value can change while audio runs:

```sh
cat /sys/module/kernel/parameters/nohz_idle_ticks
echo 2 > /sys/module/kernel/parameters/nohz_idle_ticks
```

1. Keep the project, buffer size and streams the same. Alternate `1` and `2`
   several times in one session, and record time per block, late blocks and
   XRUNs for each.
2. Count the `twd` line of `/proc/interrupts` over a minute for each value,
   with audio running and with the application stopped. On idle CPUs the count
   should rise by no more than one tick per sleep.
3. Compare temperature or supply current at rest over at least ten minutes per
   value. Keep `1` if the unit runs warmer at rest.

To start with it, add `nohz_idle_ticks=2` to the kernel command line.

## Host test

```sh
python3 tests/idle-tick.py PATH/TO/linux-6.12.120/kernel/sched/idle.c
```

This compiles the patched idle loop and scripts the ticks, interrupts and
wakeups. It does not test real timers.
