# `hello_probe.ko` — Stage 0 Stock `3.0.101` Vermagic & ABI Probe

> **Scope:** Stage 0 bring-up validation for [`loader/`](../README.md) (`coreDirs` production).
> **Governing Contracts:** [`LOADER-ABI-CONTRACT.md`](../../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`stock-kbuild/README.md`](../../stock-kbuild/README.md) · [`stock-kbuild/upstream-ref.lock.json`](../../stock-kbuild/upstream-ref.lock.json)

## Purpose

[`hello_probe.c`](hello_probe.c) builds a minimal, zero-I/O `GPL v2` Linux `3.0.101` out-of-tree kernel module (`hello_probe.ko`) using [`Makefile`](Makefile). Before attempting full `kexec_ram.ko` staging, Stage 0 confirms on hardware that:

1. The reconstructed `3.0.101` Kbuild headers and `Module.symvers` match the stock kernel `vermagic`:
   `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`
2. `CONFIG_MODVERSIONS=y` symbol CRCs (`__kcrctab`) and `struct module` layout are accepted by stock `insmod` without `CONFIG_MODULE_FORCE_LOAD`.
3. `VMSPLIT_2G` (`PAGE_OFFSET=0x80000000`) and SMP CPU mask helpers match the target kernel build.

The module touches zero peripherals, registers zero device nodes, and performs zero NAND, eMMC, SPI, I2C, GPIO, or watchdog operations.

---

## 1. Cross-Compilation

Build inside the pinned `armel` (`softfp`) environment defined in [`toolchain/stock-3.0.101/Dockerfile`](../../toolchain/stock-3.0.101/Dockerfile) against the prepared `work/linux-3.0.101` Kbuild tree:

```sh
cd projects/newkernel/loader/hello_probe
make
```

Override defaults when using a custom Kbuild staging path or toolchain prefix:

```sh
make KDIR=../../work/linux-3.0.101 ARCH=arm CROSS_COMPILE=arm-linux-gnueabi-
```

Clean build artifacts:

```sh
make clean
```

---

## 2. Host ABI & Vermagic Verification

Before copying `hello_probe.ko` to the target unit, verify ELF `modinfo` metadata and symbol CRC parity against the stock `Module.symvers` / `symvers-manifest.json` using `extract_symvers.py --check-abi`:

```sh
modinfo hello_probe.ko
python3 ../../stock-kbuild/extract_symvers.py --check-abi hello_probe.ko
```

Confirm that:
- `vermagic` equals `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7`.
- `license` equals `GPL v2`.
- `extract_symvers.py --check-abi` exits `0` with zero missing symbols and zero CRC mismatches.

---

## 3. Safe On-Device Load & Unload (`Zero-Flash`)

Stage `hello_probe.ko` strictly in volatile `tmpfs` (for example `/tmp/hello_probe.ko`) on the SP-16 shell (`${SP16_IP}`). Do not write to `/dev/mtd*`, `/dev/ubi*`, or `/dev/mmcblk0*`, and do not open `/dev/watchdog`.

```sh
insmod /tmp/hello_probe.ko
dmesg | tail -n 10
lsmod | grep hello_probe
rmmod hello_probe
dmesg | tail -n 10
```

---

## 4. Stage 0 Success Criteria

Stage 0 passes when all of the following hold:

1. `extract_symvers.py --check-abi hello_probe.ko` returns exit code `0`.
2. `insmod /tmp/hello_probe.ko` exits `0` with no `Invalid module format` or `disagrees about version of symbol` errors.
3. `dmesg | tail` logs:
   `sp16_hello_probe: loaded on 3.0.101 (online_cpus=4, PAGE_OFFSET=0x80000000)`
   (confirming `PAGE_OFFSET=0x80000000` for `VMSPLIT_2G` and active online CPU count).
4. `rmmod hello_probe` exits `0` and `dmesg | tail` logs:
   `sp16_hello_probe: unloaded cleanly`.
5. No kernel warnings, oopses, or storage state changes occur.
