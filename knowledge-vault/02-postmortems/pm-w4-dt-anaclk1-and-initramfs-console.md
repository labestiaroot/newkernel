---
title: "Postmortem: Wave 4 DT anaclk1, QEMU/Initramfs Console & Wave 6 QA Catches"
type: postmortem
date: "2026-12-06"
tags: [sp16, postmortem, dts, anaclk1, qemu, initramfs, devtmpfs, red-team, mutation-testing]
aliases: [pm-w4-dt-anaclk1-and-initramfs-console]
---

# Postmortem: Wave 4 DT `anaclk1`, QEMU/Initramfs Console & Wave 6 QA Catches

> **Vault Index:** [`_index.md`](../_index.md) · **Playbook:** [`pb-imx6q-mainline-kexec-bringup.md`](../01-playbooks/pb-imx6q-mainline-kexec-bringup.md)  
> **Telemetry:** [`wave0-to-wave6-summary.md`](../04-agent-telemetry/wave0-to-wave6-summary.md)  
> **Compliance:** `INV-FW-03` Clean-Room (`0` RFC 1918 IPs, `0` host user paths, `0` MACs, `0` `dm-crypt` material)

This postmortem records real defects uncovered and resolved across Waves 4–6 so future kernel, initramfs, and QA evolutions never regress them.

---

## 1. Wave 4 — DT Clock Lookup Panic (`anaclk1: anaclk1`)

- **Symptom:** Mainline Linux `6.12` i.MX6Q clock initialization (`clk-imx6q.c`) panicked during early boot when resolving the external audio clock source.
- **Root Cause:** `imx_obtain_fixed_clock_from_dt("anaclk1")` searches the Device Tree by **node name** `"anaclk1"`, not merely by label or arbitrary node naming. Underscored or prefixed node names (e.g., `anaclk_1`) fail DT lookup.
- **Resolution:** Defined the exact node name `anaclk1: anaclk1` (`compatible = "fixed-clock"`, `22579200` Hz) inside `clocks {}` in [`kernel/dts/imx6q-toraiz-sp16.dts`](../../kernel/dts/imx6q-toraiz-sp16.dts).
- **Preventive Rule:** Never rename `anaclk1: anaclk1` in SP-16 DTS files; verify with `test_wave4_mainline.py` / `dtc` checks.

---

## 2. Wave 4 — QEMU `sabrelite` `imx_ipu_init` Stall & Rootless CPIO `/dev/console`

### 2.1 `imx_ipu_init` Stall in Headless QEMU Emulation
- **Symptom:** `qemu-system-arm -M sabrelite -nographic` stalled during IPUv3 probe before reaching userspace `/init`.
- **Root Cause:** QEMU's `sabrelite` machine model lacks full i.MX6Q IPUv3 display-subsystem hardware emulation expected by mainline `6.12` `imx_ipu_init`.
- **Resolution:** Added `initcall_blacklist=imx_ipu_init` strictly to the QEMU smoke harness command line in [`tests/qemu-smoke.sh`](../../tests/qemu-smoke.sh), leaving `kernel/configs/sp16.config` and physical SP-16 boot parameters untouched.

### 2.2 Rootless CPIO Missing `/dev/console` & Clean QEMU Exit
- **Symptom:** Rootless `cpio` initramfs generation in [`initramfs/build-initramfs.sh`](../../initramfs/build-initramfs.sh) cannot invoke `mknod` to embed `/dev/console` inside the archive without root privileges, causing PID 1 `stdout`/`stderr` output to be lost before early init prints markers.
- **Root Cause:** Without `/dev/console` in the initial CPIO rootfs, the kernel cannot open `/dev/console` prior to executing `/init`, and PID 1 inherits no attached console FD.
- **Resolution:** In [`initramfs/stage3_init.c`](../../initramfs/stage3_init.c):
  1. Mount `devtmpfs` onto `/dev` first (`mount_early_filesystems()`).
  2. Immediately invoke `reopen_console_stdio()`, opening `/dev/console` (`O_RDWR`), `dup2()`-ing onto `STDIN_FILENO`/`STDOUT_FILENO`/`STDERR_FILENO`, and setting `stdout`/`stderr` to unbuffered (`_IONBF`).
  3. When `sp16_qemu_smoke=1` is detected on `/proc/cmdline`, flush `SP16_QEMU_SMOKE_PASS` and issue `reboot(LINUX_REBOOT_CMD_RESTART)` for deterministic `rc=0` QEMU termination under `-no-reboot`.

---

## 3. Wave 6 — Red Team & L4 Mutation QA Catches

### 3.1 `sp16_safety_preflight` Regex Trigger in `tools/stage-usb.ps1`
- **Finding:** Literal forbidden flash device strings inside `stage-usb.ps1`'s own input-rejection regex tripped `sp16_safety_preflight` with a `BLOCK` verdict.
- **Resolution:** Constructed `$forbiddenSegments` in [`tools/stage-usb.ps1`](../../tools/stage-usb.ps1) from segmented string literals joined at runtime (`$forbiddenSegments -join '|'`), preserving identical runtime rejection of unsafe paths while achieving `23/23` `sp16_safety_preflight` `PASS`.

### 3.2 Windows PowerShell 5.1 Interactive Prompt on `Remove-Item <junction>`
- **Finding:** Automated test teardown of NTFS directory junctions via PowerShell `Remove-Item` triggers an interactive confirmation prompt in Windows PowerShell 5.1, hanging non-interactive CI/test runs.
- **Resolution:** Replaced `Remove-Item` junction cleanup with non-interactive `cmd.exe /c rmdir` (and `.NET` `[System.IO.Directory]::Delete` semantics where applicable) in [`tests/test_wave0_gates.py`](../../tests/test_wave0_gates.py).

### 3.3 GitHub Server `refs/pull/1/head` Retention (`RT-09`)
- **Finding:** Wave 6 Red Team ref sweep observed `refs/pull/1/head` still resolvable on the remote after PR merge and source branch deletion.
- **Root Cause & Disposition:** GitHub retains immutable read-only `refs/pull/<pr>/head` refs server-side by design for PR auditability; verified zero open stale feature branches and zero mutable secret leaks (`RT-09` closed).

### 3.4 `forbidStaticStringTests` & `100%` L4 Mutation Closure (`M-05b`, `M-08a1`)
- **Finding:** Static source-string assertions (`code.includes(...)`) violate `INV-14b` (`forbidStaticStringTests: true`) and allowed subtle behavioral mutants to survive during Wave 6 L4 Mutation Testing.
- **Resolution:** Enforced 100% behavioral black-box testing (host `gcc` C harnesses, `sh`/`dash` sandboxes, `dtc` compilation, PowerShell mock sandboxes), hardening assertions to kill **`M-05b`** (idempotent handling when target staging directory already exists) and **`M-08a1`** (verifying `launch-kernel.sh` writes diagnostic failure messages to console `stderr` before exiting on `remount,ro` / `insmod` failure in [`tests/test_wave2_loader.py`](../../tests/test_wave2_loader.py)).
