#!/bin/sh
# [boot612] Ember16 boot: app.ini manifests, mixed app folders and the Linux 6.12 launcher, all on this computer.
#   usage: tools/boot612_test.sh <scratch>
# 1. Builds the menu for the Mac (boot/build.sh's host line) and checks list / resolve on fake app folders.
# 2. Runs tools/boot612_launch_test.sh (boot/launch612.sh against a fake /proc + /sys) and tools/bootorder_test.sh
#    (boot/autoexec.sh: eMMC first, then the stick) under BusyBox ash and dash in Docker (the unit's shell is BusyBox;
#    macOS sh is not a fair test). Skipped with a note when Docker is missing.
set -e
cd "$(dirname "$0")/.."
W=${1:?usage: tools/boot612_test.sh <scratch>}
mkdir -p "$W"; W=$(cd "$W" && pwd)
SAN=${SAN:--fsanitize=address,undefined}   # memory errors abort the test (SAN= to build without)
cc -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function -DE16_HOST -I/opt/homebrew/include/freetype2 \
   -o "$W/ember16boot_host" boot/ember16boot.c boot/e16install.c src/gfx.c src/png.c src/text.c -L/opt/homebrew/lib -lfreetype -lz
B=$W/ember16boot_host
FONT=private/decker.ttf; [ -f "$FONT" ] || FONT=/nonexistent
PASS=0; FAILS=0
check() { if eval "$2"; then PASS=$((PASS+1)); else FAILS=$((FAILS+1)); echo "FAIL: $1"; fi; }
elf() {   # a 20-byte 32-bit little-endian ARM ELF header: enough for the menu's check
  mkdir -p "$(dirname "$1")"
  printf '\177ELF\001\001\001\000\000\000\000\000\000\000\000\000\002\000\050\000' > "$1"
}
F=$W/session; rm -rf "$F"; mkdir -p "$F/apps"
printf 'default=sp16app\n' > "$F/bootmenu.conf"
# EMBER16 with app.ini (kernel=stock)
elf "$F/apps/sp16app/sp16app"
printf 'name=EMBER16\ndescription=For the TORAIZ SP-16\nversion=1.1.1\nkernel=stock\nrun_from=ram\n' > "$F/apps/sp16app/app.ini"
# a plain ELF app, no app.ini (today's behaviour)
elf "$F/apps/plainelf/plainelf"
# a folder with neither
mkdir -p "$F/apps/empty"; echo hello > "$F/apps/empty/readme.txt"
# a 6.12 app in the freesp16 key format, written on Windows: BOM + CRLF, plus our keys
mkdir -p "$F/apps/live612"; echo '#!/bin/sh' > "$F/apps/live612/launch-kernel.sh"
printf '\357\273\277name=Live Kernel (RAM)\r\ndescription=Boot experimental 6.12 LTS kernel in DRAM (Zero-Flash)\r\nexe=launch-kernel.sh\r\ndata=none\r\ngui=none\r\nrun_from=stick\r\nkernel=6.12\r\nversion=0.3 \r\nneeds=network,panel\r\ncmdline=maxcpus=1\r\n' > "$F/apps/live612/app.ini"
# a stock-kernel script app
mkdir -p "$F/apps/tool"; echo 'echo hi' > "$F/apps/tool/run.sh"
printf 'name=SCRIPT TOOL\nexe=run.sh\n' > "$F/apps/tool/app.ini"
# junk: bad keys, no '=', missing name -> listed under the folder name
elf "$F/apps/junky/junky"
printf 'this is not ini\n=nokey\nNAME=upper keys are ignored\n# comment\n   \nweird key=x\n' > "$F/apps/junky/app.ini"
# a very long line before a good key: dropped whole, the next line still read
elf "$F/apps/longline/longline"
{ printf 'description='; head -c 3000 /dev/zero | tr '\0' 'x'; printf '\nname=LONG LINE OK\n'; } > "$F/apps/longline/app.ini"
# values that must not be cut or used
elf "$F/apps/longimg/longimg"
{ printf 'kernel=6.12\nexe=longimg\nimage='; head -c 300 /dev/zero | tr '\0' 'a'; printf '\n'; } > "$F/apps/longimg/app.ini"
elf "$F/apps/badkernel/badkernel"; printf 'kernel=5.4\n' > "$F/apps/badkernel/app.ini"
elf "$F/apps/bad name/bad name"; printf 'kernel=6.12\n' > "$F/apps/bad name/app.ini"
elf "$F/apps/upexe/upexe"; printf 'exe=../plainelf/plainelf\n' > "$F/apps/upexe/app.ini"
elf "$F/apps/quotes/quotes"; printf 'kernel=6.12\ncmdline=a="b"\n' > "$F/apps/quotes/app.ini"
elf "$F/apps/hide/hide"; printf 'hidden=1\n' > "$F/apps/hide/app.ini"
elf "$F/apps/sub/bin/prog"; printf 'name=SUBDIR EXE\nexe=bin/prog\n' > "$F/apps/sub/app.ini"
elf "$F/apps/abs/abs"; printf 'exe=/bin/sh\n' > "$F/apps/abs/app.ini"
elf "$F/apps/Upper/Upper"
elf "$F/apps/a23456789012345678901234567890123/a23456789012345678901234567890123"
mkdir -p "$F/apps/noexe612"; printf 'kernel=6.12\nexe=missing\n' > "$F/apps/noexe612/app.ini"
# a hard-float 6.12 program is fine (not checked on stock)
mkdir -p "$F/apps/hf612"; printf 'X' > "$F/apps/hf612/hf612"; printf 'name=HARD FLOAT\nkernel=6.12\n' > "$F/apps/hf612/app.ini"

