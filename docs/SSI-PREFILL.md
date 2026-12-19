# SSI playback startup

Read `/sys/bus/platform/devices/*.ssi/tx_prefill` before and after a run. Each file reports one SSI. The counters are unsigned 32-bit values since probe. Take deltas per device and allow for wrap. A missing file means startup evidence is unavailable.

| Field | Meaning |
|---|---|
| attempts | DMA playback triggers that reached the prefill poll, including resume and pause release |
| timeouts | All 100 reads succeeded and found TX FIFO 0 empty |
| read_errors | The poll ended on a register read error |
| max_reads | Largest number of status reads in one poll since probe, including failures |
| stop_retries | Register updates retried during stop or rollback |
| stop_errors | Updates still failing after one forced retry |

The default keeps start-on-timeout behavior and replaces the synchronous timeout warning with counters. The limit counts register reads. It gives no bound in microseconds. The first nonempty read ends the poll. Neither the threshold nor the four-word DMA burst changes.

For an isolated test boot, `snd_soc_fsl_ssi.require_tx_prefill=1` makes a fresh DMA playback START return `-EPIPE` before transmit enable when the FIFO stays empty. Resume and pause release retain the normal timeout policy. A failed register access during startup aborts the attempt. Cleanup clears the failed direction while preserving the opposite stream's shared enable bits. A persistent cleanup error returns `-EIO` and leaves hardware state uncertain. Stop the run on any such error.

An ALSA write may return a positive frame count before automatic start fails. Check PCM state and advancing hardware positions in addition to the write result. Compare with the same workload and period size on a normal boot. Exercise both start orders on the duplex links, rapid restarts, and stop with the other direction active. Measure the first advancing frame, output channel order, FIFO faults, xruns and the worst callback time. A successful poll alone cannot establish glitch-free audio.
