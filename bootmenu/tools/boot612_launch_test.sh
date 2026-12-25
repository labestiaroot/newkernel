#!/bin/sh
# [boot612] Tests for boot/launch612.sh against a fake /proc + /sys (no unit, nothing real is touched).
# Run by tools/boot612_test.sh under BusyBox ash and dash.   usage: boot612_launch_test.sh <launch612.sh> <scratch>
MA=02:00:   # a made-up address (locally administered)
L=$1; W=$2
[ -f "$L" ] && [ -n "$W" ] || { echo "usage: $0 launch612.sh scratch" >&2; exit 2; }
rm -rf "$W"; mkdir -p "$W"
PASS=0; FAILS=0
ok() { PASS=$((PASS+1)); }
bad() { FAILS=$((FAILS+1)); echo "FAIL: $*"; }
check() { if eval "$2"; then ok; else bad "$1"; fi; }
sha() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1; else openssl dgst -sha256 "$1" | sed 's/^.*= *//'; fi; }

# ---- a fake unit (documentation addresses only: 192.0.2.0/24, a locally administered MAC) ----
R=$W/root; F=/mnt/emmc/sp16boot; FS=$W/fs$F     # the session folder as the unit sees it, and where it is here
mkunit() {
  rm -rf "$R" "$W/fs" "$W/shm"; mkdir -p "$R/proc/sys/kernel" "$R/sys/class/net/eth0" "$W/shm" "$W/bin"
  echo 3.0.101-2790-gtest > "$R/proc/sys/kernel/osrelease"
  echo ${MA}5E:10:AA:01 > "$R/sys/class/net/eth0/address"
  for c in 0 1 2 3; do mkdir -p "$R/sys/devices/system/cpu/cpu$c"; echo 1 > "$R/sys/devices/system/cpu/cpu$c/online"; done
  echo 0-3 > "$R/sys/devices/system/cpu/online"
  mkdir -p "$R/sys/class/ubi/ubi7" "$R/sys/class/ubi/ubi7_0" "$R/sys/class/ubi/ubi11" "$R/sys/class/ubi/ubi11_0"; echo 1 > "$R/sys/class/ubi/version"
  cat > "$R/proc/mounts" <<EOF
rootfs / rootfs rw 0 0
ubi7:data /root/data ubifs rw,relatime 0 0
/dev/mmcblk0p1 /mnt/emmc vfat rw,noatime,fmask=0000,dmask=0000 0 0
/dev/sda1 /media/usb1/sda1 vfat rw,noatime,fmask=0000,dmask=0000 0 0
EOF
  # processes: 4001 the network watcher (cwd on the eMMC), 4002 udhcpc (a file open there), 4003 harmless,
  # 4004 a library mapped from the stick
  for p in 4001 4002 4003 4004; do mkdir -p "$R/proc/$p/fd"; ln -s / "$R/proc/$p/cwd"; ln -s / "$R/proc/$p/root"; done
  rm "$R/proc/4001/cwd"; ln -s /mnt/emmc/sp16boot "$R/proc/4001/cwd"; echo sh > "$R/proc/4001/comm"
  printf 'sh\000/tmp/sp16_netwatch.sh\000/mnt/emmc/sp16boot\000' > "$R/proc/4001/cmdline"
  printf 'PATH=/bin\000TEL=1\000' > "$R/proc/4001/environ"
  echo udhcpc > "$R/proc/4002/comm"; ln -s /mnt/emmc/sp16boot/sp16_telnet_ip.txt "$R/proc/4002/fd/3"
  echo Xfbdev > "$R/proc/4003/comm"; ln -s /dev/fb0 "$R/proc/4003/fd/3"
  echo player > "$R/proc/4004/comm"; echo "b6f00000-b6f10000 r-xp 00000000 08:01 12 /media/usb1/sda1/lib/libx.so" > "$R/proc/4004/maps"
  # the session folder: shared kernel files + one 6.12 app
  mkdir -p "$FS/kernel" "$FS/apps/live612"
  head -c 70000 /dev/zero | tr '\0' 'k' > "$FS/kernel/zImage-sp16-dtb"
  head -c 9000 /dev/zero | tr '\0' 'm' > "$FS/kernel/kexec_ram.ko"
  echo "$(sha "$FS/kernel/zImage-sp16-dtb")  zImage-sp16-dtb" > "$FS/kernel/zImage-sp16-dtb.sha256"
  sha "$FS/kernel/kexec_ram.ko" > "$FS/kernel/kexec_ram.ko.sha256"
  echo '#!/bin/sh' > "$FS/apps/live612/launch-kernel.sh"
  # fake ifconfig (BusyBox style by default) and insmod
  IFOUT="          inet addr:192.0.2.30  Bcast:192.0.2.255  Mask:255.255.255.0"
  printf '#!/bin/sh\ncat "%s/ifout"\n' "$W" > "$W/bin/ifconfig"; echo "$IFOUT" > "$W/ifout"
  printf '#!/bin/sh\necho "insmod $*" >> "%s/insmod.args"\nexit 1\n' "$W" > "$W/bin/insmod"
  chmod 755 "$W/bin/ifconfig" "$W/bin/insmod"
  rm -f "$W/bootfail" "$W/session.log"
}
run() {   # run [env...] -- args ; output in $W/out, rc in RC
  E16K_FS=$W/fs E16K_ROOT=$R E16K_SHM=$W/shm E16K_IFCONFIG=$W/bin/ifconfig E16K_INSMOD=$W/bin/insmod E16K_BOOTFAIL=$W/bootfail \
    E16K_WAIT=2 "$@" > "$W/out" 2>&1
  RC=$?
}
LA="sh $L --folder $FS --app live612"
# the launcher sees the session folder at its test path; sp16_folder= then carries that path
mkunit

