# Keep asynchronous power work away from the audio CPU

The default PM queue is per CPU. An asynchronous runtime suspend, resume
or idle request can therefore schedule a worker on the CPU that submitted
it. Restricting unbound workers alone leaves those PM jobs in place.

## Two boots of the same image

Leave the first boot unchanged. On the second, add `sp16_pm_unbound=1`
to the existing command line. This SP-16 experiment selects an unbound
queue at boot. It affects **all users of pm_wq**, including asynchronous
runtime PM. The queue remains freezable. Synchronous calls, device
dependencies, autosuspend delays, CPU clocks, voltage and thermal trips
are unchanged. Remove the option to return to the default on the next boot.

1. Check the boot log for `PM: SP-16 using unbound PM workers` only on
   the second boot. Verify the online CPUs and the effective unbound
   workqueue mask. The usual mask is `7` for CPUs 0–2. CPU 3 must be
   online and outside that mask to test exclusion. This option does
   not reserve a CPU, move timers or exclude unrelated per-CPU workers.
2. Pin the same workload to CPU 3, keep IRQ routing fixed and compare
   repeated five-stream restarts. Trace `workqueue_execute_start` for
   `pm_runtime_work`, count by CPU and reject lost events. Record the
   total and per-CPU counts. Zero callbacks across the whole system
   gives no evidence of placement. Repeat with CPU 2 as a control.
3. Repeat without tracing in both orders. Record worst restart time,
   wake-to-submit time, minimum queued frames and any missed deadlines.
   Use the [audio window](AUDIO-WINDOW.md) to check all active streams.
   A stalled hardware pointer invalidates an audio result.
4. Exercise device idle and resume under display, storage and USB load.
   Check device failures, thermal alarms, maximum temperature and measured
   idle and loaded power. Moving work can add dispatch latency or overload
   another CPU. Keep the option off if tails or power regress, a resume
   fails, or the comparison lacks real device and audio progress.
