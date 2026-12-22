# `hw-check/`: guided hardware check

An app for Linux 6.12 that checks a unit's hardware without a network or a
serial console. It runs on the SP-16 and the DJS-1000 and saves its results on
the volume it was started from. It takes about ten minutes.

## Installing

Build it with a hard-float ARM compiler:

```sh
make -C bootmenu-app/hw-check CROSS_COMPILE=arm-linux-gnueabihf-
```

Copy `app.ini`, `run.sh` and the built `hw-check` to `apps/hw-check` of the
session folder. [Starting an app](../README.md#starting-an-app) explains how to
start it with `launch-kernel.sh --app hw-check`.

## What it checks

`run.sh` first records the system, the network and a write test on the volume.
It then offers a USB MIDI device on USB-B for 15 seconds. `hw-check` follows
with the parts that need a person:

| Step | DJS-1000 | SP-16 |
| --- | --- | --- |
| Screen | Yes | Yes |
| Lamps, buttons, pads and knobs | Yes | No |
| Touch strip | Yes | Yes |
| Audio clock rate, muted | Yes | Yes |
| Tones on PHONES and MASTER, and the input level | Yes | No |
| One minute of audio without dropouts | Yes | Yes |
| MIDI out to MIDI in | Yes | Yes |

On the DJS-1000, the first pad answers yes and the second one answers no. A
question without an answer times out and is recorded as such. The outputs stay
muted except during the tones. Turn the speakers down first.

## Reports

Each run makes a new `data/hw-check/report-N` folder:

| File | Content |
| --- | --- |
| `report.txt` | The results of the guided steps |
| `system.txt`, `network.txt`, `usb.txt` | What `run.sh` recorded |
| `dmesg-start.txt`, `dmesg-end.txt` | The kernel log |
| `interrupts-end.txt` | Interrupt counts after the check |

MAC addresses, IP addresses and serial numbers are masked. The app does not
touch the internal flash, the backlight or the watchdog.