"$B" list --folder "$F" > "$W/list.txt" 2> "$W/list.err"
L=$W/list.txt
check "EMBER16 first (default), kernel stock, version" 'head -1 $L | grep -q "^sp16app@stick	EMBER16	.*/sp16app	stock	1.1.1$"'
check "plain ELF without app.ini listed" 'grep -q "^plainelf@stick	plainelf	.*	stock	$" $L'
check "folder with neither skipped" '! grep -q "^empty@" $L && grep -q "skip empty" $W/list.err'
check "6.12 app: BOM + CRLF name, script exe, version trimmed" 'grep -q "^live612@stick	Live Kernel (RAM)	.*/launch-kernel.sh	6.12	0.3$" $L'
check "script app listed" 'grep -q "^tool@stick	SCRIPT TOOL	.*/run.sh	stock	$" $L'
check "junk ini: listed by folder name" 'grep -q "^junky@stick	junky	" $L'
check "an over-long line skips the app (contract 0.2)" '! grep -q "^longline@" $L && grep -q "longer than 1022" $W/list.err'
check "a value over 255 bytes skips the app" '! grep -q "^longimg@" $L && grep -q "image= is longer than 255" $W/list.err'
check "unknown kernel= skipped" '! grep -q "^badkernel@" $L && grep -q "kernel=5.4 is not known" $W/list.err'
check "6.12 folder name with a space skipped" '! grep -q "^bad name@" $L'
check "exe with / skipped" '! grep -q "^upexe@" $L'
check "cmdline= with quotes skipped" '! grep -q "^quotes@" $L'
check "hidden not listed" '! grep -q "^hide@" $L'
check "6.12 without its exe skipped" '! grep -q "^noexe612@" $L'
check "6.12 hard-float program listed" 'grep -q "^hf612@stick	HARD FLOAT	" $L'
check "exe= may be a path inside the folder" 'grep -q "^sub@stick	SUBDIR EXE	.*/apps/sub/bin/prog	" $L'
check "exe= with a leading / skipped" '! grep -q "^abs@" $L'
check "upper-case and 33-character ids skipped" '! grep -q "^Upper@" $L && ! grep -q "^a2345" $L && grep -q "skip Upper: an app folder name must be" $W/list.err'
check "7 apps in all" '[ $(wc -l < $L) -eq 7 ]'

