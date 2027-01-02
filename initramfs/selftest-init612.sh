#!/bin/sh
# initramfs/selftest-init612.sh -- self-test of the 6.12 app start (boot
# contract 0.2): sp16-bootlib.sh parsers, the whole sp16-app-init.sh flow in
# SP16_SANDBOX_MODE=1 against fake /proc and a fake session folder, and (with a
# host C compiler) sp16-splash and sp16-wdog. Everything runs in a temporary
# folder; nothing in the repository or on the host is changed.
#   sh initramfs/selftest-init612.sh          (dash, bash or BusyBox ash)
# Exit 0 when every check passes.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LIB=$HERE/sp16-bootlib.sh
APPINIT=$HERE/sp16-app-init.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/sp16-selftest.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT INT TERM
PASS=0
FAIL=0
ok() { PASS=$((PASS + 1)); }
bad() { FAIL=$((FAIL + 1)); echo "FAIL: $*"; }
check() {   # check DESCRIPTION EXPECTED ACTUAL
    if [ "$2" = "$3" ]; then ok; else bad "$1: expected [$2] got [$3]"; fi
}
yes_() { if "$@"; then ok; else bad "should pass: $*"; fi; }
no_() { if "$@"; then bad "should fail: $*"; else ok; fi; }

# shellcheck source=sp16-bootlib.sh
. "$LIB"

# ---- command line ------------------------------------------------------------
CL="nohz_full=3 rcu_nocbs=3 panic=10 sp16_ip=192.0.2.7/24 fec.macaddr=0x02,0x00,0x00,0x00,0x00,0x01 sp16_app=demo sp16_source=usb sp16_folder= sp16_contract=0.2 sp16_dev=ssh,http sp16_dev_http_port=8081 maxcpus=1"
check "cmdline app" demo "$(sp16_cmdline_get "$CL" sp16_app)"
check "cmdline empty folder value" "" "$(sp16_cmdline_get "$CL" sp16_folder)"
yes_ sp16_cmdline_get "$CL" sp16_folder
no_ sp16_cmdline_get "$CL" sp16_splash
check "cmdline last wins" b "$(sp16_cmdline_get "x=a y=1 x=b" x)"
check "cmdline no prefix match" "" "$(sp16_cmdline_get "my_sp16_app=z" sp16_app)"
check "cmdline glob chars kept" "a*b" "$(sp16_cmdline_get "k=a*b" k)"
yes_ sp16_list_has ssh,http http
no_ sp16_list_has ssh,https http
no_ sp16_list_has "" ssh

# ---- ids, paths, next ----------------------------------------------------------
for v in demo a 0 my-app_2 abcdefghijklmnopqrstuvwxyz012345; do yes_ sp16_valid_id "$v"; done
for v in "" Demo "a b" a/b ../x abcdefghijklmnopqrstuvwxyz0123456 'a$' 'é'; do no_ sp16_valid_id "$v"; done
for v in splash.bmp apps/demo/s.bmp sp16boot; do yes_ sp16_valid_relpath "$v"; done
for v in "" /abs a/../b .. "a//b" "a b" 'a;b'; do no_ sp16_valid_relpath "$v"; done
yes_ sp16_valid_folder ""
yes_ sp16_valid_folder sp16boot/
no_ sp16_valid_folder /sp16boot
for v in bin/app run.sh app; do yes_ sp16_valid_exe "$v"; done
for v in official /bin/sh ../x bin/../../x ""; do no_ sp16_valid_exe "$v"; done
printf 'menu\r\n' > "$T/n1"; check "next menu with CR" menu "$(sp16_read_next "$T/n1")"
printf ' other_app \n' > "$T/n2"; check "next id trimmed" other_app "$(sp16_read_next "$T/n2")"
printf 'Bad/App\n' > "$T/n3"; check "next invalid -> menu" menu "$(sp16_read_next "$T/n3")"
printf '%070d\n' 1 > "$T/n4"; check "next over 64 bytes -> menu" menu "$(sp16_read_next "$T/n4")"
check "next missing -> menu" menu "$(sp16_read_next "$T/none")"

# ---- app.ini (contract 4.1) ----------------------------------------------------
printf '\357\273\277name = Demo App \r\n# comment\r\n\r\n  exe=bin/demo\r\nkernel=6.12\r\nUnknown=1\r\nnew_key=ignored by us\r\nenv=A=1\r\nenv = B=${STICK}/x\r\nname=Demo 2\r\nno equals line\r\nargs=--a  --b=c\r\n' > "$T/a.ini"
sp16_ini_normalize "$T/a.ini" "$T/a.norm"; check "ini rc" 0 $?
check "ini BOM+spaces, last wins" "Demo 2" "$(sp16_ini_get "$T/a.norm" name)"
check "ini exe" bin/demo "$(sp16_ini_get "$T/a.norm" exe)"
check "ini kernel" 6.12 "$(sp16_ini_get "$T/a.norm" kernel)"
check "ini args" "--a  --b=c" "$(sp16_ini_get "$T/a.norm" args)"
no_ sp16_ini_get "$T/a.norm" Unknown
no_ sp16_ini_get "$T/a.norm" data
check "ini env repeatable" "A=1|B=\${STICK}/x" "$(sp16_ini_all "$T/a.norm" env | tr '\n' '|' | sed 's/|$//')"
check "ini no CR left" 0 "$(grep -c "$(printf '\r')" "$T/a.norm")"
long=$(printf '%0256d' 0)
printf 'name=x\nexe=%s\n' "$long" > "$T/b.ini"
sp16_ini_normalize "$T/b.ini" "$T/b.norm" 2>/dev/null; check "ini 256-byte value -> 3" 3 $?
printf 'name=x\nexe=%s\n' "${long#0}" > "$T/c.ini"
sp16_ini_normalize "$T/c.ini" "$T/c.norm"; check "ini 255-byte value ok" 0 $?
sp16_ini_normalize "$T/missing.ini" "$T/m.norm" 2>/dev/null; check "ini missing -> 2" 2 $?
check "subst" "/s/x:/s/apps/d/y:\$HOME" "$(sp16_subst '${STICK}/x:${APP_DIR}/y:$HOME' /s /s/apps/d)"
yes_ sp16_valid_env_name LD_LIBRARY_PATH
no_ sp16_valid_env_name 1A
no_ sp16_valid_env_name "A-B"

