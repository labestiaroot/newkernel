# Timer recovery, SSI3 restart and RCU review

19 December 2026. The [earlier review](AUDIO-TIMER-REVIEW.md) records the original seven hangs, the CPU 2 tail and the 665 ms restart. Those observations have no per-event trace. Keep them open. Separate a timer programming retry, a control thread waiting for a wakeup and an audio underrun. Only a progressing stream can establish continuity.

## What changed

* [#79](https://github.com/labestiaroot/newkernel/pull/79) trials ARM static branches. Dynamic tracing changes can stop all CPUs. Configure tracing outside the audio interval.
* [#80](https://github.com/labestiaroot/newkernel/pull/80) isolates the exhausted-retry case in a cold function and exposes its timestamps. The warning, recovery policy, watchdog and RCU checks remain in place.
* [#81](https://github.com/labestiaroot/newkernel/pull/81) separates immediate and delayed capture restart from an idle sleep with the endpoints still prepared. It also supports serialized four-CPU boot and a disposable SabreLite private-timer clock control.

The first ARM and timer branches began against `26d46c38`. The restart test changes use `87ee4236`, which also changed board GPIO handling and the DTB. Keep each image paired with its own DTB. The proposals do not change the SP-16 clock, enable ring caching, force a worker onto the audio CPU or shorten the SDMA drain.

## Where time can accumulate

Source ranges refer to the patched Linux 6.12.120 tree before #80.

| Source and lines | What to check |
|---|---|
| `drivers/dma/imx-sdma.c` 1223–1379 | The posted stop must be confirmed before using its timestamp. The ordinary path drains, synchronizes the IRQ and frees retired descriptors in a worker. Synchronization waits for that worker. A confirmed retained ring uses the same absolute 1 ms minimum and IRQ barrier in the caller. The minimum places no upper bound on wakeup. |
| `kernel/time/hrtimer.c` 666–690, 1849–1938 | After three failed attempts the CPU increments the hang count. While recovery is pending a new timer cannot advance that forced event through the normal reprogram path. A successful interrupt clears the flag. |
| `kernel/time/tick-oneshot.c` 23–44 and `kernel/time/clockevents.c` 303–336 | A deadline that has already passed can fail before any device write. A forced request can fall back to the minimum delta. A zero result does not record delivery. |
| `arch/arm/kernel/smp_twd.c` 63–86, 180–190, 192–256, 282 | The private timer writes its count, enables the timer and returns zero. The IRQ handler checks and acknowledges its status before calling the event handler. A trace of IRQ entry precedes that acknowledgement. |
| `kernel/stop_machine.c` 180–253, 590–619 and `arch/arm/kernel/smp.c` 60–73 | During early boot the single online CPU runs the callback directly. Later the stoppers must reach each state together. IRQs are disabled during part of the protocol. The ARM wait hint keeps the RCU and watchdog accounting in place. The shutdown IPI is a different path. |
| `kernel/rcu/tree_stall.h` 531–596, 696 and `kernel/irq/manage.c` 25–36 | Check for starvation, a missed force-quiescent-state wakeup and self-detected stalls even when init succeeds. Check early threadirqs parsing separately. A pre-init failure cannot have been caused by the later capture ioctl. |

### Timer trace on the recovery image

Image `9312ce6a7065beccc57e1be7eb15e94e8e09054040dbadad2764e23ec9ca7833` at `c63958f8`. Live ARM symbols included `twd_handler` at 0x8010de0c, `hrtimer_interrupt` at 0x801bf368, `multi_cpu_stop` at 0x801eee24, the SDMA termination worker at 0x805be0c8 and `hrtimer_recover_hang` at 0x80a5a620. All were within 0x80100000–0x80b00000. The matched ARM object shrank the interrupt symbol from 652 to 528 bytes. The separate helper and trace event add code elsewhere.

Use a single monotonic clock. Enable `timer:hrtimer_hang` in tracefs and, for the delivery check, `irq:irq_handler_entry`. Read the per-CPU counters on each side of the trial, check trace losses and pair each recovery with the next `twd` entry on that CPU. Exclude partial windows. Interpret `now - entry_ns` as elapsed time between timer base reads. The requested delay is `target - now`, bounded at 100 ms. It excludes the programming work after that read. The IRQ interval below starts at that same read, so includes intervening overhead.

Seven isolated four-CPU boots each measured 180 grouped cycles, 180 immediate SSI3 returns, 180 delayed returns and 180 sleep-only controls. The caller was pinned to CPU 2, with audio IRQs routed to CPU 1, 44.1 kHz and two 64-frame periods. Four boots used the original DTB clock and three used a temporary 100 MHz declaration. There were **seven new recoveries**, distributed 1 / 5 / 1 / 0 across CPUs 0–3. Every event matched the counter delta, every forced return was zero and there were no trace overruns or drops. These are new observations, separate from the earlier seven. Two additional pre-window captures from those boots contained 13 recoveries, including a 109.258 ms interval with a 100 ms request.

| Timer declaration | CPU | Request (ms) | Next private IRQ entry (ms) | Ratio |
|---|---:|---:|---:|---:|
| Board | 1 | 65.360 | 261.674 | 4.004 |
| Guest 100 MHz | 1 | 54.734 | 55.182 | 1.008 |
| Guest 100 MHz | 1 | 93.769 | 98.025 | 1.045 |

Those three events were in the four boots that also traced IRQ entry. The board declaration produced a mult of 850403525 at shift 31, equivalent to 396 MHz. The observed ratio is consistent with an emulated timer counting at 100 MHz. Three observations cannot establish a bound. Leave the real board clock alone.

In a separate event-only run, a 30.979 ms CPU 2 recovery overlapped the end of immediate PREPARE at index 146. The following PREPARE lasted 124.006 ms, with 0.537 ms of thread CPU across its entire measured DROP-to-PREPARE interval. This fits the delay mechanism. That boot lacked IRQ entry tracing, so the interval cannot be assigned to one cause.

## Replay

Use the QEMU-only probe in #81 with a matching kernel and DTB. The 100 MHz control uses a temporary overlay and needs dtc, fdtget, fdtput and fdtoverlay. It leaves both inputs unchanged. Do not install a virtual clock on the unit.

```sh
set -- out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb
python3 tests/qemu-pcm-restart.py "$@" --cpu 2 --capture-gap --restarts 180
python3 tests/qemu-pcm-restart.py "$@" --cpu 2 --capture-gap --restarts 180 --twd-100mhz
python3 tests/qemu-pcm-restart.py "$@" --cpu 2 --capture-gap --restarts 180 --icount-5
python3 tests/qemu-pcm-restart.py "$@" --cpu 3 --reopen --restarts 32 --check-workqueue
```

The grouped phase measures DROP through the next START. The capture trials put START before DROP and report each phase separately. Avoid summing independent maxima. The sleep-only control has no intervening PCM ioctl. Counter deltas cover the entire control CPU. Serialized instruction time is useful only for checking progress and shutdown.

### CPU 2 restarts without the event trace

Replay order was board, 100 MHz, 100 MHz, board on #80 with #81 at `5cf9fa00`. Four independent boots, 180 cycles per phase, five endpoints, caching off. The caller ran on CPU 2. All times below are guest milliseconds. Host load varied.

| Timer | Grouped DROP to START max | Delayed sleep median / max | Sleep alone median / max |
|---|---:|---:|---:|
| Board A | 59.998 | 5.003 / 18.989 | 8.765 / 11.963 |
| 100 MHz B | 209.485 | 2.932 / 12.760 | 2.401 / 18.446 |
| 100 MHz C | 55.418 | 2.463 / 2.793 | 2.469 / 4.317 |
| Board D | 24.989 | 4.464 / 11.524 | 8.765 / 11.759 |

The clock control removed much of the typical 2.1 ms sleep overshoot. It did not eliminate long restarts. Trial B's grouped PREPARE maximum alone was 208.443 ms. The CPU 2 counters showed no hangs in the twelve subsequent capture and sleep windows. Those counters begin after the grouped run, so they cannot rule out a hang during that outlier. The earlier 665 ms symptom did not recur.

On the newer baseline `87ee4236`, image `aad67a54`, CPU 3 and 180 cycles per phase, the immediate capture window recorded 188 events, 17 retries and one hang with the original timer. A separate clock-control boot recorded zero hangs in that window. A single pair cannot establish a rate.

### SDMA placement and serialized boot

On #80 with the controller on CPU 3, reopen five streams with 2, 4, then 2 periods. At 32 restarts per stage the ordinary case recorded 160 SDMA worker starts per stage and zero on CPU 3. With retention enabled the counts were 0, 160, 0 and still zero on CPU 3. The four-period fallback remained active. This is evidence about workqueue placement during the marked interval. It excludes actual sample service and final teardown.

Both 180-cycle serialized #80 runs at shift 5, one with each clock, completed the CPU 2 capture trials and shutdown without a detected RCU stall. An earlier experimental baseline invocation with less boot logging timed out before kernel console output. There was no stack trace identifying that timeout as an RCU stall. Keep the full console and the 240 second failure limit. In this environment absence of a successful boot log is a failed run.

## ARM branch cost and boot regression

Checked the early option path in `arch/arm/kernel/setup.c` 1142–1166, `kernel/irq/manage.c` 28–36, `kernel/jump_label.c` 197–225 and 525–567, `arch/arm/kernel/jump_label.c` 7–29, `arch/arm/kernel/patch.c` 21–124 and `arch/arm/mm/mmu.c` 397–416.

The first #79 revision `8d19b518`, image `fa3967bc`, passed the old CI smoke twice. That smoke overrides the device tree command line. Adding just `threadirqs` reproduced the same early ARM warning and stopped both attempts before init. The comparison without it continued into driver initialization. The board-argument 180 s diagnostic run and 240 s serialized test both timed out. Reject that revision.

The key update for forced interrupt threading runs from early parameter parsing. In this configuration `patch_text` requests a writable mapping before `pgprot_kernel` is set. At that point `__set_fixmap` accepts only device mappings and warns. #79 revision `8ee35efb` uses the existing early text writer while `early_boot_irqs_disabled` is true. In `init/main.c` 887–1002 this starts before `setup_arch` and ends before local IRQ enable. Secondary CPUs start later. The normal mapping and synchronization paths are retained for later changes. Use the same forced IRQ option in the smoke boot and check for early warnings even when init succeeds.

### Matched ARM object comparison

Two out-of-tree compilations used the same source snapshot for the listed objects, compiler and config, changing only jump labels. This comparison predates the startup correction. With tracing disabled, between the unlock and relock calls around the callback in `__hrtimer_run_queues`, the entry check was a load, compare and branch. The exit check also materialized an address in two instructions. The pair became two ARM NOPs. This removes six instruction slots in that span. It does not price cache misses, the callback or unrelated compiler layout changes.

| Symbol | Static branches off, bytes | On, bytes |
|---|---:|---:|
| `__hrtimer_run_queues` | 804 | 784 |
| `__schedule` | 2232 | 2112 |
| `try_to_wake_up` | 1796 | 1720 |
| `irq_thread` | 576 | 560 |
| `rcu_core` | 3240 | 3128 |
| `sdma_int_handler` | 1040 | 1040 |
| `snd_pcm_period_elapsed` | 44 | 44 |

The jump table also costs space. Text size alone cannot predict the DSP gain. Reconfiguring an active key on ARM calls stop-machine. Keep event changes out of performances.

### Corrected ARM boot

[CI run 50527825328](https://github.com/labestiaroot/newkernel/actions/runs/50527825328) checked out `38356cb4` with parents `87ee4236` and `8ee35efb`. The corrected image was `fec3253d25d8663e3fec0b726596c7f094518e6c48f2fe12c294b1202e828995`. Its 43,891-byte DTB matched the independent build of the GPIO revision. The earlier 43,568-byte DTB belongs with the earlier baseline.

Both normal and serialized boots confirmed jump labels enabled, threaded SDMA and all three SSI IRQs, unbound mask 0x7 and the watchdog covering 0–3. Each enabled and disabled the timer expiry trace eight times before 720 measurements. Neither window added a hang. The ordinary boot already had two CPU 0 hangs. The serialized boot, 180-cycle serialized #81 restart test and both CI smoke boots completed. The corrected image showed `patch_text` at 0x8010e2e4, `hrtimer_interrupt` at 0x801bdfa4, `multi_cpu_stop` at 0x801ed624 and the SDMA termination worker at 0x805b9280.

The separate CPU 2 grouped maximum was still 128.981 ms in one 180-cycle ordinary run. It was 28.502 ms in another with the 100 MHz guest declaration. Neither result isolates the effect of jump labels. The three CPU 3 reopen stages recorded 480 SDMA retirement starts off CPU 3, zero on it.

The [smoke regression check](https://github.com/labestiaroot/newkernel/pull/82) exercises forced IRQ setup directly. The first image timed out with the warning retained. The main image passed twice. An additional test of passing both an appended image and an explicit DTB uncovered a second harness issue. If the appended tree wins, the kernel loses the smoke and framebuffer flags and stalls on emulated display work. Check the effective command line before interpreting a timeout.

## Which part of the wait is expensive?

Two more CPU 2 traces on #80 also captured scheduler events. Both used ring retention, ordinary scheduling for the caller, the same 180 cycles per phase, the same IRQ routing as above and no new timer hangs. They are separate from the seven runs used to count recoveries. Trace instrumentation and host load influence these times.

Use a monotonic clock for both tracefs and the caller. Match only PREPARE intervals with one absolute timer start, one blocked switch, one wakeup and one switch back to the task, in order. The soft deadline is the end of the requested drain. The interval from there to sched_wakeup includes coalescing, timer delivery, the callback and wakeup processing. The interval until sched_switch includes waiting to run. Neither measurement separates time the host spent running a different guest CPU.

| Clock and phase | Matched / 180 | Soft deadline to wakeup, median / max µs | Wakeup to scheduled, median / max µs |
|---|---:|---:|---:|
| Board, grouped | 177 | 3,186 / 10,528 | 154 / 14,835 |
| Board, SSI3 immediate | 179 | 3,347 / 6,933 | 153 / 1,497 |
| 100 MHz, grouped | 175 | 258 / 737 | 34 / 156 |
| 100 MHz, SSI3 immediate | 180 | 255 / 1,782 | 35 / 1,179 |

The worst grouped PREPARE with the board declaration took 22.674 ms at index 19. The soft deadline was 0.858 ms after entry. Wakeup took another 6.683 ms, the caller waited 14.835 ms to run, and the remaining work took 0.298 ms. This is a single observation with no new hang. Reducing the drain slack alone cannot remove the scheduling delay.

### Caller priority

On the later control image `4d5307e0`, four traced boots used the 100 MHz guest declaration, retained rings and CPU 2. A separate guest test set just the control task to normal, FIFO 1, FIFO 1 and normal in turn. Check the active scheduler after setting it. All four audio IRQ threads remained FIFO 50. An initial harness attempt reused its command line buffer during card discovery and all four boots ran at normal priority. Exclude that attempt. The corrected test requires the requested policy before taking samples.

Immediate SSI3 PREPARE maxima were 1.964 / 1.726 / 1.727 / 3.279 ms, 180 cycles per boot. The two FIFO maxima were smaller but the matched median waits did not improve. This test does not justify changing the application's scheduling policy.

## SDMA worker dispatch

[PR #83](https://github.com/labestiaroot/newkernel/pull/83) at `f48d91d5` on `fee0cfcb`, image `e6c030ec`, adds an optional high-priority unbound queue for SP-16 SSI SP retirement. The same queue handles final release. It uses normal scheduler priority with an elevated nice priority, independent of the FIFO IRQ threads. Check for the activation log and the queue name in the trace. A successful parameter read alone cannot identify a fallback. Keep the option off by default.

The worker snapshots the retired list and confirmed stop timestamp under the channel lock. A later stop must not shorten a new batch's wait. After the drain, the IRQ barrier protects callbacks that were outside the lock. The default SP-16 path uses the shared unbound queue. The optional queue preserves concurrency across channels. In both cases the mask excludes CPU 3.

Six marked windows on four virtual CPUs used 44.1 kHz, 64 × 2, retention off, the 100 MHz guest clock, CPU 2 for control and CPU 1 for audio IRQs. For each window, match 1,260 queued retirements to 1,260 starts and ends with zero trace drops. Each grouped restart queues five jobs. With masked pointers compare first queue to last end, without attributing a particular job to a start. Immediate SSI3 has only one job. All 7,560 starts were on CPUs 0–2. None of the six windows added a timer hang.

In the two boots without deliberate guest contention, median immediate queue-to-start time was 14 µs on the shared queue and 23 µs with priority. Median queue-to-end time was 1,416 and 1,377 µs respectively. On the shared queue most of the typical wait occurred after dispatch. The grouped DROP through PREPARE maxima were 3.264 and 7.990 ms respectively.

The next four boots added a normal-priority CPU-bound task pinned to CPU 2. Each cell uses 180 restarts. P99 is nearest rank within that boot.

| Queue in run order | Immediate dispatch p99 µs | Immediate DROP through PREPARE max ms | Grouped DROP through PREPARE max ms |
|---|---:|---:|---:|
| Shared | 2,887 | 11.911 | 13.621 |
| High priority | 170 | 8.248 | 14.306 |
| High priority | 95 | 3.780 | 6.090 |
| Shared | 3,701 | 4.945 | 7.247 |

A separate untraced run of the #81 probe in the same order without the competing guest task measured grouped DROP through START maxima of 4.071 / 4.413 / 4.866 / 24.556 ms. All twelve capture and sleep windows recorded zero new hangs. On CPU 3, 32 restarts per reopen stage at 2 / 4 / 2 periods showed 160 / 160 / 160 worker starts without retention and 0 / 160 / 0 with retention, all off CPU 3. Serialized four-CPU boot, restart and shutdown completed.

**Decision.** Priority reduced the single-channel dispatch tail under this particular contention. The grouped maximum changed direction between boots. Test interference with other workers and the sound output on a real target before opting in.

## Retained SSI deadline

[PR #84](https://github.com/labestiaroot/newkernel/pull/84) at `f1a06ad2`, image `820b72c2`, requests no extra timer slack in the caller synchronizing a confirmed retained ring. This path requires the existing opt-in cache. Keep the absolute deadline 1 ms after the confirmed stop, loop after early wakeups and synchronize the IRQ before reuse. Leave the worker's 100 µs slack and the conservative unconfirmed-stop path alone.

Use `timer:hrtimer_start` on the monotonic clock. Select absolute `hrtimer_wakeup` starts in the control thread during grouped and immediate PREPARE. Subtract softexpires from expires. Exclude setup before the first DROP. In the control trace 360/360 matched arms offered 100 µs. All 361 arms on the candidate and 360 in a separate pinned run offered zero. One grouped PREPARE armed twice. All 721 soft deadlines were at least 1 ms after the beginning of DROP. The 14 other absolute timer starts in each of these three captures retained their original 100 µs slack. This checks the requested interval. Only hardware can check the physical stop and drain.

For the untraced comparison use the #81 probe with `--cpu 2 --capture-gap --restarts 180 --twd-100mhz --ring-cache`. Control image `4d5307e0` came from [run 50526509677](https://github.com/labestiaroot/newkernel/actions/runs/50526509677), test merge `f2b27735`, matching the `fee0cfcb` tree. Candidate from [run 50529006850](https://github.com/labestiaroot/newkernel/actions/runs/50529006850). Both use the 43,891-byte DTB. Each row is a separate boot in run order. Times cover five-stream DROP through START, in guest milliseconds.

| Image | Median | P99 | Max | New CPU 2 hangs in subsequent capture and sleep windows |
|---|---:|---:|---:|---:|
| Control | 1.771 | 2.981 | 3.011 | 0 |
| Candidate | 1.654 | 3.438 | 3.696 | 0 |
| Candidate | 1.612 | 4.575 | 4.992 | 0 |
| Control | 1.754 | 3.973 | 4.002 | 0 |
| Candidate | 1.509 | 3.868 | 5.245 | 0 |
| Control | 2.087 | 4.114 | 4.861 | 1 |
| Control | 1.894 | 4.149 | 4.651 | 0 |
| Candidate | 1.626 | 3.907 | 4.078 | 0 |

Median of boot medians fell from 1.832 to 1.619 ms. The size of that difference exceeds the slack change. Host load, scheduling and coalescing make attribution uncertain. The worst per-boot p99 and maximum increased. The new hang was in the control's delayed capture window. The counters do not cover the grouped phase.

On the candidate, separate CPU 3 reopen checks with 32 restarts per stage recorded 160 / 160 / 160 and 0 / 160 / 0 retirement starts, all on CPUs 0–2. The four-period fallback reached 31.994 ms in the retained series. Serialized shift 5 completed the 32-cycle capture and restart test. Do not enable caching by default. Measure energy and extra wakeups as well as restart tails.

Four further scheduler traces with a busy normal task on CPU 2 used control / candidate / candidate / control order. No new hangs in these four marked windows. The third run's worst immediate SSI3 PREPARE took 5.775 ms. Its first 0.993 ms led up to the deadline, another 0.043 ms elapsed before wakeup, 4.706 ms went to scheduling the caller, and 0.033 ms remained. Prioritize runnable delay and competing CPU work when investigating the next outlier. Shortening an already confirmed drain would not address that delay.

On the same candidate, keep the controller on CPU 2 and place only the competing task on CPU 2 / 0 / 0 / 2 in successive boots. Verify the affinity of that task in each guest. Of the 180 immediate SSI3 PREPAREs in each boot, 180 / 179 / 180 / 180 had an unambiguous blocked interval. The maximum wakeup-to-scheduled times in those samples were 5.353 / 0.163 / 2.858 / 0.163 ms. All four windows had zero new hangs. The second same-CPU run also reached a low maximum. This is insufficient evidence for a blanket affinity change.

## Integration and remaining gates

The [CI rehearsal](https://github.com/labestiaroot/newkernel/actions/runs/50529750414) combines the six proposed heads over `fee0cfcb`. The test commit is `ff8379e2`, tree `dad2782a`. It has no independent source changes. The order was #79, #80, #81, #82, #83, #84. Each of the ten changed files matched the local integration checkout. Recheck the tree and the protection settings if the base moves.

* All 43 entries applied to clean Linux 6.12.120 with zero fuzz. A local ARM build compiled the time and timer code, jump labels and text patching, ARM setup and SMP, SDMA, GPIO, IRQ management, workqueues, private timer and ALSA DMAengine objects. The resulting DTB matched an independent build, 43,891 bytes, SHA-256 `c032ef218411ab4879e43ff877ed062a2caca8f4270d469b4a35ad03b5ec3310`.
* The combined local suite passed 184 tests, including the #82 early boot checks. On the corrected #79 image, appended alone, raw with explicit DTB and appended with an explicit override all reached the smoke marker. Both ways of booting an appended image passed on the separate #82 image `3d8c9d4c` as well.
* The combined config retained strict kernel RWX, high-resolution timers, IRQ forced threading, RCU boost and idle dynticks. Full dynticks and callback offload are disabled. The boot command line still advertises both. Confirm the resolved config and effective affinities before diagnosing CPU 3 activity.

### First combined image

Image `f0b74e9c` came from the 43-patch tree. The build, QEMU smoke, certification, both sanitizer jobs and CI Gate reported success. GitHub marked the overall workflow cancelled as the next run started on the same rehearsal branch. Record the per-job results separately. The workflow dispatch skipped the repository test job, which ran locally on the combined tree.

In that guest, kernel text spanned 0x80100000 to 0x80a00000. The private timer handler was at 0x8010c93c, `patch_text` at 0x8010ce88, `hrtimer_interrupt` at 0x801b1edc, `multi_cpu_stop` at 0x801de8bc, SDMA termination at 0x8057a328, the SDMA IRQ at 0x8057c0a8, `snd_pcm_period_elapsed` at 0x80838160, the SSI ISR at 0x80893bcc and the cold recovery helper at 0x809dc23c. These addresses apply only to this image.

Three four-CPU boots each completed 720 measurements, with no new timer hangs in those windows or RCU stalls in the logs. One used the original DTB timer and ordinary worker policy, one used the 100 MHz declaration with priority, retention and pinning, and one used serialized shift 5. The latter still had a 107.610 ms sleep-only gap in virtual time. This happened with no intervening audio ioctl. The different settings prevent a speed comparison. In the separate CPU 3 reopen checks, all 640 marked termination starts were off CPU 3. The four-period fallback reached 45.649 ms with the cache option set.

### USB audio integration

While the first combined kernel built, [#47](https://github.com/labestiaroot/newkernel/pull/47) changed the board tree and enabled USB-B audio on `ad79816a`. The [second rehearsal](https://github.com/labestiaroot/newkernel/actions/runs/50532177876) combines exactly the same six heads with that base at `bbb44cd1`, tree `f9588583`. Keep the earlier DTB and symbol addresses with the first image.

* Patch 0050 raises the gadget PCM buffer and period ceilings. Confirm the negotiated sizes separately. A 40-channel packed 24-bit stream uses 120 bytes per frame. At 44.1 kHz a 64-frame period lasts 1.451 ms and a full 256 KiB buffer could represent about 49.5 ms. The maximum is not the measured delay.
* Patch 0051 lets the playback channel count differ from a bitmask. Check endpoint bandwidth, sample width, alternate settings, channel order, packetization and PCM negotiation together when using the extended count.
* Patch 0052 re-arms an idle IN endpoint and adds completion statistics. The timed handler reads the clock on entry and return even outside an active audio stream. A gap over 200 µs between software completions is a lead for investigation. Confirm missing packets on the host and compare XRUNs. The reset writes multiple fields separately, including a 64-bit timestamp on 32-bit ARM. Reset with the stream idle and avoid interpreting a read during reset as a coherent snapshot.

All 46 patches applied without fuzz. The 15 ARM objects above and in the USB path compiled, and 184 local tests passed. The second DTB is 43,887 bytes, SHA-256 `afbad5683a97fa256dbf36fcf0fd635422f3a7c62b5624304ae424598aa09b4a`. On image `15cd4027` the SDMA locations and interrupt timer entry above still matched. The ALSA period function moved to 0x80838610, the SSI handler to 0x8089407c and the recovery helper to 0x809dc6fc.

Three additional split runs each completed 720 measurements without a new hang or detected RCU stall. Serialized execution produced a 104.382 ms immediate PREPARE at index 46, with 0.521 ms thread CPU for the enclosing 104.779 ms. Keep serialized time out of performance estimates. The guest's external USB controller did not answer the probe. All USB packet results below concern calculations, with no on-wire timing claim.

### USB playback packet cost

[PR #85](https://github.com/labestiaroot/newkernel/pull/85) at `7487c3ef` targets `drivers/usb/gadget/function/u_audio.c` lines 193–237. Each playback completion computes the base packet, handles the endpoint cap and adds a scaled fractional byte count. Previously a second pair of divisions converted the accumulator back to bytes just to test for an extra frame. For nonnegative residue R, positive service rate I and frame size F, the integer test floor(floor(R / I) / 1,000,000) ≥ F is equivalent to R ≥ F × I × 1,000,000. The new comparison uses the same 64-bit threshold as subtraction. Starting from zero, each supported packet adds less than that threshold, so one subtraction suffices. At 1,020 bytes per frame and 8,000 intervals per second even twice the threshold fits in 64 bits. The check does not establish that a given channel layout fits the endpoint.

Matched ARM objects reduced `u_audio_iso_complete` from 988 to 868 bytes. Calls to each of `__aeabi_uidiv` and `__do_div64` have one relocation site instead of two. The compiler can choose different paths based on the value. The ring and period remainder operations remain. At an interval of 125 µs this branch can execute 8,000 times per second. The data path also copies audio and writes the endpoint FIFO a halfword at a time in `s1r72v27_udc.c` lines 3677–3695. The nominal 40-channel format above requires 2,646,000 halfword writes per second if filled that way. Measure FIFO access time and IRQ occupancy before changing the sequence or ordering.

A temporary arithmetic replay used the before and after playback packet blocks with unsigned division for do_div. Native Linux with undefined-behavior checks and ARM under QEMU each matched 32,400,000 packet lengths and successive residues across 2,700 geometries, including pitch changes and endpoint caps. Another 42,840 threshold cases covered one byte through 1,020 bytes per frame at seven service rates. At 40 channels, three bytes per sample and 44.1 kHz the first 8,000 requests carried 5,292,000 bytes with zero remaining fraction. No USB traffic, DSP benchmark or thermal result follows from arithmetic equivalence.

### All seven proposals

The [47-patch build](https://github.com/labestiaroot/newkernel/actions/runs/50533084223) uses commit `d04da47a`, tree `6e43bf3b`, and includes #85. Appended image SHA-256 `9960aafcb691c9f6ad20fbb6e2e4b7e101440cbe978f148963a698a93841dfcf`. The DTB matched the USB-enabled build. The ALSA period entry was 0x80838598, the SSI handler 0x80894004 and the timer recovery helper 0x809dc67c. The SDMA and high-resolution interrupt entries were unchanged. The [period budget review](AUDIO-PERIOD-BUDGET.md) covers the steady-state measurement plan and the ALSA status ABI.

**Keep the restart gate open.** The ordinary worker path with the board timer declaration produced a 545.718 ms immediate SSI3 PREPARE on CPU 2 at index 37. DROP took 107 µs and the measured gap was 5 µs. Across the whole 545.830 ms interval the caller used 199 µs thread CPU and made one voluntary switch, with no recorded involuntary switch. The raw monotonic interval was 545.836 ms. All four timer hang deltas were zero. Only recovery and IRQ entry events were selected, so this sample cannot identify a particular delayed worker or wakeup. The long wait occurred without the USB controller present and without the opt-in queue or cache. Do not infer a USB regression from one observation.

The default, opt-in and serialized runs completed 720 observations each. No new hangs or RCU stalls in those windows. A separate 100 MHz control with the #81 probe reached 2.380 ms for grouped DROP through START over 180 cycles. CPU 3 reopen tests kept all 640 marked retirement starts off CPU 3. A shift-5 serialized grouped restart still reached 114.707 ms in virtual time. A third status ABI boot confirmed the same ENXIO and synchronized readback behavior as on the 46-patch image.

### Where another long restart waited

In three follow-up boots on that last image, trace the SDMA queue, execution start and end, absolute wakeup timer starts, scheduler wakeups and context switches, private timer IRQ entry and exhausted timer retries on the same monotonic clock. The five-stream phase contributes 900 workers per boot and the two single-stream phases 360. All 3,780 sets had matching counts, zero trace losses and no termination starts on CPU 3. No new timer hangs or RCU stall messages. The immediate SSI3 DROP through PREPARE maxima were 6.007, 7.637 and **1,053.502 ms** over 180 returns in each boot.

The third boot's index 136 has one channel in flight and a single worker. The caller used 253 µs of thread CPU, with one voluntary switch. DROP took 45 µs, the gap 2 µs and PREPARE 1,053,455 µs. Times below are seconds from the same guest clock.

| Time | Observation |
|---:|---|
| 4.188555 | CPU 2 caller begins DROP |
| 4.188578 | Retirement queued on the normal unbound pool |
| 4.188645 | CPU 2 caller blocks |
| 4.188727 | CPU 1 starts the worker, 149 µs after queueing |
| 4.188733 | Worker starts absolute timer, soft deadline 4.189571665, hard deadline 4.189671665 |
| 4.188746 | Worker sleeps and CPU 1 switches to idle |
| 5.240341 | Next observed CPU 1 private timer IRQ entry |
| 5.240434 | Worker wakeup |
| 5.240732 | Worker runs again |
| 5.240762 | Worker ends |
| 5.241896 | CPU 2 caller wakeup |
| 5.241995 | CPU 2 caller runs |
| 5.242057 | PREPARE returns |

The next observed CPU 1 timer IRQ entry was about 1,050.669 ms past the requested hard deadline. That gap is not explained by 100 µs of coalescing or the initial dispatch. CPU 0 and CPU 2 had intervening timer IRQs. The trace shows the CPU that started the timer. The eventual timer base and host scheduling of that virtual CPU are unknown. No IRQ acknowledgement or physical timer was measured. Check timer migration, expiry, clock programming and host vCPU run intervals together. Do not assume this explains a separate earlier failure. Raising worker priority or shortening the safe drain cannot recover time already spent waiting for delivery.

Four more boots each completed 180 immediate returns with 1,260 matching worker sequences across all phases and no trace loss. The maximum immediate PREPARE was 1.881 ms with the guest timer declared at 100 MHz, 5.929 ms with periodic ticks alone, 1.648 ms with both and 8.923 ms with neither. No marked cleanup started on CPU 3. No new timer hang or RCU stall was recorded in those windows. The unmodified repeat also avoided the earlier delay. Single boots with different host load cannot establish a fix. These controls do not justify changing the board timer frequency or the default tick policy.

All 47 entries built together. CI Gate, the ARM build, boot smoke, certification and both sanitizer jobs passed for the last rehearsal. The repository test job was skipped on dispatch. The exact combined commit passed 184 local tests, clean-room checks and Markdown links.

### Remaining gates

* The earlier `fee0cfcb` base postdates the timer and corrected static-branch builds. #32 changed kernel protection settings independently. Treat it as a different configuration in any comparison. Also read the resolved config before trusting the full-dynticks note in `kernel/upstream-ref.lock.json`. The builds here use idle dynticks, high-resolution timers, HZ 250 and preemption.
* Before a hardware trial, verify the exact candidate ARM build, DTB, linked map and boot policy. Retest first advancing frame, XRUNs, FIFO errors, cyclic restarts, IRQ and workqueue placement under competing MIDI, disk, panel and network activity. Leave the wait interval and IRQ synchronization intact.
* Run dense DSP and sustained power and heat tests at fixed sample rate and period size. Measure CPU use per period, late callbacks, thermals, power and post-soak restart maxima. The emulator has no representative electrical load, FIFO service, cooling or audio stream. Keep the opt-in experiments disabled in any release until qualified.
