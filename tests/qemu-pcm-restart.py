#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Opt-in SP-16 ALSA restart regression. No storage or networking in the guest.

Run with Python 3, qemu-system-arm, arm-linux-gnueabihf-gcc, cpio and dtc tools:
  python3 tests/qemu-pcm-restart.py out/zImage-sp16-dtb out/imx6q-toraiz-sp16.dtb
  Add --check-workqueue and optionally --ring-cache on a supporting kernel.
  Add --capture-gap to follow a grouped run with SSI3 return capture alone.
  Compare immediate PREPARE, a 2.1 ms sleep after DROP and sleep alone with
  all streams prepared. Timer counts refer to the whole control CPU.
  Add --twd-100mhz for a QEMU SabreLite-only timer control. The disposable
  guest DTB uses a 100 MHz private timer clock (requires dtc and fdtoverlay).
  Use --icount-5 for a serialized four-CPU TCG boot, PCM and shutdown smoke
  test. Its instruction-counted time is unsuitable for performance comparisons.
  With --periods 4 the driver should still schedule termination work.
  Use --reopen for three stages (2, 4, 2 periods), closing all five PCMs
  between stages. Each stage runs --restarts hot cycles in its own trace window.

The volatile I2C responders acknowledge transactions without modeling codecs.
Guest timings measure kernel control paths. Real audio latency, DMA progress
and dropouts need separate hardware tests.
"""
import argparse
import re
import secrets
import statistics
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def sabrelite_timer(dtb):
    timer = "/soc/timer@a00600"
    clock = "/clock-twd-qemu"

    def get(*args):
        return subprocess.check_output(["fdtget", *args], text=True).strip()

    if ("pioneer,toraiz-sp16" not in get(dtb, "/", "compatible").split()
            or get(dtb, timer, "compatible") != "arm,cortex-a9-twd-timer"
            or get("-t", "x", dtb, timer, "reg") != "a00600 20"
            or get("-d", "okay", dtb, timer, "status") not in ("ok", "okay")):
        raise ValueError("unsupported board or private timer for SabreLite control")
    if any("/" + node.split("@")[0] == clock for node in get("-l", dtb, "/").splitlines()):
        raise ValueError(f"clock node already exists: {clock}")

    # Let libfdt relocate the local phandle above all existing handles.
    overlay = dtb.with_suffix(".dtbo")
    guest = dtb.with_name("sabrelite.dtb")
    subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-o", overlay, "-"], check=True, input=b"""
