#!/bin/sh
# tools/qemu-init612.sh -- boot an image in QEMU (sabrelite) the way the boot
# menu starts a 6.12 app (boot contract 0.2), with a FAT "USB stick" that holds
# sp16boot/apps/demo, then check the stick afterwards.
#
#   sh tools/qemu-init612.sh [--fallback] [--menu] IMAGE
#
# Needs qemu-system-arm, python3 and mtools + dosfstools (mformat/mcopy/mtype,
# mkfs.vfat). The FEC PHY does not link in QEMU, so the network part only
# reaches its sp16_ip=/link-local fallback here; the eMMC (usdhc3) cannot hold
# a card in QEMU sabrelite, so the stick path (sp16_source=usb) is used.
#
# Proves: watchdog keeper started, app.ini parsed, the app started with the
# contract environment, k612.boots reset after 10 s, the app's /run/sp16-next
# turned into bootmenu.next, the volume made read-only and the restart order:
# keeper deadline, keeper 1 s time-out (SIGUSR1) and only then sysrq b, with
# no device shutdown ("reboot: Restarting system") before it. QEMU's watchdog
# model does not reset, so the run ends in "Reboot failed -- System halted"
# after sysrq b (all CPUs stopped: reboot -f, the last resort, never runs).
# --menu (boot contract 0.3): the demo quits deliberately ("menu"), the stick's
# k612.menu names a menu app that beats and picks "two", a 6.12 app on the same
# kernel; "two" starts in place (keeper deadline disarmed twice, no restart in
# between) and asks for second_app, which then ends in the normal restart.
# --fallback: reboot -f is replaced by "true" (an init environment word on the
# command line); with sysrq b ahead of it the result is the same here.
# QEMU_EXTRA: more command-line words (e.g. drm_kms_helper.fbdev_emulation=0:
# QEMU has no display, so DRM commits time out and stall reboot -f's shutdown).
# QEMU_TIMEOUT: seconds before qemu is stopped (default 150).
set -eu
FALLBACK=0
MENU=0
while :; do
    case "${1:-}" in
        --fallback) FALLBACK=1; shift ;;
        --menu) MENU=1; shift ;;
        *) break ;;
    esac
done
IMAGE=${1:?usage: qemu-init612.sh [--fallback] [--menu] IMAGE}
T=$(mktemp -d)
trap 'rm -r "$T"' EXIT INT TERM

python3 - "$IMAGE" "$T" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
magic, start, end = struct.unpack_from("<III", d, 0x24)
z = end - start
assert magic == 0x016F2818 and struct.unpack_from(">I", d, z)[0] == 0xD00DFEED
open(sys.argv[2] + "/zImage", "wb").write(d[:z])
open(sys.argv[2] + "/sp16.dtb", "wb").write(d[z:])
# 64 MiB stick, one FAT32 partition from sector 2048
f = open(sys.argv[2] + "/stick.img", "wb")
f.truncate(64 * 1024 * 1024)
f.seek(446)
f.write(bytes([0, 0, 0, 0, 0x0C, 0, 0, 0]) + struct.pack("<II", 2048, 64 * 2048 - 2048))
f.seek(510)
f.write(b"\x55\xaa")
f.close()
PY
mkfs.vfat -F 32 --offset 2048 "$T/stick.img" $(( (64 * 2048 - 2048) / 2 )) > /dev/null
M="-i $T/stick.img@@1M"

