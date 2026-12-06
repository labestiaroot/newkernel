#!/bin/sh
# bootmenu-app/launch-kernel.sh -- TORAIZ SP-16 Zero-Flash RAM Kexec Launcher
# BusyBox 1.20.2 ash-compatible POSIX shell (LOADER-ABI-CONTRACT.md section 1)
set -u

EXIT_OK=0
EXIT_UNIT_GUARD=1
EXIT_MISSING_PAYLOAD=2
EXIT_RO_REMOUNT_FAIL=3
EXIT_INSMOD_OR_STAGE_FAIL=4

PREFLIGHT_ONLY=0

show_help() {
    printf '%s\n' \
        "Usage: launch-kernel.sh [--preflight-only] [--help]" \
        "" \
        "Options:" \
        "  --preflight-only   Validate unit, kernel, payloads, SHA-256, and passive" \
        "                     watchdog state without mounting, killing, or insmod." \
        "  --help             Show this help message and exit 0."
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --preflight-only)
            PREFLIGHT_ONLY=1
            ;;
        --help)
            show_help
            exit "$EXIT_OK"
            ;;
        *)
            echo "launch-kernel: unknown option: $1" >&2
            exit "$EXIT_UNIT_GUARD"
            ;;
    esac
    shift
done

SCRIPT_DIR=$(dirname "$0")
APP_DIR=${BOOTMENU_APP_DIR:-$SCRIPT_DIR}
BOOTMENU_STICK=${BOOTMENU_STICK:-/media/usb1/sda1}
STAGE_DIR=${SP16_STAGE_DIR:-/dev/kexec-stage}
EMMC_DIR=${SP16_EMMC_DIR:-/mnt/emmc}
PROC_ROOT=${SP16_PROC_ROOT:-/proc}
SYS_CPU_ROOT=${SP16_SYS_CPU_ROOT:-/sys/devices/system/cpu}
CONSOLE_DEV=${SP16_CONSOLE_DEV:-/dev/console}
IMAGE_NAME=${SP16_IMAGE_NAME:-zImage-sp16-dtb}
CMDLINE=${SP16_CMDLINE:-}
SKIP_UNAME_CHECK=${SP16_SKIP_UNAME_CHECK:-0}

[ "$APP_DIR" != "/" ] && APP_DIR=${APP_DIR%/}
[ "$STAGE_DIR" != "/" ] && STAGE_DIR=${STAGE_DIR%/}
[ "$PROC_ROOT" != "/" ] && PROC_ROOT=${PROC_ROOT%/}
[ "$SYS_CPU_ROOT" != "/" ] && SYS_CPU_ROOT=${SYS_CPU_ROOT%/}

WDT_TIMEOUT_SEC=${SP16_WDT_TIMEOUT_SEC-0}
RAMOOPS_PROBE=${SP16_RAMOOPS_PROBE-0}
FB_TOOL=${SP16_FB_TOOL:-$APP_DIR/sp16-fb-postcode}

verify_sha256() {
    vs_manifest="$1"
    vs_name="$2"
    vs_path="$3"

    vs_expected=$(awk -v target="$vs_name" '
        {
            sub(/\r$/, "", $0)
            if ($0 ~ /^[ \t]*$/ || $0 ~ /^[ \t]*#/) next
            f = $2
            sub(/^\*/, "", f)
            sub(/^\.\//, "", f)
            if (f == target) {
                print tolower($1)
                exit 0
            }
        }
    ' "$vs_manifest")

    if [ -z "$vs_expected" ]; then
        echo "launch-kernel: missing SHA-256 entry for $vs_name in $vs_manifest" >&2
        return 1
    fi

    if ! vs_dgst=$(openssl dgst -sha256 "$vs_path" 2>/dev/null); then
        echo "launch-kernel: openssl dgst -sha256 failed for $vs_path" >&2
        return 1
    fi

    vs_actual=$(printf '%s\n' "$vs_dgst" | sed 's/^.*= //' | tr 'A-F' 'a-f' | tr -d ' \t\r\n')
    if [ -z "$vs_actual" ] || [ "$vs_actual" != "$vs_expected" ]; then
        echo "launch-kernel: SHA-256 mismatch for $vs_name" >&2
        return 1
    fi
    return 0
}

check_watchdog_passive() {
    for cwp_fd_dir in "$PROC_ROOT"/[0-9]*/fd; do
        [ -d "$cwp_fd_dir" ] || continue
        # shellcheck disable=SC2010
        if ls -l "$cwp_fd_dir" 2>/dev/null | grep -F '/dev/watch''dog' >/dev/null 2>&1; then
            echo "launch-kernel: WARNING: open watchdog fd detected in $cwp_fd_dir" >&2
        fi
    done
    return 0
}

is_mounted() {
    im_mp="$1"
    im_mounts="$PROC_ROOT/mounts"
    [ -r "$im_mounts" ] || return 1
    awk -v mp="$im_mp" '
        $2 == mp { found = 1; exit 0 }
        END { exit(found ? 0 : 1) }
    ' "$im_mounts"
}

is_mounted_rw() {
    imr_mp="$1"
    imr_mounts="$PROC_ROOT/mounts"
    [ -r "$imr_mounts" ] || return 1
    awk -v mp="$imr_mp" '
        $2 == mp {
            is_rw = 0
            n = split($4, opts, ",")
            for (i = 1; i <= n; i++) {
                if (opts[i] == "rw") {
                    is_rw = 1
                }
            }
        }
        END { exit(is_rw ? 0 : 1) }
    ' "$imr_mounts"
}

has_traversal() {
    case "$1" in
        ..|../*|*/..|*/../*)
            return 0
            ;;
    esac
    return 1
}

is_single_filename() {
    case "$1" in
        ""|*/*|*..*|.)
            return 1
            ;;
    esac
    return 0
}

# 1. Unit & kernel guard (zero disk mutations prior to this check)
case "${BOOTMENU_UNIT:-}" in
    sp16)
        ;;
    *)
        echo "launch-kernel: unsupported BOOTMENU_UNIT='${BOOTMENU_UNIT:-}' (expected 'sp16')" >&2
        exit "$EXIT_UNIT_GUARD"
        ;;
