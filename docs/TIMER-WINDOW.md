# High-resolution timer checks

Run `sp16-timer-snapshot` manually at the two boundaries of a short, labelled test. Capture each command's standard output on the host. Require a successful command at both boundaries. Run `python3 tools/timer-window.py before.txt after.txt` on the host.

The collector walks `/proc/timer_list` once. That can disturb scheduling. Leave it off the audio thread, avoid continuous polling and repeat the workload without the collector. No service starts at boot. The optional root argument supports synthetic procfs fixtures.

Each sample contains the boot ID, uptime and a row for each reported CPU. A row lists CPU number, high-resolution timer interrupt count, reprogramming retries, hangs and maximum hang duration in ns since boot. The boot ID associates the two captures. Keep it private. Active timers and addresses are discarded.

Linux 6.12 warns once when the high-resolution timer interrupt repeatedly fails to schedule its next event. Further hangs can occur without another console warning. A shorter hang can leave the maximum unchanged. The comparator reports the difference in counts and labels the maximum as a boot statistic. Neither measures audio latency.

| Exit | Meaning |
|---|---|
| 0 | No new hang counted. Retries may have increased. |
| 1 | At least one CPU counted a new hang. |
| 2 | Incomplete or inconsistent samples. Repeat over a shorter interval. |

The per-CPU samples are sequential. A reset, hotplug or counter update during the read can invalidate the comparison. Linux uses 16-bit retry and hang counters. The comparator rejects decreases but cannot detect complete wraps or CPUs absent from both reports. Correlate with audio progress, FIFO faults, application xruns, minimum queued frames and an independent recording. No clean audio claim follows from a zero exit.
