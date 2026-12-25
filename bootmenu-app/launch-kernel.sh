#!/bin/sh
# bootmenu-app/launch-kernel.sh -- TORAIZ SP-16 and DJS-1000 Zero-Flash RAM Kexec Launcher
# BusyBox 1.20.2 ash-compatible POSIX shell (LOADER-ABI-CONTRACT.md section 1)
set -u

EXIT_OK=0
EXIT_UNIT_GUARD=1
EXIT_MISSING_PAYLOAD=2
EXIT_RO_REMOUNT_FAIL=3
EXIT_INSMOD_OR_STAGE_FAIL=4

PREFLIGHT_ONLY=0
START_APP=""
BANDS=""

show_help() {
    printf '%s\n' \
        "Usage: launch-kernel.sh [--preflight-only] [--app ID] [--bands] [--help]" \
        "" \
        "Options:" \
        "  --preflight-only   Validate unit, kernel, payloads, SHA-256, and passive" \
        "                     watchdog state without mounting, killing, or insmod." \
        "  --app ID           Start apps/ID of the session folder on Linux 6.12." \
        "  --bands            Show the loader's progress bands when an app starts." \
        "  --help             Show this help message and exit 0."
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --preflight-only)
            PREFLIGHT_ONLY=1
            ;;
        --app)
            shift
            case "${1:-}" in
                ""|*[!a-z0-9_-]*)
                    echo "launch-kernel: --app needs an app id" >&2
                    exit "$EXIT_UNIT_GUARD"
                    ;;
            esac
            if [ "${#1}" -gt 32 ]; then
                echo "launch-kernel: an app id has at most 32 characters" >&2
                exit "$EXIT_UNIT_GUARD"
            fi
            START_APP=$1
            ;;
        --bands)
            BANDS=1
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
STAGE_DIR=${SP16_STAGE_DIR:-/dev/kexec-stage}
PROC_ROOT=${SP16_PROC_ROOT:-/proc}
SYS_CPU_ROOT=${SP16_SYS_CPU_ROOT:-/sys/devices/system/cpu}
SYS_BLOCK_ROOT=${SP16_SYS_BLOCK_ROOT:-/sys/block}
SYS_UBI_ROOT=${SP16_SYS_UBI_ROOT:-/sys/class/ubi}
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
[ "$PROC_ROOT" != "/" ] && PROC_ROOT=${PROC_ROOT%/}
[ "$SYS_CPU_ROOT" != "/" ] && SYS_CPU_ROOT=${SYS_CPU_ROOT%/}
[ "$SYS_BLOCK_ROOT" != "/" ] && SYS_BLOCK_ROOT=${SYS_BLOCK_ROOT%/}
[ "$SYS_UBI_ROOT" != "/" ] && SYS_UBI_ROOT=${SYS_UBI_ROOT%/}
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

# A process that has exited but was not collected yet no longer counts.
process_gone() {
    [ -d "$1" ] || return 0
    pg_stat=$(cat "$1/stat" 2>/dev/null) || pg_stat=
    case "${pg_stat##*) }" in
        [ZX]*) return 0 ;;
    esac
    [ ! -d "$1" ]
}

# Prints the fd directory of a process that has the device open, never opening
# it. Returns 1 when no process has it and 2 when a live one cannot be read.
find_open_fd() {
    fof_unread=
    for fof_dir in "$PROC_ROOT"/[0-9]*; do
        # A file closed during the listing also fails it, so try again.
        for _ in 1 2 3; do
            fof_rc=0
            fof_list=$(ls -l "$fof_dir/fd" 2>/dev/null) || fof_rc=1
            case "$fof_list" in
                *"$1"*)
                    printf '%s\n' "$fof_dir/fd"
                    return 0
                    ;;
            esac
            [ "$fof_rc" -ne 0 ] || break
            ! process_gone "$fof_dir" || { fof_rc=0; break; }
        done
        [ "$fof_rc" -eq 0 ] || fof_unread="$fof_dir/fd"
    done
    [ -n "$fof_unread" ] || return 1
    printf '%s\n' "$fof_unread"
    return 2
}

