---
title: "Wave 1 — Stock uImage & 15 .ko Module ABI Forensic Dossier"
type: forensic-dossier
date: 2026-12-05
status: active
tags:
  - newkernel
  - forensics
  - uimage
  - modversions
  - kexec-ram
  - abi
  - inv-fw-03
aliases:
  - "W1 Stock uImage & .ko ABI Dossier"
  - "w1-stock-uimage-and-ko-abi-dossier"
---

# Wave 1 — Stock `uImage` & 15 `.ko` Module ABI Forensic Dossier

> **Status:** `Verified (Wave 1 — Read-Only Binary Forensic Audit)`  
> **Target Kernel:** `3.0.101-2790-gc248ed7` (`SMP preempt mod_unload modversions ARMv7 `)  
> **Governing Contracts:** [`LOADER-ABI-CONTRACT.md`](../../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`ADR-001`](../../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-003`](../../docs/00-inception/ADR-003-monorepo-pinned-refs-and-sod-boundaries.md) · [`Vault Index`](../_index.md)  
> **Compliance:** `INV-FW-03` Clean-Room & Secret Hygiene (`0` host paths, `0` RFC1918 IPs, `0` MACs, `0` OCOTP serials, `0` `dm-crypt` material)

This dossier records the deterministic, read-only ELF, U-Boot `mkimage`, `zImage`, and `MODVERSIONS` ABI audit of the Pioneer DJ TORAIZ SP-16 stock kernel (`uImage`) and all **15** shipped kernel modules (`.ko`), establishing the ground-truth ABI constraints for `stock-kbuild/` and `loader/kexec_ram.ko`.

---

## 1. Stock `uImage`, ARM `zImage` Wrapper & Decompressed `vmlinux` (`Image`)

### 1.1 Artifacts Audited (Workspace-Relative Paths)
- **Stock U-Boot image:** `${WORKSPACE_ROOT}/dist/extracted-firmware/iso-root/images/uImage`
- **Live kernel symbol table:** `${WORKSPACE_ROOT}/dist/live-atlas-audit/live-20261126-full/live-20261126-full/d1/kallsyms.txt`
- **Stock module tree:** `${WORKSPACE_ROOT}/dist/extracted-firmware/unpacked/rootfs1/lib/modules/3.0.101-2790-gc248ed7/kernel/` (`15` `.ko` files)

### 1.2 U-Boot `mkimage` 64-Byte Legacy Header & Payload Integrity
| Field / Metric | Observed Value | Verification |
| :--- | :--- | :--- |
| **File Size (`uImage`)** | `4,732,596` bytes (`0x004836b4`) | `64 B` header + `4,732,532 B` payload |
| **SHA-256 (`uImage`)** | `267b074ee1c762b57455d48c0e1b812c6e1379b47978ab3ccf85382b448b99cb` | Deterministic full-file digest |
| **`ih_magic`** | `0x27051956` | Big-endian U-Boot legacy magic |
| **`ih_hcrc`** | `0x394d21fb` | Valid CRC32 (`ih_hcrc` field zeroed) |
| **`ih_time`** | `1569374885` (`2019-09-25T01:28:05+00:00`) | Matches embedded banner `#4 SMP PREEMPT Wed Sep 25 10:28:00 JST 2019` |
| **`ih_size`** | `4,732,532` bytes (`0x00483674`) | Matches `zImage` `end` field |
| **`ih_load` / `ih_ep`** | `0x10008000` / `0x10008000` | DDR3 physical load & entry address |
| **`ih_dcrc`** | `0x574f6316` | Valid CRC32 over `4,732,532`-byte payload |
| **`ih_os` / `ih_arch` / `ih_type` / `ih_comp`** | `5` (`Linux`) / `2` (`ARM`) / `2` (`Kernel`) / `0` (`None`) | Uncompressed wrapper (`zImage` self-decompresses) |
| **`ih_name`** | `Linux-3.0.101-2790-gc248ed7` | NUL-padded to `32` bytes |

### 1.3 ARM `zImage` Wrapper & Embedded `gzip` Stream (`vmlinux` `Image`)
| Property | Observed Value | Notes |
| :--- | :--- | :--- |
| **`zImage` Magic (`payload + 0x24` / `uImage + 0x64`)** | `0x016f2818` | Standard ARM `zImage` signature |
| **`zImage` `start` (`+0x28`) / `end` (`+0x2c`)** | `0x00000000` / `0x00483674` | `4,732,532` bytes (`ih_size`) |
| **`gzip` Stream Offset (`zImage` payload)** | `0x00004834` (`18,484` B) | Single `1f 8b 08` stream inside `zImage` |
| **`gzip` Stream Offset (`uImage` file)** | `0x00004874` (`18,548` B) | `0x40` (`mkimage`) + `0x4834` |
| **`gzip` Stream End (`zImage` payload)** | `0x0048363e` (`4,732,478` B) | Followed by `54` bytes of `zImage` GOT/piggy tail to `0x00483674` |
| **Decompressed `vmlinux` (`Image`) Size** | `11,827,588` bytes (`0x00b47984`) | `0` decompression errors |
| **SHA-256 (Decompressed `vmlinux` `Image`)** | `fe70e494d9bc999bffcc692fed9cf63acac1fba817c2eff5578b07b6ffed250f` | Canonical raw ARM kernel `Image` |
| **Virtual Base Address (`PAGE_OFFSET + 0x8000`)** | `0x80008000` | Maps `vmlinux` file offset `0x00000000` (`_stext`, `_sinittext`, `__init_begin`) |
| **Decompressed Image End VA** | `0x80b4f984` | `0x80008000 + 0x00b47984` |
| **Toolchain Banner (Embedded in `vmlinux`)** | `gcc version 4.6.2 20110630 (prerelease) (Freescale MAD -- Linaro 2011.07 -- Built at 2011/08/10 09:20)` | `#4 SMP PREEMPT Wed Sep 25 10:28:00 JST 2019` |
| **Embedded `vermagic` in `vmlinux`** | `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 "` | Terminated by trailing space `0x20` (`63` bytes before NUL) |

### 1.4 Kernel Section Boundaries & Exported Symbol Tables (`__ksymtab` / `__kcrctab`)
Cross-verified identically between `kallsyms.txt` virtual addresses and raw byte offsets (`VA - 0x80008000`) inside the decompressed `vmlinux` `Image`:

| Section / Boundary | Start VA | Stop VA | `vmlinux` Offset Range | Byte Size | Entry Count / Geometry |
| :--- | :--- | :--- | :--- | :---: | :--- |
| **`_stext` / `__init_begin` .. `_einittext`** | `0x80008000` | `0x8002b418` | `0x00000000 .. 0x00023418` | `144,408` | Kernel init text |
| **`_text` .. `__start_rodata`** | `0x80536000` | `0x80aa8000` | `0x0052e000 .. 0x00aa0000` | `5,709,824` | Core `.text` |
| **`__ksymtab`** | `0x80aa800c` | `0x80aae774` | `0x00aa000c .. 0x00aa6774` | `26,472` | **`3,309`** × `8 B` (`{val, name_ptr}`) |
| **`__ksymtab_gpl`** | `0x80aae774` | `0x80ab1f64` | `0x00aa6774 .. 0x00aa9f64` | `14,320` | **`1,790`** × `8 B` (`{val, name_ptr}`) |
| **`__ksymtab_{unused,gpl_future,unused_gpl}`** | `0x80ab1f64` | `0x80ab1f64` | `0x00aa9f64 .. 0x00aa9f64` | `0` | `0` entries |
| **`__kcrctab`** | `0x80ab1f64` | `0x80ab5318` | `0x00aa9f64 .. 0x00aad318` | `13,236` | **`3,309`** × `4 B` (`uint32_t` LE CRC) |
| **`__kcrctab_gpl`** | `0x80ab5318` | `0x80ab6f10` | `0x00aad318 .. 0x00aaef10` | `7,160` | **`1,790`** × `4 B` (`uint32_t` LE CRC) |
| **`__kcrctab_{unused,gpl_future,unused_gpl}`** | `0x80ab6f10` | `0x80ab6f10` | `0x00aaef10 .. 0x00aaef10` | `0` | `0` entries |
| **`__ksymtab_strings` (`__kstrtab_*`)** | `0x80ab6f10` | `0x80acd863` | `0x00aaef10 .. 0x00ac5863` | `92,499` | **`5,099`** NUL-terminated ASCII names (`__kstrtab_init_task` .. `__kstrtab_md5_transform`) |
| **`__start_rodata` .. `__end_rodata`** | `0x80aa8000` | `0x80acf000` | `0x00aa0000 .. 0x00ac7000` | `159,744` | Read-only data & export tables |
| **`_etext` (end of `.rodata`/text)** | — | `0x80af3a98` | `0x00aeba98` | — | Absolute boundary symbol in `kallsyms.txt` |

- **Total Exported `vmlinux` Symbols:** **`3,309` (`EXPORT_SYMBOL`) + `1,790` (`EXPORT_SYMBOL_GPL`) = `5,099` symbols**, with exact `1:1` index alignment between `__ksymtab[i]` and `__kcrctab[i]` (`__ksymtab_gpl[j]` and `__kcrctab_gpl[j]`).
- **Key `vmlinux` Anchor CRCs (Extracted Directly from `__kcrctab`):**
  - `module_layout` = `0x39b98a92` (`val_va = 0x805a2d38`, `EXPORT_SYMBOL`)
  - `printk` = `0x27e1a049` (`val_va = 0x80973974`, `EXPORT_SYMBOL`)
  - `register_chrdev_region` = `0xd8e484f0` (`val_va = 0x805f3e38`, `EXPORT_SYMBOL`)
  - `alloc_chrdev_region` = `0x29537c9e` (`val_va = 0x805f3e04`, `EXPORT_SYMBOL`)
  - `proc_create_data` = `0x16cbf7bc` (`val_va = 0x8063653c`, `EXPORT_SYMBOL`)
  - `kmalloc_caches` = `0x6a15a0a4` (`val_va = 0x80b5d6e8`, `EXPORT_SYMBOL`)
  - `__kmalloc` = `0x12da5bb2` (`val_va = 0x805ebe30`, `EXPORT_SYMBOL`)
  - `kfree` = `0x037a0cba` (`val_va = 0x805eb1f4`, `EXPORT_SYMBOL`)

---

## 2. Complete Forensic Inventory of the 15 Stock `.ko` Modules

Every module under `${WORKSPACE_ROOT}/dist/extracted-firmware/unpacked/rootfs1/lib/modules/3.0.101-2790-gc248ed7/kernel/` is an ELF32 little-endian ARM relocatable object (`ET_REL`, `e_machine = EM_ARM`, `e_flags = 0x05000000`, `Version5 EABI`) with:
- **Exact `vermagic` string (`63` bytes + NUL):** `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 "` (last 4 ASCII bytes `4d 76 37 20`, mandatory trailing `0x20` space preserved identically across all `15/15` `.ko` files and `vmlinux`).
- **`.gnu.linkonce.this_module` (`struct module`):** Fixed size **`0x140`** (`320` bytes) across all `15/15` modules.
- **`.rel.gnu.linkonce.this_module` Relocations (`R_ARM_ABS32`, `r_type = 2`):**
  - **`13/15` modules** carry exactly two relocations: `init_module` at **`0x0bc`** and `cleanup_module` at **`0x138`**.
  - **`2/15` pure library modules** (`i2c-algo-bit.ko` and `crc-ccitt.ko`) omit `.rel.gnu.linkonce.this_module` (`0` relocations) because they define neither `module_init` nor `module_exit`.
- **`__versions` Entry Layout (`64 B` per entry):** `{ uint32_t crc; char name[60]; }` (`sections[__versions].sh_size / 64`).

| # | `filename` (Relative Subpath) | `size` (B) | `sha256` | `vermagic` (Trailing `0x20`) | `.this_module` | `init` / `cleanup` Relocs | `__versions` | `module_layout` CRC | `printk` CRC |
| :---: | :--- | :---: | :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| 1 | `midi_thru.ko` (`arch/arm/mach-mx6/midi_thru.ko`) | `5,612` | `8703e4a7542413ac90e4b6581a2edb00fa8d89428ed1739e723da4a38f522eda` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `12` | `0x39b98a92` | `0x27e1a049` |
| 2 | `tcrypt.ko` (`crypto/tcrypt.ko`) | `33,832` | `a64d6294865847e6d7b1e8bb476bb16ed4e5cdcf9bf53de3bf1ad2862e62d128` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `33` | `0x39b98a92` | `0x27e1a049` |
| 3 | `drm.ko` (`drivers/gpu/drm/drm.ko`) | `231,220` | `f75748352252837e2eaa4b4cd11fec648fc74053bd6ddcb4a6a43f0819a7292a` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `144` | `0x39b98a92` | `0x27e1a049` |
| 4 | `vivante.ko` (`drivers/gpu/drm/vivante/vivante.ko`) | `5,340` | `6b4598d88c3cf960afd3b4937c27b7515c6380d9a67c57c66824cbd6607174b4` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `15` | `0x39b98a92` | `0x27e1a049` |
| 5 | `i2c-algo-bit.ko` (`drivers/i2c/algos/i2c-algo-bit.ko`) | `9,928` | `af0219f4b4af0077a158edcef4bef1aff7582724d935c6b4982294ae45b4a901` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `none` (library) | `13` | `0x39b98a92` | `0x27e1a049` |
| 6 | `mxs-perfmon.ko` (`drivers/misc/mxs-perfmon.ko`) | `9,636` | `cc2238ef84705c728215bb134a8679f22c13d7339c7c44ecfb888c4eda04dce1` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `22` | `0x39b98a92` | `—` (not imported) |
| 7 | `scsi_wait_scan.ko` (`drivers/scsi/scsi_wait_scan.ko`) | `3,388` | `a56c11482b898b4c03339ba9c54d2053150f8ccd482b33fae41d770a61802927` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `5` | `0x39b98a92` | `—` (not imported) |
| 8 | `g_audio2.ko` (`drivers/usb/gadget2/g_audio2.ko`) | `34,208` | `4677f16b02fff4f463bdfb1aa595f85b29e83e1f57d58f04b9b91d2132b50741` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `47` | `0x39b98a92` | `—` (not imported) |
| 9 | `g_mass_storage2.ko` (`drivers/usb/gadget2/g_mass_storage2.ko`) | `51,348` | `d15cb1b33310e23f40ee111e0e5fcbcddeacfae5bfa92f0d9915f82be1732bc8` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `82` | `0x39b98a92` | `—` (not imported) |
| 10 | `g_midi2.ko` (`drivers/usb/gadget2/g_midi2.ko`) | `22,184` | `9e876efda83ca84eef5ad9e405da8d7b14b2207bc5c91218483b9706ce029d74` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `45` | `0x39b98a92` | `0x27e1a049` |
| 11 | `autofs4.ko` (`fs/autofs4/autofs4.ko`) | `38,852` | `34fe9235cefd859df0ee8de4192f4aa484aaf9760b5d62493ed5ae8e272734ea` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `94` | `0x39b98a92` | `0x27e1a049` |
| 12 | `fuse.ko` (`fs/fuse/fuse.ko`) | `99,468` | `e4d4e7adf9be0f142b2551cd6f726f0ac6ec785ed24eb11ac0f3079e80572e5a` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `198` | `0x39b98a92` | `0x27e1a049` |
| 13 | `nls_ascii.ko` (`fs/nls/nls_ascii.ko`) | `6,588` | `0f384562840f27ba6f6621fbb387d5bd4e9f62fa404c354baa509ad50012b86e` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `4` | `0x39b98a92` | `—` (not imported) |
| 14 | `crc-ccitt.ko` (`lib/crc-ccitt.ko`) | `3,880` | `0fe6d97b24c81f84b160fac5daeab37610729dd4ddaa239ec8d4b6ae476b2c30` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `none` (library) | `2` | `0x39b98a92` | `—` (not imported) |
| 15 | `snd-din-midi.ko` (`sound/drivers/snd-din-midi.ko`) | `17,964` | `eb6018e905477eca982a1897c7f5cfe2a7fc05820b5e65cf0762fb7d638ef79e` | `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 ` | `0x140` | `@0x0bc` / `@0x138` | `43` | `0x39b98a92` | `0x27e1a049` |

### 2.1 Cross-Module CRC Resolution (`vmlinux` + `drm.ko`)
- **Zero CRC Mismatches (`0 / 759` total `__versions` entries across all `15` modules):**
  - `14/15` modules resolve `100%` of their `__versions` entries directly against `vmlinux` `__ksymtab` + `__kcrctab` / `__kcrctab_gpl`.
  - `vivante.ko` (`depends=drm`, `15` `__versions` entries) resolves `6` symbols against `vmlinux` and `9` DRM core symbols against `drm.ko` (`175` exported symbols via `SHN_ABS` `__crc_*` entries): `drm_release` (`0xf1a166df`), `drm_core_reclaim_buffers` (`0x26ae42e4`), `drm_mmap` (`0xae774f3d`), `drm_platform_exit` (`0xe61582a3`), `drm_platform_init` (`0x2cb7e0f7`), `drm_ioctl` (`0x946cfa0d`), `drm_poll` (`0x5debc4b1`), `drm_fasync` (`0x3faa1eb6`), `drm_open` (`0xc965c645`).

---

## 3. Verified `.ARM.attributes` & ELF ABI Profile (`15/15` Modules)

Inspected across all **15** stock `.ko` files with `/opt/sp16/toolchain/bin/arm-linux-gnueabi-readelf -A` and raw ULEB128 `.ARM.attributes` section decoding. All `15/15` modules emit **byte-identical** AEABI attributes and ELF header flags (`e_flags = 0x05000000`, `Version5 EABI`):

| AEABI Tag ID | Attribute Name | Observed Value | ABI Significance for `kexec_ram.ko` |
| :---: | :--- | :--- | :--- |
| `5` | `Tag_CPU_name` | `"7-A"` | Cortex-A9 target (`i.MX6Q`) |
| `6` | `Tag_CPU_arch` | `v7` (`10`) | ARMv7 architecture |
| `7` | `Tag_CPU_arch_profile` | `Application` (`65` / `'A'`) | ARMv7-A profile |
| `8` | `Tag_ARM_ISA_use` | `Yes` (`1`) | 32-bit ARM instruction set |
| `9` | `Tag_THUMB_ISA_use` | `Thumb-2` (`2`) | Thumb-2 ISA permitted |
| `18` | `Tag_ABI_PCS_wchar_t` | `4` | 4-byte `wchar_t` |
| `20` | `Tag_ABI_FP_denormal` | `Needed` (`1`) | IEEE denormal metadata (soft-float) |
| `21` | `Tag_ABI_FP_exceptions` | `Needed` (`1`) | IEEE FP exception metadata (soft-float) |
| `23` | `Tag_ABI_FP_number_model` | `IEEE 754` (`3`) | IEEE 754 format |
| `24` | `Tag_ABI_align_needed` | `8-byte` (`1`) | 8-byte data alignment required |
| `25` | `Tag_ABI_align_preserved` | `8-byte, except leaf SP` (`1`) | AAPCS stack alignment |
| `26` | `Tag_ABI_enum_size` | `int` (`2`) | 32-bit enums (`-fno-short-enums` / standard AAPCS) |
| `30` | `Tag_ABI_optimization_goals` | `Aggressive Speed` (`2`) | `-O2` optimization profile |
| `44` | `Tag_DIV_use` | `Not allowed` (`1`) | No hardware `SDIV`/`UDIV` instructions |
| — | `Tag_ABI_VFP_args` / `e_flags` | **Omitted** / `0x05000000` | **Soft-float AAPCS** (`EF_ARM_ABI_FLOAT_HARD` `0x400` clear; never `armhf`) |

---

## 4. Binding Implications for Wave 1 (`stock-kbuild/` & `loader/kexec_ram.ko`)

1. **`stock-kbuild/` Extractor:** Decompressing `uImage` at file offset `0x4874` (`zImage` payload `0x4834`) yields the exact `11,827,588 B` `vmlinux` `Image` mapped at `0x80008000`; pairing `__ksymtab` (`3,309`) + `__ksymtab_gpl` (`1,790`) with `__kcrctab` + `__kcrctab_gpl` recovers all `5,099` `Module.symvers` entries and validates `15/15` stock `.ko` modules (`drm.ko` provides the `9` additional CRCs for `vivante.ko`).
2. **`vermagic` Exact Match:** `kexec_ram.ko` `.modinfo` MUST preserve the trailing ASCII space `0x20` (`"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7 "`).
3. **`struct module` Layout (`0x140`):** Compiling against Linux `3.0.101` headers with `CONFIG_SMP=y`, `CONFIG_PREEMPT=y`, `CONFIG_MODULE_UNLOAD=y`, `CONFIG_MODVERSIONS=y`, and `CONFIG_ARM_UNWIND=y` MUST produce `.gnu.linkonce.this_module` size `0x140` with `init_module` at `0x0bc` and `cleanup_module` at `0x138`.
4. **Compiler ABI (`arm-linux-gnueabi-gcc`):** `kexec_ram.ko` MUST be compiled soft-float (`-msoft-float -mabi=aapcs-linux -march=armv7-a -marm`), omitting `Tag_ABI_VFP_args` (`e_flags = 0x05000000`) and keeping `Tag_ABI_enum_size: int`.
