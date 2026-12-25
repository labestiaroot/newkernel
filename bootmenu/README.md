# SP-16 start menu (bootloader)

One start menu for every SP-16 app: EMBER16, DriftOS, SP16:LIVE and others, on the unit's own Linux 3.0.101 or on Linux 6.12. It is the
menu EMBER16 uses, offered here as the shared one. Nothing of EMBER16 itself is in this folder.

- An app is a folder `apps/<id>/` with an `app.ini` ([boot/BOOT.md](boot/BOOT.md), contract: [boot/BOOT-CONTRACT.md](boot/BOOT-CONTRACT.md)).
- `kernel=6.12` starts it on this repository's kernel through `kexec_ram.ko` (`boot/launch612.sh`); otherwise it runs on the unit's own Linux.
- From a USB stick, or installed on the internal storage's FAT volume (INSTALL TO INTERNAL, UPDATE, ROLLBACK, REMOVE; every copy is checked and a
  power cut leaves the old or the new version). It writes files only: never `/dev/mtd*`, never a raw block device.
- The Pioneer DJ software is always there: BACK twice. Three failed starts of Linux 6.12 in a row: the menu waits.

## State

| | |
|---|---|
| EMBER16, stick and internal, Linux 6.12 | runs on a unit |
| DriftOS 0.0.7 on the unit's own Linux | started on a unit; its picture was hidden under the menu's: fixed here, not tried again yet |
| SP16:LIVE | not tried |
| This tree as it is here | built and tested on a computer only |

## Build and test

`boot/build.sh host` and `tools/boot_install_test.sh <scratch folder>` need only a C compiler, FreeType and zlib. `boot/build.sh` makes the unit's
program; `boot/build_image.sh` packs `autoexec.bin` and needs the unit's key file, which is not here and never will be.

## Licence

AGPL-3.0-only ([LICENSE](LICENSE)), `boot/e16install.*` MIT. A program of its own beside the GPL-2.0-only kernel, not linked with it. The font is
Ember16 Sans (SIL OFL 1.1, [assets/OFL.txt](assets/OFL.txt)); any other can be used.