check_watchdog_passive() {
    cwp_rc=0
    cwp_fd_dir=$(find_open_fd '/dev/watch''dog') || cwp_rc=$?
    case "$cwp_rc" in
        0)
            echo "launch-kernel: ERROR: open watchdog fd detected in $cwp_fd_dir" >&2
            return 1
            ;;
        1)
            return 0
            ;;
    esac
    echo "launch-kernel: ERROR: cannot tell who has the watchdog open: $cwp_fd_dir" >&2
    return 1
}

# Succeeds only when every process could be read, none is the stock application
# and none has the panel open.
stock_stopped() {
    for ss_dir in "$PROC_ROOT"/[0-9]*; do
        ! process_gone "$ss_dir" || continue
        case "$pg_stat" in
            *"(EP085_Main_R)"*|*"(EP113_Main_R)"*) return 1 ;;
            "") return 1 ;;
        esac
    done
    ss_rc=0
    find_open_fd "$SUBUCOM_DEV" >/dev/null || ss_rc=$?
    [ "$ss_rc" -eq 1 ]
}

# Requests HardMute and waits at least 12 ms before anything stops the SPI
# consumers. Helper success alone cannot verify physical isolation.
request_mute() {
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
}

# Fails with 1 for "not mounted" and with 2 when the mounts cannot be read.
is_mounted() {
    im_mp="$1"
    im_mounts="$PROC_ROOT/mounts"
    [ -r "$im_mounts" ] || return 2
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

# Prints the mount point of every mount that can still write to
# storage in the unit or on a stick. Filesystems that live in RAM, on the network
# or never write are left out. Any type not named here counts as storage.
list_writable_storage() {
    [ -r "$PROC_ROOT/mounts" ] || return 1
    awk '
        BEGIN {
            split("rootfs tmpfs ramfs devtmpfs devpts proc sysfs debugfs securityfs " \
                  "configfs usbfs cgroup mqueue fusectl binfmt_misc rpc_pipefs " \
                  "squashfs cramfs romfs iso9660 nfs nfs4 cifs smbfs", names, " ")
            for (i in names) harmless[names[i]] = 1
        }
        NF < 4 { bad = 1; exit }
        $3 in harmless { next }
        {
            rw = ro = 0
            n = split($4, opts, ",")
            for (i = 1; i <= n; i++) {
                if (opts[i] == "rw") rw = 1
                if (opts[i] == "ro") ro = 1
            }
            if (rw || !ro) print $2
        }
        END { exit(bad ? 1 : 0) }
    ' "$PROC_ROOT/mounts"
}

# Both stock systems run from squashfs images in the ubi11:misc volume and open
# those files for writing, so the volume can never be remounted or unmounted.
# Squashfs never writes. This succeeds only for that volume, when every loop
# device in use has its file there and is mounted as squashfs, and no process
# has a file open there.
only_system_images() {
    osi_loops=
    for osi_dir in "$SYS_BLOCK_ROOT"/loop[0-9]*; do
        [ -d "$osi_dir" ] || continue
        osi_size=$(cat "$osi_dir/size" 2>/dev/null) || return 1
        [ "$osi_size" != 0 ] || continue
        osi_file=$(cat "$osi_dir/loop/backing_file" 2>/dev/null) || return 1
        case "$osi_file" in
            "${1%/}"/*) ;;
            *) return 1 ;;
        esac
        osi_loops="$osi_loops ${osi_dir##*/loop}"
    done
    [ -n "$osi_loops" ] || return 1
    awk -v mnt="$1" -v loops="$osi_loops" '
        {
            for (i = 7; i <= NF && $i != "-"; i++) ;
            if (i + 2 > NF) { bad = 1; exit }
            if ($5 == mnt && $(i + 1) == "ubifs" && $(i + 2) == "ubi11:misc") volume = 1
            else if ($5 == mnt) bad = 1
            if ($3 !~ /^7:/) next
            if ($(i + 1) == "squashfs") image[substr($3, 3)] = 1
            else bad = 1
        }
        END {
            n = split(loops, used, " ")
            for (i = 1; i <= n; i++) if (!(used[i] in image)) bad = 1
            exit(volume && !bad ? 0 : 1)
        }
    ' "$PROC_ROOT/self/mountinfo" 2>/dev/null || return 1
    osi_rc=0
    find_open_fd " -> ${1%/}/" >/dev/null || osi_rc=$?
    [ "$osi_rc" -eq 1 ]
}