mkdir -p "$T/s/sp16boot/apps/demo" "$T/s/sp16boot/ssh"
printf 'name=QEMU demo\r\nexe=run.sh\r\nkernel=6.12\r\nargs=alpha beta\r\nenv=DEMO_WHERE=${APP_DIR}\r\n' > "$T/s/sp16boot/apps/demo/app.ini"
cat > "$T/s/sp16boot/apps/demo/run.sh" <<'EOF'
#!/bin/sh
echo "QEMU_DEMO_APP_RUNNING args=$*" > /dev/console
{ echo "args=$*"; env | grep -E '^(BOOTMENU_|HOME=|DEMO_WHERE=)' | sort; } > "$HOME/env.txt"
# the network and the sp16_dev= services come up in the background (no link here: 6 s carrier wait, then DHCP gives up)
if grep -q 'sp16_dev=' /proc/cmdline; then sleep 25; else sleep 12; fi
if grep -q 'sp16_dev=[a-z,]*http' /proc/cmdline; then
    { echo "QEMU_DEMO_HTTP_BEGIN"; wget -q -O - http://127.0.0.1:8080/cgi-bin/status; echo; echo "QEMU_DEMO_HTTP_END"; } > /dev/console 2>&1
    ps > /dev/console 2>&1
fi
echo second_app > /run/sp16-next
echo "QEMU_DEMO_APP_EXITING" > /dev/console
exit 0
EOF
echo 2 > "$T/s/sp16boot/k612.boots"
mmd $M ::/sp16boot ::/sp16boot/apps ::/sp16boot/apps/demo
if [ "$MENU" = 1 ]; then
    # demo quits to the menu; m612 = the 6.12 menu; two = a 6.12 app on the same kernel
    sed -i 's#^echo second_app > /run/sp16-next#echo menu > /run/sp16-next#' "$T/s/sp16boot/apps/demo/run.sh"
    mkdir -p "$T/s/sp16boot/apps/m612" "$T/s/sp16boot/apps/two" "$T/s/sp16boot/kernel"
    printf 'name=QEMU menu\nexe=menu.sh\nkernel=6.12\nhidden=1\n' > "$T/s/sp16boot/apps/m612/app.ini"
    cat > "$T/s/sp16boot/apps/m612/menu.sh" <<'EOF'
#!/bin/sh
echo "QEMU_MENU_RUNNING role=$BOOTMENU_ROLE quit=$BOOTMENU_QUIT_APP" > /dev/console
i=0; while [ $i -lt 3 ]; do echo $i > "$BOOTMENU_BEAT_FILE"; i=$((i + 1)); sleep 1; done
echo two > "$BOOTMENU_NEXT_FILE"
exit 0
EOF
    printf 'name=QEMU two\nexe=two.sh\nkernel=6.12\n' > "$T/s/sp16boot/apps/two/app.ini"
    cat > "$T/s/sp16boot/apps/two/two.sh" <<'EOF'
#!/bin/sh
echo "QEMU_TWO_RUNNING app=$BOOTMENU_APP_ID" > /dev/console
sleep 2
echo second_app > /run/sp16-next
exit 0
EOF
    printf 'not a kernel\n' > "$T/s/sp16boot/kernel/zImage-sp16-dtb"
    echo "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  zImage-sp16-dtb" > "$T/s/sp16boot/kernel/zImage-sp16-dtb.sha256"
    echo m612 > "$T/s/sp16boot/k612.menu"
    mmd $M ::/sp16boot/apps/m612 ::/sp16boot/apps/two ::/sp16boot/kernel
    mcopy $M "$T/s/sp16boot/apps/m612/app.ini" "$T/s/sp16boot/apps/m612/menu.sh" ::/sp16boot/apps/m612/
    mcopy $M "$T/s/sp16boot/apps/two/app.ini" "$T/s/sp16boot/apps/two/two.sh" ::/sp16boot/apps/two/
    mcopy $M "$T/s/sp16boot/kernel/zImage-sp16-dtb" "$T/s/sp16boot/kernel/zImage-sp16-dtb.sha256" ::/sp16boot/kernel/
    mcopy $M "$T/s/sp16boot/k612.menu" ::/sp16boot/
fi
mcopy $M "$T/s/sp16boot/apps/demo/app.ini" "$T/s/sp16boot/apps/demo/run.sh" ::/sp16boot/apps/demo/
mcopy $M "$T/s/sp16boot/k612.boots" ::/sp16boot/

CMD="console=ttymxc0,115200 earlycon panic=10 nohz_full=3 rcu_nocbs=3 sp16_ip=192.0.2.16/24 sp16_app=demo sp16_source=usb sp16_folder=sp16boot sp16_contract=0.2"
[ "$FALLBACK" = 1 ] && CMD="$CMD SP16_REBOOT_CMD=true"
CMD="$CMD ${QEMU_EXTRA:-}"
START=$(date +%s)
timeout "${QEMU_TIMEOUT:-150}" qemu-system-arm -M sabrelite -m 1024 -smp 4 -kernel "$T/zImage" -dtb "$T/sp16.dtb" \
    -append "$CMD" -drive if=none,id=stick,file="$T/stick.img",format=raw \
    -device usb-storage,drive=stick,bus=usb-bus.0 \
    -nographic -no-reboot -monitor none -serial stdio > "$T/console.log" 2>&1 || QRC=$?
END=$(date +%s)
echo "qemu ended after $((END - START)) s (rc ${QRC:-0})"
grep -E 'SP16_|QEMU_DEMO|\[k612' "$T/console.log" | sed 's/^/  /'

fails=0
need() { if grep -q "$1" "$T/console.log"; then echo "ok    $1"; else echo "MISS  $1"; fails=$((fails + 1)); fi; }
need 'SP16_WDOG_KEEPER: pid'
need 'SP16_K612_WDOG: keeper running'
need 'SP16_K612_MOUNT: /dev/sda1 (usb)'
need "SP16_K612_APPINI: name 'QEMU demo', exe 'run.sh', kernel '6.12', args 'alpha beta'"
need 'QEMU_DEMO_APP_RUNNING args=alpha beta'
need 'SP16_K612_BOOTS_RESET'
need 'SP16_K612_APP_EXIT: rc 0'
need 'SP16_K612_NEXT: bootmenu.next = second_app'
if [ "$MENU" = 1 ]; then
    need 'SP16_K612_TO_MENU'
    need 'SP16_K612_DISARMED: keeper'
    need 'SP16_WDOG_DISARMED: deadline dropped'
    need 'QEMU_MENU_RUNNING role=menu quit=demo'
    need "SP16_K612_MENU_PICK: 'two'"
    need 'SP16_K612_IN_PLACE: two'
    need 'QEMU_TWO_RUNNING app=two'
    if [ "$(grep -c 'SP16_K612_DISARMED: keeper' "$T/console.log")" = 2 ]; then echo "ok    disarmed twice (menu, in place)"; else echo "MISS  disarmed twice"; fails=$((fails + 1)); fi
fi
need 'read-only'
need 'SP16_K612_DEADLINE'
need 'write cache flushed (/dev/sda1)'
need 'SP16_WDOG_DEADLINE'
need 'SP16_K612_RESTART: watchdog reset'
need 'SP16_WDOG_RESTART: timeout 1 s'
need 'SP16_K612_WDOG_SET: timeout 1 s loaded'
need 'SP16_K612_SYSRQ_B'
need 'sysrq: Resetting'
# order: keeper 1 s before sysrq b, and no device shutdown before sysrq b
lno() { grep -n "$1" "$T/console.log" | head -n 1 | cut -d: -f1; }
l_rs=$(lno 'SP16_K612_RESTART: watchdog reset'); l_wd=$(lno 'SP16_WDOG_RESTART: timeout 1 s')
l_sb=$(lno 'sysrq: Resetting'); l_rb=$(lno 'reboot: Restarting system')
if [ -n "$l_rs" ] && [ -n "$l_wd" ] && [ -n "$l_sb" ] && [ "$l_rs" -lt "$l_wd" ] && [ "$l_wd" -lt "$l_sb" ] \
    && { [ -z "$l_rb" ] || [ "$l_rb" -gt "$l_sb" ]; }; then
    echo "ok    order: keeper 1 s (line $l_wd) before sysrq b (line $l_sb), no device shutdown before it"
else
    echo "MISS  order: restart $l_rs, keeper 1 s $l_wd, sysrq b $l_sb, reboot -f ${l_rb:-none}"; fails=$((fails + 1))
fi
case " $CMD " in
    *" sp16_dev="*)
        need 'SP16_K612_SSH: dropbear on port 22'
        need 'SP16_K612_TELNET: port 23'
        need 'SP16_K612_HTTP: status monitor on port 8080'
        sed -n '/QEMU_DEMO_HTTP_BEGIN/,/QEMU_DEMO_HTTP_END/p' "$T/console.log" | sed '1d;$d' | tr -d '\r' > "$T/status.json"
        if python3 - "$T/status.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
