#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# Ember16 boot: the session runner (docs/BOOT_SPEC.md 5, 6; user decisions at its end). Our own script.
#   runner.sh <log> <folder>
# States: menu (cold start: the MODE check; after an app quit: the list), run <spec>, app, official, idle.
# Rules: the stock application is only ever stopped with SIGKILL; /root/data is bound to the app's data folder while
# it runs and each mount is undone exactly once (a second unmount of /root/data would take the NAND partition off);
# 3 crashes right after start in a row -> the official software; the USB stick being pulled ends the session.
# kernel=6.12 apps (app.ini) are not run here: launch612.sh restarts the unit into Linux 6.12 by kexec (BOOT_SPEC 14).
LOG=$1; F=$2
S=/tmp/bootmenu
PLACES="--internal /mnt/emmc/sp16boot --usb /media/usb1/sda1"
STOCK=/root/pdj/EP085_Main_R
echo $$ > $S/runner.pid
say() { echo "[runner $(date '+%H:%M:%S')] $*"; }
state() { echo "$*" > $S/state; }

# ---- USB STOP: let go of the stick (user report 2026-12-16) ----
# This script and its stick watcher keep <stick>/bootmenu.log open for writing, and Linux refuses to make a stick
# read-only while any file on it is open for writing: so the app's USB STOP always said "still in use". The app now
# creates $S/release_log first (only if this file says release-log); the runner and the watcher each move their
# output to RAM and answer with log_moved / log_moved.watch. The official software started later in such a session
# writes nowhere (it is chatty, and the RAM log must stay small).
RAMLOG=$S/run/session.log
rm -f $S/release_log $S/log_moved $S/log_moved.watch $S/watcher.pid $S/app_stick_gone
echo release-log > $S/runner.caps
log_to_ram() {   # $1 = the acknowledgement file ($S/run is the RAM disk run_app mounted before the app started)
  exec >> $RAMLOG 2>&1
  LOG=$RAMLOG; echo $RAMLOG > $S/log.path
  touch "$1"
}