# A program with one of these devices open can write below the filesystems, or
# make UBI do flash work outside its own threads.
raw_storage_closed() {
    for rsc_dev in /dev/mtd /dev/ubi /dev/loop; do
        rsc_rc=0
        rsc_dir=$(find_open_fd " -> $rsc_dev") || rsc_rc=$?
        [ "$rsc_rc" -ne 1 ] || continue
        echo "launch-kernel: $rsc_dev* is open or cannot be checked: $rsc_dir" >&2
        return 1
    done
}

# Counts the attached UBI devices, not their volumes (ubi7, not ubi7_0).
count_ubi_devices() {
    cud_count=0
    for cud_dir in "$SYS_UBI_ROOT"/ubi[0-9]*; do
        case "${cud_dir##*/}" in
            *_*) continue ;;
        esac
        [ ! -d "$cud_dir" ] || cud_count=$((cud_count + 1))
    done
    [ "$cud_count" -gt 0 ] && echo "$cud_count"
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

# Checks an image as tools/check-board-image.py does. The loader takes the tree
# at the zImage's end, so only that tree's root compatible names the board. A
# board string anywhere else in the image says nothing.
check_board_tree() {
    # The zImage header: magic, start and end, little-endian, at offset 36.
    # Stock's od takes no -t, so its hexdump prints the bytes.
    # shellcheck disable=SC2046 # one argument per byte
    set -- "$1" $(dd if="$1" bs=4 skip=9 count=3 2>/dev/null | hexdump -v -e '1/1 "%u\n"')
    [ $# = 13 ] && [ "$2 $3 $4 $5" = "24 40 111 1" ] || return 1
    zimage=$((${10} + ${11} * 256 + ${12} * 65536 + ${13} * 16777216 - (${6} + ${7} * 256 + ${8} * 65536 + ${9} * 16777216)))
    total=$(wc -c <"$1") || return 1
    [ "$zimage" -ge 48 ] && [ $((total - zimage)) -ge 40 ] && [ $((total - zimage)) -le 1048576 ] || return 1
    tail -c +$((zimage + 1)) "$1" | hexdump -v -e '1/1 "%u\n"' | awk -v board="$BOARD_ID" '
        { b[n++] = $1 + 0 }
        function word(o) { return b[o] * 16777216 + b[o + 1] * 65536 + b[o + 2] * 256 + b[o + 3] }
        function text(o,   s) {
            while (o < n && b[o] != 0) s = s sprintf("%c", b[o++])
            return s
        }
        END {
            # A whole flattened tree: magic, and a size that ends the file.
            if (n < 40 || word(0) != 3490578157 || word(4) != n) exit 1
            p = word(8)
            strings = word(12)
            while (p + 4 <= n) {
                token = word(p)
                p += 4
                if (token == 1) {
                    if (++depth > 1) exit 1
                    while (p < n && b[p] != 0) p++
                    p = int(p / 4 + 1) * 4
                } else if (token == 3) {
                    size = word(p)
                    name = text(strings + word(p + 4))
                    p += 8
                    if (name == "compatible") exit (text(p) == board ? 0 : 1)
                    p += int((size + 3) / 4) * 4
                } else if (token != 4) exit 1
            }
            exit 1
        }
    '
}

# Name the volume and folder that hold the session, as the app start finds them.
app_start_args() {
    session=$(cd -P "${BOOTMENU_STICK:-/nonexistent}" 2>/dev/null && pwd -P) || return 1
    [ -f "$session/apps/$START_APP/app.ini" ] || return 1
    splash=apps/$START_APP/splash.bmp
    [ -f "$session/$splash" ] || splash=""
    awk -v session="$session" -v app="$START_APP" -v splash="$splash" '
        {
            at = $2 == "/" ? "/" : $2 "/"
            # The last mount on a path hides the earlier ones.
            if (index(session "/", at) == 1 && length(at) >= best) {
                best = length(at)
                device = $1
            }
        }
        END {
            if (device ~ /^\/dev\/sd[a-z]1?$/) source = "usb"
            else if (device == "/dev/mmcblk0p1") source = "emmc"
            else exit 1
            folder = substr(session, best + 1)
            if (folder ~ /[^A-Za-z0-9._\/-]/ || folder ~ /\.\./) exit 1
            printf "panic=10 sp16_app=%s sp16_source=%s sp16_folder=%s sp16_contract=0.2", app, source, folder
            if (splash) printf " sp16_splash=%s", splash
            printf "\n"
        }
    ' "$PROC_ROOT/mounts"
}

# 1. Unit & kernel guard (zero disk mutations prior to this check)
RT_BOOTARGS="nohz_full=3 rcu_nocbs=3 irqaffinity=0-2 threadirqs workqueue.unbound_cpus=0-2"
case "${BOOTMENU_UNIT:-}" in
    sp16)
        BOARD_ID=pioneer,toraiz-sp16
        # Match /chosen when adding runtime arguments to an otherwise empty command line.
        DEFAULT_BOOTARGS=$RT_BOOTARGS
        MUTE_FRAME=emit_tx102_mute_frame
        ;;
    djs1000)
        if [ "$SKIP_UNAME_CHECK" != 0 ] ||
           [ -n "${SP16_UNAME_R:-}${SP16_IMAGE_NAME:-}${SP16_FB_TOOL:-}$CMDLINE$MUTE_TOOL" ] ||
           [ -n "${SP16_STAGE_DIR:-}${SP16_PROC_ROOT:-}${SP16_SYS_CPU_ROOT:-}" ] ||
           [ -n "${SP16_SYS_BLOCK_ROOT:-}${SP16_SYS_UBI_ROOT:-}${SP16_BOOTMENU_TMP_DIR:-}${SP16_SYS_NET_ROOT:-}${SP16_CONSOLE_DEV:-}${SP16_SUBUCOM_DEV:-}" ] ||
           [ -n "${SP16_WDT_TIMEOUT_SEC:-}" ] || [ "$RAMOOPS_PROBE" != 0 ] || [ -L "$APP_DIR" ]; then
            echo "launch-kernel: DJS accepts no overrides" >&2
            exit "$EXIT_UNIT_GUARD"
        fi
        APP_DIR="$APP_DIR/djs1000"
        BOARD_ID=pioneer,djs1000
        IMAGE_NAME=zImage-djs1000-dtb
        # The DJS tree has no bootargs. Only an app needs the audio core set aside.
        DEFAULT_BOOTARGS=${START_APP:+$RT_BOOTARGS}
        # Without a helper the launcher skips the request on a real panel device.
        MUTE_TOOL="$APP_DIR/panel-mute"
        MUTE_FRAME=emit_djs_mute_frame
        # The DJS has no reachable console, so a stalled start must reset itself.
        # The watchdog then resets the unit to stock.
        WDT_TIMEOUT_SEC=60
        ;;
    *)
        echo "launch-kernel: unsupported BOOTMENU_UNIT='${BOOTMENU_UNIT:-}' (expected sp16 or djs1000)" >&2
        exit "$EXIT_UNIT_GUARD"
        ;;
