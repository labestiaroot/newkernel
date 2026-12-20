#!/bin/sh
# initramfs/build-initramfs.sh -- Build static ARMv7 Stage 3 initramfs.cpio.gz
set -eu

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
WORK_DIR=${WORK_DIR:-${SP16_WORK_DIR:-/tmp/sp16-nk-work}}
CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
CC="${CROSS_COMPILE}gcc"
CFLAGS=${CFLAGS:--O2}
SP16_ARM_BUSYBOX=${SP16_ARM_BUSYBOX:-}
SP16_ARM_DROPBEAR=${SP16_ARM_DROPBEAR:-}
SP16_ARM_FSCK_FAT=${SP16_ARM_FSCK_FAT:-}
SP16_DROPBEAR_KEYS=${SP16_DROPBEAR_KEYS:-}

INITRAMFS_WORK="$WORK_DIR/initramfs"
ROOTFS_DIR="$INITRAMFS_WORK/root"
OUT_CPIO="$INITRAMFS_WORK/initramfs.cpio.gz"
MAX_CPIO_BYTES=8388608

verify_arm32_binary() {
    va_path="$1"
    va_label="$2"

    if [ ! -f "$va_path" ]; then
        printf 'error: %s binary not found: %s\n' "$va_label" "$va_path" >&2
        exit 1
    fi
    if command -v file >/dev/null 2>&1; then
        va_desc=$(file -b -L "$va_path" 2>/dev/null || true)
        case "$va_desc" in
            *"ELF 32-bit"*"ARM"*"EABI"*)
                ;;
            *)
                printf 'error: %s must be 32-bit ARM EABI ELF (got: %s)\n' \
                    "$va_label" "$va_desc" >&2
                exit 1
                ;;
        esac
    elif command -v "${CROSS_COMPILE}readelf" >/dev/null 2>&1; then
        va_hdr=$("${CROSS_COMPILE}readelf" -h "$va_path" 2>/dev/null || true)
        if ! printf '%s\n' "$va_hdr" | grep -q 'Class:.*ELF32' || \
           ! printf '%s\n' "$va_hdr" | grep -q 'Machine:.*ARM'; then
            printf 'error: %s must be 32-bit ARM ELF\n' "$va_label" >&2
            exit 1
        fi
    else
        printf 'error: cannot verify ELF architecture for %s\n' "$va_label" >&2
        exit 1
    fi
}

if ! command -v "$CC" >/dev/null 2>&1; then
    printf 'error: cross-compiler not found: %s\n' "$CC" >&2
    exit 1
fi

if ! command -v python3 >/dev/null 2>&1; then
    printf 'error: python3 is required to emit the /dev/console cpio member\n' >&2
    exit 1
fi

mkdir -p "$ROOTFS_DIR"
find "$ROOTFS_DIR" -mindepth 1 -delete

mkdir -p \
    "$ROOTFS_DIR/bin" \
    "$ROOTFS_DIR/sbin" \
    "$ROOTFS_DIR/dev" \
    "$ROOTFS_DIR/dev/pts" \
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
cp "$SCRIPT_DIR/rt_audio/sp16-timer-snapshot" "$ROOTFS_DIR/bin/"
chmod 0755 "$ROOTFS_DIR/bin/sp16-timer-snapshot"

"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR/rt_audio" \
    "$SCRIPT_DIR/rt_audio/sp16_rt_guard.c" \
    "$SCRIPT_DIR/rt_audio/sp16-rt-tune.c" \
    -o "$ROOTFS_DIR/bin/sp16-rt-tune"
chmod 0755 "$ROOTFS_DIR/bin/sp16-rt-tune"
cp "$SCRIPT_DIR/rt_audio/sp16-audio-snapshot" "$ROOTFS_DIR/bin/"
chmod 0755 "$ROOTFS_DIR/bin/sp16-audio-snapshot"

