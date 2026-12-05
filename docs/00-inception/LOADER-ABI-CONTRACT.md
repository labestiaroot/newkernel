# `projects/newkernel` — Loader & Kernel Handoff ABI Contract (`LOADER-ABI-CONTRACT`)

> **Status:** `Sealed (Wave 0 — Contract-First)`  
> **Version:** `1.0.0`  
> **Authority:** `chief-architect` (Tier 1)  
> **Governing ADRs:** [`ADR-001`](./ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`ADR-002`](./ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md) · [`ADR-003`](./ADR-003-monorepo-pinned-refs-and-sod-boundaries.md)  
> **HAL Reference:** `projects/sp16-hal/include/sp16_hal/sp16_hal_storage.h` (`sp16_kexec_preflight`)

This document is the binding **Contract-First ABI specification** between `bootmenu-app/launch-kernel.sh`, `loader/kexec_ram.ko`, `stub/` (ARMv7 1:1 MMU-off trampoline), `kernel/` (Mainline `6.12 LTS` + `imx6q-toraiz-sp16.dtb`), `stock-kbuild/` (`Module.symvers` extractor), and `tests/`. Any error condition MUST abort cleanly before mutating storage or branching into unverified memory.

---

## 1. `launch-kernel.sh` and `sp16_kexec_preflight` Preflight Snapshot & Exit Codes

### 1.1 Mandatory Preflight Snapshot (`sp16_kexec_preflight_snapshot_t`)
Before issuing `insmod kexec_ram.ko` or writing `/proc/kexec_ram/boot`, `launch-kernel.sh` (and any C helper linking `libsp16_hal.a`) MUST satisfy every predicate in `sp16_kexec_preflight()` (`SP16_HAL_OK = 0`; failure returns `SP16_HAL_ERR_KEXEC_PREFLIGHT = -19`):

| Field | Required Value / Condition | Hardware / OS Rationale |
| :--- | :--- | :--- |
| `bootmenu_unit` | `"sp16"` (exact match) | Prevents running SP-16 memory/panel/clock sequences on `djs1000`. |
| `kernel_vermagic` | `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"` | Stock kernel enforces `CONFIG_MODVERSIONS=y` and disables `MODULE_FORCE_LOAD`. |
| `log_run_detached_to_console` | `true` (`exec >/dev/console 2>&1`) | Prevents open log FDs on `/media/*` or `/mnt/*` from blocking `MS_REMOUNT \| MS_RDONLY`. |
| `log_run_path` | Must NOT start with `/media/` or `/mnt/` | Guarantees storage unmount/remount-ro cannot return `EBUSY`. |
| `storage_remounted_ro` | `true` (`sync()` + `MS_REMOUNT \| MS_RDONLY` on `/mnt/emmc` and USB stick) | Prevents FAT32 cluster chain corruption (`EROFS`) on reset/power loss. |
| `daemons_stopped` | `true` (`EP085_Main_R` via `SIGTERM`, `bootmenu`, `dropbear`, `Xfbdev`, `udevd`) | Quiesces DMA/GPU/X11/udev before module handoff; avoids `SIGSEGV` -> `mtd12` dump. |
| `cpus_1_to_3_offline` | `true` (`cpu_down(1..3)` / `/sys/devices/system/cpu/cpu{1..3}/online = 0`) | Only `CPU0` may enter the 1:1 MMU-off trampoline (`num_online_cpus() == 1`). |
| `dma_quiesced` | `true` (`TX[102]=1` HardMute, `SDMA`/`FEC`/`ECSPI`/`uSDHC` idle) | Prevents in-flight bus master writes corrupting staged kernel DDR3 pages. |
| `l2_outer_disabled` | `true` (`outer_flush_all()` + `outer_disable()` on `PL310`) | ARM `zImage` decompression requires `PL310` L2 clean and disabled on entry. |

### 1.2 `launch-kernel.sh` Deterministic Exit Code Table
BusyBox `ash` (`1.20.2`) launcher script MUST use explicit POSIX `case` literals and return these exact exit codes on abort (or `0` in `--preflight-only` / successful completion):

