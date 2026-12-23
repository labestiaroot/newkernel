---
id: newkernel-audio-cpu-evidence
title: "Audio-thread CPU on the SP-16: stock 3.0.101 vs Linux 6.12 - builds, project, method, raw data"
type: evidence-report
version: "1.1.0"
status: active
date: "2026-12-18"
repository: "labestiaroot/newkernel"
author: Tristantinus
measured_kernels:
  - "stock 3.0.101-2790-gc248ed7"
  - "6.12.120-sp16 (zImage-gpu6, -gpu9, -gpu9h, -tune1, -tune2, -aperf-ctl, -aperf-l2, -aperf-nohz, -gpuopt1, -gpuopt2)"
---

# Audio-thread CPU on the SP-16: stock 3.0.101 vs Linux 6.12

We've said that EMBER16's audio thread costs more CPU on 6.12 than on stock. This document gives the pins behind that claim:
- the exact app builds;
- the kernel images;
- the test project;
- how "µs per block" and "busy blocks" were measured and counted.

It also gives every number with its raw output, and marks which results are single runs, which were repeated, and which have known flaws. The raw files are in [`docs/evidence/audio-cpu-2026-12-18/`](./evidence/audio-cpu-2026-12-18/README.md).

All measurements come from one SP-16 (i.MX6Q rev 1.5, 4 × Cortex-A9 at 996 MHz) on 2026-12-18. Times are UTC.

## 1. Results in short