# ---- data folder ------------------------------------------------------------------
mkdir -p "$T/s1/ember-data"
check "data default" "$T/s1/data/demo" "$(sp16_data_dir "$T/s1" demo "" 0)"
check "data <id>-data fallback" "$T/s1/ember-data" "$(sp16_data_dir "$T/s1" ember "" 0)"
mkdir -p "$T/s1/data/ember"
check "data data/<id> wins once it exists" "$T/s1/data/ember" "$(sp16_data_dir "$T/s1" ember "" 0)"
check "data= explicit" "$T/s1/sp16app-data" "$(sp16_data_dir "$T/s1" ember sp16app-data 1)"
check "data=none" none "$(sp16_data_dir "$T/s1" ember none 1)"
no_ sp16_data_dir "$T/s1" ember ../x 1

# ---- JSON ---------------------------------------------------------------------------
check "json escape" '"a\"b\\c\td\nline2"' "$(printf 'a"b\\c\td\nline2' | sp16_json_str)"
mkdir -p "$T/jp" "$T/js/class/thermal/thermal_zone0"
echo "12.34 40.00" > "$T/jp/uptime"; echo "0.10 0.20 0.30 1/50 99" > "$T/jp/loadavg"; echo 45000 > "$T/js/class/thermal/thermal_zone0/temp"
sp16_write_status "$T/st.json" running demo 42 "$T/jp" "$T/js"
if grep -q '"uptime_s":12.34,"load":"0.10 0.20 0.30","temp_mc":45000,"phase":"running","app":"demo","app_pid":42,' "$T/st.json"; then ok; else bad "status json: $(cat "$T/st.json")"; fi
if command -v python3 >/dev/null 2>&1; then
    if python3 -c 'import json,sys; json.load(open(sys.argv[1]))' "$T/st.json" 2>/dev/null; then ok; else bad "status json does not parse"; fi
fi

# ---- the unit's name ------------------------------------------------------------
# unit_of COMPATIBLE: the device tree's list, NUL separated
unit_of() {
    mkdir -p "$T/unit/firmware/devicetree/base"
    printf '%b' "$1" > "$T/unit/firmware/devicetree/base/compatible"
    sp16_unit "$T/unit"
}
check "unit: DJS" djs1000 "$(unit_of 'pioneer,djs1000\0fsl,imx6q\0')"
check "unit: SP-16" sp16 "$(unit_of 'pioneer,toraiz-sp16\0fsl,imx6q\0')"
check "unit: no device tree" sp16 "$(sp16_unit "$T/no-tree")"

# ---- the whole app start in the sandbox ------------------------------------------
# mk_case NAME CMDLINE: fake /proc, run dir and a session folder on "the volume"
mk_case() {
    C=$T/case-$1
    mkdir -p "$C/proc" "$C/sys" "$C/run" "$C/vol/sp16boot/apps/demo" "$C/bin"
    printf '%s\n' "$2" > "$C/proc/cmdline"
    printf 'rootfs / rootfs rw 0 0\n/dev/mmcblk0p1 /mnt/emmc vfat ro 0 0\n' > "$C/proc/mounts"
    echo "5.00 1.00" > "$C/proc/uptime"
    : > "$C/proc/loadavg"; : > "$C/fb0"
    printf '#!/bin/sh\necho "$*" >> "%s/calls.log"\nexit 0\n' "$C" > "$C/bin/shim"
    chmod 755 "$C/bin/shim"
    printf '#!/bin/sh\necho reboot >> "%s/calls.log"\n' "$C" > "$C/bin/reboot"
    chmod 755 "$C/bin/reboot"
    printf '#!/bin/sh\necho "fsync $*" >> "%s/calls.log"\n' "$C" > "$C/bin/fsync"
    chmod 755 "$C/bin/fsync"
}
run_case() {
    env -i PATH="/usr/sbin:/usr/bin:/sbin:/bin" SP16_SANDBOX_MODE=1 SP16_PROC_ROOT="$C/proc" \
        SP16_SYS_ROOT="$C/sys" SP16_RUN_DIR="$C/run" SP16_MNT="$C/vol" SP16_FB_DEV="$C/fb0" \
        SP16_FB_TOOL="$C/bin/shim" SP16_SPLASH_TOOL="$C/bin/shim" SP16_IP_CMD="$C/bin/shim" \
        SP16_DROPBEAR_BIN="$C/bin/shim" SP16_REBOOT_CMD="$C/bin/reboot" \
        SP16_FSYNC_CMD="$C/bin/fsync" ${RUN_EXTRA:-} \
        sh "$APPINIT" > "$C/out.log" 2>&1
    echo $?
}
fb_black() {   # fb_black FILE: 800x480x2 bytes, all zero
    [ "$(wc -c < "$1" | tr -d ' ')" = 768000 ] && [ -z "$(tr -d '\000' < "$1" | head -c 1)" ]
}
BASE="nohz_full=3 rcu_nocbs=3 panic=10 fec.macaddr=0x02,0x00,0x00,0x00,0x00,0x01 sp16_app=demo sp16_source=emmc sp16_folder=sp16boot sp16_contract=0.2"