| Exit Code | Symbol | Trigger Condition | Disk / Hardware State Guarantee |
| :---: | :--- | :--- | :--- |
| **`0`** | `EXIT_OK` | Preflight passed (and `--preflight-only` completed, or `kexec` staged cleanly). | No unintended mounts altered; RAM staging clean. |
| **`1`** | `EXIT_UNIT_GUARD` | `BOOTMENU_UNIT != "sp16"`, unsupported SoC/kernel `uname -r`, or `H-05`/`ZERO-FLASH` guard tripped. | **0** modules loaded, **0** daemons killed, **0** files touched. |
| **`2`** | `EXIT_MISSING_PAYLOAD` | Missing `zImage-dtb`, `kexec_ram.ko`, or SHA-256 mismatch (`openssl dgst -sha256`, never `sha256sum`). | **0** modules loaded, storage remains untouched. |
| **`3`** | `EXIT_RO_REMOUNT_FAIL` | `sync` or `mount -o remount,ro` failed on `/mnt/emmc` or USB stick (e.g. lingering `LOG_RUN` FD). | Aborts BEFORE `insmod` / `cpu_down`; restores console/exit cleanly. |
| **`4`** | `EXIT_INSMOD_OR_STAGE_FAIL` | `insmod kexec_ram.ko` failed (`vermagic`/CRC mismatch) or `/proc/kexec_ram/*` write returned error. | Aborts BEFORE IRQ disable / jump; unwinds safely back to `bootmenu` or shell. |

---

## 2. `kexec_ram.ko` Dual ABI (`L1` Module Params & `L2` `/proc/kexec_ram/*`)

### 2.1 Level 1 (`L1`) Module Parameter ABI
For single-shot invocation (`insmod kexec_ram.ko image_path=...`):

| Parameter | Type | Default | Constraints & Validation |
| :--- | :--- | :--- | :--- |
| `image_path` | `charp` | `""` (empty -> enter L2 `/proc` staging mode) | Absolute path inside `tmpfs` (e.g. `/dev/sp16-ram/zImage-dtb`); forbidden under `/dev/mtd*`, `/dev/mmcblk0*`. |
| `cmdline` | `charp` | `""` | Max `1024` bytes (`CONFIG_CMDLINE` limit); NUL-terminated ASCII; injected into FDT `/chosen/bootargs` or ATAG `ATAG_CMDLINE`. |
| `load_addr` | `ulong` | `0x12000000` | Physical DDR3 address; 4-byte aligned; strictly within `0x10008000..0x4BEFFFFF`; MUST NOT overlap `0x4FF00000..0x4FFFFFFF` (`ramoops`). |
| `atags_addr` | `ulong` | `0x00000000` | `0` for appended DTB (`r1 = 0xFFFFFFFF`, `r2 = 0`); or `0x10000100` for legacy ATAGS / physical DTB address. |

### 2.2 Level 2 (`L2`) `/proc/kexec_ram/` Staging ABI
Created on `insmod kexec_ram.ko` (when `image_path` is empty, or always exposed for inspection prior to boot):

| Node | Mode | Direction | Payload & Validation Contract |
| :--- | :---: | :---: | :--- |
| `/proc/kexec_ram/image` | `0200` | Write-Only | Binary `zImage` or `zImage+DTB`; max size `32 MiB` (`33,554,432 B`); minimum `64 B`; checks ARM `zImage` magic `0x016F2818` at offset `0x24`. |
| `/proc/kexec_ram/dtb` | `0200` | Write-Only | Optional standalone `.dtb`; max size `2 MiB` (`2,097,152 B`); MUST start with big-endian FDT magic `0xD00DFEED`. |
| `/proc/kexec_ram/initrd` | `0200` | Write-Only | Optional external initramfs (`cpio.gz`/`cpio.xz`); max size `32 MiB`; patches FDT `/chosen/linux,initrd-{start,end}` if staged. |
| `/proc/kexec_ram/cmdline` | `0200` | Write-Only | ASCII kernel command line; trailing `\n` stripped; max `1024` bytes including NUL terminator. |
| `/proc/kexec_ram/boot` | `0200` | Write-Only | Accepts `"1"` / `"1\n"` / `"BOOT"` / `"BOOT\n"`; verifies preconditions (`CPU1..3` offline, valid `image`, non-overlapping `load_addr`) and executes quiesce + trampoline jump. |
| `/proc/kexec_ram/status` | `0444` | Read-Only | Emits key=value diagnostics (`state=idle\|staged\|ready`, `image_bytes=...`, `dtb_bytes=...`, `initrd_bytes=...`, `load_addr=0x...`, `online_cpus=...`, `fb0_smem_start=0x...`). |

### 2.3 Kernel Errno Return Matrix
All rejected writes to `/proc/kexec_ram/*` or invalid `L1` parameters MUST leave internal staging state and physical memory uncorrupted and return exact POSIX/Linux errnos:

