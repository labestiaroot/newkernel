#!/bin/sh
# Hardware check for a unit running Linux 6.12, started as an app. It saves a
# new numbered report folder in the app's data folder on the stick.
# Arguments: the tests to run, from args= in app.ini. None or --all runs them all.
set -u

APP=${BOOTMENU_APP_DIR:?start this as an app}
SYS=${HW_CHECK_SYS:-/sys}
PROC=${HW_CHECK_PROC:-/proc}

n=1
while [ -e "$HOME/report-$n" ]; do n=$((n + 1)); done
OUT=$HOME/report-$n
mkdir -p "$OUT" || exit 1

chosen=" ${*:---all} "
wanted() {
    case "$chosen" in *" $1 "* | *" --all "*) return 0 ;; esac
    return 1
}

# Hide MAC and IP addresses, also in the command line's 0x form.
mask() {
    sed -E 's/([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}/<mac>/g
            s/(0x[0-9A-Fa-f]{2},){5}0x[0-9A-Fa-f]{2}/<mac>/g
            s/([0-9]{1,3}\.){3}[0-9]{1,3}/<ip>/g
            s/(^|[^0-9A-Za-z:])([0-9A-Fa-f]{1,4}:){7}[0-9A-Fa-f]{1,4}/\1<ip>/g
            s/(^|[^0-9A-Za-z:])([0-9A-Fa-f]{1,4}:){1,7}:[0-9A-Fa-f:]*/\1<ip>/g
            s/(SerialNumber: ).*/\1<serial>/
            s/^(Serial[[:space:]]*:).*/\1 <serial>/'
}

section() {
    echo "==== $1"
    shift
    "$@" 2>&1 | mask
}

show_files() {
    for f; do
        [ -f "$f" ] && [ -r "$f" ] || continue
        printf '%s: ' "$f"
        head -c 4096 "$f" | tr '\0\n' '  '
        echo
    done
}

counters() {
    show_files "$SYS"/class/net/eth0/statistics/[rt]x_packets \
        "$SYS"/class/net/eth0/statistics/[rt]x_errors
}

network() {
    show_files "$SYS"/class/net/eth0/operstate "$SYS"/class/net/eth0/carrier \
        "$SYS"/class/net/eth0/speed
    counters
    route=$(ip route 2>/dev/null | awk '$1 == "default" { print $3; exit }')
    if [ -n "$route" ]; then
        ping -c 10 -W 2 "$route"
    else
        echo "no router: the LAN cable was out or no address came"
    fi
    counters
}

stick_speed() {
    dd if=/dev/zero of="$OUT/speed.tmp" bs=1M count=32 conv=fsync
    rm -f "$OUT/speed.tmp"
}

# A MIDI device on USB-B. It is removed again after the wait. This runs last,
# because nothing may be connected there while the stock system hands over.
usb_b() {
    udc=$(ls "$SYS/class/udc" 2>/dev/null | head -n 1)
    [ -n "$udc" ] || { echo "no USB device controller"; return; }
    show_files "$SYS/class/udc/$udc/state"
    cfg=$SYS/kernel/config
    [ -d "$cfg/usb_gadget" ] || mount -t configfs none "$cfg" || return
    g=$cfg/usb_gadget/hw-check
    mkdir -p "$g/strings/0x409" "$g/configs/c.1" "$g/functions/midi.usb0"
    echo 0x1d6b > "$g/idVendor"
    echo 0x0104 > "$g/idProduct"
    echo "Hardware check" > "$g/strings/0x409/product"
    ln -s "$g/functions/midi.usb0" "$g/configs/c.1/"
    if echo "$udc" > "$g/UDC"; then
        s=0
        while [ "$s" -lt 30 ] && [ "$(cat "$SYS/class/udc/$udc/state")" != configured ]; do
            sleep 1
            s=$((s + 1))
        done
        echo "after $s s (configured = a computer took it):"
        show_files "$SYS/class/udc/$udc/state" "$SYS/class/udc/$udc/current_speed"
        echo "" > "$g/UDC"
    fi
    rm -f "$g/configs/c.1/midi.usb0"
    rmdir "$g/configs/c.1" "$g/functions/midi.usb0" "$g/strings/0x409" "$g"
}

{
    section "system" show_files "$PROC/version" "$PROC/cmdline" "$PROC/uptime" \
        "$SYS/firmware/devicetree/base/compatible" "$SYS/devices/system/cpu/online" \
        "$SYS"/class/thermal/thermal_zone*/temp "$SYS"/class/watchdog/watchdog0/state \
        "$SYS"/class/backlight/*/actual_brightness
    for f in meminfo interrupts partitions mounts asound/cards asound/pcm; do
        section "$f" cat "$PROC/$f"
    done
    section "sound details" show_files "$PROC"/asound/card*/pcm*/sub0/info
    section "usb devices" show_files "$SYS"/bus/usb/devices/*/product \
        "$SYS"/bus/usb/devices/*/idVendor "$SYS"/bus/usb/devices/*/speed
    section "nodes" ls /dev/snd /dev/spidev0.1 /dev/spidev2.0 /dev/fb0
    section "waiting drivers" cat "$SYS/kernel/debug/devices_deferred"
} > "$OUT/system.txt" 2>&1
sync
dmesg | mask > "$OUT/dmesg-start.txt"
sync
wanted stick && section "stick write" stick_speed > "$OUT/usb.txt" 2>&1
sync

# The DIN port is the raw MIDI card made by the serial driver.
midi=none
for card in "$PROC"/asound/card[0-9]*; do
    if ls "$card"/midi0 >/dev/null 2>&1; then
        midi=/dev/snd/midiC${card##*card}D0
        break
    fi
done
"$APP/hw-check" "$BOOTMENU_UNIT" "$OUT/report.txt" "$midi" "$@" 2> "$OUT/error.tmp"
rc=$?
cat "$OUT/error.tmp" >> "$OUT/report.txt"
rm -f "$OUT/error.tmp"
echo "hw-check ended with $rc" >> "$OUT/report.txt"
sync
# Init starts apps before the network is up, so this waits until the end.
wanted network && section "network" network > "$OUT/network.txt"
wanted usb-b && section "usb-b" usb_b >> "$OUT/usb.txt" 2>&1
dmesg | mask > "$OUT/dmesg-end.txt"
section "interrupts" cat "$PROC/interrupts" > "$OUT/interrupts-end.txt"
sync
exit "$rc"