# 1. dry run: every check passes, the insmod line is printed, nothing is changed
run $LA --dry-run --log "$W/session.log"
check "dry run rc 0" '[ $RC = 0 ]'
check "insmod line printed" 'grep -q "insmod .*kexec_ram.ko image_path=.*/zImage-sp16-dtb atags_addr=0 \"cmdline=\\\\\"nohz_full=3 rcu_nocbs=3 panic=10 sp16_ip=192.0.2.30/24 fec.macaddr=0x02,0x00,0x5e,0x10,0xaa,0x01 sp16_app=live612 sp16_source=emmc sp16_folder=sp16boot sp16_contract=0.2\\\\\"\" wdt_timeout_sec=60" $W/out'
check "holders listed (watcher, udhcpc; not Xfbdev)" 'grep -q "on /mnt/emmc now: 4001 sh 4002 udhcpc" $W/out && ! grep -q Xfbdev $W/out'
check "mapped library on the stick found" 'grep -q "on /media/usb1/sda1 now: 4004 player" $W/out'
check "nothing run" '[ ! -f $W/insmod.args ] && [ "$(cat $R/sys/devices/system/cpu/online)" = 0-3 ]'
check "no MAC or address in the logs" '! grep -q -i -e "02:00:5e" -e "0x02,0x00" -e "192.0.2.30" $W/session.log $W/shm/ember16-k612/launch.log'
check "session log written" 'grep -q "DRY RUN OK" $W/session.log'

