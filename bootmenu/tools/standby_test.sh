#!/bin/sh
# Tests for boot/standby.sh: both drives read-only (or unmounted) before the front panel is asked, everything back when it stays on,
# a stick with two mounts at its place. /proc is made up, and SB_DO only changes that; nothing on the system is touched.
#   tools/standby_test.sh <scratch> [shell]      e.g. tools/standby_test.sh /tmp/st "busybox sh"
cd "$(dirname "$0")/.." || exit 2
TOP=${1:?usage: tools/standby_test.sh SCRATCH [SHELL]}; SHELL_=${2:-sh}      # a new folder; every case gets its own below it
[ ! -e "$TOP" ] || { echo "standby_test: $TOP is there already: name a new folder" >&2; exit 2; }
mkdir -p "$TOP"; TOP=$(cd "$TOP" && pwd); CASE=0
PASS=0; FAILS=0
check() { if eval "$2"; then PASS=$((PASS+1)); else FAILS=$((FAILS+1)); echo "FAIL: $1"; [ -n "$DEBUG" ] && cat "$W/log" "$W/do.log"; fi; return 0; }
E="/dev/mmcblk0p1 /mnt/emmc vfat rw,relatime 0 0"
U1="/dev/sda1 /media/usb1/sda1 vfat rw,relatime 0 0"
U2="/dev/sda2 /media/usb1/sda1 vfat rw,noatime 0 0"
fresh() {   # the lines of /proc/mounts
  CASE=$((CASE+1)); W=$TOP/$CASE; mkdir -p "$W/proc" "$W/bm"; for l; do echo "$l"; done > "$W/proc/mounts"; cp "$W/proc/mounts" "$W/before"; : > "$W/do.log"
  # as the kernel does: remount and umount act on the last mount at a place. <scratch>/no: what fails ("umount /mnt/emmc")
  cat > "$W/do" <<'D'
#!/bin/sh
echo "$*" >> "$T/do.log"; M=$T/proc/mounts
grep -qxF "$*" "$T/no" 2>/dev/null && exit 1
for m; do :; done
n=$(grep -n " $m " "$M" | tail -1 | cut -d: -f1)
case "$*" in
  "mount -o remount,ro "*) sed "${n}s/ rw,/ ro,/" "$M" > "$M.t" && mv "$M.t" "$M";;
  "mount -o remount,rw "*) sed "${n}s/ ro,/ rw,/" "$M" > "$M.t" && mv "$M.t" "$M";;
  "mount -t "*) echo "$6 $7 $3 $5 0 0" >> "$M";;
  "umount "*) sed "${n}d" "$M" > "$M.t" && mv "$M.t" "$M";;
  *" standby") cp "$M" "$T/at_off";;            # what is still mounted when the power would go
esac
D
  chmod 755 "$W/do"
}
run() { T=$W SB_ROOT=$W SB_STAGE=$W/bm SB_DO=$W/do $SHELL_ boot/standby.sh > "$W/log" 2>&1; }
said() { [ "$(cat "$W/bm/standby.msg")" = "NOT SWITCHED OFF: $1" ]; }
asked() { [ -f "$W/at_off" ]; }
closed() { asked && ! grep -E "^/dev/(mmc|sd)[^ ]* [^ ]* vfat rw" "$W/at_off"; }
back() { sort "$W/proc/mounts" > "$W/a"; sort "$W/before" > "$W/b"; cmp -s "$W/a" "$W/b"; }

fresh "$E" "$U1"; run
check "both drives read-only before the panel is asked" 'closed && [ "$(grep -c vfat "$W/at_off")" = 2 ]'
check "the panel does not answer: it says so, both writable again" 'said "THE FRONT PANEL DID NOT ANSWER" && back'
fresh "$E" "$U1"; echo "mount -o remount,ro /media/usb1/sda1" > "$W/no"; run
check "read-only refused: unmounted, and mounted again after" 'closed && ! grep -q usb1 "$W/at_off" && back'
fresh "/dev/mmcblk0p1 /mnt/emmc vfat rw,relatime,codepage=cp437,iocharset=utf8 0 0"; echo "mount -o remount,ro /mnt/emmc" > "$W/no"; run
check "... with the code page as mount takes it" 'closed && grep -q "^mount -t vfat -o rw,relatime,codepage=437,iocharset=utf8 /dev/mmcblk0p1 /mnt/emmc$" "$W/do.log"'
fresh "$E" "$U1"; printf '%s\n' "mount -o remount,ro /media/usb1/sda1" "umount /media/usb1/sda1" > "$W/no"; run
check "the stick cannot be closed: stays on, the internal drive writable again" '! asked && said "THE USB STICK IS STILL IN USE" && back'
fresh "$E" "$U1"; mkdir -p "$W/proc/77/fd" "$W/proc/78/fd"; ln -s /media/usb1/sda1/song.wav "$W/proc/77/fd/3"; ln -s /tmp/other "$W/proc/78/fd/3"; run
check "a program with a file open on the stick is ended, another one is not" 'grep -q "^kill -9 77$" "$W/do.log" && ! grep -q "kill -9 78" "$W/do.log" && closed'
fresh "$E" "$U1" "/dev/sda1 /root/data vfat rw,relatime 0 0"; run
check "the data folder still bound: stays on, nothing touched" '! asked && back && grep -q "DATA FOLDER IS STILL IN USE" "$W/bm/standby.msg"'
# two FAT partitions on a stick: both are mounted at the same place, one over the other
fresh "$E" "$U1" "$U2"; run
check "two mounts at one place: neither is writable when the power goes" 'closed && [ "$(grep -c usb1 "$W/at_off")" = 1 ]'
check "... and both are back, in their order, when it stays on" 'said "THE FRONT PANEL DID NOT ANSWER" && cmp -s "$W/before" "$W/proc/mounts"'
fresh "$E" "$U1" "$(echo "$U2" | sed s/rw,/ro,/)"; run
check "the one on top read-only already: the one below is closed too" 'closed'
fresh "$E" "$U1" "$U2"; echo "umount /media/usb1/sda1" > "$W/no"; run
check "the one on top cannot be unmounted: stays on" '! asked && said "THE USB STICK IS STILL IN USE" && back'
fresh "$E" "$U1" "/dev/loop0 /mnt/iso ext2 ro 0 0" "/dev/loop1 /mnt/iso ext2 ro 0 0"; run
check "two boot images mounted: both away, with their loop devices" 'closed && ! grep -q /mnt/iso "$W/at_off" && grep -q "^losetup -d /dev/loop0" "$W/do.log" && grep -q "^losetup -d /dev/loop1" "$W/do.log"'

echo "standby_test ($SHELL_): $PASS passed, $FAILS failed"
[ $FAILS = 0 ]
