#!/bin/sh
# Ember16 boot: start a kernel=6.12 app by kexec from the stock kernel (docs/BOOT_SPEC.md 14). Our own script.
# The steps and their order are the hand launch that worked on the unit on 2026-12-17; nothing here writes NAND,
# U-Boot or the eMMC (the eMMC and the stick are only made read-only).
#
#   launch612.sh [--dry-run] --folder F --app ID [--dir APP_DIR] [--image REL] [--cmdline "WORDS"] [--log SESSION_LOG]
#
#   --dry-run  every check, then print the insmod line; kills, unmounts, CPUs, network and insmod are NOT done.
#   F          the session folder (/mnt/emmc/sp16boot or the stick root); shared files in F/kernel/.
#   ID         the app folder name under F/apps/; handed to 6.12 as sp16_app=ID (the 6.12 side starts ID/<exe>),
#              with sp16_source=emmc|usb, sp16_folder=<F inside that volume> and sp16_contract=0.2 (BOOT_SPEC 14).
#   REL        image= from app.ini, relative to the app folder. Default: APP_DIR/zImage-sp16-dtb, else
#              F/kernel/zImage-sp16-dtb. kexec_ram.ko: always F/kernel/kexec_ram.ko.
#              Each needs <file>.sha256 beside it (64 hex digits, optionally followed by the file name).
#   WORDS      cmdline= from app.ini: extra kernel words, appended.
#   --splash P the app's checked splash (full path); passed as sp16_splash=<path relative to F> so the 6.12 side can
#              show the same picture. Our overlay (the splash) stays on screen through the switch; only a test device
#              (sp16_dev=) with NO splash clears it, so the loader's colour bands on fb0 show, as in the tested launch.
#   F/devaccess or F/devaccess.conf (test devices): adds sp16_dev=ssh,http[,telnet] (contract 7.1). Our own listeners
#              (the app's network watcher, remote-access programs, the DHCP client) are stopped only at the read-only step, and
#              only when they hold the storage; the network stays up until just before the jump.
#
# Exit: 0 dry run passed; 1 a check failed, nothing was touched; 2 usage; 3 failed after the teardown began, undone
# as far as possible (storage back to read-write, CPUs and eth0 back up). A real launch does not return.
# The reason for a failure is in $RD/reason (one short line, for the menu) and every step is in $RD/launch.log (RAM)
# and, until the storage goes read-only, in SESSION_LOG.
#
# Test hooks (tools/boot612_test.sh): E16K_ROOT (prefix for /proc and /sys), E16K_SHM (/dev/shm), E16K_IFCONFIG,
# E16K_INSMOD, E16K_BOOTFAIL, E16K_FAKE=1 (do every step but only print what would change), E16K_WAIT (bootfail wait, s).
export PATH=/sbin:/usr/sbin:/bin:/usr/bin:$PATH   # an ssh shell has no /sbin (insmod, ifconfig)
R=${E16K_ROOT:-}
SHM=${E16K_SHM:-/dev/shm}
IFCONFIG=${E16K_IFCONFIG:-/sbin/ifconfig}
INSMOD=${E16K_INSMOD:-/sbin/insmod}
BOOTFAIL=${E16K_BOOTFAIL:-/mnt/emmc/sp16boot/bootfail}
WAIT=${E16K_WAIT:-60}
FAKE=${E16K_FAKE:-0}
S=/tmp/bootmenu
RD=$SHM/ember16-k612
DRY=0; F=""; ID=""; DIR=""; IMG=""; EXTRA=""; SLOG=""; SPL=""; SPLHOLD=0; FBH=""; UBI=""
while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY=1;;
    --folder) F=${2%/}; shift;;
    --app) ID=$2; shift;;
    --dir) DIR=$2; shift;;
    --image) IMG=$2; shift;;
    --cmdline) EXTRA=$2; shift;;
    --log) SLOG=$2; shift;;
    --splash) SPL=$2; shift;;
    *) echo "usage: launch612.sh [--dry-run] --folder F --app ID [--dir D] [--image REL] [--cmdline W] [--log L]" >&2; exit 2;;
  esac
  shift