# 2. the command line builder
echo "        inet 198.51.100.7  netmask 255.255.0.0  broadcast 198.51.100.255" > $W/ifout
run $LA --dry-run; check "net-tools ifconfig: /16" 'grep -q "sp16_ip=198.51.100.7/16 " $W/out'
echo "          inet addr:192.0.2.30  Bcast:192.0.2.255  Mask:255.0.255.0" > $W/ifout
run $LA --dry-run; check "odd mask: no sp16_ip" '[ $RC = 0 ] && ! grep -q sp16_ip= $W/out'
echo "eth0      Link encap:Ethernet  HWaddr ${MA}5E:10:AA:01" > $W/ifout
run $LA --dry-run; check "no address: no sp16_ip" '[ $RC = 0 ] && ! grep -q sp16_ip= $W/out && grep -q "link-local" $W/out'
echo "          inet addr:203.0.113.9  Bcast:203.0.113.15  Mask:255.255.255.240" > $W/ifout
run $LA --dry-run; check "/28" 'grep -q "sp16_ip=203.0.113.9/28 " $W/out'
echo "$IFOUT" > $W/ifout
run $LA --dry-run --cmdline "maxcpus=1 loglevel=7"; check "cmdline= words appended" 'grep -q "sp16_contract=0.2 maxcpus=1 loglevel=7" $W/out'
run $LA --dry-run --cmdline 'a="b"'; check "quote in cmdline= refused" '[ $RC = 1 ] && grep -q "not allowed" $W/out'
long=$(head -c 900 /dev/zero | tr '\0' 'x')
run $LA --dry-run --cmdline "x=$long"; check "too long refused" '[ $RC = 1 ] && grep -q "too long" $W/out'
echo "garbage" > $R/sys/class/net/eth0/address
run $LA --dry-run; check "bad MAC refused" '[ $RC = 1 ] && grep -q "no MAC" $W/out'
echo ${MA}5e:10:aa:01 > $R/sys/class/net/eth0/address

# 2b. devaccess (test devices): nothing without the flag file; all three with devaccess; one by one with .conf
run $LA --dry-run; check "no devaccess: no sp16_dev" '! grep -q sp16_dev $W/out'
touch $FS/devaccess
run $LA --dry-run; check "devaccess: ssh + http only (telnet needs telnet=1)" 'grep -q "sp16_contract=0.2 sp16_dev=ssh,http" $W/out && ! grep -q "sp16_dev=.*telnet" $W/out && grep -q "authorized_keys is missing" $W/out'
printf 'ssh=1\r\ntelnet=0\r\nhttp=1\r\nhttp_port=8080\r\n' > $FS/devaccess.conf; mkdir -p $FS/ssh; echo "ssh-ed25519 AAAAtest" > $FS/ssh/authorized_keys
run $LA --dry-run; check "devaccess.conf: ssh+http, port, keys never on the line" 'grep -q "sp16_dev=ssh,http sp16_dev_http_port=8080" $W/out && ! grep -q AAAAtest $W/out && ! grep -q "is missing" $W/out'
printf 'telnet=1\nhttp_port=80;x\n' > $FS/devaccess.conf
run $LA --dry-run; check "devaccess.conf: bad port ignored" 'grep -q "sp16_dev=telnet" $W/out && ! grep -q http_port $W/out'
rm -rf $FS/devaccess $FS/devaccess.conf $FS/ssh

