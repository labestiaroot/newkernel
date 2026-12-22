#!/bin/sh
# initramfs/sp16-app-init.sh -- start an SP-16 app on Linux 6.12 (boot contract
# 0.2, section 6.4; 0.3: the 6.12 menu after a quit). /etc/sp16-init.sh execs this (as PID 1) when the command
# line carries sp16_app=. Order:
#   1 watchdog keeper (started by /init before this; checked here)
#   2 storage (eMMC FAT or stick, read-write) so the splash can be read; splash
#   3 network, in the background (the app does not wait for DHCP): sp16_ip=
#     at once when the command line carries one, then DHCP; no lease: sp16_ip=,
#     else link-local; then the test-device services
#   4 apps/<id>/app.ini
#   5 the app, with the contract environment
#   6 after 10 s running: k612.boots = 0
#   7 app gone (or dying: killed, PF_EXITING): the keeper's 60 s deadline is
#     armed at once, before any wait; the app is reaped only once its whole
#     thread group is gone (bounded: a thread stuck in the kernel, e.g. a GPU
#     or DRM teardown after kill -9, must not hold PID 1 in wait() while the
#     keeper feeds the watchdog). Then bootmenu.next, sync, read-only, flush
#     the volume's write cache, then the restart: the keeper's WDOG1 1 s
#     time-out first (no device_shutdown(), no restart handler), sysrq b 3 s
#     later, reboot -f only as the last resort (see restart_unit)
#   contract 0.3 (opt-in, <session>/k612.menu names a kernel=6.12 app): after a
#     DELIBERATE quit (rc 0, the app wrote "menu" to /run/sp16-next) the keeper's
#     deadline is disarmed and that app runs as the 6.12 menu instead of step 7.
#     Its choice: a 6.12 app on the same kernel image and cmdline= starts in
#     place (back to step 5); anything else is step 7 with bootmenu.next = the
#     choice. A menu that fails, crashes, answers nothing or stops its
#     heartbeat: step 7 with bootmenu.next = menu.
# Never writes raw eMMC or NAND: only files inside the FAT volume it mounts.
# Every failure ends in finish(), never in an exit of PID 1.
#
# Test hooks (initramfs/selftest-init612.sh; SP16_SANDBOX_MODE=1 never mounts,
# opens the watchdog, runs DHCP or restarts): SP16_PROC_ROOT, SP16_SYS_ROOT,
# SP16_RUN_DIR, SP16_MNT, SP16_FB_DEV, SP16_FB_TOOL, SP16_SPLASH_TOOL,
# SP16_IP_CMD, SP16_DROPBEAR_BIN, SP16_DROPBEAR_KEYS, SP16_APP_GOOD_SEC,
# SP16_REBOOT_CMD, SP16_EMMC_DEV, SP16_FSYNC_CMD, SP16_RESTART_STEP_SEC,
# SP16_APP_EXIT_SEC, SP16_MENU_BEAT_SEC, SP16_DISARM_TRIES.

PATH=/bin:/sbin:/usr/bin:/usr/sbin:$PATH
export PATH
umask 022

SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
LIB=$SELF_DIR/sp16-bootlib.sh
[ "$$" != 1 ] && [ -n "${SP16_BOOTLIB:-}" ] && LIB=$SP16_BOOTLIB
# shellcheck source=sp16-bootlib.sh
. "$LIB" || { echo "SP16_K612_ERR: cannot load $LIB, restarting"; sync; sleep 3; reboot -f; while :; do sleep 3600; done; }

# Kernel command-line words like NAME=value become PID 1's environment, so an
# app.ini cmdline= could set the test hooks below. As PID 1 they are ignored,
# except SP16_REBOOT_CMD=true (tools/qemu-init612.sh --fallback).
if [ "$$" = 1 ]; then
    for v in SP16_SANDBOX_MODE SP16_PROC_ROOT SP16_SYS_ROOT SP16_RUN_DIR SP16_MNT SP16_FB_DEV \
        SP16_FB_TOOL SP16_SPLASH_TOOL SP16_WDOG_TOOL SP16_IP_CMD SP16_DROPBEAR_BIN \
        SP16_DROPBEAR_KEYS SP16_UDHCPC_SCRIPT SP16_CGI_SRC SP16_EMMC_DEV SP16_APP_GOOD_SEC \
        SP16_BOOTLIB SP16_FSYNC_CMD SP16_RESTART_STEP_SEC SP16_APP_EXIT_SEC SP16_MENU_BEAT_SEC \
        SP16_DISARM_TRIES; do
        unset "$v"
    done
    [ "${SP16_REBOOT_CMD:-}" = true ] || unset SP16_REBOOT_CMD
fi

SANDBOX=${SP16_SANDBOX_MODE:-0}
PROC_ROOT=${SP16_PROC_ROOT:-/proc}
SYS_ROOT=${SP16_SYS_ROOT:-/sys}
RUN=${SP16_RUN_DIR:-/run}
MNT=${SP16_MNT:-/mnt/sp16}
FB_DEV=${SP16_FB_DEV:-/dev/fb0}
FB_TOOL=${SP16_FB_TOOL:-/bin/sp16-fb-postcode}
SPLASH_TOOL=${SP16_SPLASH_TOOL:-/bin/sp16-splash}
WDOG_TOOL=${SP16_WDOG_TOOL:-/bin/sp16-wdog}
IP_CMD=${SP16_IP_CMD:-ip}
DROPBEAR_BIN=${SP16_DROPBEAR_BIN:-/usr/sbin/dropbear}
DROPBEAR_KEYS=${SP16_DROPBEAR_KEYS:-/etc/dropbear/authorized_keys}
UDHCPC_SCRIPT=${SP16_UDHCPC_SCRIPT:-$SELF_DIR/sp16-udhcpc.sh}
CGI_SRC=${SP16_CGI_SRC:-$SELF_DIR/sp16-status.cgi}
EMMC_DEV=${SP16_EMMC_DEV:-/dev/mmcblk0p1}
GOOD_SEC=${SP16_APP_GOOD_SEC:-10}
REBOOT_CMD=${SP16_REBOOT_CMD:-reboot -f}
FSYNC_CMD=${SP16_FSYNC_CMD:-$WDOG_TOOL --flush}
STEP_SEC=${SP16_RESTART_STEP_SEC:-3}
EXIT_SEC=${SP16_APP_EXIT_SEC:-10}
BEAT_SEC=${SP16_MENU_BEAT_SEC:-30}       # contract 0.3: the 6.12 menu's heartbeat limit
DISARM_TRIES=${SP16_DISARM_TRIES:-30}    # x 0.1 s for the keeper's "disarmed"
[ "$SANDBOX" = 1 ] && STEP_SEC=${SP16_RESTART_STEP_SEC:-0}
LOG_CAP=262144

INIT_LOG=$RUN/sp16-init.log
STATUS=$RUN/sp16-status.json
APP_LOG=$RUN/sp16-app.log
NEXT_REQ=$RUN/sp16-next
WDOG_PIDFILE=$RUN/sp16-wdog.pid
WDOG_ACK=$RUN/sp16-wdog.ack
MENU_BEAT=$RUN/sp16-menu.beat
BUILD_ID=$(cat "$SELF_DIR/sp16-build-id" 2>/dev/null || echo source)

