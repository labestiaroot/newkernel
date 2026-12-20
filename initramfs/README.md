# `initramfs/` — Embedded Minimal Userspace (`/init`, `eth0` SSH & Postcode Bands 4–5)

> **Governance:** `coreDirs` (Production) · [`ADR-002`](../docs/00-inception/ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md)

## Charter & Scope
Defines the minimal `musl` / BusyBox rootfs embedded directly inside `kernel/` `zImage-dtb` via `CONFIG_INITRAMFS_SOURCE` so early userspace operates deterministically in RAM without depending on NAND or external USB mounts.

## Responsibilities
- **`/init` Bring-Up:** Mounts `devtmpfs`, `proc`, `sysfs`, `devpts`, and `pstore` (`ramoops` @ `0x4FF00000`), enforces `ZERO-FLASH` (aborts with Band `ERR` if `/dev/mtd*`, `ubi*`, or `/dev/mmcblk0*` is mounted RW), and paints `/dev/fb0` Band `4` (`Yellow`, `0xFFE0`).
- **Network & SSH Telemetry (`eth0`):** Brings up `lo` and `LAN8720A-CP` `eth0` using configured `sp16_ip=` (`${SP16_IP}` or `169.254.16.16/16` fallback), waits up to `6 s` for carrier (`SP16_NET_CARRIER`), starts key-only Dropbear SSH (`-s -g -j -k`), and paints `/dev/fb0` Band `5` (`Green`, `0x07E0`).
- **Safe Hardware Tooling:** Includes `sp16-fb-postcode`, `sp16-ramoops-probe`, `sp16-rt-tune`, and Wave 8 `sp16-dsf-probe` (`/usr/bin/sp16-dsf-probe`); enforces `ZERO-FLASH` and `INV-MS-WDG` / `H-05` / `INV-MS-BL` blacklists.

## Starting an app (boot contract 0.2)
When the stock-side boot menu starts a 6.12 app, the command line carries
`sp16_app=<id> sp16_source=emmc|usb sp16_folder=<rel> sp16_contract=0.2`
(plus `sp16_splash=`, `sp16_ip=`, `sp16_dev=`, `sp16_dev_http_port=`). Then:

- **`stage3_init.c`** starts **`sp16-wdog`** (`sp16_wdog/`) right after the virtual file systems: it holds
  `/dev/watchdog` (WDOG1, armed for 60 s by `kexec_ram`) and feeds it. It never writes the magic close `V`;
  `SIGUSR1` = restart now (timeout 1 s loaded first, then feeding stops; ack in `/run/sp16-wdog.ack`),
  `SIGUSR2` = the same in 60 s at the latest (deadline). Band 4 is painted only with `sp16_dev=`.