# 3. the other checks
echo 4.19.0 > $R/proc/sys/kernel/osrelease
run $LA --dry-run; check "wrong kernel refused" '[ $RC = 1 ] && grep -q "not the stock 3.0.101" $W/out'
echo 3.0.101-2790-gtest > $R/proc/sys/kernel/osrelease
cp $FS/kernel/kexec_ram.ko.sha256 $W/ko.sha; echo 0000000000000000000000000000000000000000000000000000000000000000 > $FS/kernel/kexec_ram.ko.sha256
run $LA --dry-run; check "wrong SHA refused" '[ $RC = 1 ] && grep -q "does not match" $W/out'
rm $FS/kernel/kexec_ram.ko.sha256
run $LA --dry-run; check "missing .sha256 refused" '[ $RC = 1 ] && grep -q "missing or bad" $W/out'
cp $W/ko.sha $FS/kernel/kexec_ram.ko.sha256
run sh $L --folder $FS --app 'bad name' --dry-run; check "bad folder name refused" '[ $RC = 1 ]'
LC_ALL=C run sh $L --folder $FS --app 'Live612' --dry-run; check "upper-case id refused (contract 0.2)" '[ $RC = 1 ] && grep -q "only a-z" $W/out'
run sh $L --folder $FS --app 'a23456789012345678901234567890123' --dry-run; check "33-character id refused" '[ $RC = 1 ]'
run sh $L --folder $W/elsewhere --app live612 --dry-run; check "session folder off eMMC/stick refused" '[ $RC = 1 ]'
mkdir -p $W/fs/media/usb1/sda1/apps/live612; cp -R $FS/kernel $W/fs/media/usb1/sda1/
run sh $L --folder $W/fs/media/usb1/sda1 --app live612 --dry-run; check "stick root: sp16_source=usb, empty sp16_folder" 'grep -q "sp16_source=usb sp16_folder= sp16_contract=0.2" $W/out'
run $LA --dry-run --splash $FS/apps/live612/splash.bmp; check "sp16_splash relative to the session folder" 'grep -q "sp16_contract=0.2 sp16_splash=apps/live612/splash.bmp" $W/out'
check "a splash: the 6.12 kernel keeps the display until its init draws, quiet console" 'grep -q "sp16_splash=apps/live612/splash.bmp imx_ipu_v3.boot_display_hold_ms=4000 pwm_bl.keep_running=1 loglevel=5" $W/out'
run $LA --dry-run --splash $FS/apps/live612/splash.bmp --cmdline "loglevel=7"; check "cmdline= words after the hold words (they win)" 'grep -q "boot_display_hold_ms=4000 pwm_bl.keep_running=1 loglevel=5 loglevel=7" $W/out'
run $LA --dry-run; check "no splash: no hold word" '! grep -q "boot_display_hold_ms" $W/out'
check "old loader (no fb_handover): not passed" '! grep -q "fb_handover" $W/out'
cp $FS/kernel/kexec_ram.ko $W/ko.bak; cp $FS/kernel/kexec_ram.ko.sha256 $W/ko.sha2
printf 'parm=fb_handover:copy fb1\n' >> $FS/kernel/kexec_ram.ko; sha "$FS/kernel/kexec_ram.ko" > "$FS/kernel/kexec_ram.ko.sha256"
run $LA --dry-run --splash $FS/apps/live612/splash.bmp; check "a loader with fb_handover and a splash: fb_handover=1" 'grep -q "wdt_timeout_sec=60 fb_handover=1" $W/out'
run $LA --dry-run; check "a loader with fb_handover, no splash: not passed" '! grep -q "fb_handover=1" $W/out'
cp $W/ko.bak $FS/kernel/kexec_ram.ko; cp $W/ko.sha2 $FS/kernel/kexec_ram.ko.sha256
# a loader that holds the internal flash refuses the jump without the number of attached UBI devices
check "old loader (no ubi_devices): not passed" '! grep -q "ubi_devices" $W/out'
printf 'parm=ubi_devices:Number of attached UBI devices\n' >> $FS/kernel/kexec_ram.ko; sha "$FS/kernel/kexec_ram.ko" > "$FS/kernel/kexec_ram.ko.sha256"
run $LA --dry-run; check "a loader with ubi_devices: the devices are counted, not their volumes" '[ $RC = 0 ] && grep -q "wdt_timeout_sec=60 ubi_devices=2$" $W/out'
rm -f $W/insmod.args $W/shm/ember16-k612/launch.log; cp $R/proc/mounts $W/m2; sed 's/ vfat rw,/ vfat ro,/' $W/m2 > $R/proc/mounts; echo 0 > $R/sys/devices/system/cpu/online
run env E16K_FAKE=1 $LA; check "a loader with ubi_devices: the jump gets the number too" 'grep -q "would run: .*insmod .* wdt_timeout_sec=60 ubi_devices=2$" $W/shm/ember16-k612/launch.log'
cp $W/m2 $R/proc/mounts; echo 0-3 > $R/sys/devices/system/cpu/online
printf 'parm=fb_handover:copy fb1\n' >> $FS/kernel/kexec_ram.ko; sha "$FS/kernel/kexec_ram.ko" > "$FS/kernel/kexec_ram.ko.sha256"
run $LA --dry-run --splash $FS/apps/live612/splash.bmp; check "a loader with both: both are passed" 'grep -q "wdt_timeout_sec=60 ubi_devices=2 fb_handover=1$" $W/out'
mv $R/sys/class/ubi $R/sys/class/ubi.away
rm -f $W/shm/ember16-k612/launch.log; run env E16K_FAKE=1 $LA; check "no UBI device found: refused before anything is done" '[ $RC = 1 ] && grep -q "ABORT: no UBI device" $W/shm/ember16-k612/launch.log && ! grep -q "would " $W/shm/ember16-k612/launch.log'
mv $R/sys/class/ubi.away $R/sys/class/ubi
cp $W/ko.bak $FS/kernel/kexec_ram.ko; cp $W/ko.sha2 $FS/kernel/kexec_ram.ko.sha256
run $LA --dry-run --splash /elsewhere/x.bmp; check "a splash outside the session folder is not passed" '! grep -q "sp16_splash=" $W/out'
run $LA --dry-run --image ../../kernel/zImage-sp16-dtb; check "image=.. refused" '[ $RC = 1 ] && grep -q "not allowed" $W/out'
mkdir -p $FS/apps/live612/k; cp $FS/kernel/zImage-sp16-dtb $FS/apps/live612/k/zImage-mine
sha $FS/apps/live612/k/zImage-mine > $FS/apps/live612/k/zImage-mine.sha256
run $LA --dry-run --image k/zImage-mine; check "image= in the app folder used" '[ $RC = 0 ] && grep -q "image_path=.*/zImage-mine" $W/out'
cp $FS/kernel/kexec_ram.ko $FS/apps/live612/; echo 00 > $FS/apps/live612/kexec_ram.ko.sha256
run $LA --dry-run; check "the loader is always the shared one" '[ $RC = 0 ] && grep -q "image $FS/kernel/zImage-sp16-dtb and $FS/kernel/kexec_ram.ko" $W/out'
rm $FS/apps/live612/kexec_ram.ko $FS/apps/live612/kexec_ram.ko.sha256
echo "/dev/mmcblk0p1 /root/data vfat rw 0 0" >> $R/proc/mounts
run $LA --dry-run; check "/root/data still bound refused" '[ $RC = 1 ] && grep -q "/root/data is still bound" $W/out'
sed -i '/ \/root\/data vfat /d' $R/proc/mounts 2>/dev/null || { grep -v ' /root/data vfat ' $R/proc/mounts > $W/m; cp $W/m $R/proc/mounts; }
echo 1 > $W/bootfail
run $LA --dry-run; check "dry run: bootfail 1 (this boot only) would be put back to 0" '[ $RC = 0 ] && grep -q "bootfail reads 1 (this boot only)" $W/out && [ "$(cat $W/bootfail)" = 1 ]'
rm -f $W/shm/ember16-k612/launch.log
run env E16K_FAKE=1 $LA; check "fake run: bootfail 1 only logged (would write 0), no wait" 'grep -q "would write 0 > $W/bootfail" $W/shm/ember16-k612/launch.log && ! grep -q "waiting for the boot counter" $W/shm/ember16-k612/launch.log && [ "$(cat $W/bootfail)" = 1 ]'
n_bf=$(grep -n "would write 0 > $W/bootfail" $W/shm/ember16-k612/launch.log | cut -d: -f1); n_ram=$(grep -n "kernel files in RAM" $W/shm/ember16-k612/launch.log | cut -d: -f1); n_td=$(grep -n "teardown begins" $W/shm/ember16-k612/launch.log | cut -d: -f1)
check "fake run: the counter write comes after the checks and the RAM copy, before the teardown" '[ -n "$n_bf" ] && [ "$n_ram" -lt "$n_bf" ] && [ "$n_bf" -lt "$n_td" ]'
# a check that fails (/root/data still bound: nothing touched) leaves the counter as it was
echo "/dev/mmcblk0p1 /root/data vfat rw 0 0" >> $R/proc/mounts
run $LA; check "a failed check: bootfail 1 left as it is" '[ $RC = 1 ] && [ "$(cat $W/bootfail)" = 1 ] && [ ! -f $W/bootfail.e16tmp ]'
run env E16K_BOOTFAIL_KEEP=1 $LA; check "E16K_BOOTFAIL_KEEP=1: never written, waits as before" '[ $RC = 1 ] && [ "$(cat $W/bootfail)" = 1 ] && grep -q "boot counter did not go back" $W/shm/ember16-k612/reason'
grep -v ' /root/data vfat ' $R/proc/mounts > $W/m; cp $W/m $R/proc/mounts
# the write itself needs a real (not E16K_FAKE) run, which goes on into the teardown: only inside a throwaway
# container (tools/boot612_test.sh runs this file in Docker), where its kills and mounts find nothing and fail -> undo
if [ -f /.dockerenv ]; then
  echo 1 > $W/bootfail; rm -f $W/shm/ember16-k612/launch.log
  run $LA; check "real run (container): bootfail 1 -> 0 before the teardown" '[ "$(cat $W/bootfail)" = 0 ] && grep -q "put back to 0 now" $W/shm/ember16-k612/launch.log && [ ! -f $W/bootfail.e16tmp ]'