mkdir -p "$RUN" 2>/dev/null
SESSION=""        # the session folder once mounted
SESS_LOG=""       # <session>/k612-init.log while the storage is writable
MOUNTED=0
MNT_DEV=""
PHASE=start
APP_PID=""
NET_DONE=0
NET_BG=0           # 1: net_up runs as a background job (no fb0 band from it)
NET_PID=""         # that job
EARLY_CIDR=""      # sp16_ip= put on eth0 before the app (net_early)
FINISHING=0
DEADLINE_ARMED=0
APP_STUCK=0
APP_FAILED=0      # 1: the app crashed (rc not 0) before GOOD_SEC: the red band
MENU_RAN=0        # 1: the 6.12 menu ran (contract 0.3): its picture is on fb0
MENU_STALE=0
MENU_ANSWERED=0   # 1: the 6.12 menu wrote a valid choice (its picture on fb0 is meant to stay)
QUIT_APP=""
ROLE=app

# ---- logging: console + RAM always; the session log while writable --------
_stamp() { cut -d' ' -f1 "$PROC_ROOT/uptime" 2>/dev/null || echo '?'; }
log() {
    l="[k612 $(_stamp)] $*"
    printf '%s\n' "$l"
    printf '%s\n' "$l" >> "$INIT_LOG" 2>/dev/null
    [ -n "$SESS_LOG" ] && printf '%s\n' "$l" >> "$SESS_LOG" 2>/dev/null
    return 0
}
# restart steps: the kernel log (console with kernel timestamps, interleaved
# with any shutdown messages; kept by ramoops across the reset) and RAM
klog() {
    l="[k612 $(_stamp)] $*"
    if [ "$SANDBOX" = 1 ] || ! printf 'sp16-init: %s\n' "$l" > /dev/kmsg 2>/dev/null; then
        printf '%s\n' "$l"
    fi
    printf '%s\n' "$l" >> "$INIT_LOG" 2>/dev/null
    return 0
}
# values read on the unit (addresses) go to the console and RAM only
log_ram() {
    l="[k612 $(_stamp)] $*"
    printf '%s\n' "$l"
    printf '%s\n' "$l" >> "$INIT_LOG" 2>/dev/null
    return 0
}
status() {
    PHASE=$1
    sp16_write_status "$STATUS" "$PHASE" "${APP_ID:-}" "$APP_PID" "$PROC_ROOT" "$SYS_ROOT"
}
# bands: test devices only (contract 2.1), and once the app's splash is up only
# the error band, so the splash stays until the app draws its first picture
band() {
    [ "$IS_DEV" = 1 ] || return 0
    [ "${SPLASH_SHOWN:-0}" = 1 ] && [ "$1" != err ] && return 0
    if [ -x "$FB_TOOL" ] && [ -e "$FB_DEV" ]; then
        "$FB_TOOL" --band "$1" --fb "$FB_DEV" >/dev/null 2>&1 || true
    fi
}
# The kernel may keep the boot display (the picture the menu left on screen)
# until this init releases it (imx_ipu_v3.boot_display_hold_ms on the command
# line, kernel/patches/0090): no fb0 before that. The splash tool releases it
# itself right before it draws; every other path releases it here and waits
# (at most 2 s) for fb0, so the bands, the app and a restart find the display.
HOLD_PARAM=$SYS_ROOT/module/imx_ipu_v3/parameters/boot_display_hold_ms
display_release() {
    dr_v=$(cat "$HOLD_PARAM" 2>/dev/null) || return 0
    case "$dr_v" in ''|0|*[!0-9]*) return 0 ;; esac
    if echo 0 > "$HOLD_PARAM" 2>/dev/null; then
        log "SP16_K612_DISPLAY: boot display released ($1)"
    else
        log "cannot release the boot display ($1)"
        return 0
    fi
    dr_i=0
    while [ ! -e "$FB_DEV" ] && [ $dr_i -lt 20 ]; do
        [ "$SANDBOX" = 1 ] && break
        sleep 0.1 2>/dev/null || sleep 1
        dr_i=$((dr_i + 1))
    done
}
# fb0 all black (800x480 RGB565). A KMS app hides fb0 while it is DRM master;
# when it exits, the fbdev emulation shows fb0 again, so whatever this init
# painted there (progress bands, the splash) would come back just before the
# restart (user 2026-12-18: "a yellow and green bar, then the Pioneer splash").
fb_black() {
    [ -e "$FB_DEV" ] || return 0
    dd if=/dev/zero of="$FB_DEV" bs=1600 count=480 2>/dev/null || true
    log "SP16_K612_SCREEN: fb0 black ($1)"
}

# whole seconds since boot from the real /proc/uptime (a loop count runs slow
# on a busy unit, and a signal can end a sleep early)
now_s() { ns=$(cut -d. -f1 /proc/uptime 2>/dev/null); echo "${ns:-0}"; }
wait_s() {
    ws_end=$(( $(now_s) + $1 ))
    while [ "$(now_s)" -lt "$ws_end" ]; do sleep 1; done
}

# alive PID: running and not a zombie (kill -0 succeeds on zombies; PID 1 only
# reaps them in wait). Always the real /proc.
alive() {
    al_s=$(cat "/proc/$1/stat" 2>/dev/null) || return 1
    al_s=${al_s##*) }
    case "$al_s" in Z*|X*|"") return 1 ;; esac
    return 0
}

# dying PID: the app's main thread is exiting (PF_EXITING) or has SIGKILL
# pending (kill -9 queues it on every thread), but the group is not gone yet.
# Only the main thread counts: other threads end during normal running.
# Always the real /proc.
dying() {
    dy_s=$(cat "/proc/$1/stat" 2>/dev/null) || return 1
    dy_s=${dy_s##*) }
    # fields from 3 on: state ppid pgrp session tty_nr tpgid flags
    dy_f=$(echo "$dy_s" | cut -d' ' -f7)
    case "$dy_f" in ''|*[!0-9]*) dy_f=0 ;; esac
    [ $((dy_f & 4)) -ne 0 ] && return 0                         # PF_EXITING
    for dy_k in SigPnd ShdPnd; do
        dy_p=$(sed -n "s/^$dy_k:[[:space:]]*//p" "/proc/$1/status" 2>/dev/null)
        dy_p=${dy_p#"${dy_p%????????}"}                         # low 32 bits
        case "$dy_p" in ''|*[!0-9a-fA-F]*) dy_p=0 ;; esac
        [ $((0x$dy_p & 0x100)) -ne 0 ] && return 0              # SIGKILL pending
    done
    return 1
}
# the whole thread group of PID is gone (wait cannot block): reaped already, or
# a zombie leader with no other thread left. Always the real /proc.
group_gone() {
    [ -d "/proc/$1" ] || return 0
    gg_s=$(cat "/proc/$1/stat" 2>/dev/null) || return 0
    gg_s=${gg_s##*) }
    case "$gg_s" in Z*|X*) ;; *) return 1 ;; esac
    gg_n=0
    for gg_t in /proc/"$1"/task/*; do [ -e "$gg_t" ] && gg_n=$((gg_n + 1)); done
    [ "$gg_n" -le 1 ]
}
# one line per thread still there: tid, name, state, kernel wait channel, and
# the kernel stack when readable. To the kernel log (ramoops) and RAM.
dump_threads() {
    for dt_t in /proc/"$1"/task/*; do
        [ -e "$dt_t" ] || continue
        dt_s=$(cat "$dt_t/stat" 2>/dev/null) || continue
        dt_st=${dt_s##*) }; dt_st=${dt_st%% *}
        klog "SP16_K612_STUCK_THREAD: tid ${dt_t##*/} '$(cat "$dt_t/comm" 2>/dev/null)' state $dt_st wchan $(cat "$dt_t/wchan" 2>/dev/null || echo ?)"
        if [ -r "$dt_t/stack" ]; then
            head -n 12 "$dt_t/stack" 2>/dev/null | while IFS= read -r dt_l; do klog "  $dt_l"; done
        fi
    done
}
# the keeper's 60 s deadline, once: from here on any hang still ends in a reset
arm_deadline() {
    [ "$DEADLINE_ARMED" = 1 ] && return 0
    ad_wp=$(keeper_pid)
    if [ -n "$ad_wp" ]; then
        kill -USR2 "$ad_wp" 2>/dev/null
        DEADLINE_ARMED=1
        klog "SP16_K612_DEADLINE: keeper resets the unit in 60 s at the latest ($1)"
    fi
}
# reap the app without ever blocking PID 1 for good: wait() only once the whole
# thread group is gone, at most EXIT_SEC; else APP_STUCK=1 (threads logged)
reap_app() {
    ra_end=$(( $(now_s) + EXIT_SEC ))
    while ! group_gone "$APP_PID"; do
        if [ "$(now_s)" -ge "$ra_end" ]; then
            APP_STUCK=1
            klog "SP16_K612_APP_STUCK: pid $APP_PID did not finish exiting in $EXIT_SEC s: not waiting for it"
            dump_threads "$APP_PID"
            return 1
        fi
        sleep 0.2 2>/dev/null || sleep 1
    done
    wait "$APP_PID" 2>/dev/null
    return $?
}

