# SP-16 shared boot contract (draft 0.5, 2026-12-25)

What a boot menu does and what an app can rely on, so that any SP-16 app (EMBER16, SP16:LIVE, DriftOS) works with any
menu that follows it. MUST, SHOULD and MAY are used as in RFC 2119. Changes since 0.1 are listed at the end; what is
still open is in section 9.

## 1. Principles

1. **Never write NAND.** Stock U-Boot, the stock kernel, the stock root file system and the environment stay
   untouched. A menu, an app or an installer MUST NOT write to `/dev/mtd*`, `/dev/mtdblock*` or `/dev/ubi*`, nor to the
   raw eMMC (`/dev/mmcblk0`, `boot0`, `boot1`). Writing files inside the eMMC FAT volume (`/dev/mmcblk0p1`) is
   allowed (6.5).
2. **A power cycle always gives stock plus the menu.** Nothing an app or the menu does may survive a power cycle
   in a way that stops the unit from booting stock.
3. **One folder per app.** An app owns its folder and its data folder, and never writes into another app's folder
   or into stock's `PIONEER DJ SAMPLER/` folder. Installing or removing an app means copying or deleting its folder.
4. **No app is special.** The menu lists every app the same way, and the unit starts whatever the user ran last.
5. **Every app runs on Linux 6.12** (the newkernel project), started from the menu. Apps for the stock kernel stay
   possible during the move (`kernel=stock`).

## 2. The boot chain

1. Stock U-Boot loads the stock 3.0.101 kernel; stock's start script runs.
2. The menu is started from its session folder (2.2) by one of:
   - **USB stick:** stock's own `autoexec.bin` mechanism, which needs no change to the unit;
   - **internal:** the same image on the eMMC, started by a hook in stock's start script that was installed once.