# 1. happy path: env, args, k612.boots, the app's own next request, restart
mk_case happy "$BASE sp16_splash=apps/demo/splash.bmp sp16_dev=ssh,http"
S=$C/vol/sp16boot
printf 'name=Demo\r\nexe=bin/run.sh\r\nkernel=6.12\r\nargs=one two\r\nenv=GREETING=hi ${STICK}\r\nenv=bad-name=x\r\n' > "$S/apps/demo/app.ini"
mkdir -p "$S/apps/demo/bin"; : > "$S/apps/demo/splash.bmp"
cat > "$S/apps/demo/bin/run.sh" <<'EOF'
#!/bin/sh
{ echo "args=$*"; echo "pwd=$(pwd)"; env | grep -E '^(BOOTMENU_|HOME=|GREETING=)' | sort; } > "$BOOTMENU_STICK/env.out"
sleep 2
echo other_app > "${SP16_TEST_RUN:-/run}/sp16-next"
exit 3
EOF
sed -i.bak "s#\${SP16_TEST_RUN:-/run}#$C/run#" "$S/apps/demo/bin/run.sh" && rm -f "$S/apps/demo/bin/run.sh.bak"
echo 2 > "$S/k612.boots"
mkdir -p "$S/ssh"; echo "ssh-ed25519 AAAATEST k" > "$S/ssh/authorized_keys"
# The app runs for 2 s, so 1 s counts as running well here. The other cases
# keep the real limit: a slow machine can take 1 s to notice a crash.
rc=$(RUN_EXTRA=SP16_APP_GOOD_SEC=1 run_case)
check "happy: exit" 0 "$rc"
check "happy: args" "args=one two" "$(sed -n 1p "$S/env.out")"
check "happy: cwd = app folder" "pwd=$S/apps/demo" "$(sed -n 2p "$S/env.out")"
check "happy: env" "BOOTMENU_APP_DIR=$S/apps/demo|BOOTMENU_APP_ID=demo|BOOTMENU_KERNEL=6.12|BOOTMENU_STICK=$S|BOOTMENU_UNIT=sp16|GREETING=hi $S|HOME=$S/data/demo" \
    "$(sed -n '3,$p' "$S/env.out" | tr '\n' '|' | sed 's/|$//')"
check "happy: data folder made" yes "$([ -d "$S/data/demo" ] && echo yes)"
check "happy: k612.boots reset" 0 "$(cat "$S/k612.boots")"
check "happy: next = the app's request" other_app "$(cat "$S/bootmenu.next")"
check "happy: restart called" reboot "$(grep -x reboot "$C/calls.log")"
check "happy: splash tool called (it releases a held display itself)" yes "$(grep -q -- "--fb $C/fb0 --release $C/sys/module/imx_ipu_v3/parameters/boot_display_hold_ms $S/apps/demo/splash.bmp" "$C/calls.log" && echo yes)"
check "happy: no hold parameter: nothing released" no "$(grep -q 'SP16_K612_DISPLAY' "$C/out.log" && echo yes || echo no)"
check "happy: dropbear started (test device)" yes "$(grep -q -- '-R -s -g -j -k' "$C/calls.log" && echo yes)"
check "happy: no band over the shown splash" no "$(grep -q -- '--band [0-9]' "$C/calls.log" && echo yes || echo no)"
check "happy: rc 3 after GOOD_SEC is no failure: no red band" no "$(grep -q -- '--band err' "$C/calls.log" && echo yes || echo no)"
check "happy: normal finish: fb0 black (a KMS exit must not show the splash again)" yes "$(fb_black "$C/fb0" && echo yes)"
check "happy: the splash is not cleared before the app" no "$(grep -q 'fb0 black (progress' "$C/out.log" && echo yes || echo no)"
check "happy: bad env name ignored" yes "$(grep -q 'env line ignored: bad-name=x' "$C/run/sp16-app.log" && echo yes)"
check "happy: session log" yes "$(grep -q SP16_K612_APP_EXIT "$S/k612-init.log" && echo yes)"
check "happy: no address in the session log" no "$(grep -q '192\.0\.2\|SP16_NET_UP' "$S/k612-init.log" && echo yes || echo no)"
check "happy: http cgi staged" yes "$([ -x "$C/run/www/cgi-bin/status" ] && echo yes)"
check "happy: no tmp files left" "" "$(find "$C/vol" -name '*.tmp')"
check "happy: sysrq b written (fake /proc)" b "$(cat "$C/proc/sysrq-trigger" 2>/dev/null)"
check "happy: cache flush before the restart" "fsync $C/vol|reboot" "$(grep -E '^(fsync|reboot)' "$C/calls.log" | tr '\n' '|' | sed 's/|$//')"
check "happy: the app start does not wait for the network (background job logged before APP_START)" yes \
    "$(awk '/SP16_K612_NET_BG/ { b = NR } /SP16_K612_APP_START/ { a = NR } END { print (b && a && b < a) ? "yes" : "no" }' "$C/out.log")"
