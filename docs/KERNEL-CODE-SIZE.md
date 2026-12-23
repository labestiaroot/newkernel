# Kernel code per audio period

The audio engine uses far more than 32 KB of code and data in every 64-frame
block, so it replaces the contents of the Cortex-A9's L1 caches. The kernel
code of the next period then comes from L2 or DDR again. On the SP-16 one
dependent load takes about 38 ns from L2 and about 160 ns from DDR
([measurements](AUDIO_CPU_EVIDENCE.md)). A simple instruction takes about 1 ns.

Counted in QEMU with a synthetic five-stream period, on the audio CPU:

| Per period | ARM kernel |
|---|---|
| Instructions | about 27,000 |
| Distinct 32-byte lines of kernel code | about 1,300 (42 KB) |
| Distinct 32-byte lines of kernel data | about 670 (21 KB) |

The code lines belong to more than 400 functions, and the largest has 39. No
single path stands out, so smaller code everywhere helps more than one faster
function. The counts include the timer tick at half speed, which is twice its
usual share. They are exact. The time they cost on the SP-16 is not measured.

`CONFIG_THUMB2_KERNEL` compiles the kernel in Thumb-2, which mixes 16-bit and
32-bit instructions. ARM and Thumb programs still run. The kernel is still
entered in ARM state, so the loader does not change.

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
5. Check every device once: panel, strip, display, USB host and gadget,
   network, eMMC and MIDI.

Go back to ARM code by removing `CONFIG_THUMB2_KERNEL=y` from `sp16.config`.
