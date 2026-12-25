---
id: kernel-processes
title: "Kernel Processes: BOOT-CONTRACT v0.2 Expanded Against the Merged Tree"
type: process-map
version: "0.2"
status: active
date: "2026-12-18"
branch: "review/driver-stability"
base_commit: "6fffde3"
clean_room_policy: "INV-FW-03"
---

# Kernel Processes (`newkernel` inner workings)

> **Scope:** BOOT-CONTRACT v0.2 (MIT; menu+contract MIT, `kexec_ram.ko` GPL-2.0 — contract §9.8)
> expanded step-by-step against this repository's merged tree, so the boot/switch
> **processes** can be read without the surrounding review history. Companion documents:
> [`DRIVER-REVIEW-REPORT.md`](./DRIVER-REVIEW-REPORT.md) (findings F1–F60),
> [`HIL-WAVE7-REPORT.md`](./HIL-WAVE7-REPORT.md) (hardware proof), and the contract itself
> ([ember16 `boot/BOOT-CONTRACT.md`](https://github.com/spember16/ember16/blob/main/boot/BOOT-CONTRACT.md)).
> **Grades:** **[S]** static reading of this tree at the pin above, **[H]** a hardware result
> reported by the contributors and quoted with its pin, **[I]** inferred here. Timing hooks
> (E1–E5) refer to the millisecond timing map in the driver review report's companion tracking;
> a **target** is not a measurement.
>
> **What this document is not:** it does not re-decide the contract. Where contract and code
> disagree, both are stated and the gap is named; the fix shape is recorded, not applied here.

---

## P0 — Principles (contract §1)

- **Never write NAND/raw eMMC.** No writes to `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, or the
  raw eMMC (`/dev/mmcblk0`, `boot0`, `boot1`). Files *inside* the eMMC FAT volume
  (`/dev/mmcblk0p1`) are allowed (RW on 6.12, §6.5). Code: ZERO-FLASH guards in
  [`initramfs/init`](../initramfs/init) / [`initramfs/stage3_init.c`](../initramfs/stage3_init.c)
  (`sp16_mounts_have_rw_flash` audit + `fail_zero_flash`), with one known coverage gap: the
  guard pattern matches the whole-disk node `/dev/mmcblk0`, while the user volume mounts as
  `/dev/mmcblk0p1` — a deliberate-contract question, not a violation (F37 companion note, [S]).
- **Power cycle always returns stock+menu.** Nothing an app or the menu does may survive a
  power cycle in a way that stops the unit booting stock (ADR-001/002, [S]).
- **One folder per app; no app special; every app on 6.12** via the menu
  (`kernel=stock` only during the move). App-id shape `^[a-z0-9_-]{1,32}$` is checked by both
  the menu and 6.12 startup before any path is touched (contract §3, §6.4.4) [S].

## P1 — Stock-side menu → kexec (contract §2, §6.1–6.3)

Code: [`bootmenu-app/launch-kernel.sh`](../bootmenu-app/launch-kernel.sh) + [`loader/kexec_ram.c`](../loader/kexec_ram.c).

1. **Wait for the panel.** The menu MUST wait until stock's application has taken the front
   panel before it draws or reads the panel. MODE held at power-on shows the menu; then
   `bootmenu.next` is followed once; otherwise the last app (`bootmenu.last` =
   `<id>@<source>`, written on manual pick and by `ctl run`, *not* on crash fallback) starts
   at once. **6.12 auto-start shows a 5-second any-button notice** ("Starting <name>
   (Linux 6.12)") and counts automatic starts in `<session folder>/k612.boots`; at ≥3 the menu
   is shown instead. A manual pick resets it to 0 [S, contract].
2. **Check, then cmdline (contract §6.2–6.3).** SHA-256 of image + loader; stock kernel
   `3.0.101*`; then the command line:
   `nohz_full=3 rcu_nocbs=3 panic=10 sp16_app=<id> sp16_source=emmc|usb
   sp16_folder=<path> sp16_ip=<addr>/<prefix> fec.macaddr=… sp16_contract=0.2
   sp16_splash=… sp16_dev=…`.
   Code: the launcher builds these tokens and passes `wdt_timeout_sec` as a module parameter
   separately [S]; `kexec_ram.c` validates `wdt_timeout_sec` (0 or 10..128 s) and arms WDOG1
   MMIO pre-jump when non-zero [S]. ⚠️ Contract §6.2 step 7 fixes `wdt_timeout_sec=60`; the
   code allows 10..128 — record the launcher's chosen value at HIL [UNKNOWN].
3. **Mute before stop (contract §6.2.3–4, §7).** Hard-mute the analog outputs *before*
   SIGKILLing stock/the app (no speaker pop), draw the app splash, write and close
   `bootmenu.last` and `bootmenu.log`, `sync`. Code: launcher stop sequence exists [S]; mute
   ordering against §6.2.3 is the HIL check (a pop is an audible failure, not a log line).
4. **Read-only gate (contract §6.2.5).** Every mounted eMMC/stick filesystem read-only (or
   unmounted); if one stays writable: abort, unmute, back to menu **while the network is
   still up**. Then CPUs 1–3 offline (verify only CPU0 online), `eth0` down, load
   `kexec_ram.ko` with image path, `atags_addr=0`, cmdline, `wdt_timeout_sec=60`.
   Code: anchored launch guard + RO remounts in the launcher [S]; the abort branch is
   contract text, not yet a timed HIL step (**E2/E5**).

## P2 — Kernel entry → init take-over (contract §6.4 steps 1–3)

Code: [`initramfs/init`](../initramfs/init) + `initramfs/wdt_keeper/sp16_wdt_keeper.c` as merged in #21. #26 replaces the `sp16_app=` path with [`initramfs/sp16-app-init.sh`](../initramfs/sp16-app-init.sh) and the keeper with [`initramfs/sp16_wdog/sp16-wdog.c`](../initramfs/sp16_wdog/sp16-wdog.c).

1. **Keeper first (contract §6.4.1).** Open `/dev/watchdog` and keep feeding it *before
   anything else* — the loader armed it for 60 s, so a hang before this point resets the unit
   back to stock. Code: keeper opens `O_WRONLY|O_CLOEXEC`, feeds `'1'` at a validated
   1..30 s interval, `setsid()` after fork, SIGTERM/SIGINT → `close()` disarms [S].
   `init` starts it before the app path (`start_wdt_keeper_if_needed`) [S].
   Verdict recorded in the driver review: the keeper itself is on-spec; the issue-#22 hang is
   **sequencing** (pre-keeper waits), not the keeper.
2. **Splash (contract §6.4.2).** Show `sp16_splash=` again as early as it can on 6.12 (so the
   switch shows the app splash, not debug output); colour bands only with `sp16_dev=`.
   Code: `sp16-splash`. `launch-kernel.sh --app` passes the app's `splash.bmp` [S]. Timing row **E1**.
3. **Network: DHCP first (contract §6.4.3).** BusyBox `udhcpc` ("a few seconds") on `eth0`;
   only if no lease, the `sp16_ip=` fallback (stock's address may be its fixed boot address
   if the unit powered straight into a 6.12 app), then link-local. Code: `udhcpc_ok` block +
   static fallback + link-local warning exist [S], but the `udhcpc` call is **unbounded**
   (no `-q -n -t/-T`, no `-s` script) — before link-up it can block indefinitely while the
   keeper feeds (F37 root cause) [S]. Fix shape (bounded udhcpc, link-up first) exists in
   branch history (`b38e4f4`), not at HEAD. Timing rows **E1/E2**.

## P3 — App dispatch and lifetime (contract §6.4 steps 4–7, §6.5–6.6, §2.3, §7.1)

1. **Validate + mount + parse (contract §6.4.4).** Check `sp16_app=` against
   `^[a-z0-9_-]{1,32}$`; mount the `sp16_source=` volume; read `apps/<id>/app.ini`
   (`exe` may be a path like `bin/driftos` — no leading `/`, no `..`; `.sh` via `/bin/sh`;
   unknown keys ignored; last-wins except repeatable `env`; values ≤255 bytes, longer lines
   skip the app with a log line). Code: token parse (`sp16_app/source/folder/ip/dev`) [S],
   vfat RW mount [S]; environment is only partly contract-shaped at HEAD — `HOME=/root` with
   the data path in `SP16_APP_DATA`, `BOOTMENU_KERNEL=6.12` exported [S]. The full contract
   shape (`HOME` = data dir, `<id>-data` legacy fallback, `.sh` via `/bin/sh`, whole-dir RAM
   staging, `/run/sp16-next` → `bootmenu.next`) exists in branch history (`b144f06`), not at
   HEAD [S].
2. **Spawn + confirm (contract §6.4.5–6).** Start `exe` with `args` and the §5 environment
   (`BOOTMENU_UNIT=sp16`, `BOOTMENU_APP_ID`, `BOOTMENU_APP_DIR`, `BOOTMENU_STICK`, `HOME` =
   data folder) plus `BOOTMENU_KERNEL=6.12`; **once the app is running well**, reset
   `<session folder>/k612.boots` to 0 and sync — this stops a broken 6.12 app restarting the
   unit forever. Code: spawn exists; the counter reset is at **launch +0.2 s** to
   `$STICK/session/k612.boots` [S] — wrong path and wrong moment (a crash-looping app clears
   its own guard). Correct shape (10 s uptime, session folder) is in `b144f06` /
   `tristan/init-612`, unmerged [S].
3. **Devaccess services (contract §7.1).** Test devices only, turned on **by the unit**, not
   the build: `devaccess.conf` (`ssh=1`, `http=1`, `http_port=`, `telnet=1`); a bare
   `devaccess` file turns on **SSH+HTTP only — telnet needs explicit `telnet=1`**; without
   either file nothing listens. SSH keys from `<session>/ssh/authorized_keys` (never cmdline,
   never inside an image); the menu stops its listeners at the RO step and 6.12 re-raises the
   same services on the same address before the app. HTTP monitor = `/run/sp16-status.json`
   (startup) + optional app `/run/sp16-app-status.json` via BusyBox `httpd` read-only CGI;
   state/logs only, never control. Code: file search (app + stick, file+conf), telnet gate,
   Dropbear/telnetd/httpd starts, status JSON writes — **this block matches the contract at
   HEAD** [S].
4. **Exit / quit / switch (contract §2.3, §6.4.7, §6.6).** Every app SHOULD quit to the menu
   on **SHIFT+BACK held 2 s** (save prompt if the project changed). A stock-kernel app simply
   exits. A 6.12 app cannot return without a restart: startup writes `bootmenu.next`
   (`menu` or `<id>`, one line ≤64 B), `sync`, remount RO, then restart — on 6.12
   `reboot -f` (the `imx2_wdt` handler asserts the reset at once) or a 1 s watchdog;
   **expected round trip ~12–15 s, to be confirmed on hardware** (contract §9.2 — a target,
   not a measurement). On stock, `reboot`/`reboot -f` can hang and MUST NOT be used (watchdog
   only, ~75 s). Code: default `bootmenu.next=menu` + RO remount exist [S]; the single finish
   path for *every* failure (stop keeper → sync → reboot, escalating to SysRq) is the yielded
   funnel (`8d4172b`), absent at HEAD [S]. The gesture is app-side policy; standardisation
   between SHIFT+BACK (contract) and SHIFT+USB-STOP (DriftOS preference) is still open.
5. **Storage (contract §6.5).** 6.12 mounts the eMMC FAT volume and the stick **read-write**;
   apps write only inside their own folders (never another app's, never
   `PIONEER DJ SAMPLER/`, never raw eMMC/NAND); before any restart: stop app, `sync`,
   remount RO/unmount. Code: RW mount + RO remount at exit [S]; safe-eject/atomic-commit
   contracts still missing [S].

## P4 — Crash and fallback matrix

| Failure moment | Contract behaviour | Code today | Timing row |
|---|---|---|---|
| Hang before keeper starts | Loader's 60 s WDOG1 resets to stock | `wdt_timeout_sec` arm exists [S] | E3 |
| Hang after keeper, before app | Must funnel to the finish path (keeper keeps feeding) | **Bare `exit 1` strands the unit in 6.12** (F37 [S]; issue #22 [H]) | E2 |
| App crashes at start ×3 | Menu shown instead of auto-starting (counter ≥3) | Counter at wrong path/time (`$STICK/session`, +0.2 s) [S] | E1/E2 |
| App crashes mid-run | Exit → `bootmenu.next` + restart to menu | Default `menu` write exists; funnel missing [S] | E2 |
| Panic in 6.12 | `panic=10` → reboot to stock in 10 s | Cmdline carries `panic=10` (contract §6.3) [S] | E3 |
| Menu RO step fails | Abort, unmute, menu — network still up | Launcher RO gate exists [S]; abort branch untimed | E5 |

## Open points carried by the contract

- **Switching between 6.12 apps without a restart** (contract §6.6 "later", §9 still-open):
  a 6.12-side supervisor/startup would start the next app directly, skipping the stock round
  trip. Not designed yet.
- **Return-trip timing:** ~12–15 s (6.12) and ~75 s (stock watchdog) are contract targets;
  the 6.12→stock restart has been observed at ~20 s and sometimes 107–142 s (issue #23) [H] —
  the reset path's timing is itself a defect to measure (E3).
- **USB identity on 6.12:** stock ids ("PIONEER DJ TSP-16 MIDI") for every app (contract
  §9.7); gadget function not yet present (0012 dormant, see driver review F40).
- **DriftOS adoption:** whether contract 0.2 fits DriftOS as-is is an open inventory question
  (WP07 gate in the master-plan tracking); this document makes no claim either way.

## Agent timing log (append-only)

Timings for this map are logged in the knowledge-base companion to this document
(page 34, "Timing map" → "Agent timing log"), **not** in this file — this file states
processes and budgets; the log records measurements. The rules that bind every row,
whichever agent appends it:

1. **Append-only.** One new row per run; never edit/delete earlier rows. Corrections are
   new rows citing the row they supersede. Sequential `#`, never reused.
2. **Worst-case first, with counts.** p99/max **and** n, never averages alone. Every
   percentage states its denominator (e.g. "% of 1.451 ms budget", "% of core").
3. **Pins travel with the number:** app + commit, kernel branch/commit, project/settings,
   rate/period, helper/core mode, method/instrument. Missing pin = `UNKNOWN`, not a guess.
4. **Grades:** `H` first-hand on hardware this session · `H2` second-hand claim (reporter
   + pin) · `EMU` emulator/QEMU · `S` static budget constant. Never upgrade without new
   evidence.
5. **Evidence filed, then linked:** full record under the workspace evidence tree
   (`<date>-<topic>/summary.txt`), indexed, then linked from the row. No update files or
   key material anywhere in the log.
6. **One tuning change per run.** Tracer-on runs carry a tracing-off control (WP21), so
   the measurement never manufactures the stall it reports.

Columns: `#` · Date · Timing ID (A1–F2 / P0–P4) · Measure · Value · N/denominator ·
Conditions & pins · Grade · Evidence. The first rows by ID promote a budget constant
above to a measurement; empty IDs are backlog, not zeroes.

---

**EXIT** — `git diff --stat origin/main...HEAD` reviewed: `initramfs/init` and
`build-initramfs.sh` show **no diff vs `main`** at HEAD (F37 yield); this document records the
contract processes against that tree.
**SEEN** — contract v0.2 read in full (2026-12-18); all `init`/`keeper`/`loader` line
references re-grepped at `4426dc4`.
**NOT RUN** — no boot, kexec, or hardware session for this document. Every [H] claim keeps
its original pin (Wave 7 @ PR #11, PR #14 run, issue #23).