check "happy: session ssh keys added after dropbear (same background job)" yes \
    "$(awk '/SP16_K612_SSH:/ { d = NR } /session ssh keys added|the session.s ssh keys|no ssh\/authorized_keys/ { k = NR } END { print (d && k && d < k) ? "yes" : "no" }' "$C/out.log")"
for m in SP16_K612_INIT SP16_K612_APPINI SP16_K612_APP_START SP16_K612_BOOTS_RESET SP16_K612_APP_EXIT SP16_K612_NEXT SP16_K612_RESTART SP16_K612_SYSRQ_B SP16_K612_REBOOT_F; do
    grep -q "$m" "$C/out.log" && ok || bad "happy: marker $m missing"
done

# 1b. the app is told which unit it runs on
for unit in "djs1000 pioneer,djs1000" "sp16 pioneer,toraiz-sp16"; do
    name=${unit% *}
    mk_case "unit-$name" "$BASE"
    S=$C/vol/sp16boot
    mkdir -p "$C/sys/firmware/devicetree/base"
    printf '%s\0fsl,imx6q\0' "${unit#* }" > "$C/sys/firmware/devicetree/base/compatible"
    printf 'name=D\nexe=go.sh\nkernel=6.12\n' > "$S/apps/demo/app.ini"
    printf 'echo "$BOOTMENU_UNIT" > "$BOOTMENU_STICK/unit.out"\n' > "$S/apps/demo/go.sh"
    rc=$(run_case)
    check "unit-$name: exit" 0 "$rc"
    check "unit-$name: BOOTMENU_UNIT" "$name" "$(cat "$S/unit.out" 2>/dev/null)"
done

# 2. quick crash: k612.boots untouched, next = menu, no bands without sp16_dev
mk_case crash "$BASE"
S=$C/vol/sp16boot
printf 'name=Demo\nexe=crash\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf '#!/bin/sh\nexit 1\n' > "$S/apps/demo/crash"; chmod 755 "$S/apps/demo/crash"
echo 2 > "$S/k612.boots"
rc=$(run_case)
check "crash: exit" 0 "$rc"
check "crash: k612.boots kept" 2 "$(cat "$S/k612.boots")"
check "crash: next" menu "$(cat "$S/bootmenu.next")"
check "crash: no bands, no dropbear without sp16_dev" no "$(grep -q -- '--band\|-R -s' "$C/calls.log" && echo yes || echo no)"
check "crash: counted as a failure" yes "$(grep -q SP16_K612_APP_FAILED "$C/out.log" && echo yes)"
check "crash: fb0 untouched (nothing was painted)" 0 "$(wc -c < "$C/fb0" | tr -d ' ')"

# 2b. test device without a splash: the progress bands are painted
mk_case devband "$BASE sp16_dev=http"
S=$C/vol/sp16boot
printf 'name=Demo\nexe=crash\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf '#!/bin/sh\nexit 1\n' > "$S/apps/demo/crash"; chmod 755 "$S/apps/demo/crash"
rc=$(run_case)
check "devband: exit" 0 "$rc"
check "devband: bands on a test device" yes "$(grep -q -- '--band 4' "$C/calls.log" && echo yes)"
check "devband: bands cleared before the app" yes "$(grep -q 'SP16_K612_SCREEN: fb0 black (progress bands' "$C/out.log" && echo yes)"
check "devband: an early crash shows the red band" yes "$(grep -q -- '--band err' "$C/calls.log" && echo yes)"

# 2b2. the kernel holds the boot display (kernel/patches/0090), no splash: the
# init releases it at once (before any band); with a splash that the tool
# could not show, it is released after the splash step
mk_case hold "$BASE sp16_dev=http"
S=$C/vol/sp16boot
HP=$C/sys/module/imx_ipu_v3/parameters/boot_display_hold_ms
mkdir -p "$(dirname "$HP")"; echo 4000 > "$HP"
printf 'name=Demo\nexe=crash\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf '#!/bin/sh\nexit 1\n' > "$S/apps/demo/crash"; chmod 755 "$S/apps/demo/crash"
rc=$(run_case)
check "hold: exit" 0 "$rc"
check "hold: released (0 written)" 0 "$(cat "$HP")"
check "hold: released before the first band" "SP16_K612_DISPLAY" "$(grep -o 'SP16_K612_DISPLAY\|SP16_K612_MOUNT' "$C/out.log" | head -1)"
check "hold: reason logged" yes "$(grep -q 'boot display released (no splash)' "$C/out.log" && echo yes)"
mk_case holdsplash "$BASE sp16_splash=apps/demo/missing.bmp"
S=$C/vol/sp16boot
HP=$C/sys/module/imx_ipu_v3/parameters/boot_display_hold_ms
mkdir -p "$(dirname "$HP")"; echo 4000 > "$HP"
printf 'name=Demo\nexe=crash\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf '#!/bin/sh\nexit 1\n' > "$S/apps/demo/crash"; chmod 755 "$S/apps/demo/crash"
rc=$(run_case)
check "holdsplash: exit" 0 "$rc"
check "holdsplash: released after the splash step" yes "$(grep -q 'boot display released (after the splash step)' "$C/out.log" && echo yes)"
check "holdsplash: released only once" 1 "$(grep -c 'SP16_K612_DISPLAY' "$C/out.log")"