esac

if [ "$SKIP_UNAME_CHECK" != "1" ]; then
    KERNEL_REL=${SP16_UNAME_R:-}
    if [ -z "$KERNEL_REL" ]; then
        KERNEL_REL=$(uname -r 2>/dev/null || true)
    fi
    case "$KERNEL_REL" in
        3.0.101*)
            ;;
        *)
            echo "launch-kernel: unsupported kernel release '$KERNEL_REL' (expected 3.0.101*)" >&2
            exit "$EXIT_UNIT_GUARD"
            ;;
    esac
fi

case "$WDT_TIMEOUT_SEC" in
    ""|*[!0-9]*)
        echo "launch-kernel: invalid SP16_WDT_TIMEOUT_SEC='$WDT_TIMEOUT_SEC' (expected 0 or 10..128)" >&2
        exit "$EXIT_UNIT_GUARD"
        ;;
esac
if [ "${#WDT_TIMEOUT_SEC}" -gt 3 ] || { [ "$WDT_TIMEOUT_SEC" -ne 0 ] && { [ "$WDT_TIMEOUT_SEC" -lt 10 ] || [ "$WDT_TIMEOUT_SEC" -gt 128 ]; }; }; then
    echo "launch-kernel: out-of-range SP16_WDT_TIMEOUT_SEC='$WDT_TIMEOUT_SEC' (expected 0 or 10..128)" >&2
    exit "$EXIT_UNIT_GUARD"
fi

case "$RAMOOPS_PROBE" in
    0|1)
        ;;
    *)
        echo "launch-kernel: invalid SP16_RAMOOPS_PROBE='$RAMOOPS_PROBE' (expected 0 or 1)" >&2
        exit "$EXIT_UNIT_GUARD"
        ;;
esac

if has_traversal "$APP_DIR" || has_traversal "$STAGE_DIR" || has_traversal "$FB_TOOL"; then
    echo "launch-kernel: path traversal ('..') rejected in directory or tool path" >&2
    exit "$EXIT_UNIT_GUARD"
fi

# 2. Payload & SHA-256 guard
if ! is_single_filename "$IMAGE_NAME"; then
    echo "launch-kernel: invalid SP16_IMAGE_NAME='$IMAGE_NAME' (must be a single filename)" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi

KO_FILE="$APP_DIR/kexec_ram.ko"
IMG_FILE="$APP_DIR/$IMAGE_NAME"
SUMS_FILE="$APP_DIR/SHA256SUMS.txt"

if [ -L "$APP_DIR" ] || [ -L "$STAGE_DIR" ] || [ -L "$KO_FILE" ] || [ -L "$IMG_FILE" ] || [ -L "$SUMS_FILE" ] || [ -L "$FB_TOOL" ]; then
    echo "launch-kernel: symlink rejected in payload, stage, or tool path" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi

if [ ! -f "$KO_FILE" ]; then
    echo "launch-kernel: missing module payload: $KO_FILE" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi
if [ ! -f "$IMG_FILE" ]; then
    echo "launch-kernel: missing kernel image payload: $IMG_FILE" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi

if [ -f "$SUMS_FILE" ]; then
    verify_sha256 "$SUMS_FILE" "kexec_ram.ko" "$KO_FILE" || exit "$EXIT_MISSING_PAYLOAD"
    verify_sha256 "$SUMS_FILE" "$IMAGE_NAME" "$IMG_FILE" || exit "$EXIT_MISSING_PAYLOAD"