# ---- 7. the end: bootmenu.next, sync, read-only, restart ---------------------
stop_app() {
    [ -n "$APP_PID" ] || return 0
    [ "$APP_STUCK" = 1 ] && return 0
    if alive "$APP_PID" || kill -0 -- "-$APP_PID" 2>/dev/null; then
        arm_deadline "stopping the app"
        log "stopping the app (process group $APP_PID)"
        kill -TERM -- "-$APP_PID" 2>/dev/null || kill -TERM "$APP_PID" 2>/dev/null
        i=0
        while [ $i -lt 20 ] && kill -0 -- "-$APP_PID" 2>/dev/null; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
        kill -KILL -- "-$APP_PID" 2>/dev/null
    fi
    reap_app >/dev/null 2>&1
    return 0
}
# kill whatever still has a file open for writing on the mount (not us, not the keeper)
kill_holders() {
    kh_keep=$(cat "$WDOG_PIDFILE" 2>/dev/null)
    for kh_d in "$PROC_ROOT"/[0-9]*; do
        kh_p=${kh_d##*/}
        [ "$kh_p" = 1 ] || [ "$kh_p" = $$ ] || [ "$kh_p" = "$kh_keep" ] && continue
        for kh_f in "$kh_d"/fd/*; do
            case "$(readlink "$kh_f" 2>/dev/null)" in
                "$MNT"|"$MNT"/*)
                    log "storage busy: pid $kh_p ($(cat "$kh_d/comm" 2>/dev/null)): SIGKILL"
                    kill -KILL "$kh_p" 2>/dev/null
                    break
                    ;;
            esac
        done
    done
}
make_readonly() {
    [ "$MOUNTED" = 1 ] || return 0
    SESS_LOG=""
    sync
    if [ "$SANDBOX" = 1 ]; then log "sandbox: would remount $MNT read-only"; return 0; fi
    mount -o remount,ro "$MNT" 2>/dev/null && { log "$MNT read-only"; return 0; }
    kill_holders
    sleep 1
    sync
    mount -o remount,ro "$MNT" 2>/dev/null && { log "$MNT read-only"; return 0; }
    umount "$MNT" 2>/dev/null && { log "$MNT unmounted"; return 0; }
    log "cannot make $MNT read-only: emergency remount (sysrq u)"
    echo u > "$PROC_ROOT/sysrq-trigger" 2>/dev/null
    sleep 1
    return 0
}
# the keeper's pid when it is running, else nothing
keeper_pid() {
    kp=$(cat "$WDOG_PIDFILE" 2>/dev/null)
    [ -n "$kp" ] && kill -0 "$kp" 2>/dev/null && echo "$kp"
}
# flush the volume's write cache: fsync() on the block device (opened
# read-only by sp16-wdog --flush) issues a cache flush (eMMC FLUSH_CACHE);
# sync and remount do not, and with no device_shutdown() nothing else will
# before the reset
flush_volume() {
    [ -n "$MNT_DEV" ] || return 0
    if $FSYNC_CMD "$MNT_DEV" 2>/dev/null; then
        klog "write cache flushed ($MNT_DEV)"
    else
        klog "cannot flush the write cache of $MNT_DEV (data is synced, read-only)"
    fi
}
# The GPU cores' runtime-PM state before the restart, logged (kernel log =
# ramoops): etnaviv autosuspends 200 ms after its last job. Up to 1 s for
# "suspended"; nothing is unbound or powered off here (pd_pu stays on, as at
# power-on reset, which is what the boot ROM and stock expect).
gpu_state() {
    gs_end=$(( $(now_s) + 1 ))
    while :; do
        gs_all=""; gs_busy=0
        for gs_d in "$SYS_ROOT"/bus/platform/drivers/etnaviv-gpu/*/power/runtime_status; do
            [ -e "$gs_d" ] || continue
            gs_v=$(cat "$gs_d" 2>/dev/null)
            gs_n=${gs_d%/power/runtime_status}; gs_n=${gs_n##*/}
            gs_all="$gs_all $gs_n=$gs_v"
            [ "$gs_v" = suspended ] || gs_busy=1
        done
        [ -n "$gs_all" ] || return 0
        if [ "$gs_busy" = 0 ] || [ "$(now_s)" -ge "$gs_end" ]; then
            klog "SP16_K612_GPU:$gs_all"
            return 0
        fi
        sleep 0.2 2>/dev/null || sleep 1
    done
}
# The restart. reboot -f is NOT the first step: it runs device_shutdown()
# (DRM, USB, MMC, ... any of which can stall), imx2_wdt's shutdown hook loads
# the 128 s maximum, and machine_restart() stops the other CPUs before the
# restart handler (WDOG1 SRS) runs: if that reset does not take, the unit sits
# "System halted" until the 128 s time-out (the likely cause of the slow
# 107-142 s restarts seen on the unit; not confirmed on hardware). So:
#   1 keeper SIGUSR1: WDOG1 timeout 1 s, feeding stopped -> reset ~1 s later
#     by time-out, with no kernel restart path involved
#   2 STEP_SEC later, still here (keeper gone or the time-out did not reset):
#     sysrq b = emergency_restart(): restart handler, no device_shutdown(), so
#     no shutdown hook can raise the 1 s again
#   3 STEP_SEC later, still here (sysrq unavailable): reboot -f; the keeper
#     puts 1 s back if imx2_wdt's shutdown hook raises it
# Everything was synced, made read-only and flushed before step 1.
restart_unit() {
    status restarting
    gpu_state
    flush_volume
    wpid=$(keeper_pid)
    if [ -n "$wpid" ]; then
        rm -f "$WDOG_ACK" 2>/dev/null
        klog "SP16_K612_RESTART: watchdog reset (keeper $wpid: timeout 1 s, feeding stopped); sysrq b in $STEP_SEC s, reboot -f $STEP_SEC s later"
        kill -USR1 "$wpid" 2>/dev/null
        i=0
        while [ $i -lt 10 ] && [ ! -s "$WDOG_ACK" ]; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
        r_ack=$(cat "$WDOG_ACK" 2>/dev/null)
        case "$r_ack" in
            "timeout 1")
                klog "SP16_K612_WDOG_SET: timeout 1 s loaded, feeding stopped: reset expected within ~1 s"
                wait_s "$STEP_SEC"
                klog "SP16_K612_SYSRQ_B: no watchdog reset after $STEP_SEC s: sysrq b (restart handler, no device shutdown)"
                ;;
            error*)
                # the 1 s was not loaded: waiting gains nothing
                klog "SP16_K612_SYSRQ_B: keeper answer '$r_ack' (not 1 s): sysrq b now (restart handler, no device shutdown)"
                ;;
            *)
                # no answer yet (a slow keeper may still load 1 s): sysrq b
                # now could halt with the counter at the last 60 s feed
                klog "no answer from the keeper ('${r_ack:-none}'): waiting $STEP_SEC s"
                wait_s "$STEP_SEC"
                klog "SP16_K612_SYSRQ_B: no watchdog reset after $STEP_SEC s: sysrq b (restart handler, no device shutdown)"
                ;;
        esac
    else
        klog "SP16_K612_RESTART: no watchdog keeper"
        klog "SP16_K612_SYSRQ_B: sysrq b now (restart handler, no device shutdown), reboot -f in $STEP_SEC s"
    fi
    # the sandbox never touches the host: a fake /proc and a given reboot command only
    if [ "$SANDBOX" != 1 ] || [ "$PROC_ROOT" != /proc ]; then
        echo b > "$PROC_ROOT/sysrq-trigger" 2>/dev/null
    fi
    wait_s "$STEP_SEC"
    klog "SP16_K612_REBOOT_F: still running after sysrq b: reboot -f"
    if [ "$SANDBOX" = 1 ]; then
        [ -n "${SP16_REBOOT_CMD:-}" ] && $REBOOT_CMD
        exit 0
    fi
    # in the background: a driver's shutdown hook that hangs must not stop us
    $REBOOT_CMD &
    wait_s $((STEP_SEC + 2))
    klog "still running: waiting for the watchdog"
    while :; do sleep 60; done
}
# finish NEXT REASON [hold]: the one way out. hold=1 on a test device keeps the
# remote services up for a while so a failed start can be looked at.
finish() {
    [ "$FINISHING" = 1 ] && return 0
    FINISHING=1
    f_next=$1; f_reason=$2; f_hold=${3:-0}
    log "SP16_K612_FINISH: $f_reason (next: $f_next)"
    status finishing
    display_release "finish"
    stop_app
    # the screen before the restart: the red band only for a failure (no start:
    # mount, app.ini, ...; or a crash in the first GOOD_SEC s); a normal finish
    # leaves the app's last picture, or black (never our bands or splash again)
    if [ "$f_hold" = 1 ] || [ "$APP_FAILED" = 1 ]; then
        # (the 6.12 menu's picture is on fb0: on a unit without bands it goes)
        [ "$MENU_RAN" = 1 ] && [ "$IS_DEV" != 1 ] && fb_black "failure after the 6.12 menu"
        band err
    elif [ "$ROLE" = menu ] && [ "$MENU_ANSWERED" = 1 ]; then
        # the 6.12 menu drew on fb0 itself ("Restarting for ...", or the
        # picked app's splash): it stays up through the restart
        log "SP16_K612_SCREEN: the 6.12 menu's last picture stays"
    elif [ "${SPLASH_SHOWN:-0}" = 1 ] || [ "$MENU_RAN" = 1 ]; then
        fb_black "normal finish: no splash again"
    fi
    if [ "$f_hold" = 1 ] && [ "$IS_DEV" = 1 ]; then
        if [ -n "$NET_PID" ] && kill -0 "$NET_PID" 2>/dev/null; then
            wait "$NET_PID" 2>/dev/null
        elif [ -z "$NET_PID" ] && [ "$NET_DONE" != 1 ]; then
            net_up
        fi
        band err    # again: net_up's ssh band 5 shares the bottom rows
        log "test device: holding 120 s for a look over the network before the restart"
        [ "$SANDBOX" = 1 ] || sleep 120
    fi
    # the network job, if it is still running, must not hold the volume (its
    # log lines, the session's ssh keys) while it goes read-only
    if [ -n "$NET_PID" ] && kill -0 "$NET_PID" 2>/dev/null; then
        kill "$NET_PID" 2>/dev/null
        log "network job $NET_PID stopped before the read-only step"
    fi
    # from here on a hang (sync, remount, flush) still ends in a reset
    arm_deadline "finish"
    if [ "$MOUNTED" = 1 ] && [ -n "$SESSION" ]; then
        if sp16_write_atomic "$SESSION/bootmenu.next" "$f_next"; then
            log "SP16_K612_NEXT: bootmenu.next = $f_next"
        else
            log "cannot write bootmenu.next"
        fi
        if [ -s "$APP_LOG" ] && [ -n "$SESS_LOG" ]; then
            { echo "---- app output (last 40 lines) ----"; tail -n 40 "$APP_LOG"; echo "----"; } >> "$SESS_LOG" 2>/dev/null
        fi
        sync
    fi
    make_readonly
    restart_unit
}

