#!/bin/sh
# [bootinstall] Ember16 boot: RUN FROM USB / INSTALL TO INTERNAL / UPDATE / ROLLBACK / REMOVE (user 2026-12-19), on
# this computer, with a fake stick and a fake eMMC.
#   usage: tools/boot_install_test.sh <scratch> [<host menu binary>]
# Without a binary it builds the Mac menu (with the sanitizers). Covers: install, update, same version, rollback,
# remove (with cancel), out of space, a corrupt copy (bad .sha256 and a byte flipped after the copy), power loss mid-copy
# / mid-swap / mid-rollback (start-up recovery), a folder without app.ini left alone, the shared kernel copy, the
# countdown never firing on an action screen, touch and pads, the stick's programs in an internal session, and nothing outside
# apps/<id>, kernel/, .install/ changed.
set -e
cd "$(dirname "$0")/.."
W=${1:?usage: tools/boot_install_test.sh <scratch> [binary]}
mkdir -p "$W"; W=$(cd "$W" && pwd)
B=$2
if [ -z "$B" ]; then
  SAN=${SAN:--fsanitize=address,undefined}
  cc -O1 -g $SAN -Wall -Wextra -Wno-unused-parameter -Wno-unused-variable -Wno-unused-function -DE16_HOST -I/opt/homebrew/include/freetype2 -I/usr/include/freetype2 \
     -o "$W/ember16boot_host" boot/ember16boot.c boot/e16install.c src/gfx.c src/png.c src/text.c -L/opt/homebrew/lib -lfreetype -lz -lm
  B=$W/ember16boot_host
fi
PASS=0; FAILS=0
check() { if eval "$2"; then PASS=$((PASS+1)); else FAILS=$((FAILS+1)); echo "FAIL: $1"; [ -n "$DEBUG" ] && grep -v "skip\|font" "$W/m.err" | tail -8; fi; return 0; }
elf() { mkdir -p "$(dirname "$1")"; printf '\177ELF\001\001\001\000\000\000\000\000\000\000\000\000\002\000\050\000' > "$1"; }
sha() { shasum -a 256 "$1" | cut -d' ' -f1; }
same() { diff -r "$1" "$2" > /dev/null 2>&1; }
ver() { sed -n 's/^version=//p' "$1/app.ini" 2>/dev/null; }

U=$W/usb; E=$W/emmc; I=$E/sp16boot
rm -rf "$U" "$E" "$W"/ember-* "$W"/kernel-* "$W"/k612-*; mkdir -p "$U/apps" "$I"
# the stick: EMBER16 (stock kernel) with a file that has a .sha256, a 6.12 app, the shared kernel
elf "$U/apps/ember/ember"
printf 'name=EMBER16\nversion=1.1.1\nkernel=stock\n' > "$U/apps/ember/app.ini"
mkdir -p "$U/apps/ember/bin"; head -c 3000000 /dev/urandom > "$U/apps/ember/bin/data.bin"
echo "$(sha "$U/apps/ember/bin/data.bin")  data.bin" > "$U/apps/ember/bin/data.bin.sha256"
echo "readme" > "$U/apps/ember/README.txt"
mkdir -p "$U/apps/k612"; echo '#!/bin/sh' > "$U/apps/k612/run.sh"
printf 'name=K612 APP\nversion=0.5\nkernel=6.12\nexe=run.sh\n' > "$U/apps/k612/app.ini"
mkdir -p "$U/kernel"; head -c 700000 /dev/urandom > "$U/kernel/zImage-sp16-dtb"; head -c 9000 /dev/urandom > "$U/kernel/kexec_ram.ko"
for f in zImage-sp16-dtb kexec_ram.ko; do echo "$(sha "$U/kernel/$f")  $f" > "$U/kernel/$f.sha256"; done
# the eMMC: things that are not ours and must never change
mkdir -p "$E/PIONEER DJ SAMPLER/PROJECT"; echo "user project" > "$E/PIONEER DJ SAMPLER/PROJECT/a.prj"
mkdir -p "$I/data/ember"; echo "my data" > "$I/data/ember/song.txt"
mkdir -p "$I/apps/other"; elf "$I/apps/other/other"; printf 'name=OTHER APP\nversion=9\n' > "$I/apps/other/app.ini"
mkdir -p "$I/apps/foreign"; echo "not an app" > "$I/apps/foreign/notes.txt"
mkdir -p "$I/.install"; echo keep > "$I/.install/not ours.txt"
echo "sp16boot" > "$I/bootmenu.conf"
outside() {   # a fingerprint of everything outside apps/<ember|k612|foreign>, kernel/, .install/ (and the logs we write)
  ( cd "$E" && find . -type f ! -path './sp16boot/apps/ember/*' ! -path './sp16boot/apps/k612/*' ! -path './sp16boot/kernel/*' \
      ! -path './sp16boot/.install/*' ! -name autoexec.bin ! -name 'bootmenu.*' ! -name bootmenu.last ! -name 'k612.boots' | sort | while read -r f; do echo "$f $(sha "$f")"; done )
}
echo "the menu" > "$U/autoexec.bin"; echo 5 > "$U/bootmenu.version"      # (a 6.12 app takes them along: checked apart, below)
BEFORE=$(outside)
FOREIGN=$(sha "$I/apps/foreign/notes.txt")

# 1. SHA-256 against shasum
check "sha256 = shasum -a 256" '[ "$("$B" sha256 "$U/apps/ember/bin/data.bin" 2>/dev/null)" = "$(sha "$U/apps/ember/bin/data.bin")" ]'
: > "$W/empty"; check "sha256 of an empty file" '[ "$("$B" sha256 "$W/empty" 2>/dev/null)" = e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855 ]'

# the stick session (the menu from the stick, the eMMC as --internal); the keys run out on the result screen = no choice
stick() { rm -f "$W/m.sh" "$U/bootmenu.last"; "$B" menu --folder "$U" --internal "$I" --choice "$W/m.sh" --always-menu "$@" 2> "$W/m.err"; }
emmc() { rm -f "$W/m.sh" "$I/bootmenu.last"; "$B" menu --folder "$I" --internal "$I" --usb "$U" --choice "$W/m.sh" --always-menu "$@" 2> "$W/m.err"; }
chosen() { sed -n "s/^E16_ID='\(.*\)'$/\1/p" "$W/m.sh" 2>/dev/null; }

