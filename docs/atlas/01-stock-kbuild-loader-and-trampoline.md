---
id: NEWKERNEL-ATLAS-01
title: "Stock 3.0.101 Kbuild ABI, kexec_ram Loader, ARMv7 Trampoline & Bootmenu Handoff"
domain: boot-handoff
topic: stock-kbuild-loader-trampoline
status: active
verified_commit: e229c32b2ff8714ede894dd43b6c7277682564ad
code_anchors:
  - stock-kbuild/upstream-ref.lock.json
  - stock-kbuild/build-symvers.sh
  - stock-kbuild/config-3.0.101-sp16
  - stock-kbuild/Module.symvers
  - stock-kbuild/scmversion
  - stock-kbuild/patches/0001-gcc13-kbuild-compat.patch
  - stock-kbuild/extract_symvers.py#decompress_uimage_payload
  - stock-kbuild/extract_symvers.py#parse_kallsyms
  - stock-kbuild/extract_symvers.py#verify_stock_ko_directory
  - stock-kbuild/extract_symvers.py#check_module_abi
  - stock-kbuild/extract_symvers.py#run_extraction
  - loader/Kbuild
  - loader/build-loader.sh
  - loader/hello_probe/Makefile
  - loader/hello_probe/hello_probe.c#hello_probe_init
  - loader/kexec_validate.c#sp16_kexec_validate_load_addr
  - loader/kexec_validate.c#sp16_kexec_validate_zimage
  - loader/kexec_validate.c#sp16_kexec_validate_dtb
  - loader/kexec_validate.c#sp16_kexec_validate_initrd
  - loader/kexec_validate.c#sp16_kexec_validate_image_path
  - loader/kexec_validate.c#sp16_kexec_validate_wdt_timeout
  - loader/kexec_validate.c#sp16_kexec_wdt_wcr_value
  - loader/kexec_validate.c#sp16_kexec_append_fb_paddr
  - loader/kexec_ram.c#sp16_va_to_phys
  - loader/kexec_ram.c#sp16_payload_init
  - loader/kexec_ram.c#sp16_payload_validate_zimage
  - loader/kexec_ram.c#sp16_write_ramoops_marker
  - loader/kexec_ram.c#sp16_arm_imx2_wdt
  - loader/kexec_ram.c#sp16_query_fb0_smem_start
  - loader/kexec_ram.c#sp16_quiesce_silicon_pre_mm
  - loader/kexec_ram.c#sp16_kexec_ring0_quiesce_and_jump
  - loader/kexec_ram.c#sp16_kexec_execute_handoff
  - loader/kexec_ram.c#sp16_load_l1_image
  - loader/kexec_ram.c#sp16_kexec_ram_init
  - stub/Makefile
  - stub/kexec_trampoline.S
  - stub/kexec_trampoline_abi.h#sp16_kexec_chunk
  - stub/kexec_trampoline_abi.h#sp16_kexec_trampoline_args
  - bootmenu-app/app.ini
  - bootmenu-app/launch-kernel.sh
---

