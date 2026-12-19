# SP-16 sustained audio, timer and thermal review

19 December 2026 · Linux 6.12.120 · follow-up to the [restart and IRQ review](AUDIO-RESTART-REVIEW.md)

**Keep the changes in draft.** Reusing the DMA ring helped the worst five-stream restart on CPU 3 in the interleaved trial. The same comparison on CPU 2 worsened the maximum. The faster steady-state PCM code has a shorter measured instruction path. The hardware gates for audio continuity, sustainable DSP load, sensor validity and power remain open.

## What changed

Start with main `dbe71075` and the 20 code proposals in the earlier [proposal index](AUDIO-RESTART-REVIEW.md#proposal-index), tree `5865977d`. Apply only each additional kernel patch relative to its parent. Append 0039, 0040, 0041 and 0042 to the series in that order. The test and diagnostic branches are separate. All 24 source heads were checked against the remote and replayed into a second index.

| Draft | Head | Parent | Purpose |
| --- | --- | --- | --- |
| [#65](https://github.com/labestiaroot/newkernel/pull/65) | `6eaefb07` | main | Return runtime PM references on failed temperature reads and invalid sensor data. Reject invalid trips before resuming. Correct probe failure cleanup. |
| [#66](https://github.com/labestiaroot/newkernel/pull/66) | `a4837e4d` | #40 | Move byte geometry to cyclic setup and skip empty poll and async notifications. |
| [#67](https://github.com/labestiaroot/newkernel/pull/67) | `add15332` | main | Exercise the temperature, mode and trip callbacks and probe cleanup using simulated register and power operations. |
| [#68](https://github.com/labestiaroot/newkernel/pull/68) | `5073bc9f` | #61 | Try a caller-local timer for a retained SSI ring. Disabled by default. |
| [#69](https://github.com/labestiaroot/newkernel/pull/69) | `c6ce17fc` | main | Check ALSA wakeups in an ARM guest and exercise the DMA PCM functions with a mock channel. |
| [#70](https://github.com/labestiaroot/newkernel/pull/70) | `816d4855` | #66 | Validate the current frame width and use the current buffer length in the fast pointer calculation. |
| [#71](https://github.com/labestiaroot/newkernel/pull/71) | `54d655fe` | main | Standalone thermal snapshot for live or captured sysfs. No boot or background work. |
| [#72](https://github.com/labestiaroot/newkernel/pull/72) | `c1715652` | #71 | Verify trip margins and reject unavailable, ambiguous and malformed samples. |

## Kernel map and build checks

| Check | Final combined result |
| --- | --- |
| Source tree | `35e22fb6051a46a7c6e22c7fd9d8ab4937b895c1`, 32 patches. This identifies the local Git tree. Each proposal has its own branch. |
| ARM zImage with appended DTB | 9,130,374 bytes, SHA-256 `7997aeb04f672f58b9f2fe022adce29f060fb21a038165b84535787f5d5d21af` |
| System.map | 77,997 entries, SHA-256 `b796bd81af06fdf1cf697ba940dda85f8e95bca173e6a68980d0b2babbbb4756`. The filtered symbol list from nm matched. |
| Linked code | 1,962 archive members in order. All object executable sections matched their versions with line information. Relinking those objects reproduced all executable sections and the filtered symbol map. |
| Coverage | 4,963 inputs, 2,503,151 lines, 470,602 with instruction attribution. The driver subset contains 1,096 inputs, 799,174 lines and 200,511 attributed lines. This is a mechanical inventory. Manual review focused on the paths below. |
| Layout | Linear image and BSS end at `0x113ce9e0`. The default stage begins at `0x12000000` and the appended image ends at `0x128b5186`. The gap before staging is 12,785,184 bytes. |
| Effective build | 73 configuration, device tree and linked symbol checks. The independently compiled DTB matched. The configuration and DTB stayed the same across the pointer comparison. ROM SDMA scripts only. |
| Checks | 177 tests passed with the combined artifacts. Both modules passed the stock ABI check. The trampoline was 388 bytes. The loader still emitted the executable-stack warning. Default QEMU smoke passed. Full release certification and physical operation remain outstanding. |

A second local export layered the QA and snapshot files from #63, #67, #69, #71 and #72 over the 24-proposal tree. The resulting Git tree was `c313e6b7f39903625244e2e6bca4b66039733ccc`. Its kernel, initramfs, loader and stub were unchanged. With the linked artifacts present, all 186 tests passed. Separate native and ARM32 DMA checks and all nine thermal cases ran against the actual patched Linux sources. The extra QA branches and thermal tool do not ship in the tested image.

A clean extraction of the pinned 6.12.120 archive and application of the 32 patches reproduced the source used by the incremental combined build. Of 86,750 file and symlink entries, the only difference was the patch bookkeeping stamp. The fresh DTB matched byte for byte, as did the effective configuration after normalizing the path of the initramfs. The rebuilt initramfs root payload files matched. The fresh replay stopped before zImage compilation. The image and map above belong to the combined incremental build.

The linked function addresses include `sdma_int_handler` at `805cb3e0`, `sdma_channel_terminate_work` at `805c95f4`, `dmaengine_pcm_dma_complete` at `808ace08`, `snd_dmaengine_pcm_pointer` at `808ace30`, `fsl_ssi_isr` at `80909640`, `hrtimer_interrupt` at `801c41c8` and `imx_get_temp` at `80816458`. The direct-call check found no divide, allocation, logging or delay calls in the SDMA IRQ, PCM completion, SSI ISR or SDMA channel-zero starter. Indirect calls and interrupt contention still matter.

## Steady-state PCM work

* In `sound/core/pcm_dmaengine.c`, the transfer setup records the same byte counts passed to cyclic DMA. The callback increments the software pointer and wraps before notifying ALSA. The linked completion routine fell from 13 ARM instructions to 10, removing two multiplies. The no-residue API still observes the updated pointer.
* In `sound/core/pcm_lib.c`, the blocking read or write branch still uses `twake` and `tsleep`. The poll branch checks `avail_min` before `wq_has_sleeper`. The ARM code retains the barrier paired with `poll_wait` in `include/linux/poll.h`. The existing stream lock, error handling and timer notification remain. The SIGIO path samples the async pointer once and skips the null case.
* The first #70 version used stale geometry when the test changed the ring length or format and returned an active prior cookie before the next submission. The revised code accepts a saved shift only if it still represents the live width. It calculates byte bounds from the current frame count. This removes an assumption about the caller. The test forces the status response, so it does not establish that real hardware produces that sequence.
* With #69, the native and ARM32 suites each checked 15 geometries, 46 submit attempts, 274 callbacks and 11,760 position and delay results. The old proposal failed the added test. The corrected version passed, including packed formats, pause, no submitted descriptor, out-of-range residue, failures and wraparound.
* A separate test-only kernel on tree `f731760f` added only `CONFIG_SND_DUMMY=y`. Blocking capture, poll after a no-waiter interval, SIGIO enable and disable and restart passed. One run returned 3,921 and 5,627 frames for thresholds of 3,200 and 4,800, with four notifications per stage. The harness rejected a kernel without the card and a deliberately suppressed async notification. The dummy card is absent in the target configuration. This covers ALSA core behavior independently of physical DMA.

### Measured pointer path

Compare the tree through #68 (`2be17fdc`, image `4cbfaa1f4562`) with the corrected #70 tree. The guest controlled five PCMs, line capture and filter return for 90 restarts per mode plus initialization. Each status check read all running streams. With ring retention enabled, QEMU traced only the address interval of the linked pointer function, with direct block chaining disabled. Each traced ARM word was verified against the relevant disassembly.

| Image | Calls | Translated blocks per call | ARM instruction slots along the observed path | Whole function words |
| --- | ---: | ---: | ---: | ---: |
| Through #68 | 637 | 7 | 60 | 70 |
| Including #70 | 637 | 6 | 50 | 71 |

These counts include predicated slots and exclude callees. All 637 calls in each run followed the same block sequence for that build. The trigger grew by eight ARM words in the object comparison. This shifts some cost to start. The counts do not measure cycles, cache misses, watts or extra voices. No time taken with instruction tracing enabled is used in the latency comparison.

## Restart tails and where the work ran

Four virtual CPUs on QEMU 7.2.22 TCG, 44.1 kHz, 64 frames per period, two periods unless indicated. The selected CPU ran the control thread. The DT retained `nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs workqueue.unbound_cpus=0-2` and all three SSI watermarks stayed at 4. Volatile I2C responders acknowledged transactions. No physical codecs, storage, signal, DSP graph or actual audio transfer were present. The host was shared and its load changed during the runs.

The guest measured DROP, PREPARE, two writes of silence per playback endpoint and explicit START with CLOCK_MONOTONIC. Capture alone needed no writes. Automatic start was disabled. A subsequent status query required RUNNING for each active PCM and was excluded from restart time. The 1.451 ms period is a streaming budget. A restart spans control operations and cannot establish the streaming deadline.

### Interleaved comparison on the final tree

A is the default retirement path, B enables `imx_sdma.ssi_ring_cache=1`. The local timer was off. CPU 3 ran ABBA BAAB and CPU 2 ran BAAB. Each boot gave 90 samples per mode. The table shows **maximum / nearest-rank p99 in ms** from pooled individual samples. No tracing ran during these measurements.

| Caller | Ring | Samples per mode | Five streams | Line capture | Filter return |
| --- | --- | ---: | ---: | ---: | ---: |
| CPU 3 | Retire | 360 | 77.375 / 59.487 | 45.856 / 35.829 | 42.261 / 36.305 |
| CPU 3 | Reuse | 360 | 26.246 / 20.233 | 22.609 / 13.956 | 17.222 / 14.258 |
| CPU 2 | Retire | 180 | 27.387 / 26.850 | 18.154 / 14.047 | 16.692 / 14.556 |
| CPU 2 | Reuse | 180 | 29.216 / 25.608 | 13.082 / 11.338 | 12.406 / 10.943 |

On CPU 3, DROP consumed 54.313 ms of the slowest default group restart. With reuse the worst group split was 11.058 ms DROP, 11.683 ms PREPARE, 0.453 ms prime and 3.052 ms START. CPU 3 timer events rose from 59 in 16.81 s to 354 in 9.82 s. On CPU 2 the worst group PREPARE with reuse took 28.334 ms. CPU 3 timer events were 0 versus 10 across those CPU 2 batches. Keep these observations separate from the earlier unpaired default boots on the same image, whose worst group restart was 143.002 ms.

In a separate workqueue trace, 637 SDMA termination starts and ends split 210, 213, 214, 0 by CPU in the default run. With reuse there were zero in the same trace interval. Both four-CPU traces reported zero overruns and dropped events. The corresponding five-stream maxima were 130.673 and 21.381 ms. Each traced run contained 90 samples per mode. The workqueue traces also saw three new hrtimer hangs, all outside CPU 3.

### Reconfiguration and fallback

The [#63 harness](https://github.com/labestiaroot/newkernel/pull/63) at `e5177c58` ran with `--restarts 100 --reopen --check-workqueue`, once per setting, adding `--ring-cache` for the second boot. Between stages the guest closes and reopens all five PCMs at the next geometry. Both runs completed. Values are **maximum / p99 in ms** per stage. Counts cover the trace windows only.

| Periods | Retire | Reuse enabled | SDMA starts with retire / reuse enabled |
| --- | ---: | ---: | ---: |
| 2 | 80.072 / 75.739 | 23.703 / 20.269 | 500 / 0 |
| 4 | 159.643 / 124.320 | 93.239 / 74.827 | 500 / 500 |
| 2 again | 131.537 / 100.991 | 24.757 / 20.158 | 500 / 0 |

All 2,000 retirement starts ran on CPUs 0–2. Both four-period stages took the same fallback. Their timing difference illustrates run-to-run variability. The two-period change cannot be credited for that difference.

### Local timer experiment

In `drivers/dma/imx-sdma.c`, the retained ring path in `sdma_channel_synchronize` keeps a one millisecond absolute deadline from a confirmed stop, 100 µs slack, the early wake recheck and `synchronize_irq`. Only the optional placement changes. The worker keeps its ordinary unpinned wait. Review `kernel/time/hrtimer.c` target selection and `kernel/sched/core.c` housekeeping selection together. An isolated caller can otherwise wake from a remote timer.

The same CPU 3 comparison on two images gave different answers. Both use ring reuse. Entries are **maximum / p99 in ms**, with no tracing.

| Build | Timer | Samples per mode | Five streams | Line | Return | CPU 3 timer events |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Through #68 | Normal | 360 | 19.928 / 18.950 | 22.149 / 14.433 | 24.650 / 14.363 | 371 |
| Through #68 | Local | 360 | 22.956 / 20.023 | 17.797 / 10.191 | 13.563 / 10.585 | 1,138 |
| Including #70 | Normal | 180 | 23.807 / 18.274 | 16.157 / 12.704 | 11.596 / 11.417 | 164 |
| Including #70 | Local | 180 | 17.723 / 13.114 | 11.757 / 10.186 | 14.247 / 8.580 | 569 |

* On the earlier tree, two CPU 2 boots per setting gave group maxima of 20.559 and 19.825 ms. The return maximum rose from 11.777 to 14.025 ms. Four extra detailed CPU 3 traces showed a CPU 0 wakeup timer expiry in all six selected normal PREPARE windows and CPU 3 in all six local windows. These are time and event associations since pointer values were masked. One local line restart then waited 10.322 ms from wakeup until scheduled.
* Instruction-counted CPU 3 replay on the earlier tree gave a 104.889 ms local return maximum, 104.448 ms in PREPARE, versus 10.134 ms normally, 90 samples per setting. That outlier did not recur in the final pair of replays per setting. A disposable 100 MHz guest timer model on the final build reversed the group comparison again, 13.643 ms normal versus 31.314 ms local at 180 samples each. Neither change in virtual time is a board clock recommendation.
* Across three batches of 14 boots each, 11,340 measured restarts completed. The 42 timer windows recorded seven new high-resolution timer hangs, zero on CPU 3. Three came from the workqueue trace pair. No RCU stall was reported in these guest logs. The earlier 665 ms report is still open. Absence in these windows cannot rule out a rare stall.

Leave both experimental switches off. The opposite changes in tail latency, extra CPU 3 interrupts and virtual-clock sensitivity rule out a default change on this evidence.

## Power and heat

The final configuration still has `CONFIG_IMX_THERMAL=y`, the step-wise governor, no CPU frequency scaling and no CPU idle driver. The CPU runs at its inherited clock. A nominal frequency in the board description does not prove the running clock. The board design retains the fixed-rail arrangement and the existing workaround for the i.MX6 WAIT and Ethernet clock problem. This pass changed no rail, clock, sleep state, polling interval or trip value. Do not count a passive trip as demonstrated CPU throttling. There is no CPU frequency policy on this build.

In `drivers/thermal/imx_thermal.c` the enabled zone keeps the sensor clock available for alarm measurement. The sensor is configured for approximately 10 Hz. Thermal framework delays are 2,000 ms normally and 1,000 ms for passive cooling. The initial passive and critical trips are derived from the grade maximum minus 10 and 5 °C respectively. Use the actual trip values for evaluation.

* In `imx_get_temp`, a failed register read now returns its error before converting the reading. Both this case and a sample without the valid bit release the sampling PM reference. Invalid data still returns `-EAGAIN`. A rejected passive trip no longer resumes the device. The normal alarm switch between passive and critical and IRQ re-enable behavior remain.
* A failed `pm_runtime_resume_and_get` already undoes its reference. Probe then unregisters the zone without another put. A failed zone enable drops the probe reference. On an IRQ request failure the enabled zone holds an additional reference through `imx_change_mode`. The normal unregister path in `drivers/thermal/thermal_core.c` removes the zone without calling change-mode to disable it. Check both references separately.
* The #67 host experiment failed on the original unfinished sample, read error and rejected trip. All five callback cases passed with #65 applied, including 64 successive unfinished samples, a failed resume, rising and falling alarms and a valid trip update. Four more cases compiled the unchanged probe tail from runtime PM activation. Initial resume failure, an injected zone enable failure, IRQ registration failure and successful enable then disable all passed. The original driver also failed the resume and IRQ cleanup cases. The nine tests use simulated register, thermal core and PM operations. They exclude earlier hardware setup and asynchronous races.
* The framework may disable a failing zone after repeated hard errors. Check that the zone remains enabled and continues to deliver valid readings. Missing monitoring is a failed qualification. No reduction in board temperature or current can be inferred from balanced references.

The [snapshot utility](https://github.com/labestiaroot/newkernel/blob/54d655fe5a7bec3fde53a80cae9c936014da0bc9/tools/sp16-thermal-snapshot.sh) runs on demand outside the audio path. It reads live sysfs or a supplied capture root. It prints signed margins in millidegrees Celsius and counts passive bindings. Exit 0 means below passive at that instant, 1 indicates a crossed threshold and 2 means the sample is unavailable or invalid. This is a single reading through the normal driver interface. No sampling loop runs at boot. Nine behavioral tests passed under Linux sh and ARM BusyBox ash, including ambiguous attributes, invalid readings and duplicate zones. The guest rejected missing calibration data at probe and the utility returned 2. A real alarm transition, cooling response and thermal soak remain unverified.

## Remaining checks before landing

| Area | Status and next measurement |
| --- | --- |
| PCM deadlines and DSP | Hold the audio format, effects and project constant. Sweep DSP load under playback, capture, MIDI, storage and UI activity. Record worst and p99 callback duration, minimum queued frames, XRUNs, SSI errors, DMA restart deltas and independently captured discontinuities. Do not raise polyphony based on the instruction count. |
| Restart and IRQ distribution | Repeat traced and untraced controls on the same board. Verify effective IRQ masks and worker CPUs. Reject cleanup on CPU 3. Preserve the full drain and IRQ barrier. Check the worst DROP, PREPARE and first valid output after START under load, including repeated close and reopen. |
| Timer and RCU | Correlate same-boot timer deltas, scheduler wakeups, IRQ activity and serial or retained kernel messages. Separate existing boot peaks from new hangs during playback. Keep the earlier long restart, RCU stall and timer warnings open until their causes are isolated on the target. |
| Power and temperature | Record ambient conditions, actual clock, power draw, zone mode, trips and bindings at idle and throughout the same sustained load. Reject invalid sensor data, a disabled zone or a reached trip. Compare usable DSP throughput at the same thermal conditions and audio quality. A short run cannot establish thermal equilibrium. |
| Broader driver review | Keep the earlier board, panel, storage, startup and shutdown checks open. Confirm safe handover and failure handling independently. The linked inventory cannot certify every driver or substitute for hardware operation. |

The review branch contains the findings. The kernel, diagnostic and test changes remain on their individual PR branches. No merge to main, firmware installation, persistent device change or release was performed.
