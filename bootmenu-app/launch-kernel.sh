#!/bin/sh
# bootmenu-app/launch-kernel.sh -- TORAIZ SP-16 and DJS-1000 Zero-Flash RAM Kexec Launcher
# BusyBox 1.20.2 ash-compatible POSIX shell (LOADER-ABI-CONTRACT.md section 1)
set -u

EXIT_OK=0
EXIT_UNIT_GUARD=1
EXIT_MISSING_PAYLOAD=2
EXIT_RO_REMOUNT_FAIL=3
EXIT_INSMOD_OR_STAGE_FAIL=4

# Physical DJS launch is disabled. Only the owner's approval changes this line.
# The environment cannot override it.
DJS_LAUNCH_APPROVED=0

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
BOOTMENU_TMP_DIR=${SP16_BOOTMENU_TMP_DIR:-/tmp/bootmenu}
SYS_NET_ROOT=${SP16_SYS_NET_ROOT:-}
if [ -z "$SYS_NET_ROOT" ]; then
    if [ "$PROC_ROOT" = "/proc" ] && [ "$SYS_CPU_ROOT" = "/sys/devices/system/cpu" ]; then
        SYS_NET_ROOT="/sys/class/net"
    fi
fi
CONSOLE_DEV=${SP16_CONSOLE_DEV:-/dev/console}
SUBUCOM_DEV=${SP16_SUBUCOM_DEV:-/dev/subucom_spi0.1}
MUTE_TOOL=${SP16_MUTE_TOOL:-}
IMAGE_NAME=${SP16_IMAGE_NAME:-zImage-sp16-dtb}
CMDLINE=${SP16_CMDLINE:-}
SKIP_UNAME_CHECK=${SP16_SKIP_UNAME_CHECK:-0}

[ "$APP_DIR" != "/" ] && APP_DIR=${APP_DIR%/}
[ "$STAGE_DIR" != "/" ] && STAGE_DIR=${STAGE_DIR%/}
[ "$EMMC_DIR" != "/" ] && EMMC_DIR=${EMMC_DIR%/}
[ "$BOOTMENU_STICK" != "/" ] && BOOTMENU_STICK=${BOOTMENU_STICK%/}
[ "$PROC_ROOT" != "/" ] && PROC_ROOT=${PROC_ROOT%/}
[ "$SYS_CPU_ROOT" != "/" ] && SYS_CPU_ROOT=${SYS_CPU_ROOT%/}
[ "$BOOTMENU_TMP_DIR" != "/" ] && BOOTMENU_TMP_DIR=${BOOTMENU_TMP_DIR%/}
[ -n "$SYS_NET_ROOT" ] && [ "$SYS_NET_ROOT" != "/" ] && SYS_NET_ROOT=${SYS_NET_ROOT%/}

WDT_TIMEOUT_SEC=${SP16_WDT_TIMEOUT_SEC-0}
RAMOOPS_PROBE=${SP16_RAMOOPS_PROBE-0}

emit_tx102_mute_frame() {
    # 128-byte TX[0]=0x02, TX[102]=0x01 (HardMute), TX[110]=0x04, TX[119]=0xAA,
    # CRC-16/X-25(0..123) LE = 0xA21E -> [124]=0x1E, [125]=0xA2.
    z10='\000\000\000\000\000\000\000\000\000\000'
    z50="${z10}${z10}${z10}${z10}${z10}"
    z100="${z50}${z50}"
    # shellcheck disable=SC2059
    printf "\\002${z100}\\000\\001\\000\\000\\000\\000\\000\\000\\000\\004\\000\\000\\000\\000\\000\\000\\000\\000\\252\\000\\000\\000\\000\\036\\242\\000\\000"
}

# The same request for the DJS panel: TX[0]=0x02, TX[108]=0x01 (mute),
# TX[109]=0x04, CRC-16/X-25(0..123) LE = 0xF83F.
emit_djs_mute_frame() {
    z10='\000\000\000\000\000\000\000\000\000\000'
    z50="${z10}${z10}${z10}${z10}${z10}"
    # shellcheck disable=SC2059
    printf "\\002${z50}${z50}\\000\\000\\000\\000\\000\\000\\000\\001\\004${z10}\\000\\000\\000\\000\\077\\370\\000\\000"
}

