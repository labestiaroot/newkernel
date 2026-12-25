#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Copyright (C) 2026 the EMBER16 authors
# The start menu for the SP-16 (ARMv7, softfp, glibc 2.13 or newer) and a test build for this computer.
#   usage: [TC_IMAGE=<docker image with arm-linux-gnueabi-gcc and /sysroot>] [FREETYPE=<FreeType 2.13.3 source>] boot/build.sh [host]
# -> build/ember16boot (unit), build/ember16boot_host (this computer). "host" = only the second one (needs FreeType and zlib here).
set -e
cd "$(dirname "$0")/.."; mkdir -p build
SRC="boot/ember16boot.c boot/e16install.c src/gfx.c src/png.c src/text.c"
FT=$(pkg-config --cflags freetype2 2>/dev/null || echo -I/opt/homebrew/include/freetype2); FL=$(pkg-config --libs freetype2 2>/dev/null || echo "-L/opt/homebrew/lib -lfreetype")
cc -O2 -Wall -Wno-unused-variable -Wno-unused-function -DE16_HOST $FT -o build/ember16boot_host $SRC $FL -lz
[ "$1" = host ] && exit 0
IMG=${TC_IMAGE:-sp16-app-tc:native}
if [ ! -f build/ft/lib/libfreetype.a ]; then
  [ -d "$FREETYPE" ] || { echo "FREETYPE=<source of FreeType 2.13.3> is needed once" >&2; exit 1; }
  docker run --rm -v "$PWD":/w -v "$FREETYPE":/ft:ro "$IMG" sh -c 'mkdir -p /tmp/b && cd /tmp/b && cmake -G Ninja /ft -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=arm -DCMAKE_C_COMPILER=arm-linux-gnueabi-gcc -DCMAKE_C_FLAGS="-march=armv7-a -mfpu=neon -mfloat-abi=softfp -O2" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_PREFIX=/w/build/ft -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON > /dev/null && ninja > /dev/null && ninja install > /dev/null'
fi
docker run --rm -v "$PWD":/w -w /w "$IMG" sh -c "arm-linux-gnueabi-gcc -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=softfp -O2 -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable -ffunction-sections -fdata-sections -Wl,--gc-sections -Isrc -Ibuild/ft/include/freetype2 -o build/ember16boot $SRC src/panel.c src/threads.c src/gpufb.c build/ft/lib/libfreetype.a /sysroot/usr/lib/arm-linux-gnueabi/libz.a -lpthread -ldl -lrt -lm && arm-linux-gnueabi-strip build/ember16boot"
ls -la build/ember16boot build/ember16boot_host