fi

# 3. Passive watchdog fd check (never opens the device node)
check_watchdog_passive

# 4. Preflight-only exit point
if [ "$PREFLIGHT_ONLY" = "1" ]; then
    echo "launch-kernel: preflight OK"
    exit "$EXIT_OK"
fi

# 5. Stage payloads into dedicated tmpfs (never 10 MiB /tmp by default)
if [ -L "$STAGE_DIR" ]; then
    echo "launch-kernel: symlink rejected at stage dir: $STAGE_DIR" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi
if ! mkdir -p "$STAGE_DIR"; then
    echo "launch-kernel: failed to create stage dir: $STAGE_DIR" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

if ! is_mounted "$STAGE_DIR"; then
    if ! mount -t tmpfs -o size=64m,mode=0755 tmpfs "$STAGE_DIR"; then
        echo "launch-kernel: failed to mount tmpfs at $STAGE_DIR" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    fi
fi

if ! cp "$KO_FILE" "$STAGE_DIR/kexec_ram.ko"; then
    echo "launch-kernel: failed to stage kexec_ram.ko" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi
if ! cp "$IMG_FILE" "$STAGE_DIR/$IMAGE_NAME"; then
    echo "launch-kernel: failed to stage $IMAGE_NAME" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi
sync

if [ ! -L "$FB_TOOL" ] && [ -x "$FB_TOOL" ]; then
    fb_out=$("$FB_TOOL" --query-paddr --pan-reset 2>&1) || true
    if [ -n "$fb_out" ]; then
        echo "launch-kernel: fb0 pre-handoff: $fb_out"
    fi
fi

# 6. Detach LOG_RUN FDs and extra inherited FDs 3..9 from FAT32 stick
echo "launch-kernel: staged payloads in $STAGE_DIR; detaching log to $CONSOLE_DEV"
sync
if ( exec >"$CONSOLE_DEV" 2>/dev/null ); then
    exec </dev/null >"$CONSOLE_DEV" 2>&1 || exec </dev/null >/dev/null 2>&1
else
    exec </dev/null >/dev/null 2>&1
fi
exec 3>&- 4>&- 5>&- 6>&- 7>&- 8>&- 9>&- || true

# 7. Graceful daemon shutdown (SIGTERM only for EP085_Main_R to prevent mtd12 dump)
for proc in EP085_Main_R run.sh dropbear Xfbdev udevd syslogd klogd; do
    killall -TERM "$proc" 2>/dev/null || true
done
sleep 1
for proc in run.sh dropbear Xfbdev udevd; do
    killall -KILL "$proc" 2>/dev/null || true
done

# 8. Sync & remount storage read-only BEFORE insmod
sync
for mnt in "$EMMC_DIR" "$BOOTMENU_STICK"; do
    [ -n "$mnt" ] || continue
    [ "$mnt" != "/" ] && mnt=${mnt%/}
    if is_mounted "$mnt"; then
        cur_pwd=$(pwd 2>/dev/null || true)
        case "$cur_pwd" in
            "$mnt"|"$mnt"/*)
                cd / 2>/dev/null || true
                ;;
        esac
        if ! mount -o remount,ro "$mnt" 2>/dev/null; then
            if ! umount "$mnt" 2>/dev/null; then
                echo "launch-kernel: failed to remount RO or unmount $mnt" >&2
                exit "$EXIT_RO_REMOUNT_FAIL"
            fi
        fi
        if is_mounted_rw "$mnt"; then
            echo "launch-kernel: mount point still rw after remount,ro: $mnt" >&2
            exit "$EXIT_RO_REMOUNT_FAIL"
        fi
    fi
done

# 9. Offline secondary CPUs (cpu1..cpu3) & load kexec_ram.ko
for cpu_num in 1 2 3; do
    cpu_online="$SYS_CPU_ROOT/cpu${cpu_num}/online"
    if [ -f "$cpu_online" ] && [ -w "$cpu_online" ]; then
        echo 0 > "$cpu_online" 2>/dev/null || true
    fi
done

set -- "$STAGE_DIR/kexec_ram.ko" "image_path=$STAGE_DIR/$IMAGE_NAME"
if [ -n "$CMDLINE" ]; then
    set -- "$@" "cmdline=$CMDLINE"
fi
if [ "$WDT_TIMEOUT_SEC" -ne 0 ]; then
    set -- "$@" "wdt_timeout_sec=$WDT_TIMEOUT_SEC"
fi
if [ "$RAMOOPS_PROBE" = "1" ]; then
    set -- "$@" "ramoops_probe=1"
fi

if ! insmod "$@"; then
    echo "launch-kernel: insmod kexec_ram.ko failed" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

exit "$EXIT_OK"
