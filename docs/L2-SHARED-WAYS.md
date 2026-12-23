# Keeping other work out of the audio engine's cache

The four CPUs share one 1 MB L2 cache with 16 ways of 64 KB. By default all of
them fill all 16. The audio thread has its own CPU, but the task that draws the
screen can still evict its voices, tables and code from L2, and the next period
reads them from memory again. On the unit one such read costs 38 ns from L2 and
162 ns from memory ([measurements](evidence/audio-cpu-2026-12-18/README.md)).
A thousand evicted lines are then about 0.12 ms of a 1.45 ms period, if every
read waits.

`l2c.shared_ways=N` lets ordinary tasks fill only the first N ways. Real-time
tasks (FIFO, RR and deadline) fill all 16. The rule follows the task, so it also
holds when the screen task runs on a DSP helper's CPU. Every CPU still finds its
data in every way.

| Value | Ordinary tasks fill | Only real-time tasks fill |
|---|---|---|
| 0 (default) | 1 MB | nothing |
| 8 | 512 KB | 512 KB |
| 4 | 256 KB | 768 KB |

The value can be changed while audio runs:

```sh
echo 8 > /sys/module/l2c/parameters/shared_ways
```

To start with it, add `l2c.shared_ways=8` to the kernel command line.

## Why this should work here

* The unit's L2 cache type register reads `0x9E340340`. Bit 26 is set, so the
  controller has a pair of lockdown registers for each CPU. Arm's manual
  (DDI 0246, "Lockdown by master") gives register N to CPU N in its example with
  four Cortex-A9 CPUs. **That the i.MX6 is wired the same way is not yet
  checked.** The measurement below shows it.
* Kim et al. partition the same kind of cache with these registers, on a
  quad-core Cortex-A9 with a 1 MB, 16-way L2
  ([paper](https://www.cs.unc.edu/~anderson/papers/rtj17.pdf)). They change them
  on every kernel entry at a cost of 15 ns on average, and report large drops in
  worst-case times under load from the other CPUs.
* A CPU that switches only between audio and idle never writes the registers.

## Measure it on a unit

**Nothing here has run on a unit yet.** First measure whether the problem exists.
Stop the audio application, then run this program with the value at 0, 8 and 4:

```sh
arm-linux-gnueabihf-gcc -static -O2 -mcpu=cortex-a9 -o l2-share tests/l2-share.c
```

It reads 192 KB on CPU 1 every period, first alone and then while CPU 0 copies
pictures. `l2-share 192 10 2` lets CPU 2 copy instead. Try each CPU once: a
register that belongs to another CPU shows up as a limit that changes nothing.

* At 0, "copying" is much slower than "alone" if the CPUs evict each other.
* At 8 and 4, "copying" should move back towards "alone". If it does not change
  at all, the registers are not wired per CPU: leave the value at 0.

Then play the same project with the application for each value, and compare the
median, p99.9 and worst render time and the screen's frame rate. The screen task
has less cache, so it can get slower. Keep the largest value that fixes the
worst render times.

## Tests

`python3 tests/test_l2_ways.py` compiles the code from the patch and checks which
ways each CPU may fill as audio, screen and idle tasks alternate, when the value
changes at run time, and on controllers that cannot do this.

The kernel also booted in QEMU with a five-stream audio period. With the value at
0 the lockdown registers were written once each, at boot. At 4 every CPU wrote
only its own pair, 163 to 455 times in the run. QEMU does not model cache timing,
so it cannot show the gain.