# ---- stock: SIGKILL only ----
stock_pids() {   # live (not zombie) EP085_Main_R processes
  for d in /proc/[0-9]*; do
    [ "$(cat $d/comm 2>/dev/null)" = EP085_Main_R ] || continue
    case "$(sed -n 's/^State:[[:space:]]*\(.\).*/\1/p' $d/status 2>/dev/null)" in Z|"") continue;; esac
    echo ${d#/proc/}
  done
}
stop_stock() {
  p=$(stock_pids); [ -z "$p" ] && return 0
  say "stock: SIGKILL $p"; kill -9 $p 2>/dev/null
  i=0; while [ -n "$(stock_pids)" ] && [ $i -lt 20 ]; do sleep 1; i=$((i+1)); done
}
restore_stock() {   # after every redirect is undone; once per session end (lock)
  undo_mounts
  [ -n "$(stock_pids)" ] && return 0
  [ -x $STOCK ] || { say "stock: $STOCK missing"; return 1; }
  mkdir $S/restore.lock 2>/dev/null || return 0
  $S/bin/ember16boot screen-off 2>/dev/null           # never leave our picture over the official software
  say "stock: starting the official software"
  # it says a lot: into the log on the drive only, never into RAM (USB STOP, a pulled or write-protected stick)
  out=/dev/null; [ -f $S/log_moved ] || case "$LOG" in "$F"/*) out=$LOG;; esac
  ( cd /root/pdj && exec setsid $STOCK < /dev/null >> "$out" 2>&1 ) &
  $S/bin/ember16boot cursor-off 25 >> "$out" 2>&1 &   # no X pointer cross over it (its own start-up never shows one)
  sleep 1; rmdir $S/restore.lock 2>/dev/null; sync
}

# ---- /root/data redirect (global: this unit's BusyBox has no unshare) ----
undo_mounts() {
  [ -f $S/mounts ] || return 0
  mv -f $S/mounts $S/mounts.undo 2>/dev/null || return 0   # whoever renames first undoes (never twice)
  while read -r m; do
    [ -n "$m" ] || continue
    if [ -f $S/stick_gone ] || [ -f $S/app_stick_gone ]; then umount -l "$m" 2>/dev/null; else umount "$m" 2>/dev/null || umount -l "$m" 2>/dev/null; fi
    say "undid $m"
  done < $S/mounts.undo
  rm -f $S/mounts.undo
}
bind_data() {   # $1 = data folder name in the app's session folder, or none. No other place instead: RAM would lose what the player saves
  [ "$1" = none ] && { DATA_DIR=$S; return 0; }
  DATA_DIR="$AF/$1"
  w="THE STICK"; [ "$AF" = /mnt/emmc/sp16boot ] && w="THE INTERNAL STORAGE"
  if ! drive_in; then MSG="$E16_NAME NOT STARTED: $w IS NOT THERE"; say "the drive of $AF is not mounted: not starting $E16_ID"; return 1; fi
  if mkdir -p "$DATA_DIR" && mount --bind "$DATA_DIR" /root/data; then
    echo /root/data >> $S/mounts && return 0
    umount /root/data; MSG="$E16_NAME NOT STARTED: NO ROOM IN RAM"      # not noted, it would stay over the official software's data
    say "cannot write $S/mounts: not starting $E16_ID"; return 1
  fi
  MSG="$E16_NAME NOT STARTED: $w IS FULL OR WRITE-PROTECTED"
  say "cannot make or bind $DATA_DIR: not starting $E16_ID"; return 1
}

drive_in() {   # is the drive of the app's session folder mounted? Without it the folder would be made in the unit's own flash
  case "$AF" in /mnt/emmc/*) [ -n "$(mount_dev /mnt/emmc)" ];; *) [ -z "$dev" ] || [ -n "$(mount_dev "$AF")" ];; esac   # $dev: watch_stick
}

# ---- the USB stick watcher (only when the session folder is its own mount) ----
mount_dev() { awk -v f="$1" '$2 == f { print $1 }' /proc/mounts | head -1; }   # the device mounted at $1
stick_in() { [ -e "$1" ] && awk -v f="$2" '$2 == f { found = 1 } END { exit !found }' /proc/mounts; }
stick_out() {   # is the stick $1 (device), mounted at $2, gone? Only missing in the list: a second look a second later
  stick_in "$1" "$2" && return 1
  [ -e "$1" ] || return 0
  sleep 1; ! stick_in "$1" "$2"
}
alive() { for p; do kill -0 $p 2>/dev/null && return 0; done; return 1; }
end_child() {   # $1 = a program whose stick is gone: 3 s to end by itself; stock: SIGKILL only. A .sh leaves what it started: that too
  all=$1
  [ "$(cat /proc/$1/comm 2>/dev/null)" = sh ] && all="$1 $(grep -l "^PPid:[[:space:]]*$1\$" /proc/[0-9]*/status 2>/dev/null | cut -d/ -f3)"
  for p in $all; do
    if [ "$(cat /proc/$p/comm 2>/dev/null)" = EP085_Main_R ]; then kill -9 $p 2>/dev/null; else kill $p 2>/dev/null; fi
  done
  i=0; while alive $all && [ $i -lt 3 ]; do sleep 1; i=$((i+1)); done
  kill -9 $all 2>/dev/null
}
watch_stick() {
  dev=$(mount_dev "$F")
  [ -n "$dev" ] || { say "session folder is not a mount point: no stick watcher"; return; }
  ( while [ ! -f $S/done ]; do
      [ -f $S/release_log ] && [ ! -f $S/log_moved.watch ] && log_to_ram $S/log_moved.watch
      if stick_out "$dev" "$F"; then
        touch $S/stick_gone
        { echo "[watch] the stick is gone"
          c=$(cat $S/child.pid 2>/dev/null)
          [ -n "$c" ] && end_child $c
          LOG=$S/end.log; undo_mounts; restore_stock; } >> $S/end.log 2>&1
        exit 0
      fi
      sleep 1
    done ) &
  echo $! > $S/watcher.pid
}

