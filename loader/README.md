# `loader/` — Volatile RAM Kexec Kernel Module (`kexec_ram.ko`)

> **Governance:** `coreDirs` (Production) · [`ADR-001`](../docs/00-inception/ADR-001-strategy-a-zero-flash-ram-kexec.md) · [`LOADER-ABI-CONTRACT.md`](../docs/00-inception/LOADER-ABI-CONTRACT.md) · [`AGENTS.md`](./AGENTS.md)

## Charter & Scope
Implements the out-of-tree Linux `3.0.101-2790-gc248ed7` kernel module `kexec_ram.ko` that enables Strategy A non-destructive volatile DDR3 kernel replacement when `CONFIG_KEXEC` is disabled in the stock TORAIZ SP-16 kernel.

## Responsibilities
- **Exact ABI & `vermagic` Compliance:** Built against `stock-kbuild/` extracted `Module.symvers` (`__kcrctab`) so `insmod` succeeds with `vermagic` `3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7` without `MODULE_FORCE_LOAD`.
- **Dual Staging Interface:**
  - `L1` module parameters: `image_path`, `cmdline`, `load_addr` (default `0x12000000`), `atags_addr`.
  - `L2` `/proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status}` interface with strict bounds/magic checks (`0x016F2818`, `0xD00DFEED`) and deterministic errnos (`-EINVAL`, `-ENOENT`, `-ENOMEM`, `-EFAULT`, `-EBUSY`).
- **Pre-Jump Hardware Quiesce:** Enforce `num_online_cpus() == 1` (`cpu_down(1..3)`), `local_irq_disable()` / `local_fiq_disable()`, L1 cache flush (`flush_cache_all()`), ARM `PL310` outer cache flush + disable (`outer_flush_all()`, `outer_disable()`), and 1:1 identity page-table setup before branching to `stub/`.
- **Non-Negotiable Boundaries:** Respect `VMSPLIT_2G` (`PAGE_OFFSET=0x80000000`), protect `0x4FF00000..0x4FFFFFFF` (`ramoops`), never touch `MTD`/`eMMC`/`/dev/gpiodrv` read paths, and never edit `tests/`.