esac
if [ -n "$START_APP" ]; then
    case " $CMDLINE " in
        *" sp16_app="*)
            echo "launch-kernel: SP16_CMDLINE already names an app" >&2
            exit "$EXIT_UNIT_GUARD"
            ;;
    esac
    if ! app_args=$(app_start_args); then
        echo "launch-kernel: cannot find apps/$START_APP on the stick or the internal volume" >&2
        exit "$EXIT_MISSING_PAYLOAD"
    fi
    # Linux 6.12 opens the first USB disk, so there must be no other one.
    set -- "$SYS_BLOCK_ROOT"/sd*
    case "$app_args" in
        *" sp16_source=usb "*)
            if [ "$#" -gt 1 ]; then
                echo "launch-kernel: leave only one USB stick in the unit" >&2
                exit "$EXIT_MISSING_PAYLOAD"
            fi
            ;;
    esac
    CMDLINE="${CMDLINE:-$DEFAULT_BOOTARGS} $app_args"
fi
# An app start shows no progress bands, except on a test device or on request.
# The new kernel then keeps the current picture until its own first one.
case "$BANDS $CMDLINE " in
    1*|*" sp16_dev="*) BANDS=1 ;;
    *" sp16_app="*)
        BANDS=0
        case " $CMDLINE " in
            *" imx_ipu_v3.boot_display_hold_ms="*) ;;
            *) CMDLINE="$CMDLINE imx_ipu_v3.boot_display_hold_ms=5000" ;;
        esac
        ;;
    *) BANDS=1 ;;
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

