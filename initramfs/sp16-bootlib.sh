# initramfs/sp16-bootlib.sh -- helpers for the SP-16 boot contract 0.3 on 6.12
# (command line, app ids, app.ini, paths, bootmenu.next, status JSON).
# POSIX sh (BusyBox ash and dash). Sourced by /etc/sp16-app-init.sh, the HTTP
# status CGI and initramfs/selftest-init612.sh. Defines functions only; no side
# effects when sourced. Nothing here writes outside the paths it is given.

# sp16_cmdline_get CMDLINE KEY -> prints the value of the last KEY=... word.
# Returns 1 when KEY= is not on the command line (an empty value returns 0).
sp16_cmdline_get() {
    cg_line=$1
    cg_key=$2
    cg_found=1
    cg_val=""
    set -f
    for cg_tok in $cg_line; do
        case "$cg_tok" in
            "$cg_key"=*)
                cg_val=${cg_tok#"$cg_key"=}
                cg_found=0
                ;;
        esac
    done
    set +f
    [ "$cg_found" -eq 0 ] || return 1
    printf '%s\n' "$cg_val"
    return 0
}

# sp16_list_has LIST ITEM -> 0 when ITEM is one of the comma-separated LIST.
sp16_list_has() {
    case ",$1," in
        *,"$2",*) return 0 ;;
    esac
    return 1
}

# sp16_valid_id ID -> contract 3: ^[a-z0-9_-]{1,32}$
sp16_valid_id() {
    case "$1" in
        ""|*[!a-z0-9_-]*) return 1 ;;
    esac
    [ "${#1}" -le 32 ]
}

# sp16_valid_relpath PATH -> a path relative to a folder: letters, digits and
# ._/- only, no leading /, no "..", no empty component. Empty is NOT valid here.
sp16_valid_relpath() {
    case "$1" in
        ""|/*|*..*|*//*|*[!A-Za-z0-9._/-]*) return 1 ;;
    esac
    return 0
}

# sp16_valid_folder PATH -> sp16_folder=: empty (stick root) or a relpath.
sp16_valid_folder() {
    [ -z "$1" ] && return 0
    sp16_valid_relpath "${1%/}"
}

# sp16_valid_exe EXE -> contract 4.2: inside the app folder, no leading /, no
# "..". "official" (stock software) cannot run on 6.12.
sp16_valid_exe() {
    [ "$1" = "official" ] && return 1
    sp16_valid_relpath "$1"
}

# sp16_valid_next VALUE -> "menu" or a valid app id (bootmenu.next, 2.3).
sp16_valid_next() {
    [ "$1" = "menu" ] && return 0
    sp16_valid_id "$1"
}

# sp16_read_next FILE -> prints a valid bootmenu.next value from FILE (first
# line, CR and spaces removed, at most 64 bytes) or "menu".
sp16_read_next() {
    rn_v=""
    if [ -f "$1" ] && [ "$(wc -c < "$1" 2>/dev/null || echo 999)" -le 64 ]; then
        rn_v=$(LC_ALL=C sed -n '1{s/\r//g;s/^[[:space:]]*//;s/[[:space:]]*$//;p;}' "$1" 2>/dev/null)
    fi
    if sp16_valid_next "$rn_v"; then
        printf '%s\n' "$rn_v"
    else
        printf 'menu\n'
    fi
}

# sp16_read_req FILE -> prints the valid bootmenu.next value in FILE ("menu"
# or an app id; first line, CR and spaces removed, at most 64 bytes) and
# returns 0; returns 1 with nothing printed for a missing file or anything
# else. Contract 0.3: a deliberate quit (/run/sp16-next = menu), the 6.12
# menu's choice and <session>/k612.menu are read with this, never sourced.
sp16_read_req() {
    [ -f "$1" ] || return 1
    rq_v=$(sp16_read_next "$1")
    rq_raw=""
    if [ "$(wc -c < "$1" 2>/dev/null || echo 999)" -le 64 ]; then
        rq_raw=$(LC_ALL=C sed -n '1{s/\r//g;s/^[[:space:]]*//;s/[[:space:]]*$//;p;}' "$1" 2>/dev/null)
    fi
    [ -n "$rq_raw" ] && [ "$rq_raw" = "$rq_v" ] || return 1
    printf '%s\n' "$rq_v"
}

