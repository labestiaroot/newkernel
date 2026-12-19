# Checking five PCM streams during an audio run

The two endpoint samples below are intended for an existing RAM session. They leave the mixer, mounts, clocks, watchdog and process priorities alone. Run the same project with all five PCMs streaming. Keep a separate record of application xruns, render times, queue depth and recorded audio.

Capture stdout from `/bin/sp16-audio-snapshot` once at each boundary. Assign the captures names on the host and run `python3 tools/audio-window.py before.txt after.txt`. Keep the captures outside the audio storage workload. Avoid repeated polling.

Each substream's `progress` entry returns state, trigger time, cumulative hardware frames including boundary wraps, and a monotonic sample time in nanoseconds. Reading it copies cached values under the PCM lock. It neither calls the driver's position callback nor consumes ALSA peak counters. During acquisition the five streams are sampled in succession. Calculate elapsed time separately for each stream.

The SSI platform device exports `fifo_errors` when the kernel includes the existing debug counters. The sampler falls back to the existing debugfs files if available. It does not mount debugfs. The counters report observed FIFO0 interrupts. An interrupt that never reaches the handler cannot increment a counter.

| Exit | Interpretation |
| --- | --- |
| 0 | All streams passed the endpoint checks and no sampled fault counter rose. |
| 1 | A sampled SDMA error, cyclic restart or SSI FIFO fault increased. |
| 2 | Evidence is missing or inconsistent, including stalled progress or stream restarts. Inspect the named field and repeat the run. |

The check requires one boot, an unchanged nonzero trigger per PCM, stable 44.1 kHz geometry, whole periods and increasing frame and clock readings. It allows two periods of endpoint uncertainty plus 100 ppm clock drift. This is an acceptance rule for the comparison. It is not a measurement of oscillator accuracy. A short dropout, a recovered queue or a missed interrupt can escape endpoint sampling. Use physical loopback and app counters to assess continuity and latency.