# 2. INSTALL from the stick session (rows: EMBER16, K612 APP; actions: RUN FROM USB / INSTALL TO INTERNAL / BACK)
stick --keys "push" || true
check "a stick app offers RUN FROM USB / INSTALL TO INTERNAL" 'grep -q "ember@stick: actions RUN FROM USB / INSTALL TO INTERNAL / BACK | NOT ON THE INTERNAL STORAGE YET" $W/m.err'
check "keys running out on an action screen: no choice, nothing installed" '[ ! -f $W/m.sh ] && [ ! -d $I/apps/ember ]'
stick --keys "push,down,push" || true
check "install: the folder is on the internal storage, identical" 'same $U/apps/ember $I/apps/ember'
check "install: no .new left, nothing chosen" '[ ! -e $I/.install/ember.new ] && [ ! -f $W/m.sh ] && grep -q "result: INSTALLED" $W/m.err'
check "install: no .prev for a first install" '[ ! -e $I/.install/ember.prev ]'
# 3. the same version: info only
stick --keys "push" || true
check "same version: info, no INSTALL/UPDATE" 'grep -q "ember@stick: actions RUN FROM USB / BACK | THE SAME VERSION IS INSTALLED: 1.1.1" $W/m.err'
"$B" list --folder "$U" --internal "$I" > "$W/l.txt" 2>/dev/null
check "the internal copy is listed in the stick session" 'grep -q "^ember@internal	EMBER16	" $W/l.txt'
check "the other storage's app never resolves" '! "$B" resolve --no-last --folder $U --internal $I --choice $W/r.sh other 2>/dev/null'
# 4. same version number, other files
echo "changed" >> "$U/apps/ember/README.txt"
stick --keys "push" || true
check "same version number, different files: UPDATE offered" 'grep -q "actions RUN FROM USB / UPDATE FROM USB / BACK | SAME VERSION NUMBER (1.1.1), DIFFERENT FILES" $W/m.err'
# 5. UPDATE to 1.1.2
cp -R "$I/apps/ember" "$W/ember-1.1.1"
sed -i '' 's/1.1.1/1.1.2/' "$U/apps/ember/app.ini"
stick --keys "push" || true
check "a newer version: UPDATE FROM USB with both versions" 'grep -q "UPDATE FROM USB / BACK | INTERNAL 1.1.1   ->   USB STICK 1.1.2" $W/m.err'
stick --keys "push,down,push" || true
check "update: the new version in place" 'same $U/apps/ember $I/apps/ember && grep -q "result: UPDATED" $W/m.err'
check "update: the old version kept as .install/ember.prev" 'same $W/ember-1.1.1 $I/.install/ember.prev'
cp -R "$I/apps/ember" "$W/ember-1.1.2"
# 6. ROLLBACK from the internal session (actions RUN / ROLLBACK / REMOVE / BACK)
emmc --keys "push" || true
check "internal app: RUN / ROLLBACK / REMOVE / BACK" 'grep -q "ember@stick: actions RUN / ROLLBACK / REMOVE / BACK" $W/m.err'
check "internal session lists the stick apps" '"$B" list --folder $I --internal $I --usb $U 2>/dev/null | grep -q "^k612@usb	"'
emmc --keys "push,down,push" || true
check "rollback: 1.1.1 back in place, 1.1.2 is the backup" 'same $W/ember-1.1.1 $I/apps/ember && same $W/ember-1.1.2 $I/.install/ember.prev && grep -q "result: ROLLED BACK" $W/m.err'
emmc --keys "push,down,push" || true
check "rollback again: back to 1.1.2" 'same $W/ember-1.1.2 $I/apps/ember && same $W/ember-1.1.1 $I/.install/ember.prev'
# 7. the internal session sees the stick: same version -> info, nothing to do
emmc --keys "down,push" || true
check "internal session: the stick's copy, same version: RUN FROM USB and the info" 'grep -q "ember@usb: actions RUN FROM USB / BACK | THE SAME VERSION IS INSTALLED: 1.1.2" $W/m.err'
emmc --keys "play" || true
check "PLAY starts the internal app at once" '[ "$(chosen)" = ember ]'
stick --keys "down,down,play" || true   # rows: EMBER16 (stick), EMBER16 (internal), K612 APP
check "PLAY on a stick app in the stick session starts it" '[ "$(chosen)" = k612 ]'

# 8. out of space (the copy is ~3 MB + the 20 MB margin)
sed -i '' 's/1.1.2/1.1.3/' "$U/apps/ember/app.ini"
r=$(E16_TEST_FREE_MB=12 "$B" install --internal "$I" --from "$U/apps/ember" ember 2>/dev/null) || true
check "out of space: a plain message" '[ "$r" = "Not enough space: needs 23 MB, 12 MB free." ]'
check "out of space: nothing changed" 'same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.new ]'
( export E16_TEST_FREE_MB=12; stick --keys "push,down,push" ) || true
check "out of space on screen: NOT UPDATED with the message" 'grep -q "result: NOT UPDATED: Not enough space: needs 23 MB, 12 MB free." $W/m.err'

# 9. a corrupt copy: the stick's .sha256 does not match, and a byte flipped after the copy; the old one is kept
cp "$U/apps/ember/bin/data.bin.sha256" "$W/good.sha256"
echo "0000000000000000000000000000000000000000000000000000000000000000  data.bin" > "$U/apps/ember/bin/data.bin.sha256"
r=$("$B" install --internal "$I" --from "$U/apps/ember" ember 2>/dev/null) || true
check "sha mismatch: refused, the old version kept, no .new" 'echo "$r" | grep -q "does not match its .sha256" && same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.new ]'
cp "$W/good.sha256" "$U/apps/ember/bin/data.bin.sha256"
r=$(E16_TEST_CORRUPT=README.txt "$B" install --internal "$I" --from "$U/apps/ember" ember 2>/dev/null) || true
check "a byte flipped after the copy: refused, the old version kept" 'echo "$r" | grep -q "reads back different" && same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.new ]'
check "the backup is untouched by a failed update" 'same $W/ember-1.1.1 $I/.install/ember.prev'

