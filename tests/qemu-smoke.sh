#!/bin/sh
# tests/qemu-smoke.sh -- Wave 4 QEMU sabrelite headless smoke gate for Linux 6.12
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
IMAGE="$REPO_ROOT/out/zImage-sp16-dtb"
DTB_PATH=""

usage() {
    printf '%s\n' "Usage: qemu-smoke.sh [--image <path>] [--dtb <path>] [--help]"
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
        --dtb)
            if [ "$#" -lt 2 ]; then
                echo "qemu-smoke: --dtb requires a path" >&2
                exit 1
            fi
            DTB_PATH="$2"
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

if [ -n "$DTB_PATH" ] && [ ! -f "$DTB_PATH" ]; then
    echo "qemu-smoke: dtb not found: $DTB_PATH" >&2
    exit 1
fi

TMP_DIR=$(mktemp -d)
LOG_FILE="$TMP_DIR/console"
cleanup() {
    rm -f "$LOG_FILE" "$TMP_DIR/zImage" "$TMP_DIR/sp16.dtb"
    rmdir "$TMP_DIR"
}
trap cleanup EXIT
trap 'if [ -s "$LOG_FILE" ]; then cat "$LOG_FILE" >&2; fi; exit 1' INT TERM

# The ARM decompressor can prefer an appended DTB over QEMU's patched tree.
# Always inspect the image, including when the caller supplies --dtb.
QEMU_KERNEL="$IMAGE"
QEMU_DTB="$DTB_PATH"
if ! command -v python3 >/dev/null 2>&1; then
    echo "qemu-smoke: python3 is required to inspect the zImage header" >&2
    exit 1
fi
SPLIT_RESULT=$(python3 - "$IMAGE" "$TMP_DIR" <<'PY'
import struct, sys

image_path = sys.argv[1]
tmp_dir = sys.argv[2]
with open(image_path, "rb") as f:
    data = f.read()

# ARM zImage header: magic at 0x24, _start at 0x28, _edata at 0x2C.
if len(data) < 0x30:
    print("passthrough")
    sys.exit(0)

magic, start, edata = struct.unpack_from("<III", data, 0x24)
zsize = edata - start
is_zimage = (magic == 0x016F2818)

if not is_zimage:
    print("passthrough")
    sys.exit(0)

if zsize < 64 or zsize >= len(data):
    print("needs-dtb")
    sys.exit(0)

if len(data) - zsize >= 8:
    fdt_magic, fdt_totalsize = struct.unpack_from(">II", data, zsize)
    if fdt_magic == 0xD00DFEED and fdt_totalsize == len(data) - zsize:
        with open(tmp_dir + "/zImage", "wb") as f:
            f.write(data[:zsize])
        with open(tmp_dir + "/sp16.dtb", "wb") as f:
            f.write(data[zsize:])
        print("split")
        sys.exit(0)

print("needs-dtb")
PY
) || {
    echo "qemu-smoke: failed to inspect kernel image header" >&2
    exit 1
}
case "$SPLIT_RESULT" in
    split)
        QEMU_KERNEL="$TMP_DIR/zImage"
        QEMU_DTB="${DTB_PATH:-$TMP_DIR/sp16.dtb}"
        ;;
    passthrough) ;;
    needs-dtb)
        if [ -z "$QEMU_DTB" ]; then
            echo "qemu-smoke: image is a raw zImage without appended DTB; --dtb is required when CONFIG_ARM_ATAG_DTB_COMPAT is disabled" >&2
            exit 1
        fi
        ;;
    *)
        echo "qemu-smoke: unexpected image probe result: $SPLIT_RESULT" >&2
        exit 1
        ;;
esac

# QEMU replaces /chosen/bootargs. Exercise early forced IRQ setup on every
# smoke boot without importing the board's isolation or affinity policy.
# The board's tree has no stdout-path, so earlycon needs the UART1 address.
set -- -M sabrelite -m 1024 -smp 4 -kernel "$QEMU_KERNEL"
if [ -n "$QEMU_DTB" ]; then
    set -- "$@" -dtb "$QEMU_DTB"
fi

QEMU_RC=0
timeout 60 qemu-system-arm "$@" \
    -append "console=ttymxc0,115200 earlycon=ec_imx6q,0x02020000 threadirqs drm_kms_helper.fbdev_emulation=0 panic=-1 sp16_qemu_smoke=1" \
    -nographic -no-reboot -monitor none -serial stdio >"$LOG_FILE" 2>&1 || QEMU_RC=$?

if [ "$QEMU_RC" -ne 0 ]; then
    if [ "$QEMU_RC" -eq 124 ]; then
        echo "qemu-smoke: FAIL (timed out after 60 seconds)" >&2
    else
        echo "qemu-smoke: FAIL (qemu-system-arm exited $QEMU_RC)" >&2
    fi
    cat "$LOG_FILE" >&2
    exit 1
fi

# A warning can occur well before /init and still allow all milestones.
# Match the forcing routine itself or its presence in the ARM patch trace.
if ! LC_ALL=C awk '
    /WARNING:/ { patch = /__patch_text_real/ }
    /---\[ end trace/ { patch = 0 }
    (patch || /WARNING:/) && /(^|[[:space:]])setup_forced_irqthreads([^[:alnum:]_]|$)/ { exit 1 }
' "$LOG_FILE"; then
    echo "qemu-smoke: FAIL (forced IRQ setup warning)" >&2
    cat "$LOG_FILE" >&2
    exit 1
fi

# A stalled kernel can recover and print every success milestone. Check the
# whole console and retain matching diagnostics even outside the tail below.
if LC_ALL=C grep -E \
    -e '(^|[[:space:]])rcu_(preempt|sched) (self-)?detected (expedited )?stalls?( on CPU|, but suppressed)' \
    -e "(^|[[:space:]])rcu_(preempt|sched) kthread (starved|timer wakeup didn't happen) for [0-9]+ jiffies" \
    "$LOG_FILE" >&2; then
    echo "qemu-smoke: FAIL (RCU stall or grace-period delay)" >&2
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
check_milestone "earlycon: ec_imx6q0 at MMIO 0x02020000"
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