# ---- 2. storage -------------------------------------------------------------
find_usb_disk() {   # the first USB disk's name (sda, ...)
    for fu_b in "$SYS_ROOT"/block/sd*; do
        [ -e "$fu_b" ] || continue
        case "$(readlink -f "$fu_b" 2>/dev/null)" in */usb*) ;; *) continue ;; esac
        echo "${fu_b##*/}"
        return 0
    done
    return 1
}
mount_storage() {
    if [ "$SANDBOX" = 1 ]; then
        [ -d "$MNT" ] || return 1
        MOUNTED=1
        MNT_DEV=$MNT
        log "sandbox: using $MNT as the $SRC volume"
        return 0
    fi
    mkdir -p "$MNT"
    # 15 s: the eMMC is there at once, a stick needs USB enumeration. A USB
    # disk shows up before its partition table is read: the whole disk is only
    # tried when no partition 1 has appeared 3 s after the disk.
    ms_end=$(( $(now_s) + 15 ))
    ms_disk_at=""
    ms_last=""
    while :; do
        ms_dev=""
        if [ "$SRC" = emmc ]; then
            [ -b "$EMMC_DEV" ] && ms_dev=$EMMC_DEV
        elif ms_n=$(find_usb_disk); then
            [ -n "$ms_disk_at" ] || ms_disk_at=$(now_s)
            if [ -e "$SYS_ROOT/block/$ms_n/${ms_n}1" ] && [ -b "/dev/${ms_n}1" ]; then
                ms_dev=/dev/${ms_n}1
            elif [ $(( $(now_s) - ms_disk_at )) -ge 3 ] && [ -b "/dev/$ms_n" ]; then
                ms_dev=/dev/$ms_n
            fi
        fi
        if [ -n "$ms_dev" ]; then
            if mount -t vfat -o rw,noatime,umask=022 "$ms_dev" "$MNT" 2>/dev/null; then
                MOUNTED=1
                MNT_DEV=$ms_dev
                log "SP16_K612_MOUNT: $ms_dev ($SRC) on $MNT read-write"
                return 0
            fi
            ms_last=$ms_dev
        fi
        [ "$(now_s)" -lt "$ms_end" ] || break
        sleep 0.2 2>/dev/null || sleep 1
    done
    if [ -n "$ms_last" ]; then log "cannot mount $ms_last as vfat"; else log "no $SRC volume appeared"; fi
    return 1
}
open_session_log() {
    sl=$SESSION/k612-init.log
    if [ -f "$sl" ] && [ "$(wc -c < "$sl" 2>/dev/null || echo 0)" -gt $LOG_CAP ]; then
        mv -f "$sl" "$sl.old" 2>/dev/null || rm -f "$sl"
    fi
    { echo "==== 6.12 start, init $BUILD_ID ===="; grep -v 'addr\|SP16_NET' "$INIT_LOG" 2>/dev/null; } >> "$sl" 2>/dev/null && SESS_LOG=$sl
}

