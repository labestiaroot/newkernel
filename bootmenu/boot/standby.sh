#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# Ember16 boot: switch the unit off (BOOT_SPEC 6.6). Run by runner.sh once no app is running, with its log in RAM:
#   standby.sh        exit 0 is never seen (the power goes); 1 = still on, everything writable again, the reason in
#                     $S/standby.msg (one line for the menu)
# Order: the boot image unmounted, every holder of the drives ended, sync, the internal drive and the stick read-only
# (else unmounted), and only then the front panel is asked to cut the power. Anything that fails before that = stay on.
# Tests (tools/standby_test.sh): SB_ROOT = a made-up /proc, SB_DO = "echo" style runner for what changes the unit.
R=${SB_ROOT:-}; S=${SB_STAGE:-/tmp/bootmenu}; DO=${SB_DO:-}
say() { echo "[standby $(date '+%H:%M:%S')] $*"; }
mounted() { grep -q " $1 " $R/proc/mounts 2>/dev/null; }
top() { grep " $1 " $R/proc/mounts | tail -1; }      # the last line is what is seen at $1 (a stick with two FAT partitions: one over the other)
options() { top $1 | cut -d' ' -f4; }
CHANGED=""; GONE=""
away() {   # unmounts what is seen at $1; noted, for back()
  l=$(top $1); $DO umount "$1" 2>/dev/null || return 1
  GONE="$(echo "$l" | cut -d' ' -f1-4 | sed 's/codepage=cp/codepage=/')
$GONE"      # the kernel shows codepage=cp437 and takes only 437
}
back() {   # undo, newest first, then give up. Writable first: what comes back after that goes over it
  for m in $CHANGED; do $DO mount -o remount,rw "$m" && say "$m writable again"; done
  echo "$GONE" | while read -r d m t o; do [ -n "$m" ] && $DO mount -t "$t" -o "$o" "$d" "$m" && say "$m mounted again"; done
  echo "NOT SWITCHED OFF: $1" > $S/standby.msg
  say "not switched off: $1"
  exit 1
}
cd /
rm -f $S/standby.msg
for i in 1 2 3 4; do          # the boot image (a loop device over autoexec.bin, opened writable) would hold its drive
  mounted /mnt/iso || break
  dev=$(top /mnt/iso | cut -d' ' -f1)
  $DO umount /mnt/iso 2>/dev/null || $DO umount -l /mnt/iso 2>/dev/null
  case "$dev" in /dev/loop*) $DO losetup -d "$dev" 2>/dev/null;; esac
done
holders() {   # pids with an open file, their folder or their program on $1; never init, us or the runner
  for d in $R/proc/[0-9]*; do
    p=${d##*/}
    [ "$p" = 1 ] || [ "$p" = $$ ] || [ "$p" = "$PPID" ] && continue
    for l in $d/cwd $d/root $d/exe $d/fd/*; do
      case "$(readlink "$l" 2>/dev/null)" in "$1"|"$1"/*) echo "$p"; break;; esac
    done
  done
}
mounted /root/data && [ "$(grep ' /root/data ' $R/proc/mounts | tail -1 | cut -d' ' -f3)" = vfat ] && back "THE APP'S DATA FOLDER IS STILL IN USE"
DRIVES=""
for m in /mnt/emmc /media/usb1/sda1; do mounted $m && DRIVES="$DRIVES $m"; done
for m in $DRIVES; do
  for p in $(holders $m); do say "$m busy: $p ($(cat $R/proc/$p/comm 2>/dev/null)): ended"; $DO kill -9 "$p"; KILLED=1; done
done
[ -n "$KILLED" ] && sleep 1
sync; sync
for m in $DRIVES; do
  name="THE USB STICK"; [ $m = /mnt/emmc ] && name="THE INTERNAL DRIVE"
  for i in 1 2 3 4; do [ "$(grep -c " $m " $R/proc/mounts)" -gt 1 ] && away $m; done     # the ones below are written too
  [ "$(grep -c " $m " $R/proc/mounts)" -gt 1 ] && back "$name IS STILL IN USE"
  case ",$(options $m)," in *,ro,*) continue;; esac
  if $DO mount -o remount,ro "$m" 2>/dev/null; then CHANGED="$m $CHANGED"
  elif ! away $m; then back "$name IS STILL IN USE"; fi
  mounted "$m" && case ",$(options $m)," in *,rw,*) back "$m IS STILL WRITABLE";; esac
done
sync
say "drives closed: ${DRIVES:-none}; asking the front panel to cut the power"
$DO $S/bin/ember16boot standby
back "THE FRONT PANEL DID NOT ANSWER"
