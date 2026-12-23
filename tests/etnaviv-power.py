#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise etnaviv's power, clock and event handling in a trusted Linux 6.12.120 tree.

Run python3 tests/etnaviv-power.py [--case NAME] [--runs N] PATH/TO/linux-6.12.120.
The driver's functions run unchanged against a model of the GPU, the clocks,
runtime PM and the job scheduler. Every register access and lock is a point
where another thread of the model may go on. Nothing here says how the real
GPU answers, or how much power it takes. Start-up, hang recovery and system
suspend are not covered.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

GPU = "drivers/gpu/drm/etnaviv"
FUNCTIONS = (
    "static void etnaviv_gpu_load_clock(",
    "static void etnaviv_gpu_load_fscale(",
    "static void etnaviv_gpu_update_clock(",
    "void etnaviv_gpu_idle_clock(",
    "static void verify_dma(",
    "int etnaviv_gpu_debugfs(",
    "static int event_alloc(",
    "static void event_free(",
    "struct dma_fence *etnaviv_gpu_submit(",
    "void etnaviv_gpu_start_fe(",
    "static void sync_point_worker(",
    "static irqreturn_t irq_handler(",
    "static int etnaviv_gpu_clk_enable(",
    "static int etnaviv_gpu_clk_disable(",
    "int etnaviv_gpu_wait_idle(",
    "static void etnaviv_gpu_hw_suspend(",
    "static int etnaviv_gpu_hw_resume(",
    "etnaviv_gpu_cooling_set_cur_state(",
    "static int etnaviv_gpu_rpm_suspend(",
    "static int etnaviv_gpu_rpm_resume(",
)
# Not in a tree without patches 0122 and 0124.
OPTIONAL = {"static void etnaviv_gpu_load_fscale(", "void etnaviv_gpu_idle_clock("}
CASES = ("events", "awake", "gating", "wait", "idle", "idle-off", "stuck", "threads", "threads-off")


def piece(path, first, last="\n}"):
    source = path.read_text()
    start = source.index(first)
    if first.startswith("etnaviv_"):
        start = source.rindex("\n", 0, start - 1) + 1  # the type has its own line
    end = source.index(last, start) + len(last)
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "{path.name}"\n{source[start:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--case", action="append", choices=CASES)
    parser.add_argument("--runs", type=int, default=400, help="random schedules for each threads case")
    args = parser.parse_args()
    driver = args.linux.resolve() / GPU
    gpu = driver / "etnaviv_gpu.c"
    source = gpu.read_text()
    idle_clock = "etnaviv_gpu_idle_clock(" in source
    failed = []
    with tempfile.TemporaryDirectory(prefix="etnaviv-power-") as scratch:
        root = Path(scratch)
        (root / "types.h").write_text(
            piece(driver / "etnaviv_gpu.h", "enum etnaviv_sec_mode {", "\n};") +
            piece(driver / "etnaviv_gpu.h", "struct etnaviv_chip_identity {", "\n};") +
            piece(driver / "etnaviv_gpu.h", "struct etnaviv_event {", "\nint etnaviv_gpu_get_param").replace(
                "\nint etnaviv_gpu_get_param", "\n"))
        (root / "driver.h").write_text(
            piece(gpu, "struct dma_debug {", "\n};") +
            "".join(line + "\n" for line in source.splitlines() if line.startswith("#define ETNAVIV_FSCALE")) +
            "".join(piece(gpu, name) for name in FUNCTIONS if name in source or name not in OPTIONAL) +
            piece(driver / "etnaviv_sched.c", "static void etnaviv_sched_free_job("))
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-Wno-missing-field-initializers",
                        "-Wno-deprecated-declarations", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        f"-DIDLE_CLOCK={int(idle_clock)}",
                        "-I", root, "-I", driver, Path(__file__).resolve().with_suffix(".c"), "-o", "check"],
                       cwd=root, check=True)
        for case in args.case or CASES:
            if case == "idle" and not idle_clock:
                print("idle: skipped, this tree has no idle clock")
                continue
            if subprocess.run(["./check", case, str(args.runs)], cwd=root, timeout=120).returncode:
                failed.append(case)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
