# Audio driver merge and timer review, 19 December 2026

**Ready for code review. Hold the merge.** Keep ring retention, caller-local timers, forced CPU 1 IRQ routing and strict FIFO prefill opt-in. Nothing here qualifies physical audio continuity, sustainable DSP load, power consumption, or thermal headroom.

This review supersedes the integration order in the [restart review](AUDIO-RESTART-REVIEW.md) and [sustained audio review](AUDIO-SUSTAIN-REVIEW.md). Their results remain tied to the builds named there.

## Rehearsal

The combined build of 32 code, QA and tools PRs uses Linux 6.12.120 on main `849806e5`. [Final CI](https://github.com/labestiaroot/newkernel/actions/runs/50522347405) uses commit `09de4b0b`, tree `f61cd84c30000f1ec671c55fcc54f99f1b2cb64f`. #64 carries these notes separately. The integration branches are verification builds only. Keep every PR on hold.

Two earlier CI builds passed artifact certification and QEMU smoke. [Idle dynticks](https://github.com/labestiaroot/newkernel/actions/runs/50519127997) used tree `cf2b815b`, base `61d67abd` and #40 at `3eecc119`. [GPU gating](https://github.com/labestiaroot/newkernel/actions/runs/50521440689) added #36 from main with the refreshed #40, tree `78477ee4`. The difference from the latter to the final build is patch 0019 and the two optional shutdown test files.

* Use the rows below in numerical order for a three-way rehearsal, retaining parent ancestry. Each row combined locally without a manual edit. The resulting series applied all 38 patches at zero fuzz. Earlier layouts collided at the end of the series and moving 0029 ahead of 0025 failed on cyclic validation. Keep those dependencies even when cherry-picking.
* #40 retains the SPI CS-per-word, MMDC and PU patches. Place 0019 ahead of 0021. #65 has its own insertion point. #48 stages the IRQ tool alongside the keeper and splash. The optional route runs after the stage 3 mount check, before app and plain startup diverge. The boot flag is absent by default.
* For squash merges, refresh each dependent branch against its landed parent and retarget it before review. Re-run tests on the actual resulting commit. The tree below includes experiments that can be held back independently.
* The repository auto-merge workflow honors `do-not-merge`. Retain it pending an explicit decision, including after retargeting. Readiness here means the code is available for review.

## Follow the seven timer events

Recomputed all 42 paired windows from the prior three batches, covering 11,340 guest restarts. Four new hangs were on CPU 0, one on CPU 1, two on CPU 2 and none on CPU 3. All windows passed the revised #59 checks. The caller CPU and the CPU reporting the timer event can differ.

| Original condition | Timer CPU | Count | What the peak establishes |
|---|---:|---:|---|
| Retained, local timer, CPU 3 caller | 2 | 1 | New 60.307 ms peak |
| Retirement, CPU 2 caller | 2 | 1 | New 26.426 ms peak, matching a warning inside the window |
| Retained, CPU 3 workqueue trace | 0 | 2 | New 32.312 ms maximum, other duration unknown |
| Retirement, CPU 3 workqueue trace | 1 | 1 | Unchanged 42.444 ms boot peak |
| Retained, CPU 3, normal timer | 0 | 1 | Unchanged 60.861 ms boot peak |
| Retained, CPU 3, alternate virtual clock | 0 | 1 | Unchanged 45.766 ms boot peak |

In five of these six windows the first console warning predated the window. The three unchanged peaks give no individual durations. The old worst 29.216 ms retained five-stream restart on CPU 2 spent 28.334 ms in PREPARE, in a window with **zero** new hangs. A count in the retirement window cannot explain that separate sample.

The interrupt in `kernel/time/hrtimer.c` increments events once, then retries failed next-event programming up to three times. The third failure increments hangs, updates the boot high-water mark if larger, and forces reprogramming with a delay capped at 100 ms. Only the first warning is printed. This counter measures exhausted reprogramming attempts. Record audio xruns independently. In `kernel/time/clockevents.c` an already elapsed deadline can fail before reaching the driver. In `arch/arm/kernel/smp_twd.c` the private timer's next-event hook writes the count and enables the timer, returning success. Trace overhead, long callbacks and descheduling of a virtual CPU can all contribute. No guard, warning or timeout was relaxed.

## CPU 2 replay

Control image `7997aeb04f672f58b9f2fe022adce29f060fb21a038165b84535787f5d5d21af`, the earlier full-dynticks build. Four virtual Cortex-A9 CPUs in QEMU TCG. The controller was pinned to CPU 2, with no local-timer override. Each boot ran 90 five-stream, 90 line and 90 filter-return restarts. The virtual I2C responders only acknowledged transactions. There was no DSP graph or physical sample transfer.

Sixteen untraced boots interleaved retirement A, retained B, retirement with a guest-only 100 MHz timer declaration C and retained with that declaration D. The order was ACDB, BDCA, CABD, DBAC. Host load changed during the run. Timings cover DROP through the final START with STATUS checked separately. Values are nearest-rank p99 / maximum in ms from 360 individual observations per cell.

| Condition | Five streams | Line | Return | New hangs |
|---|---:|---:|---:|---:|
| A | 34.452 / 255.159 | 10.278 / 13.819 | 11.066 / 25.959 | 2 |
| B | 15.741 / 20.295 | 9.612 / 12.617 | 10.507 / 18.629 | 3 |
| C | 51.554 / 75.534 | 15.006 / 46.081 | 8.857 / 23.424 | 2 |
| D | 11.434 / 26.326 | 6.330 / 13.050 | 6.795 / 11.346 | 1 |

The worst A sample split into 72.585 ms DROP, 181.679 ms PREPARE, 0.223 ms prime and 0.672 ms START. The worst B sample spent only 9.188 ms in PREPARE. The sign of the earlier CPU 2 maximum regression reversed on the same image. Eight new timer hangs across the 4,320 restarts, five on CPU 0 and three on CPU 2. No RCU stall reported in these logs. Keep the earlier 665 ms restart and RCU report open. These controls do not justify changing the physical timer clock or the default cache setting.

## Where CPU 2 waited

Four additional boots with scheduler, timer, IRQ and workqueue tracing ran in BAAB order. No per-CPU overrun or dropped trace event. The 1,274 worker starts split 27, 23, 1,224 and 0 across CPUs 0–3. The cache runs had none in the measured interval. There was one new CPU 2 hang on the second retirement run with an unchanged boot peak. Tracing changes timing.

* In the first retained run, the 14.429 ms five-stream PREPARE armed a timer with a latest expiry of 4.880187 s. CPU 2 took the private timer IRQ at 4.890097 s. The task woke at 4.890206 s and ran at 4.893116 s. This puts about 9.91 ms before timer delivery beyond the requested range and another 2.91 ms between wake and execution.
* In the second retained run, a 43.980 ms line PREPARE armed its timer at 6.137357 s. CPU 2 entered the timer IRQ at 6.143479 s, reached the wake callback at 6.159272 s, woke the task at 6.159338 s and left the IRQ at 6.180959 s. The task ran at 6.181143 s. Nearly all the 21.805 ms wake-to-run interval was inside the IRQ. That window recorded zero new hangs.
* Timer pointers were masked. The ordering and task IDs support a timing association. They cannot distinguish virtual CPU descheduling from all guest-side delays or identify a specific physical fault. Shortening the one-millisecond DMA drain would leave the observed late dispatch unexplained.

## Driver changes and remaining risks

* In #46, `sdma_int_handler` completes and replaces the active descriptor under the channel lock. The old early cookie check could see a running transfer and then report its successor's status. Check active ownership first under that same lock. For a miss, recheck completion and keep the existing zero-residue snapshot when the queue has no match. Queries without a state buffer stay lockless. Completed queries with a state buffer now take the lock. Check contention under actual duplex IRQ load.
* In #76, ownership and event masks are controller-wide. A different channel could change the same word between a read and a write. Protect the read-modify-write sections with a separate per-engine lock, without holding it over context loading, polling or the period callback. Repeated identical ownership setup uses three reads and zero writes, down from three reads and three writes in the register simulation. Measure the added IRQ-disabled sections on real silicon.
* #69 exercised the actual functions with simulated APIs on native Linux and ARM32. The earlier driver failed two injected completion handoffs, including rollover, and lost peer bits in all five routing collisions. The updated code passed 22 status queries, all override combinations, channel 31 preservation and software completion checks. The PCM harness also passed 15 cases, 46 submissions, 274 callbacks and 11,760 pointer checks per architecture. #67 passed nine thermal cases. These fixtures do not reproduce electrical behavior.
* #31 changed the base to idle dynticks. The resolved configuration retains preemption, 250 Hz, high-resolution timers and RCU boost. Full dynticks, user context tracking and RCU callback offload are absent. The old nohz_full and rcu_nocbs command-line words do not isolate CPU 3 on this build. The full-dynticks rationale in 0036 predates #31. Pair #58 with #60 and verify the effective worker mask. Audit pinned work, per-CPU ticks and watchdog heartbeats separately.
* #29 put the front panel on PIO. Check CPU time and SSI service gaps with panel activity, MIDI, touch, Ethernet and USB together. #33 switches off DDR automatic power saving and makes the PMU available for counting without hardware sampling IRQs. Recheck idle and sustained temperature and power on this baseline. CPU frequency scaling and CPU idle are disabled. A passive trip alone does not establish throttling.


## Source checks

The fast suite passed 174 tests before #36 and 179 on the GPU revision, including resolution against the pinned source. The independent preprocessor and device-tree compiler matched Kbuild and the CI artifacts at 43,255 and 43,568 bytes respectively. The device-tree compiler also reports existing interrupt-provider warnings. The loader ABI check passed and the trampoline fits in 388 bytes. The linker still warns about the loader assembly stack marking. No loader ABI, protection or thermal threshold was changed here.

In the combined sources, inspect the following boundaries when reproducing a tail.

| Linux file | Lines | What to correlate |
|---|---:|---|
| `drivers/dma/imx-sdma.c` | 721–748, 814–849 | Ownership and event mask serialization across channels. The IRQ handler starts at 990. |
| Same driver | 1235–1375, 1666–1682 | Per-stop deadline, worker retirement, retained-ring barrier and final release. |
| Same driver | 2053–2129 | Event setup, status snapshot and pending transfer handoff. |
| `sound/soc/fsl/fsl_ssi.c` | 395–622, 1188–1235, 1632–1652 | IRQ status clear, TX prefill, duplex trigger, stop rollback and coherent counter read. |
| `sound/core/pcm_native.c` | 639–649, 1976–1986 | PREPARE may synchronize STOP before driver preparation, QoS and reset. |
| `drivers/thermal/imx_thermal.c` | 254–369, 541–585, 663–774 | Runtime references, passive trip binding, optional CPU cooling and probe unwind. |
| `kernel/time/hrtimer.c` | 220–235, 1849–1938, 2320–2354 | Timer target, failed next-event attempts and sleeping caller. |
| `kernel/time/clockevents.c` and `arch/arm/kernel/smp_twd.c` | 303–336 and 63–74 | Expired deadlines versus private timer programming. |
| `kernel/workqueue.c` | 7800–7810, 8105–8114 | Initial unbound mask restriction and boot argument parsing. |
| `kernel/watchdog.c` | 675–705, 1248–1249 | The lockup watch uses the timer housekeeping mask. It is independent of the unbound queue mask. |

## Map and driver work per query

The separate full-dynticks comparison uses tree `ab282b82` on `4b7bbce`, with the same driver patches as the combined CI tree. The ARM image with the test userspace was `315fe5d2d56349fe388b65f91b213892708a16bde591ddfac697d17baf130f10`. Regenerating System.map from the ELF matched all 78,003 lines. The archive matched the 1,954 linked objects in order. The ELF binary export matched the decompressed kernel, including the embedded archive. The linear image and BSS ended at physical 0x114ccca0, leaving 11,744,096 bytes before the 0x12000000 compressed staging address. The DTB and appended image fit the staging and reserved memory boundaries.

Using the same five-stream, line and return probe pinned to CPU 3 with retained rings, trace only the address range of `sdma_tx_status` in TCG with block chaining disabled. Compare each translated ARM word to the disassembly and count block visits from function entry through return. The old `7997aeb0` and revised `315fe5d2` images each recorded 1,279 calls. The 637 active queries per image went from 52 to 36 in-function instruction slots and the other 642 went from 44 to 43. This includes conditional instruction slots and excludes callees, time waiting for locks and the effect of memory stalls. Do not infer a DSP percentage or latency from these counts.

The SSI driver reads the status register and clears only the masked bits. The prefill loop runs inside the duplex trigger lock and stops at the first valid TX count, a read error or 100 attempts. Elapsed time for those 100 reads still depends on the bus. An empty result fails only under strict START. Errors roll back the DAI and a failed stop is propagated. Read the per-port prefill and stop counters before and after load. A virtual codec acknowledgement cannot establish that the FIFO filled.

With the step-wise thermal governor selected and CPU frequency scaling disabled, the legacy CPU cooling registration is compiled out. The driver can still advertise a passive trip and bind other cooling devices that actually register. Check the live bindings, sensor readings and alarm path. The test bench supplies no calibrated temperature.

## Idle-dynticks QEMU replay before GPU gating

Image `401e4ea9d99849d8eb94895c5d99962c5a055ff4b4e272e50727bf605a38f229`, CI commit `209beadd`. Use the board boot arguments, an isolated four-core SabreLite guest, a temporary test init, and three virtual I2C responders. No drives or network. CPU 2, 44.1 kHz, two 64-frame periods, no caller-local timer. The kernel reported HZ 250, preemption and high-resolution timers. The unbound mask was 0x7 and the watchdog CPU range was 0–3 in all eight completed control boots. This verifies the explicit worker restriction without relying on full dynticks.

In the live symbol list the private timer handler was at 0x8010de0c, high-resolution timer interrupt at 0x801bf0c8, SDMA worker at 0x805bdea0, SDMA query at 0x805bfa2c and SSI interrupt at 0x808fdf70. They lie between 0x80100000 and 0x80b00000. A separate CPU 3 trace matched the ARM words in the decompressed image. The raw trace repeated block dispatches, including 249 extra entry hits. Collapsing consecutive identical block addresses on these loop-free paths recovered 637 active and 642 other sequences of 36 and 43 slots. Treat this as a cross-check on the paths. The raw hit counts are unsuitable as instruction counts.

The successful untraced order was BAAB ABBA, using A for ordinary retirement and B for retention. Same three cases as the earlier control. Nearest-rank p99 / maximum in ms, 360 samples per cell, high and changing host contention.

| Mode | Five streams | Line | Return | New hangs / window |
|---|---:|---:|---:|---:|
| Retirement | 204.227 / 418.457 | 24.077 / 57.388 | 28.442 / 100.457 | 3 / 19.61 s |
| Retained | 28.518 / 97.444 | 13.174 / 31.948 | 15.366 / 52.825 | 1 / 17.82 s |

The worst retirement split was 167.437 ms DROP, 250.182 ms PREPARE, 0.206 ms prime and 0.632 ms START. The retained maximum occurred at cycle 0 with 68.590 ms PREPARE. The four new hangs were on CPUs 0, 1, 2, 2. No RCU stall in those windows. CPU 3 still handled 233 and 208 timer events respectively. Time windows include setup and teardown. Boot peaks and window counters cannot attribute individual restart tails.

**Two additional boots failed before measuring the last A cell.** In one, codec register sync at address 0x10 returned -110. In the other it was 0x13. The corresponding runtime-PM open failed with -22 and only four or three PCMs opened. These failed boots yielded zero samples. A fresh boot with the same settings eventually completed. Include both failures in the stability assessment.

* Follow `sound/soc/codecs/ak4458.c` lines 801–829 from power-up through register sync and cache-only rollback. A failed resume is recorded by `drivers/base/power/runtime.c` around 455 and causes a later resume error around 777. `sound/soc/soc-component.c` lines 1264–1279 drops the reference and returns the failure. `drivers/i2c/busses/i2c-imx.c` lines 516–541 include a normal completion wait of HZ / 10. The logs cannot identify which I2C wait expired. Reproduce with timestamps at the bus, IRQ and PM boundaries before proposing a timeout change.
* Every one of the 2,184 TX prefill attempts on the eight completed boots exhausted 100 reads. No SDMA interrupt was counted in the snapshots. The I2C responders model neither the codec nor sample movement. Zero FIFO fault counters here cannot establish working audio.

A separate #63 run used `--check-workqueue --reopen --restarts 100` for CPUs 2 and 3, each with the switch off and on. Each boot closed and reopened all five PCMs across 2, 4 and 2 periods. All 1,200 restarts passed the state and placement checks. CPU 2 callers accounted for 3 / 17 / 1,980 / 0 SDMA worker starts on CPUs 0–3. CPU 3 callers accounted for 666 / 666 / 668 / 0. No eligible retained two-period stage queued a termination in its measured interval. Each four-period stage still ran 500. One four-period fallback with the switch enabled reached 104.576 ms on CPU 3. Tracing changes timing and counts exclude work outside those intervals.

## GPU shutdown review after the base changed

Main #36 reactivates the three GPU nodes and enables PU domain gating. In `drivers/pmdomain/imx/gpc.c` on that base, lines 73–124 checked completion only if the optional statistics buffer existed. Even after timeout the callback disabled the supply and counted a completed shutdown. Lines 274–284 allowed probe to continue with no statistics. Existing tests checked the order in the patch, leaving the error paths unexercised.

#77 makes the board flag independent of statistics and returns a failed setup, request or poll before supply release. A real timeout increments its counter when available. The successful sequence, timeout, untagged-domain policy and voltage settings are unchanged. At `drivers/pmdomain/core.c` lines 924–930 a failed callback increments the rejection count and leaves the logical domain on. Do not assume that a previously requested hardware transition cannot finish late. Check delayed isolation, subsequent wakeup, failed regulator disable after isolation, ramp and power-up errors, repeated suspend and resume, and concurrent audio. Keep hardware deployment on hold.

#78 compiles the power-off callback into an isolated register model. On native Linux and ARM32 QEMU, two runs each, the prior callback failed 11 of 13 checks with 11 premature disables and five false off counts per run. #77 passed all 13 in every run. The harness sets the domain flag directly. It does not test device-tree probe, regulator failure after a confirmed transition, or electrical behavior.

## Final combined image

[CI 50522347405](https://github.com/labestiaroot/newkernel/actions/runs/50522347405) passed the ARM kernel, loader, both sanitizer jobs, artifact certification, QEMU smoke and gate. The dispatched workflow skips repository tests. Locally all 179 tests passed, along with clean-room, link and version checks. The 38 patches replayed without fuzz on the pinned 6.12.120 archive. Of 27 touched paths, only the GPC driver differed from the previous rehearsal. The optional SDMA and shutdown harnesses passed on the freshly patched sources in both native Linux and ARM32 QEMU.

Appended image SHA-256 `3da9e49009ae9cab0db004f6fc5dfeb6a5168b4aef297992f1efb860aa451b48`. Its 43,568-byte DTB matches the independent build. The eight completed CPU 2 control boots followed BAAB ABBA again. Same setup as above, 360 individual observations per cell, p99 / maximum in ms. Compare within this batch. The host was shared and load varied across boots.

| Mode | Five streams | Line | Return | New hangs / window |
|---|---:|---:|---:|---:|
| Retirement | 75.629 / 80.211 | 10.338 / 13.813 | 12.653 / 27.055 | 0 / 10.50 s |
| Retained | 11.978 / 13.469 | 7.526 / 8.400 | 8.363 / 9.049 | 1 / 6.87 s |

New timer hangs by CPU 0–3 were 1 / 0 / 0 / 0. No RCU stall was reported during the eight completed boots. The same workqueue and watchdog masks applied. TX prefill exhausted the read budget on 2,184 of 2,184 attempts. The emulation cannot exercise physical DMA service or validate continuity.

The four #63 reopen boots on this image passed 1,200 more five-stream restarts with 4,000 SDMA worker starts. Counts by CPU 0–3 were 690 / 692 / 2,618 / 0. The longest traced restart was 59.247 ms on CPU 3, stage 2, with retention enabled. The four-period middle stage always uses ordinary retirement. Continue to test the worst case even if a percentile improves.

The five-stream medians were 7.079 and 6.104 ms respectively. All four largest ordinary observations came from just two boots. The other two ordinary boots peaked at 10.525 and 12.954 ms. PREPARE accounted for 79.263 ms of the worst five-stream restart with ordinary retirement and 11.839 ms of the worst with retention. The one new CPU 0 hang set a 21.485 ms boot peak during the final retained window. The counter window includes setup and teardown. It does not tie that event to any particular restart.

The guest reported zero SDMA IRQs. Thermal and PMIC probes failed in all eight logs. Two also reported timeouts probing all three GPU nodes. One set of these console messages intervened between the last SSI counter heading and its values. Reading those fields separately confirms 91 attempts on each of three ports per boot, with no reported read or stop errors. Keep power, cooling, FIFO service and GPU wakeup open for hardware checks.

The final live map spans 0x80100000 to 0x80b00000 for kernel text. It places the high-resolution timer IRQ at 0x801bf0c8, SDMA termination at 0x805bdea0, status at 0x805bfa2c, SDMA IRQ at 0x805bfcf0, DMA PCM pointer at 0x808a1e70 and SSI IRQ at 0x808fe680. A separate CPU 3 single-threaded TCG run matched the translated words to the decompressed image. The raw dispatch count failed the expected entry count with 1,601 hits including 322 consecutive repeats. Removing adjacent identical dispatches on the two loop-free paths recovers 637 active sequences of 36 instruction slots and 642 others of 43. Exclude this run from latency comparisons.

### Probe ordering and timer interpretation

This image requested CPUs 0–2 for SDMA and all three SSIs. The effective target was CPU 0 in all eight boots, with FIFO priority 50 on each IRQ thread. A mask that permits three CPUs does not spread the service load over them. No IRQ throughput test is possible with idle DMA. The watchdog and the CPU 3 timer remain active even when unbound cleanup stays elsewhere.

In Linux 6.12.120, `include/linux/hrtimer_defs.h` lines 114–117 use 32 bits for events and the maximum hang time, and 16 bits for retries and hangs. The four separate reads in `kernel/time/timer_list.c` lines 135–138 can span an interrupt. Use short windows. A decrease, new peak with zero new hangs, fewer than three retries per hang, or more than two retries per event plus one per hang requires recapture. A pair of valid endpoint values cannot exclude a full counter wrap. At `kernel/time/hrtimer.c` lines 1925–1937 the comparison and stored peak narrow the nanosecond value to 32 bits, while the first warning uses the full duration. Do not reconstruct a multi-second stall from this peak.

In the final GPC source, lines 147–195 return regulator enable failures, but clock preparation and request writes go unchecked. A failed power-up poll still logs, updates the optional on statistics and returns success. Lines 301–309 discard the initial power-on result before registering the domain. Lines 198–216 expose an unsynchronized statistics snapshot. Cross-check the counters with actual transitions, especially on ARM32. #77 covers the shutdown direction. Treat wakeup and initial probe failures as separate release blockers. Verify clock unwind and supply reference balance for a failed request and a late completion before changing the sequence.

The GPU probe messages appeared on the same two ordinary boots that accounted for the four highest samples. The kernel can issue that error before calling the GPU driver. In `drivers/base/platform.c` lines 1367–1378 the platform bus attaches the power domain first. In `drivers/pmdomain/core.c` lines 2973–2981 a missing provider reaches the deferred-probe state check. With modules enabled, `drivers/base/dd.c` lines 260–318 and 365–368 give deferred devices a retry after a default ten seconds. A missing provider then can return -110. This is independent of the GPC shutdown timeout.

A separate read-only guest boot with no PCM test captured the dependency chain in debugfs. The PFUZE100 probe rejected the chip ID. The VDDPU regulator was waiting for SW1C, the PU provider was waiting for VDDPU, and all three GPUs were deferred. At about 11.99 seconds the kernel explicitly reported deferred probe timeout on each GPU. The subsequent domain summary listed only ARM. See the board DTS lines 447–495 and 779–796. This guest never exercised a PU shutdown or wake. Its late messages are evidence of unresolved suppliers in the model. They do not establish that a GPU power transition delayed audio.

### CPU 2 after deferred probing

The same final image ran eight more untraced boots in ABBA BAAB order. The probe waited 14 guest seconds before the first timer snapshot, without changing a driver or a timeout. The host was shared, with one-minute load averages of 37.5 to 51.0 at launch. Each cell again covers 360 restarts and reports p99 / maximum in ms. Keep this batch separate from the earlier boots.

| Mode | Five streams | Line | Return | New hangs / window |
|---|---:|---:|---:|---:|
| Retirement | 84.129 / 170.244 | 22.662 / 34.314 | 16.452 / 32.515 | 5 / 15.73 s |
| Retained | 22.887 / 32.549 | 12.191 / 15.216 | 11.831 / 14.518 | 2 / 12.04 s |

The five-stream medians were 10.768 ms with ordinary retirement and 7.183 ms with retention. The worst ordinary restart spent 128.593 ms in DROP, 33.568 ms in PREPARE, 1.443 ms in prime and 6.640 ms in START. The worst retained restart spent 0.152, 31.720, 0.203 and 0.474 ms respectively. New hangs on CPUs 0–3 were 3 / 2 / 2 / 0. None of these boots reported an RCU stall.

All three GPU timeout messages preceded the measurement window on every boot. A separate ordinary restart still reached 143.496 ms, including 142.396 ms in PREPARE. Overlap with the probe messages is unnecessary for long restarts here. The host scheduling contribution remains unknown.

These seven additional hangs are distinct from the seven in the original 42 windows. Only two raised boot peaks, to 37.726 ms on CPU 2 and 32.887 ms on CPU 1. CPU 3 recorded 194 and 292 timer events in the ordinary and retained windows respectively, versus 144 and 76 in the first batch. The direction changed across batches. Keep retention off by default pending actual DSP and wakeup measurements. As in the first batch, all 2,184 TX prefill attempts exhausted the read budget and SDMA recorded no IRQs.

## Remaining checks

1. Keep the 1 ms drain, IRQ synchronization, warning paths, watchdog coverage and thermal protection intact. Capture restart outliers with first advancing frame, per-CPU timers, scheduler and IRQ timestamps on the same clock. Include immediate restart, duplex stop races, suspend or reopen, failures during preparation and concurrent MIDI, panel, network and storage activity.
2. Run matching untraced 64-frame and 32-frame tests at 44.1 kHz on the intended device. Record input and output discontinuities independently, minimum queued audio, DMA/FIFO faults, xruns, deadline misses, and maximum sustainable DSP load with the same graph. RUNNING alone is insufficient.
3. Measure the actual CPU clock, sensor validity, cooling bindings, idle and load power, thermal soak and post-soak restart tails. Compare the current MMDC policy under the same conditions. The EMU tests cannot certify this.
4. Revisit direct and transitive calls for the other linked drivers and interrupt paths. The line-by-line review of the rest of the linked kernel and drivers is still open. Retain the earlier open items in the [driver report](DRIVER-REVIEW-REPORT.md).

## Reviewed PRs

| PR | Head | Base | Scope and dependencies |
|---|---|---|---|
| [#40](https://github.com/labestiaroot/newkernel/pull/40) | `0ac4a9eb` | main | Cyclic ownership and PCM arithmetic. Retain 0025 before 0029. |
| [#41](https://github.com/labestiaroot/newkernel/pull/41) | `f3d4cb77` | main | Clock geometry, early static keys and threaded IRQ setup. |
| [#42](https://github.com/labestiaroot/newkernel/pull/42) | `2894f7e9` | #40 | Read-only FIFO faults and cached progress for five streams. |
| [#43](https://github.com/labestiaroot/newkernel/pull/43) | `e43dd958` | #40 | SDMA channel-zero setup and failed starts. Recheck firmware failure on target. |
| [#44](https://github.com/labestiaroot/newkernel/pull/44) | `322fa5cc` | main | Auxiliary SPI and UART PIO. Budget CPU time alongside the panel. |
| [#46](https://github.com/labestiaroot/newkernel/pull/46) | `66333e62` | main | Locked cookie handoff and active transfer lookup. See #69. |
| [#48](https://github.com/labestiaroot/newkernel/pull/48) | `f9aacb59` | main | Optional IRQ trial with readback and rollback. No routing default change. |
| [#49](https://github.com/labestiaroot/newkernel/pull/49) | `e22d031f` | #40 | Confirmed SSI stop timestamp. Review with #52 and #54. |
| [#51](https://github.com/labestiaroot/newkernel/pull/51) | `2a5a8fa5` | main | Duplex trigger serialization. Strict TX prefill remains opt-in. |
| [#52](https://github.com/labestiaroot/newkernel/pull/52) | `428aa44a` | #49 | Fairness on a reasserted, still-running SSI interrupt. Verify delivery on silicon. |
| [#53](https://github.com/labestiaroot/newkernel/pull/53) | `a4249a98` | main | Reject RCU stall and grace-period failures throughout the smoke log. |
| [#54](https://github.com/labestiaroot/newkernel/pull/54) | `6943fc45` | #52 | Absolute stop deadline. Preserve the full one-BD drain across early wakeups. |
| [#55](https://github.com/labestiaroot/newkernel/pull/55) | `1c8790fd` | main | ARM stop-machine hint. No change to ordinary audio IRQ execution. |
| [#56](https://github.com/labestiaroot/newkernel/pull/56) | `b14a46ff` | main | Invalidate stale objects after a patch is removed. |
| [#57](https://github.com/labestiaroot/newkernel/pull/57) | `1eaaa7da` | main | ARM secondary stop IPI hint. Keep shutdown timeout and warning. |
| [#58](https://github.com/labestiaroot/newkernel/pull/58) | `68a06d2c` | main | Unbound cleanup. Pair with #60. Restart tail remains a gate. |
| [#59](https://github.com/labestiaroot/newkernel/pull/59) | `b6afea9b` | main | Validate paired timer deltas and identify new peaks. |
| [#60](https://github.com/labestiaroot/newkernel/pull/60) | `9630b130` | main | Explicit unbound mask in DT and launcher. Check caller-supplied overrides. |
| [#61](https://github.com/labestiaroot/newkernel/pull/61) | `1626bebf` | #54 | Optional two-period ring. Keep off pending continuity and tail checks. |
| [#62](https://github.com/labestiaroot/newkernel/pull/62) | `8920310a` | #40 | DMA ordering at cyclic ownership handoff. Verify wrap under load. |
| [#63](https://github.com/labestiaroot/newkernel/pull/63) | `e5177c58` | main | Five-stream restart, workqueue and reopen guest harness. |
| [#65](https://github.com/labestiaroot/newkernel/pull/65) | `e05b5a14` | main | Temperature sensor runtime PM cleanup. See #67. |
| [#66](https://github.com/labestiaroot/newkernel/pull/66) | `e1348b55` | #40 | ALSA callback arithmetic and listener checks. See #69. |
| [#67](https://github.com/labestiaroot/newkernel/pull/67) | `add15332` | main | Thermal callback and probe cleanup harness. |
| [#68](https://github.com/labestiaroot/newkernel/pull/68) | `b6411f7c` | #61 | Optional retained-ring local timer. Keep off. |
| [#69](https://github.com/labestiaroot/newkernel/pull/69) | `ab1c1e70` | main | PCM wakeups, geometry, cookie handoff and routing harnesses. |
| [#70](https://github.com/labestiaroot/newkernel/pull/70) | `2af74daa` | #66 | Validate position conversion against current frame and buffer geometry. |
| [#71](https://github.com/labestiaroot/newkernel/pull/71) | `54d655fe` | main | On-demand thermal margins and cooling bindings. |
| [#72](https://github.com/labestiaroot/newkernel/pull/72) | `c1715652` | #71 | Malformed and ambiguous sensor cases for #71. |
| [#76](https://github.com/labestiaroot/newkernel/pull/76) | `bad9fca0` | main | Controller routing updates and unchanged ownership writes. See #69. |
| [#77](https://github.com/labestiaroot/newkernel/pull/77) | `71e5a04e` | main | PU power-down setup and completion errors. Check delayed isolation before hardware use. |
| [#78](https://github.com/labestiaroot/newkernel/pull/78) | `7a070a3f` | main | Simulate shutdown failures, with and without statistics. Run on #77. |
