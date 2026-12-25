#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run userspace/blit2d against a model of the 2D core.

Run python3 tests/blit2d.py [--library PATH/TO/blit2d.c] PATH/TO/linux-6.12.120.
Each job first goes through the command check of that tree's etnaviv driver, then the
model carries its commands out and userspace/blit2d/blit-check compares every pixel.
Whatever the public register list does not allow fails: unknown registers, pixels
outside a picture, or a state that an earlier job left behind. Nothing here says
how the real GC320 rounds, filters or how fast it is.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve()
USER = HERE.parents[1] / "userspace/blit2d"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("linux", type=Path, help="the kernel tree")
    parser.add_argument("--library", type=Path, default=USER / "blit2d.c", help="another version of the library")
    args = parser.parse_args()
    linux = args.linux.resolve()
    driver = linux / "drivers/gpu/drm/etnaviv"
    with tempfile.TemporaryDirectory(prefix="blit2d-") as scratch:
        root = Path(scratch)
        (root / "drm").symlink_to(linux / "include/uapi/drm")
        lines = "".join((driver / name).read_text() for name in ("cmdstream.xml.h", "etnaviv_cmd_parser.c")).splitlines()
        (root / "parser.h").write_text("\n".join(line for line in lines if not line.startswith("#include")) + "\n")
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-parentheses", "-Wno-sign-compare",
                        "-fsanitize=undefined", "-fno-sanitize-recover=all", "-D__user=", '-DBLIT_MODEL="blit2d-model.h"',
                        "-I", root, "-I", USER, "-iquote", HERE.parent, args.library.resolve(), USER / "blit-check.c",
                        HERE.with_suffix(".c"), "-o", root / "check", "-lm"], check=True)
        def run(what, **core):
            ran = subprocess.run([root / "check", what], env=core, stdout=subprocess.PIPE, text=True, timeout=300)
            print(ran.stdout, end="")
            return ran

        # The register list leaves open how a mask gets its colour: three kinds of core
        for kind in "012":
            ran = run("check", BLIT_CORE=kind)
            if "FAIL" in ran.stdout or ran.returncode != (0 if kind == "0" else 3):	# 3: it names the change
                raise SystemExit(f"FAILED on core {kind}")
        if run("scale").returncode:
            raise SystemExit("FAILED: scale")
        if run("check", BLIT_LAZY="1").returncode:
            raise SystemExit("FAILED: the last pixel of a job counts")
        # The driver throws a job away that hung, and still calls it done
        lost = run("check", BLIT_HANG="9")
        if lost.returncode != 1 or "Input/output error" not in lost.stdout:
            raise SystemExit("FAILED: a lost job was not noticed")
        print("OK: three kinds of core, scaling, a core that keeps the last pixel, and a lost job that was noticed")


if __name__ == "__main__":
    main()