# ---- the app ----
ram_copy() {   # run_from=ram: /tmp/bootmenu/run/<id>.bin, reused while size+mtime match
  grep -q " $S/run tmpfs" /proc/mounts || mount -t tmpfs -o size=128m,mode=0755 tmpfs $S/run 2>/dev/null
  stamp="$E16_SIZE $E16_MTIME $E16_EXE"   # the path too: the stick and the internal storage can both have this app
  if [ "$(cat $S/run/$E16_ID.bin.stamp 2>/dev/null)" = "$stamp" ] && [ -x $S/run/$E16_ID.bin ]; then EXE=$S/run/$E16_ID.bin; return; fi
  rm -f $S/run/*.bin $S/run/*.stamp
  if cp "$E16_EXE" $S/run/$E16_ID.bin.tmp 2>/dev/null && mv -f $S/run/$E16_ID.bin.tmp $S/run/$E16_ID.bin; then
    chmod 755 $S/run/$E16_ID.bin; echo "$stamp" > $S/run/$E16_ID.bin.stamp; EXE=$S/run/$E16_ID.bin
  else rm -f $S/run/$E16_ID.bin.tmp; EXE=$E16_EXE; say "no room in RAM: running $E16_ID from the folder"; fi
}
run_app() {
  # a program on the stick in an internal session: the stick is its session folder ($AF). Nothing else watches that stick, so the loop
  # below does: pulled, only this program ends, and the menu comes back
  USB_DEV=""; rm -f $S/app_stick_gone
  if [ "$AF" != "$F" ]; then
    USB_DEV=$(mount_dev "$AF")
    [ -n "$USB_DEV" ] || { MSG="$E16_NAME IS ON THE USB STICK, AND THE STICK IS NOT IN"; say "$E16_ID@$E16_SOURCE: nothing is mounted at $AF"; return 1; }
  fi
  stop_stock
  bind_data "$E16_DATA" || return 1
  EXE=$E16_EXE
  [ "$E16_RUN_FROM" = ram ] && [ "$E16_OFFICIAL_EXE" != 1 ] && [ "$E16_SCRIPT" != 1 ] && ram_copy
  grep -q " $S/run tmpfs" /proc/mounts || mount -t tmpfs -o size=128m,mode=0755 tmpfs $S/run 2>/dev/null
  READY=$S/power.$$/ready; rm -rf $S/power.$$; mkdir -p $S/power.$$ || READY=""
  t0=$(date +%s)
  say "start $E16_ID@$E16_SOURCE: $EXE"
  # the menu's loading picture is on the overlay (fb1), above everything. EMBER16 takes the overlay over itself; any other program draws
  # on fb0 and stayed hidden under the picture (DriftOS, unit 2026-12-24: a black loading screen for ever): away with it first
  case "$E16_ID" in sp16app*) ;; *) $S/bin/ember16boot screen-off 2>/dev/null;; esac
  state "app $E16_ID"
  (
    cd "$E16_DIR" 2>/dev/null || cd /tmp
    export BOOTMENU_STICK="$AF" BOOTMENU_APP_ID="$E16_ID" BOOTMENU_APP_DIR="$E16_DIR" BOOTMENU_UNIT=sp16 HOME="$DATA_DIR"
    [ -n "$DISPLAY" ] || export DISPLAY=:0
    # the power-off handoff: an app that cannot cut the power itself saves, creates this file and exits with 76
    unset BOOTMENU_STANDBY_KEEP_TIMER; export BOOTMENU_STANDBY_READY="$READY"
    # <id>.conf in the app's session folder: key=value -> <PREFIX><KEY>
    if [ -f "$AF/$E16_CONF" ]; then
      while IFS='=' read -r k v; do
        case "$k" in ''|\#*) continue;; *[!a-z0-9_]*) continue;; esac
        export "$E16_PREFIX$(echo "$k" | tr a-z A-Z)=$v"
      done < "$AF/$E16_CONF"
    fi
    # env= lines from app.ini; ${STICK} / ${APP_DIR} replaced
    if [ -n "$E16_ENV" ]; then
      echo "$E16_ENV" | while IFS= read -r l; do echo "$l"; done > $S/env.$$
      while IFS= read -r l; do
        l=$(echo "$l" | sed "s#\${STICK}#$AF#g; s#\${APP_DIR}#$E16_DIR#g")
        case "$l" in *=*) export "$l";; esac
      done < $S/env.$$; rm -f $S/env.$$
    fi
    # preload= (e.g. STOCK + CAPTURE's libsp16tap.so): copied to RAM, loaded first
    if [ -n "$E16_PRELOAD" ] && [ -f "$E16_PRELOAD" ]; then
      pl=$S/run/$(basename "$E16_PRELOAD")
      cp "$E16_PRELOAD" "$pl" 2>/dev/null || pl=$E16_PRELOAD
      export LD_PRELOAD="$pl"
    fi
    if [ "$E16_SCRIPT" = 1 ]; then exec /bin/sh $EXE $E16_ARGS < /dev/null; fi   # exe=*.sh (always in place)
    exec $EXE $E16_ARGS < /dev/null
  ) &
  c=$!
  echo $c > $S/child.pid
  # polled, not a plain wait: a USB STOP request must reach this shell while the app runs
  while [ -d /proc/$c ] && [ "$(sed -n 's/^State:[[:space:]]*\(.\).*/\1/p' /proc/$c/status 2>/dev/null)" != Z ]; do
    if [ -f $S/release_log ] && [ ! -f $S/log_moved ]; then
      log_to_ram $S/log_moved; say "USB STOP: this log is in RAM now ($RAMLOG), the stick can go read-only"
    fi
    if [ -n "$USB_DEV" ] && [ ! -f $S/app_stick_gone ] && stick_out "$USB_DEV" "$AF"; then
      touch $S/app_stick_gone; say "the USB stick is gone: ending $E16_ID"; end_child $c
    fi
    sleep 1
  done
  wait $c; rc=$?
  rm -f $S/child.pid
  # a program can end by itself when its stick is pulled, before the look above: no crash of the program
  if [ -n "$USB_DEV" ] && [ ! -f $S/app_stick_gone ]; then
    stick_out "$USB_DEV" "$AF" || { [ $rc -ne 0 ] && sleep 1; }
    stick_out "$USB_DEV" "$AF" && { touch $S/app_stick_gone; say "the USB stick is gone"; }
  fi
  undo_mounts
  secs=$(( $(date +%s) - t0 ))
  say "$E16_ID ended: rc=$rc after ${secs}s"
  if [ $rc = 76 ] && [ ! -f $S/request ]; then        # saved, "switch the unit off"
    echo 0 > $S/crashes; NEXT=menu_list
    if [ -n "$READY" ] && [ -f "$READY" ] && [ ! -s "$READY" ]; then rm -rf $S/power.$$; power_off
    else MSG="NOT SWITCHED OFF: $E16_NAME DID NOT CONFIRM THAT IT SAVED"; say "exit 76 without a valid receipt: staying on"; fi
    return 0
  fi
  rm -rf $S/power.$$
  if [ -f $S/app_stick_gone ]; then
    rm -f $S/app_stick_gone; echo 0 > $S/crashes; NEXT=menu_list
    MSG="THE USB STICK WAS PULLED: $E16_NAME WAS STOPPED"; return 0
  fi
  # crash on start: counted; 3 in a row -> the official software (user 2026-12-08)
  if [ $rc -ne 0 ] && [ $secs -lt 10 ]; then
    n=$(( $(cat $S/crashes 2>/dev/null || echo 0) + 1 )); echo $n > $S/crashes
    MSG="$E16_NAME STOPPED AT ONCE (CODE $rc): SEE bootmenu.log"
    [ $n -ge 3 ] && { say "3 crashes on start in a row: the official software"; NEXT=official; return 0; }
  else echo 0 > $S/crashes; MSG=""; fi
  NEXT=menu_list
}

