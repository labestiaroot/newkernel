# Ember16 boot: how apps start on the TORAIZ SP-16

Ember16 boot is the boot menu that starts EMBER16 and other apps on a Pioneer DJ TORAIZ SP-16. It never writes to the
unit's NAND: stock U-Boot and the stock kernel stay exactly as they are, and every app lives in its own folder. The
same menu is meant to start every community app (EMBER16, SP16:LIVE, DriftOS), so this page also describes how an
app folder is set up.

## 1. The boot chain

1. Power on: stock U-Boot loads the stock Linux 3.0.101 kernel from NAND. Nothing here changes that.
2. Stock's start script hands over to the boot menu in one of two ways:
   - **USB stick:** stock's own `autoexec.bin` hook. When a stick with `autoexec.bin` in its root is mounted, stock
     decrypts that image with the unit's own key, mounts it and runs `./autoexec.sh <stick folder>`. This needs no
     change to the unit at all.
   - **Internal (eMMC):** the same image in `/mnt/emmc/sp16boot/autoexec.bin`. Stock's start script has to look there; a unit whose
     script does not starts from the stick. This folder has no tool for that (it would mean a firmware update).
3. `autoexec.sh` copies the menu and the runner to RAM (`/tmp/bootmenu`), starts `runner.sh` detached and returns at
   once. Stock's own application starts as usual meanwhile.
4. `runner.sh` waits until stock has taken the front panel, then:
   - **MODE held at power-on:** shows the menu (`ember16boot menu`), drawn on the SP-16's screen and driven by the
     panel.
   - **otherwise:** starts the default app right away.
5. To start an app, the runner stops stock's application (always with SIGKILL), points `/root/data` at the app's
   data folder and runs the app. When the app quits, the menu comes back. BACK pressed twice in the menu starts
   the stock software. POWER on any of the menu's screens, also during the countdown, switches the unit off. Pressed while the
   menu installs, updates or removes something, it does so when that is done. If the data folder cannot be made (the stick is
   full or write-protected), the app is not started and the menu says so.

**The way back is always a power cycle:** the unit boots stock and the menu again. On top of that, 3 crashes right
after start in a row make the runner start the stock software instead of the app.

## 2. Where things live

The session folder is the stick's root or `/mnt/emmc/sp16boot` (the "folder" below).

```
<folder>/
  autoexec.bin          the encrypted image: autoexec.sh, runner.sh, ctl.sh, the menu program
  bootmenu.conf         menu settings (optional)
  bootmenu.last         the last choice, "<id>@<source>"
  bootmenu.log          the session log (one older copy kept as bootmenu.log.1)
  apps/
    <id>/               one folder per app; <id> is the folder name
      app.ini           what the app is and how to start it
      <exe>             the app's program
      ...               anything else the app needs
  Plugins/              plug-ins (CLAP, LV2), shared by every program that uses them (optional)
```

**The stick's programs in an internal session.** With the menu on the internal storage and a stick in, the list also has the
programs in the stick's `apps/`, tagged USB STICK. They run from the stick (RUN FROM USB, or PLAY) with the stick as their
session folder: `BOOTMENU_STICK`, the data folder, `<id>.conf`, `kernel/`, `k612.boots` and `bootmenu.next` are the stick's, exactly as
when the stick's own menu starts them. So nothing has to be installed to be used, and nothing is written to the internal storage
except the menu's own log and `bootmenu.last`, which then reads `<id>@usb`. INSTALL TO INTERNAL stays a choice.
- At power-on after `<id>@usb`, the menu gives the stick up to 6 seconds to be mounted, any button skips it. Without the stick the
  list comes up and says so. (With `default=none` too: a 6.12 program leaves its `bootmenu.next` on the stick.)
- A stick put in or pulled while the list is on the screen: the list follows.
- The stick pulled while one of its programs runs: that program is ended and the list comes back. The internal session goes on.
- A program that is in both places is listed twice. `<id>` alone means the internal copy, `<id>@usb` the stick's.
  INSTALL TO INTERNAL makes the internal copy the default when `default=` named the stick's.