verify_sha256() {
    vs_manifest="$1"
    vs_name="$2"
    vs_path="$3"

    if [ -L "$vs_manifest" ] || [ ! -f "$vs_manifest" ] || [ ! -r "$vs_manifest" ]; then
        echo "launch-kernel: missing or unreadable SHA-256 manifest: $vs_manifest" >&2
        return 1
    fi

    vs_expected=$(awk -v target="$vs_name" '
        {
            sub(/\r$/, "", $0)
            if ($0 ~ /^[ \t]*$/ || $0 ~ /^[ \t]*#/) next
            if (NF < 2) {
                bad = 1
                next
            }
            h = tolower($1)
            if (length(h) != 64 || h !~ /^[0-9a-f]+$/) {
                bad = 1
                next
            }
            f = $2
            sub(/^\*/, "", f)
            sub(/^\.\//, "", f)
            if (f in seen) {
                dup = 1
            }
            seen[f] = 1
            if (f == target) {
                matches++
                digest = h
            }
        }
        END {
            if (bad || dup || matches != 1) {
                exit 1
            }
            print digest
        }
    ' "$vs_manifest") || {
        echo "launch-kernel: invalid, missing, or duplicate SHA-256 entry for $vs_name in $vs_manifest" >&2
        return 1
    }

    case "$vs_expected" in
        *[!0-9a-f]*)
            echo "launch-kernel: malformed expected SHA-256 digest for $vs_name" >&2
            return 1
            ;;
    esac
    if [ "${#vs_expected}" -ne 64 ]; then
        echo "launch-kernel: invalid SHA-256 length for $vs_name in $vs_manifest" >&2
        return 1
    fi

    if ! vs_dgst=$(openssl dgst -sha256 "$vs_path" 2>/dev/null); then
        echo "launch-kernel: openssl dgst -sha256 failed for $vs_path" >&2
        return 1
    fi

    vs_actual=$(printf '%s\n' "$vs_dgst" | sed 's/^.*= //' | tr 'A-F' 'a-f' | tr -d ' \t\r\n')
    case "$vs_actual" in
        *[!0-9a-f]*)
            echo "launch-kernel: invalid openssl SHA-256 output for $vs_name" >&2
            return 1
            ;;
    esac
    if [ "${#vs_actual}" -ne 64 ] || [ "$vs_actual" != "$vs_expected" ]; then
        echo "launch-kernel: SHA-256 mismatch for $vs_name" >&2
        return 1
    fi
    return 0
}

# A configured helper is mandatory. Check again just before use because
# staging and descriptor cleanup separate the two checks.
check_mute_helper() {
    if [ -L "$MUTE_TOOL" ] || [ ! -f "$MUTE_TOOL" ] || [ ! -x "$MUTE_TOOL" ]; then
        echo "launch-kernel: invalid mute helper: $MUTE_TOOL" >&2
        return 1
    fi
    if [ -L "$SUBUCOM_DEV" ] || { [ ! -c "$SUBUCOM_DEV" ] && [ ! -f "$SUBUCOM_DEV" ]; }; then
        echo "launch-kernel: missing or invalid mute target: $SUBUCOM_DEV" >&2
        return 1
    fi
    return 0
}

