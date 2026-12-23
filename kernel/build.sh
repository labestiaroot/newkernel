#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)

resolve_path() {
  case "$1" in
    /*) printf '%s\n' "$1" ;;
    *) printf '%s\n' "$REPO_ROOT/$1" ;;
  esac
}

DTB_ONLY=0
while [ $# -gt 0 ]; do
  case "$1" in
    --dtb-only)
      DTB_ONLY=1
      ;;
    *)
      echo "error: unknown argument: $1" >&2
      exit 1
      ;;
  esac
  shift
done

WORK_DIR=$(resolve_path "${WORK_DIR:-${SP16_WORK_DIR:-/tmp/sp16-nk-work}}")
CACHE_DIR=$(resolve_path "${CACHE_DIR:-$WORK_DIR/cache}")
OUT_DIR=$(resolve_path "${OUT_DIR:-$WORK_DIR/out}")
CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabihf-}
SKIP_INITRAMFS=${SKIP_INITRAMFS:-0}

LOCK_FILE="$SCRIPT_DIR/upstream-ref.lock.json"
CONFIG_FRAGMENT="$SCRIPT_DIR/configs/sp16.config"
# SP16_KCONFIG=min: a trimmed image (docs/MIN-CONFIG.md):
# allnoconfig + configs/sp16-min.config + configs/sp16.config instead of the
# lock's defconfig + sp16.config. Default (full) is unchanged.
SP16_KCONFIG=${SP16_KCONFIG:-full}
MIN_FRAGMENT="$SCRIPT_DIR/configs/sp16-min.config"
case "$SP16_KCONFIG" in
  full) ;;
  min)
    if [ ! -f "$MIN_FRAGMENT" ]; then
      echo "error: SP16_KCONFIG=min needs $MIN_FRAGMENT" >&2
      exit 1
    fi
    ;;
  *)
    echo "error: SP16_KCONFIG must be full or min, not: $SP16_KCONFIG" >&2
    exit 1
    ;;
esac
DTS_FILE="$SCRIPT_DIR/dts/imx6q-toraiz-sp16.dts"
DTB_NAME="imx6q-toraiz-sp16"
OUT_IMAGE_NAME="zImage-sp16-dtb"
BOARD_FRAGMENT=""
# SP16_BOARD=djs1000-experimental: an EXPERIMENTAL, NOT BOOTABLE Pioneer
# DJS-1000 skeleton (docs/DJS-1000.md). Opt-in on three counts: the board
# name, SP16_KCONFIG=min, and SP16_DJS_EXPERIMENTAL set to the exact phrase
# below. It builds without the SP-16 initramfs, into its own build directory
# and its own file names. The default (sp16) build is unchanged, and the
# launcher keeps refusing BOOTMENU_UNIT=djs1000 (INV-NK-05 / CTRL-HW-08).
SP16_BOARD=${SP16_BOARD:-sp16}
case "$SP16_BOARD" in
  sp16) ;;
  djs1000-experimental)
    if [ "$SP16_KCONFIG" != "min" ]; then
      echo "error: SP16_BOARD=djs1000-experimental needs SP16_KCONFIG=min" >&2
      exit 1
    fi
    if [ "${SP16_DJS_EXPERIMENTAL:-}" != "I_UNDERSTAND_THIS_IS_UNTESTED" ]; then
      echo "error: SP16_BOARD=djs1000-experimental is an untested, not bootable skeleton." >&2
      echo "       Read docs/DJS-1000.md, then set SP16_DJS_EXPERIMENTAL=I_UNDERSTAND_THIS_IS_UNTESTED" >&2
      exit 1
    fi
    DTS_FILE="$SCRIPT_DIR/dts/imx6q-pioneer-djs1000-experimental.dts"
    DTB_NAME="imx6q-pioneer-djs1000-experimental"
    OUT_IMAGE_NAME="zImage-djs1000-EXPERIMENTAL-dtb"
    BOARD_FRAGMENT="$SCRIPT_DIR/configs/djs1000-min-experimental.config"
    SKIP_INITRAMFS=1   # the SP-16 initramfs runs SP-16 panel and storage steps
    ;;
  *)
    echo "error: SP16_BOARD must be sp16 or djs1000-experimental, not: $SP16_BOARD" >&2
    exit 1
    ;;
esac
PATCH_SERIES="$SCRIPT_DIR/patches/series"

for req in "$LOCK_FILE" "$CONFIG_FRAGMENT" "$DTS_FILE" "$PATCH_SERIES" ${BOARD_FRAGMENT:+"$BOARD_FRAGMENT"}; do
  if [ ! -f "$req" ]; then
    echo "error: required kernel artifact missing: $req" >&2
    exit 1
  fi
done

if ! command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1; then
  echo "error: cross compiler not found in PATH: ${CROSS_COMPILE}gcc" >&2
  exit 1
fi

KERNEL_CC="${CROSS_COMPILE}gcc"
KERNEL_HOSTCC="gcc"
if command -v ccache >/dev/null 2>&1; then
  KERNEL_CC="ccache ${CROSS_COMPILE}gcc"
  KERNEL_HOSTCC="ccache gcc"
fi

LOCK_INFO=$(python3 - "$LOCK_FILE" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as handle:
    data = json.load(handle)

for key in ("version", "tarballUrl", "tarballSha256", "arch", "defconfig"):
    val = data.get(key, "")
    if not val:
        sys.stderr.write(f"error: upstream-ref.lock.json missing {key}\n")
        sys.exit(1)
    print(val)
PY
)

KVER=$(printf '%s\n' "$LOCK_INFO" | sed -n '1p')
TARBALL_URL=$(printf '%s\n' "$LOCK_INFO" | sed -n '2p')
TARBALL_SHA256=$(printf '%s\n' "$LOCK_INFO" | sed -n '3p')
KARCH=$(printf '%s\n' "$LOCK_INFO" | sed -n '4p')
DEFCONFIG=$(printf '%s\n' "$LOCK_INFO" | sed -n '5p')

mkdir -p "$WORK_DIR" "$CACHE_DIR" "$OUT_DIR"
TARBALL="$CACHE_DIR/linux-$KVER.tar.xz"

verify_sha256() {
  target_file=$1
  expected_sha=$2
  if command -v sha256sum >/dev/null 2>&1; then
    actual_sha=$(sha256sum "$target_file" | awk '{print $1}')
  else
    actual_sha=$(openssl dgst -sha256 "$target_file" | awk '{print $NF}')
  fi
  [ "$actual_sha" = "$expected_sha" ]
}

if [ ! -f "$TARBALL" ]; then
  PART_FILE="$TARBALL.part"
  rm -f "$PART_FILE"
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL -o "$PART_FILE" "$TARBALL_URL"
  elif command -v wget >/dev/null 2>&1; then
    wget -q -O "$PART_FILE" "$TARBALL_URL"
  else
    echo "error: neither curl nor wget is available to fetch $TARBALL_URL" >&2
    exit 1
  fi
  mv "$PART_FILE" "$TARBALL"
fi

if ! verify_sha256 "$TARBALL" "$TARBALL_SHA256"; then
  echo "error: SHA-256 verification failed for $TARBALL (expected $TARBALL_SHA256)" >&2
  rm -f "$TARBALL"
  exit 1
fi

KSRC_BASE="$WORK_DIR/src"
KSRC_DIR="$KSRC_BASE/linux-$KVER"
EXTRACT_STAMP="$KSRC_DIR/.extracted.ok"
PATCH_STAMP="$KSRC_DIR/.sp16-patches.ok"

# Hash of the series file and every listed patch. A cached source tree that
# was patched with a different set is extracted again: patches stacked on
# the same file (0001 and 0003 both change ak4458.c) defeat the per-patch
# forward/reverse dry run below.
PATCHES_HASH=$(
  cd "$SCRIPT_DIR/patches"
  # Invalidate trees extracted with historical mtimes once.
  { printf 'fresh-mtime-v1\n'
    cat series
    grep -v -e '^#' -e '^[[:space:]]*$' series | awk '{print $1}' | while IFS= read -r p; do
      if [ -f "$p" ]; then cat "$p"; fi
    done
  } | sha256sum | awk '{print $1}'
)
if [ -f "$EXTRACT_STAMP" ] && [ "$(cat "$PATCH_STAMP" 2>/dev/null)" != "$PATCHES_HASH" ]; then
  echo "kernel patch set changed: extracting a fresh source tree"
  rm -rf "$KSRC_DIR"
fi

if [ ! -f "$EXTRACT_STAMP" ]; then
  mkdir -p "$KSRC_BASE"
  # A removed patch restores archive contents. Give them fresh mtimes
  # so Kbuild cannot retain newer objects compiled from the old patch.
  tar -mxJf "$TARBALL" -C "$KSRC_BASE"
  : > "$EXTRACT_STAMP"
fi

# The stamp matches only on a tree that already carries exactly this patch
# set; any other tree was extracted fresh above, so patches apply forward.
if [ "$(cat "$PATCH_STAMP" 2>/dev/null)" != "$PATCHES_HASH" ]; then
  while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
      ''|'#'*)
        continue
        ;;
    esac
    patch_name=$(printf '%s\n' "$line" | awk '{print $1}')
    patch_path="$SCRIPT_DIR/patches/$patch_name"
    if [ ! -f "$patch_path" ]; then
      echo "error: listed kernel patch missing: $patch_path" >&2
      exit 1
    fi
    if ! patch -d "$KSRC_DIR" -p1 -N --dry-run < "$patch_path" >/dev/null 2>&1; then
      echo "error: failed to apply kernel patch: $patch_path" >&2
      exit 1
    fi
    patch -d "$KSRC_DIR" -p1 -N --batch < "$patch_path"
  done < "$PATCH_SERIES"
  printf '%s\n' "$PATCHES_HASH" > "$PATCH_STAMP"
fi

DTS_TARGET_DIR="$KSRC_DIR/arch/arm/boot/dts/nxp/imx"
if [ ! -d "$DTS_TARGET_DIR" ]; then
  echo "error: expected i.MX DTS directory missing: $DTS_TARGET_DIR" >&2
  exit 1
fi
cp "$DTS_FILE" "$DTS_TARGET_DIR/$DTB_NAME.dts"

INITRAMFS_CPIO=""
if [ "$DTB_ONLY" = "0" ] && [ "$SKIP_INITRAMFS" != "1" ]; then
  INITRAMFS_SCRIPT="$REPO_ROOT/initramfs/build-initramfs.sh"
  if [ -f "$INITRAMFS_SCRIPT" ]; then
    WORK_DIR="$WORK_DIR" \
    SP16_ARM_BUSYBOX="${SP16_ARM_BUSYBOX:-}" \
    SP16_ARM_DROPBEAR="${SP16_ARM_DROPBEAR:-}" \
    SP16_DROPBEAR_KEYS="${SP16_DROPBEAR_KEYS:-}" \
      sh "$INITRAMFS_SCRIPT"
  fi
  for cand in \
    "$WORK_DIR/initramfs/initramfs.cpio.gz" \
    "$WORK_DIR/initramfs/initramfs.cpio" \
    "$OUT_DIR/initramfs-sp16.cpio.gz" \
    "$OUT_DIR/initramfs.cpio.gz" \
    "$OUT_DIR/initramfs-sp16.cpio" \
    "$OUT_DIR/initramfs.cpio"; do
    if [ -f "$cand" ]; then
      INITRAMFS_CPIO="$cand"
      break
    fi
  done
  if [ -z "$INITRAMFS_CPIO" ]; then
    echo "error: initramfs archive not found after running $INITRAMFS_SCRIPT" >&2
    exit 1
  fi
fi

BUILD_DIR="$WORK_DIR/build-kernel-6.12"
if [ "$SP16_BOARD" != "sp16" ]; then
  BUILD_DIR="$WORK_DIR/build-kernel-6.12-$SP16_BOARD"
fi
mkdir -p "$BUILD_DIR"

KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-builder}
KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-sp16-cleanroom}
KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-"1970-01-01 00:00:00 UTC"}
KCFLAGS="${KCFLAGS:+$KCFLAGS }-ffile-prefix-map=$KSRC_DIR=. -ffile-prefix-map=$BUILD_DIR=. -ffile-prefix-map=$REPO_ROOT=."
export KBUILD_BUILD_USER KBUILD_BUILD_HOST KBUILD_BUILD_TIMESTAMP KCFLAGS

JOBS=1
if command -v nproc >/dev/null 2>&1; then
  JOBS=$(nproc)
fi

if [ ! -f "$KSRC_DIR/arch/$KARCH/configs/$DEFCONFIG" ]; then
  if [ "$DEFCONFIG" = "imx_v7_defconfig" ] && [ -f "$KSRC_DIR/arch/$KARCH/configs/imx_v6_v7_defconfig" ]; then
    DEFCONFIG="imx_v6_v7_defconfig"
  else
    echo "error: defconfig missing: $KSRC_DIR/arch/$KARCH/configs/$DEFCONFIG" >&2
    exit 1
  fi
fi

if [ "$SP16_KCONFIG" = "full" ]; then
  make -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" HOSTCC="$KERNEL_HOSTCC" "$DEFCONFIG"
fi

TMP_INITRAMFS_CFG=""
cleanup_tmp_cfg() {
  if [ -n "$TMP_INITRAMFS_CFG" ] && [ -f "$TMP_INITRAMFS_CFG" ]; then
    rm -f "$TMP_INITRAMFS_CFG"
  fi
}
trap cleanup_tmp_cfg EXIT

# Build-time fragment for values that need absolute paths (never committed to
# configs/sp16.config, which must stay host-path free).
TMP_INITRAMFS_CFG="$BUILD_DIR/.sp16-initramfs.fragment"
: > "$TMP_INITRAMFS_CFG"
if [ -n "$INITRAMFS_CPIO" ]; then
  printf 'CONFIG_INITRAMFS_SOURCE="%s"\nCONFIG_INITRAMFS_COMPRESSION_GZIP=y\n' "$INITRAMFS_CPIO" >> "$TMP_INITRAMFS_CFG"
fi

# SDMA RAM-script firmware (linux-firmware imx/sdma/sdma-imx6q.bin, see
# firmware/README.md). Built into the kernel image with EXTRA_FIRMWARE so
# imx-sdma (=y) finds it at probe without userspace or /lib/firmware.
# Optional: if the blob is missing the build still succeeds and imx-sdma falls
# back to the i.MX6Q ROM scripts (SSI audio DMA uses ROM scripts; ECSPI TX DMA
# needs the RAM script mcu_2_ecspi, without it spi-imx is expected to fall
# back to PIO).
# The blob is NOT kept in this repo (INV-FW-03, no proprietary blobs): it is
# fetched at build time from linux-firmware.git at a pinned commit into the
# build directory and checked against its SHA-256. SP16_SDMA_FW=<file> uses a
# local copy instead; SP16_SDMA_FW=none skips it (ROM scripts only).
SDMA_FW_DIR="$BUILD_DIR/firmware"
SDMA_FW_REL="imx/sdma/sdma-imx6q.bin"
SDMA_FW_SHA256="8295b3a4e1aa7b41cabca166da2357848fd172203893e94ecb84fe42143f495e"
SDMA_FW_URL="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/imx/sdma/sdma-imx6q.bin?id=100fdccfa910d30b5cdf62a85e016687b45ca270"
sdma_fw_ok() { [ -f "$1" ] && [ "$(sha256sum "$1" | awk '{print $1}')" = "$SDMA_FW_SHA256" ]; }
mkdir -p "$SDMA_FW_DIR/imx/sdma"
if [ "${SP16_SDMA_FW:-}" = "none" ]; then
  rm -f "$SDMA_FW_DIR/$SDMA_FW_REL"
elif [ -n "${SP16_SDMA_FW:-}" ]; then
  cp "$SP16_SDMA_FW" "$SDMA_FW_DIR/$SDMA_FW_REL"
elif ! sdma_fw_ok "$SDMA_FW_DIR/$SDMA_FW_REL"; then
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL --retry 2 -o "$SDMA_FW_DIR/$SDMA_FW_REL.tmp" "$SDMA_FW_URL" \
      && mv "$SDMA_FW_DIR/$SDMA_FW_REL.tmp" "$SDMA_FW_DIR/$SDMA_FW_REL" \
      || rm -f "$SDMA_FW_DIR/$SDMA_FW_REL.tmp"
  fi
fi
if [ -f "$SDMA_FW_DIR/$SDMA_FW_REL" ] && ! sdma_fw_ok "$SDMA_FW_DIR/$SDMA_FW_REL"; then
  echo "error: $SDMA_FW_REL SHA-256 mismatch, refusing to build it in" >&2
  exit 1
fi
if [ -f "$SDMA_FW_DIR/$SDMA_FW_REL" ]; then
  printf 'CONFIG_EXTRA_FIRMWARE="%s"\nCONFIG_EXTRA_FIRMWARE_DIR="%s"\n' "$SDMA_FW_REL" "$SDMA_FW_DIR" >> "$TMP_INITRAMFS_CFG"
else
  echo "warning: $SDMA_FW_DIR/$SDMA_FW_REL missing; imx-sdma will use ROM scripts only" >&2
fi

if [ "$SP16_KCONFIG" = "min" ]; then
  # Everything not asked for is off. sp16.config comes last, so its policy
  # choices win over the platform list.
  MIN_ALLCONFIG="$BUILD_DIR/.sp16-min.allconfig"
  # one line per symbol, the last file wins (no kconfig override warnings)
  python3 "$REPO_ROOT/tools/sp16-min-kconfig.py" merge "$MIN_ALLCONFIG" "$MIN_FRAGMENT" "$CONFIG_FRAGMENT" "$TMP_INITRAMFS_CFG" ${BOARD_FRAGMENT:+"$BOARD_FRAGMENT"}
  rm -f "$BUILD_DIR/.config"
  make -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" HOSTCC="$KERNEL_HOSTCC" KCONFIG_ALLCONFIG="$MIN_ALLCONFIG" allnoconfig
  # allnoconfig drops a symbol whose dependencies are not met without a word:
  # every value asked for must be in the resolved .config.
  python3 "$REPO_ROOT/tools/sp16-min-kconfig.py" check "$MIN_ALLCONFIG" "$BUILD_DIR/.config"
else
  "$KSRC_DIR/scripts/kconfig/merge_config.sh" -m -O "$BUILD_DIR" "$BUILD_DIR/.config" "$CONFIG_FRAGMENT" "$TMP_INITRAMFS_CFG"

  make -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" HOSTCC="$KERNEL_HOSTCC" olddefconfig
fi

DTB_REL="nxp/imx/$DTB_NAME.dtb"
make -j"$JOBS" -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" HOSTCC="$KERNEL_HOSTCC" "$DTB_REL"

BUILT_DTB="$BUILD_DIR/arch/arm/boot/dts/$DTB_REL"
if [ ! -f "$BUILT_DTB" ]; then
  echo "error: DTB was not produced: $BUILT_DTB" >&2
  exit 1
fi
cp "$BUILT_DTB" "$OUT_DIR/$DTB_NAME.dtb"

python3 - "$OUT_DIR/$DTB_NAME.dtb" <<'PY'
import struct
import sys

with open(sys.argv[1], "rb") as f:
    data = f.read()
if len(data) < 40:
    sys.stderr.write("error: DTB too small\n")
    sys.exit(1)
magic, totalsize = struct.unpack_from(">II", data, 0)
if magic != 0xD00DFEED or totalsize != len(data):
    sys.stderr.write(f"error: invalid DTB header magic=0x{magic:08x} totalsize={totalsize} len={len(data)}\n")
    sys.exit(1)
print(f"DTB OK: {sys.argv[1]} ({len(data)} bytes)")
PY

if [ "$DTB_ONLY" = "1" ]; then
  exit 0
fi

make -j"$JOBS" -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" HOSTCC="$KERNEL_HOSTCC" zImage

BUILT_ZIMAGE="$BUILD_DIR/arch/arm/boot/zImage"
if [ ! -f "$BUILT_ZIMAGE" ]; then
  echo "error: zImage was not produced: $BUILT_ZIMAGE" >&2
  exit 1
fi

OUT_ZIMAGE_DTB="$OUT_DIR/$OUT_IMAGE_NAME"
cat "$BUILT_ZIMAGE" "$OUT_DIR/$DTB_NAME.dtb" > "$OUT_ZIMAGE_DTB"

python3 - "$BUILT_ZIMAGE" "$OUT_DIR/$DTB_NAME.dtb" "$OUT_ZIMAGE_DTB" <<'PY'
import os
import struct
import sys

with open(sys.argv[1], "rb") as f:
    zimg = f.read()
with open(sys.argv[2], "rb") as f:
    dtb = f.read()
with open(sys.argv[3], "rb") as f:
    comb = f.read()

if len(comb) > 16777216:
    sys.stderr.write(f"error: {os.path.basename(sys.argv[3])} exceeds 16 MiB ({len(comb)} bytes)\n")
    sys.exit(1)
if len(zimg) < 64:
    sys.stderr.write("error: zImage too small\n")
    sys.exit(1)
(zmagic,) = struct.unpack_from("<I", zimg, 0x24)
if zmagic != 0x016F2818:
    sys.stderr.write(f"error: invalid ARM zImage magic 0x{zmagic:08x}\n")
    sys.exit(1)
(fdt_magic,) = struct.unpack_from(">I", comb, len(zimg))
if fdt_magic != 0xD00DFEED:
    sys.stderr.write(f"error: invalid appended FDT magic 0x{fdt_magic:08x}\n")
    sys.exit(1)
print(f"{os.path.basename(sys.argv[3])} OK: {sys.argv[3]} ({len(comb)} bytes = zImage {len(zimg)} + dtb {len(dtb)})")
PY
