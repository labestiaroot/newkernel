#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# Ember16 boot: the image's entry point (docs/BOOT_SPEC.md 2.1 - 2.4). Stock's decrypt_autoexec.sh runs it from the
# mounted image (cwd = the image root) as `./autoexec.sh <folder>` and WAITS: so copy what we need into RAM, start the
# rest detached (cwd /, so the image can be unmounted) and return at once. Our own script.
#
# Session order (user 2026-12-18): the eMMC install first, then the USB stick (BOOT_SPEC 2.4).
#   - Started for the eMMC (/mnt/emmc/sp16boot, by the NAND hook): the session starts at once, as before.
#   - Started for a stick (udev, often before stock has even mounted the eMMC): copy the image's files to RAM, start a
#     detached waiter and return. The waiter leaves the session to the eMMC when the hook will start one there; it
#     starts the stick session when there is no eMMC install, the hook is blocked (bootfail), or no eMMC session has
#     appeared within a bounded time after stock opened the panel.
#
# Test hooks (tools/bootorder_test.sh; never set on the unit): E16B_PROC (/proc), E16B_EMMC (/mnt/emmc), E16B_TMP
# (/tmp), E16B_APL (/root/pdj/apl_start), E16B_MOUNT_UPTIME (60), E16B_PANEL_WAIT (90), E16B_GRACE (15),
# E16B_INFLIGHT (30), E16B_LATE (150).
P=${E16B_PROC:-/proc}
EM=${E16B_EMMC:-/mnt/emmc}
T=${E16B_TMP:-/tmp}
APL=${E16B_APL:-/root/pdj/apl_start}   # the unit's start script: the hook is in it, or it is not
S=$T/bootmenu
W=$T/bootmenu.stick           # the stick image's files in RAM while the waiter decides (never inside $S)
MOUNT_UPTIME=${E16B_MOUNT_UPTIME:-60}  # wait for stock to mount the eMMC until this many seconds after boot
PANEL_WAIT=${E16B_PANEL_WAIT:-90}      # the hook waits up to 60 s for the panel; we wait a little longer
GRACE=${E16B_GRACE:-15}                # after the panel: the hook's 3 s + decrypt, mount, runner start
INFLIGHT=${E16B_INFLIGHT:-30}          # an eMMC decrypt_autoexec.sh still running: wait for it this long
LATE=${E16B_LATE:-150}                 # uptime after which the hook's one start at power-on is long over
WAITER=0
if [ "$1" = --wait ]; then WAITER=1; shift; IMG=$W; else IMG=$(pwd); fi
F=${1%/}
LOG="$F/bootmenu.log"

alive() { r=$(cat $S/runner.pid 2>/dev/null); [ -n "$r" ] && kill -0 "$r" 2>/dev/null; }
say() { echo "autoexec $(date '+%H:%M:%S'): $*" >> "$LOG" 2>/dev/null; }   # one line at a time: no open file on the stick
up() { u=$(cut -d. -f1 $P/uptime 2>/dev/null); echo "${u:-0}"; }
emmc_mounted() { grep -q " $EM vfat " $P/mounts 2>/dev/null; }
stock_pids() {   # live EP085_Main_R processes
  for d in $P/[0-9]*; do
    [ "$(cat $d/comm 2>/dev/null)" = EP085_Main_R ] || continue
    case "$(sed -n 's/^State:[[:space:]]*\(.\).*/\1/p' $d/status 2>/dev/null)" in Z) continue;; esac
    echo ${d##*/}
  done
}
panel_open() {   # the hook's own test: stock holds subucom_spi0
  for p in $(stock_pids); do ls -l $P/$p/fd 2>/dev/null; done | grep -q subucom_spi0
}
emmc_starting() {   # the hook's decrypt_autoexec.sh for the eMMC image is still running
  for d in $P/[0-9]*; do
    case "$(tr '\000' ' ' < $d/cmdline 2>/dev/null)" in *decrypt_autoexec*"$EM/sp16boot"*) return 0;; esac
  done
  return 1
}

# ---- the session: copy the menu program and our scripts to RAM, start the runner ----
start_session() {
  {
    r=$(cat $S/runner.pid 2>/dev/null)
    if [ -n "$r" ] && kill -0 "$r" 2>/dev/null; then echo "autoexec: a session is running (runner $r): nothing to do"; exit 0; fi
    # a previous session's end log (written to RAM after a stick pull)
    [ -f $S/end.log ] && { echo "---- previous session's end:"; cat $S/end.log; rm -f $S/end.log; }
    # left-over global mounts of a runner that died: undo each once, lazily
    if [ -f $S/mounts ]; then mv -f $S/mounts $S/mounts.undo; while read -r m; do [ -n "$m" ] && umount -l "$m" 2>/dev/null && echo "autoexec: undid $m"; done < $S/mounts.undo; rm -f $S/mounts.undo; fi
    rm -f $S/request $S/choice.sh $S/child.pid $S/state $S/stick_gone $S/done $S/crashes $S/release_log $S/log_moved $S/log_moved.watch $S/watcher.pid $S/runner.caps
    mkdir -p $S/bin $S/apps $S/run
    cp "$IMG/ember16boot" $S/bin/ember16boot && chmod 755 $S/bin/ember16boot || { echo "autoexec: cannot copy the menu program"; exit 0; }
    cp "$IMG/runner.sh" "$IMG/ctl.sh" "$IMG/launch612.sh" "$IMG/standby.sh" $S/ && chmod 755 $S/runner.sh $S/ctl.sh $S/launch612.sh $S/standby.sh
    ln -sf $S/ctl.sh $S/bin/ctl
    echo "$LOG" > $S/log.path
    echo "$F" > $S/usb.path
    echo "autoexec: starting the runner"
  } >> "$LOG" 2>&1
  [ $WAITER = 1 ] && rm -rf $W
  cd /
  if command -v setsid >/dev/null 2>&1; then setsid $S/runner.sh "$LOG" "$F" < /dev/null >> "$LOG" 2>&1 &
  else nohup $S/runner.sh "$LOG" "$F" < /dev/null >> "$LOG" 2>&1 & fi
  exit 0
}

