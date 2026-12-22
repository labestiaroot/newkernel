# DJS-1000 diagnostic boot

This is a review build. Physical launch is blocked. The stock preflight
checks a candidate without inserting the module or starting Linux 6.12.

## Reproduce the emulated boot

Use the [kernel build](../../kernel/README.md) with its current embedded
initramfs. From the repository root run

```sh
python3 stock-kbuild/qemu_djs.py --build-dir "$SP16_WORK_DIR/build-kernel-6.12"
```

The runner validates the layout and boots the raw kernel with a temporary
DJS tree on SabreLite. Only that copy enables the console. Never package
that copy for a unit.

Look for Linux 6.12, the DJS model, Stage 3, CPUs 0-3 and the mount check.
PID 1 then reports usable RAM and samples the Cortex-A9 private timer
interrupts across a 50 ms sleep. The 896 to 1024 MiB range allows up to
one eighth of the nominal GiB for kernel reservations. This is a sanity
check, not a memory test. The timer count must increase across all four
cores combined. A missing counter, timeout or failed check blocks a pass.
`DJS_BRINGUP_OK` must precede the final ready and smoke markers.

Without the smoke flag the DJS init reports its result on the panel
and parks. It never starts the SP-16 shell, app, framebuffer paint or
watchdog keeper. Nothing opens the watchdog, so the kernel keeps feeding it
while the unit is parked.
The mount check catches writable flash mounts. It cannot prove that stock
DMA has stopped or that no write occurred before PID 1.

## Visible Stage 3 result

The diagnostic enables only ECSPI1 for panel traffic. Both boards share
the inactive-high updater chip select. Native CS1 and 32-bit mode 1
transfers use PIO at 1.5 MHz with chip select per word.

The panel toggles its ready line, GPIO5_IO31, once per exchange. PID 1
reads it through the GPIO character device and skips an exchange until the
level changes. The first exchange cannot wait for it.

PID 1 sends muted startup frames until the panel's ready line moves and its
reply has a valid CRC.
It then alternates the first two pads at low intensity. Green means the
mount, RAM, CPU and timer checks passed. Red means Stage 3 reached a
failed check. A failed SPI operation, or about a second without a valid
reply, stops the indication. Standby and updater commands are never sent.

The indication starts in Stage 3. It cannot distinguish a failure before
PID 1 from a controller or panel communication failure. QEMU skips panel
traffic. The protocol and chip selection still need physical validation
before relying on this indication.

## Power during diagnostics

The DJS tree leaves the PMIC bus disabled and omits the CPU operating
points. The shared build disables CPU frequency scaling and CPU idle.
Keep the GPC interrupt controller and ARM power domain. Remove the PU
domain and its regulator while the GPU and VPU are disabled. On the
pinned kernel, the GPC driver enumerates every child of `pgc` and can
power up an unused domain at probe. Disabling only its consumers leaves
that path active.

This avoids asking Linux to select a PU voltage. The loader sets the PU
regulator target to bypass before the jump on both boards. Revisit the supplies, operating points and domain
sequencing together before enabling graphics or video acceleration.

## A start that fails early

The loader paints an amber band across the top of the screen before the jump.
It can stay there, since nothing stops the display. The loader arms WDOG1 after its last
check, and the launcher sets 60 seconds on the DJS. The new kernel feeds the
watchdog from its driver's probe onward. If the kernel never gets that far, or
the unit hangs during the jump, it resets to stock by itself. A kernel panic
also restarts the unit, after 10 seconds.

A unit that returns to stock without showing green or red pads therefore
failed before the Stage 3 result. Red pads mean Stage 3 ran and a check failed.
No pads and no reset is ambiguous. The loader may have refused the jump, the
kernel may be running without a panel reply, or the watchdog did not work. A
refused jump leaves the watchdog off and logs its reason in the kernel log.

Stock restarts through WDOG2 instead when it bypasses the internal regulators,
to reset the power chip too. WDOG1 resets only the processor. The SP-16 returns
to stock that way. It has not been tried on a DJS. If it fails, the unit needs a
power cycle, as it would without a watchdog.

## Stock shutdown

The DJS uses the same [launch path](../../bootmenu-app/README.md#launch-path) as
the SP-16. The boot stick stays plugged in. The launcher copies the bundle to
RAM, mutes the outputs and stops the stock software. Once the stock application
has exited and nothing else holds the panel, it mutes again. It then brings
Ethernet down, makes all storage read-only, takes CPUs 1 to 3 offline and loads
the module.

The module first stops the internal flash, on which it can still refuse. It then
stops the same controllers on both boards, in the same order.

A failure the launcher reports after the shutdown started needs a power cycle,
as on the SP-16.

Open items that only a unit can answer:

- Whether the shared shutdown stops everything on a DJS. The loader resets the
  controllers and does not confirm each one. If one keeps running, the new
  kernel can fail at any point, and the watchdog is the way back.
- Whether a WDOG1 reset returns the unit to stock.

## Before any physical test

- Get independent review of the memory ranges, stock shutdown order and
  loader ABI. Confirm live symbol offsets on the exact stock release.
- Review the muted panel indication and its wiring. The stock
  picture can stay on screen after handoff, and the board UART is disabled.
- Review a launch from a bootmenu 1.3.0 session and the watchdog state before
  changing the launch guard. Obtain owner approval for the unit test.

## Recovery and acceptance for a future unit test

On a failed preflight stay on stock and record the failing check. After a
handoff timeout or unexpected reset, stop testing. Once safe to power down,
switch off, remove the test medium while off and cold start stock. If stock
fails to start normally, leave the unit off for recovery review. Do not
retry the image or write a backup over internal storage.

Require repeatable cold starts with observable kernel entry, four online
CPUs, RAM and timer checks, Stage 3 and normal stock operation after each
test. QEMU cannot establish any of those outcomes on a physical DJS.