# ---- 3. network -------------------------------------------------------------
# sp16_ip= as the first address, before DHCP: the launcher passes the address
# the unit had a moment ago, so the app finds eth0 addressed at its start even
# though DHCP runs in the background (a lease replaces it: the udhcpc script
# flushes first). Nothing to do without a valid sp16_ip=.
net_early() {
    [ -n "$CMD_IP" ] || return 0
    case "$CMD_IP" in */*) ne_cidr=$CMD_IP ;; *) ne_cidr=$CMD_IP/16 ;; esac
    sp16_valid_cidr "$ne_cidr" || return 0
    if [ "$SANDBOX" = 1 ]; then log "sandbox: would add sp16_ip= to eth0 before DHCP"; return 0; fi
    "$IP_CMD" link set lo up 2>/dev/null
    "$IP_CMD" link set eth0 up 2>/dev/null
    "$IP_CMD" addr flush dev eth0 2>/dev/null
    if "$IP_CMD" addr add "$ne_cidr" dev eth0 2>/dev/null; then
        EARLY_CIDR=$ne_cidr     # sp16-udhcpc.sh keeps it on its first deconfig
        log "SP16_K612_NET_EARLY: eth0 by sp16_ip until DHCP answers"
    fi
}
net_up() {
    NET_DONE=1
    if [ "$SANDBOX" = 1 ]; then
        "$IP_CMD" link set eth0 up 2>/dev/null
        log "sandbox: network skipped (no DHCP)"
        start_services
        return 0
    fi
    "$IP_CMD" link set lo up 2>/dev/null
    "$IP_CMD" link set eth0 up 2>/dev/null
    nu_c=""
    nu_i=0
    while [ $nu_i -lt 6 ]; do
        nu_c=$(cat "$SYS_ROOT/class/net/eth0/carrier" 2>/dev/null)
        [ "$nu_c" = 1 ] && break
        sleep 1
        nu_i=$((nu_i + 1))
    done
    nu_how=""
    if [ "$nu_c" = 1 ] && command -v udhcpc >/dev/null 2>&1 && [ -x "$UDHCPC_SCRIPT" ]; then
        # -n: give up after 3 tries; with a lease it goes to the background and renews
        if SP16_EARLY_CIDR=$EARLY_CIDR udhcpc -i eth0 -n -t 3 -T 2 -p "$RUN/udhcpc.pid" -s "$UDHCPC_SCRIPT" >> "$INIT_LOG" 2>&1; then
            nu_how=dhcp
        fi
    fi
    if [ -z "$nu_how" ]; then
        nu_cidr=""
        if [ -n "$CMD_IP" ]; then
            case "$CMD_IP" in */*) nu_cidr=$CMD_IP ;; *) nu_cidr=$CMD_IP/16 ;; esac
            sp16_valid_cidr "$nu_cidr" || nu_cidr=""
        fi
        if [ -n "$nu_cidr" ]; then nu_how=sp16_ip; else nu_cidr=169.254.16.16/16; nu_how=link-local; fi
        "$IP_CMD" addr flush dev eth0 2>/dev/null
        "$IP_CMD" addr add "$nu_cidr" dev eth0 2>/dev/null
    fi
    nu_addr=$("$IP_CMD" -4 addr show dev eth0 2>/dev/null | sed -n 's/.*inet \([0-9./]*\).*/\1/p' | head -n 1)
    log "SP16_K612_NET: eth0 by $nu_how (carrier ${nu_c:-unknown})"
    log_ram "SP16_NET_UP: eth0 ${nu_addr:-none}"
    start_services
}
sp16_valid_cidr() {
    case "$1" in */*) ;; *) return 1 ;; esac
    vc_ip=${1%%/*}; vc_p=${1#*/}
    case "$vc_p" in ""|*[!0-9]*) return 1 ;; esac
    [ "${#vc_p}" -le 2 ] && [ "$vc_p" -le 32 ] || return 1
    case "$vc_ip" in ""|.*|*.|*..*|*[!0-9.]*) return 1 ;; esac
    vc_old=$IFS; IFS=.; set -f; set -- $vc_ip; set +f; IFS=$vc_old
    [ $# -eq 4 ] || return 1
    for vc_o in "$@"; do
        [ "${#vc_o}" -le 3 ] && [ "$vc_o" -le 255 ] || return 1
    done
    return 0
}
start_services() {
    [ "$IS_DEV" = 1 ] || return 0
    if sp16_list_has "$DEV" ssh; then start_ssh; fi
    if sp16_list_has "$DEV" telnet; then
        if [ "$SANDBOX" = 1 ]; then log "sandbox: would start telnetd"
        elif command -v telnetd >/dev/null 2>&1 && telnetd -p 23 -l /bin/sh; then log "SP16_K612_TELNET: port 23"
        else log "telnetd failed"; fi
    fi
    if sp16_list_has "$DEV" http; then start_http; fi
}
start_ssh() {
    if ! { command -v "$DROPBEAR_BIN" >/dev/null 2>&1 || [ -x "$DROPBEAR_BIN" ]; }; then
        log "ssh asked but no dropbear in this image"; return 0
    fi
    if [ "$SANDBOX" != 1 ]; then
        mkdir -p /root/.ssh /etc/dropbear && chmod 0700 /root/.ssh
        : > /root/.ssh/authorized_keys
        [ -s "$DROPBEAR_KEYS" ] && cat "$DROPBEAR_KEYS" >> /root/.ssh/authorized_keys
        chmod 0600 /root/.ssh/authorized_keys
    fi
    # RAM-only host key (-R); keys only (-s -g); no forwarding (-j -k)
    if "$DROPBEAR_BIN" -R -s -g -j -k; then
        log "SP16_K612_SSH: dropbear on port 22"
        # not from the background job: the app may already own the screen, and
        # a band on fb0 would come back when a KMS app exits
        [ "${NET_BG:-0}" = 1 ] || band 5
    else
        log "dropbear failed to start"
    fi
}
add_session_keys() {   # contract 7.1: <session>/ssh/authorized_keys, read by 6.12 itself
    [ "$IS_DEV" = 1 ] && sp16_list_has "$DEV" ssh || return 0
    [ -s "$SESSION/ssh/authorized_keys" ] || { log "no ssh/authorized_keys in the session folder"; return 0; }
    [ "$SANDBOX" = 1 ] && { log "sandbox: would add the session's ssh keys"; return 0; }
    tr -d '\r' < "$SESSION/ssh/authorized_keys" >> /root/.ssh/authorized_keys 2>/dev/null &&
        log "session ssh keys added"
}
start_http() {
    hp=${HTTP_PORT:-8080}
    case "$hp" in ""|*[!0-9]*) hp=8080 ;; esac
    [ "$hp" -ge 1 ] && [ "$hp" -le 65535 ] || hp=8080
    www=$RUN/www
    mkdir -p "$www/cgi-bin"
    cp "$CGI_SRC" "$www/cgi-bin/status" 2>/dev/null && chmod 0755 "$www/cgi-bin/status"
    printf '<!doctype html><title>SP-16 6.12</title><meta http-equiv="refresh" content="0; url=/cgi-bin/status">\n' > "$www/index.html"
    if [ "$SANDBOX" = 1 ]; then log "sandbox: would start httpd on $hp"; return 0; fi
    if command -v httpd >/dev/null 2>&1 && httpd -p "$hp" -h "$www"; then
        log "SP16_K612_HTTP: status monitor on port $hp"
    else
        log "httpd failed"
    fi
}