# 10. power loss mid-copy: a .new is left; the next menu start deletes it, the old one stays
( E16_TEST_DIE_AFTER=2 "$B" install --internal "$I" --from "$U/apps/ember" ember > /dev/null 2>&1 ) || true
check "power loss mid-copy: a .new is left, the old one in place" '[ -d $I/.install/ember.new ] && same $W/ember-1.1.2 $I/apps/ember'
stick --keys "" || true
check "next menu start: the unfinished .new deleted, the old one stays" '[ ! -e $I/.install/ember.new ] && same $W/ember-1.1.2 $I/apps/ember && grep -q "unfinished copy" $W/m.err'
# 11. power loss between the two renames of the swap
( E16_TEST_DIE_AT=swap "$B" install --internal "$I" --from "$U/apps/ember" ember > /dev/null 2>&1 ) || true
check "power loss in the swap: apps/ember gone, the old one in .prev" '[ ! -e $I/apps/ember ] && same $W/ember-1.1.2 $I/.install/ember.prev'
r=$("$B" recover --internal "$I" 2>/dev/null)
check "recovery: the old version put back, .new and the marker gone" 'same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.new ] && [ ! -e $I/.install/ember.swap ]'
# the installed version cannot be put back at the first try: nothing is dropped, a later start does it
left() { rm -rf "$I/apps/ember" "$I/.install"/ember.*; cp -R "$W/ember-1.1.2" "$I/.install/ember.$1"; echo "$2" > "$I/.install/ember.swap"; }
left prev old
if [ "$(id -u)" != 0 ]; then
  chmod 555 "$I/apps"; "$B" recover --internal "$I" > /dev/null 2>&1; "$B" recover --internal "$I" > /dev/null 2>&1; chmod 755 "$I/apps"
  check "recovery that fails twice: the backup and the marker stay" 'same $W/ember-1.1.2 $I/.install/ember.prev && [ -f $I/.install/ember.swap ]'
fi
"$B" recover --internal "$I" > /dev/null 2>&1
check "the next one puts it back" 'same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.swap ]'
left prev none; "$B" recover --internal "$I" > /dev/null 2>&1
check "a backup without its app and with a marker is no cut REMOVE: put back" 'same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.swap ]'
left new old; "$B" recover --internal "$I" > /dev/null 2>&1
check "only the new version is left of a swap: put in place, not deleted" 'same $W/ember-1.1.2 $I/apps/ember && [ ! -e $I/.install/ember.swap ]'
rm -rf "$I/apps/ember" "$I/.install"/ember.*; cp -R "$W/ember-1.1.2" "$I/apps/ember"
# 12. power loss in a rollback
"$B" install --internal "$I" --from "$U/apps/ember" ember 2>/dev/null
cp -R "$I/apps/ember" "$W/ember-1.1.3"
( E16_TEST_DIE_AT=rollback "$B" rollback --internal "$I" ember > /dev/null 2>&1 ) || true
check "power loss in a rollback: apps/ember gone for a moment" '[ ! -e $I/apps/ember ]'
emmc --keys "" || true
check "recovery after a cut rollback: the current version back, its backup kept" 'same $W/ember-1.1.3 $I/apps/ember && same $W/ember-1.1.2 $I/.install/ember.prev && [ ! -e $I/.install/ember.old ]'

# 13. a folder without app.ini is not ours: never replaced or deleted
mkdir -p "$U/apps/foreign"; elf "$U/apps/foreign/foreign"; printf 'name=FOREIGN\n' > "$U/apps/foreign/app.ini"
r=$("$B" install --internal "$I" --from "$U/apps/foreign" foreign 2>/dev/null) || true
check "install over a folder without app.ini: refused" 'echo "$r" | grep -q "has no app.ini: it is not an app folder, so it was left alone" && [ "$(sha $I/apps/foreign/notes.txt)" = $FOREIGN ] && [ ! -e $I/apps/foreign/app.ini ]'
r=$("$B" remove --internal "$I" foreign 2>/dev/null) || true
check "remove of a folder without app.ini: refused" 'echo "$r" | grep -q "left alone" && [ -f $I/apps/foreign/notes.txt ]'
stick --keys "down,down,push" || true
check "on screen: the stick app says the internal folder is not an app folder" 'grep -q "foreign@stick: actions RUN FROM USB / BACK | THE INTERNAL apps/foreign HAS NO app.ini" $W/m.err'
rm -rf "$U/apps/foreign"
check ".install/ is never listed, unknown files in it left alone" '! "$B" list --folder $I 2>/dev/null | cut -f1 | grep -q install && [ -f "$I/.install/not ours.txt" ]'

# 14. REMOVE with a confirm (CANCEL first)
emmc --keys "push,down,down,push,push" || true
check "remove: CANCEL keeps it" '[ -d $I/apps/ember ] && grep -q "ember@stick: actions RUN / ROLLBACK / REMOVE / BACK" $W/m.err'
emmc --keys "push,down,down,push,down,push" || true
check "remove: gone with its backup, its data kept" '[ ! -e $I/apps/ember ] && [ ! -e $I/.install/ember.prev ] && [ ! -e $I/.install/ember.del ] && [ -f $I/data/ember/song.txt ] && grep -q "result: REMOVED" $W/m.err'

# a REMOVE cut short: the app gone, its backup (and a half-deleted .del) left; the next start clears both
cp -R "$W/ember-1.1.1" "$I/.install/ember.prev"; mkdir -p "$I/.install/ember.del/bin"; echo x > "$I/.install/ember.del/bin/x"
"$B" recover --internal "$I" > /dev/null 2>&1
check "recovery after a cut REMOVE: the orphan backup and the .del gone, nothing listed" '[ ! -e $I/.install/ember.prev ] && [ ! -e $I/.install/ember.del ] && [ ! -e $I/apps/ember ]'