rm -f "$F/bootmenu.last"
"$B" resolve --no-last --folder "$F" --choice "$W/c.sh" live612 2>/dev/null
check "resolve --no-last leaves bootmenu.last alone" '[ ! -f $F/bootmenu.last ]'
( . "$W/c.sh"; [ "$E16_KERNEL" = 6.12 ] && [ "$E16_SCRIPT" = 1 ] && [ "$E16_CMDLINE" = maxcpus=1 ] && [ "$E16_VERSION" = 0.3 ] \
  && [ "$E16_NEEDS" = network,panel ] && [ "$E16_ID" = live612 ] && [ "$E16_DATA" = none ] ) && r=0 || r=1
check "6.12 choice fields" '[ $r = 0 ]'
"$B" resolve --folder "$F" --choice "$W/c.sh" sp16app 2>/dev/null
( . "$W/c.sh"; [ "$E16_KERNEL" = stock ] && [ "$E16_SCRIPT" = 0 ] && [ -z "$E16_IMAGE" ] && [ "$E16_DATA" = data/sp16app ] ) && r=0 || r=1
check "stock choice writes E16_KERNEL=stock (no stale 6.12)" '[ $r = 0 ]'
mkdir -p "$F/sp16app-data"; "$B" resolve --no-last --folder "$F" --choice "$W/c.sh" sp16app 2>/dev/null
check "no data=: an existing <id>-data folder is kept" 'grep -q "^E16_DATA='"'"'sp16app-data'"'"'" $W/c.sh'
mkdir -p "$F/data/sp16app"; "$B" resolve --no-last --folder "$F" --choice "$W/c.sh" sp16app 2>/dev/null
check "no data=: data/<id> once it exists" 'grep -q "^E16_DATA='"'"'data/sp16app'"'"'" $W/c.sh'
rm -rf "$F/sp16app-data" "$F/data"
check "resolve writes bootmenu.last" 'grep -q "^sp16app@stick$" $F/bootmenu.last'

# power-on default = the last app run (bootmenu.last); default= in bootmenu.conf still overrides
dflt() { rm -f "$W/d.sh"; "$B" resolve --no-last --folder "$F" --choice "$W/d.sh" default 2>/dev/null && sed -n "s/^E16_ID='\(.*\)'$/\1/p" "$W/d.sh"; }
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "live612@stick" > "$F/bootmenu.last"
check "no default=: the last app starts" '[ "$(dflt)" = live612 ]'
printf 'tool@stick\r\n' > "$F/bootmenu.last"
check "bootmenu.last with CRLF" '[ "$(dflt)" = tool ]'
rm -f "$F/bootmenu.last"
check "no last app: the menu" '[ -z "$(dflt)" ]'
echo "gone@stick" > "$F/bootmenu.last"
check "last app gone: the menu" '[ -z "$(dflt)" ]'
echo "official@official" > "$F/bootmenu.last"; printf 'show_official=0\n' > "$F/bootmenu.conf"
check "last = stock while show_official=0: the menu" '[ -z "$(dflt)" ]'
echo "tool@stick" > "$F/bootmenu.last"; printf 'default=sp16app\n' > "$F/bootmenu.conf"
check "default= overrides the last app" '[ "$(dflt)" = sp16app ]'
printf 'default=none\n' > "$F/bootmenu.conf"
check "default=none: always the menu" '[ -z "$(dflt)" ]'
printf 'default=sp16app\n' > "$F/bootmenu.conf"

