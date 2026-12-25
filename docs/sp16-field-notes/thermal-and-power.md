# Thermal and CPU power

Labels are explained in the [README](./README.md).

## 1. Two temperature scales

**Stock and 6.12 report different numbers for the same silicon temperature.** Compare like with like.

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Mainline `imx_thermal` (`imx_init_calib`) uses only the fuse's 25 °C count `N1` (`ANA1 >> 20`) and a universal slope: `T = 28.58 °C + (N1 − N) × c1`, with `c1 = 1 / (0.0015423 × N1 − 0.4148468)` °C per count (as the code computes it; the comment above it prints a different constant). The 28.58 includes a fixed +3.58 °C term. | 6.12 src (`drivers/thermal/imx_thermal.c`) | 2026-12-18 |
| Stock 3.0 (Freescale's anatop thermal driver) interpolates linearly between the fuse's two calibration points: the 25 °C count and the hot count/hot temperature, also in `ANA1`. **Not verified**: that driver is not in the part of Pioneer's GPL release we extracted, so this is our recollection of the Freescale 3.0 code. | inferred | 2026-12-18 |
| On this unit's fuse (25 °C count 1406, hot count 1261, hot point 105 °C) mainline's slope is 0.570 °C per count and the two-point slope 0.552. The two scales then differ by about **4.1 °C at 43 °C, growing to about 4.6 °C at 60 °C**, mainline reading higher: 43.4 °C on 6.12 is about 39.3 °C on the two-point scale. Our other notes and [#36](https://github.com/labestiaroot/newkernel/pull/36) round this to "about 4.5 °C". Most of it is the +3.58 °C term. The exact offset depends on each unit's fuses. | inferred (arithmetic on this unit's fuse value) | 2026-12-18 |
| To settle it: read stock's thermal driver in a full copy of Pioneer's GPL tree, or compare both kernels against an external thermometer on the same unit. | - | - |

## 2. Temperatures seen

All values on this unit, room temperature, no fan. **Each value says its scale.**

| Situation | Reading | Scale | Date |
| :--- | :--- | :--- | :--- |
| Stock at rest, app running | 36-40 °C | stock | 2026-12-17/18 |
| 6.12, GPU held on, idle | 39-40 °C | mainline | 2026-12-18 |
| 6.12, app drawing with the GPU, early (panel on a GPIO chip select, before the GPU fixes) | 44 → 51 °C in a few minutes | mainline | 2026-12-18 |
| 6.12, app with native-SS panel, GPU drawing | 41-47 °C | mainline | 2026-12-18 |
| 6.12, PU gating as stock, app idle | 43-46 °C | mainline | 2026-12-18 |
| 6.12, 32- and 48-frame period runs, project playing, 5-10 minutes | 47-53 °C | mainline | 2026-12-18 |

We stopped GPU tests if the reading rose well above the stock range; our cap was 60 °C. Nothing came close.

| Fact | How we know | Date |
| :--- | :--- | :--- |
| `imx_thermal` defines a passive trip (10 °C under the grade maximum) and a critical trip (5 °C under). It binds **every** cooling device in the system to the passive trip (`imx_should_bind`). Its own cpufreq device needs a cpufreq policy, so `CPU_FREQ` off leaves it out, but **etnaviv registers one for each GPU core**: from the passive trip on, the GPU clock is halved step by step, once a second. The CPU has no such step; above that only the critical trip (shutdown) acts. An earlier version of this note said that nothing is bound to the passive trip. To check on a unit: `ls /sys/class/thermal/thermal_zone0/cdev*`. | 6.12 src | 2026-12-23 |
| With `CPU_FREQ` on, `imx_thermal` waits for a cpufreq policy before it registers (the repo's config note); with it off, tempmon probes and `/sys/class/thermal/thermal_zone0/temp` works. | repo + measured | 2026-12-17 |

## 3. Why no cpuidle, why no cpufreq

| Fact | How we know | Date |
| :--- | :--- | :--- |
| **Two separate cpuidle problems.** (1) The kexec boot freeze: a sleeping wait in early boot with cpuidle's WAIT state on and `CCM_CLPCR` left dirty by stock trapped CPU 0 in WFI (the FEC clock-enable freeze in [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md) #9; also the likely cause of the early PU-domain freeze). (2) Erratum **ERR006687**: on i.MX6Q the FEC cannot wake the CPUs from WAIT, so mainline disables the WAIT state while the FEC interrupts are in use, unless the board has the hardware workaround. The SP-16 uses the FEC. | measured (1, by the repo owner) + 6.12 src (`arch/arm/mach-imx/cpuidle-imx6q.c`) | 2026-12-18 |
| With WAIT unavailable, cpuidle would only add plain WFI, which the idle loop does already. Not worth the risk. | 6.12 src + inferred | 2026-12-18 |
| Stock runs the "performance" governor at a fixed 996 MHz on all cores, and the core LDOs are in bypass with the PMIC rails pinned at 1.25 V. Frequency scaling with the LDOs bypassed would move the PMIC rails under the SoC directly. There is nothing to gain over stock, so cpufreq stays off. | stock regs + GPL + inferred | 2026-12-18 |
| The GPU's PU domain is the one place where gating saves heat (stock gates it about 68 % of the time at idle); see [`display-and-gpu.md`](./display-and-gpu.md). | measured | 2026-12-18 |
