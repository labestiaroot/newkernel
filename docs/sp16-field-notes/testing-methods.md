# Testing methods and tools

How we measured, how we drove the unit remotely, and the traps in the tools. Scripts for the audio measurements are in [#25](https://github.com/labestiaroot/newkernel/pull/25) (`docs/evidence/audio-cpu-2026-12-18/scripts/` on that branch). Labels are explained in the [README](./README.md).

## 1. Measuring CPU

| Method | What it gives | Traps |
| :--- | :--- | :--- |
| **Per-thread `utime`/`stime`** (fields 14 and 15 of `/proc/<pid>/task/<tid>/stat`), two snapshots 20 s apart | % of one core per thread | Tick-sampled: `USER_HZ` is 100 on both kernels, but the kernel's own tick differs (stock `HZ=1000`, 6.12 `HZ=100` in our images), so a 20 s window is about ±1 point on 6.12 and ±0.4 on stock. Treat differences under 2 points as unresolved. |
| **Per-stage profiler** in the app: `clock_gettime(CLOCK_THREAD_CPUTIME_ID)` at fixed points in each audio block, summed per stage, printed every 10 s | µs of CPU per block, exact (scheduler runtime) | Each mark is a syscall: about 1.1 µs on stock, 1.6-1.7 µs on 6.12, so the marks themselves cost 15-24 µs per block. Report raw and net (minus marks × mark cost). A kernel change that makes syscalls cheaper also makes the profiler cheaper. |
| **Self-play**: the app presses PLAY by itself N seconds after start | Runs nobody touches; repeatable | Skip the first (partial) window. |
| **Static engine bench**: render the project back to back on one core, no ALSA or UI | User-code speed of a kernel, isolated | The project's samples must load: on 6.12, bind the eMMC where the project paths expect it. Check "0 missing samples" in the output before trusting a number. |
| **Syscall micro-bench**: minimum per call over batches of 100, pinned per core | Syscall and clock cost per core | Use the minimum, not the mean (preemption only adds). |
| **Whole chip**: two `/proc/stat` snapshots 20 s apart | Per-CPU and total busy % | - |
| **`perf`** | `cpu-clock` sampling works with the unit's own old `perf` on 6.12 | That `perf` cannot open the hardware counters on 6.12; and without [#33](https://github.com/labestiaroot/newkernel/pull/33) the PMU only counts on CPU 0. |

Compare kernels over **at least two boots per arm**: stock varies about 25 µs per block between app starts, 6.12 about 7-10 µs.

## 2. Driving the unit remotely

| Recipe | Notes |
| :--- | :--- |
| Start a 6.12 app from stock through the boot menu's control command (`ctl run <app id>`) | The launcher checks SHA-256 of the kernel and app before kexec; a bad hash aborts back to the menu with nothing changed. A `ctl check <id>` dry run validates without launching. |
| Return from 6.12 straight into a given app: `echo <id> > /run/sp16-next`, then end the app | The init turns it into `bootmenu.next`; stock's menu then starts that app as if picked by hand, and the network comes back with it. |
| Test builds without writing the eMMC: copy to `/tmp`, `mount --bind` it over the installed binary, start, `umount` | Nothing on the FAT volume changes. |
| Run watchers in the **foreground** of one remote command | Anything backgrounded dies when the SSH or telnet session closes. |
| Panel inputs (pads, buttons, knobs) cannot be injected from outside: they come through the panel MCU | Test with a build that reads a command FIFO, or ask someone at the unit. |
| **A unit lock** for several people or agents: a lock file in the session folder on the eMMC, checked before every unit action | Two tests on one unit at once ruin both, and a restart in one kills the other. |
| Keep the log on the computer, not on the unit (`ssh unit '<cmd>' \| tee file`) | Nothing is lost if the unit resets. |
| Before a restart that may lose work, check for a "saved" line in the app log **in a separate step**, and restart only after seeing it | Checking and restarting in one command restarted once without a save. |

## 3. Tool gaps on the unit

| Gap | Workaround |
| :--- | :--- |
| Stock BusyBox (1.20) has no `pidof`, no `paste`, no `sed -E`, no `find -delete` | `ps \| grep`, `awk`, basic `sed`, `find ... -exec rm` |
| Over SSH on stock, `/sbin` and `/usr/sbin` are not on `PATH` (`reboot` and `insmod` are "not found") | Use full paths |
| `kmscube` exits at once with stdin at EOF | `sleep 30 \| kmscube` |
| No `timeout` command on macOS hosts | Don't use it in host-side scripts |
| No `scp` to stock (no `sftp-server`) | `ssh unit 'cat > file' < file` |

## 4. Safety habits that worked

- Someone at the unit for every untested kernel change, GPU step or restart path: only a person can power-cycle it.
- Arm the watchdog for every 6.12 test (the init's keeper, or the launcher's `SP16_WDT_TIMEOUT_SEC`).
- Through `/dev/mem`, read only registers already read without trouble (anatop `REG_CORE`, `MISC0`, `MISC2`, `ANADIG_PLL_AUDIO`, the CCM). Never GPC PGC, GPU/VPU, or SSI/AUDMUX on stock unless streaming. Never `codec_reg` on stock.
- Watch the SoC temperature through every GPU session, with a stop line.
- Before a forced reset: stop the app and the menu runner, `sync`.
- Use `kill -9` for our own app on stock. For Pioneer's `EP085_Main_R` the repo's rule is SIGTERM only; we have not verified which signals stock's crash handler catches, so follow the repo rule there.