"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    -I"$SCRIPT_DIR/rt_audio" \
    "$SCRIPT_DIR/rt_audio/sp16_rt_guard.c" \
    "$SCRIPT_DIR/rt_audio/sp16-dsf-probe.c" \
    -o "$ROOTFS_DIR/usr/bin/sp16-dsf-probe"
chmod 0755 "$ROOTFS_DIR/usr/bin/sp16-dsf-probe"

cp "$SCRIPT_DIR/rt_audio/sp16-audio-irqs" "$ROOTFS_DIR/bin/sp16-audio-irqs"
chmod 0755 "$ROOTFS_DIR/bin/sp16-audio-irqs"

# Boot contract 0.2 app start: WDOG1 keeper and splash (BMP -> /dev/fb0)
"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    "$SCRIPT_DIR/sp16_wdog/sp16-wdog.c" \
    -o "$ROOTFS_DIR/bin/sp16-wdog"
chmod 0755 "$ROOTFS_DIR/bin/sp16-wdog"

"$CC" -static -std=c99 -Wall -Wextra -Werror "$CFLAGS" \
    "$SCRIPT_DIR/splash/sp16-splash.c" \
    -o "$ROOTFS_DIR/bin/sp16-splash"
chmod 0755 "$ROOTFS_DIR/bin/sp16-splash"

# 3. Stage optional validated ARMv7 userspace binaries (BusyBox / Dropbear)
if [ -n "$SP16_ARM_BUSYBOX" ]; then
    verify_arm32_binary "$SP16_ARM_BUSYBOX" "SP16_ARM_BUSYBOX"
    cp "$SP16_ARM_BUSYBOX" "$ROOTFS_DIR/bin/busybox"
    chmod 0755 "$ROOTFS_DIR/bin/busybox"
    for app in sh cat sleep awk sed ls dmesg mount cp chmod mkdir sync \
        umount mv rm ln grep tr cut head tail wc tee date uptime printf \
        kill ps setsid readlink dirname basename touch sort uniq stat df \
        free top env test expr seq timeout vi less hexdump sha256sum md5sum \
        uname dd find xargs nc wget ping netstat true false; do
        ln -sf busybox "$ROOTFS_DIR/bin/$app"
    done
    for sapp in ip poweroff reboot halt watchdog udhcpc httpd telnetd \
        ifconfig route; do
        ln -sf ../bin/busybox "$ROOTFS_DIR/sbin/$sapp"
    done
fi

if [ -n "$SP16_ARM_DROPBEAR" ]; then
    verify_arm32_binary "$SP16_ARM_DROPBEAR" "SP16_ARM_DROPBEAR"
    cp "$SP16_ARM_DROPBEAR" "$ROOTFS_DIR/usr/sbin/dropbear"
    chmod 0755 "$ROOTFS_DIR/usr/sbin/dropbear"
fi

# Optional static fsck.fat (dosfstools; initramfs/fsck_fat/build-fsck-fat.sh):
# the init's one-shot FAT dirty-flag repair (fat_check_repair) uses it.
if [ -n "$SP16_ARM_FSCK_FAT" ]; then
    verify_arm32_binary "$SP16_ARM_FSCK_FAT" "SP16_ARM_FSCK_FAT"
    cp "$SP16_ARM_FSCK_FAT" "$ROOTFS_DIR/sbin/fsck.fat"
    chmod 0755 "$ROOTFS_DIR/sbin/fsck.fat"
fi

if [ -n "$SP16_DROPBEAR_KEYS" ]; then
    if [ ! -f "$SP16_DROPBEAR_KEYS" ] || [ ! -s "$SP16_DROPBEAR_KEYS" ]; then
        printf 'error: SP16_DROPBEAR_KEYS file not found or empty: %s\n' \
            "$SP16_DROPBEAR_KEYS" >&2
        exit 1
    fi
    cp "$SP16_DROPBEAR_KEYS" "$ROOTFS_DIR/etc/dropbear/authorized_keys"
    chmod 0600 "$ROOTFS_DIR/etc/dropbear/authorized_keys"