# sp16_kernel_sig SESSION APP_DIR NORMALIZED_INI -> prints "<sha256> <cmdline=>"
# for the kernel image a boot menu would kexec for this app (contract 6.1 and
# the menu's rule: image= relative to the app folder, else
# <app>/zImage-sp16-dtb, else <session>/kernel/zImage-sp16-dtb), from the
# image's .sha256 file (64 hex digits first). 1 when there is no usable digest.
# Contract 0.3: an app picked in the 6.12 menu starts in place only when this
# equals the booted app's.
sp16_kernel_sig() {
    ks_img=$(sp16_ini_get "$3" image) || ks_img=""
    if [ -n "$ks_img" ]; then
        sp16_valid_relpath "$ks_img" || return 1
        ks_f=$2/$ks_img
    elif [ -f "$2/zImage-sp16-dtb" ]; then
        ks_f=$2/zImage-sp16-dtb
    else
        ks_f=$1/kernel/zImage-sp16-dtb
    fi
    [ -f "$ks_f" ] || return 1
    ks_d=$(LC_ALL=C sed -n '1s/^[[:space:]]*\([0-9a-fA-F]\{64\}\).*/\1/p' "$ks_f.sha256" 2>/dev/null | tr 'A-F' 'a-f')
    [ ${#ks_d} -eq 64 ] || return 1
    ks_c=$(sp16_ini_get "$3" cmdline) || ks_c=""
    printf '%s %s\n' "$ks_d" "$ks_c"
}

# sp16_ini_normalize INI OUT -> contract 4.1. Writes "key<TAB>value" lines to
# OUT (BOM and CR removed, spaces around = removed, comments and blank lines
# dropped, keys that are not [a-z0-9_]+ dropped). Exit status:
#   0 ok, 2 cannot read INI, 3 a value is longer than 255 bytes (the app is
#   skipped, never a cut value; the offending key is printed on stderr).
sp16_ini_normalize() {
    [ -r "$1" ] && [ -f "$1" ] || return 2
    LC_ALL=C awk '
        NR == 1 { sub(/^\357\273\277/, "") }
        {
            gsub(/\r/, "")
            line = $0
            sub(/^[ \t]+/, "", line)
            if (line == "" || substr(line, 1, 1) == "#") next
            eq = index(line, "=")
            if (eq == 0) next
            key = substr(line, 1, eq - 1)
            val = substr(line, eq + 1)
            sub(/[ \t]+$/, "", key)
            sub(/^[ \t]+/, "", val)
            sub(/[ \t]+$/, "", val)
            if (key !~ /^[a-z0-9_]+$/) next
            if (length(val) > 255) { print key > "/dev/stderr"; bad = 1; exit 3 }
            print key "\t" val
        }
        END { if (bad) exit 3 }
    ' "$1" > "$2"
}

# sp16_ini_get NORMALIZED KEY -> prints the last value of KEY; 1 if absent.
sp16_ini_get() {
    LC_ALL=C awk -F '\t' -v k="$2" '
        $1 == k { v = substr($0, length(k) + 2); f = 1 }
        END { if (f) { print v; exit 0 } exit 1 }
    ' "$1"
}

# sp16_ini_all NORMALIZED KEY -> prints every value of KEY, one per line (env).
sp16_ini_all() {
    LC_ALL=C awk -F '\t' -v k="$2" '$1 == k { print substr($0, length(k) + 2) }' "$1"
}

# sp16_subst VALUE STICK APP_DIR -> VALUE with ${STICK} and ${APP_DIR} replaced
# literally (no shell expansion of anything else).
sp16_subst() {
    LC_ALL=C awk -v v="$1" -v s="$2" -v a="$3" 'BEGIN {
        out = ""
        while (1) {
            i = index(v, "${STICK}"); j = index(v, "${APP_DIR}")
            if (i == 0 && j == 0) break
            if (i != 0 && (j == 0 || i < j)) { out = out substr(v, 1, i - 1) s; v = substr(v, i + 8) }
            else { out = out substr(v, 1, j - 1) a; v = substr(v, j + 10) }
        }
        print out v
    }'
}

# sp16_valid_env_name NAME
sp16_valid_env_name() {
    case "$1" in
        ""|[0-9]*|*[!A-Za-z0-9_]*) return 1 ;;
    esac
    return 0
}