done
[ -n "$F" ] && [ -n "$ID" ] || { echo "launch612: --folder and --app are needed" >&2; exit 2; }
[ -n "$DIR" ] || DIR=$F/apps/$ID
mkdir -p $RD 2>/dev/null || { echo "launch612: cannot make $RD" >&2; exit 1; }
LOGF=$RD/launch.log
rm -f $RD/reason
STAGE=pre          # pre: nothing touched yet; down: the teardown began
say() {   # RAM log always; the session log while the storage is still read-write
  l="[launch612 $(date '+%H:%M:%S')] $*"
  echo "$l" >> $LOGF
  [ -n "$SLOG" ] && [ -z "$SAY_RAM" ] && echo "$l" >> "$SLOG" 2>/dev/null
  [ $DRY = 1 ] && echo "$l"
  return 0
}
act() {   # a step that changes the unit: printed only in a dry run or under E16K_FAKE
  if [ $DRY = 1 ] || [ "$FAKE" = 1 ]; then say "would run: $*"; return 0; fi
  "$@"
}
put() {   # put VALUE FILE (sysfs)
  if [ $DRY = 1 ] || [ "$FAKE" = 1 ]; then say "would write $1 > $2"; return 0; fi
  echo "$1" > "$2"
}
sha_of() {
  if command -v openssl >/dev/null 2>&1; then openssl dgst -sha256 "$1" 2>/dev/null | sed 's/^.*= *//'
  else sha256sum "$1" 2>/dev/null | cut -d' ' -f1; fi
}
want_sha() { sed -n '1s/^[[:space:]]*\([0-9a-fA-F]\{64\}\).*/\1/p' "$1.sha256" 2>/dev/null | tr 'A-F' 'a-f'; }

# ---- the undo (only after STAGE=down) ----
UNMOUNTED=""; KILLED_NETWATCH=""; CPUS_OFF=""; ETH_DOWN=0; MUTED=0
undo() {
  [ $MUTED = 1 ] && { act $S/bin/ember16boot mute off || say "unmute failed"; }
  for c in $CPUS_OFF; do put 1 $R/sys/devices/system/cpu/cpu$c/online 2>/dev/null; done
  [ $ETH_DOWN = 1 ] && act $IFCONFIG eth0 up 2>/dev/null
  for m in /mnt/emmc /media/usb1/sda1; do
    grep -q " $m " $R/proc/mounts 2>/dev/null && act mount -o remount,rw $m 2>/dev/null
  done
  # anything we unmounted: mount it again as it was ("dev fstype options" per line)
  echo "$UNMOUNTED" | while read -r m dev t o; do
    [ -n "$m" ] && act mount -t "$t" -o "$o" "$dev" "$m" 2>/dev/null
  done
  if [ -n "$KILLED_NETWATCH" ]; then   # our app's network watcher (it restarts what it had started itself)
    say "restarting the network watcher"
    if [ $DRY = 1 ] || [ "$FAKE" = 1 ]; then say "would restart: $KILLED_NETWATCH"
    else ( cd / && eval "$KILLED_NETWATCH" ) < /dev/null > /dev/null 2>&1 & fi
  fi
  STAGE=pre
}
fail() {
  echo "$1" > $RD/reason
  if [ "$STAGE" = down ]; then say "ABORT after the teardown began: $1"; undo; say "undone; back to the menu"; sync; exit 3; fi
  say "ABORT: $1 (nothing was changed)"; exit 1
}

say "app $ID, folder $DIR$( [ $DRY = 1 ] && echo ' (DRY RUN)')"

