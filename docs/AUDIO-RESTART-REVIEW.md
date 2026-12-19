# SP-16 audio driver review, 19 December 2026

The [sustained audio and thermal review](AUDIO-SUSTAIN-REVIEW.md) continues this series through #72, with the updated kernel map, paired restarts and remaining hardware gates.

**Keep the candidate in review.** In these QEMU runs a retained two-period DMA ring reduced five-stream restart times. One capture path still had a worse maximum. No change to the default ring policy, DSP quality, period size or polyphony is justified by these measurements alone.

This is the follow-up to [the driver report](DRIVER-REVIEW-REPORT.md) and [the kernel process review](KERNEL-PROCESSES.md). It tracks experiments against Linux 6.12.120 on main `dbe71075`. The earlier #24 was squashed into main. This branch records the review separately from the proposed code. The [hardware report](HIL-WAVE7-REPORT.md) and [prior CPU measurements](AUDIO_CPU_EVIDENCE.md) concern different builds.

## Proposal index

Each row names a draft at the revision used for the experiment. A stacked patch contributes only the change relative to its parent. A reader can reproduce the combined source by starting at the pinned main, applying each row in order with a three-way merge, and appending the two new patch names `0037` then `0038` after the other series entries. Keep the test harness separate from the kernel image. Leave the independent USB-B proposal #47 out of this comparison.

