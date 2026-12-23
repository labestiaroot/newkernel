# Trimmed SP-16 kernel config (`SP16_KCONFIG=min`)

**Status:** opt-in. The default build (`imx_v7_defconfig` + `kernel/configs/sp16.config`) is unchanged, and CI builds the default only.

The SP-16 kernel runs on one board, and one app at a time. `imx_v7_defconfig` builds drivers for many other i.MX boards. `SP16_KCONFIG=min` builds only:
- the SP-16's own hardware;
- the userspace ABI that busybox, dropbear, glibc 2.39 and Mesa need, and that the SP-16 apps are expected to need.

## How to build it

```sh
SP16_KCONFIG=min sh kernel/build.sh          # trimmed image
sh kernel/build.sh                           # default image, as before (SP16_KCONFIG=full)
```

The steps with `min`:
1. `tools/sp16-min-kconfig.py merge` joins `kernel/configs/sp16-min.config`, `kernel/configs/sp16.config` and the build-time values (the initramfs path) into one file. When two files set the same symbol, the last one wins, so every policy choice in `sp16.config` stays in one place: preemption, tick, timers, hardening, tracing, watchdog and pstore.
2. `make allnoconfig KCONFIG_ALLCONFIG=<that file>`. Everything not asked for, or selected by something asked for, is off.
3. **The must-keep check:** `tools/sp16-min-kconfig.py check`. `allnoconfig` drops a symbol with unmet dependencies without a word. So the build **fails** if any `=y` or `=value` asked for did not survive into `.config`. A symbol asked off but selected on by another symbol is printed as a note.

Any other `SP16_KCONFIG` value stops the build before it writes anything.

