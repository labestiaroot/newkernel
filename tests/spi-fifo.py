#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check PIO transfers of a trusted Linux 6.12.120 drivers/spi/spi-imx.c.

Usage: python3 tests/spi-fifo.py [--arm] PATH/TO/spi-imx.c
Compiles the driver's own transfer and interrupt functions against a model of
the i.MX6 controller, in which each word needs its time on the wire. It checks
the data, the FIFOs, and that a transfer which fits the FIFO needs one interrupt.
"""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile


def definitions(source, entries):
    # Compile the original definitions without altering their bodies.
    for entry in entries:
        start = source.index(entry)
        end = source.index("\n", source.index("\n}", start) + 2)
        line = source.count("\n", 0, start) + 1
        yield f'#line {line} "spi-imx.c"\n{source[start:end]}\n'


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("--arm", action="store_true", help="use arm-linux-gnueabihf-gcc and qemu-arm")
    args = parser.parse_args()
    compiler = ["arm-linux-gnueabihf-gcc", "-static"] if args.arm else ["cc"]
    runner = ["qemu-arm"] if args.arm else []
    source = args.driver.read_text()
    buffers = source[source.index("#define MXC_SPI_BUF_RX(type)"):source.index("MXC_SPI_BUF_TX(u32)\n") + 20]
    registers = "".join(re.findall(r"^#define (?:MX51_ECSPI_|MXC_INT_|MXC_CSPI[RT]XDATA).*\n", source, re.M))
    hardirq = "static irqreturn_t spi_imx_hardirq(" in source
    with tempfile.TemporaryDirectory(prefix="spi-fifo-") as scratch:
        root = Path(scratch)
        (root / "spi-types.h").write_text(registers + "".join(definitions(source, ("struct spi_imx_data {",))))
        (root / "spi-under-test.h").write_text("".join((
            f"#define HARDIRQ {int(hardirq)}\n",
            *definitions(source, ("static int spi_imx_bytes_per_word(",)), buffers,
            *definitions(source, (
                "static void spi_imx_buf_rx_swap_u32(", "static void spi_imx_buf_rx_swap(",
                "static void spi_imx_buf_tx_swap_u32(", "static void spi_imx_buf_tx_swap(",
                "static void mx51_ecspi_intctrl(", "static void mx51_ecspi_trigger(",
                "static int mx51_ecspi_rx_available(", "static void mx51_ecspi_reset(",
                "static void spi_imx_set_burst_len(", "static void spi_imx_push(",
                *(("static irqreturn_t spi_imx_hardirq(",) if hardirq else ()),
                "static irqreturn_t spi_imx_isr(", "static int spi_imx_calculate_timeout(",
                "static int spi_imx_setupxfer(",
                *(("static void spi_imx_read_whole(",) if hardirq else ()),
                "static int spi_imx_pio_transfer(")))))
        subprocess.run([*compiler, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-I", root,
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check"], cwd=root, check=True)
        before = snapshot(root)
        result = subprocess.run([*runner, "./check"], cwd=root, timeout=60)
        if snapshot(root) != before:
            raise SystemExit("SPI test modified the sandbox")
        raise SystemExit(result.returncode)


if __name__ == "__main__":
    main()