assert d["system"]["app"] == "demo" and d["system"]["phase"] == "running"
PY
        then
            echo "ok    HTTP status JSON parses: $(cut -c1-240 "$T/status.json")"
        else
            echo "MISS  HTTP status JSON"; cat "$T/status.json"; fails=$((fails + 1))
        fi
        ;;
esac
# QEMU's i.MX watchdog model does not reset once Linux has opened /dev/watchdog
# (neither the timeout nor the restart handler's WDE/SRS write; the kernel
# prints "Reboot failed"), so the reset itself is reported, not required.
if [ -n "${QRC:-}" ]; then echo "note  no reset in QEMU (watchdog model limit): the real unit must show it"; else echo "ok    the unit reset itself (qemu -no-reboot exit)"; fi
echo "--- the stick afterwards"
got() { mtype $M "::/sp16boot/$1" 2>/dev/null | tr -d '\r'; }
echo "bootmenu.next: $(got bootmenu.next)"
echo "k612.boots: $(got k612.boots)"
echo "data/demo/env.txt:"; got data/demo/env.txt | sed 's/^/  /'
[ "$(got bootmenu.next)" = second_app ] || { echo "MISS  bootmenu.next"; fails=$((fails + 1)); }
[ "$(got k612.boots)" = 0 ] || { echo "MISS  k612.boots = 0"; fails=$((fails + 1)); }
got data/demo/env.txt | grep -qx 'BOOTMENU_KERNEL=6.12' || { echo "MISS  env"; fails=$((fails + 1)); }
echo "k612-init.log (tail):"; got k612-init.log | tail -n 8 | sed 's/^/  /'
[ "$fails" -eq 0 ] && echo "qemu-init612 PASS" || { echo "qemu-init612 FAIL ($fails)"; tail -n 40 "$T/console.log"; exit 1; }