| Kernel Errno | Numeric | Trigger Conditions |
| :--- | :---: | :--- |
| **`-EINVAL`** | `-22` | `load_addr` unaligned or outside safe DDR3 window (`0x10008000..0x4BEFFFFF`); overlaps `0x4FF00000` `ramoops`; `image` missing ARM `zImage` magic `0x016F2818` or `> 32 MiB`; `dtb` missing `0xD00DFEED` or `> 2 MiB`; `cmdline > 1024 B`; unrecognized trigger string in `boot`. |
| **`-ENOENT`** | `-2` | `image_path` in `L1` mode cannot be opened via `filp_open()`, or `boot` triggered when `image_bytes == 0`. |
| **`-ENOMEM`** | `-12` | `alloc_page()` / `kmalloc()` / `dma_alloc_coherent()` fails for staging scatterlist or 1:1 identity trampoline page. |
| **`-EFAULT`** | `-14` | `copy_from_user()` fails on partial or invalid userspace pointer. |
| **`-EBUSY`** | `-16` | `num_online_cpus() > 1` (`cpu_down(1..3)` incomplete) at `boot` trigger, concurrent `/proc/kexec_ram/*` write lock held, or `rmmod` attempted mid-transition. |

---

## 3. ARMv7 1:1 MMU-Off Trampoline Register ABI & Physical DDR3 Map

### 3.1 CPU Entry State (`zImage` Handoff Contract)
Upon branching from `stub/` to `load_addr` (`zImage`), CPU0 MUST satisfy the ARM Linux EABI boot contract:

| Register / Flag | Value (Appended / External DTB) | Value (Legacy ATAG Loopback) | Requirement |
| :--- | :--- | :--- | :--- |
| **`r0`** | `0x00000000` | `0x00000000` | Mandatory zero per ARM boot ABI. |
| **`r1`** | `0xFFFFFFFF` (`~0UL`) | `0x00000F8C` (`3980`) | `~0` selects DT boot; `0x0F8C` = `MACH_TYPE_MX6Q_SABRESD`. |
| **`r2`** | `0x00000000` (appended DTB) or `phys_dtb` | `0x10000100` (`bi_boot_params`) | Physical address of FDT (`0xD00DFEED`) or ATAGS (`0` when appended). |
| **`CPSR`** | `0x000000D3` (`SVC`, `I=1`, `F=1`) | `0x000000D3` | ARM state (`T=0`), IRQ & FIQ masked, Supervisor mode. |
| **`SCTLR`** | `M=0`, `C=0`, `I=0` (`0x1005` cleared) | `M=0`, `C=0`, `I=0` | MMU disabled, L1 D-cache disabled, L1 I-cache disabled. |
| **`PL310` L2** | Flushed & Disabled | Flushed & Disabled | `outer_flush_all()` + `outer_disable()` completed prior to jump. |

### 3.2 Mandatory MMU/Cache/Stub Teardown Sequence
1. Verify `num_online_cpus() == 1` (`cpu_down(1..3)` completed prior to IRQ disable).
2. Disable GIC distributor/CPU interfaces for active peripherals, `local_irq_disable()`, `local_fiq_disable()`.
3. Flush L1 caches (`flush_cache_all()`, `dsb()`).
4. Flush and disable ARM `PL310` L2 cache (`outer_flush_all()`, `outer_disable()`, `dsb()`).
5. Install 1:1 identity mapping (`VA == PA`) covering the `4 KiB` trampoline physical page, source staging pages, and destination `[load_addr .. load_addr + image_size)`.
6. Invalidate unified TLB (`TLBIALL`) and branch predictor (`BPIALL`), `dsb`, `isb`, and branch to the physical address of `stub/` trampoline.
7. Inside `stub/` (position-independent ARMv7 assembly, zero stack/DDR heap reliance):
   - Read `SCTLR` (`mrc p15, 0, r4, c1, c0, 0`), clear bits `0` (`M`), `2` (`C`), `12` (`I`) (`bic r4, r4, #0x1005`), write `SCTLR` (`mcr p15, 0, r4, c1, c0, 0`), execute `isb`.
   - Execute `ICIALLU`, `TLBIALL`, `BPIALL`, `dsb`, `isb`.
   - Copy staged chunks from descriptor table (`{phys_src, phys_dst, word_count}`) to `load_addr` (`0x12000000`).
   - Execute `dsb`, `isb`, load `r0`, `r1`, `r2`, and jump (`bx r3` / `mov pc, r3`) to `load_addr`.

### 3.3 Physical DDR3 Memory Map (`1 GiB`: `0x10000000..0x4FFFFFFF`)

| Physical Range | Size | Purpose & Invariants |
| :--- | :---: | :--- |
| `0x10000000 .. 0x100000FF` | `256 B` | U-Boot `splashimage` base / vector scratch. |
| `0x10000100 .. 0x10003FFF` | `~16 KiB` | U-Boot `bi_boot_params` (`ATAGS`) region. |
| `0x10007FC0 .. 0x10007FFF` | `64 B` | U-Boot `mkimage` header (`0x27051956`, `loadaddr=0x10007fc0`). |
| `0x10008000 .. 0x11FFFFFF` | `32 MiB` | Stock `zImage` entry (`0x10008000`) & kernel decompressed image space. |
| `0x12000000 .. 0x15FFFFFF` | `64 MiB` | **Default `kexec_ram` staging target (`load_addr = 0x12000000`)** for `zImage-dtb`. |
| `0x16000000 .. 0x160FFFFF` | `1 MiB` | Reserved trampoline/descriptor physical landing zone (`4 KiB` active page, non-overlapping). |
| `0x4FF00000 .. 0x4FFFFFFF` | `1 MiB` | **DDR3 upper-RAM `ramoops` / `pstore` retention ring** (strictly off-limits to `load_addr`). |

