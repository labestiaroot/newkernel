#!/bin/sh
# [bootorder] Tests for the session order in boot/autoexec.sh (BOOT_SPEC 2.4: the eMMC install first, then the stick)
# against a fake /proc, a fake eMMC and a fake runner. Nothing real is touched. Run by tools/boot612_test.sh under
# BusyBox ash and dash.   usage: bootorder_test.sh <autoexec.sh> <scratch>
A=$1; W=$2
[ -f "$A" ] && [ -n "$W" ] || { echo "usage: $0 autoexec.sh scratch" >&2; exit 2; }
rm -rf "$W"; mkdir -p "$W"; W=$(cd "$W" && pwd)
PASS=0; FAILS=0
check() { if eval "$2"; then PASS=$((PASS+1)); else FAILS=$((FAILS+1)); echo "FAIL: $1"; sed 's/^/    log: /' "$F/bootmenu.log" 2>/dev/null; fi; }
P=$W/proc; EM=$W/emmc; T=$W/tmp; F=$W/stick; IMG=$W/img; S=$T/bootmenu
KEEP=""   # helper processes to stop at the end of each case

# the image: the real autoexec.sh, a fake menu program and a fake runner that only records its start
mkdir -p "$IMG"; cp "$A" "$IMG/autoexec.sh"
echo menu > "$IMG/ember16boot"; echo ctl > "$IMG/ctl.sh"; echo l > "$IMG/launch612.sh"; echo s > "$IMG/standby.sh"
cat > "$IMG/runner.sh" <<'EOF'
#!/bin/sh
echo $$ > "$E16B_TMP/bootmenu/runner.pid"
echo "$2" >> "$E16B_TMP/started"
exec sleep 30
EOF
chmod 755 "$IMG"/*

# fresh [uptime]: a booted unit with the eMMC mounted, no install, stock not running yet
fresh() {
  stop_all
  rm -rf "$P" "$EM" "$T" "$F"; mkdir -p "$P" "$EM" "$T" "$F"
  echo '/root/pdj/decrypt_autoexec.sh /mnt/emmc/sp16boot &' > "$W/apl_start"      # a unit with the hook
  echo "${1:-20}.50 1.00" > "$P/uptime"
  printf 'rootfs / rootfs rw 0 0\n/dev/mmcblk0p1 %s vfat rw,noatime 0 0\n/dev/sda1 %s vfat rw 0 0\n' "$EM" "$F" > "$P/mounts"
}
install_emmc() { mkdir -p "$EM/sp16boot"; echo x > "$EM/sp16boot/autoexec.bin"; [ $# -gt 0 ] && printf '%s' "$1" > "$EM/sp16boot/bootfail"; return 0; }
stock() {   # stock [panel]: a live EP085_Main_R, with the panel open when asked
  mkdir -p "$P/701/fd"; echo EP085_Main_R > "$P/701/comm"; printf 'Name:\tEP085_Main_R\nState:\tS (sleeping)\n' > "$P/701/status"
  [ "$1" = panel ] && ln -sf /dev/subucom_spi0 "$P/701/fd/9"
  return 0
}
hook_decrypt() { mkdir -p "$P/702"; printf 'sh\000/root/pdj/decrypt_autoexec.sh\000%s/sp16boot\000' "$EM" > "$P/702/cmdline"; }
emmc_session() {   # the hook's eMMC session: a live runner.pid (after $1 s)
  ( sleep "${1:-0}"; mkdir -p "$S"; sleep 30 & echo $! > "$S/runner.pid"; echo emmc >> "$T/started"; wait ) &
  KEEP="$KEEP $!"
}
stop_all() {
  for p in $KEEP $(cat "$S/runner.pid" "$T/bootmenu.stick/waiter.pid" 2>/dev/null); do kill "$p" 2>/dev/null; done
  pkill -f "$W/tmp/bootmenu.stick/autoexec.sh" 2>/dev/null
  KEEP=""
}
# plug [folder]: what decrypt_autoexec.sh does, with short test bounds; RET = seconds until it returned
plug() {
  t0=$(date +%s)
  ( cd "$IMG" && E16B_PROC=$P E16B_EMMC=$EM E16B_TMP=$T E16B_APL=$W/apl_start E16B_MOUNT_UPTIME=${MU:-25} E16B_PANEL_WAIT=${PW:-3} \
      E16B_GRACE=${GR:-2} E16B_INFLIGHT=${IF:-5} E16B_LATE=${LATE:-150} sh ./autoexec.sh "${1:-$F}" )
  RET=$(( $(date +%s) - t0 ))
}
settle() {   # wait until no waiter is left (max $1 s)
  i=0; while [ $i -lt "${1:-20}" ]; do
    w=$(cat "$T/bootmenu.stick/waiter.pid" 2>/dev/null)
    { [ -z "$w" ] || ! kill -0 "$w" 2>/dev/null; } && [ ! -d "$T/bootmenu.stick" ] && return 0
    sleep 1; i=$((i+1))
  done
}
started() { cat "$T/started" 2>/dev/null | tr '\n' ' ' | sed 's/ $//'; }
logs() { grep -q "$1" "$F/bootmenu.log" 2>/dev/null; }

# 1. no eMMC install: the stick session, as today
fresh; plug; settle 10
check "no eMMC install: returns to udev at once" '[ $RET -le 1 ]'
check "no eMMC install: the stick session" '[ "$(started)" = "$F" ] && logs "no eMMC install: stick session"'
check "no eMMC install: the stick's files in the session stage, the waiter's copy gone" '[ -f $S/bin/ember16boot ] && [ "$(cat $S/usb.path)" = "$F" ] && [ ! -d $T/bootmenu.stick ]'

# 2. eMMC install, bootfail 0: the stick steps aside, the hook's session runs
fresh; install_emmc 0; stock; emmc_session 3; plug
check "eMMC install: returns to udev at once" '[ $RET -le 1 ]'
( sleep 1; ln -sf /dev/subucom_spi0 "$P/701/fd/9" ) &
settle 20
check "eMMC install: the step-aside line" 'logs "eMMC install (bootfail 0): eMMC first, stick session not started"'
check "eMMC install: only the eMMC session" '[ "$(started)" = emmc ] && logs "eMMC session running"'
check "eMMC install: no stick stage left, the session stage untouched by the stick" '[ ! -d $T/bootmenu.stick ] && [ ! -f $S/usb.path ]'

# 2b. empty bootfail file and no file at all: the hook runs too
fresh; install_emmc ""; stock panel; emmc_session 1; plug; settle 20
check "empty bootfail: eMMC first" 'logs "eMMC install (bootfail empty): eMMC first" && [ "$(started)" = emmc ]'
fresh; install_emmc; stock panel; emmc_session 1; plug; settle 20
check "no bootfail file: eMMC first" 'logs "eMMC first" && [ "$(started)" = emmc ]'

# 3. bootfail 3 read before stock started: the hook is blocked -> the stick at once
fresh; install_emmc 3; plug; settle 10
check "bootfail 3 before stock: the stick session at once" '[ "$(started)" = "$F" ] && logs "bootfail 3: the eMMC hook is blocked"'
fresh; install_emmc 7; stock panel; plug; settle 10
check "bootfail 7: the stick session at once" '[ "$(started)" = "$F" ] && logs "bootfail '"'"'7'"'"'"'
fresh; install_emmc "$(printf '1\r')"; stock panel; plug; settle 10
check "bootfail with CR (the hook does not match it): the stick session" '[ "$(started)" = "$F" ]'

# 3b. bootfail 3 with stock running (maybe the hook's own 2 -> 3): wait; no session comes -> the stick
fresh; install_emmc 3; stock panel; plug; settle 20
check "bootfail 3 after stock, no eMMC session: the stick after the bound" '[ "$(started)" = "$F" ] && logs "waiting to see" && logs "starting the stick session after all"'
fresh; install_emmc 3; stock panel; emmc_session 1; plug; settle 20
check "bootfail 3 after stock, the hook ran: the stick steps aside" '[ "$(started)" = emmc ]'

# 4. eMMC install but the hook never comes (old or broken eMMC image): the stick after the bound
fresh; install_emmc 1; stock; t0=$(date +%s); plug; settle 25; t=$(( $(date +%s) - t0 ))
check "hook never comes: the stick session after the bound" '[ "$(started)" = "$F" ] && logs "starting the stick session after all"'
check "hook never comes: not before panel wait + grace (3 + 2 s)" '[ $t -ge 5 ]'
fresh; install_emmc 0; stock; ( sleep 1; ln -sf /dev/subucom_spi0 "$P/701/fd/9" ) & plug; settle 20
check "panel opens, no session within the grace: the stick" '[ "$(started)" = "$F" ]'

# 5. the hook's decrypt still running at the bound: wait for it; its runner appears -> exactly one session
fresh; install_emmc 0; stock panel; hook_decrypt
( sleep 4; rm -rf "$P/702" ) & emmc_session 4; plug; settle 20
check "eMMC decrypt in flight: waited for it, only the eMMC session" '[ "$(started)" = emmc ]'

# 6. the eMMC not mounted
fresh 100; sed -i.b "/emmc/d" "$P/mounts"; rm -f "$P/mounts.b"; plug; settle 10
check "eMMC not mounted late in boot: the stick at once" '[ "$(started)" = "$F" ] && logs "the eMMC is not mounted"'
fresh 20; sed -i.b "/emmc/d" "$P/mounts"; rm -f "$P/mounts.b"; install_emmc 0
( sleep 2; printf '/dev/mmcblk0p1 %s vfat rw 0 0\n' "$EM" >> "$P/mounts" ) &
stock panel; emmc_session 3; plug; settle 20
check "eMMC mounted after the stick: waited for it, eMMC first" 'logs "eMMC first" && [ "$(started)" = emmc ]'

# 7. hot plug long after boot, eMMC install but no session (it ended): the stick at once
fresh 400; install_emmc 0; stock panel; plug; settle 10
check "late hot plug, no session: the stick at once" '[ "$(started)" = "$F" ] && logs "long over"'

# 8. a session already running: nothing at all
fresh; install_emmc 0; emmc_session 0; sleep 1; plug; settle 5
check "a session runs: the stick does nothing" '[ "$(started)" = emmc ] && logs "a session is running" && [ ! -d $T/bootmenu.stick ]'

# 9. started for the eMMC folder (the hook): the session at once, as before
fresh; install_emmc 1; plug "$EM/sp16boot"; sleep 1
check "the eMMC image: session at once" '[ "$(started)" = "$EM/sp16boot" ]'

# 10. re-plug while the waiter waits: one waiter, one session
fresh; install_emmc 0; stock; plug; sleep 1; plug; settle 25
check "re-plug: the second start sees the waiter" 'logs "a stick waiter is already running"'
check "re-plug: exactly one session" '[ "$(started)" = "$F" ]'

# 11. the stick pulled while the waiter waits: no session
fresh; install_emmc 0; stock; plug; sleep 1; rm -rf "$F"; settle 25
check "stick pulled during the wait: no session" '[ -z "$(started)" ]'

# 12. an eMMC install on a unit without the hook (INSTALLED, ONE STEP LEFT): no eMMC session can come -> no wait
fresh; install_emmc; echo './EP085_Main_R' > "$W/apl_start"; t0=$(date +%s); plug; settle 25; t=$(( $(date +%s) - t0 ))
check "no hook in the start script: the stick session at once" '[ "$(started)" = "$F" ] && logs "start script does not start it: stick session" && [ $t -le 10 ]'
fresh; install_emmc; rm -f "$W/apl_start"; stock panel; emmc_session 1; plug; settle 20
check "no start script there: eMMC first, as before" '[ "$(started)" = emmc ] && logs "eMMC first"'

stop_all
echo "bootorder_test: $PASS passed, $FAILS failed"
[ $FAILS = 0 ]
