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

# Accept bounded decimal sysfs values only, before any shell arithmetic.
number() {
    case "$1" in
        0) return ;;
        ''|-|0*|-0*|*[!0-9-]*|?*-*|????????*) fail "invalid number" ;;
    esac
}

[ "$#" -le 1 ] || fail "expected at most one root directory"
root=${1-/}
[ -n "$root" ] || fail "empty root directory"
root=${root%/}
zone=
for dir in "$root"/sys/class/thermal/thermal_zone[0-9]*; do
    [ -d "$dir" ] || continue
    IFS= read -r name < "$dir/type" || fail "zone type"
    [ "$name" = imx_thermal_zone ] || continue
    [ -z "$zone" ] || fail "multiple i.MX zones"
    zone=$dir
done
[ -n "$zone" ] || fail "no i.MX zone"
IFS= read -r mode < "$zone/mode" || fail "zone mode"
[ "$mode" = enabled ] || fail "zone disabled"

passive=
critical=
for file in "$zone"/trip_point_[0-9]*_type; do
    [ -f "$file" ] || continue
    IFS= read -r type < "$file" || fail "trip type"
    case "$type" in
        passive|critical) ;;
        *) continue ;;
    esac
    IFS= read -r value < "${file%_type}_temp" || fail "trip temperature"
    number "$value"
    if [ "$type" = passive ]; then
        [ -z "$passive" ] || fail "duplicate passive trip"
        passive=$value
        index=${file##*/trip_point_}
        index=${index%_type}
        number "$index"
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
    IFS= read -r trip < "$file" || fail "cooling trip"
    number "$trip"
    if [ "$trip" = "$index" ]; then
        bindings=$((bindings + 1))
    fi
done

IFS= read -r temp < "$zone/temp" || fail "sensor read"
number "$temp"
# The lowest i.MX6 grade starts at -40 C. Reject invalid cold readings.
[ "$temp" -ge -40000 ] || fail "invalid temperature"
IFS= read -r mode < "$zone/mode" || fail "zone mode"
[ "$mode" = enabled ] || fail "zone disabled during sample"
IFS= read -r value < "$zone/trip_point_${index}_temp" || fail "passive trip"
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