# sp16_data_dir SESSION ID DATA_VALUE HAS_DATA_KEY -> prints the data folder
# (absolute), "none" for data=none; returns 1 for an invalid data= value.
# Default data/<id>; like the menu, without data= an existing <id>-data is
# used when data/<id> does not exist.
sp16_data_dir() {
    dd_s=$1; dd_id=$2; dd_v=$3; dd_has=$4
    if [ "$dd_has" = 1 ]; then
        [ "$dd_v" = none ] && { printf 'none\n'; return 0; }
        sp16_valid_relpath "${dd_v%/}" || return 1
        printf '%s/%s\n' "$dd_s" "${dd_v%/}"
        return 0
    fi
    if [ ! -d "$dd_s/data/$dd_id" ] && [ -d "$dd_s/$dd_id-data" ]; then
        printf '%s/%s-data\n' "$dd_s" "$dd_id"
    else
        printf '%s/data/%s\n' "$dd_s" "$dd_id"
    fi
}

# sp16_write_atomic FILE TEXT -> FILE.tmp then rename; 0 on success.
sp16_write_atomic() {
    wa_tmp="$1.tmp"
    if printf '%s\n' "$2" > "$wa_tmp" 2>/dev/null && mv -f "$wa_tmp" "$1" 2>/dev/null; then
        return 0
    fi
    rm -f "$wa_tmp" 2>/dev/null
    return 1
}

# sp16_json_str -> stdin as one JSON string (quotes, backslashes and control
# characters escaped; lines joined with \n).
sp16_json_str() {
    LC_ALL=C awk '
        BEGIN {
            for (i = 1; i < 32; i++) ctl[sprintf("%c", i)] = sprintf("\\u%04x", i)
            ctl["\t"] = "\\t"; ctl["\r"] = "\\r"
            printf "\""
        }
        {
            if (NR > 1) printf "\\n"
            s = $0; out = ""
            for (i = 1; i <= length(s); i++) {
                c = substr(s, i, 1)
                if (c == "\\") out = out "\\\\"
                else if (c == "\"") out = out "\\\""
                else if (c in ctl) out = out ctl[c]
                else if (c == sprintf("%c", 127)) out = out "\\u007f"
                else out = out c
            }
            printf "%s", out
        }
        END { printf "\"" }
    '
}

# sp16_write_status OUT PHASE APP_ID APP_PID [PROC_ROOT] [SYS_ROOT]
# Writes the system status JSON (contract 7.1) atomically to OUT: uptime, load,
# CPU temperature, phase, the app and a kernel log tail.
sp16_write_status() {
    ws_out=$1; ws_phase=$2; ws_app=$3; ws_pid=$4
    ws_proc=${5:-/proc}; ws_sys=${6:-/sys}
    ws_up=$(cut -d' ' -f1 "$ws_proc/uptime" 2>/dev/null)
    ws_load=$(cut -d' ' -f1-3 "$ws_proc/loadavg" 2>/dev/null)
    ws_temp=""
    for ws_z in "$ws_sys"/class/thermal/thermal_zone*/temp; do
        [ -r "$ws_z" ] || continue
        ws_temp=$(cat "$ws_z" 2>/dev/null)
        break
    done
    case "$ws_up" in ""|*[!0-9.]*) ws_up=null ;; esac
    case "$ws_temp" in ""|*[!0-9-]*) ws_temp=null ;; esac
    case "$ws_pid" in ""|*[!0-9]*) ws_pid=null ;; esac
    {
        printf '{"contract":"0.3","kernel":%s,' "$(uname -r 2>/dev/null | sp16_json_str)"
        printf '"uptime_s":%s,"load":%s,' "$ws_up" "$(printf '%s' "$ws_load" | sp16_json_str)"
        printf '"temp_mc":%s,"phase":%s,' "$ws_temp" "$(printf '%s' "$ws_phase" | sp16_json_str)"
        printf '"app":%s,"app_pid":%s,' "$(printf '%s' "$ws_app" | sp16_json_str)" "$ws_pid"
        printf '"dmesg_tail":%s}\n' "$(dmesg 2>/dev/null | tail -n 30 | sp16_json_str)"
    } > "$ws_out.tmp" 2>/dev/null && mv -f "$ws_out.tmp" "$ws_out" 2>/dev/null
}