check_watchdog_passive() {
    for cwp_fd_dir in "$PROC_ROOT"/[0-9]*/fd; do
        [ -d "$cwp_fd_dir" ] || continue
        # shellcheck disable=SC2010
        if ls -l "$cwp_fd_dir" 2>/dev/null | grep -F '/dev/watch''dog' >/dev/null 2>&1; then
            echo "launch-kernel: ERROR: open watchdog fd detected in $cwp_fd_dir" >&2
            return 1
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

is_tmpfs_mounted() {
    itm_mp="$1"
    itm_mounts="$PROC_ROOT/mounts"
    [ -r "$itm_mounts" ] || return 1
    awk -v mp="$itm_mp" '
        $2 == mp { is_tmpfs = ($3 == "tmpfs") ? 1 : 0 }
        END { exit(is_tmpfs ? 0 : 1) }
    ' "$itm_mounts"
}

is_mounted_rw() {
    imr_mp="$1"
    imr_mounts="$PROC_ROOT/mounts"
    [ -r "$imr_mounts" ] || return 0
    awk -v mp="$imr_mp" '
        $2 == mp {
            found = 1
            seen_rw = 0
            seen_ro = 0
            n = split($4, opts, ",")
            for (i = 1; i <= n; i++) {
                if (opts[i] == "rw") {
                    seen_rw = 1
                } else if (opts[i] == "ro") {
                    seen_ro = 1
                }
            }
            is_rw = (seen_rw || !seen_ro) ? 1 : 0
        }
        END {
            if (!found) {
                exit 1
            }
            exit(is_rw ? 0 : 1)
        }
    ' "$imr_mounts"
    imr_rc=$?
    [ "$imr_rc" -eq 1 ] && return 1
    return 0
}

has_traversal() {
    case "$1" in
        ..|../*|*/..|*/../*)
            return 0
            ;;
    esac
    return 1
}

is_forbidden_device_path() {
    # shellcheck disable=SC2026
    case "$1" in
        */subucom_spi0.0*|subucom_spi0.0*|\
        */dev/mtd*|*/mtd[0-9]*|mtd[0-9]*|*/mtdblock*|mtdblock*|\
        */dev/ubi*|*/ubi[0-9]*|ubi[0-9]*|*/ubi_ctrl*|ubi_ctrl*|\
        */mmcblk0*|mmcblk0*|\
        */watch''dog*|watch''dog*|\
        */gpiodrv*|gpiodrv*|\
        */ttymxc1*|ttymxc1*|\
        */sys/class/back''light/back''light*)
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

# Compare stock text offsets without recording any kernel addresses.
check_djs_symbols() {
    awk -v release="$1" '
        function address(s,   v,i) {
            if (length(s) != 8 || s ~ /[^0-9a-fA-F]/) return 0
            for (i = 1; i <= 8; ++i)
                v = v * 16 + index("0123456789abcdef", tolower(substr(s,i,1))) - 1
            return v
        }
        BEGIN {
            need["_stext"] = need["setup_mm_for_reboot"] = need["v7_flush_kern_cache_all"] = 1
            need["printk"] = need["kallsyms_lookup_name"] = need["__kmalloc"] = 2
        }
        FILENAME == ARGV[1] {
            if ($1 == "release" && NF == 2 && $2 == release) releases++
            else if ($1 == "offset" && NF == 3 && need[$2] == 2 &&
                     $3 ~ /^[0-9]+$/ && !($2 in delta)) delta[$2] = $3 + 0
            else bad = 1
            next
        }
        NF == 3 && ($3 in need) {
            if ($2 !~ /^[Tt]$/ || ($3 in live)) bad = 1
            live[$3] = address($1)
        }
        END {
            if (bad || releases != 1) exit 1
            for (s in need) {
                if (!live[s]) exit 1
                if (need[s] == 2 && (!(s in delta) || live[s] - live["_stext"] != delta[s])) exit 1
            }
        }
    ' "$2" "$PROC_ROOT/kallsyms"
}

# 1. Unit & kernel guard (zero disk mutations prior to this check)
case "${BOOTMENU_UNIT:-}" in
    sp16)
        # Match /chosen when adding runtime arguments to an otherwise empty command line.
        DEFAULT_BOOTARGS="nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs workqueue.unbound_cpus=0-2"
        MUTE_FRAME=emit_tx102_mute_frame
        ;;
    djs1000)
        if [ "$PREFLIGHT_ONLY" != 1 ] && [ "$DJS_LAUNCH_APPROVED" != 1 ]; then
            echo "launch-kernel: Linux 6.12 cannot be started on a DJS-1000 yet. Nothing was changed." >&2
            exit "$EXIT_UNIT_GUARD"
        fi
        if [ "$SKIP_UNAME_CHECK" != 0 ] ||
           [ -n "${SP16_UNAME_R:-}${SP16_IMAGE_NAME:-}${SP16_FB_TOOL:-}$CMDLINE$MUTE_TOOL" ] ||
           [ "$WDT_TIMEOUT_SEC" != 0 ] || [ "$RAMOOPS_PROBE" != 0 ] || [ -L "$APP_DIR" ]; then
            echo "launch-kernel: DJS accepts no overrides" >&2
            exit "$EXIT_UNIT_GUARD"
        fi
        APP_DIR="$APP_DIR/djs1000"
        IMAGE_NAME=zImage-djs1000-dtb
        # The DJS tree has no bootargs.
        DEFAULT_BOOTARGS=""
        # Without a helper the launcher skips the request on a real panel device.
        MUTE_TOOL="$APP_DIR/panel-mute"
        MUTE_FRAME=emit_djs_mute_frame
        ;;
    *)
        echo "launch-kernel: unsupported BOOTMENU_UNIT='${BOOTMENU_UNIT:-}' (expected sp16 or djs1000)" >&2
        exit "$EXIT_UNIT_GUARD"
        ;;