# 2c. test device, no splash, a normal quit (SHIFT + BACK): bands cleared before
# the app, no band after it, fb0 black at the restart
mk_case devquiet "$BASE sp16_dev=ssh"
S=$C/vol/sp16boot
printf 'name=Demo\nexe=quit\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf '#!/bin/sh\nexit 0\n' > "$S/apps/demo/quit"; chmod 755 "$S/apps/demo/quit"
rc=$(run_case)
check "devquiet: exit" 0 "$rc"
# band 5 (ssh up) is not painted: the network runs in the background and the
# app may already own the screen (a band on fb0 comes back when a KMS app exits)
check "devquiet: progress band 4 only while starting (no band from the background network)" "4" "$(sed -n 's/^--band \([0-9a-z]*\) .*/\1/p' "$C/calls.log" | tr '\n' '|' | sed 's/|$//')"
check "devquiet: no red band after a normal quit" no "$(grep -q -- '--band err' "$C/calls.log" && echo yes || echo no)"
check "devquiet: fb0 black" yes "$(fb_black "$C/fb0" && echo yes)"
check "devquiet: not a failure" no "$(grep -q SP16_K612_APP_FAILED "$C/out.log" && echo yes || echo no)"

# 3. refusals: each ends in bootmenu.next = menu and the restart, no app run
refuse() {   # refuse NAME CMDLINE INI [EXE_NAME]
    mk_case "$1" "$2"
    S=$C/vol/sp16boot
    printf '%b' "$3" > "$S/apps/demo/app.ini"
    printf '#!/bin/sh\ntouch "$BOOTMENU_STICK/RAN"\n' > "$S/apps/demo/${4:-app}"
    chmod 755 "$S/apps/demo/${4:-app}"
    rc=$(run_case)
    check "$1: exit" 0 "$rc"
    check "$1: next" menu "$(cat "$S/bootmenu.next" 2>/dev/null)"
    check "$1: app not run" no "$([ -e "$S/RAN" ] && echo yes || echo no)"
    check "$1: restart" reboot "$(grep -x reboot "$C/calls.log")"
}
refuse kernel-stock "$BASE" 'name=D\nexe=app\nkernel=stock\n'
refuse no-kernel "$BASE" 'name=D\nexe=app\n'
refuse exe-dotdot "$BASE" 'name=D\nexe=../demo/app\nkernel=6.12\n'
refuse exe-abs "$BASE" 'name=D\nexe=/bin/sh\nkernel=6.12\n'
refuse exe-missing "$BASE" 'name=D\nexe=nothere\nkernel=6.12\n'
refuse long-value "$BASE" "name=D\nexe=app\nkernel=6.12\ndescription=$(printf '%0300d' 0)\n"
refuse no-name "$BASE" 'exe=app\nkernel=6.12\n'
refuse data-dotdot "$BASE" 'name=D\nexe=app\nkernel=6.12\ndata=../x\n'
refuse bad-id "$(echo "$BASE" | sed 's/sp16_app=demo/sp16_app=..\/demo/')" 'name=D\nexe=app\nkernel=6.12\n'
refuse dev-refused "$BASE sp16_dev=http" 'name=D\nexe=app\nkernel=stock\n'
check "dev-refused: a refusal shows the red band" yes "$(grep -q -- '--band err' "$C/calls.log" && echo yes)"
check "dev-refused: fb0 not blacked" no "$(grep -q 'SP16_K612_SCREEN' "$C/out.log" && echo yes || echo no)"
refuse other-app "$(echo "$BASE" | sed 's/sp16_app=demo/sp16_app=nothere/')" 'name=D\nexe=app\nkernel=6.12\n'

# 4. bad folder / source: nothing is written anywhere
mk_case bad-folder "$(echo "$BASE" | sed 's#sp16_folder=sp16boot#sp16_folder=../etc#')"
rc=$(run_case)
check "bad-folder: exit" 0 "$rc"
check "bad-folder: nothing written" "" "$(find "$C/vol" -type f)"
mk_case bad-source "$(echo "$BASE" | sed 's#sp16_source=emmc#sp16_source=nand#')"
rc=$(run_case)
check "bad-source: nothing written" "" "$(find "$C/vol" -type f)"

# 4b. a failed start before the network on a test device with ssh: the hold
# starts the network (dropbear paints the green band 5 on the same rows), then
# the red band must be the last one painted
mk_case nomount "$(echo "$BASE" | sed 's#sp16_folder=sp16boot#sp16_folder=nothere#') sp16_dev=ssh"
rc=$(run_case)
check "nomount: exit" 0 "$rc"
check "nomount: dropbear started for the hold" yes "$(grep -q -- '-R -s -g -j -k' "$C/calls.log" && echo yes)"
check "nomount: the last band is the red one" err "$(sed -n 's/^--band \([0-9a-z]*\) .*/\1/p' "$C/calls.log" | tail -n 1)"

# 5. data=none and the <id>-data fallback, .sh run with /bin/sh (no x bit needed)
mk_case data "$BASE"
S=$C/vol/sp16boot
printf 'name=D\nexe=go.sh\nkernel=6.12\n' > "$S/apps/demo/app.ini"
printf 'echo "$HOME" > "$BOOTMENU_STICK/home.out"\n' > "$S/apps/demo/go.sh"
mkdir -p "$S/demo-data"
rc=$(run_case)
check "data: <id>-data used" "$S/demo-data" "$(cat "$S/home.out" 2>/dev/null)"

# 6. a flash volume mounted read-write before the start: refused before any mount
mk_case zf "$BASE"
printf '/dev/mtdblock3 /x jffs2 rw 0 0\n' >> "$C/proc/mounts"
printf 'name=D\nexe=app\nkernel=6.12\n' > "$C/vol/sp16boot/apps/demo/app.ini"
rc=$(run_case)
check "zero-flash: refused" yes "$(grep -q SP16_ZERO_FLASH_VIOLATION "$C/out.log" && echo yes)"
check "zero-flash: nothing written" "" "$(find "$C/vol" -type f ! -name app.ini)"