- **`init`** hands over to **`sp16-app-init.sh`**, which mounts the eMMC FAT (`/dev/mmcblk0p1`) or the first
  USB disk's first partition read-write on `/mnt/sp16`, shows the splash (**`sp16-splash`**, `splash/`:
  24/32-bit BMP to the fb in any 16/24/32 bpp format), brings up eth0 (DHCP via **`sp16-udhcpc.sh`**, else
  `sp16_ip=`, else `169.254.16.16/16`), starts the test-device services listed in `sp16_dev=` (Dropbear with the
  image's keys + `<session>/ssh/authorized_keys`, `telnetd`, BusyBox `httpd` + **`sp16-status.cgi`**), reads
  `apps/<id>/app.ini` and runs `exe` with the contract environment (`BOOTMENU_*`, `HOME`,
  `BOOTMENU_KERNEL=6.12`, `env=` lines).
- 10 s after the start it writes `<session>/k612.boots` = `0`. When the app exits it writes
  `<session>/bootmenu.next` (`menu`, or the id the app put in `/run/sp16-next`) with the keeper's 60 s deadline
  armed, syncs, remounts read-only, flushes the volume's write cache (`sp16-wdog --flush`: `fsync()` on the block device), then
  restarts by WDOG1 time-out: the keeper loads 1 s and stops feeding (a reset ~1 s later, no `device_shutdown()`,
  no restart handler). Still up 3 s later: `sysrq b` (restart handler, no device shutdown); 3 s after that:
  `reboot -f` as the last resort. `reboot -f` is not used first: its device shutdown can stall, imx2_wdt's
  shutdown hook loads 128 s, and if the restart handler's SRS reset does not take (likely, not confirmed:
  Stock's own software reboot hangs on this unit) the CPUs are stopped and the unit waits for that 128 s time-out. The restart steps
  go to `/dev/kmsg` (console with kernel timestamps, ramoops). Logs: console, `/run/sp16-init.log`,
  `<session>/k612-init.log` (256 KiB cap).
- Parsers live in **`sp16-bootlib.sh`**; **`selftest-init612.sh`** checks them and the whole flow in
  `SP16_SANDBOX_MODE=1`; `tools/qemu-init612.sh` boots an image in QEMU with a FAT stick.

The app start needs the BusyBox build input (`SP16_ARM_BUSYBOX`, with the applets listed in
`build-initramfs.sh`: `udhcpc`, `httpd`, `telnetd`, `setsid`, `reboot`, ...); an image without a shell restarts
back to stock 3 s after an app start instead of parking. Kernel command-line words are PID 1's environment, so the
`SP16_*` test hooks of `sp16-app-init.sh` are ignored when it runs as PID 1 (except `SP16_REBOOT_CMD=true`).

Without `sp16_app=` (hand launches, `sp16_qemu_smoke=1`) nothing above runs and the bring-up is unchanged.

## After a quit: the 6.12 menu (boot contract 0.3, opt-in)
Contract 0.3 adds one optional step; with nothing new in the session folder the start and the end are exactly as
above. The command line does not change (`sp16_contract=0.2` from a 0.2 menu is fine).

- **Opt-in:** `<session>/k612.menu`, one line (at most 64 bytes): the id of a `kernel=6.12` app that serves as the
  menu on 6.12. Its `app.ini` passes the same checks as any app (an app may set `hidden=1` so the stock-side menu
  does not list it). An invalid file or a menu app that fails a check: ignored with a log line (no menu, the
  restart as above).
- **When:** only after a deliberate quit: the app exited with rc 0, its thread group is gone, and it wrote `menu`
  to `/run/sp16-next`. A crash, a kill, a stuck exit, a quit without that request, or a request for another id:
  `bootmenu.next` and the restart, as above.
- **Watchdog:** the deadline is armed when the app is gone, as always. To go on, the init sends the keeper
  **`SIGWINCH`** (drop the deadline); the keeper answers `disarmed` in `/run/sp16-wdog.ack`, and ignores it once a
  restart has begun or a CPU went silent. No answer within 3 s (a keeper without this): the restart. When the
  menu (or an app started in place) is gone, the deadline is armed again first.
- **The menu** runs like an app (cwd, `HOME`, `env=`, `setsid`) with `BOOTMENU_ROLE=menu`,
  `BOOTMENU_QUIT_APP=<id that quit>`, `BOOTMENU_NEXT_FILE=/run/sp16-next` and `BOOTMENU_BEAT_FILE=/run/sp16-menu.beat`.
  The app's leftover processes are killed first. It MUST write changing content to the beat file at least every
  10 s (it may wait for input as long as it likes); 30 s without a change: it is stopped and the unit restarts
  (`bootmenu.next=menu`). It writes its choice (one id, as `bootmenu.next`) to the next file and exits 0.
- **The choice:** read with the `bootmenu.next` rules, never sourced; `apps/<id>/app.ini` is checked again by the
  init. A `kernel=6.12` app whose kernel is the one running (its image, picked as the stock-side menu picks it
  (`image=`, `<app>/zImage-sp16-dtb`, `<session>/kernel/zImage-sp16-dtb`), has a `.sha256` with the same digest as
  the booted app's, and its `cmdline=` is the same) **starts in place**, with no restart, and is watched like the
  first app (a deliberate quit runs the menu again). Anything else (a stock-kernel app, `official`, another
  kernel or command line, an unknown id) ends as above with `bootmenu.next=<id>`, so the stock-side menu starts it
  as if picked by hand. A menu that crashes, exits non-zero, leaves no valid choice or picks itself:
  `bootmenu.next=menu`.
- Markers: `SP16_K612_MENU`, `SP16_K612_TO_MENU`, `SP16_K612_DISARMED` / `SP16_K612_NO_DISARM`,
  `SP16_K612_MENU_START`, `SP16_K612_MENU_STALE`, `SP16_K612_MENU_PICK`, `SP16_K612_IN_PLACE`; the keeper:
  `SP16_WDOG_DISARMED`. Status JSON: `"contract":"0.3"`, phase `menu` while it runs. Test hooks
  `SP16_MENU_BEAT_SEC`, `SP16_DISARM_TRIES` (ignored as PID 1).
- The screen: the menu draws on fb0 itself. After a valid choice its last picture (the picked app's splash, or its
  own "restarting" picture) stays through the restart; after a menu failure, or when an app started in place ends,
  fb0 is blacked as after a splash. `sh tools/qemu-init612.sh --menu IMAGE` runs the whole 0.3 flow as PID 1 with
  the real keeper in QEMU.
