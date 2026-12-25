# `hw-check/`: guided hardware check

An app for Linux 6.12 that checks a unit's hardware without a network or a
serial console. It runs on the SP-16 and the DJS-1000 and saves its results on
the volume it was started from. It takes about ten minutes.

## Installing

Build it with a hard-float ARM compiler:

```sh
make -C bootmenu-app/hw-check CROSS_COMPILE=arm-linux-gnueabihf-
```

Copy `app.ini`, `run.sh`, `splash.bmp` and the built `hw-check` to
`apps/hw-check` of the session folder. [Starting an app](../README.md#starting-an-app) explains how to
start it with `launch-kernel.sh --app hw-check`.

## Choosing the tests

The app runs every test by default, the same as with `--all`. To run only some,
add their names to `app.ini`. No rebuild is needed:

```ini
args=audio midi
```

| Name | Test |
| --- | --- |
| `lamps`, `controls` | Lamps, then buttons, pads and knobs (DJS-1000) |
| `screen`, `strip` | Screen, touch strip |
| `audio` | Clock rate, then the tones and the input level (DJS-1000) |
| `stability` | One minute of audio |
| `midi`, `network`, `usb-b` | Each port |
| `stick` | Write test on the volume |

The tests keep their usual order. A wrong name runs nothing on the unit's screen
and is written in `report.txt`.

## What it checks

Leave USB-B unplugged when you start the app from the stock software. The last
page says when to connect it.

`run.sh` first records the system and a write test on the volume. `hw-check`
follows with the parts that need a person:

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
muted except during the tones and the input test. Those only run after a muted
run at the right rate without dropouts, and stop at the first tone that is not
clean. Keep headphones and speakers disconnected until the screen asks for them.

For the input test, never connect OUTPUT 2 to INPUT. OUTPUT 2 passes INPUT
through when the unit starts, so that cable could feed back.

At the end, `run.sh` tests the network and offers a USB MIDI device on USB-B
for up to 30 seconds. Then the unit restarts by itself. Do not cut the power
before that, because the report is still being written.

## Reports

Each run makes a new `data/hw-check/report-N` folder. The last page shows its
name:

| File | Content |
| --- | --- |
| `report.txt` | The results of the guided steps |
| `system.txt`, `network.txt`, `usb.txt` | What `run.sh` recorded |
| `dmesg-start.txt`, `dmesg-end.txt` | The kernel log |
| `interrupts-end.txt` | Interrupt counts after the check |

MAC addresses, IP addresses and serial numbers are masked. The app does not
touch the internal flash, the backlight or the watchdog. Its report and a 32 MiB
write test go to the volume it was started from.