# 15. the shared 6.12 kernel with a kernel=6.12 app (rows: EMBER16, K612 APP, OTHER APP@internal)
check "kernel offered when the internal storage has none" '[ "$("$B" kernel-offer --internal $I --kernel $U/kernel 2>/dev/null)" = offer ]'
stick --keys "down,push" || true
check "the 6.12 app's screen says the stick has a kernel" 'grep -q "k612@stick: actions RUN FROM USB / INSTALL TO INTERNAL / BACK | NOT ON THE INTERNAL STORAGE YET | THE STICK ALSO HAS A LINUX 6.12 KERNEL" $W/m.err'
stick --keys "down,push,down,push,push" || true
check "install + COPY THE KERNEL TOO: app and kernel in place" 'same $U/apps/k612 $I/apps/k612 && same $U/kernel $I/kernel && grep -q "result: INSTALLED" $W/m.err'
check "kernel no longer offered" '[ "$("$B" kernel-offer --internal $I --kernel $U/kernel 2>/dev/null)" = no ]'
# [internal start] the menu itself and the default go along; a newer internal menu stays; other lines of bootmenu.conf stay
B1=$W/ib; rm -rf "$B1"; mkdir -p "$B1/stick" "$B1/root"; echo menuNEW > "$B1/stick/autoexec.bin"; echo 5 > "$B1/stick/bootmenu.version"; printf 'timeout=3\ndefault=sp16app\nssh=0' > "$B1/root/bootmenu.conf"; echo menuOLD > "$B1/root/autoexec.bin"
mkdir -p "$B1/root/apps"
check "install-boot: the menu, its number and the default; the old menu kept, other lines kept" '"$B" install-boot --internal "$B1/root" --from "$B1/stick" sp16app612 > /dev/null 2>&1 && [ "$(cat $B1/root/autoexec.bin)" = menuNEW ] && [ "$(cat $B1/root/autoexec.bin.prev)" = menuOLD ] && [ "$(cat $B1/root/bootmenu.version)" = 5 ] && [ "$(cat $B1/root/bootmenu.conf)" = "$(printf "timeout=3\ndefault=sp16app612\nssh=0")" ]'
echo menuOLDER > "$B1/stick/autoexec.bin"; echo 4 > "$B1/stick/bootmenu.version"
check "install-boot: an older menu never replaces a newer one" '"$B" install-boot --internal "$B1/root" --from "$B1/stick" sp16app612 > /dev/null 2>&1 && [ "$(cat $B1/root/autoexec.bin)" = menuNEW ]'
mkdir -p "$B1/root/apps/driftos"; echo name=D > "$B1/root/apps/driftos/app.ini"; printf 'default=driftos\n' > "$B1/root/bootmenu.conf"
check "install-boot: the player's own default stays while that app is there" '"$B" install-boot --internal "$B1/root" --from "$B1/stick" sp16app612 > /dev/null 2>&1 && [ "$(cat $B1/root/bootmenu.conf)" = default=driftos ]'
rm -rf "$B1/root"; mkdir -p "$B1/root/apps"; check "install-boot: a unit that never had the menu" '"$B" install-boot --internal "$B1/root" --from "$B1/stick" sp16app612 > /dev/null 2>&1 && [ -f $B1/root/autoexec.bin ] && [ "$(cat $B1/root/bootmenu.conf)" = default=sp16app612 ]'
# a stick copied on a Mac: ._ files beside every file, .DS_Store
printf 'Mac OS X' > "$U/kernel/._zImage-sp16-dtb.sha256"; printf 'Mac' > "$U/apps/k612/._run.sh"; printf 'x' > "$U/apps/k612/.DS_Store"; rm -rf "$W/mac"; mkdir -p "$W/mac/sp16boot"
check "a stick copied on a Mac installs, without the Mac's own files" '"$B" install --internal "$W/mac/sp16boot" --from "$U/apps/k612" --kernel "$U/kernel" k612 > "$W/mac.txt" 2>&1; [ -f "$W/mac/sp16boot/apps/k612/run.sh" ] && [ -f "$W/mac/sp16boot/kernel/zImage-sp16-dtb" ] && [ -z "$(find "$W/mac" -name "._*" -o -name .DS_Store)" ]'
rm -f "$U/kernel/._zImage-sp16-dtb.sha256" "$U/apps/k612/._run.sh" "$U/apps/k612/.DS_Store"
echo "kept" > "$I/kernel/notes.txt"; cp -R "$I/kernel" "$W/kernel-1"
head -c 700000 /dev/urandom > "$U/kernel/zImage-sp16-dtb"; echo "$(sha "$U/kernel/zImage-sp16-dtb")  zImage-sp16-dtb" > "$U/kernel/zImage-sp16-dtb.sha256"
sed -i '' 's/0.5/0.6/' "$U/apps/k612/app.ini"
stick --keys "down,push,down,push,down,push" || true
check "APP ONLY: the kernel untouched" 'same $W/kernel-1 $I/kernel && [ "$(ver $I/apps/k612)" = 0.6 ]'
sed -i '' 's/0.6/0.7/' "$U/apps/k612/app.ini"
stick --keys "down,push,down,push,push" || true
check "kernel update: new image in, notes.txt kept, the old kernel as .install/@kernel.prev" '[ "$(sha $I/kernel/zImage-sp16-dtb)" = "$(sha $U/kernel/zImage-sp16-dtb)" ] && [ -f $I/kernel/notes.txt ] && same $W/kernel-1 "$I/.install/@kernel.prev"'
head -c 700000 /dev/urandom > "$U/kernel/zImage-sp16-dtb"   # its .sha256 is now wrong
sed -i '' 's/0.7/0.8/' "$U/apps/k612/app.ini"; cp -R "$I/kernel" "$W/kernel-2"; cp -R "$I/apps/k612" "$W/k612-07"
r=$("$B" install --internal "$I" --from "$U/apps/k612" --kernel "$U/kernel" k612 2>/dev/null) || true
check "a kernel that fails its .sha256: nothing changed (app and kernel)" 'echo "$r" | grep -q "zImage-sp16-dtb does not match its .sha256" && same $W/kernel-2 $I/kernel && same $W/k612-07 $I/apps/k612'
cp "$U/kernel/zImage-sp16-dtb" "$W/zimage"; cp "$I/kernel/zImage-sp16-dtb" "$U/kernel/"; head -c 9000 /dev/urandom > "$U/kernel/kexec_ram.ko"; mv "$U/kernel/kexec_ram.ko.sha256" "$W/ko.sha256"
r=$("$B" install --internal "$I" --from "$U/apps/k612" --kernel "$U/kernel" k612 2>/dev/null) || true
check "a new kernel file without its .sha256: refused, the internal one keeps its own" 'echo "$r" | grep -q "kexec_ram.ko does not match its .sha256" && same $W/kernel-2 $I/kernel && same $W/k612-07 $I/apps/k612'
cp "$W/zimage" "$U/kernel/zImage-sp16-dtb"; mv "$W/ko.sha256" "$U/kernel/kexec_ram.ko.sha256"

# 16. the internal storage not mounted
r=$(E16_TEST_NOT_MOUNTED=1 "$B" install --internal "$I" --from "$U/apps/ember" ember 2>/dev/null) || true
check "not mounted: refused with a plain message" '[ "$r" = "The internal storage is not ready (not mounted)." ] && [ ! -e $I/apps/ember ]'