# ---- kernel=6.12: kexec into Linux 6.12 (launch612.sh). Returns only when the launch was called off ----
run_k612() {
  state "kexec $E16_ID"
  say "start $E16_ID@$E16_SOURCE on Linux 6.12 (kexec)"
  stop_stock
  undo_mounts
  KR=/dev/shm/ember16-k612; mkdir -p $KR
  # nothing of ours may keep a file open on the storage: our output to RAM, the stick watcher stopped
  SESSION_LOG=$LOG
  exec >> $KR/runner.log 2>&1
  w=$(cat $S/watcher.pid 2>/dev/null)
  [ -n "$w" ] && { kill -9 "$w" 2>/dev/null; rm -f $S/watcher.pid; }
  sh $S/launch612.sh --folder "$AF" --app "$E16_ID" --dir "$E16_DIR" --image "$E16_IMAGE" --cmdline "$E16_CMDLINE" \
     --splash "$E16_SPLASH" --log "$SESSION_LOG"
  rc=$?
  # still here: the launch was called off (and undone); back to the session log and the menu
  why=$(cat $KR/reason 2>/dev/null)
  # (a failed exec of a redirection would end this shell: probe first; storage gone = keep logging to RAM)
  if ( : >> "$SESSION_LOG" ) 2>/dev/null; then
    exec >> "$SESSION_LOG" 2>&1
    { echo "---- launch612 (RAM log):"; cat $KR/launch.log $KR/runner.log 2>/dev/null; } >> "$SESSION_LOG" 2>/dev/null
    rm -f $KR/launch.log $KR/runner.log
  else LOG=$KR/runner.log; echo $LOG > $S/log.path; say "the session log cannot be written: this log stays in RAM ($LOG)"; fi
  say "6.12 launch of $E16_ID called off (rc=$rc): $why"
  [ -n "$w" ] && [ ! -f $S/stick_gone ] && watch_stick
  MSG="$E16_NAME: LINUX 6.12 NOT STARTED - $(echo "${why:-see bootmenu.log}" | tr a-z A-Z)"
  NEXT=menu_list
}

