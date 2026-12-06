#!/bin/sh
# initramfs/build-initramfs.sh -- Build static ARMv7 Stage 3 initramfs.cpio.gz
set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
REPO_ROOT=$(cd "$SCRIPT_DIR/.." && pwd)

WORK_DIR=${WORK_DIR:-$REPO_ROOT/work}
CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
CC="${CROSS_COMPILE}gcc"
CFLAGS=${CFLAGS:--O2}

INITRAMFS_WORK="$WORK_DIR/initramfs"
ROOTFS_DIR="$INITRAMFS_WORK/root"
OUT_CPIO="$INITRAMFS_WORK/initramfs.cpio.gz"
MAX_CPIO_BYTES=8388608

if ! command -v "$CC" >/dev/null 2>&1; then
    printf 'error: cross-compiler not found: %s\n' "$CC" >&2
    exit 1
fi

mkdir -p "$ROOTFS_DIR"
find "$ROOTFS_DIR" -mindepth 1 -delete

mkdir -p \
    "$ROOTFS_DIR/bin" \
    "$ROOTFS_DIR/sbin" \
    "$ROOTFS_DIR/dev" \
    "$ROOTFS_DIR/proc" \
    "$ROOTFS_DIR/sys" \
    "$ROOTFS_DIR/sys/fs/pstore" \
    "$ROOTFS_DIR/run" \
    "$ROOTFS_DIR/tmp" \
    "$ROOTFS_DIR/etc" \
    "$ROOTFS_DIR/etc/dropbear" \
    "$ROOTFS_DIR/root/.ssh" \
    "$ROOTFS_DIR/usr/bin" \
    "$ROOTFS_DIR/usr/sbin"

chmod 1777 "$ROOTFS_DIR/tmp"
chmod 0700 "$ROOTFS_DIR/root/.ssh"

# 1. Compile static PID 1 /init (reusing fb_postcode library)
"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR" \
    "$SCRIPT_DIR/stage3_init.c" \
    "$SCRIPT_DIR/fb_postcode/fb_postcode.c" \
    -o "$ROOTFS_DIR/init"
chmod 0755 "$ROOTFS_DIR/init"

# 2. Compile static diagnostic CLI utilities into /bin
"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR/fb_postcode" \
    "$SCRIPT_DIR/fb_postcode/fb_postcode.c" \
    "$SCRIPT_DIR/fb_postcode/sp16-fb-postcode.c" \
    -o "$ROOTFS_DIR/bin/sp16-fb-postcode"
chmod 0755 "$ROOTFS_DIR/bin/sp16-fb-postcode"

"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR/ramoops" \
    "$SCRIPT_DIR/ramoops/sp16_ramoops.c" \
    "$SCRIPT_DIR/ramoops/sp16-ramoops-probe.c" \
    -o "$ROOTFS_DIR/bin/sp16-ramoops-probe"
chmod 0755 "$ROOTFS_DIR/bin/sp16-ramoops-probe"

"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR/rt_audio" \
    "$SCRIPT_DIR/rt_audio/sp16_rt_guard.c" \
    "$SCRIPT_DIR/rt_audio/sp16-rt-tune.c" \
    -o "$ROOTFS_DIR/bin/sp16-rt-tune"
chmod 0755 "$ROOTFS_DIR/bin/sp16-rt-tune"

# 3. Stage early userspace bring-up script & minimal root account files
cp "$SCRIPT_DIR/init" "$ROOTFS_DIR/etc/sp16-init.sh"
chmod 0755 "$ROOTFS_DIR/etc/sp16-init.sh"

printf 'root:x:0:0:root:/root:/bin/sh\n' > "$ROOTFS_DIR/etc/passwd"
printf 'root:x:0:\n' > "$ROOTFS_DIR/etc/group"
chmod 0644 "$ROOTFS_DIR/etc/passwd" "$ROOTFS_DIR/etc/group"

# 4. Pack deterministic compressed cpio archive
(
    cd "$ROOTFS_DIR"
    find . | LC_ALL=C sort | cpio --quiet -o -H newc --owner=+0:+0 --reproducible
) | gzip -n -9 > "$OUT_CPIO"

CPIO_BYTES=$(wc -c < "$OUT_CPIO")
if [ "$CPIO_BYTES" -le 0 ] || [ "$CPIO_BYTES" -ge "$MAX_CPIO_BYTES" ]; then
    printf 'error: initramfs archive size %s out of range (1..%s)\n' \
        "$CPIO_BYTES" "$MAX_CPIO_BYTES" >&2
    exit 1
fi

printf 'initramfs built: %s (%s bytes)\n' "$OUT_CPIO" "$CPIO_BYTES"