`SP16_BOARD=djs1000-experimental` (with `SP16_KCONFIG=min` and an opt-in phrase) builds an EXPERIMENTAL, not bootable DJS-1000 skeleton from the same trimmed base: see [DJS-1000.md](./DJS-1000.md#experimental-build-opt-in-not-bootable). The default board is `sp16`, unchanged.

## Checking driver coverage

`tools/sp16-dt-driver-check.py` maps every enabled DT node to the Kconfig symbol that builds its driver. It finds the source files that name the node's `compatible`, then follows the Makefiles, including composite objects. It then compares two or more configs:

```sh
python3 tools/sp16-dt-driver-check.py --ksrc <linux-6.12.120> --dtb out/imx6q-toraiz-sp16.dtb \
  --config <full .config> --config <min .config> \
  --allow-lost fsl,imx6q-snvs-lpgpr --allow-lost fsl,sec-v4.0 --allow-lost fsl,sec-v4.0-job-ring --allow-lost usb-nop-xceiv
```

- **Exit status:** 0 when every node with a built-in driver in the first config also has one in the others; 1 when one is lost; 2 on bad input.
- **`--also COMPAT`:** checks a node even while it is disabled, for a node that a pending change turns on.
- It is a static check. A matching string does not prove the driver binds, so read the per-node lines.

## What is in

- **Platform:** i.MX6Q, SMP, ARMv7 with VFPv3 + NEON, Thumb-2 userspace, hard-float. Also `KEXEC`, which needs `SUSPEND` on ARM SMP.
- **Audio:** SSI, SDMA (with the RAM-script firmware), AUDMUX, AK4458 / AK4452, AK5386 and the SP-16 machine driver.
- **Panel and other SPI parts:** ECSPI + `spidev` for the panel MCU, the touch strip and the filter DAC.
- **Serial:** the UART console, and DIN MIDI (`serial-midi`, `SND_SERIAL_GENERIC`).
- **USB:**
  - ChipIdea / EHCI host on H1 and OTG, with the MXS PHY;
  - `USB_GADGET` + S1R72V27 + configfs functions (UAC1, UAC2, MIDI, FS, ACM, NCM, ECM, mass storage, HID);
  - `SND_USB_AUDIO`, HID generic + `hidraw`, evdev.
- **Network:** FEC + SMSC PHY, IPv4.
- **Display:** etnaviv, imx-drm + IPUv3 + LDB + the LVDS panel, fbdev emulation with `DRM_FBDEV_OVERALLOC`, PWM backlight.
- **Storage:** eMMC (uSDHC3) and USB storage, with VFAT and exFAT.
- **Thermal, watchdog and logs:** tempmon + OCOTP + hwmon, `imx2_wdt`, SNVS RTC, pstore / ramoops.
- **Userspace interfaces:** `IKCONFIG_PROC`, `/dev/mem`, i2c-dev, GPIO cdev v1 + v2, the ALSA sequencer with hrtimer, `CONFIGFS_FS`.
- **Measurement:** `PERF_EVENTS` + `HW_PERF_EVENTS`, `FTRACE` with the osnoise and timerlat tracers, and PSI. The same measurements run on both images.
- **Kept equal to the full image on purpose (not hardware):** `VDSO`, `KUSER_HELPERS`, `STRICT_KERNEL_RWX` + `DEBUG_ALIGN_RODATA`, `CPU_ISOLATION` and a few core defaults (the last block of `sp16-min.config`). This way an A/B of full against min measures the trimming, not these.

## What is out

- **Loadable modules** (`MODULES=n`). No module is shipped today.
- **Other boards' hardware:** about 40 SoC, PHY, PMIC, touchscreen, codec, MFD and USB-network drivers.
- **Dropped SP-16 DT nodes (4 devices, 6 node checks):**
  - the two `usb-nop-xceiv` PHYs, which belong to the disabled HSIC ports;
  - the SNVS LPGPR nvmem;
  - the CAAM crypto block with its two job rings.
- **Filesystems:** ext2/3/4, FUSE and autofs. The unit mounts VFAT and exFAT only.
- **Networking:** crypto, CAAM and the hardware RNG, and `PTP_1588_CLOCK`. IPv6 and netfilter were already off.
- **Other:**
  - VT and console translations, so there is no `/dev/tty0`;
  - the LED class and the power-supply class;
  - `IO_URING`, `SECCOMP`, `CGROUPS`, `UPROBES` and `KEYS`;
  - `CPU_THERMAL`, which does nothing without cpufreq;
  - `COMPACTION` (CMA still migrates pages) and `PSTORE_COMPRESS` (ramoops records are stored uncompressed);
  - `RPS`, `BQL`, `NET_FLOW_LIMIT`, `SMP_ON_UP`, `TASKS_TRACE_RCU` and `LOCALVERSION_AUTO`.
- **Added:** `HIDRAW` is the only symbol that min has and the full image lacks.

**App maintainers, please check the "out" list against your app.** The userspace set was validated with one app on hardware. The items most likely to matter to an app:
- `/dev/tty0` (VT);
- `SECCOMP`, `CGROUPS` and `IO_URING`;
- `PTP_1588_CLOCK`, for AES67 or PTP work;
- ext4 or FUSE on external media;
- `HW_RANDOM`: without it, the time to `crng init done` and to the first SSH login may differ.

Anything an app needs goes back in `sp16-min.config`, and the must-keep check holds it there.

## Results so far

### Build and QEMU (default against min, same tree)

| | Default | Min | Change |
| :--- | ---: | ---: | :--- |
| `zImage-sp16-dtb` (kernel + built-in initramfs + DTB) | 9,555,823 B | 7,538,927 B | -21 % |
| `=y` symbols in `.config` | 1240 (+ 44 `=m`, never shipped) | 746 | |
| Drivers registered, all buses (QEMU sabrelite) | 232 | 84 | -64 % |
| Initcalls (`System.map`) | 611 | 378 | -38 % |
| Platform devices bound (QEMU) | 63 | 59 | the 4 missing are the dropped nodes above |
| Kernel threads at the shell (QEMU) | 81-82 | 79-80 | about the same |
| Printk time of the first userspace instruction (QEMU TCG, 8 boots each) | median 1.20 s | median 0.92 s | about -23 %; noisy, direction only |

- Image size, symbols and initcalls are from this tree. The QEMU rows were measured on the previous main (before the four USB-audio patches 0054-0057), with the same two configs.
- The DTB is byte-identical between the two images. The default `.config` is identical to main's, apart from the build-time paths.
- QEMU does not model the panel, the GPU, the codecs, the S1R72V27 or the real eMMC. Those drivers are checked statically only, by the coverage tool.
- `tests/qemu-smoke.sh` and the app-start check (`tools/qemu-init612.sh`) pass on min.

### On a unit (2026-12-19)

One boot of each image, on the same unit, with the same app and project. Audio ran at a 32-frame period × 2 for a 10-minute soak.

| | Full (main) | Min |
| :--- | ---: | ---: |
| Average audio block | 281 µs | 274 µs |
| Worst block | 797 µs | 817 µs |
| Xruns over 10 min | 0 | 0 |

- **What this shows:** no regression. Differences under about 10 µs per block between single boots are within boot-to-boot spread, so this is not a speed claim. Two or more boots per image are needed for that.
- **Everything the unit uses still worked on min:** the panel, audio, the network, USB and the GPU.
- **Expected win:** a smaller image (faster kexec copy and decompression) and fewer initcalls. Little or no change in audio CPU is expected, since the trimmed drivers never ran on the audio cores.

## Known issue: early-boot freeze (under investigation)

An intermittent freeze early in boot was seen twice on the unit:
- once with the **full** main kernel plus `imx_sdma.ssi_ring_cache=1`;
- once with **min**.

Both times the watchdog reset the unit and the next boot was fine. There was no pstore record. **It is not shown to be min-specific.**

A related QEMU note, with no link established: under `-icount shift=0` with 4 vCPUs, the min image twice stalled in `stop_machine` (an RCU stall report) right after "Freeing unused kernel image", in the strict-RWX pass. The full image got through. This matches the known instruction-counting artifact, where a spinning stopper starves its peers on serialized vCPUs. Plain TCG boots pass.

## Follow-ups (each a separate one-line A/B)

1. `VDSO` off. On the i.MX6 the vDSO has no usable clock and falls back to a system call.
2. `KUSER_HELPERS` off, once every binary is known to be built for ARMv7.
3. `STRICT_KERNEL_RWX`: a hardening trade-off.
4. `IRQ_TIME_ACCOUNTING` on, for exact irq/softirq columns in `/proc/stat`.
5. `ARM_GLOBAL_TIMER` as `sched_clock` / clocksource instead of the 3 MHz GPT.