# power-on auto-start of a kernel=6.12 app: the 5 s notice + the k612.boots counter (BOOT_SPEC 14.6)
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "live612@stick" > "$F/bootmenu.last"; echo 2 > "$F/bootfail"
cold() { rm -f "$W/m.sh"; "$B" menu --folder "$F" --choice "$W/m.sh" "$@" 2> "$W/m.err"; }
chosen() { sed -n "s/^E16_ID='\(.*\)'$/\1/p" "$W/m.sh" 2>/dev/null; }
rm -f "$F/k612.boots"; cold
check "6.12 auto-start: missing counter -> started, counter 1" '[ "$(chosen)" = live612 ] && [ "$(cat $F/k612.boots)" = 1 ] && grep -q "k612.boots 0 -> 1" $W/m.err'
: > "$F/k612.boots"; cold
check "empty counter counts as 0" '[ "$(cat $F/k612.boots)" = 1 ]'
echo "x7!" > "$F/k612.boots"; cold
check "garbage counter counts as 0" '[ "$(cat $F/k612.boots)" = 1 ]'
printf '2\r\n' > "$F/k612.boots"; cold
check "counter 2 -> third auto-start, counter 3" '[ "$(chosen)" = live612 ] && [ "$(cat $F/k612.boots)" = 3 ]'
cold
check "counter 3: no auto-start, the menu with the message" '! grep -q "k612.boots 3 ->" $W/m.err && grep -q "auto-starts without a good-start confirmation: the menu" $W/m.err'
check "a pick in the menu resets the counter" '[ "$(cat $F/k612.boots)" = 0 ]'
echo 1 > "$F/k612.boots"; cold --keys "push"
check "a button during the notice: the menu, not counted" 'grep -q "notice interrupted: the menu" $W/m.err && ! grep -q "k612.boots 1 ->" $W/m.err'
echo 2 > "$F/k612.boots"; echo "sp16app@stick" > "$F/bootmenu.last"; cold
check "stock-kernel auto-start: the 5 s notice, counter untouched" '[ "$(chosen)" = sp16app ] && [ "$(cat $F/k612.boots)" = 2 ] && grep -q "sp16app: notice over" $W/m.err'
echo "sp16app@stick" > "$F/bootmenu.last"; cold --keys "push"
check "stock-kernel auto-start: a button during the notice: the menu" 'grep -q "sp16app: notice interrupted: the menu" $W/m.err'
echo 2 > "$F/k612.boots"; cold --always-menu --keys "down"
check "any manual pick resets the counter" '[ "$(cat $F/k612.boots)" = 0 ]'
rm -f "$F/k612.boots"; cold --always-menu
check "a manual pick creates no counter file" '[ ! -f $F/k612.boots ]'
check "the hook's bootfail is never touched" '[ "$(cat $F/bootfail)" = 2 ]'
rm -f "$F/bootfail" "$F/k612.boots"; printf 'default=sp16app\n' > "$F/bootmenu.conf"

