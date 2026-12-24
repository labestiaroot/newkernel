# Display, GPU and GPU power

Labels are explained in the [README](./README.md).

## 1. LCD timing and the console

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock panel timing (CWX4352, LVDS): 33 MHz pixel clock, horizontal back/front porch 16/210 and HSYNC 30; vertical back/front 10/22 and VSYNC 13; HSYNC and VSYNC **active low**, DE **active high**, data on the negative edge, SPWG 18-bit. Totals 1056 × 525, 59.5 Hz. | GPL (`linux-3.0.101/drivers/video/mxc/ldb.c`, mode `LDB-WVGA`) | 2026-12-18 |
| With generic 800×480 porches (HSYNC 128 + back porch 88, VSYNC 2 + back porch 33) the picture on the unit was **shifted right** although fb0's content was correct. With stock's numbers a test card sits right. `main` now has these porches and the polarity properties (#24); [#27](https://github.com/labestiaroot/newkernel/pull/27) carries the same. | measured | 2026-12-18 |
| Stock has no framebuffer console (`FRAMEBUFFER_CONSOLE` not set). On 6.12 with fbcon on, console text drew over the app's splash. With fbcon off, the fbdev emulation sets no mode until asked, so a tool that draws on fb0 must pan to page 0 and unblank first. | GPL (`.config`) + measured | 2026-12-18 |
| `DRM_FBDEV_OVERALLOC=200` makes fb0 two pages tall (800 × 960), so a CPU-drawn app can page-flip with `FBIOPAN_DISPLAY`. | measured | 2026-12-18 |
| KMS page flipping on 6.12: smooth at 60 fps, 0 missed frames. A full-screen CPU copy takes 11 ms. Single-buffered drawing flickered. | measured | 2026-12-18 |
| 6.12 drives the LCD through `imx-drm` (IPU and LDB) and `panel-lvds`; the second IPU is disabled on `main`. Overlay planes, the colour key and the colour matrix are untested on a unit. | code (`main` DTS) | 2026-12-18 |
| Before patch 0125 the first page flip after about five seconds without one was reported as done at once, while the old picture was still on the panel: DRM switches the end-of-frame interrupt off after that time, and an old event was waiting when it came on again. An app with two buffers may then draw into the one on the panel for up to a frame. | 6.12 src + host model; not run on a unit | 2026-12-23 |
| Before patch 0110 each page flip moved the DRM frame counter by **two** and cleared the time of the last frame until the next one. An app that paces itself by `drmCrtcGetSequence` or `drmWaitVBlank` saw frames that never were. Apart from the flip after a rest (above), the time in a flip event was right. | 6.12 src + host model; not run on a unit | 2026-12-23 |
| Before patches 0111-0114 the planes had four faults: alpha from address 0 after a flip (`RGB565_A8` and its kind), BT.709 video with the colours of BT.601, `XRGB1555` and other formats on offer without a set-up, and a see-through overlay that could be opaque for one frame during a flip, or when it was hidden or brought to the front. There is one colour matrix: two planes with video share the encoding of the primary plane. | 6.12 src + host model; not run on a unit | 2026-12-23 |
| On stock, the visible app picture is on the overlay `fb1` (800 × 960 RGB565, double-buffered: the pan offset gives the shown half); `fb0` holds the boot splash underneath. A tool that dumps fb0 on stock sees the splash, not the app. | measured | 2026-12-07 |
| **Colour matrix for the whole screen** (patch 0143): the CRTC's `CTM` property. The display applies it on the way to the panel, so dimming below the lowest backlight step, another white point, red light only or greys cost no CPU or GPU time and no redraw. Factors go from -4 to 3.99, in steps of 1/256 up to 1.99. It is refused together with a plane that shows video, because there is one converter. It stays when the app ends, so an app has to set it back. | 6.12 src + 0143, host model; not run on a unit | 2026-12-24 |
| **Colour key** (patch 0148): the planes' `colorkey` property, `0x1RRGGBB` = on, `0` = off. The plane in front does not show that colour. An `RGB565` overlay with holes then needs half the memory traffic of one with `ARGB8888`. Give the colour as it was drawn, the driver rounds it to the format. It does nothing to a picture that has alpha or is video, and nothing to the plane behind. It stays when the app ends, so an app has to set it back. | 6.12 src + 0148, host model; the way colours are filled up: NXP's userspace; not run on a unit | 2026-12-24 |
| Before patch 0142 a change of the overlay (place, order, alpha, video encoding) could reach the panel in parts, or a frame before the pictures of the same commit. The display processor takes its registers over when a frame starts, and the driver asked for it after each single change. A channel turns to its next picture earlier, when it has read the last one to the end. Now a commit asks once, and one that changes more than its pictures waits until its channel reads: up to 1.4 ms (the blank lines), or up to the overlay's next start if the overlay gets another picture too. So draw a new overlay picture early in the frame, or leave the picture and only move it. Commits that only change pictures never wait. | 6.12 src + NXP's reference manual (IMX6DQRM Rev. 2, 37.4.12.6) + host model; not run on a unit | 2026-12-24 |
| **Gamma curve for the whole screen** (patch 0149): the CRTC's `GAMMA_LUT` property, 256 entries, applied after the colour matrix at no CPU or GPU cost. The chip has one curve for red, green and blue, made of 16 lines, so a table that treats the colours differently or that falls is refused. It stays when the app ends, so an app has to set it back. NXP's manual gives the range of the lines' input as 0 to 383 in its tables and as nine bits in one sentence; we use the tables, as NXP's test program does. | 6.12 src + 0149, IMX6DQRM Rev. 2 (37.4.9.6), NXP's `mxc_fb_test`, host model; not run on a unit | 2026-12-24 |

## 2. GPU (etnaviv + Mesa)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| etnaviv binds all three cores in the PU domain: **GC2000 rev 5108** (3D), GC320 (2D), GC355 (VG). The VPU stays off (CODA needs its firmware). | measured | 2026-12-18 |
| Mesa 26.2.8 (etnaviv + kmsro) `kmscube` on `card0`: **59.5 fps**, GLES 2.0, smooth on the panel. | measured | 2026-12-18 |
| **`kmscube` quits at once when its stdin is at EOF** (for example when started from a non-interactive SSH command). Hold stdin open: `sleep 30 \| kmscube`. | measured | 2026-12-18 |
| GPU clocks under 6.12 read 528 / 594 / 480 MHz, the same as stock. | measured | 2026-12-18 |
| Audio while the GPU draws: 44,099.86 Hz, 0 xruns. | measured | 2026-12-18 |
| etnaviv stalls when the app reuses a vertex buffer the GPU is still reading. One vertex upload per frame took the app's GL time from 5.1 to 1.4 ms per frame. | measured | 2026-12-18 |
| **Mesa's kmsro path copies the whole frame** from the render buffer to the scanout buffer on every swap. A small Mesa patch that copies only the boxes drawn that frame took GL time from 1.4 to 0.96 ms per frame (stock's galcore: 0.7) and DDR traffic while playing from 398/146 to about 300/72 MB/s (read/write). The audio penalty of GPU drawing versus CPU drawing dropped from about 30-36 to about 6 µs per audio block. The patch is userspace, so it is only described here; details and raw data in [#25](https://github.com/labestiaroot/newkernel/pull/25) section 8. | measured | 2026-12-18 |
| `ETNA_MESA_DEBUG=perf` costs a lot of CPU. Never leave it on. Other Mesa debug options (`no_supertile`, `no_ts`, `linear_pe`) did not change the audio cost. | measured | 2026-12-18 |
| On stock, the Vivante galcore stack draws GLES 2 on the overlay through its fbdev EGL at 59.6 fps (vsync-locked); its 2D core blit path did not save CPU for CPU-drawn rectangles (cache cleaning cost as much as the conversion). | measured | 2026-11-22 |

## 3. GPU power (VDD_PU)

The detail is in the commit messages of [#28](https://github.com/labestiaroot/newkernel/pull/28) and [#36](https://github.com/labestiaroot/newkernel/pull/36).

### What stock does

| Fact | How we know | Date |
| :--- | :--- | :--- |
| All three core LDOs run in **bypass** (no `ldo_active=` on the command line, so the PFUZE100 init picks bypass). SW1AB and SW1C sit at 1.25 V for the 996 MHz point; the SoC sees the PMIC rails directly. | GPL (`arch/arm/mach-mx6/cpu.c`, `mx6q_sabresd_pmic_pfuze100_200.c`, `cpu_op-mx6.c`) + stock regs | 2026-12-17 |
| The PU rail is the **internal anatop PU LDO** fed from SW1C, never a PMIC rail switch. Stock **power-gates it many times a day**: after 300 ms of GPU idle galcore turns VDDPU off (PU LDO target 0x00) and back on (0x1f, FET full on) on the next draw. The order is: power on = target 0x1f, 150 µs, clocks, GPC power-up request, enable the brownout bit; power off = brownout bit off first, GPC power-down request and wait, **then** target 0x00. | GPL (`arch/arm/mach-mx6/mx6_anatop_regulator.c`, `drivers/mxc/gpu-viv/.../gc_hal_kernel_os.c`) | 2026-12-17 |
| `REG_CORE` (`0x020C8140`) on stock while drawing: `0x007C3E1F` (ARM, PU, SOC all 0x1f = bypass). `MISC2` on stock: `0x002F2F2F`. Stock's `vddpu` at rest reads "disabled", i.e. PU target 0. | stock regs | 2026-12-17/18 |
| What 6.12 inherits therefore depends on the GPU at the moment of kexec: idle (> 300 ms) = PU field 0x00 and the domain powered down; drawing = 0x1f and the domain up, possibly mid-command. After an idle kexec, 6.12 read `REG_CORE = 0x007C001F` (PU off). | GPL + measured | 2026-12-17/18 |

### What 6.12 does, and the traps

| Fact | How we know | Date |
| :--- | :--- | :--- |
| `anatop-regulator` sets its bypass flag only if the PU field is 0x1f at probe. After an idle handoff (0x00) it would enable the LDO with a *regulating* selector (1.25 V out of 1.25 V in, no headroom), a state stock never uses. `regulator-allow-bypass` in the DTS has no effect: nothing in 6.12 calls `regulator_allow_bypass()` for anatop. Fix: an opt-in `pioneer,force-ldo-bypass` so the rail only ever gets stock's two values, 0x1f and 0x00. | 6.12 src (`drivers/regulator/anatop-regulator.c`, `core.c`) | 2026-12-17 |
| **Regulator late cleanup:** 30 s after boot the regulator core disables every regulator that is on, not always-on and has no consumer. With the PU domain deleted from the DTS and the GPU drawing at kexec, that cuts VDDPU **without isolating the PU domain first** (stock always isolates first). `main` now marks `reg_pu` always-on (#24), which avoids it. | 6.12 src + inferred | 2026-12-17 |
| The early "freeze with the PU domain" on 6.12 most likely came from the cpuidle WAIT trap (a sleeping wait during the PU power-up with cpuidle on and a dirty `CCM_CLPCR` after kexec), not from the rail. The fix commit changed four things at once, so the record cannot say which one it was. With cpuidle off and the rails pinned, the PU domain came up cleanly in all three steps. | inferred, then measured (steps passed) | 2026-12-18 |
| Step results: VDDPU 1.25 V in bypass; PU domain held on; etnaviv binds and runs. SoC 39-40 °C idle on the mainline scale (see [`thermal-and-power.md`](./thermal-and-power.md) for why the scales differ). | measured | 2026-12-18 |
| **Gating as stock** ([#36](https://github.com/labestiaroot/newkernel/pull/36), patch 0019): genpd powers the PU domain down once etnaviv has runtime-suspended all three cores, waits for the PGC to clear the power-down request before cutting VDDPU (as stock), clears the anatop brownout-enable bit at probe, and counts power cycles in debugfs. On the unit: 3 boots, **17,212 gating cycles** in one playing boot with no freeze, **wake 0.63-0.70 ms on average (worst 4.0 ms)**, audio unchanged with 0 xruns, PU off 65-75 % of the time at idle (stock about 68 %). | measured | 2026-12-18 |

### Never do this

- **Never read the GPC PGC registers at `0x020DC260` and up from user space.** A `/dev/mem` read of `0x020DC260` on stock (while the app drew) raised an "external abort on non-linefetch" and killed the reading process with a bus error. The unit kept running. Our own GPU power plan had listed these registers as safe to read; they are not. Use the kernel's own view instead (`/sys/kernel/debug/pm_genpd/pm_genpd_summary`, the regulator summary). Reads of anatop `REG_CORE`, `MISC0` and `MISC2` on stock, and `REG_CORE` on 6.12, gave no trouble. (measured, 2026-12-18)
- **Never read GPU (`0x00130000`, `0x00134000`, `0x02204000`) or VPU (`0x02040000`) registers** while the PU domain is off or the GPU clocks are gated (etnaviv autosuspends after 200 ms). A read of an unpowered block can hang the AXI bus. Use etnaviv's debugfs, which takes a runtime-PM reference first. (inferred, i.MX6 behaviour)
- Watch the temperature during every GPU session (see [`thermal-and-power.md`](./thermal-and-power.md)), and have someone at the unit: a bus hang needs a power cycle if the watchdog is not armed.