# ---- 1. check everything that can fail, before anything is stopped ----
case "$ID" in *[!a-z0-9_-]*|'') fail "app id $ID: only a-z 0-9 _ - (contract 0.2)";; esac
[ ${#ID} -le 32 ] || fail "app id $ID: longer than 32"
[ -d "$DIR" ] || fail "no app folder $DIR"
case "$IMG" in
  "") if [ -f "$DIR/zImage-sp16-dtb" ]; then IMAGE=$DIR/zImage-sp16-dtb; else IMAGE=$F/kernel/zImage-sp16-dtb; fi;;
  /*|*..*|*[!A-Za-z0-9._/-]*) fail "image=$IMG is not allowed";;
  *) IMAGE=$DIR/$IMG;;
esac
KO=$F/kernel/kexec_ram.ko          # the loader is always the shared one (shared contract 6.1)
for f in "$IMAGE" "$KO"; do
  [ -f "$f" ] || fail "missing $f"
  w=$(want_sha "$f"); [ -n "$w" ] || fail "missing or bad $f.sha256"
  h=$(sha_of "$f"); [ "$h" = "$w" ] || fail "SHA-256 of $(basename "$f") does not match"
done
say "image $IMAGE and $KO: SHA-256 ok"
k=$(cat $R/proc/sys/kernel/osrelease 2>/dev/null); [ -n "$k" ] || k=$(uname -r)
case "$k" in 3.0.101*) ;; *) fail "running kernel is $k, not the stock 3.0.101";; esac
[ -x "$INSMOD" ] || fail "no $INSMOD"
[ -x "$IFCONFIG" ] || fail "no $IFCONFIG"
command -v readlink >/dev/null 2>&1 || fail "no readlink (cannot find what keeps the storage busy)"
# The loader holds the internal flash before the jump and refuses unless it is told how many UBI devices stock has
# attached (newkernel PR #128). Count the devices, not their volumes (ubi7, not ubi7_0). An older loader has no such
# parameter, and the stock kernel refuses a module with an unknown one: pass it only to a loader that has it.
if grep -q 'parm=ubi_devices:' "$KO" 2>/dev/null; then
  n=0
  for d in $R/sys/class/ubi/ubi[0-9]*; do
    case "${d##*/}" in *_*) continue;; esac
    [ -d "$d" ] && n=$((n+1))
  done
  [ $n -gt 0 ] || fail "no UBI device in /sys/class/ubi (the loader needs their number)"
  UBI=ubi_devices=$n
  say "loader: told that $n UBI devices are attached"
fi

