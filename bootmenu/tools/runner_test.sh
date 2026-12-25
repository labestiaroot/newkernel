#!/bin/sh
# Tests for boot/runner.sh: whose session folder an app gets (the stick for a program on the stick in an internal session),
# the data folder bound and undone once, the stick pulled, POWER, ctl. The real script runs, moved into <scratch>; mount, umount,
# the menu program, launch612.sh and standby.sh are stand-ins. Linux only (it needs /proc), no root, nothing on the system is touched.
#   tools/runner_test.sh <scratch> [shell]      e.g. tools/runner_test.sh /tmp/rt "busybox sh"
cd "$(dirname "$0")/.." || exit 2
TOP=${1:?usage: tools/runner_test.sh SCRATCH [SHELL]}; SHELL_=${2:-sh}      # a new folder; every case gets its own below it
[ -d /proc/self ] || { echo "runner_test: needs Linux (/proc)" >&2; exit 2; }
[ ! -e "$TOP" ] || { echo "runner_test: $TOP is there already: name a new folder" >&2; exit 2; }
mkdir -p "$TOP"; TOP=$(cd "$TOP" && pwd); CASE=0; AWK=$(command -v awk)
PASS=0; FAILS=0
check() { if eval "$2"; then PASS=$((PASS+1)); else FAILS=$((FAILS+1)); echo "FAIL: $1"; [ -n "$DEBUG" ] && tail -20 "$W/log"; fi; return 0; }
wait_for() { i=0; while ! eval "$1" && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done; eval "$1"; }   # at most 10 s
count() { grep -c "$1" "$2" 2>/dev/null; }

fresh() {   # the session's storage: internal or stick
  CASE=$((CASE+1)); W=$TOP/$CASE; I=$W/emmc/sp16boot; U=$W/usb1/sda1; S=$W/bm; DEV=$W/dev/sda1; RD=$W/rootdata
  mkdir -p "$I/apps/in" "$U/apps/out" "$S/bin" "$S/run" "$W/dev" "$RD" "$W/bin" "$W/shm"; : > "$DEV"
  echo "/dev/mmcblk0p1 $W/emmc vfat rw 0 0" > "$W/mounts"; echo "$DEV $U vfat rw 0 0" >> "$W/mounts"; echo "500.0 1.0" > "$W/uptime"
  printf 'where=internal\n' > "$I/in.conf"; printf 'where=stick\n' > "$U/out.conf"; printf 'where=WRONG\n' > "$I/out.conf"
  for a in "$I/apps/in/in.sh" "$U/apps/out/out.sh"; do cat > "$a" <<'APP'
{ echo "STICK=$BOOTMENU_STICK"; echo "HOME=$HOME"; echo "WHERE=$OUT_WHERE$IN_WHERE"; echo "MINE=$MINE"; } > "$T_OUT/env"
[ -n "$T_DEAF" ] && trap '' TERM
[ "$(cat "$T_OUT/do" 2>/dev/null)" = off ] && { : > "$BOOTMENU_STANDBY_READY"; exit 76; }
[ "$(cat "$T_OUT/do" 2>/dev/null)" = die ] && { mv "$T_OUT/dev/sda1" "$T_OUT/dev/gone"; exit 1; }   # the stick goes, and it with it
[ "$(cat "$T_OUT/do" 2>/dev/null)" = kids ] && { sleep 300 & echo $! > "$T_OUT/kid"; "$T_OUT/EP085_Main_R" & echo $! > "$T_OUT/kid2"; wait; }
while [ ! -f "$T_OUT/end" ]; do sleep 0.1; done
exit 0
APP
  done
  cat > "$W/bin/mount" <<'M'
#!/bin/sh
echo "mount $*" >> "$T_OUT/mount.args"
[ -f "$T_OUT/nobind" ] && case "$*" in *--bind*) exit 1;; esac
for d; do :; done
case "$*" in *--bind*) echo "bind $d vfat rw 0 0" >> "$T_OUT/mounts";; *) echo "tmpfs $d tmpfs rw 0 0" >> "$T_OUT/mounts";; esac
M
  cat > "$W/bin/umount" <<'M'