fi

# 4. Stage early userspace bring-up script & minimal root account files
cp "$SCRIPT_DIR/init" "$ROOTFS_DIR/etc/sp16-init.sh"
chmod 0755 "$ROOTFS_DIR/etc/sp16-init.sh"

# Boot contract 0.2 app start (sp16_app= on the command line)
for f in sp16-app-init.sh sp16-bootlib.sh sp16-udhcpc.sh sp16-status.cgi; do
    cp "$SCRIPT_DIR/$f" "$ROOTFS_DIR/etc/$f"
done
chmod 0755 "$ROOTFS_DIR/etc/sp16-app-init.sh" "$ROOTFS_DIR/etc/sp16-udhcpc.sh" \
    "$ROOTFS_DIR/etc/sp16-status.cgi"
chmod 0644 "$ROOTFS_DIR/etc/sp16-bootlib.sh"
mkdir -p "$ROOTFS_DIR/mnt"
# build id: the init scripts' content hash (printed at start, to tell images apart)
cat "$SCRIPT_DIR/init" "$SCRIPT_DIR/sp16-app-init.sh" "$SCRIPT_DIR/sp16-bootlib.sh" \
    "$SCRIPT_DIR/sp16-udhcpc.sh" "$SCRIPT_DIR/sp16-status.cgi" "$SCRIPT_DIR/stage3_init.c" \
    "$SCRIPT_DIR/sp16_wdog/sp16-wdog.c" "$SCRIPT_DIR/splash/sp16-splash.c" \
    | sha256sum | cut -c1-12 > "$ROOTFS_DIR/etc/sp16-build-id"

printf 'root:x:0:0:root:/root:/bin/sh\n' > "$ROOTFS_DIR/etc/passwd"
printf 'root:x:0:\n' > "$ROOTFS_DIR/etc/group"
chmod 0644 "$ROOTFS_DIR/etc/passwd" "$ROOTFS_DIR/etc/group"

# 5. Pack deterministic compressed cpio archive.
# The kernel opens /dev/console from the initramfs BEFORE /init runs (devtmpfs is
# only mounted later by /init), so the archive must carry a static
# /dev/console (char 5:1). mknod would need root, so a second tiny newc member
# holding only that node is appended to the stream; the kernel unpacks
# concatenated cpio archives in order.
emit_dev_console_cpio() {
    python3 - <<'PY'
import sys

def newc(name, mode, rdevmajor=0, rdevminor=0, ino=0):
    nb = name.encode("ascii") + b"\0"
    hdr = "070701" + "".join("%08X" % v for v in (
        ino, mode, 0, 0, 1, 0, 0, 0, 0, rdevmajor, rdevminor, len(nb), 0))
    out = hdr.encode("ascii") + nb
    out += b"\0" * ((4 - len(out) % 4) % 4)
    return out

data = newc("dev/console", 0o020600, 5, 1, ino=1) + newc("TRAILER!!!", 0)
data += b"\0" * ((512 - len(data) % 512) % 512)
sys.stdout.buffer.write(data)
PY
}

(
    cd "$ROOTFS_DIR"
    find . | LC_ALL=C sort | cpio --quiet -o -H newc --owner=+0:+0 --reproducible
    emit_dev_console_cpio
) | gzip -n -9 > "$OUT_CPIO"

CPIO_BYTES=$(wc -c < "$OUT_CPIO")
if [ "$CPIO_BYTES" -le 0 ] || [ "$CPIO_BYTES" -ge "$MAX_CPIO_BYTES" ]; then
    printf 'error: initramfs archive size %s out of range (1..%s)\n' \
        "$CPIO_BYTES" "$MAX_CPIO_BYTES" >&2
    exit 1
fi

printf 'initramfs built: %s (%s bytes)\n' "$OUT_CPIO" "$CPIO_BYTES"
