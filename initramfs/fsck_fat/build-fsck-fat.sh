#!/bin/sh
# Static ARMv7 fsck.fat (dosfstools 4.2) for the initramfs (SP16_ARM_FSCK_FAT).
# The pinned release tarball is checked against its SHA-256 (and, when gpgv
# and the key are given, against the maintainer's signature: Andreas Bombe,
# key FDF277140B6DF9E8CDC8A9823164705B1DA31D4C). Only the init's one-shot
# FAT dirty-flag repair uses it (sp16-app-init.sh fat_check_repair).
#
# Usage: build-fsck-fat.sh OUT_DIR [KEYRING.gpg]
# Needs: curl, an arm-linux-gnueabihf-gcc (CC=...) with a static libc.
set -eu

VER=4.2
URL=https://github.com/dosfstools/dosfstools/releases/download/v$VER/dosfstools-$VER.tar.gz
SHA256=64926eebf90092dca21b14259a5301b7b98e7b1943e8a201c7d726084809b527
HOST=${HOST:-arm-linux-gnueabihf}

OUT=${1:?usage: build-fsck-fat.sh OUT_DIR [KEYRING.gpg]}
KEYRING=${2:-}
mkdir -p "$OUT"
cd "$OUT"

[ -f "dosfstools-$VER.tar.gz" ] || curl -fsSLO "$URL"
got=$(sha256sum "dosfstools-$VER.tar.gz" | cut -d' ' -f1)
if [ "$got" != "$SHA256" ]; then
    echo "error: dosfstools-$VER.tar.gz sha256 $got, want $SHA256" >&2
    exit 1
fi
if [ -n "$KEYRING" ]; then
    [ -f "dosfstools-$VER.tar.gz.sig" ] || curl -fsSLO "$URL.sig"
    gpgv --keyring "$KEYRING" "dosfstools-$VER.tar.gz.sig" "dosfstools-$VER.tar.gz"
fi

rm -rf "dosfstools-$VER"
tar -xzf "dosfstools-$VER.tar.gz"
cd "dosfstools-$VER"
./configure --host="$HOST" --without-udev --enable-compat-symlinks=no LDFLAGS=-static >/dev/null
make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)" >/dev/null
cp src/fsck.fat "$OUT/fsck.fat"
"$HOST-strip" "$OUT/fsck.fat" 2>/dev/null || true
echo "built $OUT/fsck.fat"
