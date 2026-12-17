# `loader/` — Out-of-Tree `kexec_ram.ko` Agent Rules

> **Scope:** `projects/newkernel/loader/` (`coreDirs` production kernel module targeting stock `Linux 3.0.101-2790-gc248ed7`).

## 1. SoD & Contract Boundaries
- **SoD (INV-13):** NEVER create or modify files in `tests/`. Report contract ambiguities to `chief-architect`.
- **Binding ABI:** Implement `L1` module parameters (`image_path`, `cmdline`, `load_addr`, `atags_addr`) and `L2` `/proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status}` strictly per [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md).
- **Deterministic Errnos:** Reject invalid inputs cleanly BEFORE mutating staging buffers (`-EINVAL`, `-ENOENT`, `-ENOMEM`, `-EFAULT`, `-EBUSY`).

## 2. Stock `3.0.101` Kernel & `vermagic` Constraints
- **Exact `vermagic`:** Must match `"3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7"` (`CONFIG_MODVERSIONS=y`, `# CONFIG_MODULE_FORCE_LOAD is not set`).
- **Symvers Dependency:** Link exclusively against CRCs extracted by `stock-kbuild/` (`__kcrctab` verified against all `15` stock `.ko` files).
- **`VMSPLIT_2G` (`PAGE_OFFSET=0x80000000`):** Never hardcode `0xC0000000` kernel virtual addresses; use proper `virt_to_phys()` / `phys_to_virt()` / `ioremap()` helpers.

## 3. Mandatory Pre-Jump Quiesce & Physical Limits
- **Preflight Enforcement:** Refuse boot unless `num_online_cpus() == 1` (`cpu_down(1..3)` completed), `$LOG_RUN` is detached from `/media/` and `/mnt/`, storage is RO, and `load_addr` is 4-byte aligned within `0x10008000..0x4BEFFFFF` without overlapping `0x4FF00000..0x4FFFFFFF` (`ramoops`).
- **Cache & Interrupt Teardown:** Execute `local_irq_disable()`, `local_fiq_disable()`, `flush_cache_all()`, `outer_flush_all()`, and `outer_disable()` (`PL310`) before branching to the 1:1 identity-mapped `stub/` trampoline.
- **Safety Gate:** Run `sp16_safety_preflight` on all C sources; never reference `/dev/mtd*`, `/dev/mmcblk0*`, or `/sys/class/backlight/backlight*`.

## Studio v0.5.2 Reference
- **Atlas & Config:** Consult [`docs/atlas/INDEX.md`](../docs/atlas/INDEX.md) and [`craftsman.config.json`](../craftsman.config.json) (`v0.5.2`) before structural changes.
- **2-Pass SoD:** Run `opencode-qa-offload.js --model auto-free` (`--mode plan`, then `--mode build` after WIP commit) without crossing into `tests/`.