# ============================================================================
CMDLINE=$(cat "$PROC_ROOT/cmdline" 2>/dev/null)
APP_ID=$(sp16_cmdline_get "$CMDLINE" sp16_app) || APP_ID=""
SRC=$(sp16_cmdline_get "$CMDLINE" sp16_source) || SRC=""
FOLDER=$(sp16_cmdline_get "$CMDLINE" sp16_folder) || FOLDER=""
SPLASH=$(sp16_cmdline_get "$CMDLINE" sp16_splash) || SPLASH=""
DEV=$(sp16_cmdline_get "$CMDLINE" sp16_dev) || DEV=""
HTTP_PORT=$(sp16_cmdline_get "$CMDLINE" sp16_dev_http_port) || HTTP_PORT=""
CMD_IP=$(sp16_cmdline_get "$CMDLINE" sp16_ip) || CMD_IP=""
CONTRACT=$(sp16_cmdline_get "$CMDLINE" sp16_contract) || CONTRACT=""
IS_DEV=0; [ -n "$DEV" ] && IS_DEV=1

log "SP16_K612_INIT: init $BUILD_ID, contract ${CONTRACT:-?}, app '$APP_ID', source '$SRC', folder '$FOLDER'${DEV:+, test device ($DEV)}"
status start
# no splash to draw: nothing to wait for, the display can start now
[ -n "$SPLASH" ] || display_release "no splash"

# ---- 1. watchdog keeper -------------------------------------------------------
if [ "$SANDBOX" = 1 ]; then
    log "sandbox: watchdog not opened"
else
    wk=$(cat "$RUN/sp16-wdog.pid" 2>/dev/null)
    if [ -n "$wk" ] && kill -0 "$wk" 2>/dev/null; then
        log "SP16_K612_WDOG: keeper running (pid $wk)"
    elif [ -x "$WDOG_TOOL" ] && "$WDOG_TOOL"; then
        log "SP16_K612_WDOG: keeper started here (pid $(cat "$RUN/sp16-wdog.pid" 2>/dev/null))"
    else
        log "SP16_K612_WDOG: no keeper (the kernel keeps feeding until someone opens it)"
    fi
fi

# ---- zero-flash: nothing on NAND / raw eMMC may be mounted read-write yet ----
if awk '{ d = $1; if (d ~ /^ubi[0-9]+:/ || d ~ /^\/dev\/(mtd|ubi|mmcblk0)/) { n = split($4, o, ","); for (i = 1; i <= n; i++) if (o[i] == "rw") bad = 1 } } END { exit bad ? 0 : 1 }' "$PROC_ROOT/mounts" 2>/dev/null; then
    log "SP16_ZERO_FLASH_VIOLATION before the app start"
    band err
    finish menu "flash mounted read-write before start" 1
fi
log "SP16_ZERO_FLASH_OK"

# ---- the command line, checked before any path is touched -------------------
case "$SRC" in emmc|usb) ;; *) finish menu "sp16_source='$SRC' is not emmc or usb" 1 ;; esac
sp16_valid_folder "$FOLDER" || finish menu "sp16_folder is not a plain relative path" 1

# ---- 2. storage, then the splash --------------------------------------------
mount_storage || finish menu "the $SRC volume could not be mounted" 1
FOLDER=${FOLDER%/}
if [ -n "$FOLDER" ]; then SESSION=$MNT/$FOLDER; else SESSION=$MNT; fi
[ -d "$SESSION" ] || finish menu "no session folder $SESSION" 1
open_session_log
log "session folder $SESSION"

if [ -n "$SPLASH" ]; then
    if sp16_valid_relpath "$SPLASH" && [ -f "$SESSION/$SPLASH" ]; then
        if [ -x "$SPLASH_TOOL" ] && "$SPLASH_TOOL" --fb "$FB_DEV" --release "$HOLD_PARAM" "$SESSION/$SPLASH" >> "$INIT_LOG" 2>&1; then
            log "SP16_K612_SPLASH: $SPLASH"
            SPLASH_SHOWN=1
        else
            log "splash $SPLASH could not be shown"
        fi
    else
        log "splash '$SPLASH' is not a file in the session folder"
    fi
fi
display_release "after the splash step"
band 4

# ---- 3. network and the test-device services (background) ------------------
# add_session_keys stays after start_ssh (which empties authorized_keys first),
# so both run in the same background job, in that order
net_early
NET_BG=1
( net_up; add_session_keys ) < /dev/null &
NET_PID=$!
log "SP16_K612_NET_BG: DHCP and the test-device services in the background"
status network

# ---- 4. app.ini ----------------------------------------------------------------
# check_app ID: every check on apps/ID/app.ini (contract 4); 0 = it may start.
# Sets APP_DIR, INI (the normalized copy), NAME, EXE, ARGS, KERNEL, APP_HOME;
# CA_WHY = the reason when it may not. The first app, the 6.12 menu and an app
# started in place all pass through here.
check_app() {
    CA_WHY=""
    sp16_valid_id "$1" || { CA_WHY="sp16_app is not a valid app id"; return 1; }
    APP_DIR=$SESSION/apps/$1
    INI=$RUN/app.ini.norm
    [ -d "$APP_DIR" ] || { CA_WHY="no app folder apps/$1"; return 1; }
    sp16_ini_normalize "$APP_DIR/app.ini" "$INI" 2>> "$INIT_LOG"
    ca_rc=$?
    [ $ca_rc -eq 2 ] && { CA_WHY="apps/$1/app.ini is missing"; return 1; }
    [ $ca_rc -eq 3 ] && { CA_WHY="apps/$1/app.ini has a value over 255 bytes: app skipped"; return 1; }
    [ $ca_rc -eq 0 ] || { CA_WHY="apps/$1/app.ini could not be read"; return 1; }
    NAME=$(sp16_ini_get "$INI" name) || NAME=""
    EXE=$(sp16_ini_get "$INI" exe) || EXE=""
    ARGS=$(sp16_ini_get "$INI" args) || ARGS=""
    KERNEL=$(sp16_ini_get "$INI" kernel) || KERNEL=stock
    if DATA_V=$(sp16_ini_get "$INI" data); then HAS_DATA=1; else HAS_DATA=0; DATA_V=""; fi
    log "SP16_K612_APPINI: name '$NAME', exe '$EXE', kernel '$KERNEL'${ARGS:+, args '$ARGS'}"
    [ -n "$NAME" ] || { CA_WHY="app.ini has no name="; return 1; }
    [ "$KERNEL" = 6.12 ] || { CA_WHY="app.ini says kernel=$KERNEL, not 6.12"; return 1; }
    sp16_valid_exe "$EXE" || { CA_WHY="exe='$EXE' is not a path inside the app folder"; return 1; }
    [ -f "$APP_DIR/$EXE" ] || { CA_WHY="exe $EXE not found in the app folder"; return 1; }
    DATA_DIR=$(sp16_data_dir "$SESSION" "$1" "$DATA_V" "$HAS_DATA") || { CA_WHY="data='$DATA_V' is not a plain relative path"; return 1; }
    if [ "$DATA_DIR" = none ]; then
        APP_HOME=$RUN/home-$1
    else
        APP_HOME=$DATA_DIR
    fi
    mkdir -p "$APP_HOME" 2>/dev/null || { CA_WHY="cannot make the data folder"; return 1; }
    return 0
}

