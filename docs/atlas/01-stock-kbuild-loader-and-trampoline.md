---
id: NEWKERNEL-ATLAS-01
title: "Stock 3.0.101 Kbuild ABI, kexec_ram Loader, ARMv7 Trampoline & Bootmenu Handoff"
domain: boot-handoff
topic: stock-kbuild-loader-trampoline
status: active
verified_commit: 9d2036f256fd4c5ff7a917aa4376b7d65a7a345b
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
  - loader/kexec_ram.c#sp16_payload_init
  - loader/kexec_ram.c#sp16_payload_validate_zimage
  - loader/kexec_ram.c#sp16_write_ramoops_marker
  - loader/kexec_ram.c#sp16_arm_imx2_wdt
  - loader/kexec_ram.c#sp16_query_fb0_smem_start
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

> **Parent Atlas:** [`INDEX.md`](./INDEX.md) (`NEWKERNEL-ATLAS-INDEX`)  
> **Contract Reference:** [`LOADER-ABI-CONTRACT.md`](../00-inception/LOADER-ABI-CONTRACT.md) · [`ADR-001`](../00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md)  
> **HIL Readiness:** **`HF-01` RESOLVED** at `9d2036f256fd4c5ff7a917aa4376b7d65a7a345b` (`PA-01`, `PA-02`, `PB-02`, `PB-03`, `PB-10`, `NEW-3a` RESOLVED). Retained open roadmap gaps: Wave 8 Triple-SSI ASoC, physical SP-16 HIL bring-up, future Go-Public clean mirror (`P0-01`).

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
4. **RAM Staging & Log Detach (`EXIT_RO_REMOUNT_FAIL = 3`):** Mounts `tmpfs` at `$STAGE_DIR`, copies payloads, runs `( exec >"$CONSOLE_DEV" 2>/dev/null )` to detach `$LOG_RUN` from FAT32 USB, sends `SIGTERM` only to `EP085_Main_R` (avoiding `SIGSEGV` -> `/dev/mtd12` dump), sends `SIGTERM`/`SIGKILL` to `run.sh`, `dropbear`, `Xfbdev`, `udevd`, `syslogd`, `klogd`, `cd /`, remounts `/mnt/emmc` and `$BOOTMENU_STICK` `ro`, offlines `cpu1..cpu3` (`echo 0 > online`), and invokes `insmod`.

### 2.2 Adjudicated Bootmenu & Launcher Defects `[ADJUDICATED-GAP]`

| Finding | Sev | Exact Location | Defect & Required `HF-01` Remediation |
| :--- | :---: | :--- | :--- |
| **`PB-02`** | `P1` | `launch-kernel.sh:289,293` | Omits `bootmenu` from `killall` (open FD hazard on USB / SPI) and performs **zero `TX[102]=1` (`HardMute`) + `>= 12 ms` SPI flush (`Trap C`)** on `/dev/subucom_spi0.1`. Must terminate `bootmenu` and assert `TX[102]=1` before stopping panel SPI. |
| **`PB-03`** | `P1` | `launch-kernel.sh:330-341` | Passes `"cmdline=$CMDLINE"` in `insmod` `argv`. BusyBox `1.20.2` `insmod` joins arguments with spaces, so multi-token `$CMDLINE` (`sp16_ip=... sp16_wdt_hang_test=1`) breaks `parse_args()`. Must stage via `/proc/kexec_ram/cmdline` (L2 mode) before `boot` trigger, or escape/quote safely. |
| **`PB-10`** | `P2/P3` | `launch-kernel.sh:67-136,230,255,286` | `L230` fails **open** if `SHA256SUMS.txt` is deleted (`if [ -f "$SUMS_FILE" ]`); `L286` closes only FDs `3..9` (leaking FDs `>= 10` on FAT32); `L123-126` `is_mounted_rw` fails open on unreadable `/proc/mounts` & resets `is_rw` on stacked mounts; `L104` watchdog detection warns without aborting; `L254` omits `$3 == "tmpfs"` check; `L255` mounts `64m` vs `128 MiB` spec; `verify_sha256` lacks 64-hex & duplicate checks and `$FB_TOOL` verification. |
| **`NEW-3a`** | `P2` | `launch-kernel.sh:271-276` | Captures `sp16-fb-postcode --query-paddr --pan-reset` into `fb_out` and prints it, discarding the `sp16_fb_paddr=0x...` token instead of appending it to `CMDLINE`. |

---

## 3. `/proc/kexec_ram/*` Staging ABI, `kexec_validate.c` & Page Relocation

