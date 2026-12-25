# Kernel code per audio period

The audio engine uses far more than 32 KB of code and data in every 64-frame
block, so it replaces the contents of the Cortex-A9's L1 caches. The kernel
code of the next period then comes from L2 or DDR again. On the SP-16 one
dependent load takes about 38 ns from L2 and about 160 ns from DDR
([measurements](AUDIO_CPU_EVIDENCE.md)). A simple instruction takes about 1 ns.

Counted in QEMU with a synthetic five-stream period at half speed, on the audio
CPU. Each value is the mean of two runs of 400 periods:

| Per period | Instructions | Kernel code lines | Kernel data lines | `zImage` |
|---|---|---|---|---|
| ARM | 27,700 | 1,333 | 667 | 6,440,528 |
| **Thumb-2** | 27,874 | **1,048 (-21 %)** | 658 | 6,047,768 |
| ARM, `-Os` | 30,921 | 1,461 (+10 %) | 777 | 5,726,960 |
| ARM, `SP16_KCONFIG=min` | 28,119 | 1,310 (-2 %) | 654 | 4,422,720 |
| Thumb-2, `SP16_KCONFIG=min` | 27,943 | 1,044 (-22 %) | 657 | 4,138,160 |

A line is 32 bytes, so the ARM kernel uses about 42 KB of code per period and
the Thumb-2 kernel about 33 KB. Images are without the CI initramfs.

* The ARM code lines belong to more than 400 functions, and the largest has 39.
  No single path stands out, so smaller code everywhere helps more than one
  faster function.
* Thumb-2 executes slightly more instructions: 35,260 against 34,599 over all
  CPUs in one period at normal speed, and 151 against 136 in a null system call.
* `-Os` makes the image smaller and the audio path larger. It replaces inlined
  code with calls. It is not proposed.
* The minimal configuration makes the image smaller and leaves the audio path
  as it was. It combines with Thumb-2.

These are counts of what a period needs, not of cache misses. Two runs of one
image differ by up to 5 % because timer ticks fall differently. **The time saved
on the SP-16 is not measured.**

`CONFIG_THUMB2_KERNEL` compiles the kernel in Thumb-2, which mixes 16-bit and
32-bit instructions. ARM and Thumb programs still run. The kernel is still
entered in ARM state, so the loader does not change.

**What gets worse.** An ARM kernel switches a static key without stopping the
CPUs (patch 0106). ARM guarantees that only for ARM code, so a Thumb-2 kernel
stops all four CPUs with interrupts off, once for each changed place. That
happens 28 times when the random number generator is ready, some seconds after
boot, and again when the first socket asks for receive timestamps.

**Not yet run on a unit.**

## Compare on a unit

1. Boot the image from RAM. Check that `/sys/devices/system/cpu/online` reads
   `0-3`. The boot ROM starts CPUs 1 to 3 from an address that the kernel
   writes, and patch 0097 keeps that entry in ARM state.
2. Pin [`sysbench`](evidence/audio-cpu-2026-12-18/scripts/sysbench.c) to CPU 1
   and run it on both images. Its loops keep everything in L1, so this shows
   whether the instructions themselves got slower. It does not show the gain.
3. Play the same project on both images, at least two boots each, in both
   orders. Compare time per block, late blocks, XRUNs and the time from the
   audio interrupt to the audio thread. This is where fewer cache lines should
   show.
4. With a `perf` built for 6.12, count `L1-icache-load-misses`,
   `instructions:k` and `cycles:k` on CPU 1 for the same project.
5. Play while the first network program starts, for example the clock sync, and
   look for a late block. This is where all four CPUs stop.
6. Check every device once: panel, strip, display, USB host and gadget,
   network, eMMC and MIDI.

Go back to ARM code by removing `CONFIG_THUMB2_KERNEL=y` from `sp16.config`.