---

## 4. `/dev/fb0` `800x480` RGB565 Postcode Diagnostics Contract

- **Framebuffer Geometry:** `/dev/fb0` (`DISP3 BG`), `xres = 800`, `yres = 480`, `bits_per_pixel = 16` (`RGB565`), `line_length (stride) = 1600` bytes, `smem_len = 768,000` bytes (`480 * 1600`).
- **Address Handoff:** `kexec_ram.ko` (or `launch-kernel.sh`) queries `FBIOGET_FSCREENINFO` (`smem_start`) before stopping `Xfbdev` / `bootmenu`, resets `xoffset = 0, yoffset = 0` (`FBIOPAN_DISPLAY`), and passes `sp16_fb_paddr=0x18800000` (using the queried `smem_start` hexadecimal value) in kernel `cmdline` (or preserves `IPUv3` `DISP3 BG` scanout base) so early `6.12` postcode writers paint directly into the active scanout buffer.

| Band | Row Range (`y`) | Byte Offset Range (`smem_start + ...`) | Stage | RGB565 Hex | Colour |
| :---: | :---: | :---: | :--- | :---: | :--- |
| **`0`** | `0 .. 79` | `0x00000 .. 0x1F3FF` | Pre-handoff / `kexec_ram.ko` quiesce | `0xFC00` | Amber |
| **`1`** | `80 .. 159` | `0x1F400 .. 0x3E7FF` | ARM `zImage` decompressor (`decompress_kernel`) | `0x07FF` | Cyan |
| **`2`** | `160 .. 239` | `0x3E800 .. 0x5DBFF` | Kernel `stext` / Early MMU bring-up | `0x001F` | Blue |
| **`3`** | `240 .. 319` | `0x5DC00 .. 0x7CFFF` | `setup_arch` / Device Tree parse | `0xF81F` | Magenta |
| **`4`** | `320 .. 399` | `0x7D000 .. 0x9C3FF` | `initramfs` `/init` userspace start | `0xFFE0` | Yellow |
| **`5`** | `400 .. 479` | `0x9C400 .. 0xBB7FF` | `eth0` (`LAN8720A`) + Dropbear SSH ready | `0x07E0` | Green |
| **`ERR`** | `400 .. 479` | `0x9C400 .. 0xBB7FF` | Panic / Fatal boot fault override | `0xF800` | Red |

---

## 5. `Module.symvers` Extractor Formats (`Module.symvers` & JSON Manifest)

### 5.1 Kbuild `Module.symvers` Line Format
Each line extracted from stock `uImage` (`vmlinux` `__kcrctab` + `__ksymtab`) MUST conform strictly to Linux `3.0.101` `modpost` 4-column tab-delimited grammar:
```text
0x1234abcd	symbol_name	vmlinux	EXPORT_SYMBOL
```
(Tab-separated fields: lowercase 8-digit hex CRC with `0x` prefix, symbol identifier, `vmlinux`, and `EXPORT_SYMBOL` or `EXPORT_SYMBOL_GPL`.)

### 5.2 Extractor Audit Manifest (`symvers-manifest.json` Schema)
```json
{
  "schemaVersion": "1.0.0",
  "vermagic": "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7",
  "sourceUImageSha256": "0000000000000000000000000000000000000000000000000000000000000000",
  "architecture": "ARMv7",
  "pageOffset": "0x80000000",
  "symbolCount": 0,
  "verifiedStockModules": [
    {
      "filename": "snd-din-midi.ko",
      "sha256": "0000000000000000000000000000000000000000000000000000000000000000",
      "vermagic": "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7",
      "matchedSymbols": 0,
      "missingSymbols": 0,
      "crcMismatches": 0
    }
  ],
  "symbols": [
    {
      "name": "printk",
      "crcHex": "0x00000000",
      "exportType": "EXPORT_SYMBOL",
      "vmlinuxOffset": "0x00000000"
    }
  ]
}
```
> **Binding Gate:** `stock-kbuild` MUST fail with non-zero exit status if `verifiedStockModules` has fewer than `15` stock `.ko` files (when `--verify-stock-ko` is supplied) or if `crcMismatches > 0` or `missingSymbols > 0`.