3. The menu MUST wait until stock's application has taken the front panel before it draws or reads the panel.
4. MODE held at power-on: the menu is shown. Then, if `bootmenu.next` exists (2.3), it is followed once. Otherwise
   **the last app the user ran** (`bootmenu.last`) starts at once. If there is no last app (first boot), or it is gone, or it was the stock software and `show_official=0`,
   the menu is shown.
   - `bootmenu.last` is written every time the user picks an app in the menu (and by `ctl run`). It is not written
     when an app starts because of a crash fallback.
   - **6.12 apps:** before an automatic start the menu shows a 5-second notice ("Starting <name> (Linux 6.12) -
     press any button for the menu"). It also counts automatic 6.12 starts in `<session folder>/k612.boots`: at 3 or
     more the menu is shown instead. A manual pick resets it to 0, and **6.12's startup resets it to 0 once the app
     has started well** (6.4). This stops a broken 6.12 app from restarting the unit for ever.
   - Old menus used a fixed `default=` in `bootmenu.conf`. A menu MAY still honour it as an override ("always start
     this app"), but the normal behaviour is the last app.
5. The menu starts the chosen app (section 5 for stock-kernel apps, section 6 for 6.12 apps).

### 2.1 What the screen shows
1. **Power-on:** the Pioneer DJ / TORAIZ screens from stock, unchanged.
2. **The boot menu:** a neutral SP-16 screen. No app's branding, and every app is listed the same way. The 5-second
   notice before a 6.12 auto-start uses the same neutral look.
3. **The selected app's splash** (`splash=` in its `app.ini`; without one, a neutral "Starting <name>" screen). The
   menu draws it right after the choice. For a 6.12 app the 6.12 startup shows the same file again as early as it can
   (`sp16_splash=` on the command line), so the switch shows the app's splash and not debug output. 6.12's colour
   progress bands appear only on test devices.
4. **The app itself.**

### 2.2 Session folders

| Session folder | Where (on stock) | `sp16_source=` |
|---|---|---|
| USB stick | the stick's root, `/media/usb1/sda1` | `usb` |
| internal | `/mnt/emmc/sp16boot` | `emmc` |

A menu that runs from the internal storage MAY also start the apps of a stick that is in. The stick is then **that app's** session
folder: everything this contract says about `<session folder>` for the app (`BOOTMENU_STICK`, `data`, `<id>.conf`, `kernel/`,
`k612.boots`, `bootmenu.next`, `sp16_source=usb`) means the stick, so the app cannot tell which menu started it. The menu keeps its own
files (`bootmenu.conf`, `bootmenu.last`, `bootmenu.log`) in its own session folder, writes such a choice as `<id>@usb`, and:
- after `<id>@usb` it reads `bootmenu.next` from the stick too;
- when the stick is pulled, it ends the app (as in section 5: stock only with SIGKILL), undoes the bind and shows the menu.

### 2.3 Quitting to the menu, and `bootmenu.next`
- **Every app SHOULD quit to the menu on SHIFT + BACK held for 2 seconds** (asking to save first if the project
  changed). The same combo in every app makes switching feel the same whatever runs.
- A stock-kernel app simply exits; the menu comes back at once.
- A 6.12 app cannot return to the stock-side menu without a restart. Before restarting, 6.12's startup writes
  `<session folder>/bootmenu.next` and syncs. After the restart the menu reads it once, deletes it (and syncs), and:
  - `menu`: shows the menu (so quitting a 6.12 app lands in the menu, not back in the same app);
  - `<id>`: starts that app, as if picked by hand (for "switch to app X");
  - anything else, or an unknown id: shows the menu.
- `bootmenu.next` is one line, at most 64 bytes. A stock-kernel app MAY write it too before exiting, for the same
  effect.

## 3. Folder layout

```
<session folder>/
  autoexec.bin            the menu image
  bootmenu.conf           menu settings (optional)
  bootmenu.last           last choice, one line "<id>@<source>"
  bootmenu.next           one-shot request for the next start: `menu` or `<id>` (2.3)
  bootmenu.log            the menu's log (the menu MUST cap its size)
  k612.boots              automatic 6.12 starts not yet confirmed (2, item 4)
  kernel/                 shared 6.12 files (section 6.1)
  ssh/authorized_keys     test devices only (7.1)
  devaccess.conf          test devices only (7.1)
  apps/<id>/              one folder per app
    app.ini               the manifest (section 4)
    <exe>                 the app's program
  data/<id>/              the app's data, unless app.ini says otherwise
  Plugins/                plug-ins (CLAP, LV2) shared by every app that uses them (optional, 3.1)
```

**App ids:** `<id>` is the folder name and MUST match `^[a-z0-9_-]{1,32}$`. A menu MUST skip a folder whose name
doesn't match, and 6.12's startup MUST check `sp16_app=` against the same pattern before it touches any path.

### 3.1 Shared plug-ins
- `Plugins/` belongs to the player, not to an app. An app MUST NOT delete or replace what is in it without asking.
- Plug-ins run from the stick and MAY be installed on the internal storage too (`/mnt/emmc/sp16boot/Plugins/`), by the menu.
- An app that uses plug-ins SHOULD look in the `Plugins/` of its own session folder first, then in the other storage's.

### 3.2 What the player makes
- Projects, samples and renders that other programs should find go in `<session folder>/PIONEER DJ SAMPLER/`. On the stick that is
  stock's own folder, which stock and the apps share. An app MAY add files there and MUST NOT replace or delete one unasked. This is
  the one exception to 1.3 and 6.5.
- On the internal storage it is `/mnt/emmc/sp16boot/PIONEER DJ SAMPLER/`. Stock's folder there, `/mnt/emmc/PIONEER DJ SAMPLER/`, is
  never written.
- An app that can save on either storage SHOULD let the player choose, and SHOULD NOT change to the other one without saying so.
- A menu never touches these folders: installing, updating or removing an app leaves them as they are.

## 4. `app.ini`

### 4.1 Syntax
- UTF-8 text, one `key=value` per line. Spaces around `=` are ignored. A BOM and `\r` are removed.
- Blank lines and lines starting with `#` are ignored.
- Keys are lower-case letters, digits and `_`. Unknown keys MUST be ignored, so a newer app.ini works with an older
  menu.
- A key given twice: the last one wins, except `env`, which is repeatable.
- Values are at most 255 bytes; a longer line skips the app (with a log line), never a cut value.

### 4.2 Keys

These keys match the format the community boot menu already uses, so existing app folders keep working.

| Key | Required | Meaning |
|---|---|---|
| `name` | yes | Shown in the menu. |
| `description` | no | One line under the name. |
| `version` | no | Shown in the menu. |
| `exe` | yes | The program, a path inside the app folder (`driftos`, `bin/driftos`). It MUST NOT start with `/` or contain `..`. A shell script ends in `.sh`. `official` means the stock software. |
| `args` | no | Command-line arguments for `exe`. |
| `kernel` | no | `stock` (default) or `6.12`. |
| `image` | no | 6.12 only: a kernel image in the app folder, overriding the shared one (for development or pinning). |
| `cmdline` | no | 6.12 only: extra kernel command-line words (letters, digits and `._,:=/+-`), e.g. `maxcpus=1`. |
| `data` | no | The data folder, relative to the session folder. Default `data/<id>`. `none` = no data folder. |
| `run_from` | no | `ram` (default): copied to RAM before it runs. `stick`: run in place. |
| `env` | no | `NAME=value`, repeatable. `${STICK}` and `${APP_DIR}` are replaced. |
| `conf`, `prefix` | no | A `<id>.conf` file whose `key=value` lines become `<PREFIX><KEY>` variables. |
| `preload` | no | A library in the app folder for `LD_PRELOAD` (stock kernel only). |
| `hidden` | no | `1` = not listed; still startable by id. |
| `splash` | no | An 800x480 image in the app folder (24-bit BMP), shown while the app starts (2.1). |
| `needs` | no | Comma list of what the app uses: `network`, `usb-host`, `usb-device`, `midi-din`, `audio`, `panel`, `display`, `filter`. Informational in 0.2. |

### 4.3 Example

```ini
name=DriftOS
description=Sampler and groovebox
version=0.9.2
exe=bin/driftos
kernel=6.12
splash=splash.bmp
needs=audio,panel,display,midi-din,usb-host
```

An app that already keeps its data elsewhere says so, e.g. EMBER16: `data=sp16app-data`.

## 5. Starting a stock-kernel app (`kernel=stock`)

The menu MUST:
1. stop stock's application, only ever with SIGKILL;
2. bind the app's data folder to `/root/data` while the app runs, and undo that exactly once afterwards. If that folder
   cannot be made or bound, the app is not started: never a folder in RAM in its place;
3. run `exe` with `args` and the environment below;
4. when the app exits, show the menu again;
5. after 3 crashes right after start in a row, start the stock software instead.

Environment given to the app:

| Variable | Value |
|---|---|
| `BOOTMENU_UNIT` | `sp16` |
| `BOOTMENU_APP_ID` | `<id>` |
| `BOOTMENU_APP_DIR` | the app folder |
| `BOOTMENU_STICK` | the session folder |
| `HOME` | the app's data folder |
| `BOOTMENU_STANDBY_READY` | the path of a file that does not exist yet, in RAM (5.1). Empty or not set: the menu cannot switch the unit off |

### 5.1 Switching the unit off (POWER, auto standby)
An app MAY do the whole power-off itself (EMBER16 does). An app that does not can hand it to the menu. This is the
handoff the community boot menu 1.3.0 has and DriftOS uses, taken over as it is, so such an app works with any menu:

1. The menu sets `BOOTMENU_STANDBY_READY` to a fresh absolute path in RAM for every start.
2. On POWER the app saves everything and checks each write. If that worked it creates that file, **empty**, stops the
   sound and exits with status **76**. If a write failed it creates nothing and stays on.
3. The menu needs **both** the empty file and the status. With only one of them the unit MUST stay on and the menu says why.
4. The menu undoes the app's binds, ends what still holds the drives, syncs, and makes the internal drive and the stick
   read-only (or unmounts them). If one cannot be closed the unit MUST stay on: everything writable again, and a message.
5. Only then the menu asks the front panel to cut the power (hard mute first, then the standby bit).

The community menu's `BOOTMENU_STANDBY_KEEP_TIMER` (a receipt that is not empty) is an option of that menu. A menu that
does not have it MUST NOT set it and MUST treat a receipt with content as not valid.
POWER pressed in the menu itself SHOULD do steps 4 and 5. The button's bit is active-low: read the released level first.

## 6. Starting a 6.12 app (`kernel=6.12`)

### 6.1 Files
- `kernel/zImage-sp16-dtb` is the shared 6.12 image (zImage with the DTB appended), built and released by the
  newkernel project's CI. `kernel/kexec_ram.ko` is the loader for the stock kernel (GPL-2.0). Each has a
  `<file>.sha256` beside it.
- An app MAY ship its own image (`image=`) for development or pinning. The loader is always the shared one.

### 6.2 What the menu does (in this order)
1. Check: SHA-256 of the image and the loader; stock kernel release `3.0.101*`.
2. Build the command line (6.3).
3. **Mute the analog outputs** (the front panel's hard-mute) before anything is stopped, so nothing pops.
4. Stop the current app and stock's application (SIGKILL), draw the app's splash (2.1), write and close
   `bootmenu.last` and `bootmenu.log`, `sync`.
5. Make every mounted eMMC and stick file system read-only (or unmount it). If one stays writable: abort, unmute and
   go back to the menu, while the network is still up.
6. Take CPUs 1-3 offline and check that only CPU 0 is online.
7. Take `eth0` down, then load the loader with the image path, `atags_addr=0`, the command line and
   `wdt_timeout_sec=60`.

The menu MUST log each step to RAM, and to its log before step 5. It MUST NOT keep any value it reads on the unit
(address, MAC) in files.

### 6.3 Command line given to 6.12

| Item | Value |
|---|---|
| `nohz_full=3 rcu_nocbs=3` | real-time isolation of core 3 |
| `panic=10` | reboot 10 s after a panic (back to stock) |
| `sp16_app=<id>` | the app to start |
| `sp16_source=emmc\|usb` | where the session folder is (2.2), so 6.12 doesn't depend on stock's mount paths |
| `sp16_folder=<path>` | the session folder, relative to the root of that volume (`sp16boot`, or empty for a stick root) |
| `sp16_ip=<addr>/<prefix>` | stock's current eth0 address, if any: a fallback, 6.12 tries DHCP first (6.4) |
| `fec.macaddr=0x..,..` | stock's eth0 MAC, read at launch |
| `sp16_contract=0.2` | the contract version |
| `sp16_splash=<path>` | the app's splash, relative to the session folder (if it has one) |
| `sp16_dev=ssh,telnet,http` | test devices only: the remote services 6.12 brings up (7.1) |

### 6.4 What 6.12's startup does (the newkernel init)
1. **Take over the watchdog first:** open `/dev/watchdog` and keep feeding it, before anything else, because the
   loader armed it for 60 s. A hang before this point resets the unit back to stock.
2. Show `sp16_splash=` if given; colour bands only with `sp16_dev=`.
3. Bring up the console and the network: **DHCP on eth0 first** (BusyBox `udhcpc`, a few seconds), and only if that
   gets no lease, the address in `sp16_ip=` (or the link-local fallback). A unit that powers on straight into a 6.12
   app never ran DHCP on stock, so `sp16_ip=` may only be stock's fixed boot address. On test devices, start the remote
   services (7.1) on whatever address eth0 ended up with.
4. Check `sp16_app=` against `^[a-z0-9_-]{1,32}$`, mount the volume named by `sp16_source=` (6.5), and read
   `apps/<sp16_app>/app.ini`.
5. Start `exe` with `args`, the same environment as in section 5 (paths as seen on 6.12) plus
   `BOOTMENU_KERNEL=6.12`.
6. Once the app is running well, reset `<session folder>/k612.boots` to `0` and sync.
7. When the app exits, or if it cannot be started: write `bootmenu.next` (`menu`, or the id the app asked for),
   sync, then back to stock (6.6).

### 6.5 Storage on 6.12
- 6.12's startup mounts the eMMC FAT volume (`/dev/mmcblk0p1`) and the stick **read-write**.
- An app writes only inside its own data folder (and its own app folder if it must). Never into another app's
  folders, never into `PIONEER DJ SAMPLER/`, never to the raw eMMC or NAND (1.1).
- Before any restart: stop the app, `sync`, then remount read-only or unmount.

### 6.6 Back to stock
- An app that wants to quit to the menu exits; 6.12's startup then restarts the unit.
- **On 6.12** the restart is `reboot -f` (the 6.12 `imx2_wdt` restart handler asserts the watchdog reset at once) or
  the watchdog with a 1 s timeout. Expected round trip back to the menu: about 12-15 s (to be confirmed on hardware).
- **On stock 3.0.101**, `reboot` and `reboot -f` can hang the unit and MUST NOT be used. A restart from stock is a
  watchdog reset (open `/dev/watchdog`, stop feeding it; about 75 s with stock's 60 s timeout).
- Before a restart: stop the app, `sync`, unmount (or make read-only) every writable file system.
- **Later:** on 6.12, switching from one 6.12 app to another may skip the restart entirely, by having 6.12's startup
  (or a small supervisor) start the next app directly.

## 7. Safety rules (every app and menu)
- **NAND and raw eMMC:** never written (1.1).
- **Restart:** as in 6.6, always after stop + sync + read-only.
- **Audio:** mute the analog outputs before stopping an app that plays audio, or before a switch.
- **GPIO:** never read the pins on the forbidden list (the newkernel project's H-05 list; pin 93 cuts the power).
  Only the owner of a pin drives it.
- **Front panel:** respect the panel protocol's limits (LED values, sync byte). Never write the panel's chip select 0.
- **Logs:** cap their size; never keep a file open across a restart.

### 7.1 Remote access on test devices

Test devices (the developers' own units) MUST keep remote access through every stage: the menu on stock, the
switch, and the app on 6.12. Users' units have none of it unless they turn it on.

| Service | On stock (menu, stock-kernel apps) | On 6.12 (startup + app) |
|---|---|---|
| **SSH** | Dropbear, keys only, port 22 | Dropbear, keys only, port 22 |
| **Telnet** | `telnetd`, port 23 | `telnetd` (BusyBox), port 23 |
| **HTTP monitor** | status pages (log tail, menu state, the running app) | BusyBox `httpd` + a read-only CGI (below) |

Rules:
- **Turned on by the unit, not the build.** `devaccess.conf` in the session folder: `ssh=1`, `http=1`,
  `http_port=8080`, `telnet=1`. A bare `devaccess` file turns on **SSH and HTTP only**. **Telnet needs an explicit
  `telnet=1`.** Without either file, nothing listens. The same release image works on test devices and users' units.
- **SSH keys:** `<session folder>/ssh/authorized_keys`, one file per unit. Never on the command line, never inside an
  image. On 6.12 the startup reads the same file from the mounted session folder. A RAM-only host key is fine.
- **Across the switch:** the menu stops its own listeners at the read-only step (they keep files open) and passes
  `sp16_dev=` to 6.12, which brings the same services up again on the same address before it starts the app.
- **HTTP monitor on 6.12:**
  - 6.12's startup writes system status to `/run/sp16-status.json` (tmpfs): uptime, CPU, temperature, kernel log
    tail.
  - An app MAY write `/run/sp16-app-status.json`: version, audio xruns, DSP load, its own log tail.
  - BusyBox `httpd` with a small read-only CGI serves both. No extra programs.
  - It only shows state and logs, never changes settings or starts things. Control stays on SSH / telnet (`ctl`).
- **Telnet has no password:** test devices on a trusted network only.

## 8. Versioning
- This contract has a version (`sp16_contract=`). A menu MUST ignore unknown `app.ini` keys and 6.12 MUST ignore
  unknown command-line items.
- An incompatible change raises the major number.

## 9. Decided, and still open

Decided in 0.2:
1. **Saving on 6.12:** the eMMC FAT volume is read-write on 6.12; apps write only in their own folders (6.5).
2. **Back to the menu:** `reboot -f` / a 1 s watchdog on 6.12, about 12-15 s (6.6). To be measured on hardware.
3. **The menu stays on stock** until the panel and display drivers are solid on 6.12.
4. **Shared kernel:** one `kernel/` image from newkernel CI; `image=` for development and pinning.
5. **SSH keys:** read from the session folder by 6.12 itself (7.1).
6. **HTTP monitor:** status files in `/run` + BusyBox `httpd` (7.1).
7. **USB device identity on 6.12:** the stock ids, "PIONEER DJ TSP-16 MIDI", for every app, so computers and DAWs
   see the same device whatever runs. An optional `app.ini` override may come later.

8. **Repo and licence:** no separate shared repo. **Each app keeps its own copy** of the menu and this contract in
   its own repo, and may adapt the menu. What keeps them compatible is this contract: a menu that follows it can
   start any app that follows it, whichever repo it came from. Changes to the contract are agreed between the three
   teams and raise its version (8). The contract and the menu are **MIT** (so every app can use them, whatever its own
   licence); the kexec loader stays **GPL-2.0**, as the Linux kernel requires.

Still open:
1. **Switching between 6.12 apps without a restart** (6.6, later).

## Changes since 0.4
- 2.2: a menu on the internal storage may start the stick's apps, with the stick as their session folder.
- 3, 3.1: `Plugins/`, shared by the apps, on the stick and on the internal storage.
- 3.2: where the player's projects, samples and renders go on either storage.

## Changes since 0.2
- 5.1: the power-off handoff (`BOOTMENU_STANDBY_READY`, status 76), and POWER in the menu. (0.3 = the menu on 6.12.)

## Changes since 0.1
- 1.1 also forbids raw eMMC writes; files on the eMMC FAT volume are allowed.
- App ids are `^[a-z0-9_-]{1,32}$`, checked by the menu and by 6.12.
- `exe=` may be a path inside the app folder (no leading `/`, no `..`).
- Default data folder is `data/<id>`.
- 6.2: mute before stopping, close `bootmenu.last` too, draw the splash.
- 6.3: `sp16_source=emmc|usb`; `sp16_folder=` is relative to that volume.
- 6.4: the watchdog keeper is step 1; `k612.boots` is reset by 6.12 after a good start.
- 6.5 / 6.6: storage read-write on 6.12; the restart on 6.12 is `reboot -f` or a 1 s watchdog.
- 7.1: telnet only with `telnet=1`; HTTP monitor design.
- 6.4: DHCP on eth0 first, `sp16_ip=` only as the fallback.
- 2.3: SHIFT + BACK held 2 s quits to the menu in every app; `bootmenu.next` (`menu` or `<id>`) so quitting a
  6.12 app lands in the menu after the restart.
- Section 9 resolved: each app keeps its own copy of the menu; MIT for the contract and the menu, GPL-2.0 for the kexec loader.