fi
echo 2 > $W/bootfail
run $LA --dry-run; check "dry run reports a raised boot counter (2)" '[ $RC = 0 ] && grep -q "bootfail reads 2" $W/out'
run env E16K_FAKE=1 $LA; check "bootfail 2 (an earlier boot failed): waits for the hook, gives up untouched" '[ $RC = 1 ] && grep -q "boot counter did not go back" $W/shm/ember16-k612/reason && [ "$(cat $W/bootfail)" = 2 ] && grep -q "it read 2" $W/shm/ember16-k612/launch.log'
: > $W/bootfail
run $LA --dry-run; check "an empty boot counter counts as 0 (as the hook reads it)" '[ $RC = 0 ] && ! grep -q "bootfail reads" $W/out'
echo 0 > $W/bootfail

# 4. the teardown under E16K_FAKE (each change is only logged): the storage "stays" rw -> abort and undo
rm -f $W/shm/ember16-k612/launch.log
run env E16K_FAKE=1 $LA --log $W/session.log
LG=$W/shm/ember16-k612/launch.log
check "fake: abort after teardown rc 3" '[ $RC = 3 ]'
check "fake: kernel files copied to RAM" '[ -f $W/shm/ember16-k612/zImage-sp16-dtb ] && [ -f $W/shm/ember16-k612/kexec_ram.ko ]'
check "fake: holders SIGKILLed" 'grep -q "would run: kill -9 4001" $LG && grep -q "would run: kill -9 4002" $LG && grep -q "would run: kill -9 4004" $LG && ! grep -q "kill -9 4003" $LG'
n_mute=$(grep -n "would run: .*ember16boot mute on" $LG | cut -d: -f1); n_kill=$(grep -n "would run: kill -9" $LG | head -1 | cut -d: -f1)
check "fake: mute first, before any kill" '[ -n "$n_mute" ] && [ -n "$n_kill" ] && [ "$n_mute" -lt "$n_kill" ]'
check "fake: abort unmutes" 'grep -q "would run: .*ember16boot mute off" $LG'
check "fake: no devaccess -> the splash stays (no screen-off)" 'grep -q "splash stays on screen" $LG && ! grep -q screen-off $LG'
check "fake: the mute's own output reaches the log" 'grep -q -e "^.*muted: " -e "mute failed (going on: a pop is possible): " $LG'
check "fake: never a plain kill" '! grep "would run: kill " $LG | grep -v -q "kill -9"'
check "fake: screen-off and remount ro tried" 'grep -q "would run: mount -o remount,ro /mnt/emmc" $LG'
check "fake: abort because still rw" 'grep -q "/mnt/emmc is still read-write" $W/shm/ember16-k612/reason'
check "fake: undo remounts rw + restarts the watcher" 'grep -q "would run: mount -o remount,rw /mnt/emmc" $LG && grep -q "would restart: TEL=1 sh /tmp/sp16_netwatch.sh /mnt/emmc/sp16boot" $LG'
check "fake: no CPU or network change before the storage is ro" '! grep -q -e "cpu1/online" -e "eth0 down" $LG'
check "fake: session log stops before the storage goes ro" 'grep -q "storage goes read-only now" $W/session.log && ! grep -q "busy: 4001" $W/session.log'