# ---- 5. start one program (an app, or the 6.12 menu: ROLE app | menu) ----------
launch() {
    ROLE=$1
    rm -f "$NEXT_REQ" "$MENU_BEAT"
    echo "---- $ROLE $APP_ID ----" >> "$APP_LOG"
    (
        cd "$APP_DIR" || exit 127
        export BOOTMENU_UNIT=sp16 BOOTMENU_APP_ID="$APP_ID" BOOTMENU_APP_DIR="$APP_DIR" \
            BOOTMENU_STICK="$SESSION" HOME="$APP_HOME" BOOTMENU_KERNEL=6.12
        # contract 0.3: the 6.12 menu learns what it is, who quit, and where
        # to put its choice and its heartbeat
        if [ "$ROLE" = menu ]; then
            export BOOTMENU_ROLE=menu BOOTMENU_QUIT_APP="$QUIT_APP" BOOTMENU_NEXT_FILE="$NEXT_REQ" \
                BOOTMENU_BEAT_FILE="$MENU_BEAT"
        fi
        # env= lines (repeatable): NAME=value with ${STICK} and ${APP_DIR} replaced
        sp16_ini_all "$INI" env > "$RUN/app.env" 2>/dev/null
        while IFS= read -r ev; do
            en=${ev%%=*}
            [ "$en" != "$ev" ] && sp16_valid_env_name "$en" || { echo "sp16: env line ignored: $ev"; continue; }
            case "$en" in BOOTMENU_*|HOME) echo "sp16: env $en cannot be overridden"; continue ;; esac
            export "$en=$(sp16_subst "${ev#*=}" "$SESSION" "$APP_DIR")"
        done < "$RUN/app.env"
        set -f
        # args: split on white space (no quoting), as the menu does
        case "$EXE" in
            *.sh) exec setsid /bin/sh "$APP_DIR/$EXE" $ARGS ;;
            *) exec setsid "$APP_DIR/$EXE" $ARGS ;;
        esac
    ) < /dev/null >> "$APP_LOG" 2>&1 &
    APP_PID=$!
    if [ "$ROLE" = menu ]; then
        log "SP16_K612_MENU_START: $APP_ID pid $APP_PID (after '$QUIT_APP' quit)"
        status menu
    else
        log "SP16_K612_APP_START: $APP_ID pid $APP_PID (HOME $APP_HOME)"
        status running
    fi
}

# ---- 6. watch it: k612.boots = 0 after GOOD_SEC (apps), heartbeat (menu) -------
# Returns once the program is gone (deadline armed, reaped or given up on):
# APP_RC, RUN_S, APP_FAILED; MENU_STALE=1 when the menu was stopped for silence.
watch_proc() {
    T0=$(now_s)
    RUN_S=0
    CONFIRMED=0
    DYING_AT=""
    APP_FAILED=0
    MENU_STALE=0
    wp_beat=""
    wp_beat_at=$T0
    while alive "$APP_PID"; do
        RUN_S=$(( $(now_s) - T0 ))
        # killed but not gone (a thread stuck in the kernel, e.g. a DRM / GPU
        # teardown): arm the deadline now, stop waiting after EXIT_SEC
        if dying "$APP_PID"; then
            if [ -z "$DYING_AT" ]; then
                DYING_AT=$(now_s)
                log "SP16_K612_APP_DYING: pid $APP_PID is exiting"
                arm_deadline "the app is exiting"
            elif [ $(( $(now_s) - DYING_AT )) -ge "$EXIT_SEC" ]; then
                break
            fi
        fi
        if [ "$ROLE" = app ] && [ "$CONFIRMED" = 0 ] && [ $RUN_S -ge "$GOOD_SEC" ]; then
            CONFIRMED=1
            if sp16_write_atomic "$SESSION/k612.boots" 0; then
                sync
                log "SP16_K612_BOOTS_RESET: k612.boots = 0 after ${GOOD_SEC} s"
            else
                log "cannot write k612.boots"
            fi
        fi
        # the menu waits for input as long as the user likes, but it must stay
        # alive: a heartbeat that stops for BEAT_SEC ends it (then the restart)
        if [ "$ROLE" = menu ] && [ "$MENU_STALE" = 0 ] && [ -z "$DYING_AT" ]; then
            wp_now=$(cat "$MENU_BEAT" 2>/dev/null)
            if [ -n "$wp_now" ] && [ "$wp_now" != "$wp_beat" ]; then
                wp_beat=$wp_now
                wp_beat_at=$(now_s)
            elif [ $(( $(now_s) - wp_beat_at )) -ge "$BEAT_SEC" ]; then
                MENU_STALE=1
                log "SP16_K612_MENU_STALE: no heartbeat from the 6.12 menu for $BEAT_SEC s: stopping it"
                arm_deadline "the 6.12 menu went silent"
                kill -TERM -- "-$APP_PID" 2>/dev/null || kill -TERM "$APP_PID" 2>/dev/null
                wp_i=0
                while [ $wp_i -lt 20 ] && kill -0 -- "-$APP_PID" 2>/dev/null; do sleep 0.1 2>/dev/null || sleep 1; wp_i=$((wp_i + 1)); done
                kill -KILL -- "-$APP_PID" 2>/dev/null
            fi
        fi
        # the output is in RAM: keep it under 1 MiB (contract 7: logs capped)
        if [ "$(wc -c < "$APP_LOG" 2>/dev/null || echo 0)" -gt 1048576 ]; then
            tail -n 2000 "$APP_LOG" > "$APP_LOG.tmp" 2>/dev/null && cat "$APP_LOG.tmp" > "$APP_LOG"
            rm -f "$APP_LOG.tmp"
        fi
        sleep 1
    done
    RUN_S=$(( $(now_s) - T0 ))
    arm_deadline "the app is gone"
    reap_app; APP_RC=$?
    [ "$APP_STUCK" = 1 ] && APP_RC=stuck
    log "SP16_K612_APP_EXIT: rc $APP_RC after about ${RUN_S} s"
    # a crash right after the start is a failure that should show; a non-zero
    # exit after GOOD_SEC (the app ran) is only logged
    if [ "$APP_RC" != 0 ] && [ "$CONFIRMED" = 0 ] && [ "$RUN_S" -lt "$GOOD_SEC" ]; then
        APP_FAILED=1
        log "SP16_K612_APP_FAILED: rc $APP_RC within ${GOOD_SEC} s of the start"
    fi
    [ -s "$APP_LOG" ] && tail -n 20 "$APP_LOG" | sed 's/^/  app: /'
    return 0
}

