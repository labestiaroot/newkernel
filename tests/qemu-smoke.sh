#!/bin/sh
# tests/qemu-smoke.sh -- Wave 4 QEMU sabrelite headless smoke gate for Linux 6.12
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
IMAGE="$REPO_ROOT/out/zImage-sp16-dtb"

usage() {
    printf '%s\n' "Usage: qemu-smoke.sh [--image <path>] [--help]"
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --image)
            if [ "$#" -lt 2 ]; then
                echo "qemu-smoke: --image requires a path" >&2
                exit 1
            fi
            IMAGE="$2"
            shift 2
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "qemu-smoke: unknown argument: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

if ! command -v qemu-system-arm >/dev/null 2>&1; then
    echo "qemu-smoke: qemu-system-arm not found in PATH" >&2
    exit 1
fi

if [ ! -f "$IMAGE" ]; then
    echo "qemu-smoke: kernel image not found: $IMAGE" >&2
    exit 1
fi

LOG_FILE=$(mktemp)
cleanup() {
    rm -f "$LOG_FILE"
}
trap cleanup EXIT INT TERM

QEMU_RC=0
timeout 60 qemu-system-arm -M sabrelite -m 1024 -smp 4 \
    -kernel "$IMAGE" \
    -append "console=ttymxc0,115200 earlycon drm_kms_helper.fbdev_emulation=0 panic=-1 sp16_qemu_smoke=1" \
    -nographic -no-reboot -monitor none -serial stdio >"$LOG_FILE" 2>&1 || QEMU_RC=$?

if [ "$QEMU_RC" -ne 0 ]; then
    echo "qemu-smoke: FAIL (qemu-system-arm exited $QEMU_RC)" >&2
    tail -n 60 "$LOG_FILE" >&2 || true
    exit 1
fi

check_milestone() {
    if ! grep -F -q -- "$1" "$LOG_FILE"; then
        echo "qemu-smoke: FAIL (missing console milestone: $1)" >&2
        tail -n 60 "$LOG_FILE" >&2 || true
        exit 1
    fi
}

check_milestone "Linux version 6.12."
check_milestone "Machine model: Pioneer DJ TORAIZ SP-16"
check_milestone "ramoops: using 0x100000@0x4ff00000"
check_milestone "SP16_STAGE3_INIT_START"
check_milestone "SP16_UNAME: Linux 6.12."
check_milestone "SP16_CPUS_ONLINE: 0-3"
check_milestone "SP16_ZERO_FLASH_OK"
check_milestone "SP16_STAGE3_INIT_READY"
check_milestone "SP16_QEMU_SMOKE_PASS"

echo "qemu-smoke PASS ($IMAGE)"
exit 0