for guard_path in "$APP_DIR" "$STAGE_DIR" "$FB_TOOL" "$CONSOLE_DEV" "$SUBUCOM_DEV" "$PROC_ROOT" "$SYS_CPU_ROOT" "$SYS_BLOCK_ROOT" "$SYS_UBI_ROOT" "$BOOTMENU_TMP_DIR" "$SYS_NET_ROOT"; do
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

if [ "$PREFLIGHT_ONLY" != 1 ]; then
    manifest_before=$(openssl dgst -sha256 "$SUMS_FILE") || exit "$EXIT_MISSING_PAYLOAD"
    [ -n "$manifest_before" ] || exit "$EXIT_MISSING_PAYLOAD"
fi
verify_sha256 "$SUMS_FILE" "kexec_ram.ko" "$KO_FILE" || exit "$EXIT_MISSING_PAYLOAD"
verify_sha256 "$SUMS_FILE" "$IMAGE_NAME" "$IMG_FILE" || exit "$EXIT_MISSING_PAYLOAD"
# The digest cannot tell the boards apart.
if ! check_board_tree "$IMG_FILE"; then
    echo "launch-kernel: $IMAGE_NAME was not built for this unit ($BOARD_ID)" >&2
    exit "$EXIT_MISSING_PAYLOAD"
fi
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
if [ ! -r "$PROC_ROOT/mounts" ]; then
    echo "launch-kernel: unreadable $PROC_ROOT/mounts; refusing unsafe launch" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi
if ! mkdir -p "$STAGE_DIR"; then
    echo "launch-kernel: failed to create stage dir: $STAGE_DIR" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

is_mounted "$STAGE_DIR"
case $? in
    0)
        if ! is_tmpfs_mounted "$STAGE_DIR"; then
            echo "launch-kernel: stage dir is mounted non-tmpfs: $STAGE_DIR" >&2
            exit "$EXIT_INSMOD_OR_STAGE_FAIL"
        fi
        ;;
    1)
        if ! mount -t tmpfs -o size=128m,mode=0755 tmpfs "$STAGE_DIR"; then
            echo "launch-kernel: failed to mount tmpfs at $STAGE_DIR" >&2
            exit "$EXIT_INSMOD_OR_STAGE_FAIL"
        fi
        ;;
    *)
        echo "launch-kernel: cannot tell whether $STAGE_DIR is mounted" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
        ;;
esac

if ! cp "$KO_FILE" "$STAGE_DIR/kexec_ram.ko"; then
    echo "launch-kernel: failed to stage kexec_ram.ko" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi
if ! cp "$IMG_FILE" "$STAGE_DIR/$IMAGE_NAME"; then
    echo "launch-kernel: failed to stage $IMAGE_NAME" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi
sync
# The checks above read the stick. These bytes are the ones that will run.
if ! verify_sha256 "$SUMS_FILE" kexec_ram.ko "$STAGE_DIR/kexec_ram.ko" ||
    ! verify_sha256 "$SUMS_FILE" "$IMAGE_NAME" "$STAGE_DIR/$IMAGE_NAME" ||
    ! check_board_tree "$STAGE_DIR/$IMAGE_NAME" ||
    [ "$(openssl dgst -sha256 "$SUMS_FILE")" != "$manifest_before" ]; then
    echo "launch-kernel: the staged payloads do not match" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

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