# 17. touch and pads; the 5 s countdown never fires on an action screen
stick --keys "tap:400:120,tap:400:286" || true
check "touch: tap the row, then INSTALL TO INTERNAL" 'same $U/apps/ember $I/apps/ember && grep -q "result: INSTALLED" $W/m.err'
"$B" remove --internal "$I" ember 2>/dev/null
stick --keys "push,pad:1" || true
check "pads: pad 2 = the second action (INSTALL)" 'same $U/apps/ember $I/apps/ember'
echo "ember@stick" > "$U/bootmenu.last"; printf 'show_official=1\n' > "$U/bootmenu.conf"
rm -f "$W/m.sh"; "$B" menu --folder "$U" --internal "$I" --choice "$W/m.sh" --keys "push,push" 2> "$W/m.err" || true
check "countdown interrupted, then an action screen: no auto-start, no choice" 'grep -q "notice interrupted: the menu" $W/m.err && [ ! -f $W/m.sh ] && ! grep -q "MODE not held" $W/m.err'
rm -f "$U/bootmenu.last" "$U/bootmenu.conf"
check "without --internal: PUSH starts at once (as before)" '"$B" menu --folder "$U" --choice "$W/m.sh" --always-menu --keys "push" 2>/dev/null; [ "$(chosen)" = ember ]'

# 18. an internal session starts the programs on the stick: the stick is their session folder
var() { sed -n "s/^$1='\(.*\)'$/\1/p" "$W/m.sh" 2>/dev/null; }
S2=$W/s2; rm -rf "$S2"; mkdir -p "$S2/usb/apps" "$S2/emmc/sp16boot/apps"
U0=$U; I0=$I; U=$S2/usb; I=$S2/emmc/sp16boot
elf "$U/apps/both/both"; printf 'name=BOTH\nversion=2\n' > "$U/apps/both/app.ini"
elf "$I/apps/both/both"; printf 'name=BOTH\nversion=1\n' > "$I/apps/both/app.ini"
elf "$U/apps/only/only"; printf 'name=ONLY\nversion=1\n' > "$U/apps/only/app.ini"
mkdir -p "$U/apps/k612"; echo '#!/bin/sh' > "$U/apps/k612/run.sh"; printf 'name=K612 APP\nkernel=6.12\nexe=run.sh\n' > "$U/apps/k612/app.ini"
mkdir -p "$U/only-data"                                     # an older menu's data folder, on the stick only
res() { rm -f "$W/m.sh"; "$B" resolve --no-last --folder "$1" --internal "$I" --usb "$U" --choice "$W/m.sh" "$2" 2>/dev/null; }
cold() { rm -f "$W/m.sh"; "$B" menu --folder "$I" --internal "$I" --usb "$U" --choice "$W/m.sh" "$@" 2> "$W/m.err"; }   # power-on
# rows: BOTH (internal), BOTH (stick), K612 APP (stick), ONLY (stick)
emmc --keys "down,down,down,push" || true
check "a stick-only app offers RUN FROM USB, then INSTALL" 'grep -q "only@usb: actions RUN FROM USB / INSTALL TO INTERNAL / BACK" $W/m.err'
emmc --keys "down,down,down,push,push" || true
check "RUN FROM USB: chosen, the stick is its session folder" '[ "$(chosen)" = only ] && [ "$(var E16_SOURCE)" = usb ] && [ "$(var E16_FOLDER)" = "$U" ] && [ "$(var E16_DIR)" = "$U/apps/only" ]'
check "its data folder is looked up on the stick" '[ "$(var E16_DATA)" = only-data ]'
check "the last choice is kept on the internal storage, with its source" '[ "$(cat $I/bootmenu.last)" = only@usb ] && [ ! -e $U/bootmenu.last ]'
emmc --keys "down,play" || true
check "PLAY starts a stick app at once" '[ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = usb ]'
res "$I" both; check "both have it: the internal copy, in its own folder" '[ "$(var E16_SOURCE)" = stick ] && [ "$(var E16_FOLDER)" = "$I" ]'
res "$I" both@usb; check "both have it: @usb names the stick's" '[ "$(var E16_DIR)" = "$U/apps/both" ]'
res "$I" only; check "only the stick has it: found without a source" '[ "$(var E16_SOURCE)" = usb ]'
check "a stick session never starts an internal app" '! res "$U" both@internal && res "$U" both && [ "$(var E16_FOLDER)" = "$U" ]'
# the next power-on
echo only@usb > "$I/bootmenu.last"; cold || true
check "power-on: the stick app that ran last starts again" '[ "$(chosen)" = only ] && [ "$(var E16_SOURCE)" = usb ]'
printf 'default=both@usb\n' > "$I/bootmenu.conf"; cold || true
check "default=<id>@usb starts the stick's copy" '[ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = usb ]'; rm -f "$I/bootmenu.conf"
echo only@usb > "$I/bootmenu.last"; mv "$U" "$U.away"; cold --keys "up" || true
check "power-on without the stick: the menu, with the reason" 'grep -q "only@usb is on the USB stick: waiting" $W/m.err && grep -q "no USB stick in" $W/m.err && [ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = stick ]'
echo only@usb > "$I/bootmenu.last"; ( sleep 1; mv "$U.away" "$U" ) & E16_TEST_USB_WAIT_MS=8000 cold || true; wait
check "power-on, the stick is mounted a second later: it starts" 'grep -q "the USB stick is in after" $W/m.err && [ "$(chosen)" = only ]'
echo both@stick > "$I/bootmenu.last"; mv "$U" "$U.away"; cold || true; mv "$U.away" "$U"
check "power-on, the last app is inside: no wait for a stick" '! grep -q "waiting for the stick" $W/m.err && [ "$(chosen)" = both ]'
# the stick pulled and put in again while the list is on the screen
emmc --keys "down,down,down,usb:out,play" || true; [ -d "$U.out" ] && mv "$U.out" "$U"
check "the stick pulled at the list: its programs go, the cursor stays on a program that is there" 'grep -q "the USB stick is out: the list again" $W/m.err && [ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = stick ]'
emmc --keys "usb:out,usb:in,down,down,down,play" || true; [ -d "$U.out" ] && mv "$U.out" "$U"
check "put in again: listed again" 'grep -q "the USB stick is in: the list again" $W/m.err && [ "$(chosen)" = only ]'
# Linux 6.12 had the stick as its session folder: the counter and its requests are on the stick
echo 2 > "$U/k612.boots"; echo 1 > "$I/k612.boots"
emmc --keys "down,down,play" || true
check "a 6.12 app from the stick: its own counter reset, the internal one untouched" '[ "$(chosen)" = k612 ] && [ "$(cat $U/k612.boots)" = 0 ] && [ "$(cat $I/k612.boots)" = 1 ]'
echo k612@usb > "$I/bootmenu.last"; echo 2 > "$U/k612.boots"; cold || true
check "its automatic start is counted on the stick" '[ "$(cat $U/k612.boots)" = 3 ] && [ "$(cat $I/k612.boots)" = 1 ]'
echo k612@usb > "$I/bootmenu.last"; echo menu > "$U/bootmenu.next"; : > "$U/bootmenu.stay"; cold --keys "down,play" || true
check "a quit on 6.12 to the menu (bootmenu.next + .stay on the stick): the menu waits" 'grep -q "after a deliberate quit" $W/m.err && [ ! -e $U/bootmenu.next ] && [ ! -e $U/bootmenu.stay ]'
echo k612@usb > "$I/bootmenu.last"; echo both > "$U/bootmenu.next"; cold || true
check "an app asked for on 6.12: the stick's copy" '[ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = usb ] && [ ! -e $U/bootmenu.next ]'
echo both@stick > "$I/bootmenu.last"; echo only > "$U/bootmenu.next"; cold || true
check "a request on some stick is not followed when the last app was inside" '[ "$(chosen)" = both ] && [ -f $U/bootmenu.next ]'
# default=<id>@usb and an installation
echo "the menu" > "$U/autoexec.bin"; elf "$I/apps/new/new"; echo name=NEW > "$I/apps/new/app.ini"
def() { printf 'default=%s\n' "$1" > "$I/bootmenu.conf"; "$B" install-boot --internal "$I" --from "$U" "$2" > /dev/null 2>&1; cat "$I/bootmenu.conf"; }
check "another app installed: the stick's program stays the default" '[ "$(def only@usb new)" = default=only@usb ]'
check "that program itself installed: its internal copy is the default" '[ "$(def both@usb both)" = default=both ]'
check "default=none stays: the player wants the menu" '[ "$(def none new)" = default=none ]'
check "a default that is on no storage gives way" '[ "$(def gone@usb new)" = default=new ] && [ "$(def gone new)" = default=new ]'
rm -rf "$I/bootmenu.conf" "$I/autoexec.bin" "$I/bootmenu.version" "$I/apps/new"
# POWER: every screen above the list, the wait for the stick and the countdown; 7 = the runner switches the unit off
off() { r=0; "$@" || r=$?; [ $r = 7 ] && [ ! -f "$W/m.sh" ]; }
echo both@stick > "$I/bootmenu.last"; check "POWER in the countdown" 'off cold --keys "power,push" && ! grep -q "the menu" $W/m.err'
echo both@stick > "$I/bootmenu.last"; cold --keys "up,down,play" || true
check "any other button in the countdown: the menu" '[ "$(chosen)" = both ] && [ "$(var E16_SOURCE)" = usb ]'
echo only@usb > "$I/bootmenu.last"; mv "$U" "$U.away"
check "POWER in the wait for the stick" 'E16_TEST_USB_WAIT_MS=9000 off cold --keys "power,push" && grep -q "waiting for the stick" $W/m.err && ! grep -q "no USB stick in" $W/m.err'
check "any other button there: the menu, at once" 'E16_TEST_USB_WAIT_MS=9000 cold --keys "up,play"; ! grep -q "no USB stick in" $W/m.err && [ "$(chosen)" = both ]'; mv "$U.away" "$U"
echo both@stick > "$I/bootmenu.last"; printf 'default=default\n' > "$I/bootmenu.conf"
check "default=default is no app: the menu" 'cold --keys "play"; grep -q "no default app: the menu" $W/m.err && [ "$(chosen)" = both ]'; rm -f "$I/bootmenu.conf"
check "POWER on an action screen" 'off emmc --keys "down,down,down,push,power,push,push"'
check "POWER on a question: nothing is removed" 'off emmc --keys "push,down,push,down,power,push,push" && [ -f "$I/apps/both/app.ini" ]'
check "POWER while it copies: finished, then off instead of the result" 'off emmc --keys "down,down,down,push,down,push,busy:power,push" && grep -q "result: INSTALLED" $W/m.err && same "$U/apps/only" "$I/apps/only"'
"$B" remove --internal "$I" only > /dev/null 2>&1 || true; rm -f "$I/bootmenu.conf"; printf '%064d' 0 > "$U/apps/only/only.sha256"
check "POWER while it copies, and the copy fails: off too" 'off emmc --keys "down,down,down,push,down,push,busy:power,push" && grep -q "result: NOT INSTALLED" $W/m.err && [ ! -e "$I/apps/only" ]'; rm -f "$U/apps/only/only.sha256"
check "POWER on a result" 'off emmc --keys "down,down,down,push,down,push,power,push" && grep -q "result: " $W/m.err'; "$B" remove --internal "$I" only 2>/dev/null; rm -f "$I/bootmenu.conf" "$I/autoexec.bin" "$I/bootmenu.version"
U=$U0; I=$I0