# 4b. a test device (devaccess): no splash = screen-off (the loader's bands); a splash = it stays through the switch
touch $FS/devaccess; mkdir -p $FS/apps/live612; : > $FS/apps/live612/splash.bmp
rm -f $LG; run env E16K_FAKE=1 $LA
check "fake: test device, no splash -> the screen-off branch (no splash kept)" '! grep -q "splash stays on screen" $LG'
rm -f $LG; run env E16K_FAKE=1 $LA --splash $FS/apps/live612/splash.bmp
check "fake: test device with a splash -> no screen-off, the splash stays, sp16_splash= passed" '! grep -q screen-off $LG && grep -q "splash stays on screen" $LG && grep -q "sp16_splash=apps/live612/splash.bmp" $LG'
rm -f $FS/devaccess $FS/apps/live612/splash.bmp

# 5. storage "goes" ro, CPUs "stay" online -> abort, CPUs put back
sed 's/ vfat rw,/ vfat ro,/' $R/proc/mounts > $W/m; cp $W/m $R/proc/mounts
rm -f $LG; run env E16K_FAKE=1 $LA
check "fake: CPUs still online -> rc 3" '[ $RC = 3 ] && grep -q "CPUs still online" $W/shm/ember16-k612/reason'
check "fake: cpu1-3 offlined then back" 'grep -q "would write 0 > .*cpu3/online" $LG && grep -q "would write 1 > .*cpu1/online" $LG'

