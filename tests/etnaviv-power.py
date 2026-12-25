#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise etnaviv's power, clock and event handling in a trusted Linux 6.12.120 tree.

Run python3 tests/etnaviv-power.py [--case NAME] [--runs N] PATH/TO/linux-6.12.120.
The driver's functions run unchanged against a model of the GPU, the clocks,
runtime PM and the job scheduler. Every register access and lock is a point
where another thread of the model may go on. A register access without clocks,
which can hang the real machine, fails the test. Nothing here says how the real
GPU answers, or how much power it takes. The model takes for granted that the
registers keep their values while the clocks are off, and repeats a suspend
that was asked for while another one was failing, which Linux does not do. Of
start-up only the last step runs, and the reset after a hang itself does not.
System suspend is not covered.
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

GPU = "drivers/gpu/drm/etnaviv"
FUNCTIONS = (
    "static void etnaviv_gpu_load_clock(",
    "static void etnaviv_gpu_load_fscale(",
    "static void etnaviv_gpu_update_clock(",
    "static int etnaviv_gpu_clk_enable(",
    "static int etnaviv_gpu_clk_disable(",
    "int etnaviv_gpu_wait_idle(",
    "static int etnaviv_gpu_ungate(",
    "static void etnaviv_gpu_gate(",
    "static void etnaviv_gpu_inner_clocks(",
    "static void etnaviv_gpu_irq_off(",
    "static void etnaviv_gpu_irq_on(",
    "void etnaviv_gpu_rest(",
    "static void etnaviv_gpu_end_rest(",
    "static int etnaviv_gpu_wake(",
    "bool etnaviv_gpu_hold(",
    "void etnaviv_gpu_release(",
    "static void verify_dma(",
    "int etnaviv_gpu_debugfs(",
    "static int event_alloc(",
    "static void event_free(",
    "void etnaviv_gpu_start_fe(",
    "static u16 etnaviv_gpu_init_idleloop(",
    "static void etnaviv_gpu_start_fe_idleloop(",
    "struct dma_fence *etnaviv_gpu_submit(",
    "static void sync_point_worker(",
    "static irqreturn_t irq_handler(",
    "static void etnaviv_gpu_hw_suspend(",
    "static int etnaviv_gpu_hw_resume(",
    "etnaviv_gpu_cooling_set_cur_state(",
    "static int etnaviv_gpu_rpm_suspend(",
    "static int etnaviv_gpu_rpm_resume(",
)
# Not in a tree without patches 0122 and 0124.
OPTIONAL = {"static void etnaviv_gpu_load_fscale(", "void etnaviv_gpu_rest(", "static void etnaviv_gpu_end_rest(",
            "static int etnaviv_gpu_wake(", "bool etnaviv_gpu_hold(", "void etnaviv_gpu_release(",
            "static int etnaviv_gpu_ungate(", "static void etnaviv_gpu_gate(", "static void etnaviv_gpu_inner_clocks(",
            "static void etnaviv_gpu_irq_off(", "static void etnaviv_gpu_irq_on(",
            "static u16 etnaviv_gpu_init_idleloop(", "static void etnaviv_gpu_start_fe_idleloop("}
CASES = ("start", "events", "awake", "gating", "wait", "rest", "rest-off", "restless", "pick-up", "stuck", "timeout",
         "hang", "sync", "threads", "threads-alone", "threads-off")


def piece(path, first, last="\n}"):
    source = path.read_text()
    start = source.index(first)
    while first.endswith("(") and 0 <= source.find(";", start) < source.find("{", start):  # only declared here
        start = source.index(first, start + 1)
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
    rest = "etnaviv_gpu_rest(" in source
    if rest and not re.search(r"gpu->irq_off = true;\s*err = devm_request_irq\([^;]*\bIRQF_NO_AUTOEN\b", source):
        raise SystemExit("the interrupt is not off from the start")
    failed = []
    with tempfile.TemporaryDirectory(prefix="etnaviv-power-") as scratch:
        root = Path(scratch)
        (root / "types.h").write_text(
            piece(driver / "etnaviv_gpu.h", "enum etnaviv_sec_mode {", "\n};") +
            piece(driver / "etnaviv_gpu.h", "struct etnaviv_chip_identity {", "\n};") +
            piece(driver / "etnaviv_gpu.h", "struct etnaviv_event {", "\nint etnaviv_gpu_get_param").replace(
                "\nint etnaviv_gpu_get_param", "\n"))
        (root / "driver.h").write_text(
            piece(args.linux.resolve() / "include/linux/iopoll.h", "#define read_poll_timeout_atomic(", "\n})") +
            piece(gpu, "struct dma_debug {", "\n};") +
            "".join(line + "\n" for line in source.splitlines() if line.startswith("#define ETNAVIV_")
                    or line.startswith("\t\t\t\t VIVS_HI_CLOCK_CONTROL_CLK2D_DIS)")) +
            "".join(piece(gpu, name) for name in FUNCTIONS if name in source or name not in OPTIONAL) +
            "static void etnaviv_gpu_init_end(struct etnaviv_gpu *gpu)\n{\n" +
            piece(gpu, "\t/* Now program the hardware */\n", "\n\tmutex_unlock(&gpu->lock);\n") + "}\n" +
            piece(driver / "etnaviv_sched.c", "static enum drm_gpu_sched_stat etnaviv_sched_timedout_job(") +
            piece(driver / "etnaviv_sched.c", "static void etnaviv_sched_free_job("))
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-Wno-missing-field-initializers",
                        "-Wno-deprecated-declarations", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        f"-DREST={int(rest)}",
                        "-I", root, "-I", driver, Path(__file__).resolve().with_suffix(".c"), "-o", "check"],
                       cwd=root, check=True)
        for case in args.case or CASES:
            if case in ("rest", "restless", "pick-up", "sync") and not rest:
                print(f"{case}: skipped, this tree does not stop an idle GPU")
                continue
            if subprocess.run(["./check", case, str(args.runs)], cwd=root, timeout=600).returncode:
                failed.append(case)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
