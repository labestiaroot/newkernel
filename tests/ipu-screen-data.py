#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the display FIFO's split and the slow-memory report in a trusted Linux 6.12.120 tree.

Run python3 tests/ipu-screen-data.py [--case NAME] [--runs N] PATH/TO/linux-6.12.120.
The driver's own functions run against a model of the FIFO's registers and of
two error interrupts. In the report's case the interrupt, the worker and the
program that switches the screen are three threads, and which one goes on is
drawn by lot at every call into the kernel. Nothing here says how the real
controller answers, whether a split of the FIFO works on the panel, or when the
two errors come.
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

IPU, CRTC = "drivers/gpu/ipu-v3", "drivers/gpu/drm/imx/ipuv3/ipuv3-crtc.c"
CASES = ("split", "numbers", "report")


def piece(path, first, last="\n}"):
    source = path.read_text()
    start = source.index(first)
    end = source.index(last, start) + len(last)
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "{path.name}"\n{source[start:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--case", action="append", choices=CASES)
    parser.add_argument("--runs", type=int, default=2000, help="random sequences")
    args = parser.parse_args()
    linux = args.linux.resolve()
    crtc, header = linux / CRTC, linux / "include/video/imx-ipu-v3.h"
    common = (linux / IPU / "ipu-common.c").read_text()
    failed = []
    with tempfile.TemporaryDirectory(prefix="ipu-screen-data-") as scratch:
        root = Path(scratch)
        fifo = re.sub(r"^#include .*$", "", (linux / IPU / "ipu-dmfc.c").read_text(), flags=re.M)
        (root / "fifo.h").write_text('#line 1 "ipu-dmfc.c"\n' + fifo)
        (root / "numbers.h").write_text(
            piece(header, "enum ipu_channel_irq {", "};") +
            "".join(line + "\n" for line in header.read_text().splitlines()
                    if re.match(r"#define (IPUV3_CHANNEL_MEM_(BG|FG|DC)_SYNC|IPU_IRQ_DI[01]_SYNC_DISP_ERR)\s", line)) +
            "static " + re.search(r"unsigned long unused\[[^}]*\};", common)[0] + "\n" +
            "static " + re.search(r"const int int_reg\[\] = \{[^}]*\};", common[common.index("ipu_err_irq_handler("):])[0])
        (root / "report.h").write_text(
            piece(crtc, "struct ipu_crtc {", "\n};") +
            "".join(piece(crtc, name) for name in (
                "static irqreturn_t ipu_late_irq_handler(", "static void ipu_late_work(",
                "static void ipu_late_start(", "static void ipu_late_stop(")))
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-Wno-unused-variable", "-pthread",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        for case in args.case or CASES:
            if subprocess.run(["./check", case, str(args.runs)], cwd=root, timeout=300).returncode:
                failed.append(case)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