# ---- 2. the kernel command line ----
mac=$(tr 'A-F' 'a-f' < $R/sys/class/net/eth0/address 2>/dev/null)
echo "$mac" | grep -q '^[0-9a-f][0-9a-f]\(:[0-9a-f][0-9a-f]\)\{5\}$' || fail "no MAC address on eth0"
mask2prefix() {   # 255.255.255.0 -> 24; nothing for a mask that is not contiguous
  n=0; z=0
  for o in $(echo "$1" | tr '.' ' '); do
    case "$o" in 255) [ $z = 0 ] || return; n=$((n+8));; 0) z=1;;
      254|252|248|240|224|192|128) [ $z = 0 ] || return; z=1
        case $o in 254) n=$((n+7));; 252) n=$((n+6));; 248) n=$((n+5));; 240) n=$((n+4));; 224) n=$((n+3));; 192) n=$((n+2));; 128) n=$((n+1));; esac;;
      *) return;; esac
  done
  [ $n -ge 1 ] && echo $n
}
ifc=$($IFCONFIG eth0 2>/dev/null)
addr=$(echo "$ifc" | sed -n 's/.*inet addr:\([0-9.]*\).*/\1/p; s/.*inet \([0-9.]*\) .*/\1/p' | head -1)
mask=$(echo "$ifc" | sed -n 's/.*Mask:\([0-9.]*\).*/\1/p; s/.*netmask \([0-9.]*\).*/\1/p' | head -1)
IP=""
if echo "$addr" | grep -q '^[0-9]\{1,3\}\(\.[0-9]\{1,3\}\)\{3\}$' && p=$(mask2prefix "$mask") && [ -n "$p" ]; then IP="sp16_ip=$addr/$p"
else say "eth0 has no usable address: no sp16_ip (6.12 uses its link-local fallback)"; fi
# where the session folder is, as 6.12 must find it (contract 0.2 6.3): the volume + the path inside it
FV=${F#"${E16K_FS:-}"}            # (tests: E16K_FS = where the fake volumes are)
case "$FV" in
  /mnt/emmc|/mnt/emmc/*) SRC=emmc; REL=${FV#/mnt/emmc}; REL=${REL#/};;
  /media/usb1/sda1|/media/usb1/sda1/*) SRC=usb; REL=${FV#/media/usb1/sda1}; REL=${REL#/};;
  *) fail "session folder $F is neither on the eMMC nor on the stick";;
esac
case "$REL" in *[!A-Za-z0-9._/-]*) fail "session folder $F has characters the command line cannot carry";; esac
CMD="nohz_full=3 rcu_nocbs=3 panic=10${IP:+ $IP} fec.macaddr=0x$(echo $mac | sed 's/:/,0x/g') sp16_app=$ID sp16_source=$SRC sp16_folder=$REL sp16_contract=0.2"
# test devices only (shared contract 0.2 7.1): F/devaccess = ssh+http; F/devaccess.conf = one by one
# (ssh=1 telnet=1 http=1 http_port=N). 6.12 brings them up again on the same address; the keys stay in
# F/ssh/authorized_keys, which 6.12 reads itself (never on the command line). No flag file: nothing is added.
DEV=""; HPORT=""
if [ -f "$F/devaccess.conf" ]; then
  for k in ssh telnet http; do
    [ "$(tr -d '\r' < "$F/devaccess.conf" | sed -n "s/^[[:space:]]*$k[[:space:]]*=[[:space:]]*\([0-9]*\).*/\1/p" | tail -1)" = 1 ] && DEV="$DEV,$k"
  done
  HPORT=$(tr -d '\r' < "$F/devaccess.conf" | sed -n 's/^[[:space:]]*http_port[[:space:]]*=[[:space:]]*\([0-9]\{1,5\}\)[[:space:]]*$/\1/p' | tail -1)
elif [ -f "$F/devaccess" ]; then DEV=",ssh,http"; fi             # telnet only with telnet=1
DEV=${DEV#,}
if [ -n "$DEV" ]; then
  CMD="$CMD sp16_dev=$DEV"
  case ",$DEV," in *,http,*) [ -n "$HPORT" ] && CMD="$CMD sp16_dev_http_port=$HPORT";; esac
  case ",$DEV," in *,ssh,*) [ -s "$F/ssh/authorized_keys" ] || say "devaccess: ssh asked but $F/ssh/authorized_keys is missing";; esac
  say "devaccess: $DEV handed to 6.12"
