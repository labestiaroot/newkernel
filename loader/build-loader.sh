#!/bin/sh
set -eu

board=sp16
if [ "$#" -ne 0 ]; then
  if [ "$#" -ne 2 ] || [ "$1" != "--board" ]; then
    echo "usage: build-loader.sh [--board sp16|djs1000]" >&2
    exit 1
  fi
  board=$2
fi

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
extractor="$REPO_ROOT/stock-kbuild/extract_symvers.py"
expected=$(python3 "$extractor" --board "$board" --print-release)
if [ "$board" = djs1000 ]; then
  KSRC_DIR=$(resolve_path "${DJS_KSRC_DIR:?set DJS_KSRC_DIR to a prepared stock DJS tree}")
  SYMVERS_FILE="$KSRC_DIR/Module.symvers"
  BUILD_DIR="$BUILD_DIR/djs1000"
  OUT_DIR="$OUT_DIR/djs1000"
fi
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
  if [ "$board" != sp16 ]; then
    echo "error: prepare the DJS kernel and matching symbols first" >&2
    exit 1
  fi
  sh "$REPO_ROOT/stock-kbuild/build-symvers.sh"
fi

if [ ! -f "$KSRC_DIR/Module.symvers" ]; then
  echo "error: kernel tree Module.symvers missing after stock-kbuild: $KSRC_DIR/Module.symvers" >&2
  exit 1
fi

if [ "$(cat "$KSRC_DIR/include/config/kernel.release")" != "$expected" ]; then
  echo "error: kernel tree does not match $board ($expected)" >&2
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

extra_symbols=$SYMVERS_FILE
if [ "$board" = djs1000 ]; then
  # Kbuild reads this board's own Module.symvers directly.
  extra_symbols=
fi
make -C "$KSRC_DIR" \
  ARCH=arm \
  CROSS_COMPILE="$CROSS_COMPILE" \
  M="$BUILD_DIR" \
  SP16_LOADER_BOARD="$board" \
  KBUILD_EXTRA_SYMBOLS="$extra_symbols" \
  modules

if [ ! -f "$BUILD_DIR/kexec_ram.ko" ]; then
  echo "error: kexec_ram.ko was not produced in $BUILD_DIR" >&2
  exit 1
fi

python3 "$extractor" --board "$board" \
  --check-abi "$BUILD_DIR/kexec_ram.ko" \
  --symvers "$SYMVERS_FILE"

cp "$BUILD_DIR/kexec_ram.ko" "$OUT_DIR/kexec_ram.ko"
echo "build-loader OK: $OUT_DIR/kexec_ram.ko"