# bootmenu.next (shared contract 2.3): read once at power-on, deleted; menu | <id> | anything else = the menu
NX=$F/bootmenu.next
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "sp16app@stick" > "$F/bootmenu.last"; echo 2 > "$F/bootfail"
echo menu > "$NX"; cold
check "next=menu (an app quit): the 5 s countdown to the last app, file deleted" 'grep -q "after an app quit: the 5 s countdown" $W/m.err && grep -q "sp16app: notice over" $W/m.err && [ "$(chosen)" = sp16app ] && [ ! -f $NX ]'
echo menu > "$NX"; cold --keys "push"
check "next=menu, a button during the countdown: the menu" 'grep -q "notice interrupted: the menu" $W/m.err && [ ! -f $NX ]'
# the unit's case (2026-12-20): bootmenu.conf default=sp16app, the 6.12 app quit -> the countdown goes back to it
printf 'default=sp16app\nshow_official=1\n' > "$F/bootmenu.conf"; echo "live612@stick" > "$F/bootmenu.last"; rm -f "$F/k612.boots"
echo menu > "$NX"; cold
check "next=menu with default=sp16app: the countdown to the app that quit (last), not default=" 'grep -q "countdown to the last app live612@stick, not default=sp16app" $W/m.err && [ "$(chosen)" = live612 ] && [ "$(cat $F/k612.boots)" = 1 ]'
rm -f "$F/k612.boots"; cold
check "power-on without next: default= still wins" '[ "$(chosen)" = sp16app ]'
printf 'default=none\n' > "$F/bootmenu.conf"; echo menu > "$NX"; cold
check "next=menu with default=none: the menu (no countdown)" '! grep -q "notice over" $W/m.err && ! grep -q "countdown to the last app live612" $W/m.err && grep -q "no default app: the menu" $W/m.err'
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "sp16app@stick" > "$F/bootmenu.last"; rm -f "$F/k612.boots"
echo 2 > "$F/k612.boots"; printf 'live612\r\n' > "$NX"; cold
check "next=<6.12 id>: started as if picked (no notice), last written, counter 0, file deleted" '[ "$(chosen)" = live612 ] && ! grep -q notice $W/m.err && [ "$(cat $F/k612.boots)" = 0 ] && grep -q "^live612@stick$" $F/bootmenu.last && [ ! -f $NX ]'
echo "nosuchapp" > "$NX"; echo "sp16app@stick" > "$F/bootmenu.last"; cold
check "next=unknown id: the menu, with a log line" 'grep -q "bootmenu.next: '"'"'nosuchapp'"'"' is not an app here" $W/m.err && ! grep -q "MODE not held" $W/m.err && [ ! -f $NX ]'
: > "$NX"; cold
check "next empty: the menu" 'grep -q "is not an app here" $W/m.err && [ ! -f $NX ]'
head -c 80 /dev/zero | tr '\0' 'a' > "$NX"; cold
check "next over 64 bytes: the menu" 'grep -q "longer than 64 bytes" $W/m.err && [ ! -f $NX ]'
echo "../x y" > "$NX"; cold
check "next junk: the menu" 'grep -q "is not an app here" $W/m.err && [ ! -f $NX ]'
echo live612 > "$NX"; cold --mode-held
check "MODE held wins over next, file still deleted" 'grep -q "bootmenu.next: MODE held, the menu" $W/m.err && [ ! -f $NX ]'
echo live612 > "$NX"; cold --always-menu --keys ""
check "after an app quits (--always-menu) next is not read" '[ -f $NX ]'
# bootmenu.stay (ours, BOOT_SPEC decision 34): a deliberate quit (SHIFT + BACK) = the menu waits; a crash = countdown
ST=$F/bootmenu.stay; rm -f "$NX" "$F/k612.boots"
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "live612@stick" > "$F/bootmenu.last"
echo menu > "$NX"; : > "$ST"; cold
check "stay + next=menu: the menu waits (no countdown), both files deleted" 'grep -q "deliberate quit (bootmenu.stay): the menu, no countdown" $W/m.err && ! grep -q "notice over" $W/m.err && ! grep -q "after an app quit: the 5 s countdown" $W/m.err && ! grep -q "MODE not held" $W/m.err && [ ! -f $NX ] && [ ! -f $ST ] && [ ! -f $F/k612.boots ]'
printf 'default=sp16app\nshow_official=1\n' > "$F/bootmenu.conf"; echo "live612@stick" > "$F/bootmenu.last"
echo menu > "$NX"; : > "$ST"; cold
check "stay + next=menu with default=sp16app: still the menu" 'grep -q "deliberate quit (bootmenu.stay)" $W/m.err && ! grep -q "notice over" $W/m.err && ! grep -q "MODE not held" $W/m.err && [ ! -f $ST ]'
printf 'show_official=1\n' > "$F/bootmenu.conf"; rm -f "$F/k612.boots"
echo "live612@stick" > "$F/bootmenu.last"; echo menu > "$NX"; cold
check "no stay + next=menu (crash / kill): the 5 s countdown to the last app" 'grep -q "after an app quit: the 5 s countdown" $W/m.err && grep -q "MODE not held: live612 at once" $W/m.err && [ "$(chosen)" = live612 ]'
rm -f "$F/k612.boots"; echo "live612@stick" > "$F/bootmenu.last"; : > "$ST"; cold
check "stale stay without next: ignored (normal auto-start) and removed" 'grep -q "bootmenu.stay: without bootmenu.next=menu: ignored" $W/m.err && grep -q "MODE not held: live612 at once" $W/m.err && [ "$(chosen)" = live612 ] && [ ! -f $ST ]'
rm -f "$F/k612.boots"; echo "live612@stick" > "$F/bootmenu.last"; cold
check "a second boot after the stale one: no stay any more, no log line" '! grep -q "bootmenu.stay" $W/m.err && [ "$(chosen)" = live612 ]'
rm -f "$F/k612.boots"; echo menu > "$NX"; : > "$ST"; cold --mode-held
check "stay + MODE held: the menu, stay removed" 'grep -q "MODE held" $W/m.err && [ ! -f $ST ] && [ ! -f $NX ]'
: > "$ST"; cold --always-menu --keys ""
check "stay + --always-menu (a stock-session quit): removed (the menu shows anyway)" 'grep -q "bootmenu.stay: removed (the menu shows anyway)" $W/m.err && [ ! -f $ST ]'
rm -f "$F/k612.boots"; echo "live612@stick" > "$F/bootmenu.last"; echo sp16app > "$NX"; : > "$ST"; cold
check "stay + next=<id>: that app as picked, stay ignored and removed" '[ "$(chosen)" = sp16app ] && grep -q "bootmenu.stay: without bootmenu.next=menu: ignored" $W/m.err && [ ! -f $ST ] && [ ! -f $NX ]'
mkdir -p "$W/ro"; "$B" list --folder "$F" > /dev/null 2>&1; : > "$ST"; "$B" resolve --no-last --folder "$F" --choice "$W/ro/c.sh" sp16app 2>/dev/null
check "list / resolve never take stay" '[ -f $ST ]'
rm -f "$ST" "$NX" "$F/k612.boots"
rm -f "$NX" "$F/k612.boots" "$F/bootfail"; printf 'default=sp16app\n' > "$F/bootmenu.conf"