# 7a. Mute before the stock software stops
request_mute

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

# The stock application may take a while to exit, and may still talk to the
# panel. Only a request sent once nothing else can send is the last one.
tries=10
until stock_stopped; do
    if [ "$tries" -eq 0 ]; then
        echo "launch-kernel: the stock software still runs or cannot be checked, refusing handoff" >&2
        exit "$EXIT_INSMOD_OR_STAGE_FAIL"
    fi
    tries=$((tries - 1))
    sleep 1
done
request_mute

# 7c. Quiesce stock eth0 before kexec handoff
if [ -n "$SYS_NET_ROOT" ] && [ -d "$SYS_NET_ROOT/eth0" ]; then
    ifconfig eth0 down 2>/dev/null || ip link set eth0 down 2>/dev/null || true
fi

# 8. Make all storage read-only BEFORE insmod (fail-closed if mounts unreadable)
sync
# Both stock kernels have swap support, so the table is always there. Its first
# line is a header.
if ! awk '
    NR == 1 && NF == 5 && $1 == "Filename" && $2 == "Type" && $3 == "Size" &&
        $4 == "Used" && $5 == "Priority" { header = 1; next }
    { bad = 1 }
    END { exit(header && !bad ? 0 : 1) }
' "$PROC_ROOT/swaps" 2>/dev/null; then
    echo "launch-kernel: swap is in use or cannot be checked" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi
if ! writable=$(list_writable_storage); then
    echo "launch-kernel: unreadable $PROC_ROOT/mounts; refusing unsafe launch" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi
cd / 2>/dev/null || true
while read -r mnt; do
    [ -n "$mnt" ] || continue
    if ! mount -o remount,ro "$mnt" 2>/dev/null </dev/null &&
       ! umount "$mnt" 2>/dev/null </dev/null && ! only_system_images "$mnt"; then
        echo "launch-kernel: failed to remount RO or unmount $mnt" >&2
        exit "$EXIT_RO_REMOUNT_FAIL"
    fi
done <<EOF
$writable
EOF
sync
if ! writable=$(list_writable_storage); then
    echo "launch-kernel: unreadable $PROC_ROOT/mounts; refusing unsafe launch" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi
while read -r mnt; do
    [ -n "$mnt" ] || continue
    if ! only_system_images "$mnt"; then
        echo "launch-kernel: mount point still rw after remount,ro: $mnt" >&2
        exit "$EXIT_RO_REMOUNT_FAIL"
    fi
    echo "launch-kernel: $mnt only holds the running system images"
done <<EOF
$writable
EOF

raw_storage_closed || exit "$EXIT_RO_REMOUNT_FAIL"
if ! ubi_devices=$(count_ubi_devices); then
    echo "launch-kernel: no UBI device in $SYS_UBI_ROOT" >&2
    exit "$EXIT_RO_REMOUNT_FAIL"
fi

# 9. Offline secondary CPUs (cpu1..cpu3) & load kexec_ram.ko
for cpu_num in 1 2 3; do
    cpu_online="$SYS_CPU_ROOT/cpu${cpu_num}/online"
    if [ -f "$cpu_online" ] && [ -w "$cpu_online" ]; then
        echo 0 > "$cpu_online" 2>/dev/null || true
    fi
done

set -- "$STAGE_DIR/kexec_ram.ko" "image_path=$STAGE_DIR/$IMAGE_NAME" "atags_addr=0" "ubi_devices=$ubi_devices"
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
if [ "$BANDS" = 0 ]; then
    set -- "$@" "bands=0"
fi
if [ "$RAMOOPS_PROBE" = "1" ]; then
    set -- "$@" "ramoops_probe=1"
fi

if ! insmod "$@"; then
    echo "launch-kernel: insmod kexec_ram.ko failed" >&2
    exit "$EXIT_INSMOD_OR_STAGE_FAIL"
fi

exit "$EXIT_OK"