esac
# From here on APP_DIR is the unit's own bundle.
FB_TOOL=${SP16_FB_TOOL:-$APP_DIR/sp16-fb-postcode}

if [ "$SKIP_UNAME_CHECK" != "1" ]; then
    KERNEL_REL=${SP16_UNAME_R:-}
    if [ -z "$KERNEL_REL" ]; then
        KERNEL_REL=$(uname -r 2>/dev/null || true)
    fi
    case "$BOOTMENU_UNIT:$KERNEL_REL" in
        sp16:3.0.101*-svn*)
            echo "launch-kernel: stock release does not match SP-16" >&2
            exit "$EXIT_UNIT_GUARD"
            ;;
        sp16:3.0.101*|djs1000:3.0.101*-svn*)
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

for guard_path in "$APP_DIR" "$STAGE_DIR" "$FB_TOOL" "$CONSOLE_DEV" "$EMMC_DIR" "$BOOTMENU_STICK" "$SUBUCOM_DEV" "$PROC_ROOT" "$SYS_CPU_ROOT" "$BOOTMENU_TMP_DIR" "$SYS_NET_ROOT"; do
    [ -n "$guard_path" ] || continue
    if has_traversal "$guard_path" || is_forbidden_device_path "$guard_path"; then
        echo "launch-kernel: forbidden or traversal path rejected: $guard_path" >&2
        exit "$EXIT_UNIT_GUARD"
    fi
