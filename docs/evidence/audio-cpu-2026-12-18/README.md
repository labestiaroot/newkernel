# Raw files for `docs/AUDIO_CPU_EVIDENCE.md`

All captures are from one SP-16 on 2026-12-18. The project was "Jammin With Jeff". The report is [`../../AUDIO_CPU_EVIDENCE.md`](../../AUDIO_CPU_EVIDENCE.md).

Each file is the verbatim output of the command that captured it. The few exceptions are listed per file. Nothing in this folder is a Pioneer binary or Pioneer source.

| File | What it is | Valid for |
| :--- | :--- | :--- |
| `playing-ab-thread-cpu.txt` | Real-app A/B on stock 3.0.101 and 6.12 (`zImage-gpu6`): per-thread utime+stime over 20 s, idle and playing, plus the app's own block statistics line (blocks A1-A6) | Table 4.1 |
| `play-gpu9-meas.txt` | The same 20 s per-thread capture on `zImage-gpu9`, written by `scripts/meas.sh.txt` (A6 in the file above) | Table 4.1 |
| `aprof-runs.txt` | Self-playing profiling builds (`SP16_APROF`): the 10 s per-stage lines, the app's block statistics lines, and `/proc/stat` per-CPU busy (runs R1-R19, headers added by hand with kernel, binary md5 and settings) | Tables 4.2-4.5 |
| `engine-bench-stock.txt` | Static Engine bench (`mcbench-hf` / `mcbench-sf`) and `sysbench` on stock 3.0.101, with the app stopped | Table 4.6 |
| `engine-bench-612-run2.txt` | The same on the 6.12 images `aperf-ctl`, `aperf-l2` and `aperf-nohz` | Table 4.6. **The `l2` section is NOT valid:** it is a stale copy of the run-1 file (byte-identical, measured without samples). Only the `ctl` and `nohz` sections were re-run with samples. |
| `engine-bench-612-run1-no-samples.txt` | The first 6.12 run of the same bench | **mcbench lines are NOT valid:** the project's samples were not reachable (no `/mnt/emmc` bind), so the Engine rendered without them, at about 143 µs a block. The `sysbench` and L2C register lines in it are valid. |
| `perf-audio-thread-stock.txt`, `perf-audio-thread-612.txt` | `perf record -e cpu-clock -F 4000 -t <audio tid>` for 20 s on the profiling builds, symbolized offline (share per DSO and per symbol) | Section 4.7 |
| `final/` | Section 8 (final state): `gpu-final-gpuopt2-rB.txt` and `cpu-final-gpuopt2-rC.txt` (GPU vs CPU drawing, two consecutive boots, MMDC read/write per window), `gpu-box-vs-full-r6.txt` (Mesa drawn-boxes copy vs whole copy, one boot), `gpu-mmdc-psd-toggle-rA.txt` (MAPSR.PSD toggled at run time), `cpu-gpuopt1-r7.txt` (CPU drawing on the image before), `lazy-stock-*.txt` and `lazy-612-runs.txt` (app before / after the lazy helpers and syscall cuts) and `lazy-stock-proc-stat.txt`. Verbatim output; the `sed: /proc/.../stat` lines are noise from an empty GPU thread id. | Section 8 |
| `scripts/` | The capture scripts as they ran on the unit (`meas.sh`, `s_all.sh`, `aperf-run.sh`) and the bench build script (`mcbench_build.sh`). They are stored as `.sh.txt` so the repo's ShellCheck gate does not lint verbatim evidence; rename to `.sh` to run them. Also the probe source `sysbench.c`. | Section 7 |

Timestamps in the `###` headers are UTC, taken when the capture command started. The unit has no RTC, so its own clock shows 1970 or 2016 dates.
