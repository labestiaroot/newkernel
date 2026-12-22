#!/usr/bin/env python3
"""Boot a DJS-1000 kernel build in QEMU and check the Stage 3 smoke milestones.

QEMU's SabreLite machine shares the DJS-1000 SoC but none of its board parts.
A pass shows that the kernel, the DJS device tree and the initramfs reach
Stage 3 on four emulated cores. It says nothing about DJS pins, audio, USB,
power or the stock handoff. The build tree and its device tree stay unchanged.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
from check_djs_layout import build_dimensions, build_paths, loader_limits

MILESTONES = (
    "Linux version 6.12.",
    "Machine model: Pioneer DJ DJS-1000",
    "SP16_STAGE3_INIT_START",
    "SP16_UNAME: Linux 6.12.",
    "SP16_CPUS_ONLINE: 0-3",
    "SP16_ZERO_FLASH_OK",
    "DJS_BRINGUP_OK",
    "SP16_STAGE3_INIT_READY",
    "SP16_QEMU_SMOKE_PASS",
)
FAILURES = (
    re.compile(r"DJS_BRINGUP_FAIL"),
    re.compile(r"Kernel panic"),
    re.compile(r"(^|\s)rcu_(preempt|sched) (self-)?detected (expedited )?stalls?( on CPU|, but suppressed)"),
    re.compile(r"rcu_(preempt|sched) kthread (starved|timer wakeup didn't happen) for \d+ jiffies"),
)
APPEND = "console=ttymxc0,115200 earlycon panic=-1 sp16_qemu_smoke=1"


def fdt(*args):
    result = subprocess.run(list(args), capture_output=True, text=True)
    if result.returncode:
        raise ValueError(f"{args[0]} failed on the DTB copy: {result.stderr.strip()}")
    return result.stdout.strip()


def console_tree(source, copy):
    # Enable the serial0 UART in a copy only. PIO avoids the emulated SDMA.
    copy.write_bytes(source.read_bytes())
    uart = fdt("fdtget", "-t", "s", str(copy), "/aliases", "serial0")
    if not uart.startswith("/"):
        raise ValueError("serial0 alias does not name a node")
    fdt("fdtput", "-t", "s", str(copy), uart, "status", "okay")
    fdt("fdtput", "-d", str(copy), uart, "dmas", "dma-names")
    # Linux uses the i.MX watchdog to reset SabreLite on smoke completion.
    reset = fdt("fdtget", "-t", "s", str(copy), "/aliases", "watchdog0")
    if not reset.startswith("/") or fdt("fdtget", "-t", "s", str(copy), reset, "status") != "disabled":
        raise ValueError("expected a disabled watchdog0 for QEMU reset")
    fdt("fdtput", "-t", "s", str(copy), reset, "status", "okay")
    fdt("fdtput", "-p", "-t", "s", str(copy), "/chosen", "stdout-path", "serial0:115200n8")


def check_console(log):
    for pattern in FAILURES:
        if pattern.search(log):
            raise ValueError(f"console shows a failure: {pattern.pattern}")
    position = 0
    for milestone in MILESTONES:
        found = log.find(milestone, position)
        if found < 0:
            raise ValueError(f"missing or out-of-order milestone: {milestone}")
        position = found + len(milestone)


def boot(paths, dtb, timeout):
    command = [
        "qemu-system-arm", "-M", "sabrelite", "-m", "1024", "-smp", "4",
        "-kernel", str(paths.zimage), "-dtb", str(dtb), "-append", APPEND,
        "-nic", "none", "-nographic", "-no-reboot", "-monitor", "none", "-serial", "stdio",
    ]
    try:
        result = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired as exc:
        print((exc.stdout or b"").decode("utf-8", "replace"))
        raise ValueError(f"QEMU did not finish within {timeout} s") from None
    log = (result.stdout + result.stderr).decode("utf-8", "replace")
    print(log)
    if result.returncode:
        raise ValueError(f"qemu-system-arm exited {result.returncode}")
    check_console(log)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--build-dir", type=Path, required=True, help="ARM kernel output directory")
    parser.add_argument("--timeout", type=int, default=120, help="seconds before QEMU is stopped")
    args = parser.parse_args()
    try:
        limit, _, ram_start = loader_limits()
        build_dimensions(args.build_dir, ram_start, limit)
        paths = build_paths(args.build_dir)
        with tempfile.TemporaryDirectory(prefix="djs-qemu-") as tmp:
            copy = Path(tmp) / paths.dtb.name
            console_tree(paths.dtb, copy)
            boot(paths, copy, args.timeout)
    except (OSError, ValueError) as exc:
        print(f"DJS QEMU smoke failed: {exc}", file=sys.stderr)
        return 1
    print("DJS QEMU smoke passed. SabreLite emulation does not test DJS hardware.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