`loader/kexec_ram.c` (`Kbuild`: `kexec_ram_mod.o` + `kexec_validate.o` + `kexec_trampoline.o`) exposes both **L1** `module_param` (`image_path`, `cmdline`, `load_addr=0x12000000UL`, `atags_addr=0x0UL`, `wdt_timeout_sec=0U`, `ramoops_probe=0U`) and **L2** `/proc/kexec_ram/*` nodes:

| Endpoint | Mode | Contract (`kexec_validate.c` & `kexec_ram.c`) |
| :--- | :---: | :--- |
| `/proc/kexec_ram/image` | `0200` | `64 B..32 MiB`, ARM `zImage` magic `0x016F2818` at `0x24`, optional appended FDT (`0xD00DFEED`) |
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

## 4. Ring-0 Teardown & `stub/kexec_trampoline.S` Protocol (`PA-01` & `PA-02`)

### 4.1 Current Implemented Sequence `[OBSERVED-CODE-VERIFIED]`

- `stub/kexec_trampoline.S` (`<= 4096 B`, stackless registers `r0..r10`): masks IRQ/FIQ (`cpsid if`), clears `SCTLR.M|C|I` (`0x1005`), issues `ICIALLU`, `BPIALL`, `TLBIALL`, `dsb`, `isb`, validates `SP16_KEXEC_TRAMPOLINE_MAGIC` (`0x53503136`), copies `{phys_src, phys_dst, word_count}` chunks (`struct sp16_kexec_chunk`), paints optional Band `0` Amber (`0xFC00FC00U` x `32,000` words = `128,000 B`) at `fb_smem_start`, loads `r0=0`, `r1`, `r2`, and jumps via `bx r3` (`entry_phys`).
- `stub/kexec_trampoline_abi.h` defines the shared `32 B` `struct sp16_kexec_trampoline_args` and `12 B` `struct sp16_kexec_chunk` ABI across `loader/`, `stub/`, and host C99 tests.

### 4.2 Critical `P0` Handoff Defects & `HF-01` Required Sequence `[ADJUDICATED-GAP]`

1. **`PA-01` (`r2` / `/chosen` Blind Handoff):** `sp16_kexec_execute_handoff` (`L830-835`) sets `r0 = 0`, `r1 = atags_addr ? 0x0F8C : 0xFFFFFFFF`, `r2 = atags_addr ? atags_addr : dtb_dst`, **without ever writing `g_state.cmdline` (including `sp16_fb_paddr=`) or `g_state.initrd` into FDT `/chosen` or generating ATAGS**. When booting appended-DTB `zImage-sp16-dtb` (`atags_addr=0`, `dtb_dst=0`), `r2=0` causes `CONFIG_ARM_ATAG_DTB_COMPAT=y` to skip cmdline/initrd patching entirely.
   - **`HF-01` Fix:** Either patch FDT `/chosen/{bootargs,linux,initrd-start,linux,initrd-end}` in-place (with `>= 4 KiB` FDT headroom) OR synthesize a valid low-DDR3 ATAGS block (`ATAG_CORE`, `ATAG_MEM` `0x10000000`/`0x40000000`, `ATAG_CMDLINE`, `ATAG_INITRD2`, `ATAG_NONE` at `0x10000100`) and pass its physical pointer in `r2`.
2. **`PA-02` (Bus-Master DMA & Cache Teardown Order):** Currently `kexec_ram.c:651-656` executes `v7_flush_kern_cache_all()`, `outer_flush_all()`, `outer_disable()` **before** `setup_mm_for_reboot(0)`, omits `cpu_v7_proc_fin` (despite pinning it in `stock-kbuild/upstream-ref.lock.json:21`), performs zero GIC or bus-master DMA quiesce (`FEC0`, `SDMA`, `EHCI`, `uSDHC3`, `ECSPI1`, `galcore`), and `kexec_trampoline.S` clears `SCTLR.C` without cleaning/invalidating L1 D-cache.
   - **`HF-01` Required Teardown Order:**
     1. Quiesce bus-master DMA engines (`FEC` `ENET_ECR=0`, `SDMA`, `EHCI` `USBCMD.RS=0`, `subucom_spi` timer `0`, `SSI`) while sparing active `IPUv3` scanout only if `sp16_fb_paddr` is preserved; mask GIC distributor (`GICD_CTLR = 0`).
     2. `local_irq_disable(); local_fiq_disable();`
     3. Call `setup_mm_for_reboot(0)` **first** while caches remain coherent.
     4. Call `cpu_v7_proc_fin()` + `v7_flush_kern_cache_all()` (`dsb` + `isb`).
     5. Flush and disable `PL310` L2 last: `outer_flush_all(); outer_disable(); dsb(); isb();`.
     6. Inside `kexec_trampoline.S`, execute an ARMv7 L1 D-cache clean/invalidate loop by set/way (`DCCISW`, `dsb`, `isb`) **immediately before** clearing `SCTLR.M|C|I`.
