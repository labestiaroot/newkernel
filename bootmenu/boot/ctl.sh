#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# Ember16 boot: control the session over ssh / telnet (docs/BOOT_SPEC.md 5.2). Our own script.
#   ctl status | menu | run ID[@stick|@usb|@embedded] | start | official | stop | update [ID[@usb]] < BIN | list | log [N] | follow
#       | check ID      (a kernel=6.12 app: every launch check, no change to the unit; prints the insmod line)
# A child that is the stock application is only ever stopped with SIGKILL.
S=/tmp/bootmenu
U=/media/usb1/sda1
PLACES="--internal /mnt/emmc/sp16boot --usb $U"
LOG=$(cat $S/log.path 2>/dev/null); F=$(cat $S/usb.path 2>/dev/null)
die() { echo "ctl: $*" >&2; exit 1; }
alive() { r=$(cat $S/runner.pid 2>/dev/null); [ -n "$r" ] && kill -0 "$r" 2>/dev/null; }
request() {
  alive || die "no Ember16 boot session is running"
  echo "$*" > $S/request
  c=$(cat $S/child.pid 2>/dev/null)
  if [ -n "$c" ]; then
    if [ "$(cat /proc/$c/comm 2>/dev/null)" = EP085_Main_R ]; then kill -9 "$c" 2>/dev/null   # never SIGTERM stock
    else
      kill "$c" 2>/dev/null; i=0
      while [ "$(cat $S/child.pid 2>/dev/null)" = "$c" ] && [ $i -lt 10 ]; do sleep 1; i=$((i+1)); done
      [ "$(cat $S/child.pid 2>/dev/null)" = "$c" ] && { echo "ctl: $c ignored SIGTERM: SIGKILL"; kill -9 "$c" 2>/dev/null; }
    fi
  fi
  i=0; while [ -f $S/request ] && [ $i -lt 15 ]; do sleep 1; i=$((i+1)); done
  echo "ctl: $* -> $(cat $S/state 2>/dev/null)"
}
case "$1" in
  status)
    echo "runner    $(cat $S/runner.pid 2>/dev/null) $(alive && echo alive || echo 'not running'), state: $(cat $S/state 2>/dev/null)"
    c=$(cat $S/child.pid 2>/dev/null); echo "child     ${c:-none} $( [ -n "$c" ] && cat /proc/$c/comm 2>/dev/null)"
    p=""; for d in /proc/[0-9]*; do [ "$(cat $d/comm 2>/dev/null)" = EP085_Main_R ] && p="$p ${d#/proc/}"; done
    echo "official ${p:- not running}"
    echo "last      $(cat "$F/bootmenu.last" 2>/dev/null)"
    echo "folder    $F"; echo "log       $LOG"
    ;;
  menu) request menu;;
  run) [ -n "$2" ] || die "name the app: ctl run ID"; request run "$2";;
  start) l=$(cat "$F/bootmenu.last" 2>/dev/null); [ -n "$l" ] || die "no last app"; request run "$l";;
  official|stock) request official;;
  stop) request stop;;
  update)
    [ -t 0 ] && die "send the program on stdin: ssh UNIT ctl update [ID] < app"
    id=${2:-$(cat "$F/bootmenu.last" 2>/dev/null)}
    # <id>@usb, also as the last app: the stick's copy in an internal session, never the internal one
    case "$id" in *@usb) A=$U; src=usb;; *) A=$F; src=stick;; esac
    id=${id%%@*}
    [ -n "$id" ] && [ "$id" != official ] || die "name the app: ctl update ID < app"
    [ -d "$A/apps/$id" ] || die "no app folder $A/apps/$id"
    new=/dev/shm/ctl_update.$$
    cat > "$new" || { rm -f "$new"; die "upload failed"; }
    dd if="$new" bs=4 count=1 2>/dev/null | grep -q ELF || { rm -f "$new"; die "not a program (no ELF header)"; }
    t="$A/apps/$id/$id"
    cp "$new" "$t.new" && mv -f "$t.new" "$t" || { rm -f "$new" "$t.new"; die "cannot write $t"; }
    rm -f "$new"; sync
    echo "ctl: $(wc -c < "$t") bytes -> $t"
    request run "$id@$src"
    ;;
  list) $S/bin/ember16boot list --folder "$F" --embedded $S/apps $PLACES;;
  check)
    [ -n "$2" ] || die "name the app: ctl check ID"
    t=/dev/shm/ctl_check.$$
    $S/bin/ember16boot resolve --no-last --folder "$F" --embedded $S/apps $PLACES --choice $t "$2" || die "no app $2"
    . $t; rm -f $t
    [ "$E16_KERNEL" = 6.12 ] || die "$2 is not a kernel=6.12 app"
    sh $S/launch612.sh --dry-run --folder "${E16_FOLDER:-$F}" --app "$E16_ID" --dir "$E16_DIR" --image "$E16_IMAGE" --cmdline "$E16_CMDLINE" \
       --splash "$E16_SPLASH"
    ;;
  log) tail -n "${2:-100}" "$LOG";;
  follow) tail -f "$LOG";;
  *) sed -n '3p' "$0" | sed 's/^# *//'; exit 2;;
esac