done
if [ -n "$MUTE_TOOL" ]; then
    if has_traversal "$MUTE_TOOL" || is_forbidden_device_path "$MUTE_TOOL"; then
        echo "launch-kernel: invalid SP16_MUTE_TOOL path rejected: $MUTE_TOOL" >&2
        exit "$EXIT_UNIT_GUARD"
    fi
    # Invoke the checked file, even if the name contains no slash.
    case "$MUTE_TOOL" in
        */*) ;;
        *) MUTE_TOOL="./$MUTE_TOOL" ;;
    esac
    check_mute_helper || exit "$EXIT_UNIT_GUARD"
fi
if [ -L "$SUBUCOM_DEV" ] || [ -L "$CONSOLE_DEV" ]; then
    echo "launch-kernel: symlink rejected at device path" >&2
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

if [ -L "$SUMS_FILE" ] || [ ! -f "$SUMS_FILE" ] || [ ! -r "$SUMS_FILE" ]; then
    echo "launch-kernel: missing or unreadable SHA256SUMS.txt: $SUMS_FILE" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi

verify_sha256 "$SUMS_FILE" "kexec_ram.ko" "$KO_FILE" || exit "$EXIT_MISSING_PAYLOAD"
verify_sha256 "$SUMS_FILE" "$IMAGE_NAME" "$IMG_FILE" || exit "$EXIT_MISSING_PAYLOAD"
if [ "$BOOTMENU_UNIT" = djs1000 ]; then
    for item in loader.abi panel-mute; do
        if [ -L "$APP_DIR/$item" ] || [ ! -f "$APP_DIR/$item" ]; then
            echo "launch-kernel: missing DJS payload: $item" >&2
            exit "$EXIT_MISSING_PAYLOAD"
        fi
        verify_sha256 "$SUMS_FILE" "$item" "$APP_DIR/$item" || exit "$EXIT_MISSING_PAYLOAD"
    done
    if ! check_djs_symbols "$KERNEL_REL" "$APP_DIR/loader.abi"; then
        echo "launch-kernel: DJS release or live kernel symbols disagree with the build" >&2
        exit "$EXIT_UNIT_GUARD"
    fi
fi

case "$FB_TOOL" in
    "$APP_DIR"/*)
        if [ -e "$FB_TOOL" ]; then
            if [ -L "$FB_TOOL" ] || [ ! -f "$FB_TOOL" ]; then
                echo "launch-kernel: invalid fb tool payload: $FB_TOOL" >&2
                exit "$EXIT_MISSING_PAYLOAD"
            fi
            fb_rel=${FB_TOOL#"$APP_DIR"/}
            verify_sha256 "$SUMS_FILE" "$fb_rel" "$FB_TOOL" || exit "$EXIT_MISSING_PAYLOAD"
        fi
        ;;
esac

# 3. Passive watchdog fd check (never opens the device node)
check_watchdog_passive || exit "$EXIT_UNIT_GUARD"

# 4. Preflight-only exit point
if [ "$PREFLIGHT_ONLY" = "1" ]; then
    echo "launch-kernel: preflight OK"
    exit "$EXIT_OK"
fi

# 5. Stage payloads into dedicated 128 MiB tmpfs (never 10 MiB /tmp by default)
if [ -L "$STAGE_DIR" ]; then
    echo "launch-kernel: symlink rejected at stage dir: $STAGE_DIR" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi
if ! mkdir -p "$STAGE_DIR"; then
    echo "launch-kernel: failed to create stage dir: $STAGE_DIR" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

if is_mounted "$STAGE_DIR"; then
    if ! is_tmpfs_mounted "$STAGE_DIR"; then
        echo "launch-kernel: stage dir is mounted non-tmpfs: $STAGE_DIR" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    fi
else
    if ! mount -t tmpfs -o size=128m,mode=0755 tmpfs "$STAGE_DIR"; then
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
    if fb_out=$("$FB_TOOL" --query-paddr --pan-reset); then
        fb_out=$(printf '%s' "$fb_out" | tr -d '\r\n')
        if [ -n "$fb_out" ]; then
            echo "launch-kernel: fb0 pre-handoff: $fb_out"
            case "$fb_out" in
                sp16_fb_paddr=0x[0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F])
                    case " $CMDLINE " in
                        *" sp16_fb_paddr="*)
                            ;;
                        *)
                            if [ -n "$CMDLINE" ]; then
                                CMDLINE="$CMDLINE $fb_out"
                            else
                                # Preserve DTB /chosen/bootargs Core 3 RT isolation when
                                # kexec_ram.ko overrides bootargs to pass sp16_fb_paddr=.
                                CMDLINE="${DEFAULT_BOOTARGS:+$DEFAULT_BOOTARGS }$fb_out"
                            fi
                            ;;
                    esac
                    ;;
            esac
        fi
    fi
fi

# Optionally forward stock eth0 MAC at runtime via fec.macaddr= if not already set
if [ -n "$SYS_NET_ROOT" ]; then
    eth0_addr_file="$SYS_NET_ROOT/eth0/address"
    if [ ! -L "$eth0_addr_file" ] && [ -f "$eth0_addr_file" ] && [ -r "$eth0_addr_file" ]; then
        eth0_mac=$(awk 'NR == 1 { gsub(/[ \t\r\n]/, ""); print tolower($0) }' "$eth0_addr_file" 2>/dev/null || true)
        case "$eth0_mac" in
            [0-9a-f][02468ace]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f]:[0-9a-f][0-9a-f])
                case "$eth0_mac" in
                    00:00:00:00:00:00)
                        eth0_mac=""
                        ;;
                esac
                ;;
            *)
                eth0_mac=""
                ;;
        esac
        if [ -n "$eth0_mac" ]; then
            fec_mac_arg="fec.macaddr=0x$(printf '%s' "$eth0_mac" | sed 's/:/,0x/g')"
            case " $CMDLINE " in
                *" fec.macaddr="*)
                    ;;
                *)
                    if [ -n "$CMDLINE" ]; then
                        CMDLINE="$CMDLINE $fec_mac_arg"
                    else
                        CMDLINE="${DEFAULT_BOOTARGS:+$DEFAULT_BOOTARGS }$fec_mac_arg"
                    fi
                    ;;
            esac
        fi
    fi
fi

# 6. Detach LOG_RUN FDs and close all inherited FDs >= 3 (proc/self/fd + 3..9 fallback)
echo "launch-kernel: staged payloads in $STAGE_DIR; detaching log to $CONSOLE_DEV"
sync
if ( exec >"$CONSOLE_DEV" 2>/dev/null ); then
    exec </dev/null >"$CONSOLE_DEV" 2>&1 || exec </dev/null >/dev/null 2>&1
else
    exec </dev/null >/dev/null 2>&1
fi
if [ -d /proc/self/fd ]; then
    for fd_num in $(ls /proc/self/fd 2>/dev/null || true); do
        case "$fd_num" in
            ""|*[!0-9]*|0|1|2)
                continue
                ;;
            *)
                if (eval "exec ${fd_num}>&-") >/dev/null 2>&1; then
                    eval "exec ${fd_num}>&-" || true
                fi
                ;;
        esac
    done
fi
exec 3>&- 4>&- 5>&- 6>&- 7>&- 8>&- 9>&- || true

# 7a. Request HardMute and wait at least 12 ms before stopping SPI
# consumers. Helper success alone cannot verify physical isolation.
if [ -n "$MUTE_TOOL" ]; then
    check_mute_helper || exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    if ! "$MUTE_FRAME" | "$MUTE_TOOL" "$SUBUCOM_DEV" >/dev/null 2>&1; then
        echo "launch-kernel: mute helper failed, refusing handoff" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    fi
    if ! usleep 15000 2>/dev/null && ! sleep 1; then
        echo "launch-kernel: mute settling delay failed, refusing handoff" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    fi
elif [ -e "$SUBUCOM_DEV" ]; then
    if [ -L "$SUBUCOM_DEV" ]; then
        echo "launch-kernel: symlink rejected at subucom device: $SUBUCOM_DEV" >&2
        exit "$EXIT_UNIT_GUARD"
    fi
    if [ -f "$SUBUCOM_DEV" ] && [ -w "$SUBUCOM_DEV" ]; then
        "$MUTE_FRAME" > "$SUBUCOM_DEV" 2>/dev/null || true
        usleep 15000 2>/dev/null || sleep 1
    elif [ -c "$SUBUCOM_DEV" ]; then
        echo "launch-kernel: skipping raw subucom write on char device $SUBUCOM_DEV (SPI timer off)"
    fi
fi

# Ignore TERM/HUP from parent bootmenu/run.sh exit traps during daemon teardown
trap '' TERM HUP

# Signal bootmenu 1.3.0 background log flusher & USB hot-unplug watcher to stop cleanly
if [ -d "$BOOTMENU_TMP_DIR" ] && [ ! -L "$BOOTMENU_TMP_DIR" ]; then
    touch "$BOOTMENU_TMP_DIR/flush.stop" "$BOOTMENU_TMP_DIR/runner.done" 2>/dev/null || true
fi

# 7b. Graceful daemon shutdown (SIGTERM only for the stock application to prevent mtd12 dump;
#     also stop bootmenu 1.3.0 background daemons so bootmenu.log on USB is closed)
for proc in EP085_Main_R EP113_Main_R bootmenu run.sh launcher.sh httpd nc udhcpc dropbear Xfbdev udevd syslogd klogd; do
    killall -TERM "$proc" 2>/dev/null || true
done
sleep 1
for proc in bootmenu run.sh dropbear Xfbdev udevd; do
    killall -KILL "$proc" 2>/dev/null || true
done

# 7c. Quiesce stock eth0 before kexec handoff
if [ -n "$SYS_NET_ROOT" ] && [ -d "$SYS_NET_ROOT/eth0" ]; then
    ifconfig eth0 down 2>/dev/null || ip link set eth0 down 2>/dev/null || true
fi

# 8. Sync & remount storage read-only BEFORE insmod (fail-closed if mounts unreadable)
sync
if [ ! -r "$PROC_ROOT/mounts" ]; then
    echo "launch-kernel: unreadable $PROC_ROOT/mounts; refusing unsafe launch" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi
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

set -- "$STAGE_DIR/kexec_ram.ko" "image_path=$STAGE_DIR/$IMAGE_NAME" "atags_addr=0"
if [ -n "$CMDLINE" ]; then
    case "$CMDLINE" in
        *" "*|*"	"*)
            set -- "$@" "cmdline=\"$CMDLINE\""
            ;;
        *)
            set -- "$@" "cmdline=$CMDLINE"
            ;;
    esac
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
