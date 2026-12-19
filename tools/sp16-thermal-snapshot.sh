#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# One explicit sample on Linux 6.12. Pass a directory to read a captured tree.
# No sampling loop or policy changes. Run outside the audio callback.
# Exit 0 below passive, 1 at or above a trip, 2 for unavailable or invalid data.
set -eu

fail() {
    printf 'thermal snapshot unavailable (%s)\n' "$1" >&2
    exit 2
}

# Keep each sysfs read on one descriptor and reject ambiguous captures.
read_one() {
    [ -f "$1" ] || fail "missing attribute"
    {
        IFS= read -r field || fail "attribute read"
        extra=
        if IFS= read -r extra || [ -n "$extra" ]; then
            fail "multiple attribute lines"
        fi
    } < "$1" || fail "attribute open"
}

# Accept bounded decimal sysfs values only, before any shell arithmetic.
number() {
    case "$1" in
        0) return 0 ;;
        ''|-|0*|-0*|*[!0-9-]*|?*-*|????????*) fail "invalid number" ;;
    esac
}

check_index() {
    number "$1"
    [ "$1" -ge 0 ] || fail "invalid index"
}

[ "$#" -le 1 ] || fail "expected at most one root directory"
root=${1-/}
[ -n "$root" ] || fail "empty root directory"
root=${root%/}
zone=
for dir in "$root"/sys/class/thermal/thermal_zone[0-9]*; do
    [ -d "$dir" ] || continue
    check_index "${dir##*/thermal_zone}"
    read_one "$dir/type"
    name=$field
    [ "$name" = imx_thermal_zone ] || continue
    [ -z "$zone" ] || fail "multiple i.MX zones"
    zone=$dir
done
[ -n "$zone" ] || fail "no i.MX zone"
read_one "$zone/mode"
mode=$field
[ "$mode" = enabled ] || fail "zone disabled"

passive=
critical=
for file in "$zone"/trip_point_[0-9]*_type; do
    [ -f "$file" ] || continue
    id=${file##*/trip_point_}
    id=${id%_type}
    check_index "$id"
    read_one "$file"
    type=$field
    case "$type" in
        passive|critical) ;;
        *) continue ;;
    esac
    read_one "${file%_type}_temp"
    value=$field
    number "$value"
    if [ "$type" = passive ]; then
        [ -z "$passive" ] || fail "duplicate passive trip"
        passive=$value
        index=$id
    else
        [ -z "$critical" ] || fail "duplicate critical trip"
        critical=$value
    fi
done
[ -n "$passive" ] && [ -n "$critical" ] || fail "missing trip"
[ "$passive" -ge 0 ] && [ "$passive" -lt "$critical" ] || fail "trip order"

# A binding alone does not establish that the device is cooling the CPU.
bindings=0
for file in "$zone"/cdev[0-9]*_trip_point; do
    [ -f "$file" ] || continue
    id=${file##*/cdev}
    check_index "${id%_trip_point}"
    read_one "$file"
    trip=$field
    number "$trip"
    if [ "$trip" = "$index" ]; then
        bindings=$((bindings + 1))
    fi
done

read_one "$zone/temp"
temp=$field
number "$temp"
# The lowest i.MX6 grade starts at -40 C. Reject invalid cold readings.
[ "$temp" -ge -40000 ] || fail "invalid temperature"
read_one "$zone/mode"
mode=$field
[ "$mode" = enabled ] || fail "zone disabled during sample"
read_one "$zone/trip_point_${index}_temp"
value=$field
[ "$passive" = "$value" ] || fail "passive trip changed during sample"

state=below
if [ "$temp" -ge "$critical" ]; then
    state=critical
elif [ "$temp" -ge "$passive" ]; then
    state=passive
fi
printf 'temperature_mC %s\npassive_mC %s\ncritical_mC %s\n' "$temp" "$passive" "$critical"
printf 'passive_margin_mC %s\ncritical_margin_mC %s\n' "$((passive - temp))" "$((critical - temp))"
printf 'passive_bindings %s\nstate %s\n' "$bindings" "$state"
[ "$state" = below ]