# 01 — Stock `3.0.101` Kbuild ABI, `kexec_ram` Loader, ARMv7 Trampoline & Bootmenu Handoff

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`) · **Wave 7 HIL Report:** [`HIL-WAVE7-REPORT.md`](../HIL-WAVE7-REPORT.md)  
> **Contract Reference:** [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`ADR-001`](../00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md)  
> **HIL Readiness:** **`HF-01` + Wave 7A/7B Real-Silicon Handoff VERIFIED (`[OBSERVED-HW-LIVE]`)** at `e229c32b2ff8714ede894dd43b6c7277682564ad` (`5d18e50`, `e8da542`, `e1c6b4f`, `cdb979e`, `41a3187`). Physical SP-16 cleanly transitions from stock `3.0.101` `bootmenu 1.3.0` through `launch-kernel.sh` -> `kexec_ram.ko` -> `stub/kexec_trampoline.S` into `Linux 6.12.120-sp16`. Retained gap: `P0-01` Go-Public clean mirror.

---

## 1. Stock `3.0.101-2790-gc248ed7` `MODVERSIONS`, Vermagic & GCC-13 Kbuild Synthesis

Stock SP-16 firmware runs `Linux 3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` (`CONFIG_MODVERSIONS=y`, `CONFIG_MODULE_FORCE_LOAD` disabled, `CONFIG_KEXEC` disabled, `CONFIG_VMSPLIT_2G=y` / `CONFIG_PAGE_OFFSET=0x80000000`). Because stock firmware omits `kexec` syscall support, `newkernel` synthesizes an exact ABI-compatible out-of-tree kernel module toolchain (`stock-kbuild/`).

### 1.1 `extract_symvers.py` & `Module.symvers` Parity `[OBSERVED-CODE-VERIFIED]`

- **Locked Upstream Inputs (`stock-kbuild/upstream-ref.lock.json`):** `linux-3.0.101.tar.xz` (`sha256: af822231825f5a56b99a589e95d49659503013634a0eb1bbad024af0fdf99c4b`), `uImageLoadAddr=0x10008000`, `vmlinuxGzipOffset=0x00004874`, `6` required exports (`cpu_down`, `outer_cache`, `printk`, `__kmalloc`, `module_layout`, `kallsyms_lookup_name`), and `5` unexported `kallsyms` Ring-0 targets (`disable_nonboot_cpus`, `setup_mm_for_reboot`, `v7_flush_kern_cache_all`, `cpu_v7_proc_fin`, `cpu_v7_reset`).
- **Symbol & ELF32-ARM Validation (`stock-kbuild/extract_symvers.py`):**
  - `decompress_uimage_payload` checks `UIMAGE_MAGIC = 0x27051956` (`64 B` header) and scans embedded gzip payloads to recover `vmlinux`.
  - `parse_kallsyms` and `run_extraction` reconstruct `__ksymtab` / `__kcrctab` across `5,099` kernel exports into `stock-kbuild/Module.symvers` (`30,726`-line `symvers-manifest.json`).
  - `verify_stock_ko_directory` and `check_module_abi` validate ELF32-ARM `.ko` sections (`.modinfo` exact `vermagic`, `__versions` CRCs, and `THIS_MODULE_SIZE = 0x140`, `INIT_MODULE_OFFSET = 0x0BC`, `CLEANUP_MODULE_OFFSET = 0x138`) across `15/15` stock `.ko` modules with `0` CRC mismatches.
- **Kbuild Synthesis (`stock-kbuild/build-symvers.sh` + `0001-gcc13-kbuild-compat.patch`):** Applies `-std=gnu89` and `-Wno-missing-attributes` to `KBUILD_CFLAGS` (`compiler-gcc.h`/`compiler-gcc4.h`), pins `scmversion` (`-2790-gc248ed7`), builds `out/hello_probe.ko` (`loader/hello_probe/hello_probe.c#hello_probe_init`) as a zero-risk Stage 0 `vermagic`/`insmod` canary, and verifies via `--check-abi`.
- `[ADJUDICATED-GAP]` **`PA-16` / `PA-17` (Out-of-Tree Build Defaults):** `loader/hello_probe/Makefile:3` hardcodes `KDIR ?= ../../work/linux-3.0.101` (actual path `$WORK_DIR/src/linux-3.0.101`), and `stock-kbuild/build-symvers.sh:14` + `loader/build-loader.sh:14` default `WORK_DIR` inside `C:\` unless overridden (`wsl2-d-drive-build-policy.md`).
- `[ADJUDICATED-GAP]` **Extractor Parser Edge Cases (`Pass 2B`):** `extract_symvers.py` (`467/562` lines covered) skips bounds checks on `SHT_NOBITS` (`L326`) and `shdrs[sym_sh[6]]` (`L426`), sorts by basename (`L452`), overwrites duplicate symbol names (`L630`), and misses negative branch coverage on `decompress_uimage_payload` (`ih_dcrc == 0`) and `parse_kallsyms`.

---

## 2. `bootmenu 1.3.0` (`launch-kernel.sh`) Pre-Flight, Staging & Quiesce

`bootmenu-app/app.ini` configures `bootmenu 1.3.0` as a stick-only folder app (`run_from=stick`, `data=none`, `gui=none`, `exe=launch-kernel.sh`).

### 2.1 Implemented Flow `[OBSERVED-CODE-VERIFIED]`

1. **Unit & Kernel Guard (`EXIT_UNIT_GUARD = 1`):** Enforces exact literal `BOOTMENU_UNIT == "sp16"`, checks `uname -r` (`SKIP_UNAME_CHECK=0` default), and scans for symlink traversal (`..` / `-L` checks).
2. **Payload & Checksum Checks (`EXIT_MISSING_PAYLOAD = 2`):** Verifies regular files (`kexec_ram.ko`, `$IMAGE_NAME`) and calls `verify_sha256` using BusyBox `openssl dgst -sha256`.
3. **Passive Watchdog Probe:** Inspects `/proc/*/fd` passively without ever opening `/dev/watchdog` (`INV-MS-WDG`).
4. **RAM Staging, Log Detach & `bootmenu 1.3.0` Teardown (`EXIT_RO_REMOUNT_FAIL = 3`):** Mounts `128m` `tmpfs` at `$STAGE_DIR`, copies payloads, optionally forwards `sp16_fb_paddr=` and `fec.macaddr=` (`SYS_NET_ROOT/eth0/address`), runs `( exec >"$CONSOLE_DEV" 2>/dev/null )` to detach `$LOG_RUN` from FAT32 USB and closes all inherited FDs `>= 3`, skips blocking raw writes to `/dev/subucom_spi0.1` `-c` when `SP16_MUTE_TOOL` is unset (`e8da542`), installs `trap '' TERM HUP`, touches `$BOOTMENU_TMP_DIR/{flush.stop,runner.done}` (`41a3187`), sends `SIGTERM` only to `EP085_Main_R` (avoiding `SIGSEGV` -> `/dev/mtd12` dump), stops `bootmenu`/`run.sh`/`launcher.sh`/`httpd`/`nc`/`udhcpc`/`dropbear`/`Xfbdev`/`udevd`/`syslogd`/`klogd`, brings stock `eth0` down, `cd /`, remounts `/mnt/emmc` and `$BOOTMENU_STICK` `ro`, offlines `cpu1..cpu3` (`echo 0 > online`), and invokes `insmod` with `atags_addr=0` (`5d18e50`, `41a3187`).

### 2.2 Wave 7A/7B Real-Silicon Launcher & Loader Fixes `[OBSERVED-HW-LIVE]`

- **Resolved `HF-01` + Wave 7A/7B Fixes (`5d18e50..41a3187`):**
  - `e8da542`: Avoided blocking raw write to `/dev/subucom_spi0.1` (`-c`) when SPI timer is off; trapped `TERM`/`HUP`.
  - `41a3187`: Added `BOOTMENU_TMP_DIR/{flush.stop,runner.done}`, `bootmenu`/`launcher.sh`/`httpd`/`nc`/`udhcpc` cleanup, `eth0 down`, `fec.macaddr=` runtime forwarding, `nohz_full=3 rcu_nocbs=3` preservation, and `atags_addr=0`.
  - `e1c6b4f`: Replaced `alloc_page()`/`__free_page()` (`contig_page_data` layout mismatch vs `stock-kbuild`) with `vmlinux`-exported `__get_free_pages(GFP_KERNEL | __GFP_ZERO, order)` and `free_pages()`.
  - `41a3187`: Added explicit `sp16_va_to_phys()` (`(va - 0x80000000UL) + 0x10000000UL`, `VMSPLIT_2G`) overriding `stock-kbuild`'s `0x60000000` `PLAT_PHYS_OFFSET`; added `SP16_ZIMAGE_BSS_PAD_BYTES` (`+4 MiB`, `0x00400000U`) before `dtb_dst` against `zImage` `.bss` zeroing; made `sp16_write_ramoops_marker()` non-fatal when `ioremap(0x4FFFF000)` returns `NULL`; set `r2_val = 0U` when `!have_dtb`.

---

## 3. `/proc/kexec_ram/*` Staging ABI, `kexec_validate.c` & Page Relocation

`loader/kexec_ram.c` (`Kbuild`: `kexec_ram_mod.o` + `kexec_validate.o` + `kexec_trampoline.o`) exposes both **L1** `module_param` (`image_path`, `cmdline`, `load_addr=0x12000000UL`, `atags_addr=0x0UL`, `wdt_timeout_sec=0U`, `ramoops_probe=0U`) and **L2** `/proc/kexec_ram/*` nodes:

| Endpoint | Mode | Contract (`kexec_validate.c` & `kexec_ram.c`) |
| :--- | :---: | :--- |
| `/proc/kexec_ram/image` | `0200` | `64 B..32 MiB`, appended `zImage-sp16-dtb` (or raw ARM `zImage`) with magic `0x016F2818` at `0x24`; optional appended FDT (`0xD00DFEED`) |
| `/proc/kexec_ram/dtb` | `0200` | `40 B..2 MiB`, big-endian FDT magic `0xD00DFEED`, exact `totalsize == len` |
| `/proc/kexec_ram/initrd` | `0200` | `0..32 MiB` standalone initramfs buffer |
| `/proc/kexec_ram/cmdline` | `0200` | `<= 1023 B` NUL-terminated ASCII (`SP16_CMDLINE_MAX_LEN`) |
| `/proc/kexec_ram/boot` | `0200` | `"1"` or `"BOOT"`, requires `num_online_cpus() == 1`, valid `image`, safe `load_addr` |
| `/proc/kexec_ram/status` | `0444` | Emits `state`, `image_bytes`, `dtb_bytes`, `initrd_bytes`, `load_addr`, `fb0_smem_start`, `online_cpus` |

### 3.1 Verified Guards vs. Adjudicated Loader Defects

- **Overflow & Collision Safety `[OBSERVED-CODE-VERIFIED]`:**
  - `sp16_kexec_validate_load_addr` enforces 4-byte alignment, `[0x10008000 .. 0x4BEFFFFF]`, uint32 wraparound pre-checks (`(0xFFFFFFFFU - load_addr) < (image_size - 1U)`), and strict exclusion of `ramoops` (`0x4FF00000..0x4FFFFFFF`).
  - `sp16_arm_imx2_wdt` writes `WDOG1` (`0x020BC000`) `WCR` (`sp16_kexec_wdt_wcr_value`) and service sequence `0x5555`/`0xAAAA` for `60 s` rescue.
  - `sp16_query_fb0_smem_start` reads `registered_fb[0]->fix.smem_start` safely.
- **Adjudicated Loader & Validator Gaps `[ADJUDICATED-GAP]`:**
  - `PA-08` / `P1-02`: `sp16_kexec_validate_image_path` blocks `mtd`, `ubi`, `mmcblk0`, `subucom_spi0.0`, `ttymxc1`, `watchdog`, and `/sys/class/backlight/backlight*`, **but omits `gpiodrv` (`H-05`)**. Furthermore, `sp16_load_l1_image` checks `S_ISREG` (blocking char/block device nodes) **but does not enforce `sb->s_magic == TMPFS_MAGIC` (`0x01021994`) or `d_is_symlink` / `LOOKUP_FOLLOW` rejection**.
  - `PA-11`: `sp16_write_ramoops_marker` `ioremap`s Normal cacheable DDR3 `0x4FF00000` (ARMv7 attribute alias) and writes `SP16` at offset `0`, colliding with Linux `6.12` `ramoops` `record` zone `0`.
  - `PA-12`: `/proc/kexec_ram/` staging `write()` uses `mutex_trylock` (spurious `-EBUSY` races against concurrent `status` reads) and rejects `< 64 B` / `< 40 B` initial writes (`*ppos == 0`).
  - `PA-14`: `sp16_alloc_safe_order_pages` iterates up to `16,384` times regardless of `order` (up to `order=6` for `chunks_page`), risking `1 GiB` OOM panic under fragmentation.
  - `PA-15`: `sp16_fb0_prepare_and_band0` (`L490-492`) exports `*out_fb_paddr` and `sp16_fb_paddr=` *before* validating `800x480@16bpp` geometry (`L499-504`).
  - `P2-03`: `sp16_kexec_validate_zimage` / `sp16_payload_validate_zimage` pass silently when `header_size == 0` or trailing FDT magic is corrupted (`!= 0xD00DFEED`); `sp16_kexec_validate_dtb` skips internal `off_dt_struct`/`off_dt_strings`/`off_mem_rsvmap` bounds checks; `atags_addr` skips DDR3 range and payload-overlap checks; `status` mode `0444` should be `0400` (`P3-02`).

---

## 4. Ring-0 MMIO Quiesce & `stub/kexec_trampoline.S` Protocol (`41a3187` Silicon-Verified)

### 4.1 Implemented Ring-0 Quiesce Sequence `[OBSERVED-HW-LIVE]`

- **CCGR-Guarded Pre-MM Silicon Quiesce (`loader/kexec_ram.c#sp16_quiesce_silicon_pre_mm`):**
  1. `FEC0` (`0x02188000`, gated by `CCM_CCGR1` ENET): mask `EIMR=0`, issue `ECR=1` reset + poll.
  2. `USBH1` & `USB_OTG` (`0x02184000`, gated by `CCM_CCGR6` USBOH3): clear `USBINTR=0`, stop `USBCMD` (`0x31`), poll `USBSTS.HCH`.
  3. `SDMA` (`0x020EC000`, gated by `CCM_CCGR5` SDMA): issue `SDMA_RESET=1` + poll.
  4. `GPC` (`0x020DC000`): mask `IMR1..IMR4 = 0xFFFFFFFF`.
  5. `GPT1` (`0x02098000`, gated by `CCM_CCGR1` GPT): clear `GPT_IR=0`, `GPT_TSTAT=0x3F`, `GPT_CR=0`.
  6. `GICD` (`0x00A01000`) & `GICC` (`0x00A00100`): disable distributor/CPU interface, clear all `ENABLE`/`PENDING`/`ACTIVE`/`CPENDSGIR`, drain `IAR -> EOIR` until spurious `1023`.
  7. `SRC` (`0x020D8000`) & `SCU` (`0x00A00000`): clear `SRC_SCR` secondary core enables (`0x7 << 22`), zero `GPR3..8`, zero `SCU_CPU_STATUS`, invalidate all SCU tags (`0xFFFF`).
  8. `CCM_CLPCR` (`0x020C4054`): reset to `0x00000079U` (`SP16_CCM_CLPCR_SAFE_RUN`) so dirty `3.0.101` LPM bits do not trap `6.12` `WFI`.
- **Cache & PL310 Teardown (`sp16_kexec_ring0_quiesce_and_jump`):** `local_irq_disable()` -> `local_fiq_disable()` -> `sp16_quiesce_silicon_pre_mm()` -> `setup_mm_for_reboot(0)` -> `v7_flush_kern_cache_all()` -> `outer_flush_all()` -> `outer_disable()` -> `PL310 L2X0_INTR_CLEAR (0x220) = 0x1FF` -> `dsb(); isb();` -> `tramp_fn(args_phys)` (C `g_proc_fin_fn()` removed in `cdb979e`/`41a3187`).
- **Stackless 1:1 MMU-Off Trampoline (`stub/kexec_trampoline.S`, `<= 4096 B`):**
  1. `cpsid if`, preserve `args_phys` in `r8`.
  2. Clean/invalidate ARMv7 L1 D-cache by set/way (`DCCISW`, `dsb`, `isb`).
  3. Clear `SCTLR.M|C|I` (`0x1005`), invalidate `ICIALLU`, `BPIALL`, `TLBIALL` (`dsb`, `isb`).
  4. Sanitize Cortex-A9 `ACTLR` (`bic r4, r4, #0x4F`) and disable `SCU` (`SCU_CTRL` bit 0 at `0x00A00000`, `dsb`, `isb`) with MMU/caches off (`41a3187`).
  5. Verify `SP16_KEXEC_TRAMPOLINE_MAGIC` (`0x53503136`), copy `{phys_src, phys_dst, word_count}` chunks, paint optional Band `1` Cyan (`0x07FF07FF`, `+0x1F400`, `32,000` words) at `fb_smem_start` (`cdb979e`), load `r0=0`, `r1=0xFFFFFFFF`, `r2=dtb_dst` (or `0` when `!have_dtb`), and jump via `bx r3` (`entry_phys`).
