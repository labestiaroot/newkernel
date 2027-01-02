# Pins and USB

"Pin N" is the stock `/dev/gpiodrv` numbering: (bank − 1) × 32 + line, so GPIO5_IO05 = 133. Labels are explained in the [README](./README.md).

## 1. Switchable pins

| Pin | Line | Fact | How we know | Date |
| :--- | :--- | :--- | :--- | :--- |
| 133 | GPIO5_IO05 `SEL_xDSF/THRU` (pad DISP0_DAT11) | Stock's kernel muxes the pad as a GPIO but never sets it; the application drives it. Stock's application writes **1 only when the analog filter is set to MASTER and ACTIVE** (the filter goes into the MAIN analog path) and 0 in every other mode. So "hold 133 at 0 for ever" is not what stock does. [#30](https://github.com/PimpMySP16/newkernel/pull/30) sets 0 at boot and then releases the line to the application. | static (stock application) + GPL | 2026-12-17 |
| 133 | | The audio routing with 133 = 1 has **not** been checked on hardware under 6.12 (no meter, no listening test yet). | - | 2026-12-18 |
| 134 | GPIO5_IO06 `LMT_xOFF/ON` (pad DISP0_DAT12) | Input limiter. Stock's board code drives it 0 at boot ("audio input limit off"). #30 releases it to the application after boot; 1 untested. | GPL | 2026-12-17 |
| 5 | GPIO1_IO05 `MIDI_PASS` | DIN MIDI THRU. Stock's `midi_thru.ko` sets it 1 for THRU. **Stock's THRU also re-muxes the GPIO_7 pad (UART2 TX) to a GPIO driven low**; userspace cannot do that on 6.12, so patch `0241` adds `/proc/midi_through`, which does both steps as stock does. Requesting `MIDI_PASS` alone leaves the UART on the pad and may not pass cleanly. THRU on 6.12 is not checked on a unit. | static (stock module) | 2027-01-02 |
| - | | With #30 the three lines are named (`SEL_xDSF_THRU`, `LMT_xOFF_ON`, `MIDI_PASS`), boot at 0, and the application requests them by name through gpio-cdev. A quit resets MIDI_PASS to 0. Pads get a pull-down so a released line idles at 0. | measured (boot, request, quit) | 2026-12-18 |
| 93 | GPIO3_IO29 | The power latch (`SABRESD_POWER_OFF`). **Never touch it**, not even a read through stock's `/dev/gpiodrv` (its read switches the pin to input). | repo rule + GPL | - |

## 2. Other audio GPIOs at boot (stock)

| Line | Stock action | How we know |
| :--- | :--- | :--- |
| GPIO7_IO12 `audclk_enable` | output 1 (audio clock chip on) | GPL |
| GPIO4_IO30 `dacs-reset` (ADDA_xRST) | 0 for 80 ms, then 1, then 10 ms wait, then left high | GPL |
| GPIO1_IO16 `clock_det` | input | GPL |
| GPIO1_IO06 `sel_ios` | output 0 (USB side select) | GPL |

## 3. USB-A (host port for sticks)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The USB-A socket is on the **OTG controller (`0x02184000`) in host mode**, not on H1. H1 (`0x02184200`) is unused on stock. #13 enables OTG as host on 6.12. | stock regs (`/sys`) | 2026-12-17 |
| VBUS: `USBPWR_EN` = KEY_ROW4 / GPIO4_IO15, over-current `USBPWR_OC` = KEY_COL4 / GPIO4_IO14 (low = fault). Programs find the over-current line by this name; nothing in the kernel uses it. | schematic (#13) | 2026-12-17 |
| On one 6.12 boot a stick failed to enumerate ("device not accepting address", error -71). It worked on other boots. A VBUS switch that is not under control fits this, but it is not proven. | measured (once) | 2026-12-17 |
| After an unplanned watchdog reset, the unit once took a plugged-in USB stick (not a test stick) as its boot session, so the test apps on the eMMC were "not found". Check which session folder the menu used, and never write test files to a stick that isn't meant for tests. | measured | 2026-12-18 |

## 4. USB-B (device port to a computer)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| USB-B is an external **Epson S1R72V27** high-speed device controller on the EIM bus (stock driver `s1r72v27`, `linux-3.0.101/drivers/usb/gadget2/s1r72v27_udc.c`), not the i.MX OTG port. There is no mainline driver. | GPL + schematic | 2026-12-17 |
| Stock's USB IDs: **`2b73:0015` "PIONEER DJ TSP-16 MIDI"**. The app authors agreed to keep these IDs on 6.12 for every app, so computers see the same device. | observed (stock device descriptor) + decision | 2026-12-17 |
| Our 6.12 port ([#20](https://github.com/PimpMySP16/newkernel/pull/20)) is compile-tested only (QEMU has no S1R72V27), and we have not seen it or the copy in `main` (patch 0012) enumerate on hardware under 6.12. Known risks: the IRQ trigger level (inferred as level-low on GPIO4_IO29), the `eim_slow` rate after kexec, ISO IN, and the chip being live at the moment of kexec (unplug USB-B before a test). | build + inferred | 2026-12-17 |
| Port details for whoever tests it: EIM CS0 128 MiB window, stock's six CS0 timing words, `eim_slow` 132 MHz (AXI 264 / 2), reset GPIO4_IO16 (1 ms low pulse), 24 MHz crystal. | GPL + static | 2026-12-17 |
