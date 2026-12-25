#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# Ember16 boot: build autoexec.bin (docs/BOOT_SPEC.md 2.1 / 2.3): stage the menu program + our scripts, make a Rock
# Ridge ISO (xorriso), encrypt it sector by sector with the unit key (boot/aes_sectors.c), read it back.
#   E16_KEYFILE=<path to the unit key, outside any repo> boot/build_image.sh [OUT]     (default build/e16img/autoexec.bin)
# The key is only read by aes_sectors; it is never copied, printed or put in the image / repo.
set -e
cd "$(dirname "$0")/.."
[ -n "$E16_KEYFILE" ] && [ -f "$E16_KEYFILE" ] || { echo "set E16_KEYFILE to the unit key file"; exit 1; }
case "$(cd "$(dirname "$E16_KEYFILE")" && pwd)" in "$PWD"*) echo "the key file must not be inside this repo"; exit 1;; esac
O=${1:-build/e16img/autoexec.bin}
W=build/e16img; ST=$W/stage
rm -rf $ST; mkdir -p $ST
[ -f build/ember16boot ] || { echo "build the menu first: boot/build.sh"; exit 1; }
cp build/ember16boot boot/autoexec.sh boot/runner.sh boot/ctl.sh boot/launch612.sh boot/standby.sh $ST/
chmod 755 $ST/*
cc -O2 -Wall -o build/aes_sectors boot/aes_sectors.c
rm -f $W/image.iso
xorriso -as mkisofs -quiet -r -V EMBER16BOOT -o $W/image.iso $ST
s=$(wc -c < $W/image.iso); [ $((s % 512)) -eq 0 ] || { echo "ISO size not whole sectors"; exit 1; }
./build/aes_sectors enc "$E16_KEYFILE" < $W/image.iso > $O.tmp
./build/aes_sectors dec "$E16_KEYFILE" < $O.tmp | cmp -s - $W/image.iso || { rm -f $O.tmp; echo "read-back failed"; exit 1; }
dd if=$O.tmp bs=512 skip=64 count=4 2>/dev/null > $W/pvd.enc
mv -f $O.tmp $O
echo "ok: $O ($(wc -c < $O) bytes), ISO read-back identical; contents: $(ls $ST | tr '\n' ' ')"