# ---- the stick waiter: 0 = start the stick session, 1 = the eMMC has (or will have) the session ----
stick_decides() {
  n=$((MOUNT_UPTIME - $(up))); i=0
  while ! emmc_mounted && [ $i -lt $n ]; do sleep 1; i=$((i+1)); done
  if ! emmc_mounted; then say "the eMMC is not mounted (uptime $(up) s): stick session"; return 0; fi
  if [ ! -f $EM/sp16boot/autoexec.bin ]; then say "no eMMC install: stick session"; return 0; fi
  # INSTALL TO INTERNAL puts the menu there on a unit without the hook too (the menu calls it INSTALLED, ONE STEP LEFT):
  # no eMMC session can come. The same test as the menu's own. Without the script: as before.
  if [ -r "$APL" ] && ! grep -q /mnt/emmc/sp16boot "$APL"; then
    say "eMMC install, but this unit's start script does not start it: stick session"; return 0
  fi
  # The hook reads bootfail once, starts only on "", 0, 1 or 2, and writes the number + 1 right after stock was
  # started. So a 3 read before stock runs is a blocked hook; a 3 read later may be its own 2 -> 3 (it runs).
  b=$(cat $EM/sp16boot/bootfail 2>/dev/null)
  case "$b" in
    ""|0|1|2) say "eMMC install (bootfail ${b:-empty}): eMMC first, stick session not started";;
    3) if [ -z "$(stock_pids)" ]; then say "eMMC install, bootfail 3: the eMMC hook is blocked: stick session"; return 0; fi
       say "eMMC install, bootfail 3 with stock already started: waiting to see whether the eMMC session starts";;
    *) say "eMMC install, bootfail '$b': the eMMC hook is blocked: stick session"; return 0;;
  esac
  # Safety net, so a stick user never ends up with no menu: the hook starts the eMMC session 3 s after stock opened
  # the panel (or after its 60 s wait); allow that, its decrypt and the runner start, then check.
  if [ "$(up)" -ge "$LATE" ] && ! emmc_starting; then
    alive && return 1
    say "the eMMC hook's start at power-on is long over (uptime $(up) s) and no session runs: stick session"; return 0
  fi
  i=0; while ! panel_open && [ $i -lt $PANEL_WAIT ]; do alive && break; sleep 1; i=$((i+1)); done
  i=0; while [ $i -lt $GRACE ]; do alive && break; sleep 1; i=$((i+1)); done
  i=0; while emmc_starting && [ $i -lt $INFLIGHT ]; do sleep 1; i=$((i+1)); done
  i=0; while [ $i -lt 3 ]; do alive && break; sleep 1; i=$((i+1)); done
  if alive; then say "eMMC session running (runner $(cat $S/runner.pid 2>/dev/null)): the stick only holds projects"; return 1; fi
  say "no eMMC session $GRACE s after the panel opened: starting the stick session after all"
  return 0
}

if [ $WAITER = 1 ]; then
  cd /
  echo $$ > $W/waiter.pid
  if stick_decides; then
    [ -d "$F" ] || { rm -rf $W; exit 0; }   # the stick was pulled meanwhile
    alive && { say "a session started meanwhile: nothing to do"; rm -rf $W; exit 0; }
    start_session
  fi
  rm -rf $W
  exit 0
fi

# log cap first (so this session's lines start the new file): keep one older copy, ~8 MB in all (the old launcher
# never trimmed its log: 43 MB)
[ -n "$F" ] && [ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 4194304 ] && mv -f "$LOG" "$LOG.1"
{
  echo "==== Ember16 boot image: $(date '+%Y-%m-%d %H:%M:%S') folder=$F image=$IMG uid=$(id -u 2>/dev/null) uptime=$(up)"
  if [ -z "$F" ] || [ ! -d "$F" ]; then echo "autoexec: no session folder"; exit 0; fi
  r=$(cat $S/runner.pid 2>/dev/null)
  if [ -n "$r" ] && kill -0 "$r" 2>/dev/null; then echo "autoexec: a session is running (runner $r): nothing to do"; exit 0; fi
} >> "$LOG" 2>&1
case "$F" in "$EM"|"$EM"/*) start_session;; esac

# a stick: hand over to the waiter (in RAM, cwd /) and return to udev at once
w=$(cat $W/waiter.pid 2>/dev/null)
if [ -n "$w" ] && kill -0 "$w" 2>/dev/null; then say "a stick waiter is already running ($w): nothing to do"; exit 0; fi
rm -rf $W; mkdir -p $W
if cp "$IMG/autoexec.sh" "$IMG/ember16boot" "$IMG/runner.sh" "$IMG/ctl.sh" "$IMG/launch612.sh" "$IMG/standby.sh" $W/ 2>/dev/null; then
  say "stick: waiting to see whether the eMMC has the session (eMMC first)"
  cd /
  if command -v setsid >/dev/null 2>&1; then setsid sh $W/autoexec.sh --wait "$F" < /dev/null > /dev/null 2>&1 &
  else nohup sh $W/autoexec.sh --wait "$F" < /dev/null > /dev/null 2>&1 & fi
  exit 0
fi
rm -rf $W
say "cannot copy the image to $W: stick session at once (the old order)"
start_session