#!/bin/sh
echo "umount $*" >> "$T_OUT/mount.args"
for d; do :; done
grep -v " $d " "$T_OUT/mounts" > "$T_OUT/mounts.t"; mv "$T_OUT/mounts.t" "$T_OUT/mounts"
M
  printf '#!/bin/sh\n[ -f "$T_OUT/blink" ] && { rm "$T_OUT/blink"; exit 1; }\nexec %s "$@"\n' "$AWK" > "$W/bin/awk"    # one look at the mounts fails
  printf '#!/bin/sh\ntrap '"'"'echo TERM > "$T_OUT/term"'"'"' TERM\nwhile :; do sleep 0.1; done\n' > "$W/EP085_Main_R"
  # the menu: each call takes the next line of <scratch>/script: in | out | out612 | none (= stock) | power; an empty script waits
  cat > "$S/bin/ember16boot" <<'M'
#!/bin/sh
case "$1" in menu|resolve) ;; *) exit 0;; esac
echo "$*" >> "$T_OUT/menu.args"
l=$(sed -n 1p "$T_OUT/script" 2>/dev/null); sed 1d "$T_OUT/script" > "$T_OUT/script.t" 2>/dev/null; mv "$T_OUT/script.t" "$T_OUT/script" 2>/dev/null
[ "$1" = resolve ] && { [ -f "$T_OUT/unknown" ] && exit 1; l=out; }
[ -n "$l" ] || { echo idle > "$T_OUT/idle"; exec sleep 60; }
[ "$l" = none ] && exit 1
[ "$l" = power ] && exit 7
f=$T_I; s=stick; k=stock; id=$l
case "$l" in out*) id=out; f=$T_U; s=usb; [ "$l" = out612 ] && k=6.12;; esac
[ "$T_STICK_SESSION" = 1 ] && s=stick
while [ $# -gt 0 ]; do [ "$1" = --choice ] && c=$2; shift; done
P=$(echo $id | tr a-z A-Z)_
cat > "$c" <<C
E16_KIND=app; E16_ID=$id; E16_NAME=$id; E16_SOURCE=$s; E16_FOLDER='$f'; E16_EXE='$f/apps/$id/$id.sh'; E16_DIR='$f/apps/$id'; E16_ARGS=
E16_DATA=data/$id; E16_CONF=$id.conf; E16_PREFIX=$P; E16_RUN_FROM=ram; E16_ENV='MINE=\${STICK}/mine'; E16_PRELOAD=; E16_OFFICIAL_EXE=0
E16_KERNEL=$k; E16_IMAGE=; E16_CMDLINE=; E16_SCRIPT=1; E16_SPLASH=; E16_SIZE=1; E16_MTIME=1
C
M
  printf '#!/bin/sh\necho "$*" >> "%s/k612.args"\nexit 1\n' "$W" > "$S/launch612.sh"
  printf '#!/bin/sh\necho off >> "%s/standby.args"\necho "NOT SWITCHED OFF: A TEST" > "%s/standby.msg"\nexit 1\n' "$W" "$S" > "$S/standby.sh"
  chmod 755 "$W/bin/mount" "$W/bin/umount" "$W/bin/awk" "$W/EP085_Main_R" "$S/bin/ember16boot"
  sed -e "s#/tmp/bootmenu#$S#g; s#/proc/mounts#$W/mounts#g; s#/proc/uptime#$W/uptime#g; s#/root/data#$RD#g; s#/root/pdj#$W/pdj#g; s#/dev/shm#$W/shm#g" \
      -e "s#/mnt/emmc/sp16boot#$I#g; s#/mnt/emmc#$W/emmc#g; s#/media/usb1/sda1#$U#g" boot/runner.sh > "$S/runner.sh"
  sed -e "s#/tmp/bootmenu#$S#g; s#/dev/shm#$W/shm#g; s#/mnt/emmc/sp16boot#$I#g; s#/media/usb1/sda1#$U#g" boot/ctl.sh > "$S/ctl.sh"
  SESSION=$I; [ "$1" = stick ] && SESSION=$U; echo "$SESSION" > "$S/usb.path"
}
go() {   # the script's lines; the session starts
  for l; do echo "$l"; done > "$W/script"
  T_OUT=$W T_I=$I T_U=$U PATH=$W/bin:$PATH $SHELL_ "$S/runner.sh" "${LOGTO:-$W/log}" "$SESSION" > "$W/log" 2>&1 &
  RUNNER=$!
}
stop() { touch "$W/end"; kill -9 "$(cat "$S/watcher.pid" 2>/dev/null)" 2>/dev/null; c=$(cat "$S/child.pid" 2>/dev/null); kill -9 $RUNNER 2>/dev/null; [ -n "$c" ] && kill -9 "$c" 2>/dev/null; kill -9 $(cat "$W/kid" "$W/kid2" 2>/dev/null) 2>/dev/null; wait 2>/dev/null; }
running() { [ -s "$W/env" ]; }
at_menu() { [ -f "$W/idle" ]; }
val() { sed -n "s/^$1=//p" "$W/env"; }
dead() { case "$(sed -n 's/^State:[[:space:]]*\(.\).*/\1/p' "/proc/$1/status" 2>/dev/null)" in Z|"") return 0;; esac; return 1; }
pull() { mv "$DEV" "$DEV.gone"; grep -v " $U " "$W/mounts" > "$W/mounts.p"; mv "$W/mounts.p" "$W/mounts"; }