# 19. the shared plug-ins: one row, install / update / remove, what is only inside is kept
P3=$W/s3; rm -rf "$P3"; mkdir -p "$P3/usb/apps" "$P3/emmc/sp16boot"; U=$P3/usb; I=$P3/emmc/sp16boot
echo "the menu" > "$U/autoexec.bin"
elf "$U/apps/one/one"; printf 'name=ONE\nversion=1\n' > "$U/apps/one/app.ini"
stick --keys "down,push" || true
check "no plug-ins on the stick: no row" '! grep -q "plug-ins:" $W/m.err'
mkdir -p "$U/Plugins/Set.lv2"; head -c 400000 /dev/urandom > "$U/Plugins/Kerf.clap"; echo ttl > "$U/Plugins/Set.lv2/manifest.ttl"; echo mac > "$U/Plugins/._Kerf.clap"
stick --keys "down,push" || true
check "nothing installed inside: no row either (everything runs from the stick)" '! grep -q "plug-ins:" $W/m.err'
stick --keys "push,down,push" || true
check "an app installed: the result says that the plug-ins are not inside" 'grep -q "result: INSTALLED: .*PLUG-INS in the list installs them" $W/m.err'
stick --keys "down,down,push" || true
check "then the row is there: INSTALL TO INTERNAL" 'grep -q "plug-ins: INSTALL TO INTERNAL / BACK | NOT ON THE INTERNAL STORAGE YET" $W/m.err'
stick --keys "down,down,play,push" || true
check "PLAY opens it too, nothing is started; installed, without the Mac's own files" '[ ! -f $W/m.sh ] && grep -q "result: INSTALLED" $W/m.err && cmp -s $U/Plugins/Kerf.clap $I/Plugins/Kerf.clap && [ -f $I/Plugins/Set.lv2/manifest.ttl ] && [ ! -e $I/Plugins/._Kerf.clap ]'
check "never in list, never an app" '! "$B" list --folder $U --internal $I 2>/dev/null | grep -qi "plug" && ! "$B" resolve --no-last --folder $U --internal $I --choice $W/r.sh @plugins 2>/dev/null'
echo mine > "$I/Plugins/Mine.clap"
if [ -f "$I/Plugins/kerf.clap" ]; then mv "$I/Plugins/Kerf.clap" "$I/Plugins/x"; mv "$I/Plugins/x" "$I/Plugins/kerf.clap"; fi   # a disk that ignores case, as FAT does
emmc --keys "down,down,push" || true      # rows: ONE (internal), ONE (stick), PLUG-INS
check "all inside (another case of a name is the same file on FAT; one more inside): REMOVE only" 'grep -q "plug-ins: REMOVE / BACK | THE STICK.S PLUG-INS ARE ALL INSIDE" $W/m.err'
head -c 400000 /dev/urandom > "$U/Plugins/Kerf.clap"; echo new > "$U/Plugins/New.clap"
emmc --keys "down,down,push" || true
check "a changed one, the same size: UPDATE FROM USB" 'grep -q "plug-ins: UPDATE FROM USB / REMOVE / BACK" $W/m.err'
cp -R "$I/Plugins" "$W/s3/before"
r=$(E16_TEST_FREE_MB=12 "$B" plugins-install --internal "$I" --from "$U/Plugins" 2>/dev/null) || true
check "out of space: a plain message, nothing changed" 'echo "$r" | grep -q "^Not enough space: needs" && same $W/s3/before $I/Plugins && [ ! -e "$I/.install/@plugins.new" ]'
r=$(E16_TEST_CORRUPT=New.clap "$B" plugins-install --internal "$I" --from "$U/Plugins" 2>/dev/null) || true
check "a bad copy: refused, nothing changed" 'echo "$r" | grep -q "reads back different" && same $W/s3/before $I/Plugins'
( E16_TEST_DIE_AFTER=2 "$B" plugins-install --internal "$I" --from "$U/Plugins" > /dev/null 2>&1 ) || true
check "power lost in the copy: the installed ones in place" '[ -d "$I/.install/@plugins.new" ] && same $W/s3/before $I/Plugins'
( E16_TEST_DIE_AT=swap "$B" plugins-install --internal "$I" --from "$U/Plugins" > /dev/null 2>&1 ) || true
check "power lost in the swap: gone for a moment" '[ ! -e $I/Plugins ]'
"$B" recover --internal "$I" > /dev/null 2>&1
check "the next start puts them back" 'same $W/s3/before $I/Plugins && [ -z "$(ls "$I/.install")" ]'
emmc --keys "down,down,push,push,push" || true
check "UPDATE asks first, with the name of what it replaces; CANCEL changes nothing" 'grep -q "plug-ins: update? 1 FILE INSIDE WILL BE REPLACED BY THE STICK.S. NO BACKUP IS KEPT. Kerf.clap$" $W/m.err && same $W/s3/before $I/Plugins'
emmc --keys "down,down,push,push,down,push" || true
check "UPDATE: the stick's are in, the one that is only inside is kept, no backup left" 'grep -q "result: UPDATED" $W/m.err && cmp -s $U/Plugins/Kerf.clap $I/Plugins/Kerf.clap && [ -f $I/Plugins/New.clap ] && [ "$(cat $I/Plugins/Mine.clap)" = mine ] && [ "$(ls $I/Plugins | grep -ci "^kerf.clap$")" = 1 ] && [ -z "$(ls "$I/.install")" ]'
emmc --keys "down,down,push,push,push" || true
check "REMOVE asks first, says that one is only inside, CANCEL keeps them" '[ -f $I/Plugins/New.clap ] && grep -q "plug-ins: remove? NOT ON THE STICK: 1   -   THERE IN ANOTHER VERSION: 0" $W/m.err'
cp -R "$I/Plugins" "$W/s3/kept"
check "POWER while the plug-ins are compared, and while they are removed" 'off emmc --keys "down,down,push,busy:power,push" && off emmc --keys "down,down,push,push,down,push,busy:power,push" && grep -q "result: REMOVED" $W/m.err && [ ! -e $I/Plugins ]'; cp -R "$W/s3/kept" "$I/Plugins"
check "POWER on PLUG-INS, and on its question" 'off emmc --keys "down,down,push,power,push" && off emmc --keys "down,down,push,push,down,power,push" && [ -f $I/Plugins/New.clap ]'
# a .sha256 belongs to the copy it came with
head -c 5000 /dev/urandom > "$U/Plugins/Sum.clap"; echo "$(sha "$U/Plugins/Sum.clap")  Sum.clap" > "$U/Plugins/Sum.clap.sha256"
ins() { "$B" plugins-install --internal "$I" --from "$U/Plugins" 2>/dev/null; }
check "a plug-in with its .sha256" 'ins && [ -f $I/Plugins/Sum.clap.sha256 ]'
head -c 5000 /dev/urandom > "$U/Plugins/Sum.clap"; r=$(ins) || true
check "a wrong .sha256 beside it on the stick: refused" 'echo "$r" | grep -q "Sum.clap does not match its .sha256" && ! cmp -s $U/Plugins/Sum.clap $I/Plugins/Sum.clap'
rm "$U/Plugins/Sum.clap.sha256"; r=$(ins) || true
check "a newer one without: installed, the old .sha256 inside goes" '[ -z "$r" ] && cmp -s $U/Plugins/Sum.clap $I/Plugins/Sum.clap && [ ! -e $I/Plugins/Sum.clap.sha256 ]'
mkdir "$I/Plugins/Swap"; echo old > "$I/Plugins/Swap/x"; echo file > "$U/Plugins/Swap"; mkdir "$U/Plugins/Fold"; echo new > "$U/Plugins/Fold/y"; echo old > "$I/Plugins/Fold"; r=$(ins) || true
check "a file where a folder was, a folder where a file was: the stick's" '[ -z "$r" ] && [ "$(cat $I/Plugins/Swap)" = file ] && [ "$(cat $I/Plugins/Fold/y)" = new ]'
mkdir "$I/Plugins/Lock"; chmod 000 "$I/Plugins/Lock"; r=$(ins) || true; chmod 755 "$I/Plugins/Lock"
[ "$(id -u)" = 0 ] || check "a folder inside that cannot be read: refused, nothing lost" 'echo "$r" | grep -q "Cannot read the internal" && [ -f $I/Plugins/Mine.clap ]'
rm -rf "$U/Plugins/Sum.clap" "$U/Plugins/Swap" "$U/Plugins/Fold"
# what UPDATE asks: only new ones: nothing; a .clap folder is one name, a .sha256 none; an empty file replaces nothing
echo more > "$U/Plugins/More.clap"; emmc --keys "down,down,push,push" || true
check "only new ones on the stick: UPDATE without a question" 'grep -q "result: UPDATED" $W/m.err && ! grep -q "update?" $W/m.err && [ -f $I/Plugins/More.clap ]'
for d in "$U" "$I"; do mkdir -p "$d/Plugins/Fold.clap/res"; for f in Fold.clap/a Fold.clap/res/b Sum.clap Sum.clap.sha256; do echo "$d" > "$d/Plugins/$f"; done; done
emmc --keys "down,down,push,push,push" || true
check "a changed .clap folder is one name, a .sha256 is none" 'grep -q "plug-ins: update? 2 FILES INSIDE WILL BE REPLACED BY THE STICK.S. NO BACKUP IS KEPT. Fold.clap, Sum.clap$" $W/m.err'
for i in 1 2 3 4 5 6 7 8 9; do echo "$i" > "$U/Plugins/Zz Long Name $i.clap"; echo old > "$I/Plugins/Zz Long Name $i.clap"; done
emmc --keys "down,down,push,push,push" || true
check "more names than fit: the first ones" 'grep -q "update? 11 FILES INSIDE .* Fold.clap, Sum.clap, Zz Long Name 1.clap, .*, \.\.\.$" $W/m.err'
rm -rf "$U"/Plugins/Zz* "$I"/Plugins/Zz* "$U"/Plugins/Fold.clap "$I"/Plugins/Fold.clap "$U"/Plugins/Sum* "$I"/Plugins/Sum*
: > "$U/Plugins/More.clap"; echo newer > "$U/Plugins/New.clap"; rm -rf "$W/s3/before"; cp -R "$I/Plugins" "$W/s3/before"
emmc --keys "down,down,push,push,down,push" || true
check "an empty file on the stick: refused with its name, nothing changed" 'grep -q "result: NOT UPDATED: More.clap on the stick is empty: nothing was changed." $W/m.err && same $W/s3/before $I/Plugins'
: > "$I/Plugins/More.clap"; r=$(ins) || true
check "empty on both sides: no reason to refuse" '[ -z "$r" ] && [ "$(cat $I/Plugins/New.clap)" = newer ]'
rm -f "$U/Plugins/More.clap" "$I/Plugins/More.clap"
# the installed ones could not be put back after a power cut: they are the only copy of what was only inside
mine() { rm -rf "$I/Plugins" "$I/.install"/*; mkdir "$I/.install/@plugins.prev"; echo mine > "$I/.install/@plugins.prev/Mine.clap"; }
mine; "$B" recover --internal "$I" > /dev/null 2>&1
check "their .prev without Plugins is never taken for a removal: put back" '[ "$(cat $I/Plugins/Mine.clap)" = mine ] && [ -z "$(ls "$I/.install")" ]'
mine; echo old > "$I/.install/@plugins.swap"; r=$(ins) || true
check "back in place during an installation: nothing is copied over them" 'echo "$r" | grep -q "are back in place: nothing was installed" && [ "$(cat $I/Plugins/Mine.clap)" = mine ]'
if [ "$(id -u)" != 0 ]; then
  mine; echo old > "$I/.install/@plugins.swap"; chmod 555 "$I"; "$B" recover --internal "$I" > /dev/null 2>&1; r=$(ins) || true; r=$(ins) || true; chmod 755 "$I"
  check "they cannot be put back yet: nothing installed, nothing dropped" 'echo "$r" | grep -q "could not be put back yet: nothing was installed" && [ ! -e $I/Plugins ] && [ "$(cat "$I/.install/@plugins.prev/Mine.clap")" = mine ]'
  "$B" recover --internal "$I" > /dev/null 2>&1; check "the next start puts them back after all" '[ "$(cat $I/Plugins/Mine.clap)" = mine ] && [ -z "$(ls "$I/.install")" ]'
fi
rm -rf "$I/Plugins" "$I/.install"/*; cp -R "$W/s3/before" "$I/Plugins"
# a stick that only brings plug-ins
mv "$U/apps" "$P3/apps.away"; emmc --keys "usb:out,down,push" || true; [ -d "$U.out" ] && mv "$U.out" "$U"
check "a stick with plug-ins only, pulled: the list follows" 'grep -q "the USB stick is out: the list again" $W/m.err && grep -q "plug-ins: REMOVE / BACK | THE STICK IS NOT IN" $W/m.err'
emmc --keys "usb:out,usb:in,down,push" || true; [ -d "$U.out" ] && mv "$U.out" "$U"; mv "$P3/apps.away" "$U/apps"
check "and put in again" 'grep -q "the USB stick is in: the list again" $W/m.err && grep -q "plug-ins: .*REMOVE / BACK" $W/m.err && ! grep -q "THE STICK IS NOT IN" $W/m.err'
mv "$U" "$U.away"; emmc --keys "down,push" || true
check "without the stick: REMOVE only" 'grep -q "plug-ins: REMOVE / BACK | THE STICK IS NOT IN" $W/m.err'
emmc --keys "down,push,push,down,push" || true; mv "$U.away" "$U"
check "without the stick, REMOVE says that they are the only copies" 'grep -q "plug-ins: remove? THE STICK IS NOT IN, OR HAS NO PLUG-INS: THESE ARE THE ONLY COPIES THE MENU CAN SEE" $W/m.err'
check "REMOVE: gone inside, the stick's and the app untouched" 'grep -q "result: REMOVED" $W/m.err && [ ! -e $I/Plugins ] && [ -f $U/Plugins/New.clap ] && [ -f $I/apps/one/one ] && [ -z "$(ls "$I/.install")" ]'
r=$(E16_TEST_NOT_MOUNTED=1 "$B" plugins-install --internal "$I" --from "$U/Plugins" 2>/dev/null) || true
check "the internal storage not mounted: refused" 'echo "$r" | grep -q "not ready" && [ ! -e $I/Plugins ]'
U=$U0; I=$I0

# 20. nothing outside apps/<id>, kernel/, .install/ changed
check "user data, other apps, PIONEER DJ SAMPLER untouched" '[ "$(outside)" = "$BEFORE" ]'

echo "boot_install_test: $PASS passed, $FAILS failed"
[ $FAILS = 0 ]
