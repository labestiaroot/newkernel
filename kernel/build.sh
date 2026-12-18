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
DTS_FILE="$SCRIPT_DIR/dts/imx6q-toraiz-sp16.dts"
PATCH_SERIES="$SCRIPT_DIR/patches/series"

for req in "$LOCK_FILE" "$CONFIG_FRAGMENT" "$DTS_FILE" "$PATCH_SERIES"; do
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
if command -v ccache >/dev/null 2>&1; then
  KERNEL_CC="ccache ${CROSS_COMPILE}gcc"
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
  { cat series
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
  tar -xJf "$TARBALL" -C "$KSRC_BASE"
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
cp "$DTS_FILE" "$DTS_TARGET_DIR/imx6q-toraiz-sp16.dts"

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
mkdir -p "$BUILD_DIR"

KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-builder}
KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-sp16-cleanroom}
KCFLAGS="${KCFLAGS:+$KCFLAGS }-ffile-prefix-map=$KSRC_DIR=. -ffile-prefix-map=$BUILD_DIR=. -ffile-prefix-map=$REPO_ROOT=."
export KBUILD_BUILD_USER KBUILD_BUILD_HOST KCFLAGS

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

make -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" "$DEFCONFIG"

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
# MANDATORY since Round 10 (F39): SSI1-3 now use IMX_DMATYPE_SSI_DUAL
# (10), whose SDMA script lives ONLY in the RAM firmware
# (imx-sdma.c: is_ram_script=true for SSI_DUAL; probe fails without
# fw_loaded). A missing/mismatched blob is therefore a hard build
# error, not a silent ROM-script fallback (which would half-rate or
# fail every SSI stream). Keep patch 0006 in place regardless: its
# else-branch clears stale dual bits only when dual FIFO is unused,
# so the single-FIFO fallback path stays correct if the DTS dmas
# type is ever reverted to 1.
# The blob is NOT kept in this repo (INV-FW-03, no proprietary blobs): it is
# fetched at build time from linux-firmware.git at a pinned commit into the
# build directory and checked against its SHA-256. SP16_SDMA_FW=<file> uses a
# local copy instead; SP16_SDMA_FW=none is REFUSED (see below).
SDMA_FW_DIR="$BUILD_DIR/firmware"
SDMA_FW_REL="imx/sdma/sdma-imx6q.bin"
SDMA_FW_SHA256="8295b3a4e1aa7b41cabca166da2357848fd172203893e94ecb84fe42143f495e"
SDMA_FW_URL="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/imx/sdma/sdma-imx6q.bin?id=100fdccfa910d30b5cdf62a85e016687b45ca270"
sdma_fw_ok() { [ -f "$1" ] && [ "$(sha256sum "$1" | awk '{print $1}')" = "$SDMA_FW_SHA256" ]; }
mkdir -p "$SDMA_FW_DIR/imx/sdma"
if [ "${SP16_SDMA_FW:-}" = "none" ]; then
  echo "error: SP16_SDMA_FW=none refused: SSI dual-FIFO (IMX_DMATYPE_SSI_DUAL) requires the RAM script (F39)" >&2
  exit 1
elif [ -n "${SP16_SDMA_FW:-}" ]; then
  cp "$SP16_SDMA_FW" "$SDMA_FW_DIR/$SDMA_FW_REL"
fi
# Fetch if missing; refuse if present-but-mismatched (never silently
# build a kernel whose dual-FIFO SDMA script cannot load).
if [ -f "$SDMA_FW_DIR/$SDMA_FW_REL" ] && ! sdma_fw_ok "$SDMA_FW_DIR/$SDMA_FW_REL"; then
  echo "error: $SDMA_FW_REL SHA-256 mismatch, refusing to build it in" >&2
  exit 1
fi
if [ ! -f "$SDMA_FW_DIR/$SDMA_FW_REL" ]; then
  if command -v curl >/dev/null 2>&1; then
    curl -fsSL --retry 2 -o "$SDMA_FW_DIR/$SDMA_FW_REL.tmp" "$SDMA_FW_URL" \
      && mv "$SDMA_FW_DIR/$SDMA_FW_REL.tmp" "$SDMA_FW_DIR/$SDMA_FW_REL" \
      || rm -f "$SDMA_FW_DIR/$SDMA_FW_REL.tmp"
  fi
fi
if [ ! -f "$SDMA_FW_DIR/$SDMA_FW_REL" ] || ! sdma_fw_ok "$SDMA_FW_DIR/$SDMA_FW_REL" ]; then
  echo "error: $SDMA_FW_REL missing or SHA-256 mismatch; mandatory for SSI dual-FIFO (F39)" >&2
  exit 1
fi
printf 'CONFIG_EXTRA_FIRMWARE="%s"\nCONFIG_EXTRA_FIRMWARE_DIR="%s"\n' "$SDMA_FW_REL" "$SDMA_FW_DIR" >> "$TMP_INITRAMFS_CFG"

"$KSRC_DIR/scripts/kconfig/merge_config.sh" -m -O "$BUILD_DIR" "$BUILD_DIR/.config" "$CONFIG_FRAGMENT" "$TMP_INITRAMFS_CFG"

make -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" olddefconfig

DTB_REL="nxp/imx/imx6q-toraiz-sp16.dtb"
make -j"$JOBS" -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" "$DTB_REL"

BUILT_DTB="$BUILD_DIR/arch/arm/boot/dts/$DTB_REL"
if [ ! -f "$BUILT_DTB" ]; then
  echo "error: DTB was not produced: $BUILT_DTB" >&2
  exit 1
fi
cp "$BUILT_DTB" "$OUT_DIR/imx6q-toraiz-sp16.dtb"

python3 - "$OUT_DIR/imx6q-toraiz-sp16.dtb" <<'PY'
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

make -j"$JOBS" -C "$KSRC_DIR" O="$BUILD_DIR" ARCH="$KARCH" CROSS_COMPILE="$CROSS_COMPILE" CC="$KERNEL_CC" zImage

BUILT_ZIMAGE="$BUILD_DIR/arch/arm/boot/zImage"
if [ ! -f "$BUILT_ZIMAGE" ]; then
  echo "error: zImage was not produced: $BUILT_ZIMAGE" >&2
  exit 1
fi

OUT_ZIMAGE_DTB="$OUT_DIR/zImage-sp16-dtb"
cat "$BUILT_ZIMAGE" "$OUT_DIR/imx6q-toraiz-sp16.dtb" > "$OUT_ZIMAGE_DTB"

python3 - "$BUILT_ZIMAGE" "$OUT_DIR/imx6q-toraiz-sp16.dtb" "$OUT_ZIMAGE_DTB" <<'PY'
import struct
import sys

with open(sys.argv[1], "rb") as f:
    zimg = f.read()
with open(sys.argv[2], "rb") as f:
    dtb = f.read()
with open(sys.argv[3], "rb") as f:
    comb = f.read()

if len(comb) > 16777216:
    sys.stderr.write(f"error: zImage-sp16-dtb exceeds 16 MiB ({len(comb)} bytes)\n")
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
print(f"zImage-sp16-dtb OK: {sys.argv[3]} ({len(comb)} bytes = zImage {len(zimg)} + dtb {len(dtb)})")
PY