# 1. an internal session: a program on the stick has the stick as its session folder
fresh internal; go out; wait_for running
check "stick app, internal session: BOOTMENU_STICK is the stick" '[ "$(val STICK)" = "$U" ]'
check "its data folder is the stick's, bound to /root/data" '[ "$(val HOME)" = "$U/data/out" ] && grep -q -- "--bind $U/data/out $RD" "$W/mount.args"'
check "its .conf is the stick's, \${STICK} is the stick" '[ "$(val WHERE)" = stick ] && [ "$(val MINE)" = "$U/mine" ]'
touch "$W/end"; wait_for at_menu
check "it ends: the bind undone once, not lazily, the menu again" '[ "$(count "umount $RD" "$W/mount.args")" = 1 ] && ! grep -q "umount -l" "$W/mount.args" && at_menu'
stop
# 2. an internal app in the same kind of session: as before
fresh internal; go in; wait_for running
check "internal app: the internal folder" '[ "$(val STICK)" = "$I" ] && [ "$(val HOME)" = "$I/data/in" ] && [ "$(val WHERE)" = internal ]'
pull; sleep 2.5
check "the stick pulled while an internal app runs: it goes on" '! at_menu && [ -f "$S/child.pid" ] && kill -0 "$(cat "$S/child.pid")"'
stop
# 3. the stick pulled under a program that runs from it: only the program ends
fresh internal; go out; wait_for running; pull; wait_for at_menu
check "the stick pulled: the program ended, the menu says why" 'at_menu && tail -1 "$W/menu.args" | grep -q "THE USB STICK WAS PULLED: out WAS STOPPED"'
check "the bind undone once, lazily" '[ "$(count "umount" "$W/mount.args")" = 1 ] && grep -q "umount -l $RD" "$W/mount.args"'
check "the internal session goes on, no crash counted" '[ ! -f "$S/stick_gone" ] && [ "$(cat "$S/crashes")" = 0 ] && ! grep -q "session ended" "$W/log"'
stop
fresh internal; T_DEAF=1; export T_DEAF; go out in; wait_for running; mv "$W/env" "$W/env.1"; pull; wait_for running; unset T_DEAF
check "a program that ignores the end is killed; an internal one starts after it" '[ "$(val STICK)" = "$I" ]'
stop
fresh internal; echo die > "$W/do"; go out; wait_for at_menu
check "a program that dies with its stick: no crash of the program" 'tail -1 "$W/menu.args" | grep -q "THE USB STICK WAS PULLED: out WAS STOPPED" && [ "$(cat "$S/crashes")" = 0 ] && grep -q "umount -l $RD" "$W/mount.args"'
stop
# 4. the stick is not in
fresh internal; pull; go out; wait_for at_menu
check "no stick: not started, stock left alone, the menu says why" '[ ! -s "$W/env" ] && ! grep -q -- --bind "$W/mount.args" 2>/dev/null && tail -1 "$W/menu.args" | grep -q "out IS ON THE USB STICK, AND THE STICK IS NOT IN"'
stop
# 5. POWER in a program from the stick; Linux 6.12; ctl
fresh internal; echo off > "$W/do"; go out; wait_for at_menu
check "POWER handed over by a program from the stick: switched off through standby.sh" '[ "$(count off "$W/standby.args")" = 1 ]'
stop
fresh internal; go out612; wait_for at_menu
check "a 6.12 program on the stick: the stick is the folder 6.12 gets" 'grep -q -- "--folder $U --app out --dir $U/apps/out" "$W/k612.args"'
stop
fresh internal; go; wait_for at_menu; PATH=$W/bin:$PATH $SHELL_ "$S/ctl.sh" run out@usb > "$W/ctl.args" 2>&1; wait_for running
check "ctl run <id>@usb: looked up on both storages, started from the stick" 'grep -q "resolve .*--internal $I --usb $U .*out@usb" "$W/menu.args" && [ "$(val STICK)" = "$U" ]'
stop
fresh internal; go; wait_for at_menu; rm "$W/idle"; touch "$W/unknown"; PATH=$W/bin:$PATH $SHELL_ "$S/ctl.sh" run out@usb > "$W/ctl.args" 2>&1; wait_for at_menu
check "ctl run <id>@usb without the stick: the menu, which says so (and reads POWER)" 'at_menu && tail -1 "$W/menu.args" | grep -q "NOT ON THE USB STICK, OR THE STICK IS NOT IN: out"'
stop
fresh internal; mkdir -p "$I/apps/out"; echo inside > "$I/apps/out/out"; echo out@usb > "$I/bootmenu.last"; go; wait_for at_menu
printf '\177ELF new' > "$W/new.bin"; PATH=$W/bin:$PATH $SHELL_ "$S/ctl.sh" update < "$W/new.bin" > "$W/ctl.args" 2>&1; wait_for running
check "ctl update after <id>@usb: the stick's copy, not the internal one" 'cmp -s "$W/new.bin" "$U/apps/out/out" && [ "$(cat "$I/apps/out/out")" = inside ] && grep -q "resolve .*out@usb" "$W/menu.args"'
stop
# 6. a stick session: as before
fresh stick; T_STICK_SESSION=1; export T_STICK_SESSION; go out; wait_for running
check "stick session: the stick is the folder" '[ "$(val STICK)" = "$U" ]'
pull; wait_for 'grep -q "session ended" "$W/log" || [ -f "$S/stick_gone" ]'
check "stick session, the stick pulled: the session ends" '[ -f "$S/stick_gone" ] && [ ! -f "$S/app_stick_gone" ]'
stop
# 7. the boot counter of the internal start: POWER in a working menu is a good start, except in a stick session
fresh stick; echo 3 > "$I/bootfail"; go power; wait_for at_menu
check "POWER in the menu, stick session: the counter is not touched" '[ "$(count off "$W/standby.args")" = 1 ] && [ "$(cat "$I/bootfail")" = 3 ]'
stop; unset T_STICK_SESSION
fresh internal; echo 2 > "$I/bootfail"; go power; wait_for at_menu
check "POWER in the menu, internal session: the counter is 0 again" '[ "$(count off "$W/standby.args")" = 1 ] && [ "$(cat "$I/bootfail")" = 0 ]'
stop
fresh internal; go power; wait_for at_menu
check "no counter: none is made" '[ "$(count off "$W/standby.args")" = 1 ] && [ ! -e "$I/bootfail" ]'
stop
# 8. no data folder: the program is not started, and nothing in RAM takes its place
fresh internal; : > "$U/data"; go out; wait_for at_menu
check "the data folder cannot be made on the stick: not started, the menu says why" '[ ! -s "$W/env" ] && ! grep -q "$RD" "$W/mount.args" 2>/dev/null && tail -1 "$W/menu.args" | grep -q "out NOT STARTED: THE STICK IS FULL OR WRITE-PROTECTED"'
stop
fresh internal; : > "$W/nobind"; go in; wait_for at_menu
check "it cannot be bound, internal: the same" '[ ! -s "$W/env" ] && ! grep -q "tmpfs.*$RD" "$W/mount.args" && tail -1 "$W/menu.args" | grep -q "in NOT STARTED: THE INTERNAL STORAGE IS FULL OR WRITE-PROTECTED"'
stop
fresh internal; mkdir -p "$U/data/out"; chmod 555 "$U" "$U/data"; go out; wait_for running
check "a data folder that is there on a write-protected stick: started" 'running && grep -q -- "--bind $U/data/out $RD" "$W/mount.args"'
chmod 755 "$U" "$U/data"; stop
fresh internal; grep -v " $W/emmc " "$W/mounts" > "$W/mounts.p"; mv "$W/mounts.p" "$W/mounts"; go in; wait_for at_menu
check "the internal storage is not mounted: nothing is made in the folder that is there instead" '[ ! -s "$W/env" ] && [ ! -e "$I/data" ] && tail -1 "$W/menu.args" | grep -q "in NOT STARTED: THE INTERNAL STORAGE IS NOT THERE"'
stop
fresh internal; mkdir "$S/mounts"; go in; wait_for at_menu
check "the bind cannot be noted: undone at once, not started" '[ ! -s "$W/env" ] && grep -q "^umount $RD$" "$W/mount.args" && tail -1 "$W/menu.args" | grep -q "in NOT STARTED: NO ROOM IN RAM"'
stop
# the official software says a lot: into the log on the drive, never into one in RAM
noisy() { mkdir -p "$W/pdj"; printf '#!/bin/sh\necho NOISE; : > "%s/stock"\n' "$W" > "$W/pdj/EP085_Main_R"; chmod 755 "$W/pdj/EP085_Main_R"; }
fresh internal; noisy; LOGTO=$I/bootmenu.log; go none; wait_for '[ -f "$W/stock" ]'
check "the official software's output: in the log on the drive" 'grep -q NOISE "$I/bootmenu.log"'
stop; LOGTO=""
fresh stick; noisy; go; wait_for at_menu; pull; wait_for '[ -f "$W/stock" ]'
check "... the stick pulled: not in the log in RAM" '[ -f "$W/stock" ] && [ -f "$S/end.log" ] && ! grep -q NOISE "$S/end.log" "$W/log"'
stop
# 9. the stick: one failed look is no pulled stick; what a .sh started ends with it
fresh internal; go out; wait_for running; : > "$W/blink"; wait_for '[ ! -f "$W/blink" ]'; sleep 2.5
check "one look at the mounts fails: the program goes on" '! at_menu && [ ! -f "$S/app_stick_gone" ] && [ -f "$S/child.pid" ]'
stop
fresh internal; echo kids > "$W/do"; go out; wait_for '[ -s "$W/kid2" ]'; sleep 0.5; pull; wait_for at_menu
check "the stick pulled: what the .sh started is ended too, stock only with SIGKILL" 'at_menu && dead "$(cat "$W/kid")" && dead "$(cat "$W/kid2")" && [ ! -f "$W/term" ]'
stop

echo "runner_test ($SHELL_): $PASS passed, $FAILS failed"
[ $FAILS = 0 ]