| PR | Head | Base | Review focus |
| --- | --- | --- | --- |
| [#40](https://github.com/labestiaroot/newkernel/pull/40) | `42b6b3cb` | main | Keep callback ownership valid during STOP. Check period arithmetic and ring bounds. |
| [#41](https://github.com/labestiaroot/newkernel/pull/41) | `f3d4cb77` | main | Initialize early IRQ options safely and reject incorrect wire clocks or geometry. |
| [#42](https://github.com/labestiaroot/newkernel/pull/42) | `831d7b48` | #40 | Distinguish advancing PCM positions from an idle RUNNING state. Check FIFO and cyclic faults. |
| [#43](https://github.com/labestiaroot/newkernel/pull/43) | `cacac7ce` | #40 | Shorten SDMA channel-zero setup under lock and reject failed setup or submit. |
| [#44](https://github.com/labestiaroot/newkernel/pull/44) | `322fa5cc` | main | Keep auxiliary SPI and UART traffic off audio DMA. Check CPU cost and control jitter under load. |
| [#46](https://github.com/labestiaroot/newkernel/pull/46) | `74160557` | main | Check the active cookie before searching queued descriptors on a position query. |
| [#48](https://github.com/labestiaroot/newkernel/pull/48) | `bc5a15e1` | main | Verify effective IRQ masks with rollback. The CPU 1 placement experiment is opt-in. |
| [#49](https://github.com/labestiaroot/newkernel/pull/49) | `e29a3e28` | #40 | Count elapsed time from a confirmed SSI stop. Keep a full fallback delay on busy readback. |
| [#51](https://github.com/labestiaroot/newkernel/pull/51) | `2a5a8fa5` | main | Serialize duplex SSI triggers. Keep the strict FIFO-prefill rejection mode opt-in pending hardware. |
| [#52](https://github.com/labestiaroot/newkernel/pull/52) | `8b77a1aa` | #49 | Bound cyclic service when another channel is waiting and the running SSI has reasserted its IRQ. |
| [#53](https://github.com/labestiaroot/newkernel/pull/53) | `a4249a98` | main | Reject RCU stalls, starvation and missed grace-period wakes even when guest initialization succeeds. |
| [#54](https://github.com/labestiaroot/newkernel/pull/54) | `f812c78e` | #52 | Retain the same absolute deadline across wakeups and preemption. |
| [#55](https://github.com/labestiaroot/newkernel/pull/55) | `1c8790fd` | main | Yield between ARM stop-machine checks on serialized vCPUs. This addresses boot stalls. |
| [#56](https://github.com/labestiaroot/newkernel/pull/56) | `b14a46ff` | main | Invalidate stale kernel objects after patch removal. Compare linked code after reverting a patch. |
| [#57](https://github.com/labestiaroot/newkernel/pull/57) | `1eaaa7da` | main | Yield after the secondary stop IPI. This is a separate reboot path. |
| [#58](https://github.com/labestiaroot/newkernel/pull/58) | `68a06d2c` | main | Use unbound SP-16 retirement work. Hold for the immediate-restart regression. |
| [#59](https://github.com/labestiaroot/newkernel/pull/59) | `a77b5287` | main | Compare per-CPU timer counters at both boundaries. The first console warning can precede a run. |
| [#60](https://github.com/labestiaroot/newkernel/pull/60) | `9630b130` | main | Constrain unbound work to CPUs 0–2 independently of full dynticks. Per-CPU work still needs #58. |
| [#61](https://github.com/labestiaroot/newkernel/pull/61) | `57e54119` | #54 | Reuse one synchronized two-period allocation per SSI SP channel, disabled by default. |
| [#62](https://github.com/labestiaroot/newkernel/pull/62) | `1892d872` | #40 | Order the count read and ownership store in the non-HDMI cyclic SDMA loop. |
| [#63](https://github.com/labestiaroot/newkernel/pull/63) | `fabd2ff8` → `e5177c58` | main | Exercise all five PCM states and measure per-round restart phases and SDMA work placement in QEMU. |

## What the linked image does

The #61 tree is `aa08be49` (image prefix `9135194a`). Adding #62 gives tree `5865977d` and the map below. The tree IDs describe these integrations only. A separate replay using the pinned heads produced both trees. The local build used the matching 6.12.120 configuration, a cached toolchain and an initramfs without the optional SDMA firmware. QEMU I²C responders supplied acknowledgements only.

| Check | Combined result |
| --- | --- |
| zImage plus board DT | 9,130,398 bytes, SHA-256 `bdbf3ebf580a48af4ae78a8c48021ac96bf8fd13233aa1ffe90d2fdcddd46b89` |
| System.map | 77,993 entries, SHA-256 `12a9e8fc150cc28d28ceca4be1dfd2a69ab6b7373ec1f03cbfc861ac297d6959` |
| Link archive | All 1,962 members in order. All executable sections and filtered symbols matched a relink with line information. |
| Memory | Linear image and BSS end at `0x113ce9e0`. The default staging area starts at `0x12000000`, leaving 12,785,184 bytes between them. The appended image ends at `0x128b519e`. |
| Board | 73 configuration, compiled device tree and symbol checks. An independent cpp/dtc build matched the packaged DTB. |
| Loader | 388-byte trampoline. Both loader and probe passed the ABI check. The existing loader link still warned about an executable stack. |
| Local validation | 177 repository tests passed with the combined artifacts. The two kernel proposals separately passed 154 tests each. The guest harness branch passed 162. |

For a repeatable map check, run from the kernel output directory with `KSRC_DIR` pointing to the same patched source and `CROSS_COMPILE` set to the ARM toolchain prefix.

```sh
set -eu
"${CROSS_COMPILE}nm" -n vmlinux | sed -f "$KSRC_DIR/scripts/mksysmap" | cmp System.map -
"${CROSS_COMPILE}ar" t vmlinux.a | cmp .vmlinux.objs -
"${CROSS_COMPILE}objdump" -d --disassemble=sdma_int_handler vmlinux
```

**Review coverage.** The object and line audit covered 4,963 inputs and 2,503,115 physical lines. Of those, 470,594 had compiler line attribution, 870,365 were blank or comment lines and 1,162,156 had no line record. The 820 primary driver and sound translation units account for 744,436 lines. The interrupt scan flagged 384 candidate functions by name and 240 direct call sites for inspection. Optimized code, inline expansion and indirect calls all limit what a symbol or line scan can prove. A manual review of every driver line remains open.

### Manual checks in the combined 6.12.120 sources

| Source and address | Inspection and remaining risk |
| --- | --- |
| `drivers/dma/imx-sdma.c` 853–951, 984–1018, IRQ `805cb3d0` | Start unlinks the descriptor. The cyclic callback drops the channel lock. After retaking it the handler must recheck the active pointer before touching the old ring. On a contested full lap the fairness check requires a reasserted IRQ and a running channel. Measure lost or duplicated callbacks at wrap under real contention. |
| Same IRQ, `805cb54c` and `805cb4f8` | #62 emits ARM `dmb osh` after observing ownership and `dmb oshst` before writing BD_DONE. This orders count and buffer accesses against the DMA device. The lock alone serializes CPU access. Measure the extra cost per completed descriptor on hardware. |
| Same driver 1229–1363, STOP `805c8d6c`, worker `805c95f0`, synchronize `805c9944` | #61 accepts one active, two-BD SSI SP loop only after a disabled readback. Pending batches, queued virt-dma lists and reusable client descriptors are excluded. A retained ring remains unavailable until the full absolute 1 ms deadline and IRQ synchronization. The 100 µs timer slack is unchanged. |
| Same driver 1647–1754 and 1900–1979, cyclic prep `805cb948` | Take under the channel lock, clear transfer state and both BDs, reload the context, rebuild cookies and callbacks. Final channel release drains and frees via unbound work before disabling clocks. Verify delayed IRQ, failed context load, final teardown and physical reopen separately. |
| `sound/core/pcm_native.c` 639–647 and 1980, `sound/core/pcm_dmaengine.c` 148–217 and 360–388 | A STOP may be asynchronous. PREPARE can still wait for synchronization. START sets up the next transfer. Test pause, suspend and XRUN recovery separately from explicit DROP. |
| `sdma_tx_status` `805c9c50`, `snd_pcm_update_hw_ptr0` `808a8fe8`, `snd_dmaengine_pcm_pointer` `808acdb4` | Check the active cookie under the lock and sample residue with status. RUNNING alone is insufficient. Verify forward progress, buffer wraps and capture continuity. |
| `fsl_ssi_isr` `809095c0` and `fsl_ssi_trigger` `80909804` | Keep the existing FIFO watermark during restart comparisons. Check first TX fill, last-stream shutdown, duplex overlap and RX overflow independently. SSI2 must keep supplying the clock while SSI3 is active. |

The direct-call scan found no direct allocator, division helper, console print or delay call in the compiled SDMA interrupt handler, PCM DMA completion or SSI interrupt handler. A transitive callback can still delay the next period. Channel-zero setup still has an atomic poll timeout of 500 µs. Repeated failure or contention there needs its own trace.

### Other IRQs that can overlap the restart

These addresses apply to tree `5865977d`. This pass follows the named handlers and their immediate helpers. A static path shows where to measure latency, and cannot establish how often a device interrupts on a unit.

| Path | Finding | Next measurement |
| --- | --- | --- |
| SSI, `sound/soc/fsl/fsl_ssi.c` 395–434 and 1188–1235 | The ISR reads SISR, acknowledges masked bits and updates statistics. The trigger holds the per-port lock with local IRQs saved. TX prefill reads FIFO 0 at most 100 times. Strict rejection applies to fresh START. | Record IRQ-disabled time, prefill attempts and timeouts with real TX requests. Keep strict rejection off until checked. |
| SPI, `drivers/spi/spi-imx.c` 233–253 and 1134–1201, `8070b144` | A DMA-capable port still rejects transfers shorter than the FIFO-size threshold. The interrupt drains outstanding RX entries, refills within the FIFO bound or switches to RX-only completion. | Split panel transactions by length. Measure the programmed-I/O cost separately from SDMA contention. |
| UART, `drivers/tty/serial/imx.c` 859–918, 984–1063 and 1477–1499, `80613f78` | UART2 requests a one-character trigger. With DMA absent, RX runs under the port lock until CHARRDY clears. It can process more characters as the FIFO refills. | Compare MIDI jitter, hardware overrun and flip-buffer losses during dense bursts. Avoid a speculative drain cap that could strand input. |
| I²C, `drivers/i2c/busses/i2c-imx.c` 910–949, `808025f4` | The master path acknowledges under the slave lock, releases it, saves status and wakes the transfer waiter. | Separate ISR service from codec transaction completion and clock setup. |
| Ethernet, `drivers/net/ethernet/freescale/fec_main.c` 1949–2000, `807292bc` and `8072e3f0` | Link-up IRQs schedule NAPI. RX consumes the packet budget while TX reclamation and event checks also run in the poll loop. | Count softirq time and wakeups alongside hard IRQs under simultaneous network and storage load. |
| Watchdog, `drivers/watchdog/imx2_wdt.c` 219–230, `80a6dad8` | The pretimeout path acknowledges the status and notifies the watchdog core. The logging candidate in the scan belongs to a fault path. | Preserve fault reporting. No watchdog setting changed. |

## Restart results

The common test setup was QEMU Sabre Lite, four ARM virtual CPUs, 44.1 kHz, 64 frames per period and five open PCMs. The main output uses 16 channels of S16_LE, the other streams stereo S24_LE. The guest explicitly primes playback with silence and issues START. At these settings one period is 1.451 ms and two periods represent 2.902 ms. Restart elapsed time is a different metric from steady-state deadline margin, round-trip latency or time to the first audible sample.

### #61 before the ordering change

Six untraced boots of the same image ran with the controller pinned to CPU 3. The order was off, on, on, off, off, on. Each boot measured 90 rounds in each mode. The timer spans DROP through the last explicit START. STATUS checks followed separately. Values below are milliseconds, 270 samples per cell, using nearest-rank p99 and p50. The VM had six CPUs with one-minute load averages from 57.7 to 66.4. These are stressed emulator observations with no active DSP workload.

| Restart | Off p50 | Off p99 | Off max | On p50 | On p99 | On max |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Five PCMs | 96.071 | 308.937 | 411.597 | 12.388 | 38.102 | 71.342 |
| Line capture | 47.059 | 93.106 | 97.383 | 7.094 | 27.122 | 30.914 |
| Filter-return capture | 33.091 | 77.881 | 85.134 | 7.237 | 18.953 | **109.504** |

The worst uncached group spent 105.251 ms in DROP and 305.499 ms in PREPARE. The worst retained filter-return sample spent 101.420 ms in PREPARE, with no new timer hang in that boot's measurement window. Preserve this outlier. The data cannot assign its cause to the timer, IRQ synchronization or host scheduling. Capture a time-aligned trace before attributing it.

Two separate instruction-counted boots (90 rounds per mode, QEMU shift 5, sleep off) produced maxima of 41.391 / 13.327 / 13.013 ms with reuse off and 19.778 / 10.451 / 10.519 ms with it on, in the same row order. The line and return medians rose from 4.347 and 4.296 to 4.743 ms. Keep these virtual-time results separate from ordinary TCG.

### Timers, RCU and CPU placement

The 121.089 ms timer message in the first reuse run appeared at guest time 7.004 s. The counters already included it at 12.50 s and were unchanged through 17.95 s. Across the six untraced boots the per-CPU counters showed three new hangs in 55.74 s with reuse off and two in 15.59 s with reuse on. All five were on CPUs 0 and 1. The durations differ, so the smaller count alone does not demonstrate a better rate. No RCU stalls were reported in these eight boots. The earlier long restart and the RCU boot incident remain distinct observations.

CPU 3 recorded 34 timer events with reuse off and 272 with it on across the ordinary windows. The caller can now perform a timed wait on the DSP CPU even when no worker runs there. Check the caller, handoff, wakeups and actual period deadlines independently. Neither the event count nor worker placement measures DSP cost. The guest audio lines showed requested affinity 0–2, effective CPU 0 and FIFO IRQ thread priority 50. This comparison did not apply the optional IRQ placement trial.

### #61 and #62 together with the #63 harness

Each row is one boot with 100 measured rounds after warmup. Tracing covers only the five-stream loop. The result sums DROP, PREPARE, PRIME and START time per round and excludes the separate state checks. The test rejects missing trace markers, overruns, dropped events, failed PCM states and a termination worker on CPU 3. The VM one-minute load ranged from 42.3 to 54.4. Do not pool these results with the untraced runs.

| Caller | Periods | Reuse requested | SDMA termination starts on CPUs 0 / 1 / 2 / 3 | Median ms | p99 ms | Max ms |
| ---: | ---: | --- | --- | ---: | ---: | ---: |
| 3 | 2 | Off | 167 / 167 / 166 / 0 | 57.648 | 109.146 | 127.778 |
| 3 | 2 | On | 0 / 0 / 0 / 0 | 8.101 | 16.657 | 17.631 |
| 2 | 2 | On | 0 / 0 / 0 / 0 | 6.343 | 15.436 | 17.047 |
| 2 | 2 | Off | 11 / 5 / 484 / 0 | 7.660 | 87.153 | 100.391 |
| 3 | 4 | On, fallback | 169 / 167 / 164 / 0 | 40.721 | 88.179 | 100.837 |
| 3 | 2 | On, repeat | 0 / 0 / 0 / 0 | 13.242 | 43.392 | 43.896 |
| 2 | 2 | On, repeat | 0 / 0 / 0 / 0 | 12.293 | 33.185 | 52.502 |

All 700 rounds reached PREPARED and RUNNING on all five PCMs. All 1,500 SDMA work starts in the controls ran on CPUs 0–2. The four-period control exercises the allocation fallback. A quiet two-period trace is consistent with reuse and cannot verify every hardware handoff. Do not choose a control CPU from a single fastest boot.

To repeat on the combined build with the #63 files present, run the following from the repository root. Vary `--cpu` between 2 and 3. Add `--ring-cache` for the retention experiment and change `--periods` to 4 for fallback.

```sh
python3 -B tests/qemu-pcm-restart.py out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb \
  --cpu 3 --periods 2 --restarts 100 --check-workqueue
```

### Matching harness without workqueue tracing

The same #63 harness and combined image ran five more boots with tracing disabled. The caller and ring size are guest settings. Each row has 100 rounds. The one-minute VM load was 56.0–59.0. These runs were separate boots under changing load, so the difference from the traced rows cannot be assigned to tracing overhead.

| Caller | Periods | Reuse requested | Median ms | p99 ms | Max ms |
| ---: | ---: | --- | ---: | ---: | ---: |
| 3 | 2 | On | 9.900 | 22.747 | 24.782 |
| 2 | 2 | On | 10.284 | 25.143 | 32.174 |
| 2 | 2 | Off | 15.454 | 135.842 | 373.690 |
| 3 | 2 | Off | 46.234 | 203.691 | 385.562 |
| 3 | 4 | On, fallback | 90.649 | 208.868 | 258.514 |

The direction of the five-PCM result survived removal of the trace. The fastest caller changed across runs. The experiment supports removing the workqueue round trip for eligible rings, with no basis yet for a fixed CPU assignment.

### Close and reopen all five PCMs

The follow-up in #63 at `e5177c58` adds `--reopen` in place of `--periods`. In one guest the test opens and closes all five PCMs three times, using two, four and then two periods. Each stage checks 100 restarts after warmup on CPU 3 with an independent workqueue trace. A second guest repeats the sequence without reuse. These counts exclude open, warmup and final close.

| Reuse | Stage | Periods | SDMA starts on CPUs 0 / 1 / 2 / 3 | Median ms | p99 ms | Max ms |
| --- | ---: | ---: | --- | ---: | ---: | ---: |
| On | 1 | 2 | 0 / 0 / 0 / 0 | 10.065 | 26.534 | 27.027 |
| On | 2 | 4 | 163 / 168 / 169 / 0 | 108.184 | 257.899 | 262.105 |
| On | 3 | 2 | 0 / 0 / 0 / 0 | 16.034 | 34.738 | 37.054 |
| Off | 1 | 2 | 167 / 169 / 164 / 0 | 81.902 | 154.297 | 200.484 |
| Off | 2 | 4 | 164 / 168 / 168 / 0 | 80.837 | 186.922 | 231.853 |
| Off | 3 | 2 | 170 / 167 / 163 / 0 | 54.212 | 166.231 | 175.281 |

All 600 rounds completed. The four-period fallback produced the expected worker activity. Its maximum was higher with the option enabled in this pair. The third stage returned to zero retirement starts with reuse. PCM close does not necessarily free the underlying DMA channel. This experiment leaves device removal and final channel release untested.

### Where the PREPARE tail accumulated

Five additional instrumented boots ran 90 restarts per mode with the #62 tree. The guest recorded CLOCK_MONOTONIC boundaries for each PREPARE. A mono-clock trace recorded workqueue start/end, enqueue, hrtimer start and expiry, wakeup and context switches. Each CPU had an 8 MiB buffer. All four reported zero overrun and dropped-event counts in each run. For each mode, select the longest PREPARE and inspect the events between its start and end. This selection is independent of the longest total restart.

| Boot | Reuse | Longest PREPARE, group / line / return (ms) | Longest DROP through START, same order (ms) | New timer hangs |
| --- | --- | --- | --- | ---: |
| Control | Off | 303.380 / 277.111 / 152.660 | 334.780 / 278.994 / 162.980 | 2 |
| A | On | 37.751 / 16.738 / 18.308 | 47.400 / 16.944 / 21.410 | 0 |
| B | On | 20.648 / 29.383 / 16.556 | 35.882 / 29.690 / 17.164 | 2 |
| C | On | 21.520 / **267.553** / 16.653 | 40.742 / **267.816** / 20.675 | 2 |
| D | On | 23.164 / 29.266 / 16.931 | 29.273 / 29.488 / 17.145 | 0 |

All twelve selected cache-on intervals showed one caller sleep timer. The wakeup followed its latest programmed expiry by 10.454–265.951 ms. The interval from wakeup to dispatch was 0.040–5.324 ms. In the worst line-capture interval on boot C the timer was armed on CPU 3 at 18.016537 s with a latest expiry at 18.017555 s. A single matching-function expiry was visible on CPU 0 at 18.282163 s. CPU 3 woke the caller at 18.283506 s and switched to it at 18.283676 s. The boot had two new CPU 0 timer hangs. Window counters cannot tie either hang to this particular wait.

Boots C and D included wakeup timer events from all CPUs in the extraction. All six selected intervals showed the same CPU 0 expiry pattern. Trace pointers were masked, so the association relies on function and timestamps. Linux `kernel/time/hrtimer.c` 222–290 and 2320–2356 allow an unpinned absolute wait to use another timer base. The observed delay precedes dispatch and exceeds the 100 µs slack. This does not isolate host descheduling from guest timer delivery. The uncached control also exhibited 67.470 ms from wakeup to dispatch in the slowest line PREPARE.

Keep timer migration, the absolute guard and warning thresholds unchanged. Compare a housekeeping caller with a DSP caller on the same physical workload using synchronized timer, IRQ, scheduling and output captures. Avoid moving a recurrent wakeup onto CPU 3 without measuring the cost to DSP.

## Boot checks and remaining gates

Both the default `sh tests/qemu-smoke.sh` with the appended image and the raw zImage with a separate `--dtb` passed. Combining the already appended image with an additional `--dtb` hit the 60-second timeout twice after display initialization. The latter call bypasses the default image split. Keep the successful input pairs distinct. Neither boot success nor the absence of an RCU diagnostic is a recovery demonstration.

| Review area | Verified here | Required before promotion |
| --- | --- | --- |
| Baseline and recovery | Image identity, address separation, ABI, boot milestones | Pin a matched baseline and repeated workload. Prove safe return after partial launch and unchanged user data before a device trial. |
| Driver parity | Board clock and DMA wiring, five PCM state transitions, interrupt and work placement | Verify hardware progress on all five streams, physical panel, strip, filter, DIN MIDI, recording, reload and shutdown. |
| Restart stability | Confirmed stop guard, descriptor lifetime, independent control and fallback results | Explain the filter-return maximum. Test delayed IRQs, long laps, suspend, close/reopen, mixed rings and concurrent controls. Never shorten the hardware drain from an emulator result. |
| Sustained audio and DSP | Timed control phases and counter deltas | Match sample rate, block size, effects, polyphony, media and project. Capture output independently and measure worst callback duration, deadline margin, XRUNs, FIFO faults, cyclic restart counts, temperature and drift through long load runs. Require continuous output. |
| Competing peripherals | SPI3, SPI5 and auxiliary UART paths no longer request SDMA in the test DT. SPI1 retains DMA. | Repeat with USB-A storage, display, Ethernet, MIDI and panel traffic. Separately qualify USB-B, filesystem writes and accelerated display. |
| Release | Source reproducibility and automated gates for this build | Keep all proposals in draft until the hardware data, rollback and release matrix are reviewed. Preserve normal clocks, DSP quality and RT limits. |

The [driver matrix](DEV-GROUP-ROADMAP.md) and [engineering roadmap](ROADMAP.md) remain the references for device coverage. This review supplies source and emulation evidence for the current experiments. Earlier hardware certifications apply to their recorded revisions.