fi
if [ -n "$SPL" ]; then
  rel=${SPL#"$F"/}
  case "$rel" in /*|*..*|*[!A-Za-z0-9._/-]*|'') say "splash $SPL is not under the session folder or has odd characters: not passed";;
    *) CMD="$CMD sp16_splash=$rel"
       # the splash stays through the switch: the 6.12 kernel keeps the running display (no IPU reset) until its init
       # draws the same picture (newkernel patch 0080, at most 4 s; an older kernel ignores the word), and prints only
       # warnings on its serial console (each line at 115200 baud stalls the boot ~6.7 ms: ~1.2 s on the unit).
       # cmdline= words come after these, so an app.ini can change either (loglevel=7, ..._hold_ms=0).
       # pwm_bl.keep_running=1: the backlight stays at the level it has now until the app sets its own (patch 0083)
       if [ "${E16K_SPLASH_HOLD:-1}" != 0 ]; then
         CMD="$CMD imx_ipu_v3.boot_display_hold_ms=4000 pwm_bl.keep_running=1 loglevel=5"; SPLHOLD=1
       fi;; esac
fi
for w in $EXTRA; do
  case "$w" in *[!A-Za-z0-9._,:=/+-]*) fail "cmdline word $w is not allowed";; esac
  CMD="$CMD $w"
done
[ ${#CMD} -le 960 ] || fail "kernel command line too long (${#CMD} > 960 bytes)"
say "cmdline: $(echo "$CMD" | sed 's/fec.macaddr=[^ ]*/fec.macaddr=<mac>/; s/sp16_ip=[^ ]*/sp16_ip=<addr>/')"   # never in a file

# the eMMC hook's bootfail counter (BOOT_SPEC 2.2): the hook writes N+1 at power-on and 0 again ~33 s after stock
# opened the panel; a kexec inside that window would leave it raised (3 = the hook is off for good).
#   1 = only this boot's own count (the boots before ended well): the boot got as far as a working menu and a launch,
#       which is more than the hook's "30 s alive" proves, so we put it back to 0 ourselves and go on at once (it was
#       a 10-23 s wait on every 6.12 start). A 6.12 start that then fails is counted by k612.boots (the menu's own
#       counter: K612_MAX auto-starts without a good start = the menu), not by this one.
#   2 or more = an earlier boot did not survive its window: left as it is, and we wait for the hook as before.
# E16K_BOOTFAIL_KEEP=1: never write it (the old behaviour: always wait).
BF_ZERO=0
if [ -f "$BOOTFAIL" ]; then
  i=0
  while b=$(cat "$BOOTFAIL" 2>/dev/null); [ -n "$b" ] && [ "$b" != 0 ]; do   # empty = 0, as the hook reads it
    if [ $i = 0 ] && [ "$b" = 1 ] && [ "${E16K_BOOTFAIL_KEEP:-0}" != 1 ]; then
      BF_ZERO=1                       # written back to 0 just before the teardown, after every check passed
      [ $DRY = 1 ] && say "bootfail reads 1 (this boot only): a real launch puts it back to 0 just before the teardown"
      break
    fi
    [ $DRY = 1 ] && { say "bootfail reads $b: a real launch waits up to ${WAIT}s for 0"; break; }
    [ $i -ge "$WAIT" ] && fail "the boot counter did not go back to 0"
    [ $i = 0 ] && say "waiting for the boot counter to read 0 (it read $b: an earlier boot did not survive its window)"
    sleep 1; i=$((i+1))
  done
fi
# the storage to make read-only: the eMMC and the stick. A bind left on /root/data = stop (never unmount it here).
grep -q ' /root/data vfat ' $R/proc/mounts && fail "/root/data is still bound to a folder on FAT"
MOUNTS=""
for m in /mnt/emmc /media/usb1/sda1; do grep -q " $m " $R/proc/mounts && MOUNTS="$MOUNTS $m"; done
holders() {   # pid<TAB>name of processes with their cwd, root, program, an open file or a mapped file on $1
  for d in $R/proc/[0-9]*; do
    p=${d##*/}
    [ "$p" = 1 ] || [ "$p" = $$ ] || [ "$p" = "$PPID" ] && continue
    hit=""
    for l in $d/cwd $d/root $d/exe $d/fd/*; do
      t=$(readlink "$l" 2>/dev/null)
      case "$t" in "$1"|"$1"/*) hit=1; break;; esac
    done
    [ -z "$hit" ] && grep -q " $1/" $d/maps 2>/dev/null && hit=1
    [ -n "$hit" ] && printf '%s\t%s\n' "$p" "$(cat $d/comm 2>/dev/null)"
  done
}
for m in $MOUNTS; do
  hl=$(holders $m)
  [ -n "$hl" ] && say "on $m now: $(echo "$hl" | tr '\t\n' '  ')"
done
free=$(df -k $SHM 2>/dev/null | awk 'NR > 1 && $4 ~ /^[0-9]+$/ { print $4; exit }')
need=$(( ( $(wc -c < "$IMAGE") + $(wc -c < "$KO") ) / 1024 + 1024 ))
[ -n "$free" ] && [ "$free" -lt "$need" ] && fail "not enough RAM in $SHM (${free} kB free, ${need} kB needed)"
cpus=$(cat $R/sys/devices/system/cpu/online 2>/dev/null)
say "checks passed: storage to make read-only:${MOUNTS:- none}; CPUs online $cpus"

# the splash kept through the switch: a loader with fb_handover copies the overlay (our splash on fb1) into fb0 and
# switches the overlay off, instead of painting its colour postcode bands into fb0, so fb0 (reserved on the 6.12
# side) alone shows the splash until the 6.12 init draws it again (newkernel PR #114). An older loader: as before.
if [ "$SPLHOLD" = 1 ]; then
  if grep -q 'parm=fb_handover' "$KO" 2>/dev/null; then FBH=fb_handover=1; say "loader: the splash is handed over in fb0 (no bands)"
  else say "loader has no fb_handover: its colour bands go into fb0 under the splash"; fi
fi
if [ $DRY = 1 ]; then
  echo "insmod line (dry run, not run):"
  echo "  $INSMOD $RD/$(basename "$KO") image_path=$RD/$(basename "$IMAGE") atags_addr=0 \"cmdline=\\\"$CMD\\\"\" wdt_timeout_sec=60${UBI:+ $UBI}${FBH:+ $FBH}"
  say "DRY RUN OK"
  exit 0
fi

# ---- the image and module into RAM (as in the tested launch), checked again there ----
cp "$IMAGE" $RD/ 2>/dev/null && cp "$KO" $RD/ 2>/dev/null || fail "cannot copy the kernel files to $RD"
KI=$RD/$(basename "$IMAGE"); KM=$RD/$(basename "$KO")
[ "$(sha_of $KI)" = "$(want_sha "$IMAGE")" ] && [ "$(sha_of $KM)" = "$(want_sha "$KO")" ] || fail "the RAM copies do not match"
say "kernel files in RAM: $KI $KM"
# the boot counter read 1 (this boot only, see above): back to 0 now, the last write before the teardown. If it cannot
# be written, wait for the hook as before (nothing is torn down yet)
if [ $BF_ZERO = 1 ]; then
  if [ "$FAKE" = 1 ]; then say "would write 0 > $BOOTFAIL (it read 1: this boot only)"
  elif echo 0 > "$BOOTFAIL.e16tmp" 2>/dev/null && mv -f "$BOOTFAIL.e16tmp" "$BOOTFAIL" 2>/dev/null && sync && [ "$(cat "$BOOTFAIL" 2>/dev/null)" = 0 ]; then
    say "boot counter read 1 (this boot only): put back to 0 now, no wait for the hook"
  else
    rm -f "$BOOTFAIL.e16tmp" 2>/dev/null
    say "boot counter read 1 but could not be written: waiting for the hook as before"
    i=0
    while b=$(cat "$BOOTFAIL" 2>/dev/null); [ -n "$b" ] && [ "$b" != 0 ]; do
      [ $i -ge "$WAIT" ] && fail "the boot counter did not go back to 0"
      sleep 1; i=$((i+1))
    done
  fi
fi

# ---- 3. mute the analog outputs first (contract 0.2 6.2), then stop the app, sync ----
say "teardown begins (the network stays up until the storage is read-only)"
STAGE=down       # from here an abort undoes (unmutes first)
if [ -x $S/bin/ember16boot ] || [ "$FAKE" = 1 ]; then
  # its own lines (why it failed, or how many frames went out) into this log: runner.log is in RAM and gone after kexec
  mo=$(act $S/bin/ember16boot mute on 2>&1); mrc=$?
  mo=$(echo "$mo" | grep -e 'mute' -e 'panel' | tail -2 | tr '\n' ' ')
  if [ $mrc = 0 ]; then MUTED=1; say "muted: ${mo:-ok}"
  else say "mute failed (going on: a pop is possible): ${mo:-no output}"; fi
else say "no $S/bin/ember16boot: not muted"; fi
c=$(cat $S/child.pid 2>/dev/null)
[ -n "$c" ] && [ "$c" != $$ ] && [ "$c" != "$PPID" ] && { say "app $c: SIGKILL"; act kill -9 "$c"; }
for d in $R/proc/[0-9]*; do   # the official software: SIGKILL only (never plain kill)
  [ "$(cat $d/comm 2>/dev/null)" = EP085_Main_R ] && { say "stock ${d##*/}: SIGKILL"; act kill -9 ${d##*/}; }
done
if [ -n "$DEV" ] && [ -z "$SPL" ]; then   # test device without a splash: our picture away, the loader's bands show
  [ -x $S/bin/ember16boot ] && act $S/bin/ember16boot screen-off
else say "the app's splash stays on screen through the switch"; fi
sync
# the splash is already on screen (the menu drew it after the choice); bootmenu.last was written and closed by the
# menu; the session log is only ever opened per line (say)
say "last line in the session log: storage goes read-only now; the rest is in $LOGF"
SAY_RAM=1
cd /

# ---- 4. nothing may keep the storage busy; then read-only (or unmounted). Network still up: abort is safe ----
# The boot image can stay mounted on /mnt/iso (a loop device over <folder>/autoexec.bin, opened read-write), which makes
# the read-only switch fail ("cannot make /mnt/emmc read-only", seen 2026-12-18). Everything in it was copied to RAM at
# boot, so unmount it and free the loop device; nothing to undo on abort.
if grep -q " /mnt/iso " $R/proc/mounts 2>/dev/null; then
  isodev=$(grep " /mnt/iso " $R/proc/mounts | head -1 | cut -d' ' -f1)
  act umount /mnt/iso 2>/dev/null || act umount -l /mnt/iso 2>/dev/null
  case "$isodev" in /dev/loop*) act losetup -d "$isodev" 2>/dev/null;; esac
  say "/mnt/iso (the boot image on $isodev) unmounted"
fi
for m in $MOUNTS; do
  holders $m | while IFS='	' read -r p n; do
    if [ "$n" = sh ] && tr '\0' ' ' < $R/proc/$p/cmdline 2>/dev/null | grep -q sp16_netwatch.sh; then
      echo "TEL=$(tr '\0' '\n' < $R/proc/$p/environ 2>/dev/null | sed -n 's/^TEL=//p') $(tr '\0' ' ' < $R/proc/$p/cmdline)" > $RD/netwatch.cmd
    fi
    say "$m busy: $p ($n): SIGKILL"; act kill -9 "$p"
  done
done
[ -f $RD/netwatch.cmd ] && KILLED_NETWATCH=$(cat $RD/netwatch.cmd) && rm -f $RD/netwatch.cmd
[ -n "$MOUNTS" ] && sleep 1
sync
for m in $MOUNTS; do
  line=$(grep " $m " $R/proc/mounts | head -1)
  if act mount -o remount,ro $m 2>/dev/null; then :
  elif act umount $m 2>/dev/null; then
    UNMOUNTED="$UNMOUNTED
$m $(echo "$line" | cut -d' ' -f1) $(echo "$line" | cut -d' ' -f3) $(echo "$line" | cut -d' ' -f4)"
    say "$m unmounted"; continue
  else fail "cannot make $m read-only"; fi
  grep " $m " $R/proc/mounts | grep -q ' rw,' && fail "$m is still read-write"
  say "$m read-only"
done

# ---- 5. one CPU ----
for c in 1 2 3; do
  [ -f $R/sys/devices/system/cpu/cpu$c/online ] || continue
  [ "$(cat $R/sys/devices/system/cpu/cpu$c/online)" = 1 ] || continue
  put 0 $R/sys/devices/system/cpu/cpu$c/online && CPUS_OFF="$CPUS_OFF $c"
done
[ "$(cat $R/sys/devices/system/cpu/online)" = 0 ] || fail "CPUs still online: $(cat $R/sys/devices/system/cpu/online)"
say "only cpu0 online; network down and insmod now"
sync

# ---- 6. network down, jump ----
ETH_DOWN=1
act $IFCONFIG eth0 down 2>/dev/null
act $INSMOD $KM image_path=$KI atags_addr=0 "cmdline=\"$CMD\"" wdt_timeout_sec=60 $UBI $FBH
fail "insmod returned $? (the jump did not happen)"