# ---- contract 0.3: going on in place instead of restarting ----------------------
# The keeper's deadline was armed when the program went away. Going on (the
# 6.12 menu, or an app picked there) needs it disarmed: SIGWINCH, answered with
# "disarmed" in the ack file. No keeper (the kernel still feeds) or the sandbox
# without one: nothing to disarm. An old keeper never answers: 1 = do not go on.
disarm_deadline() {
    dd_wp=$(keeper_pid)
    if [ -z "$dd_wp" ]; then
        DEADLINE_ARMED=0
        log "SP16_K612_DISARMED: no keeper ($1)"
        return 0
    fi
    rm -f "$WDOG_ACK" 2>/dev/null
    kill -WINCH "$dd_wp" 2>/dev/null || return 1
    dd_i=0
    while [ $dd_i -lt "$DISARM_TRIES" ]; do
        if [ "$(cat "$WDOG_ACK" 2>/dev/null)" = disarmed ]; then
            DEADLINE_ARMED=0
            klog "SP16_K612_DISARMED: keeper $dd_wp dropped the deadline ($1)"
            return 0
        fi
        sleep 0.1 2>/dev/null || sleep 1
        dd_i=$((dd_i + 1))
    done
    klog "SP16_K612_NO_DISARM: keeper $dd_wp did not drop the deadline: restart instead ($1)"
    return 1
}
# whatever is left of the program's process group (children it started) goes
# before the next one opens the panel, the display or the sound card
kill_group() {
    kill -KILL -- "-$APP_PID" 2>/dev/null || true
    kg_i=0
    while [ $kg_i -lt 20 ] && kill -0 -- "-$APP_PID" 2>/dev/null; do sleep 0.1 2>/dev/null || sleep 1; kg_i=$((kg_i + 1)); done
    kill -0 -- "-$APP_PID" 2>/dev/null && return 1
    return 0
}
# after an app: 0 = start the 6.12 menu (APP_ID etc. set to the menu's); else the reason is in GO_WHY
want_menu() {
    GO_WHY=""
    [ -n "$MENU_ID" ] || { GO_WHY="no k612.menu"; return 1; }
    [ "$APP_RC" = 0 ] || { GO_WHY="rc $APP_RC"; return 1; }
    [ "$APP_STUCK" = 0 ] || { GO_WHY="stuck"; return 1; }
    wm_req=$(sp16_read_req "$NEXT_REQ") || { GO_WHY="no quit request in $NEXT_REQ"; return 1; }
    [ "$wm_req" = menu ] || { GO_WHY="the app asked for '$wm_req'"; return 1; }
    [ "$MENU_ID" != "$APP_ID" ] || { GO_WHY="the menu itself"; return 1; }
    wm_quit=$APP_ID
    check_app "$MENU_ID" || { GO_WHY="6.12 menu '$MENU_ID': $CA_WHY"; return 1; }
    kill_group || { GO_WHY="the app's process group is still there"; return 1; }
    disarm_deadline "the 6.12 menu" || { GO_WHY="deadline not disarmed"; return 1; }
    QUIT_APP=$wm_quit
    MENU_ANSWERED=0
    APP_ID=$MENU_ID
    MENU_RAN=1
    return 0
}
# after the menu: 0 = start the picked app in place (APP_ID etc. set);
# 1 = restart with bootmenu.next = PICK (GO_WHY = why)
pick_in_place() {
    GO_WHY=""
    PICK=menu
    [ "$APP_RC" = 0 ] && [ "$APP_STUCK" = 0 ] && [ "$MENU_STALE" = 0 ] || { GO_WHY="the 6.12 menu ended without a choice (rc $APP_RC)"; return 1; }
    PICK=$(sp16_read_req "$NEXT_REQ") || { PICK=menu; GO_WHY="the 6.12 menu left no valid choice"; return 1; }
    MENU_ANSWERED=1
    log "SP16_K612_MENU_PICK: '$PICK'"
    [ "$PICK" != menu ] || { GO_WHY="the 6.12 menu asked for the stock menu"; return 1; }
    [ "$PICK" != "$MENU_ID" ] || { PICK=menu; GO_WHY="the 6.12 menu picked itself"; return 1; }
    check_app "$PICK" || { GO_WHY="needs a restart: $CA_WHY"; return 1; }
    pp_sig=$(sp16_kernel_sig "$SESSION" "$APP_DIR" "$INI") || { GO_WHY="needs a restart: no kernel image digest for $PICK"; return 1; }
    [ -n "$BOOT_SIG" ] || { GO_WHY="needs a restart: the booted kernel's digest is unknown"; return 1; }
    [ "$pp_sig" = "$BOOT_SIG" ] || { GO_WHY="needs a restart: another kernel image or cmdline="; return 1; }
    kill_group || { GO_WHY="the menu's process group is still there"; return 1; }
    disarm_deadline "start $PICK in place" || { GO_WHY="deadline not disarmed"; return 1; }
    APP_ID=$PICK
    return 0
}

# ============================================================================
check_app "$APP_ID" || finish menu "$CA_WHY" 1
# the kernel this boot runs (contract 0.3): what an app picked in the 6.12 menu
# must share to start without a restart
BOOT_SIG=$(sp16_kernel_sig "$SESSION" "$APP_DIR" "$INI") || BOOT_SIG=""
# the 6.12 menu, when the session names one (contract 0.3; checked when used)
MENU_ID=""
if [ -f "$SESSION/k612.menu" ]; then
    if MENU_ID=$(sp16_read_req "$SESSION/k612.menu") && [ "$MENU_ID" != menu ]; then
        log "SP16_K612_MENU: '$MENU_ID' after a quit (kernel ${BOOT_SIG%% *})"
    else
        MENU_ID=""
        log "k612.menu is not one valid app id: ignored"
    fi
fi

# test device without a splash: the progress bands are on fb0; clear them now so
# a KMS app's exit does not bring them back (the app draws its own picture)
if [ "$IS_DEV" = 1 ] && [ "${SPLASH_SHOWN:-0}" != 1 ]; then
    fb_black "progress bands cleared before the app"
fi
: > "$APP_LOG"
ROLE=app
while :; do
    launch "$ROLE"
    watch_proc
    if [ "$ROLE" = app ]; then
        # ---- 7. back to stock, or (contract 0.3) the 6.12 menu ----------------
        if want_menu; then
            log "SP16_K612_TO_MENU: '$QUIT_APP' quit: the 6.12 menu '$APP_ID', no restart"
            ROLE=menu
            continue
        fi
        [ -n "$MENU_ID" ] && log "no 6.12 menu: $GO_WHY"
        NEXT=$(sp16_read_next "$NEXT_REQ")
        [ -f "$NEXT_REQ" ] && log "the app asked for: $NEXT"
        finish "$NEXT" "app exited (rc $APP_RC)"
    else
        if pick_in_place; then
            log "SP16_K612_IN_PLACE: $APP_ID starts without a restart"
            ROLE=app
            continue
        fi
        finish "$PICK" "$GO_WHY"
    fi
done