# ---- C tools (host build) ----------------------------------------------------------------
CC=${CC:-cc}
if command -v "$CC" >/dev/null 2>&1; then
    "$CC" -std=c99 -Wall -Wextra -Werror -O2 "$HERE/splash/sp16-splash.c" -o "$T/splash" || bad "splash: compile"
    "$CC" -std=c99 -Wall -Wextra -Werror -O2 "$HERE/sp16_wdog/sp16-wdog.c" -o "$T/wdog" || bad "wdog: compile"
    if [ -x "$T/splash" ] && command -v python3 >/dev/null 2>&1; then
        # 4x2 bottom-up 24-bit BMP: top row red, green; bottom row blue, white
        python3 - "$T/t24.bmp" "$T/t32td.bmp" <<'PY'
import struct, sys
def bmp(path, bpp, top_down):
    w, h = 4, 2
    rows = {0: [(255,0,0),(0,255,0),(0,0,0),(0,0,0)], 1: [(0,0,255),(255,255,255),(0,0,0),(0,0,0)]}
    rb = ((w * bpp + 31) // 32) * 4
    order = [0, 1] if top_down else [1, 0]
    px = b""
    for r in order:
        line = b"".join(bytes([b, g, rr]) + (b"\0" if bpp == 32 else b"") for rr, g, b in rows[r])
        px += line + b"\0" * (rb - len(line))
    hdr = struct.pack("<IiiHHIIiiII", 40, w, -h if top_down else h, 1, bpp, 0, len(px), 2835, 2835, 0, 0)
    open(path, "wb").write(b"BM" + struct.pack("<IHHI", 14 + 40 + len(px), 0, 0, 54) + hdr + px)
bmp(sys.argv[1], 24, False)
bmp(sys.argv[2], 32, True)
PY
        : > "$T/fb16"
        "$T/splash" --fb "$T/fb16" --geometry 8x4x16 "$T/t24.bmp" > /dev/null || bad "splash: 24-bit run"
        # centred at x=2,y=1: row 1 = red green, row 2 = blue white (RGB565, little endian)
        check "splash: rgb565 row1" "0000000000f8e007" "$(od -An -tx1 -j 16 -N 8 "$T/fb16" | tr -d ' \n')"
        check "splash: rgb565 row2" "000000001f00ffff" "$(od -An -tx1 -j 32 -N 8 "$T/fb16" | tr -d ' \n')"
        check "splash: rest black" 0 "$(od -An -tx1 -N 16 "$T/fb16" | tr -d ' 0\n' | wc -c | tr -d ' ')"
        : > "$T/fb32"
        "$T/splash" --fb "$T/fb32" --geometry 4x2x32 "$T/t32td.bmp" > /dev/null || bad "splash: 32-bit top-down run"
        check "splash: xrgb8888 top-down" "0000ff0000ff0000" "$(od -An -tx1 -N 8 "$T/fb32" | tr -d ' \n')"
        printf 'BMxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx' > "$T/junk.bmp"
        "$T/splash" --fb "$T/fb32" --geometry 4x2x32 "$T/junk.bmp" > /dev/null 2>&1; check "splash: junk refused" 1 $?
        echo 4000 > "$T/hold"
        "$T/splash" --fb "$T/fb16" --geometry 8x4x16 --release "$T/hold" "$T/t24.bmp" > /dev/null || bad "splash: run with --release"
        check "splash: --release writes 0" 0 "$(cat "$T/hold")"
        echo 4000 > "$T/hold"
        "$T/splash" --fb "$T/fb32" --geometry 4x2x32 --release "$T/hold" "$T/junk.bmp" > /dev/null 2>&1
        check "splash: a bad BMP still releases the display" 0 "$(cat "$T/hold")"
        rm -f "$T/nofb"
        "$T/splash" --fb "$T/nofb" --release "$T/hold" --wait-ms 50 "$T/t24.bmp" > /dev/null 2>&1
        check "splash: no fb after the wait: fb error" 3 $?
    fi
    if [ -x "$T/wdog" ]; then
        : > "$T/wd"
        "$T/wdog" --dev "$T/wd" --interval 1 --pidfile "$T/wd.pid" --ackfile "$T/wd.ack" --foreground > "$T/wd.out" 2>&1 &
        wp=$!
        sleep 2
        kill -TERM "$wp" 2>/dev/null; sleep 1
        check "wdog: ignores SIGTERM" yes "$(kill -0 "$wp" 2>/dev/null && echo yes)"
        check "wdog: pidfile" "$wp" "$(cat "$T/wd.pid" 2>/dev/null)"
        check "wdog: fed (plain-file fallback)" yes "$([ "$(wc -c < "$T/wd")" -ge 2 ] && echo yes)"
        check "wdog: never wrote V" 0 "$(tr -cd 'V' < "$T/wd" | wc -c | tr -d ' ')"
        kill -USR1 "$wp"; sleep 1
        check "wdog: restart path" yes "$(grep -q SP16_WDOG_RESTART "$T/wd.out" && echo yes)"
        check "wdog: ack written (plain file: the ioctl error)" yes "$(grep -qE '^(timeout|error) [0-9]+$' "$T/wd.ack" 2>/dev/null && echo yes)"
        kill -KILL "$wp" 2>/dev/null; wait "$wp" 2>/dev/null
        : > "$T/flushme"
        "$T/wdog" --flush "$T/flushme" 2>/dev/null; check "wdog: --flush ok" 0 $?
        "$T/wdog" --flush "$T/nothere" 2>/dev/null; check "wdog: --flush missing -> 1" 1 $?

        # the restart order with a running keeper (sandbox, real sequence,
        # 1 s steps): deadline before sync/read-only, cache flush, keeper
        # 1 s (USR1) before sysrq b, reboot -f last
        mk_case order "$BASE"
        printf 'name=D\nexe=app\nkernel=6.12\n' > "$C/vol/sp16boot/apps/demo/app.ini"
        printf '#!/bin/sh\nexit 0\n' > "$C/vol/sp16boot/apps/demo/app"; chmod 755 "$C/vol/sp16boot/apps/demo/app"
        : > "$C/wd"
        "$T/wdog" --dev "$C/wd" --interval 1 --pidfile "$C/run/sp16-wdog.pid" \
            --ackfile "$C/run/sp16-wdog.ack" --foreground > "$C/wd.out" 2>&1 &
        wp=$!
        i=0; while [ $i -lt 50 ] && [ ! -s "$C/run/sp16-wdog.pid" ]; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
        rc=$(RUN_EXTRA=SP16_RESTART_STEP_SEC=1 run_case)
        sleep 1
        check "order: exit" 0 "$rc"
        # line number of the first line matching $1 in $2 (0 = none)
        ln_of() { grep -n -- "$1" "$2" 2>/dev/null | head -n 1 | cut -d: -f1 | grep . || echo 0; }
        o_dl=$(ln_of SP16_K612_DEADLINE "$C/out.log")
        o_nx=$(ln_of SP16_K612_NEXT "$C/out.log")
        o_ro=$(ln_of "would remount" "$C/out.log")
        o_fl=$(ln_of "write cache flushed" "$C/out.log")
        o_rs=$(ln_of "SP16_K612_RESTART: watchdog reset (keeper $wp" "$C/out.log")
        o_sb=$(ln_of SP16_K612_SYSRQ_B "$C/out.log")
        o_rf=$(ln_of SP16_K612_REBOOT_F "$C/out.log")
        check "order: deadline, next, read-only, flush, keeper 1 s, sysrq b, reboot -f" yes \
            "$([ "$o_dl" -gt 0 ] && [ "$o_dl" -lt "$o_nx" ] && [ "$o_nx" -lt "$o_ro" ] && [ "$o_ro" -lt "$o_fl" ] \
                && [ "$o_fl" -lt "$o_rs" ] && [ "$o_rs" -lt "$o_sb" ] && [ "$o_sb" -lt "$o_rf" ] && echo yes)"
        check "order: keeper got the deadline before the restart" yes \
            "$([ "$(ln_of SP16_WDOG_DEADLINE "$C/wd.out")" -gt 0 ] && [ "$(ln_of SP16_WDOG_DEADLINE "$C/wd.out")" -lt "$(ln_of SP16_WDOG_RESTART "$C/wd.out")" ] && echo yes)"
        check "order: keeper answered before sysrq b" yes "$([ -s "$C/run/sp16-wdog.ack" ] && grep -q "keeper answer '[a-z]" "$C/out.log" && echo yes)"
        check "order: sysrq b written" b "$(cat "$C/proc/sysrq-trigger" 2>/dev/null)"
        check "order: flush, then reboot -f" "fsync $C/vol|reboot" "$(grep -E '^(fsync|reboot)' "$C/calls.log" | tr '\n' '|' | sed 's/|$//')"
        check "order: keeper stopped feeding" yes "$(s1=$(wc -c < "$C/wd"); sleep 2; [ "$(wc -c < "$C/wd")" = "$s1" ] && echo yes)"
        kill -KILL "$wp" 2>/dev/null; wait "$wp" 2>/dev/null

        # CPU watch: every CPU's heartbeat keeps the feeding going ...
        : > "$T/wc"
        "$T/wdog" --dev "$T/wc" --interval 1 --pidfile "$T/wc.pid" --ackfile "$T/wc.ack" \
            --foreground --cpu-stale 3 > "$T/wc.out" 2>&1 &
        wp=$!
        sleep 5
        check "cpu watch: started" yes "$(grep -q 'cpu watch [1-9]' "$T/wc.out" && echo yes)"
        check "cpu watch: healthy CPUs keep it fed" no "$(grep -q SP16_WDOG_CPU_SILENT "$T/wc.out" && echo yes || echo no)"
        check "cpu watch: still feeding" yes "$(s1=$(wc -c < "$T/wc"); sleep 2; [ "$(wc -c < "$T/wc")" -gt "$s1" ] && echo yes)"
        kill -KILL "$wp" 2>/dev/null; wait "$wp" 2>/dev/null
        # ... and one silent CPU (a CPU hung in the kernel) stops it for good
        : > "$T/wf"
        "$T/wdog" --dev "$T/wf" --interval 1 --pidfile "$T/wf.pid" --ackfile "$T/wf.ack" \
            --foreground --cpu-stale 3 --test-freeze-cpu 0 > "$T/wf.out" 2>&1 &
        wp=$!
        sleep 7
        check "cpu watch: silent cpu 0 reported" yes "$(grep -q 'SP16_WDOG_CPU_SILENT: cpu 0' "$T/wf.out" && echo yes)"
        check "cpu watch: feeding stopped" yes "$(s1=$(wc -c < "$T/wf"); sleep 3; [ "$(wc -c < "$T/wf")" = "$s1" ] && echo yes)"
        kill -USR1 "$wp"; sleep 1
        check "cpu watch: restart (USR1) still answered" yes "$(grep -q SP16_WDOG_RESTART "$T/wf.out" && echo yes)"
        kill -KILL "$wp" 2>/dev/null; wait "$wp" 2>/dev/null

        # a thread that never dies (as a GPU / DRM teardown stuck in the
        # kernel after kill -9): the main thread is gone (zombie leader), a
        # second thread lives on. PID 1 must not block in wait(): deadline
        # first, give up after SP16_APP_EXIT_SEC, then the normal restart.
        if "$CC" -std=c99 -Wall -O2 -pthread -x c - -o "$T/zleader" 2>/dev/null <<'CEOF'
#include <pthread.h>
#include <unistd.h>
static void *forever(void *a) { (void)a; for (;;) pause(); return 0; }
int main(void) { pthread_t t; pthread_create(&t, 0, forever, 0); sleep(1); pthread_exit(0); }
CEOF
        then
            mk_case stuck "$BASE"
            printf 'name=D\nexe=app\nkernel=6.12\n' > "$C/vol/sp16boot/apps/demo/app.ini"
            cp "$T/zleader" "$C/vol/sp16boot/apps/demo/app"
            : > "$C/wd"
            "$T/wdog" --dev "$C/wd" --interval 1 --pidfile "$C/run/sp16-wdog.pid" \
                --ackfile "$C/run/sp16-wdog.ack" --foreground > "$C/wd.out" 2>&1 &
            wp=$!
            i=0; while [ $i -lt 50 ] && [ ! -s "$C/run/sp16-wdog.pid" ]; do sleep 0.1 2>/dev/null || sleep 1; i=$((i + 1)); done
            rc=$(RUN_EXTRA="SP16_RESTART_STEP_SEC=1 SP16_APP_EXIT_SEC=2" run_case)
            check "stuck: init finished (did not hang in wait)" 0 "$rc"
            s_dl=$(ln_of SP16_K612_DEADLINE "$C/out.log")
            s_st=$(ln_of SP16_K612_APP_STUCK "$C/out.log")
            s_ex=$(ln_of "SP16_K612_APP_EXIT: rc stuck" "$C/out.log")
            s_rs=$(ln_of SP16_K612_RESTART "$C/out.log")
            check "stuck: deadline, stuck, exit, restart in order" yes \
                "$([ "$s_dl" -gt 0 ] && [ "$s_dl" -lt "$s_st" ] && [ "$s_st" -lt "$s_ex" ] && [ "$s_ex" -lt "$s_rs" ] && echo yes)"
            check "stuck: the live thread logged" yes "$(grep -q 'SP16_K612_STUCK_THREAD: tid' "$C/out.log" && echo yes)"
            check "stuck: next written" menu "$(cat "$C/vol/sp16boot/bootmenu.next" 2>/dev/null)"
            check "stuck: keeper got the deadline" yes "$(grep -q SP16_WDOG_DEADLINE "$C/wd.out" && echo yes)"
            kill -KILL "$wp" 2>/dev/null; wait "$wp" 2>/dev/null
            pkill -KILL -f "$C/vol/sp16boot/apps/demo/app" 2>/dev/null
        else
            echo "note: no pthread host build: stuck-thread case skipped"
        fi
    fi
else
    echo "note: no C compiler ($CC): sp16-splash / sp16-wdog checks skipped"
fi

# the udhcpc event script: its first deconfig keeps the init's early address
# (sp16_ip= on eth0 before the app), flushes anything else; bound replaces it
U=$(mktemp -d)
printf '#!/bin/sh\necho "ip $*" >> "$U_LOG"\n[ "$1 $2 $3" = "-4 addr show" ] && cat "$U_SHOW" 2>/dev/null\nexit 0\n' > "$U/ip"
chmod 755 "$U/ip"
udh() { env U_LOG="$U/log" U_SHOW="$U/show" SP16_IP_CMD="$U/ip" interface=eth0 "$@" sh "$HERE/sp16-udhcpc.sh" deconfig > /dev/null 2>&1; }
echo "    inet 192.0.2.7/24 brd 192.0.2.255 scope global eth0" > "$U/show"
: > "$U/log"; udh SP16_EARLY_CIDR=192.0.2.7/24
check "udhcpc deconfig: the early address is kept (no flush)" no "$(grep -q 'addr flush' "$U/log" && echo yes || echo no)"
: > "$U/log"; udh SP16_EARLY_CIDR=198.51.100.9/24
check "udhcpc deconfig: another address is flushed" yes "$(grep -q 'addr flush dev eth0' "$U/log" && echo yes || echo no)"
: > "$U/log"; udh SP16_EARLY_CIDR=
check "udhcpc deconfig: no early address: flushed as before" yes "$(grep -q 'addr flush dev eth0' "$U/log" && echo yes || echo no)"
: > "$U/log"; env U_LOG="$U/log" SP16_IP_CMD="$U/ip" interface=eth0 ip=192.0.2.8 mask=24 SP16_EARLY_CIDR=192.0.2.7/24 sh "$HERE/sp16-udhcpc.sh" bound > /dev/null 2>&1
check "udhcpc bound: the lease replaces the early address" "ip addr flush dev eth0|ip addr add 192.0.2.8/24 dev eth0" "$(head -n 2 "$U/log" | tr '\n' '|' | sed 's/|$//')"
rm -r "$U"

echo "selftest-init612: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