**Plug-ins.** Once something is installed inside, the list ends with PLUG-INS. INSTALL TO INTERNAL and UPDATE FROM USB copy the
stick's `Plugins/` to `/mnt/emmc/sp16boot/Plugins/` the way an app is installed: a finished copy, every file checked by SHA-256,
then swapped in, and put right at the next start if the power goes. Plug-ins that are only inside are kept. A plug-in that the stick
replaces takes its `.sha256` with it. No backup is kept, so UPDATE names what it replaces and asks first. REMOVE deletes the
internal folder, never the stick's. `ember16boot plugins-install` and `plugins-remove` do the same without a screen.

`bootmenu.conf` (one `key=value` per line, `#` comments):

| Key | Meaning |
|---|---|
| `default` | The app to start when MODE is not held (`<id>`, `<id>@usb` for the copy on the stick, or `none` for "always show the menu"). |
| `show_official` (`show_stock`) | `1` lists the stock software in the menu, `0` hides it. |

## 3. `app.ini`

One `key=value` per line, `#` comments, unknown keys ignored. The keys follow the community boot menu format that
other SP-16 apps already use, so an existing app folder works unchanged.

| Key | Meaning |
|---|---|
| `name` | Shown in the menu. |
| `description` | Shown under the name. |
| `exe` | The program, a file name in the app folder (no `/`). `exe=official` means "the stock software, with this app's `preload`/`env`". |
| `args` | Command-line arguments. |
| `data` | The app's data folder, relative to the session folder; it is mounted at `/root/data` while the app runs. `none` = no data folder. |
| `run_from` | `ram` (default): copied to RAM before it runs. `stick`: run in place. |
| `env` | `NAME=value`, repeatable; `${STICK}` and `${APP_DIR}` are replaced. |
| `conf`, `prefix` | A `<id>.conf` file whose `key=value` lines become environment variables `<PREFIX><KEY>`. |
| `preload` | A library in the app folder, put in `LD_PRELOAD`. |
| `hidden` | `1` = not listed (can still be started with `ctl run`). |

The app gets `BOOTMENU_STICK`, `BOOTMENU_APP_ID`, `BOOTMENU_APP_DIR`, `BOOTMENU_UNIT=sp16` and `HOME` (its data
folder). When the app exits, the menu comes back.

## 4. Control over the network

`ctl` (in `/tmp/bootmenu/bin`) talks to the running session:
`ctl status | menu | run ID[@stick|@usb|@embedded] | start | official | stop | update [ID[@usb]] < BIN | list | log [N] | follow`.
A program that `run` or `start` does not find brings up the menu.

## 5. Building the image

`boot/build.sh` builds the menu program, and `boot/build_image.sh` packs `autoexec.bin`. The image has to be encrypted
with the target unit's own device key, which is read from the file named by `E16_KEYFILE`. That key is never stored
in this repo and must not be shared: every builder uses their own unit's key.

The shared contract all SP-16 apps are meant to follow (draft) is in [BOOT-CONTRACT.md](BOOT-CONTRACT.md).

## 6. Linux 6.12 apps (in progress)

The developer group agreed that every app will run on mainline Linux 6.12, still picked in this menu and still
without writing NAND. The menu starts 6.12 from RAM (kexec) out of stock Linux:

1. stop the running app and sync;
2. make the eMMC and the stick read-only (abort and go back to the menu if that fails);
3. take secondary CPUs and the network down;
4. load the kexec module (`kexec_ram.ko` from the newkernel project) with the 6.12 image and the command line.

This launch has been tested on a real unit: 6.12 is up with SSH in about 10 seconds. A power cycle returns to stock
and the menu.

Planned `app.ini` additions (being built; the format may still change):

| Key | Meaning |
|---|---|
| `kernel` | `stock` (default) or `6.12`. |
| `image` | The 6.12 kernel image in the app folder (otherwise a shared one). |
| `version` | Shown in the menu. |

For a `kernel=6.12` app the menu adds `sp16_app=<id>` to the 6.12 command line; 6.12's startup then runs that app's
`exe` from its folder.

Things learned on the hardware that every app should know:
- Stock's `reboot` (and `reboot -f`) can hang the unit. A watchdog reset (`/dev/watchdog` opened and not fed)
  restarts it cleanly in about 75 seconds.
- Stop the app and sync before any forced restart: files left open across a reset can damage the FAT volume.
