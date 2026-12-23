# Audio period budget and priority order

19 December 2026. Scope is main `ad79816a` and the [recovery trials](AUDIO-RECOVERY-REVIEW.md). This is a measurement plan. A QEMU restart or a short burst of synthetic DSP cannot certify sustained playback.

## Measure the running stream first

At 44,100 Hz the 64-frame deadline is 1,451.247 µs. Use the negotiated period and sample rate in the report. A 5% share of that deadline is 72.562 µs, and 15% is 217.687 µs. Use these as working decision thresholds on **exclusive time per audio core**. The period budget and time spent inside a render function are different denominators. Report both by name if both are used.

* Below about 5% with bounded wakeups and no late blocks, prioritize DSP and application work.
* Between 5% and 15%, rank specific contributors by cost and recurrence. Retain a change only when an isolated comparison helps and tails remain within the agreed budget.
* At or above 15%, prioritize the demonstrated kernel costs. Investigate late wakeups and missed deadlines first at any average load.
* Count time once. For each block, split the interval by CPU, task and execution context. Where a hard IRQ nests inside a system call, charge those ticks to the IRQ alone. Attribute timer callbacks inside interrupts as a breakdown of that time. Threaded IRQs, workqueues and other tasks need their own intervals. Separate sleeping from ready-to-run delay. Record unidentified time and lost trace records. Never sum parallel cores as elapsed time on one core.

[Existing board measurements](AUDIO_CPU_EVIDENCE.md) compare 371.8 and 365.1 µs per block in a static engine benchmark, one boot per arm. They also report higher application cost during playback. They do not isolate total kernel time for the current tree. The 45.5% to 52.8% change in one-core use corresponds to roughly 106 µs per 64 frames. That difference includes user work and monitoring overhead. Avoid treating it as a system-call measurement.

## Minimum comparable record

1. Pin kernel commit, resolved configuration, image and DTB, boot arguments, application build, project, media, plug-ins and UI renderer. Use equal quality and channel count. Record actual IRQ and worker placement, CPU frequency, active cooling bindings and temperature before and after each run.
2. Capture an untraced control, then the same workload with attribution, then a second untraced control. Repeat in reverse order across boots. Record duration, block count, number of misses, XRUNs, shortest queue depth, p50, p99, p99.9 and worst callback, period-ready time and wakeup-to-run latency. Record operator actions for each outlier. Compare trace overhead, timer retries and trace loss. Reject incomplete windows.
3. Collect [PCM, SSI and SDMA counters](AUDIO-WINDOW.md) and per-CPU timer snapshots at the boundaries. Verify advancing hardware frames for each active stream and stable trigger times. A timer warning and an XRUN are different observations. A failed capture or restart is a failed trial even when a later run passes.
4. Repeat with representative MIDI, panel, storage, USB audio and network activity. Change one source of contention at a time. Retest after thermal soak. Keep the watchdog and recovery paths active.

The current tree supports event tracing, timerlat, osnoise and pressure accounting. Pressure accounting is off until the kernel is booted with `psi=1`. It uses HZ 250, tick CPU accounting and no IRQ time accounting or syscall ftrace in the resolved rehearsal config. Short `/proc` samples cannot establish per-block attribution. Confirm how any external collector measures syscall entry and exit, threaded IRQ service and missed timer wakeups before relying on its percentages.

## First comparisons

| Question | What to keep fixed | Decision evidence |
|---|---|---|
| Would the SDMA and SSI IRQ threads run better with the control task? | Keep DSP workers, unbound mask, clock and UI unchanged. Compare existing placement to the checked CPU 1 route only when that is the audio owner. | Read requested and effective masks, IRQ thread scheduling, per-CPU deltas, helper wakeups, late blocks and FIFO faults. Check worker CPU 3 separately. |
| Would moving background work improve tails? | Keep the chosen audio IRQ placement constant. Move one class of ordinary work first. | Verify CPU 0 still serves RCU, timers, USB and storage on time. CPU 0 saturation can shift a stall elsewhere. Idle dynticks do not give CPU 3 full isolation. |
| Does reducing scan-out bandwidth help audio? | Verify active plane format, stride, refresh, conversion and composition first. | At 800 × 480, a tightly packed 32-bit frame occupies 1,536,000 bytes and RGB565 occupies 768,000. This is a scan-out calculation only. Measure total traffic, conversion cost, missed flips, color, tearing and audio tails. Test overlay updates separately. |
| How much do position and time queries cost? | Keep the five actual stream directions, period and renderer. Compare an uninstrumented run and count actual syscalls by operation in a short trace. | Identify compulsory transfers, waits, status refreshes and diagnostics separately. Compare stale readings, time discontinuities and XRUN recovery as well as CPU time. |
| Is a smaller configuration valuable? | Keep the same root environment, boot markers, device list and audio workload. | Compare image, linked text and boot time independently. Require all essential probes, host and gadget USB, display, networking, controllers, storage, diagnostics, recovery and sustained audio. |

## Playback position on this ARM build

In Linux 6.12.120 `sound/core/pcm_native.c` lines 3704–3710 and 3818–3836 restrict generic status and control mappings to selected architectures. The ARM path rejects these mappings. Lines 4011–4026 also reject the old layout on a 32-bit kernel. The status record and the audio data buffer are separate mappings.

On the USB-enabled 46-patch image `15cd4027`, two independent four-CPU boots prepared five PCMs at 44.1 kHz, 64 frames and two periods. A temporary ARM client tried one read-only shared page using each of the old and new status offsets after PREPARE. All 20 requests returned ENXIO. In the second boot it declared the user protocol version first. SYNC_PTR with HWSYNC and readback of both control fields succeeded for all five streams, returning PREPARED with hardware position zero. These are interface checks on a stationary device model.

Use the standard synchronized operation for correctness. The existing proc progress sample is suitable at window boundaries. If the cost of synchronization justifies an alternative, design a read-only snapshot with a stable ABI, coherent publication on ARM32, a generation number, wrap handling, trigger epoch, invalidation on stop or XRUN, and a retry or ioctl fallback. Cost the producer and cache traffic. A period-level snapshot can lag current position. Never map hardware registers directly into applications or enable another architecture's mapping path without a coherency review.

Both boots exposed a vDSO and gave 4,000,000 ns resolution for CLOCK_MONOTONIC_COARSE. That is longer than the full period. CLOCK_MONOTONIC returned 1 ns nominal resolution, which says nothing about read latency. The active GPT uses `clocksource_mmio_init` in `drivers/clocksource/timer-imx-gpt.c`. Check the real high-resolution syscall path. Reuse one timestamp only for consumers of the same event, and keep separate clocks around blocking calls.

## Later decisions

Keep the panel interface compatible with existing controls and held-note behavior. Validate pad velocity, release, scan latency and LED traffic under load. Treat idle entry, GPU power transitions and frequency changes as separate experiments. Retest FEC traffic and alarm delivery across each transition. A shared period wakeup requires proof that the five streams maintain compatible timing, plus independent failure, recovery and disconnect handling. Defer that redesign until a joint review of the measurements.
