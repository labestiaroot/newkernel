#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise pointer selection and delay callbacks in trusted Linux 6.12.120 sources.

Run python3 tests/soc-pointer.py PATH/TO/sound/soc/soc-pcm.c after patching.
Use --baseline for the original generic pointer. The DAI and component
helpers come from soc-dai.c and soc-component.c in the same directory.
"""
import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path


def definitions(path, names):
    # Extract whole function definitions unchanged, with source line numbers.
    source = path.read_text()
    for name in names:
        start = source.index(name)
        end = source.index("\n}", start) + 2
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "{path.name}"\n{source[start:end]}\n'


def header(pcm, baseline):
    yield from definitions(pcm.with_name("soc-dai.c"), ["void snd_soc_pcm_dai_delay("])
    yield from definitions(pcm.with_name("soc-component.c"), [
        "snd_pcm_uframes_t snd_soc_pcm_component_pointer(",
        "static bool snd_soc_component_is_codec_on_rtd(",
        "void snd_soc_pcm_component_delay(",
    ])
    yield from definitions(pcm, ["static snd_pcm_uframes_t soc_pcm_pointer("])
    if not baseline:
        yield from definitions(pcm, [
            "static snd_pcm_uframes_t soc_pcm_pointer_no_delay(",
            "static void soc_pcm_set_pointer(",
        ])


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pcm", type=Path)
    parser.add_argument("--baseline", action="store_true")
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    with tempfile.TemporaryDirectory(prefix="soc-pointer-") as scratch:
        root = Path(scratch)
        (root / "pointer-under-test.h").write_text("".join(header(args.pcm, args.baseline)))
        subprocess.run([*compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        f"-DBASELINE={int(args.baseline)}", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=5)
        if snapshot(root) != before:
            raise SystemExit("ASoC pointer test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