/dts-v1/;
/plugin/;
&{/} {
    control: clock-twd-qemu {
        compatible = "fixed-clock";
        #clock-cells = <0>;
        clock-frequency = <100000000>;
    };
};
&{/soc/timer@a00600} { clocks = <&control>; };
""")
    subprocess.run(["fdtoverlay", "-i", dtb, "-o", guest, overlay], check=True)
    handle = int(get("-t", "u", guest, clock, "phandle"))
    if (not 0 < handle < 0xffffffff or get("-t", "u", guest, timer, "clocks") != str(handle)
            or get("-t", "u", guest, clock, "clock-frequency", clock, "#clock-cells").split() != ["100000000", "0"]):
        raise ValueError("invalid SabreLite private timer clock")
    return guest


def run_guest(args, tmp):
    image = args.kernel.read_bytes()
    tree = args.dtb.read_bytes()
    magic, begin, end = struct.unpack_from("<III", image, 0x24)
    size = end - begin
    if magic != 0x016F2818 or size < 64 or size > len(image) or image[size:] not in (b"", tree):
        raise ValueError("expected an ARM zImage, optionally followed by the supplied DTB")
    kernel, dtb = tmp / "zImage", tmp / "guest.dtb"
    kernel.write_bytes(image[:size])
    dtb.write_bytes(tree)
    board = subprocess.check_output(["fdtget", dtb, "/chosen", "bootargs"], text=True).strip()
    # Bind the guest-only init to this disposable copy of the board DTB.
    tag = secrets.token_hex(16)
    subprocess.run(["fdtput", "-t", "s", dtb, "/chosen", "pcm-restart-tag", tag], check=True)
    if args.twd_100mhz:
        dtb = sabrelite_timer(dtb)
    subprocess.run([
        "arm-linux-gnueabihf-gcc", "-std=c11", "-static", "-O2", "-Wall", "-Wextra", "-Werror",
        f'-DGUEST_TAG="{tag}"', f"-DRESTARTS={args.restarts}",
        f"-DCONTROL_CPU={args.cpu}", f"-DPERIODS={args.periods}", f"-DREOPEN={int(args.reopen)}",
        f"-DICOUNT_SMOKE={int(args.icount_5)}", f"-DCAPTURE_GAP={int(args.capture_gap)}",
        f"-DRING_CACHE={int(args.ring_cache)}", f"-DCHECK_WORK={int(args.check_workqueue)}",
        Path(__file__).with_suffix(".c"), "-o", tmp / "pcm-restart",
    ], check=True)
    initrd = tmp / "initrd"
    with initrd.open("wb") as out:
        subprocess.run(["cpio", "--quiet", "-o", "-H", "newc"], input=b"pcm-restart\n",
                       cwd=tmp, stdout=out, check=True)
    # Keep boot diagnostics and secondary-CPU shutdown warnings for the smoke test.
    boot = (f"{board} console=ttymxc0,115200 panic=-1 loglevel={7 if args.icount_5 else 4} "
            "drm_kms_helper.fbdev_emulation=0 rdinit=/pcm-restart")
    if args.ring_cache:
        boot += " imx_sdma.ssi_ring_cache=1"
    qemu = [
        "qemu-system-arm", "-no-user-config", "-nodefaults", "-accel", "tcg,thread=single" if args.icount_5 else "tcg",
        "-M", "sabrelite", "-m", "1024", "-smp", "4", "-nic", "none",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-no-reboot",
        "-kernel", kernel, "-dtb", dtb, "-initrd", initrd, "-append", boot,
    ]
    if args.icount_5:
        qemu.extend(["-icount", "shift=5,align=off,sleep=off"])
    for address in (0x10, 0x12, 0x13):
        qemu.extend(["-device", f"at24c-eeprom,bus=i2c-bus.0,address={address},rom-size=256"])
    timeout = 240
    with (tmp / "console").open("w+b") as log:
        try:
            result = subprocess.run(qemu, stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            log.seek(0)
            raise ValueError(f"guest timed out after {timeout}s\n" + log.read().decode(errors="replace")) from exc
        log.seek(0)
        console = log.read().decode(errors="replace").splitlines()
    check_console(args, console, result.returncode)
    return console


def check_console(args, console, returncode):
    fault = re.compile(
        r"PCM_FAIL|Kernel panic|rcu_(?:preempt|sched) (?:"
        r"(?:self-)?detected (?:expedited )?stalls?|kthread (?:starved|timer wakeup didn't happen))"
    )
    if args.icount_5:
        if (console.count("PCM_CPUS 4") != 1
                or not any("reboot: Restarting system" in line for line in console)
                or any("failed to stop secondary CPUs" in line for line in console)):
            raise ValueError("incomplete SMP boot or shutdown\n" + "\n".join(console))
    if returncode or any(fault.search(line) for line in console):
        raise ValueError("\n".join(console))


def distribution(values):
    p99 = sorted(values)[(99 * len(values) - 1) // 100]  # nearest rank
    return f"{statistics.median(values) / 1000:10.2f} {p99 / 1000:9.2f} {max(values) / 1000:9.2f}"


def report_stage(args, lines, periods, output):
    success = (f"PCM_PASS streams=5 restarts={args.restarts} cache={int(args.ring_cache)} "
               f"cpu={args.cpu} periods={periods}")
    rows = [line.split()[1:] for line in lines if line.startswith("PCM_NS ")]
    if lines.count(success) != 1 or len(rows) != args.restarts:
        raise ValueError("incomplete guest run\n" + "\n".join(lines))
    timings = []
    for n, row in enumerate(rows, 1):
        if len(row) != 6 or row[0] != str(n) or not all(v.isdecimal() for v in row):
            raise ValueError(f"invalid sample {row}")
        timings.append(list(map(int, row[1:])))
    if args.check_workqueue:
        work = [line.split()[1:] for line in lines if line.startswith("PCM_WORK ")]
        if len(work) != 1 or len(work[0]) != 5 or not all(v.isdecimal() for v in work[0]):
            raise ValueError("missing or incomplete workqueue counters")
        total, *starts = map(int, work[0])
        output.append(f"Work starts {total}, SDMA termination starts per CPU {starts}")
        eligible = args.ring_cache and periods == 2
        if starts[3] or sum(starts) > total or (not eligible and not sum(starts)):
            raise ValueError("unexpected SDMA termination counts")
    output.append(success)
    output.append("QEMU guest time across five PCMs (us), control path only")
    output.append("Phase              Median       P99       Max")
    phases = dict(zip(("DROP", "PREPARE", "PRIME", "START", "STATUS"), zip(*timings)))
    # Sum individual rounds before computing quantiles. Exclude state checks.
    phases["DROP to START"] = [sum(row[:4]) for row in timings]
    for phase, values in phases.items():
        output.append(f"{phase:14} {distribution(values)}")


def report_gaps(args, lines, output):
    records = []
    for line in lines:
        if line.startswith(("PCM_GAP ", "PCM_TIMERS ")):
            # printk can arrive before the newline. Only accept a complete
            # record. check_console already scanned the unmodified console.
            record, end, suffix = line.partition(" END")
            if not end or (suffix and not re.match(r"\[ *[0-9]+\.[0-9]+\] ", suffix)):
                raise ValueError(f"invalid capture record {line}")
            records.append(record.split())
    width = args.restarts + 1
    if len(records) != 3 * width:
        raise ValueError("incomplete capture gap run")
    phases = ("START", "DROP", "SLEEP", "PREPARE")
    trials = (("Immediate", (0, 1, 3)), ("Delayed", (0, 1, 2, 3)), ("Sleep only", (2,)))
    output.append("SSI3 D1c, requested sleep 2100 us. Timer deltas on control CPU (all tasks)")
    for trial, (label, active) in enumerate(trials):
        header, *rows = records[trial * width:(trial + 1) * width]
        if (header[:2] != ["PCM_TIMERS", str(trial)] or len(header) != 5
                or not all(v.isdecimal() for v in header[2:])):
            raise ValueError(f"invalid timer counters {header}")
        events, retries, hangs = map(int, header[2:])
        if hangs > events or not 3 * hangs <= retries <= 2 * events + hangs:
            raise ValueError(f"inconsistent timer deltas for {label}, repeat capture")
        samples = []
        for n, row in enumerate(rows, 1):
            if (row[:3] != ["PCM_GAP", str(trial), str(n)] or len(row) != 11
                    or not all(v.isdecimal() for v in row[3:])):
                raise ValueError(f"invalid capture sample {row}")
            values = list(map(int, row[3:]))
            for i, phase in enumerate(phases):
                wall, thread = values[i * 2:i * 2 + 2]
                if (i in active and not wall) or (i not in active and (wall or thread)):
                    raise ValueError(f"unexpected {label} {phase} sample {n}")
            samples.append(values)
        output.append(f"{label}: events {header[2]}, retries {header[3]}, hangs {header[4]}")
        output.append("Phase (us)     Wall median       P99       Max   CPU median       P99       Max   CPU at wall max")
        for i in active:
            wall = [sample[2 * i] for sample in samples]
            thread = [sample[2 * i + 1] for sample in samples]
            at_max = thread[wall.index(max(wall))]
            output.append(f"{phases[i]:14} {distribution(wall)}   {distribution(thread)}   {at_max / 1000:15.2f}")


def report(args, lines):
    cache = [line.split()[-1] for line in lines if line.startswith("PCM_CACHE ")]
    if len(cache) != 1 or cache[0] not in (("Y",) if args.ring_cache else ("N", "absent")):
        raise ValueError(f"unexpected imx_sdma.ssi_ring_cache state {cache}")
    output = [f"imx_sdma.ssi_ring_cache (sysfs) {cache[0]}"]
    if args.twd_100mhz:
        output.append("QEMU SabreLite emulator only, 100 MHz private timer (TWD) control")
    if args.icount_5:
        output.append("Serialized four-CPU TCG smoke (shift 5), virtual time only")
    if args.reopen:
        records = [line for line in lines if line.startswith("PCM_")
                   and not line.startswith(("PCM_CACHE ", "PCM_CPUS "))]
        # Each stage has a numbered header, optional work counters, samples and a pass.
        width = 2 + int(args.check_workqueue) + args.restarts
        if len(records) != 3 * width + 1 or records[-1] != "PCM_REOPEN_PASS":
            raise ValueError("incomplete reopen sequence\n" + "\n".join(lines))
        for i, periods in enumerate((2, 4, 2)):
            block = records[i * width:(i + 1) * width]
            header = f"PCM_STAGE {i + 1} periods={periods}"
            if block[0] != header or not block[-1].startswith("PCM_PASS "):
                raise ValueError(f"expected completed {header}")
            output.append(header)
            report_stage(args, block[1:], periods, output)
        output.append("PCM_REOPEN_PASS")
    else:
        report_stage(args, lines, args.periods, output)
        if args.capture_gap:
            report_gaps(args, lines, output)
    print("\n".join(output))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("dtb", type=Path)
    parser.add_argument("--restarts", type=int, default=16,
                        help="2..128 per trial (up to 180 with --capture-gap or --icount-5)")
    parser.add_argument("--cpu", type=int, choices=range(4), default=3, help="guest control CPU (default 3)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--periods", type=int, choices=(2, 4), default=2, help="64-frame periods per ring")
    mode.add_argument("--reopen", action="store_true", help="close and reopen with 2, 4, then 2 periods")
    parser.add_argument("--capture-gap", action="store_true", help="compare SSI3 restarts and sleep alone")
    parser.add_argument("--twd-100mhz", action="store_true", help="QEMU SabreLite-only 100 MHz timer control")
    parser.add_argument("--icount-5", action="store_true", help="serialize the four virtual CPUs under TCG")
    parser.add_argument("--ring-cache", action="store_true", help="enable and verify imx_sdma.ssi_ring_cache")
    parser.add_argument("--check-workqueue", action="store_true", help="reject SDMA termination work on CPU 3")
    args = parser.parse_args()
    if args.capture_gap and args.reopen:
        parser.error("--capture-gap requires a single grouped stage")
    maximum = 180 if args.icount_5 or args.capture_gap else 128
    if not 2 <= args.restarts <= maximum:
        parser.error(f"--restarts must be between 2 and {maximum}")
    try:
        with tempfile.TemporaryDirectory(prefix="pcm-restart-") as scratch:
            report(args, run_guest(args, Path(scratch)))
    except (OSError, struct.error, ValueError, subprocess.SubprocessError) as exc:
        print(f"QEMU restart check failed: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