| Question | Answer | Strength |
| :--- | :--- | :--- |
| Is the audio thread slower on 6.12 in the real app? | Yes. Measured three ways:<br>- 45.5 % of a core on stock vs 52.8 % on 6.12 (`/proc` utime+stime, 20 s);<br>- 679-706 vs 762-776 µs per block (per-stage profiler, GPU drawing, 5 stock app starts and 4 6.12 boots). | **Repeated.** The gap is 57-96 µs raw (47-89 net of the profiler's own cost) over all pairings, or 57-85 raw (47-77 net) when only the same profiler source is compared (builds #2 vs #3). Either way it is larger than the stock start-to-start spread (about 25 µs, section 5). |
| Is the 6.12 kernel slower at running the same user code? | No. The static Engine bench is 371.8 µs per block on stock and 365.1 on 6.12 (`ctl` image), hard-float build on both. | **One boot per arm**, 6-9 passes of 2800 blocks each. The pass averages stay within ±1.5 µs. |
| Where does the gap come from? | System calls cost more on 6.12: a null syscall takes 263 ns on stock, 753-1837 ns on 6.12 with `NO_HZ_FULL` and 470 ns without it. On 6.12, the Mesa GPU drawing path also costs about 34 µs per block more than CPU drawing. | Syscall costs are min-of-batches, repeatable within 2 % across boots. The 6.12 GPU/CPU split is 2 windows on one boot per arm. On stock the same split measured about 20 µs, but at 38 vs 9 fps, inside stock's spread: **not established**. |
| Does the 6.12 config tune (`tune2`) help? | 739 → 725 µs per block net of the profiler marks (764 → 742 raw), and 34.7 → 32.8 % whole-chip busy. `tune1` (without the `ARM_PAN` change) is also 725 net, so `ARM_PAN` off only made the profiler's clock marks cheaper. | **Single run per image.** Indicative only. |

## 2. Pins: app builds

Two binaries ran the real-app A/B, and three pairs of profiling builds ran the per-stage profile. None of these app commits is on a public remote. They live in our private `Tristantinus/sp16-app` repository (392ae36 is on its `ui-polish` branch) or in local branches. The sha256 values below pin the exact files, and we can share the commits or the binaries on request.

### 2.1 Toolchains and flags

| Build | Image / compiler | Flags (the JUCE and app C++ code; C files the same with `-std=gnu11`) | Compiler defaults |
| :--- | :--- | :--- | :--- |
| **stock (softfp)** | docker `sp16-app-tc:native`, `arm-linux-gnueabi-gcc (GCC) 12.4.0`, eglibc 2.13 sysroot | `-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -O2 -fPIC -ffunction-sections -fdata-sections -DNDEBUG=1` | `--with-mode=arm`, no default SSP, no `_FORTIFY_SOURCE` |
| **6.12 (hard-float)** | docker `sp16-app-hf:local`, `arm-linux-gnueabihf-gcc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`, glibc 2.39 (shipped with the app) | Same, with `-mfloat-abi=hard`, plus `-DSP16_GPU_GBM=1 -DSP16_PLAT=mainline` | `--with-mode=thumb` (Thumb-2), `__SSP_STRONG__`, `_FORTIFY_SOURCE=3` |

Build commands, from the app tree:

```sh
./juce/build_app.sh                                    # stock softfp -> build/sp16-juce-app
SP16_PLAT=mainline SP16_ABI=hf ./juce/build_app.sh     # 6.12 hard-float -> build/sp16-juce-app-612hf
EXTRA_DEFS=-DSP16_APROF=1 ./juce/build_app.sh          # profiling build (either platform; add the two variables for 6.12)
```

`SP16_APROF` adds the per-stage profiler (section 3.3) and self-play (`SP16_AUTOPLAY=<s>` presses PLAY that many seconds after start). Default builds contain neither.

### 2.2 Binaries

| Label | Where used | Source | Version stamp | sha256 | md5 (as printed on the unit) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **stock app** | A/B A1, A2, A5 | 392ae36 (sp16-app, 2026-12-17) | `1.1.1+392ae36` | `452a5ead33f0850ba569d0f3120b6091c342e79f705a495aaf5f5af0adb62ca2` | `cb902983…` (read at 18:29Z, 2.5 h after A5; no reinstall in between is logged) |
| **6.12 app** | A/B A3, A4 | 1048780 (branch `ember16-612-gpu`), package `sp16app612gpu-1.1.1+1048780.tar` (sha256 `5ec59e3e…f41b9`) | `1.1.1+1048780` | `a3cd36698a198cd7498c42d45bba1224bd7b8dd2ab9c630ab6d2a334e44ed717` | - |
| 6.12 app (gpu9 run) | A6 | a265ad9 | `1.1.1+a265ad9` | `00c417ef6f6ec2cf441e6e664572d1ed90cfa572c8f1da2b6c370bf672395551` | `f26f24a7…` |
| aprof #1 stock | R1 | a265ad9 + uncommitted profiler (later committed as 91d3619, 2ead4a0, e639527) | `1.1.1+a265ad9` | `54d491a56af6f9723707e3d68997e2fbb4fda9b46da678be5c8c71745f0dd185` | `3bb9473d…` |
| aprof #1 6.12 | R2 | same tree, hard-float | - | `5cf48f6f2fdfc639f21ef5b00d85029c6bd601aefbf6eb1515ef53f102f9258f` | `adb3f561…` |
| **aprof #2 stock** | R3, R9-R12, R15 | a265ad9 + uncommitted profiler v2 (built 20:07Z; committed as e639527 at 20:46Z, not re-verified byte for byte) | `1.1.1+a265ad9` | `59cd76357fe0ce8ad40f0504e787bad0fa5cd3db548e3798f111de9316fdceb8` | `4b9d1cd4…` |
| aprof #2 6.12 | R4 | same tree, hard-float | - | `0b404cb773d07393dddab8cdf1a637600f4482c94aea7a87d697e2247029cd0c` | `db2f52e3…` |
| **aprof #3 6.12** | R5-R8, R13, R14, R16-R19 | 1e58021 (built 22:16Z; no `src/audio.c` change from e639527). Adds GPU fixes f2261e8, d6c5d28 and 1e58021. | `1.1.1+1e58021` | `cc1a1be64fff99b6c41b4c29a1069c1234a760d045b897eed331711936c7cc06` | `60df90ec…` |
| mcbench-hf | Engine bench | `tools/multicore_test.cpp` "bench" mode, built with `scripts/mcbench_build.sh.txt` from the `ember16-612-gpu` tree at about a265ad9 (tree state not recorded); 6.12 hf flags; static | - | `9f1d45401063cfeec1d3527386680932d25e162cfe7dad29e6d468f46a118fcf` | `33efdf8b…` (matches the unit's copy) |
| mcbench-sf | Engine bench | same, stock softfp flags; static | - | `bd8246bf1a7ed028e33d34a76db66e55a0a7da2d0771ae8f845bb4ed22bd92f2` | `978b6cb5…` (matches the unit's copy) |
| sysbench-hf | Syscall costs | [`scripts/sysbench.c`](./evidence/audio-cpu-2026-12-18/scripts/sysbench.c) (the same source; only the build-path comment differs), static | - | `789d3aacbaff7b9630a907c456aef8cbaf52c0674eb8b6d6b4922d9bbae0cb93` | `1de813fc…` |

Notes:
- Mesa on 6.12 is the packaged `sp16-gfx-26.2.8.tar` (sha256 `6f00ef6743ed6362595c039c917f5e1fe774fab454066bae827ec5be0bad3866`): Mesa 26.2.8 etnaviv + kmsro, `-O2`, release. Exception: R5-R8 ran with a rebuild of that same Mesa carrying buffer-object counters (libgallium md5 `ecdff21d…`).
- **The real-app A/B compares two different app commits, not one source built twice.** Stock ran 392ae36 (softfp). 6.12 ran 1048780 (hf), which adds the 6.12 platform backend (`src/plat/`), the 6.12 panel and the GPU (GBM) back end. In `src/audio.c` the two differ in three ways:
  - device names (`PLAT_PCM_*`);
  - the 6.12 capture format order (S24 first);
  - the 6.12-only quit fix (`QUITFIX`: the callback context is read once per block).

  The block-accounting code (section 3.2) is identical.
- The profiling builds (#2 stock vs #2 or #3 6.12) are the same source built for both platforms. This is the cleaner comparison.

## 3. Method

### 3.1 Thread CPU from `/proc` (the 45.5 % vs 52.8 % numbers)

On the unit, while the project plays:
1. Snapshot `utime` and `stime` (fields 14 and 15 of `/proc/<pid>/task/<tid>/stat`) for every thread of the app.
2. `sleep 20`.
3. Snapshot again.
4. Per thread: `% of one core = (Δutime + Δstime) / 20`. The fields are in clock ticks with `CLK_TCK` = `USER_HZ` = 100 on both kernels, so ticks per second equals percent of one core.
5. µs per block = % × 1451.25 µs. For example, 45.5 % → 660 µs and 52.8 % → 766 µs.

The script is [`scripts/meas.sh.txt`](./evidence/audio-cpu-2026-12-18/scripts/meas.sh.txt). Stock's BusyBox has no `pidof` or `paste`, so the pid comes from `ps | grep sp16-ui`, and `awk` pairs the two snapshots by line order.

**Granularity caveat:** utime/stime come from tick accounting on stock and on the `gpu9`-family images. On `gpu6` / `aperf-ctl` the accounting mode is `VIRT_CPU_ACCOUNTING_GEN`, and we did not check how it treats a CPU outside `nohz_full`.
- **Stock 3.0.101:** `CONFIG_HZ=1000`, `PREEMPT`, no `NO_HZ`, tick accounting. This is from Pioneer's GPL release config, `linux-3.0.101/.config` in the SP-16 1.30 GPL package, not read from the unit.
- **6.12:** `CONFIG_HZ=100`.
  - `zImage-gpu6` and `aperf-ctl` have `NO_HZ_FULL` and `VIRT_CPU_ACCOUNTING_GEN` (`nohz_full=3`; the audio thread is on CPU 1).
  - `gpu9`, `gpu9h` and `tune*` use `TICK_CPU_ACCOUNTING`.
  - Observed: `gpu6` and `gpu9` read the same 52.8 % for the audio thread (4.1), so the accounting mode did not visibly change this number.

A 20 s window therefore holds 2000 ticks on 6.12 and 20000 on stock. For a thread busy about 50 % with a 1.45 ms period not locked to the tick, the sampling error is about ±1 percentage point on 6.12 and about ±0.4 on stock. Treat differences under about 2 points between single 20 s windows as unresolved. Sections 3.3 and 3.4 do not have this limit.

### 3.2 "Busy blocks" (`render > 50 %`), "worst", xruns: the exact rule

The app logs one statistics line per window: `audio: period 64 x 2, playing blocks N: render > 50 % A, > 100 % B, > 200 % C, worst W us; ...`.

The code is in `src/audio.c`, and these lines are identical at 392ae36, 1048780 and e639527. Below is an excerpt: the statements are verbatim, the trailing comments are ours, and the line numbers are at 392ae36.

```c
/* audio loop, once per 64-frame block (np = 64) */
t_r = mono();                                       /* 844: CLOCK_MONOTONIC, after render + conversion   */
r = snd_pcm_writei(g_pcm, buf, (unsigned long)np);  /* 845: main write: may block until a period frees   */
...
rec->render_us = us16(t_r - t_a);                   /* 853 */
...
if (render && rec->playing) {                       /* 868: only blocks rendered while the transport runs */
    const double per = np * 1e6 / RATE;             /* 64 / 44100 Hz = 1451.25 us                         */
    g_hist_n++;                                     /* "playing blocks N"                                 */
    if (rec->render_us > per * 0.5) { g_hist[0]++; ... }   /* "render > 50 %"  (> 725.6 us)               */
    if (rec->render_us > per)       g_hist[1]++;           /* "> 100 %"        (> 1451.25 us)             */
    if (rec->render_us > per * 2)   g_hist[2]++;           /* "> 200 %"                                   */
}
if (rec->render_us > g_peak_us) g_peak_us = rec->render_us;  /* 876: "worst": ALL blocks, playing or not    */
... /* PHONES write (aux_write), analog-filter loop write (loop_write), peaks */
t_a = mono();                                       /* 909: start of the next block                       */
```

So:
- **`render_us` is wall-clock time** from the end of the previous block (`t_a`, after the PHONES and loop writes) to just before the main `snd_pcm_writei`. Preemption and interrupts on that core count toward it.
- **Included:** the analog-filter loop read at the top of the block, `Engine::render` (sequencer, voices, insert FX, mix, multi-core hand-out), the aux/outs callbacks, the OVER peak, and the int32 → 2×16-bit DAC conversion.
- **Excluded:** the main write and any wait inside it, the `getrusage` bookkeeping, and the PHONES and loop writes.
- **Counted** only when a renderer is installed and the transport is playing (`rec->playing` is `audio_set_playing()`, set by the sequencer).
- **"worst"** is the maximum `render_us` over all blocks in the window, idle ones included, and it resets at each line.
- **The window** is from one stats line to the next. The UI thread writes it every 2000 UI-timer ticks (nominal 10 s). By block count it was 7500-7630 blocks, or 10.9-11.1 s. All counts below are given as "A of N" from the same line.
- **A capture and its stats line are not aligned:** the stats line printed next to a 20 s `/proc` capture is the most recent complete window, which overlaps the capture only partly.
- **xruns:**
  - **6.12 captures:** "xruns in 20 s" = new `audio: XRUN` lines in the app log during the 20 s. Each `snd_pcm_writei` error is one XRUN (`g_xruns++`; the watch thread logs it).
  - **Stock A5 capture:** no window count. The `alive:` line gives `xruns 0` since app start (206672 blocks).
- **Not the same rule as the Engine bench.** `tools/multicore_test.cpp` counts "slow" blocks on `Engine::render` alone (`us > 0.5 * 64e6 / 44100`). That number is not used in this document.

### 3.3 Per-stage profiler (`SP16_APROF`): µs of CPU per block

Profiling builds only (`EXTRA_DEFS=-DSP16_APROF=1`), switched on with `SP16_APROF=1`. The audio thread marks 14 points in each block with `clock_gettime(CLOCK_THREAD_CPUTIME_ID)`. CPU time is exact here: it comes from the scheduler's runtime and is not tick-sampled, and blocked time is excluded. The intervals between the marks are the stages `loopread`, `prep`, `seq`, `mix`, `post`, `rtail`, `aux`, `outs`, `conv`, `mainwrite`, `book`, `phones`, `loopwrite` and `peaks`.

The profiler sums each stage separately over playing and idle blocks, and the audio watch thread prints an `aprof PLAYING blocks N, cpu us per block: ... | total T (P % of a 1451 us period; 14 marks of M us inside)` line every 10 s. The first window after PLAY is partial (fewer blocks) and is skipped in the tables.

**Self-cost:** each mark is one clock syscall, and the profiler measures that cost at start-up (`M`). Its 14 marks add about 14 × M to `T`:
- stock: 1.03-1.12 µs per mark, about 15 µs per block;
- 6.12: 1.62-1.74 µs per mark, about 23-24 µs;
- `tune2`: 1.24 µs per mark, about 17 µs.

The tables give both the raw total and "net" = T − 14 × M. The profiler also counts syscalls per block (clock reads, `getrusage`, ALSA `writei`, `avail` and `readi`). On stock about 22 clock reads per block, on 6.12 about 17 after 91d3619.

Self-play: `SP16_AUTOPLAY=30` (or 40) presses PLAY 30 s after start, so nobody touches the unit during these runs. In the real-app A/B (section 3.1) the user pressed PLAY by hand.

### 3.4 Static Engine bench (kernel vs user code)

- **What it runs:** `mcbench-{hf,sf} bench "<project>" 3000` loads the project the way the app does (same `prj::load` and sample decoding) and calls `Engine::render(64)` back-to-back on one core.
- **What it measures:** `std::chrono::steady_clock` wall time per block, without ALSA, UI, GPU or other threads. The first 200 blocks are dropped, so 2800 count.
- **Runs:** each invocation runs 3 passes (`{1, 1, 1}` cores), with `taskset 8` (core 3) or `taskset 2` (core 1).
- **App state:** the app was stopped. On 6.12 the eMMC is bind-mounted at `/mnt/emmc` so the project's sample paths resolve (see flaw F1).

`sysbench` gives, for each call, the minimum over n/100 batches of 100 (preemption only adds time). It covers `clock_gettime(MONOTONIC)`, `clock_gettime(THREAD_CPUTIME)`, `getrusage(RUSAGE_THREAD)` and a null syscall, plus ALU, cache and DDR loops as a clock and memory check.

### 3.5 Whole-chip busy and core placement

[`scripts/s_all.sh.txt`](./evidence/audio-cpu-2026-12-18/scripts/s_all.sh.txt) reads `/proc/stat` twice, 20 s apart. Busy % = Δ(user+nice+system+irq+softirq) / Δ(user+nice+system+idle+iowait+irq+softirq), per CPU and for the `cpu` total.

**Thread placement:** this is the app's default role map (`src/threads.h`, the same at both A/B commits). The 6.12 run R2 read it back from `/proc/<pid>/task/*/stat` (processor, rt_priority, policy):

| Thread | Placement |
| :--- | :--- |
| `sp16-audio` | `SCHED_FIFO` 80 on CPU 1 |
| `sp16-ahelp1` / `sp16-ahelp2` (multi-core helpers) | FIFO 79 on CPUs 2 / 3 |
| `sp16-capture` | FIFO 80 on CPU 2 |
| `sp16-panel_rx` | FIFO 90 on CPU 0 (6.12 only) |
| VBAN network audio | FIFO 60 on CPUs 2-3 |
| UI and GPU threads | `SCHED_OTHER` on CPU 0 |

`audioCores` was 3 unless a table says 1. `gpuGraphics` was AUTO: galcore GPU drawing on stock, Mesa etnaviv on 6.12, unless a table says otherwise.

## 4. Results

The run IDs (A1-A6, R1-R19) refer to the headers in the raw files.

### 4.1 Real app, `/proc` thread CPU, 20 s (`playing-ab-thread-cpu.txt`)

| | Stock (A5) | 6.12 `gpu6` (A4) | 6.12 `gpu9` (A6) |
| :--- | :---: | :---: | :---: |
| Kernel | 3.0.101 | `zImage-gpu6`, `NO_HZ_FULL`, `nohz_full=3` | `zImage-gpu9`, no `NO_HZ_FULL` |
| App | 392ae36 softfp | 1048780 hf | a265ad9 hf |
| PLAY | not recorded (transport running when measured) | by hand | by hand |
| `sp16-audio` (user / sys) | **45.5 %** (40.0 / 5.4) ≈ 660 µs per block | **52.8 %** (44.6 / 8.1) ≈ 766 µs | **52.8 %** (45.0 / 7.8) ≈ 766 µs |
| `sp16-ui` | 27.1 % | 27.6 % | 27.6 % |
| Busy blocks (`render > 50 %`), nearest window | 525 of 7576 (6.9 %) | 1254 of 7531 (16.7 %) | 1400 of 7591 (18.4 %); next window 1261 of 7546 |
| `> 100 %` | 0 | 0 | 0 |
| Worst block | 1104 µs | 1447 µs | 1272 / 1333 µs |
| xruns | 0 since start | 0 in 20 s | 0 in 20 s |
| Idle (stopped), `sp16-audio` | 22.1 % (17.8 / 4.3) (A2) | 26.4 % (20.1 / 6.3) (A3) | - |

Each column is **one 20 s capture**. The 6.12 52.8 % appears on two different kernels (gpu6, gpu9) and two app builds. The stock value has one capture here, but the profiler (4.2) repeats the stock/6.12 gap on several boots.

### 4.2 Profiler: stock vs 6.12, same source, 3 cores, GPU drawing (`aprof-runs.txt`)

| Run | System | Build | Full 10 s windows: total µs per block | Mark M | Net (T − 14M) |
| :--- | :--- | :--- | :--- | :---: | :---: |
| R1 | stock | aprof #1 | 686.5, 685.2, 684.8, 686.7 | 1.074 | ≈ 671 |
| R3 | stock | aprof #2 | 689.8, 690.4, 691.3 | 1.066 | ≈ 675 |
| R9 | stock | aprof #2 | 692.1, 694.5 | 1.092 | ≈ 678 |
| R10 | stock (GPU repeat, see F4) | aprof #2 | 703.9, 705.5 | 1.032 | ≈ 690 |
| R12 | stock | aprof #2 | 679.3 | 1.117 | ≈ 664 |
| R2 | 6.12 `gpu9` | aprof #1 | 769.8, 772.0, 775.5, 774.5 | 1.640 | ≈ 750 |
| R5 | 6.12 `gpu9` | aprof #3, instrumented Mesa | 762.2, 762.1 | 1.702 | ≈ 738 |
| R13 | 6.12 `gpu9` | aprof #3 | 764.2 | 1.708 | ≈ 740 |
| R16 | 6.12 `gpu9` | aprof #3 | 763.7 | 1.736 | ≈ 739 |

- **Stock:** 679-706 µs raw over 5 app starts on stock, net 664-691.
- **6.12 `gpu9`:** 762-776 µs raw over 4 kernel boots, net 738-753.
- **Gap, any stock run vs any 6.12 run:** 57-96 µs raw, 47-89 net per block, about 3-7 % of a core. With only builds #2 (stock) vs #3 (6.12), the same profiler source: 57-85 raw, 47-77 net.
- **Stages:** the `mix` stage (voices + FX) grows from about 420 to 435-442 µs. The syscall-heavy stages `mainwrite`, `phones`, `loopwrite` and `loopread` grow from about 90 to 125-130 µs in total.

The "690 vs 771" figure quoted earlier is R3 vs R2, which are profiler builds #2 and #1. The two builds differ in the per-block record (91d3619 was in progress), so read that pair as indicative. R3 vs R13/R16 (the same profiler source, #2 vs #3) gives the same gap.

### 4.3 GPU vs CPU drawing (`aprof-runs.txt`)

| System | GPU drawing | CPU drawing | Δ |
| :--- | :--- | :--- | :---: |
| stock, aprof #2 | R3 690, R9 692-695 (galcore, about 38 fps) | R11 671-672 (`gpuGraphics="OFF"`, about 9 fps) | about 20 µs |
| 6.12 `gpu9`, aprof #3 | R5 762 (Mesa, about 38 fps) | R8 728-729 (`SP16_GPU=0`, KMS page flip, about 38 fps) | about 34 µs |
| 6.12 `gpu9`, aprof #1 / #2 | R2 770-776 (#1) | R4 726-729 (#2) | (different builds) |

Two windows per arm, one boot each. The 6.12 penalty scales with frame rate and comes from the GPU path, not from the audio code. Mesa debug options (`no_supertile`, `no_ts`; R6 and R7: 757-761 µs) did not change it.

### 4.4 1 core vs 3 cores, and whole chip (`aprof-runs.txt` R12-R15)

| | Stock 3 cores (R12) | Stock 1 core (R15) | 6.12 3 cores (R13) | 6.12 1 core (R14) |
| :--- | :---: | :---: | :---: | :---: |
| Audio thread, µs per block (raw) | 679.3 | 660.7 | 764.2 | 735.1 |
| Whole chip busy, 20 s | 28.2 % | 27.9 % | 34.0 % | 33.0 % |
| CPU 1 (audio) busy | 46.1 % | 45.1 % | 53.4 % | 51.6 % |
| Busy blocks | 687 of 7586 | 566 of 7591 | 1316 of 7631 | 919 of 7624 |
| Worst block | 1159 µs | 1215 µs | 1397 µs | 1322 µs |

One run each. The multi-core pool handed out 1.6-3.5 % of blocks for this project.

### 4.5 6.12 kernel variants, aprof #3, 3 cores, GPU (`aprof-runs.txt` R16-R19)

| Image | Change vs `gpu9` | µs per block raw (mark M) | Net | Chip busy | Busy blocks | Worst |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| `gpu9` (R16; R13 = 764.2 on another boot) | - | 763.7 (1.736) | ≈ 739 | 34.7 % | 1395 of 7622 | 1353 µs |
| `tune1` | `RSEQ`, `STACKPROTECTOR`, `VMAP_STACK`, `INIT_STACK_ALL_ZERO` off (→ `INIT_STACK_NONE`); `HARDEN_BRANCH_PREDICTOR` and `HARDEN_BRANCH_HISTORY` off | 747.8 (1.619) | ≈ 725 | 32.9 % | 1197 of 7508 | 1557 µs |
| `tune2` | `tune1` + `ARM_PAN` off | **741.9** (1.242) | ≈ 725 | **32.8 %** | 1097 of 7462 | 1448 µs |
| `gpu9h` | `HZ_1000` | 784.6 (1.648) | ≈ 762 | 36.4 % | 1524 of 7627 | 1451 µs |

**Single run per image.** The `gpu9` repeat (R13 vs R16) agrees within 0.5 µs, but stock's boot-to-boot spread is larger (section 5). Read the about 15-20 µs tune gain as indicative.

### 4.6 Static Engine bench and syscall costs (`engine-bench-*.txt`)

µs per 64-frame block. Each value is the mean of the per-pass averages, with the range of those averages in brackets.

| Kernel | `mcbench-hf` core 3 | `mcbench-sf` core 3 | `mcbench-hf` core 1 |
| :--- | :---: | :---: | :---: |
| stock 3.0.101, app stopped | **371.8** (370.4-373.3), n=6 | **448.0** (445.6-450.1), n=6 | - |
| 6.12 `aperf-ctl` (`NO_HZ_FULL`, `nohz_full=3`) | **365.1** (363.8-366.0), n=9 | **437.7** (436.1-439.8), n=6 | 361.3, n=3 |
| 6.12 `aperf-nohz` (stock-like L2 DTS + no `NO_HZ_FULL`) | **358.6** (357.4-359.6), n=9 | **431.7** (430.5-433.8), n=6 | 358.7, n=3 |
| 6.12 `aperf-l2` | not valid (F1) | not valid | not valid |

So user code runs as fast or faster on 6.12. Hard-float is about 18-20 % faster than softfp on both kernels.

Syscall costs (`sysbench`, minimum per call, ns):

| | `clock_gettime(MONOTONIC)` | `clock_gettime(THREAD_CPUTIME)` | `getrusage(THREAD)` | null syscall (`getppid`) |
| :--- | :---: | :---: | :---: | :---: |
| stock, core 3 | 627 | 933 | 680 | **263** |
| 6.12 `ctl`, core 1 | 1253 | 1950 | 1563 | 753 |
| 6.12 `ctl`, core 3 (`nohz_full`) | 2350 | 3050 | 4297 | **1837** |
| 6.12 `nohz`, core 1 | 980 | 1660 | 1250 | 470 |
| 6.12 `nohz`, core 3 | 980 | 1663 | 1227 | **467** |

Stock was measured on core 3 only. On 6.12 the i.MX6 GPT clocksource gives no vDSO clock, so every clock read is a real syscall. On stock 3.0 it is a syscall too. With `NO_HZ_FULL`, context tracking is compiled into every syscall on every core, which is why `gpu9` (01f77a5) dropped it.

### 4.7 Where the audio thread's time goes (`perf-audio-thread-*.txt`)

20 s `cpu-clock` sampling of the audio thread at 4000 Hz, with the unit's own `perf` (3.0.101 build), on profiler build #1:
- **stock:** 137814 samples. Kernel 15.7 %, app 75.0 %, libm, libc and others 9.3 %.
- **6.12:** 46753 samples. Kernel 19.8 %, app 72.0 %, libc, libm and libasound 8.2 %.

The kernel symbols that grow on 6.12 are `_raw_spin_unlock_irq(restore)`, `ktime_get_ts64`, `arm_copy_{from,to}_user`, `finish_task_switch`, the `snd_pcm_ioctl` path and `__rseq_handle_notify_resume`. Hardware counters are not available: this `perf` cannot open the PMU counters on 6.12 (`<not counted>`), so there is no cycles or cache-miss split (F5).

## 5. Repeats, spread and known flaws

**Repeated:**
- the stock vs 6.12 profiler gap (5 stock app starts, 4 6.12 boots, 4.2);
- syscall costs (two 6.12 boots per image agree within 2 %).

**One boot with several passes:** the Engine bench (6-9 passes per arm).

**Single run:**
- each real-app `/proc` column (4.1);
- each kernel variant (4.5);
- each 1-core/3-core cell (4.4);
- the GPU/CPU drawing split (2 windows, 1 boot per arm). The stock split (about 20 µs) is inside stock's spread.

**Boot-to-boot spread:**
- **Stock, the same build #2 with GPU drawing:** 679.3 (R12), 690 (R3), 692-695 (R9) and 704-706 (R10). That is about 25 µs between boots.
- **6.12 `gpu9`, build #3:** 762.2 (R5), 764.2 (R13) and 763.7 (R16).
- **Within one boot:** consecutive 10 s windows agree within 1-3 µs.

Differences under about 25 µs between single boots are not established.

**Known flaws:**

| | Flaw | Effect | Handling |
| :--- | :--- | :--- | :--- |
| F1 | The first 6.12 Engine bench (`engine-bench-612-run1-no-samples.txt`) ran without the `/mnt/emmc` bind, so the project's samples did not load: 143 µs per block. The `aperf-l2` arm was **never re-run** with samples. Its section in `run2` is a stale copy. | The early "6.12 is 2.5× faster" reading was wrong. There is no valid result for the stock-like-L2-only image. | Corrected run2 for `ctl` and `nohz`. The `aperf-nohz` result combines two changes (stock L2 DTS 8289a38 + no `NO_HZ_FULL` f2031d6). |
| F2 | The real-app A/B used different app commits (392ae36 vs 1048780) and PLAY by hand. Its stats line is the nearest app window, not the 20 s capture window. | Not a single-variable comparison. | Section 4.2 repeats the comparison with one source tree and self-play. |
| F3 | The profiler builds were made from uncommitted trees, and their version stamp says a265ad9. | The commit alone does not pin them. | Pinned by sha256 (2.2). Their source is a265ad9 plus the changes committed minutes later as 91d3619, 2ead4a0 and e639527 (#2), or about 1e58021 (#3). |
| F4 | R10 set `SP16_GPU=0` on stock, but that switch is compiled only into the 6.12 build (`#if ! SP16_PLAT_STOCK` in `juce/app/Main.cpp`): the log still shows `frame gpu`. | R10 is a GPU-on repeat of R9, not a CPU-drawing run. | Used as a spread sample. Stock CPU drawing is R11 (`gpuGraphics="OFF"`). R11's two `gpu: N frames` lines are stale lines from R10 in the shared log. |
| F5 | The unit's 3.0-era `perf` cannot read the hardware counters on 6.12. | No cycle, IPC or cache-miss comparison. | `cpu-clock` sampling only (4.7). A 6.12-built `perf` is still to do. |
| F6 | The utime/stime method is tick-sampled: HZ 100 on 6.12 and HZ 1000 on stock (3.1). | About ±1 point per 20 s window on 6.12. | Profiler and bench numbers do not depend on ticks. |
| F7 | Settings that load the audio thread were not logged per run. The settings file read on 2026-12-18 shows `vbanSend="TRACKS"`, so EMBERLINE per-track network send was on, and the profile shows `vban::Tap::push` at 3-3.7 % of the audio thread on both kernels. The analog-filter loop was ACTIVE (R1 log). | The absolute numbers include this load on both sides. | The same settings file was used on both kernels (shared data folder). |
| F8 | None of the kernel `tmp/*` commits or app commits named here are on a public remote. | Others cannot rebuild from these commits alone. | Kernel config and DTS deltas are inline (section 6.2). The binaries' sha256 values pin what ran. We can share the branches on request. |

## 6. The project and the images

### 6.1 Test project

"Test Project A" is a user project on the unit's eMMC (file name withheld; identified by the sha256 below). It is not published: it holds third-party sample-pack names. Its structure:

| Item | Value |
| :--- | :--- |
| `.prj` sha256 (read 2026-12-18) | `559c0a935c62241ef2dcfdc087c96b7ce4089eae686cab0749748ed65e3a7a84` (27178 bytes; 693728 bytes once decompressed) |
| `.prj.sp16x` side file sha256 | `6304036e35ce0f808e3725c595b39223650cdcab74de1bc4602cbb6b04c8475c` (3362 bytes) |
| Tempo | 123.0 BPM (project), swing 0, arrangement off |
| Scenes | 16 (only scene 1 used); the side file selects scene 1, pattern 1 |
| Tracks in scene 1 | 16: 15 sample tracks + 1 MIDI track (external synth: MIDI FX strum + humanize, CC guide) |
| Samples | 9 sample tracks with a sample (9 decoded, 0 missing, per the app's own load line in R1); 8 tracks muted in the scene, 7 sample tracks unmuted |
| Patterns in scene 1 | 2: pattern 1 = 64 steps (16 beats ≈ 7.8 s at 123 BPM), pattern 2 = 16 steps; per-pattern mutes and Euclid / length settings from EMBER16 |
| Insert FX in scene 1 | 6: multimode filter × 2, TAPE ECHO × 2, insert delay × 2 (one in a third FX slot); 5 of them on unmuted tracks; send FX and master FX off |
| Other | GRAIN settings on one sample track (muted in the scene); one track with LFO MOD rows; analog filter (DSF) on, route per track |

The file's modification time cannot pin the version measured: the unit has no RTC. The hash above is of the file as read after the runs. The app's load line in R1 matches this structure: `bpm 123.0, 9 sample tracks, pattern length 64, 16 scenes, 9 samples decoded, missing samples 0`.

### 6.2 Kernel images

All are 6.12.120 with our `kernel/configs/sp16.config` and the sp16 DTS, built with `kernel/build.sh` in docker `nk-build:24.04`. All use `PREEMPT` (not RT) and `HZ=100` unless noted. The launcher passes `nohz_full=3 rcu_nocbs=3`; images without `NO_HZ_FULL` ignore those words.

| Image | Branch @ commit | Config / DTS delta | sha256 |
| :--- | :--- | :--- | :--- |
| `zImage-gpu6` | `tmp/panel-native-ss` @ 0e2a9af | GPU on (PU LDO bypass, `pd_pu` on), panel ECSPI1 native SS1 in PIO, `NO_HZ_FULL=y` (so `CONTEXT_TRACKING_USER`, `VIRT_CPU_ACCOUNTING_GEN`, `RCU_NOCB_CPU`) | `ff03b1cf69567bcc1bd5a8a4bf567959ad6c98a3015393ba5cf0a98368a6e24a` |
| `zImage-gpu9` | 01f77a5 (`tmp/gpu9`~1) | gpu6 + DSF/THRU/MIDI_PASS lines app-switchable (4ecbc3b) + quiet-exit initramfs + **no `NO_HZ_FULL`** (`NO_HZ_IDLE`, no `RCU_NOCB_CPU`, `TICK_CPU_ACCOUNTING`) | `773c0c54aab2638f24ba57c4e0d37d7c3937895a02ca69691fbf7db81d818db8` |
| `zImage-gpu9h` | `tmp/gpu9` @ 79c7591 | gpu9 + `HZ_1000` | `5c5ac38402f605ce765b3e8c32b5b4385adb35914371c8cb81230f405800ec23` |
| `zImage-tune1` | not committed | gpu9 + the tune2 list without `ARM_PAN` | `3ccec0357495b2fb0580255d133f0f0ee9f4113109454433a7c3a3430a4ae065` |
| `zImage-tune2` | `tmp/gpu9-tune` @ 2d83708 | gpu9 + `CONFIG_EXPERT=y`, `# RSEQ`, `# STACKPROTECTOR`, `# VMAP_STACK`, `INIT_STACK_NONE`, `# HARDEN_BRANCH_PREDICTOR`, `# HARDEN_BRANCH_HISTORY`, `# ARM_PAN` (removes exploit hardening: needs a maintainer decision before upstream) | `9585e8e2b437a70787d030a90835cb9b2bc16626f90dbc794e5a75836327914b` |
| `zImage-aperf-ctl` | 0e2a9af (gpu6 source, own build) | as gpu6 | `e5a461b38d33bc77491831d22a0949550025815e2a7623a2857eb45386e41ae5` |
| `zImage-aperf-l2` | `tmp/audio-perf-l2` @ 8289a38 | ctl + PL310 as stock 3.0.101 leaves it: delete `arm,shared-override`, `arm,early-bresp-disable`, `arm,full-line-zero-disable`, `arm,prefetch-offset = <0>`, `arm,double-linefill = <0>` (AUX_CTRL `0x36070000` vs `0x76470001`) | `1c6b954068d67c6e6731c4dd88024775eb2625c5f35f537453f2df1add74b2fe` |
| `zImage-aperf-nohz` | `tmp/audio-perf-l2-nohz` @ f2031d6 | aperf-l2 + no `NO_HZ_FULL` / `RCU_NOCB_CPU` | `226bd1e78649b04e2c65f73bcc3d8e270b5c920430dcef281a5ae3737d861a91` |

Stock is `3.0.101-2790-gc248ed7` (`uname -r` on the unit), Pioneer firmware as shipped. Its config is cited from Pioneer's GPL release (SP-16 1.30 package, `linux-3.0.101/.config`). No Pioneer files are included here.

## 7. How to reproduce

You need:
- an SP-16 with the sp16boot menu;
- the app builds and kernel images from section 2 and 6.2;
- the project (or any project, for a relative comparison);
- the scripts in [`docs/evidence/audio-cpu-2026-12-18/scripts/`](./evidence/audio-cpu-2026-12-18/README.md).

Use `${SP16_IP}` for the unit.

1. **Real-app thread CPU (4.1):**
   1. Start the app on the kernel under test, load the project and press PLAY.
   2. Run `sh meas.sh` on the unit. Set `L=` to the app log: `/run/sp16-app.log` on 6.12, `<data>/sp16app.log` on stock.
   3. It prints each thread's % over 20 s, the xruns in the window and the last stats line.
   4. Repeat with the transport stopped for the idle row.
2. **Profiler (4.2-4.5):**
   1. Install the `SP16_APROF` build as a test app with `env=SP16_APROF=1` and `env=SP16_AUTOPLAY=30` (stock `app.ini`), or with `export SP16_APROF=1 SP16_AUTOPLAY=30` in `run.sh` (6.12).
   2. Start it and run `sh s_all.sh`. It waits for the self-play, skips 2 windows, and then prints per-CPU busy over 20 s, the newest `aprof PLAYING` total and the newest stats line.
   3. Compare full windows only, and subtract 14 × the mark cost to get net figures.
   4. For 1 core, set `audioCores="1"` in `sp16app_settings.xml` before starting.
3. **Engine bench and syscalls (4.6):**
   1. Build with `scripts/mcbench_build.sh.txt <out> hf|sf` from the app tree (needs `build/juce` and `build/hf/juce` from the two `build_app.sh` runs). Build `sysbench.c` as its header says.
   2. Stop the app.
   3. On 6.12, bind the eMMC to `/mnt/emmc` (`mount --bind /mnt/sp16 /mnt/emmc`). Without the bind, the samples do not load (F1).
   4. Run [`scripts/aperf-run.sh.txt <arm>`](./evidence/audio-cpu-2026-12-18/scripts/aperf-run.sh.txt), or by hand: `taskset 8 ./mcbench-hf bench "/mnt/emmc/PIONEER DJ SAMPLER/Projects/<project>.prj" 3000`.
   5. Check that the first output says 0 missing samples before trusting the numbers.
4. **Whole chip:** `s_all.sh` (above), or diff two `/proc/stat` snapshots 20 s apart.

Expect about 25 µs of boot-to-boot spread on stock. Compare arms over at least 2 boots each before calling a difference under 30 µs.

## 8. Final state 2026-12-18

Everything below was measured on the same SP-16, with the same project ("Test Project A"), playing by itself (`SP16_AUTOPLAY`), 3 audio cores unless a row says 1. Numbers are the profiler's raw `aprof PLAYING` totals in µs of audio-thread CPU per 64-frame block (section 3.3), full 10 s windows only. The raw files are in [`docs/evidence/audio-cpu-2026-12-18/final/`](./evidence/audio-cpu-2026-12-18/README.md).

### 8.1 Audio thread per block, playing

| System | Build | µs per block (raw) | Raw file |
| :--- | :--- | :---: | :--- |
| Stock 3.0.101 | app before the lazy helpers ("shipping" code path), GPU drawing | **690-695** (two app starts) | `final/lazy-stock-base-3core-{a,b}.txt` |
| Stock 3.0.101 | app with the lazy helpers + syscall cuts | **653-667** (about 660; two app starts: 653-656 and 664-667) | `final/lazy-stock-after-3core-{a,b}.txt` |
| 6.12, GPU drawing | lazy-helper app, `zImage-gpuopt2`, patched Mesa | **680-682** | `final/gpu-final-gpuopt2-rB.txt` |
| 6.12, CPU drawing | same app and image, `SP16_GPU=0`, next boot | **673-677** | `final/cpu-final-gpuopt2-rC.txt` |
| 6.12, before / after the lazy helpers | `aprof` base vs after, same boot, `tune2`-class image (mark cost 1.25-1.27 µs; the image name is not in the capture) | **743-751 → 704-716** (about 747 → 710) | `final/lazy-612-runs.txt` |

- **The app changes** (in the EMBER16 tree, not in this repository): 3979aff wakes the multi-core helpers only when a block needs them (the old code woke the core-3 helper on every block); c145cb0 reads the clock once per block; b53a4dd uses one raw ioctl per PCM transfer. Clock reads per block went from about 22 to 9 on stock and from about 17.6 to 9 on 6.12; ALSA ioctls from 10 to 6. Blocks over 100 % of the period stay rare: 0 in the stock 3-core runs, 1 in one stock 1-core window (base build), and 1-3 per window in some 6.12 windows (`lazy-612-runs.txt`). The analog-filter send and PHONES streams each report one underrun fixed in place per 6.12 run (`underruns fixed in place 1`); no ALSA xrun lines.
- **1 core** (stock): 664-666 base → 646-648 after (`final/lazy-stock-{base,after}-1core.txt`). On 6.12 the same runs are in `final/lazy-612-runs.txt` (`b1`: 713-723, `a1`: 698-708).
- **Where 6.12 now stands:** with GPU drawing it is at or below the old stock build (680-682 vs 690-695), but still about 20 µs above stock running the same new app code (about 660).

### 8.2 GPU drawing cost on 6.12

| | Before | Now | Stock (galcore) |
| :--- | :---: | :---: | :---: |
| GL time per frame (EMBER16 UI) | 5.1 ms | **0.96 ms** (`final/gpu-final-gpuopt2-rB.txt`) | 0.7 ms |
| Audio penalty of GPU vs CPU drawing, µs per block | about +30 to +36 (section 4.3) | **about +6** (680-682 vs 673-677, two consecutive boots) | about 20 (inside stock's spread) |
| DDR traffic while playing (MMDC read / write) | 398 / 146 MB/s (Mesa copies the whole frame every swap) | **300-304 / 70-73 MB/s** | not measured |

- **GL 5.1 → 1.4 ms** came from one vertex upload per frame (EMBER16 f2261e8: etnaviv stalled on reusing a busy buffer); **1.4 → 0.96 ms** from the Mesa patch below.
- **The Mesa patch** (not kernel, so not in this repository): `0001-etnaviv-sp16-render-shadow-copy-drawn-boxes-only.patch` (sha256 `ddda0fe6e2333b779bcaa63a9c0081602e98e15e40aa53eb1409dca4f317b4fb`, against Mesa 26.2.8). etnaviv copies its render shadow to the scanout buffer after each frame; the patch copies only the boxes that were drawn, not the whole 800×480 level. `ETNA_SP16_FULLCOPY=1` or the file `/tmp/etna_sp16_full` turns the old whole copy back on for A/B. The A/B on one boot (`final/gpu-box-vs-full-r6.txt`): boxes 736-737 / 727-730 µs and 315-321 / 72-73 MB/s, whole copy 752-765 µs and 398-408 / 146-151 MB/s. This repository carries no userspace graphics package, so the patch is only described here.
- The remaining 0.96 vs 0.7 ms needs one render pass instead of two in the app's frame builder.
- CPU drawing on the same image reads 254-270 / 47-50 MB/s (`final/cpu-final-gpuopt2-rC.txt`, `final/cpu-gpuopt1-r7.txt`).

### 8.3 Kernel side

- **Syscalls** (section 4.6, unchanged): null syscall 263 ns on stock; on 6.12 1837 ns on the `nohz_full` core with `NO_HZ_FULL`, 467-470 ns without it. The kernel PR for no full dynticks carries this.
- **MMDC DDR power saving (`MAPSR.PSD`):** stock leaves it at 1 (MAPSR 0x1067), 6.12 cleared it (0x1046). Toggled at run time on one boot (`final/gpu-mmdc-psd-toggle-rA.txt`: PSD 0 → 681.7 / 686.3, PSD 1 → 684.6 / 683.1 µs) and then built in (`zImage-gpuopt2`, MAPSR reads 0x1067): **no measurable difference.** It is kept only to match stock.
- **Perf counters on all cores:** the Cortex-A9 PMU without its shared interrupt counts on every core (`perf stat` on the audio thread works; sampling on hardware events does not).
- **The panel** (numbers from the session notes; the raw panel captures are not stored in this folder): with a GPIO chip select per 32-bit word the panel reader cost 37.5 % of CPU 0 (about 10,000 SPI interrupts per second). The native ECSPI1 SS1 with `SPI_CS_WORD` makes a 128-byte frame one transfer: 6-8 %. With the panel on SDMA, A/B runs gave 7 / 0 / 4 audio xruns per 30 s; in PIO, 0 xruns since. The run-by-run arm labels of that A/B are in the session notes only.
- **Power gating** (numbers from the session notes; the raw captures are not stored in this folder): the PU domain (GPU) gated as stock gates it, instead of held on (the kernel PR for stock-style GPU power gating, debugfs `pioneer_PU_stats`). 3 boots; 610 gating cycles in 7 min idle; 17,212 cycles in one boot while playing, including about 37 per second forced with a 10 ms autosuspend. Wake 0.63-0.70 ms on average, worst 4.0 ms; power-down about 20 µs (in the runtime-PM worker). Audio 682-688 µs per block vs 684-687 baseline, 0 xruns; GL 0.93-1.00 ms per frame. PU off 65-75 % of the time at idle (stock about 68 %). No "powerdown request timed out". The temperature effect is not measured cleanly: mainline `imx_thermal` reads about 4.5 °C higher than stock's formula for the same raw value (stock formula rebuilt from the Freescale BSP, not verified).

### 8.4 Method notes for this section

- **GPU vs CPU** was compared on **two consecutive boots** of the same image and app (rB then rC, about 4 minutes apart), with the switch `SP16_GPU` as the only change.
- **Boot-to-boot variation on 6.12 is about 7-10 µs**, as seen over today's repeat boots (the raw files of every repeat are not all in `final/`). Within one boot, consecutive 10 s windows agree within 1-3 µs. Differences under about 10 µs between single boots are not established; the stock spread is larger (about 25 µs, section 5).
- The `gpuopt` captures (`r*` files) print the last two `aprof` totals per phase; the tables give the newer one. The lazy-helper captures list every window; the first window after PLAY is partial and is left out.
- The lazy-helper runs on stock started the app once per arm (`final/lazy-stock-proc-stat.txt` has the whole-chip `/proc/stat` pairs); the 6.12 runs ran base and after builds in turn on one boot (`b3`, `a3`, `b1`, `a1`, `b3`, `a3`).

### Optional IRQ placement trial

Run `sp16-audio-irqs` before starting audio to compare requested and effective CPU lists for SDMA and all three SSI interrupts. With the same workload, compare normal boot with `sp16_audio_irqs=1` or a one-time `sp16-audio-irqs --apply`. The trial narrows only those four requests to CPU 1. It requires dedicated actions, CPU 1 already in every requested list and matching effective readbacks. On failure it tries to restore all changed requests and reports any failed restoration. Boot continues. Reboot without the option to return to default routing.

The SDMA IRQ covers non-audio clients too. An effective mask by itself says nothing about interrupts serviced. Check per-CPU interrupt count deltas and IRQ thread placement during playback and capture. Compare worst render time, xruns, FIFO errors and SDMA restarts under the same DSP and I/O load. CPU 1 also runs the audio thread, so check for delayed IRQ service there, especially with threaded IRQs. Do not combine the trial with another affinity writer. The tool leaves scheduling priorities, RT bandwidth and other IRQs unchanged.

### Real-time threads without a limit

Linux 6.12 as built here does not throttle real-time threads. Its fair server stands in for that. If an ordinary thread waits on a CPU and gets less than 50 ms in a second, the server runs it for up to 50 ms, before every real-time thread. This needs a real-time load of about 95 % on that CPU, and then it is a long dropout. In QEMU, with an ordinary busy thread on the same CPU, no period was lost at 93 % and up to 54 ms at a time from 94.5 %.

`sp16-rt-tune --apply --unthrottle-rt`, or `-1` in `/proc/sys/kernel/sched_rt_runtime_us`, switches the server off on all CPUs (patch `0104`). Any other value switches it on again, and it is on by default. To go back, write `950000`.

Without the server nothing protects ordinary threads. If the real-time threads of a CPU, interrupt threads included, leave it no free time, every ordinary thread there stops. With `threadirqs` that includes `ksoftirqd`, and then the damage is not limited to that CPU: RCU cannot finish anywhere, so memory waiting to be freed piles up and other CPUs block on it, and timers of idle CPUs can come late. The soft-lockup check does not notice it. An overloaded audio thread is enough, because it finds room to write each time and never sleeps. Use `-1` only where all real-time work on a CPU together stays below 100 %.
