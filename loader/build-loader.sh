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

WORK_DIR=$(resolve_path "${WORK_DIR:-${SP16_WORK_DIR:-/tmp/sp16-nk-work}}")
OUT_DIR=$(resolve_path "${OUT_DIR:-out}")
KSRC_DIR="$WORK_DIR/src/linux-3.0.101"
BUILD_DIR="$WORK_DIR/build-kexec-ram"
SYMVERS_FILE="$REPO_ROOT/stock-kbuild/Module.symvers"
CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabi-}

if ! command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1; then
  if [ -d /opt/sp16/toolchain/bin ] && [ -x "/opt/sp16/toolchain/bin/${CROSS_COMPILE}gcc" ]; then
    PATH="/opt/sp16/toolchain/bin:$PATH"
    export PATH
  fi
fi

if ! command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1; then
  echo "error: cross compiler not found in PATH: ${CROSS_COMPILE}gcc" >&2
  exit 1
fi

if [ ! -f "$SYMVERS_FILE" ]; then
  echo "error: missing stock Module.symvers: $SYMVERS_FILE" >&2
  exit 1
fi

if [ ! -f "$KSRC_DIR/Module.symvers" ] || [ ! -f "$KSRC_DIR/include/config/kernel.release" ]; then
  sh "$REPO_ROOT/stock-kbuild/build-symvers.sh"
fi

if [ ! -f "$KSRC_DIR/Module.symvers" ]; then
  echo "error: kernel tree Module.symvers missing after stock-kbuild: $KSRC_DIR/Module.symvers" >&2
  exit 1
fi

LOADER_KBUILD="$REPO_ROOT/loader/Kbuild"
LOADER_MAIN="$REPO_ROOT/loader/kexec_ram.c"
LOADER_VAL_C="$REPO_ROOT/loader/kexec_validate.c"
LOADER_VAL_H="$REPO_ROOT/loader/kexec_validate.h"
STUB_ASM="$REPO_ROOT/stub/kexec_trampoline.S"
STUB_HDR="$REPO_ROOT/stub/kexec_trampoline_abi.h"

for req in "$LOADER_KBUILD" "$LOADER_MAIN" "$LOADER_VAL_C" "$LOADER_VAL_H" "$STUB_ASM" "$STUB_HDR"; do
  if [ ! -f "$req" ]; then
    echo "error: required loader/stub source missing: $req" >&2
    exit 1
  fi
done

mkdir -p "$BUILD_DIR" "$OUT_DIR"

cp "$LOADER_KBUILD" "$BUILD_DIR/Kbuild"
cp "$LOADER_MAIN" "$BUILD_DIR/kexec_ram_mod.c"
cp "$LOADER_VAL_C" "$BUILD_DIR/kexec_validate.c"
cp "$LOADER_VAL_H" "$BUILD_DIR/kexec_validate.h"
cp "$STUB_ASM" "$BUILD_DIR/kexec_trampoline.S"
cp "$STUB_HDR" "$BUILD_DIR/kexec_trampoline_abi.h"

KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-builder}
KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-sp16-cleanroom}
export KBUILD_BUILD_USER KBUILD_BUILD_HOST

make -C "$KSRC_DIR" \
  ARCH=arm \
  CROSS_COMPILE="$CROSS_COMPILE" \
  M="$BUILD_DIR" \
  KBUILD_EXTRA_SYMBOLS="$SYMVERS_FILE" \
  modules

if [ ! -f "$BUILD_DIR/kexec_ram.ko" ]; then
  echo "error: kexec_ram.ko was not produced in $BUILD_DIR" >&2
  exit 1
fi

cp "$BUILD_DIR/kexec_ram.ko" "$OUT_DIR/kexec_ram.ko"

python3 "$REPO_ROOT/stock-kbuild/extract_symvers.py" \
  --check-abi "$OUT_DIR/kexec_ram.ko" \
  --symvers "$SYMVERS_FILE"

echo "build-loader OK: $OUT_DIR/kexec_ram.ko"
