# Performance

The audio-thread comparison, with every build, image, method and raw file, is in [#25](https://github.com/labestiaroot/newkernel/pull/25) (`docs/AUDIO_CPU_EVIDENCE.md` on that branch). This file gives the conclusions and the kernel-side lessons, and links there for numbers. Labels are explained in the [README](./README.md).

**Units.** The application renders 64-frame blocks at 44.1 kHz, so one block is 1451.25 µs. "µs per block" is the audio thread's CPU time per block. Stock's boot-to-boot spread is about 25 µs, 6.12's about 7-10 µs: smaller differences between single boots are not established.

## 1. Kernel vs user code

| Fact | How we know | Date |
| :--- | :--- | :--- |
| **The 6.12 kernel does not run user code slower.** A static engine bench (the same project rendered back to back on one core, no ALSA, no UI) gives 371.8 µs per block on stock and 365.1 on 6.12, hard-float build on both. | measured (6-9 passes, one boot per arm) | 2026-12-18 |
| **Hard-float is about 20 % faster than softfp** for the same code on both kernels (stock: 371.8 vs 448.0). Stock's userspace is softfp (eglibc 2.13); a hard-float app on 6.12 brings its own glibc. | measured | 2026-12-18 |
| The real application's audio thread was slower on 6.12 at first (about 690 vs 770 µs per block). The difference was in system calls and the graphics path, not in the kernel's execution of user code. After the changes below it reached 680-682 µs on 6.12 with GPU drawing, at or below the old stock build (690-695), and about 20 µs above stock running the same new app code (about 660). | measured | 2026-12-18 |

## 2. System call cost and dynticks

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Null syscall: **263 ns on stock**, **1837 ns** on the `nohz_full` core and 753 ns on the other cores of 6.12 with `NO_HZ_FULL`, **467-470 ns** on 6.12 with `NO_HZ_IDLE`. `clock_gettime(MONOTONIC)`: 627 / 2350 / 1253 / 980 ns. Full table in #25 section 4.6. | measured (minimum per call over batches, two boots per image within 2 %) | 2026-12-18 |
| `NO_HZ_FULL` compiles context tracking into **every syscall on every core**, not just the `nohz_full` one. That is why the other cores also pay. [#31](https://github.com/labestiaroot/newkernel/pull/31) drops it (`NO_HZ_IDLE`). | 6.12 src + measured | 2026-12-18 |
| On 6.12 the i.MX6 GPT clocksource offers no vDSO clock, so every `clock_gettime` is a real syscall (on stock 3.0 too). | 6.12 src + measured | 2026-12-18 |
| **Per-block syscalls matter.** The application made about 22 clock reads and 10 ALSA ioctls per block on stock (about 17.6 clock reads on 6.12). Cutting them to 9 clock reads and 6 ioctls (one clock read per block, one raw ioctl per PCM transfer) was one of the biggest wins on both kernels. | measured | 2026-12-18 |
| **`HZ_1000` was worse** than `HZ_100`: 784.6 vs 763.7 µs per block, whole chip 36.4 vs 34.7 % busy. `main` moved from 1000 to 250 (driver review F59), which goes the same way; 250 against 100 is not measured yet. | measured (single run per image) | 2026-12-18 |

## 3. Kernel hardening

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Turning off `RSEQ`, `STACKPROTECTOR`, `VMAP_STACK`, stack zeroing, `HARDEN_BRANCH_PREDICTOR`, `HARDEN_BRANCH_HISTORY` and `ARM_PAN`: 764 → 742 µs per block raw (about 15 µs net of the profiler's own cost), whole chip 34.7 → 32.8 %. | measured (single run per image) | 2026-12-18 |
| Most of the `ARM_PAN` part of that gain was the profiler's own clock reads getting cheaper, not the audio code (a run without the `ARM_PAN` change gave the same net figure). | measured | 2026-12-18 |
| This removes exploit hardening that stock 3.0 never had. It is a maintainer decision, kept apart in [#32](https://github.com/labestiaroot/newkernel/pull/32). `main` already has the two `HARDEN_BRANCH_*` options off (#24). | - | 2026-12-18 |

## 4. Caches, DDR, counters

| Fact | How we know | Date |
| :--- | :--- | :--- |
| PL310 L2: stock leaves `AUX_CTRL = 0x36070000`; 6.12's DTS gives `0x76470001` (shared override, early BRESP off, full-line-zero off, prefetch offset and double linefill set). An image with stock's L2 settings gave **no gain** and slower streaming in the memory loops. **Keep the mainline L2 settings.** (The one engine-bench arm with stock L2 alone ran without samples and is invalid; see [`mistakes.md`](./mistakes.md).) | stock regs + measured | 2026-12-18 |
| MMDC DDR power saving: stock leaves `MAPSR.PSD = 1` (`MAPSR` = 0x1067), 6.12's driver clears it (0x1046). Toggling it made **no measurable audio difference**; [#33](https://github.com/labestiaroot/newkernel/pull/33) keeps it as stock only to match. | stock regs + measured | 2026-12-18 |
| The i.MX6Q wires all four cores' PMU interrupts into **one** SPI (94). With one interrupt and no `interrupt-affinity`, the PMU belongs to CPU 0 only and `perf stat` on threads on cores 1-3 reads `<not counted>`. Without the interrupt, counting works on every core (sampling on hardware events does not). #33. | 6.12 src + measured | 2026-12-18 |
| The stock unit's own `perf` (a 3.0-era build) runs on 6.12 for `cpu-clock` sampling but **cannot open the hardware counters**. Use a 6.12-built `perf`. | measured | 2026-12-18 |

## 5. IRQ and thread placement

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock: the SDMA interrupt is serviced on **CPU 1** (all its counts are on CPU 1), the NAND DMA on CPU 0; the PMIC interrupt is a FIFO 50 thread; the panel and strip kthreads are FIFO 98 on CPU 0; cpufreq governor "performance" at 996 MHz on all cores. | stock regs (`/proc/interrupts`, `/proc/*/stat`) | 2026-12-18 |
| 6.12 by default leaves every interrupt with affinity 0-3, which the GIC delivers to CPU 0. | measured | 2026-12-18 |
| On 6.12, moving the SDMA interrupt to CPU 1 (the application's audio core; the PRD's layout keeps SDMA on core 1 with DSP on core 3) made the application's audio thread **worse**. Measure with the real thread layout before pinning. Moving kworkers to CPU 0 made no measurable difference. | measured (single runs) | 2026-12-18 |
| The panel reader belongs on CPU 0 at FIFO 90 (stock's CPU, the one core with no audio threads in our layout); see [`panel-and-touch-strip.md`](./panel-and-touch-strip.md). | measured | 2026-12-18 |

## 6. Application-side lessons that affect kernel measurements

| Fact | How we know | Date |
| :--- | :--- | :--- |
| **Multi-core lazy wake.** The application's helper threads were woken on every block even when only 1.5-3.5 % of blocks had work for them. One core was then faster than three on both kernels (stock 679 → 661, 6.12 764 → 735 µs per block). Waking helpers only when a block needs them took stock 692 → 660 and 6.12 747 → 710. | measured | 2026-12-18 |
| The application's audio thread costs about 360 µs per block (about 25 % of a core) **even with the transport stopped**. That idle load heats the chip on both kernels; it is an application fix, not a kernel one. | measured | 2026-12-18 |
| The GPU drawing path cost about 30-36 µs per audio block more than CPU drawing on 6.12 before the Mesa and app fixes, about 6 µs after; it scales with the frame rate. See [`display-and-gpu.md`](./display-and-gpu.md). | measured | 2026-12-18 |
| A network-audio sender thread in the application was 29 % of core 3 on 6.12 at one point. Know what the app is doing before blaming the kernel. | measured | 2026-12-18 |