# ---- switch the unit off (standby.sh); returns only when it is still on, with the reason in MSG ----
power_off() {
  state standby
  say "switching off: the last line in this log; the rest is in RAM"
  mkdir -p $S/run; [ -f $S/log_moved ] || log_to_ram $S/log_moved
  w=$(cat $S/watcher.pid 2>/dev/null)                 # it holds the log, and would take a closed stick for a pulled one
  [ -n "$w" ] && kill -9 "$w" 2>/dev/null; rm -f $S/watcher.pid
  cd /                                                # we may have started inside the boot image on /mnt/iso
  # the menu worked: a good start. The eMMC hook writes its counter back to 0 only about half a minute after power-on, and at 3 it is
  # off for good. Not in a stick session: a raised counter there can be an installation that really does not start
  b=$F/bootfail
  if [ "$F" = /mnt/emmc/sp16boot ] && [ -s $b ] && [ "$(cat $b)" != 0 ]; then
    if echo 0 > $b.e16tmp && mv -f $b.e16tmp $b; then say "boot counter back to 0"; else rm -f $b.e16tmp; say "the boot counter could not be written"; fi
  fi
  sync
  sh $S/standby.sh
  MSG=$(cat $S/standby.msg 2>/dev/null); [ -n "$MSG" ] || MSG="NOT SWITCHED OFF: SEE bootmenu.log"
  [ -d "$F" ] && cat $RAMLOG >> "$F/bootmenu.log" 2>/dev/null
  watch_stick
}

