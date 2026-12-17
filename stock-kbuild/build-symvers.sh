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
CACHE_DIR=$(resolve_path "${CACHE_DIR:-$WORK_DIR/cache}")
OUT_DIR=$(resolve_path "${OUT_DIR:-out}")

LOCK_FILE="$SCRIPT_DIR/upstream-ref.lock.json"
PATCH_FILE="$SCRIPT_DIR/patches/0001-gcc13-kbuild-compat.patch"
CONFIG_FILE="$SCRIPT_DIR/config-3.0.101-sp16"
SCMVERSION_FILE="$SCRIPT_DIR/scmversion"
SYMVERS_FILE="$SCRIPT_DIR/Module.symvers"
CROSS_COMPILE=${CROSS_COMPILE:-arm-linux-gnueabi-}

for req in "$LOCK_FILE" "$PATCH_FILE" "$CONFIG_FILE" "$SCMVERSION_FILE" "$SYMVERS_FILE"; do
  if [ ! -f "$req" ]; then
    echo "error: required stock-kbuild artifact missing: $req" >&2
    exit 1
  fi
done

if ! command -v "${CROSS_COMPILE}gcc" >/dev/null 2>&1; then
  echo "error: cross compiler not found in PATH: ${CROSS_COMPILE}gcc" >&2
  exit 1
fi

KERNEL_INFO=$(python3 - "$LOCK_FILE" <<'PY'
import json
import sys

with open(sys.argv[1], "r", encoding="utf-8") as handle:
    data = json.load(handle)

url = data.get("kernelOrgUrl", "")
sha = data.get("kernelOrgSha256", "")
if not url or not sha:
    sys.stderr.write("error: upstream-ref.lock.json missing kernelOrgUrl or kernelOrgSha256\n")
    sys.exit(1)
print(url)
print(sha)
PY
)

KERNEL_URL=$(printf '%s\n' "$KERNEL_INFO" | sed -n '1p')
KERNEL_SHA256=$(printf '%s\n' "$KERNEL_INFO" | sed -n '2p')

mkdir -p "$WORK_DIR" "$CACHE_DIR"
TARBALL="$CACHE_DIR/linux-3.0.101.tar.xz"
FALLBACK_TARBALL="$WORK_DIR/linux-3.0.101.tar.xz"

if [ ! -f "$TARBALL" ] && [ -f "$FALLBACK_TARBALL" ]; then
  cp "$FALLBACK_TARBALL" "$TARBALL"
fi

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
    curl -fsSL -o "$PART_FILE" "$KERNEL_URL"
  elif command -v wget >/dev/null 2>&1; then
    wget -q -O "$PART_FILE" "$KERNEL_URL"
  else
    echo "error: neither curl nor wget is available to fetch $KERNEL_URL" >&2
    exit 1
  fi
  mv "$PART_FILE" "$TARBALL"
fi

if ! verify_sha256 "$TARBALL" "$KERNEL_SHA256"; then
  echo "error: SHA-256 verification failed for $TARBALL (expected $KERNEL_SHA256)" >&2
  rm -f "$TARBALL"
  exit 1
fi

KSRC_BASE="$WORK_DIR/src"
KSRC_DIR="$KSRC_BASE/linux-3.0.101"
PATCH_STAMP="$KSRC_DIR/.sp16-gcc13-patched"

if [ ! -f "$KSRC_DIR/Makefile" ]; then
  mkdir -p "$KSRC_BASE"
  tar -xJf "$TARBALL" -C "$KSRC_BASE"
fi

if [ ! -f "$PATCH_STAMP" ]; then
  if patch -d "$KSRC_DIR" -p1 -N --dry-run < "$PATCH_FILE" >/dev/null 2>&1; then
    patch -d "$KSRC_DIR" -p1 -N --batch < "$PATCH_FILE"
  elif ! patch -d "$KSRC_DIR" -p1 -R --dry-run < "$PATCH_FILE" >/dev/null 2>&1; then
    echo "error: failed to apply $PATCH_FILE cleanly in $KSRC_DIR" >&2
    exit 1
  fi
  : > "$PATCH_STAMP"
fi

cp "$CONFIG_FILE" "$KSRC_DIR/.config"
cp "$SCMVERSION_FILE" "$KSRC_DIR/.scmversion"
cp "$SYMVERS_FILE" "$KSRC_DIR/Module.symvers"

JOBS=1
if command -v nproc >/dev/null 2>&1; then
  JOBS=$(nproc)
fi

(yes "" 2>/dev/null || true) | make -C "$KSRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" oldconfig >/dev/null
make -j"$JOBS" -C "$KSRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" modules_prepare
make -j"$JOBS" -C "$KSRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" scripts/mod/modpost

HELLO_DIR="$REPO_ROOT/loader/hello_probe"
if [ -f "$HELLO_DIR/Makefile" ] && [ -f "$HELLO_DIR/hello_probe.c" ]; then
  HELLO_BUILD_DIR="$WORK_DIR/build-hello-probe"
  mkdir -p "$OUT_DIR" "$HELLO_BUILD_DIR"
  cp "$HELLO_DIR/hello_probe.c" "$HELLO_BUILD_DIR/hello_probe.c"
  cp "$HELLO_DIR/Makefile" "$HELLO_BUILD_DIR/Makefile"
  make -C "$KSRC_DIR" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" \
    M="$HELLO_BUILD_DIR" \
    KBUILD_EXTRA_SYMBOLS="$SYMVERS_FILE" \
    modules
  cp "$HELLO_BUILD_DIR/hello_probe.ko" "$OUT_DIR/hello_probe.ko"
  python3 "$SCRIPT_DIR/extract_symvers.py" \
    --check-abi "$OUT_DIR/hello_probe.ko" \
    --symvers "$SYMVERS_FILE"
fi

KREL=$(cat "$KSRC_DIR/include/config/kernel.release")
echo "stock-kbuild OK: $KSRC_DIR (kernel.release=$KREL)"