# 6. everything "works": the jump (insmod) is reached in order, after eth0 down; the fake insmod "returns" -> undo
echo 0 > $R/sys/devices/system/cpu/online
rm -f $LG; run env E16K_FAKE=1 $LA
check "fake: reaches insmod, then rc 3" '[ $RC = 3 ] && grep -q "insmod returned" $W/shm/ember16-k612/reason'
n_down=$(grep -n "would run: .*ifconfig eth0 down" $LG | cut -d: -f1); n_ins=$(grep -n "would run: .*insmod " $LG | cut -d: -f1)
n_ro=$(grep -n "/mnt/emmc read-only" $LG | cut -d: -f1); n_cpu=$(grep -n "only cpu0 online" $LG | cut -d: -f1)
check "fake: order ro < cpus < eth0 down < insmod" '[ -n "$n_ins" ] && [ "$n_ro" -lt "$n_cpu" ] && [ "$n_cpu" -lt "$n_down" ] && [ "$n_down" -lt "$n_ins" ]'
check "fake: insmod from RAM with wdt 60" 'grep -q "would run: .*insmod $W/shm/ember16-k612/kexec_ram.ko image_path=$W/shm/ember16-k612/zImage-sp16-dtb atags_addr=0 cmdline=\"nohz_full=3 .*sp16_contract=0.2\" wdt_timeout_sec=60" $LG'
check "fake: undo brings eth0 up" 'grep -q "would run: .*ifconfig eth0 up" $LG'

# 7. usage
run sh $L --dry-run; check "usage rc 2" '[ $RC = 2 ]'

echo "boot612_launch_test ($(readlink /proc/$$/exe 2>/dev/null || echo sh)): $PASS passed, $FAILS failed"
[ $FAILS = 0 ]