# ---- requests (ctl) ----
take_request() {
  [ -f $S/request ] || return 1
  read -r verb arg < $S/request; rm -f $S/request
  say "request: $verb $arg"
  case "$verb" in
    menu) NEXT=menu_list;;
    run) NEXT=run; SPEC=$arg;;
    official|stock) NEXT=official;;
    stop) NEXT=idle;;
    *) say "unknown request $verb"; return 1;;
  esac
  return 0
}

next_for_choice() {   # after sourcing choice.sh
  AF=${E16_FOLDER:-$F}                                # the app's session folder: $F, or the stick for <id>@usb
  if [ "$E16_KIND" = official ]; then NEXT=official
  elif [ "$E16_KERNEL" = 6.12 ]; then NEXT=k612
  else NEXT=app; fi
}

# ---- the loop ----
say "Ember16 boot runner $$: folder $F"
# at power-on a stick's image can run before stock has started: wait until stock holds the front panel (the internal
# hook's own signal), else stock would start later and fight the app for the screen and panel
up=$(cut -d. -f1 /proc/uptime)
if [ "$up" -lt 120 ]; then
  say "boot (uptime ${up}s): waiting for the official software to take the panel"
  i=0; first=1
  while [ $i -lt 60 ]; do
    for p in $(stock_pids); do ls -l /proc/$p/fd 2>/dev/null | grep -q subucom_spi0 && i=99; done
    [ $i -ge 99 ] && break; first=0; sleep 1; i=$((i+1))
  done
  # held already at the first look (the eMMC hook starts us 3 s after stock took the panel): no extra second of the
  # stock screen; seen only now (a stick's image ran early): one second for stock to settle, as before
  if [ $first = 1 ] && [ $i -ge 99 ]; then say "stock already holds the panel: the menu now"; else sleep 1; fi
fi
watch_stick
NEXT=menu_cold; MSG=""
while :; do
  [ -f $S/stick_gone ] && break
  take_request
  case "$NEXT" in
    menu_cold|menu_list)
      state menu
      rm -f $S/choice.sh
      extra=""; [ "$NEXT" = menu_list ] && extra=--always-menu
      # --internal / --usb: the stick's programs in an internal session, INSTALL TO INTERNAL, UPDATE FROM USB, ROLLBACK, REMOVE (user 2026-12-19). The menu writes only
      # inside /mnt/emmc/sp16boot/{apps/<id>,kernel,.install}, and only when /mnt/emmc is a mounted vfat volume.
      $S/bin/ember16boot menu --folder "$F" --embedded $S/apps $PLACES \
        --choice $S/choice.sh $extra ${MSG:+--message "$MSG"} &
      echo $! > $S/child.pid; wait $!; mrc=$?; rm -f $S/child.pid; MSG=""
      [ $mrc -eq 6 ] && { touch $S/stick_gone; break; }
      [ $mrc -eq 7 ] && { power_off; NEXT=menu_list; continue; }          # POWER in the menu
      take_request && continue
      if [ -f $S/choice.sh ]; then . $S/choice.sh; next_for_choice
      else say "menu: no choice (rc=$mrc)"; NEXT=official; fi
      ;;
    run)
      state run
      if $S/bin/ember16boot resolve --folder "$F" --embedded $S/apps $PLACES --choice $S/choice.sh "$SPEC"; then
        . $S/choice.sh; next_for_choice
      else
        say "run $SPEC: not found"; NEXT=menu_list      # not idle: stock is away by now, and only the menu reads POWER
        case "$SPEC" in *@usb) MSG="NOT ON THE USB STICK, OR THE STICK IS NOT IN: ${SPEC%@usb}";; *) MSG="NOT FOUND: $SPEC";; esac
      fi
      ;;
    app) run_app || NEXT=menu_list;;
    k612) run_k612;;
    official) state official; restore_stock; NEXT=idle;;
    idle) state idle; sleep 1;;
  esac
done
# ---- session end ----
touch $S/done
undo_mounts
restore_stock
rm -f $S/runner.pid $S/state
say "session ended"; sync