# neutral menu + per-app splash (BOOT_SPEC 14.7)
mkbmp() {   # mkbmp FILE W H BPP [R G B]: an uncompressed BMP filled with one colour
  python3 -I -c 'import struct,sys
f,w,h,bpp=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]),int(sys.argv[4]); r,g,b=(int(x) for x in sys.argv[5:8])
st=(w*bpp//8+3)&~3; px=(bytes([b,g,r]+([255] if bpp==32 else []))*w).ljust(st,b"\0")
H=abs(h); open(f,"wb").write(b"BM"+struct.pack("<IHHI",54+st*H,0,0,54)+struct.pack("<IiiHHIIiiII",40,w,h,1,bpp,0,st*H,2835,2835,0,0)+px*H)' "$1" "$2" "$3" "$4" "${5:-10}" "${6:-200}" "${7:-30}"
}
ember() {   # count pixels of the EMBER16 orange (#E8622C, +-12) in a PPM
  python3 -I -c 'import sys
d=open(sys.argv[1],"rb").read(); i=0
for _ in range(4):
    while d[i:i+1].isspace(): i+=1
    while not d[i:i+1].isspace(): i+=1
i+=1; p=d[i:]; n=0
for k in range(0,len(p),3):
    if abs(p[k]-232)<13 and abs(p[k+1]-98)<13 and abs(p[k+2]-44)<13: n+=1
print(n)' "$1"
}
px() { python3 -I -c 'import sys
d=open(sys.argv[1],"rb").read(); h=d.split(b"\n",1)[0].split(); off=len(d)-800*480*3; x,y=int(sys.argv[2]),int(sys.argv[3]); k=off+(y*800+x)*3
print("%d,%d,%d"%(d[k],d[k+1],d[k+2]))' "$1" "$2" "$3"; }
mkbmp "$F/apps/sp16app/splash.bmp" 800 480 24 10 200 30
printf 'name=EMBER16\ndescription=For the TORAIZ SP-16\nversion=1.1.1\nkernel=stock\nsplash=splash.bmp\n' > "$F/apps/sp16app/app.ini"
mkbmp "$F/apps/hf612/top.bmp" 800 -480 32 40 50 60
printf 'name=HARD FLOAT\nkernel=6.12\nsplash=top.bmp\n' > "$F/apps/hf612/app.ini"
mkbmp "$F/apps/tool/small.bmp" 640 480 24
printf 'name=SCRIPT TOOL\nexe=run.sh\nsplash=small.bmp\n' > "$F/apps/tool/app.ini"
echo "not a picture" > "$F/apps/junky/junk.bmp"; printf 'splash=junk.bmp\n' > "$F/apps/junky/app.ini"
printf 'name=LONG LINE OK\nsplash=../sp16app/splash.bmp\n' > "$F/apps/longline/app.ini"
"$B" list --folder "$F" > /dev/null 2> "$W/s.err"
check "splash 640x480 refused with a reason" 'grep -q "tool: splash .*small.bmp: 640x480, not 800x480 (ignored)" $W/s.err'
check "splash garbage refused" 'grep -q "junky: splash .*junk.bmp: not a BMP (ignored)" $W/s.err'
check "splash=.. refused" 'grep -q "longline: splash=../sp16app/splash.bmp is not allowed" $W/s.err'
"$B" resolve --no-last --folder "$F" --choice "$W/s.sh" sp16app 2>/dev/null
check "a good splash reaches the runner" 'grep -q "^E16_SPLASH=.*/apps/sp16app/splash.bmp" $W/s.sh'
"$B" resolve --no-last --folder "$F" --choice "$W/s.sh" tool 2>/dev/null
check "a refused splash is not passed on" 'grep -q "^E16_SPLASH='"''"'$" $W/s.sh'
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "sp16app@stick" > "$F/bootmenu.last"
"$B" menu --folder "$F" --choice "$W/s.sh" --render-launch "$W/launch.ppm" 2>/dev/null
check "auto-start (stock app): its splash is the launch screen" '[ "$(px $W/launch.ppm 400 240)" = "10,200,30" ]'
echo "hf612@stick" > "$F/bootmenu.last"; rm -f "$F/k612.boots"
"$B" menu --folder "$F" --choice "$W/s.sh" --render-launch "$W/launch.ppm" 2>/dev/null
check "6.12 auto-start: the splash (top-down 32-bit BMP) after the notice" '[ "$(px $W/launch.ppm 10 10)" = "40,50,60" ]'
cp "$F/apps/sp16app/splash.bmp" "$W/s.bmp"; sips -s format png "$W/s.bmp" --out "$F/apps/hf612/top.png" > /dev/null 2>&1 \
  && { printf 'name=HARD FLOAT\nkernel=6.12\nsplash=top.png\n' > "$F/apps/hf612/app.ini"; rm -f "$F/k612.boots"
       "$B" menu --folder "$F" --choice "$W/s.sh" --render-launch "$W/launch.ppm" 2>/dev/null
       check "a PNG splash works too" '[ "$(px $W/launch.ppm 400 240)" = "10,200,30" ]'; }
"$B" menu --folder "$F" --choice "$W/s.sh" --always-menu --keys "down,down,down,down,push" --render-launch "$W/launch.ppm" 2>/dev/null
check "no splash: the neutral Starting screen" 'grep -q "^E16_ID='"'"'tool'"'"'" $W/s.sh && [ "$(px $W/launch.ppm 400 240)" != "10,200,30" ] && [ "$(px $W/launch.ppm 5 5)" = "21,23,27" ]'
"$B" menu --folder "$F" --choice "$W/s.sh" --always-menu --font "$FONT" --render "$W/n.ppm" 2>/dev/null
rm -f "$F/k612.boots"; "$B" menu --folder "$F" --choice "$W/s.sh" --font "$FONT" --keys "push" --render "$W/n2.ppm" 2>/dev/null
check "neutral: no EMBER16 orange in the menu or the notice" '[ "$(ember $W/n.ppm)" = 0 ] && [ "$(ember $W/n2.ppm)" = 0 ]'
rm -f "$F/k612.boots"; printf 'default=sp16app\n' > "$F/bootmenu.conf"

# [menu612] the menu on Linux 6.12 (docs/BOOT_612_MENU.md): run by the 6.12 init after a deliberate quit, answers in
# BOOTMENU_NEXT_FILE, beats in BOOTMENU_BEAT_FILE; always the list, the cursor on the app that quit
m612() { q=$1; shift; rm -f "$W/next612" "$W/beat612"
  env BOOTMENU_ROLE=menu BOOTMENU_QUIT_APP="$q" BOOTMENU_NEXT_FILE="$W/next612" BOOTMENU_BEAT_FILE="$W/beat612" BOOTMENU_STICK="$F" \
    "$B" menu612 "$@" 2> "$W/m612.err"; }
printf 'show_official=1\n' > "$F/bootmenu.conf"; echo "sp16app@stick" > "$F/bootmenu.last"; echo 2 > "$F/k612.boots"; : > "$ST"; echo menu > "$NX"
m612 hf612 --keys "push" --render-launch "$W/l612.ppm"
check "menu612: exit 0, the app that quit is under the cursor" '[ $? = 0 ] && [ "$(cat $W/next612)" = hf612 ] && grep -q "after hf612 quit (the cursor on it)" $W/m612.err'
check "menu612: bootmenu.last, k612.boots 0, bootmenu.stay removed" '[ "$(cat $F/bootmenu.last)" = hf612@stick ] && [ "$(cat $F/k612.boots)" = 0 ] && [ ! -e $ST ]'
check "menu612: bootmenu.next is not read or touched (6.12 has none)" '[ "$(cat $NX)" = menu ]'
check "menu612: a 6.12 pick shows its splash" '[ "$(px $W/l612.ppm 400 240)" = "10,200,30" ] || [ "$(px $W/l612.ppm 10 10)" = "40,50,60" ]'
check "menu612: heartbeat written" 'grep -q "^[0-9][0-9]*$" $W/beat612'
check "menu612: no countdown, no MODE wait" '! grep -q "notice\|MODE" $W/m612.err'
m612 sp16app --keys "play" --render-launch "$W/l612s.ppm"
check "menu612: a stock-kernel app: its id, the Restarting screen (not its splash)" '[ "$(cat $W/next612)" = sp16app ] && [ "$(px $W/l612s.ppm 5 5)" = "21,23,27" ] && grep -q "needs a restart" $W/m612.err'
m612 hf612 --keys "back,back"
check "menu612: BACK twice = official, listed without stock's program" '[ "$(cat $W/next612)" = official ] && [ "$(cat $F/bootmenu.last)" = official@official ]'
printf 'show_official=1\ndefault=sp16app\n' > "$F/bootmenu.conf"
m612 nosuch --keys "push"
check "menu612: an unknown quit app: the cursor on the default" '[ "$(cat $W/next612)" = sp16app ] && grep -q "after nosuch quit (not in the list)" $W/m612.err'
check "menu612: hidden apps are not offered" '! grep -q "hide" $W/next612'
m612 hf612 --font "$FONT" --keys "" --render "$W/m612.ppm"
check "menu612: neutral (no EMBER16 orange)" '[ "$(ember $W/m612.ppm)" = 0 ]'
rm -f "$NX" "$ST" "$F/k612.boots"; printf 'default=sp16app\n' > "$F/bootmenu.conf"

# a picture of the menu (for a look, not checked) when the font is here
[ -f private/decker.ttf ] && "$B" menu --folder "$F" --always-menu --keys "down,down" --font private/decker.ttf --render "$W/menu.ppm" 2>/dev/null \
  && echo "menu picture: $W/menu.ppm"
# the countdown's input rule (boot/notice_gate.h, the unit's code without the panel): the phantom touch of 2026-12-20
cc -O1 -g $SAN -Wall -Wextra -o "$W/notice_gate_test" tools/notice_gate_test.c && "$W/notice_gate_test" || FAILS=$((FAILS+1))
echo "boot612_test (menu): $PASS passed, $FAILS failed"
# INSTALL TO INTERNAL / UPDATE / ROLLBACK / REMOVE (tools/boot_install_test.sh, the same binary)
sh tools/boot_install_test.sh "$W/install" "$B" || FAILS=$((FAILS+1))

# ---- the launcher under the unit's kind of shell ----
LF=0
if command -v docker >/dev/null 2>&1; then
  for img in "busybox:latest sh" "sp16-app-tc:native dash"; do
    set -- $img
    if docker image inspect "$1" >/dev/null 2>&1; then
      docker run --rm -v "$PWD/boot:/b:ro" -v "$PWD/tools:/t:ro" "$1" "$2" /t/boot612_launch_test.sh /b/launch612.sh /tmp/w || LF=1
      docker run --rm -v "$PWD/boot:/b:ro" -v "$PWD/tools:/t:ro" "$1" "$2" /t/bootorder_test.sh /b/autoexec.sh /tmp/w || LF=1
    else echo "note: no docker image $1 (skipped)"; fi
  done
else echo "note: no docker: the launcher test did not run"; fi
[ $FAILS = 0 ] && [ $LF = 0 ]
