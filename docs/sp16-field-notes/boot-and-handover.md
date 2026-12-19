# Boot and handover

How 6.12 gets onto the unit, how it gets back to stock, and what the watchdog, the eMMC and U-Boot really do. Labels are explained in the [README](./README.md).

## 1. The path we use

Stock U-Boot (NAND) → stock 3.0.101 kernel and its start script → either stock's own USB-stick hook (`autoexec.bin` on a stick) or, on units with the EMBER16 eMMC launcher installed, a hook added to that start script → a boot menu → `kexec_ram.ko` → 6.12 (RAM only). Back to stock is always a full hardware reset.

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The repo's loader (`loader/build-loader.sh` → `kexec_ram.ko`) works on the unit from the stock kernel. Boot to SSH took about 10 s with the #11-era init, and about 19-22 s with our init (#26), which also mounts the eMMC, shows the splash and does DHCP first. | measured | 2026-12-17/18 |
| **The hook is not part of stock firmware.** It is a one-time change to stock's NAND start script made by the EMBER16 eMMC launcher installer (an earlier install, not part of the 6.12 work; units without it start the menu from a USB stick only, with no counter). The hook keeps a 3-strike counter file (`bootfail` in the eMMC session folder): +1 at boot, back to 0 about 33 s after stock opened the panel. At 3 or more it does nothing and the unit runs stock only until someone resets the file. A reset inside that ~33 s window counts as a strike, so **repeated quick resets during 6.12 tests can lock the menu out**. | code (the hook, read on the unit) | 2026-12-08 |
| The boot menu starts from inside stock's `autoexec.bin` loop mount at `/mnt/iso`. That loop device keeps the eMMC FAT busy, so a launcher that tries to remount `/mnt/emmc` read-only before kexec fails with "cannot make /mnt/emmc read-only". The launcher must unmount `/mnt/iso` and free the loop first. | measured | 2026-12-18 |
| A process with its working directory or an open file on `/mnt/emmc` also blocks the read-only remount and `umount` (seen: a network watcher script, `udhcpc`, `telnetd`, and a runner holding its log open). Kill or move them first, and check that the remount really succeeded. | measured | 2026-12-17 |
| Order matters: a launcher that kills the network and SSH daemon **before** the read-only remount, and then fails the remount, leaves the unit unreachable until a power cycle. Remount first, tear down after. | inferred (code review of an older launcher) | 2026-12-17 |
| Contract 0.2 essentials the init relies on: `sp16_app=<id> sp16_source=emmc\|usb sp16_folder=<session folder> sp16_contract=0.2 sp16_dev=ssh,http` on the 6.12 command line; the app is `<session>/apps/<id>/`; `k612.boots` and `ssh/authorized_keys` sit directly in the session folder; `HOME` is the app's data folder (`data=`, else `data/<id>`, else an existing `<id>-data`); `/run/sp16-next` written by the app becomes `bootmenu.next`. The launcher also passes `panic=10`. | contract text + #26 code | 2026-12-17 |
| Test images must carry a working init. Images built from a `main` that still had the #21 app path hung on the unit (no eMMC mount, no network, the keeper kept feeding the watchdog, power cycle needed). See [#22](https://github.com/labestiaroot/newkernel/issues/22). | measured | 2026-12-17/18 |

## 2. Watchdog (WDOG1) behaviour

| Fact | How we know | Date |
| :--- | :--- | :--- |
| **Stock `reboot -f` freezes the unit.** The screen stays on the last app frame and U-Boot never runs; a power cycle is needed. Busybox `reboot` without `-f` hangs in the rcS stop scripts. Over SSH, stock's `PATH` lacks `/sbin`, so plain `reboot` is "not found". | measured | 2026-12-17 |
| **Stock: a watchdog reset works.** Opening `/dev/watchdog` and never feeding it (for example `setsid sh -c "exec 3>/dev/watchdog; sleep 600"`) resets the unit and it boots back cleanly to stock. About 75 s from opening to the reset. Stock itself runs no watchdog (no process holds `/dev/watchdog`). | measured | 2026-12-17 |
| **A WDOG reset clears SNVS LPGPR** (`0x020CC068`): we wrote `0x5A5A0002`, it read 0 after the WDOG reset. LPGPR also reads 0 after every cold power-on (no coin cell). So LPGPR cannot carry a one-shot flag across the only working software reset. | measured | 2026-12-17 |
| 6.12 `reboot -f` as the **first** restart step took **107-142 s** to get back to stock, instead of about 20 s. Our explanation: `device_shutdown()` runs the `imx2_wdt` shutdown hook, which loads a long (128 s) timeout, and the restart then stalls until that runs out. | measured (the time); inferred (the cause) | 2026-12-17/18 |
| `machine_restart` stops the other CPUs, so a `sysrq b` fallback must not depend on a CPU that `reboot -f` has already stopped. | 6.12 src + inferred | 2026-12-18 |
| Closing the keeper's `/dev/watchdog` without the magic `V` does not stop WDOG1; it runs out at the last loaded timeout (60 s). | 6.12 src (watchdog core) | 2026-12-18 |
| ramoops/pstore did not survive the round trip: after 6.12 → stock → 6.12 the pstore was empty. Stock's `/proc/iomem` lists System RAM up to `0x4FFFFFFF`, so the stock kernel itself may reuse the window; who overwrites it is not established. | measured (empty); stock regs (`/proc/iomem`); inferred (cause) | 2026-12-17/18 |

## 3. The 6.12 restart path that works (#26)

What the init's single `finish()` path does, in order (read from the code in [#26](https://github.com/labestiaroot/newkernel/pull/26)):

1. Stop the app (TERM to its process group, 2 s, then KILL).
2. **Arm a 60 s deadline** in the keeper (`sp16-wdog`, SIGUSR2): from here on, any hang in sync, remount or flush still ends in a reset.
3. Write `bootmenu.next` atomically, append the app's last log lines, `sync`.
4. Remount the FAT volume read-only (`sysrq u` if the remount fails).
5. **Flush the eMMC cache** (`sp16-wdog --flush`: `fsync()` on the block device makes the kernel send FLUSH_CACHE; needed because the next steps skip `device_shutdown()`).
6. Tell the keeper to set a **1 s timeout and stop feeding** (SIGUSR1). If anything raises the timeout again (the `imx2_wdt` shutdown hook), the keeper puts 1 s back.
7. Fallbacks, each 3 s apart: `echo b > /proc/sysrq-trigger`, then `reboot -f`.

| Result | How we know | Date |
| :--- | :--- | :--- |
| **25-39 s from app exit to stock running again, every time**, over many boots (was 107-142 s with `reboot -f` first). | measured | 2026-12-18 |
| One forced `kill -9` of a GPU app took 69 s to return. The cause was not found (probably the 60 s deadline firing after a slow teardown). | measured (single) | 2026-12-18 |
| **The forced-exit hang and its fix.** Once, after `kill -9` of an app that had used the GPU, the unit never came back (no ping for 5+ minutes, power cycle). PID 1 was waiting without a bound for an app thread stuck in the DRM teardown, while the keeper kept feeding WDOG1 from a healthy CPU. Fix (in #26): the deadline is armed as soon as the app's main thread is exiting; the reap is bounded (10 s, stuck threads logged); the keeper runs one heartbeat thread per CPU and stops feeding if any CPU goes silent (`SP16_WDOG_CPU_SILENT`); soft lockup (20 s) and hard lockup (10 s) panic, `PANIC_TIMEOUT=10`. No hang since. | measured | 2026-12-18 |
| The keeper opens `/dev/watchdog` only for `sp16_app=` starts (contract 6.4 step 1: `kexec_ram` armed WDOG1 for 60 s before the jump). Hand launches never open it and the kernel feeds it (`WATCHDOG_HANDLE_BOOT_ENABLED`). | #26 code | 2026-12-18 |
| After a forced exit, stock's network once answered only minutes later (an Ethernet link flap after the reset). The unit itself was up. | measured (once) | 2026-12-18 |

## 4. The eMMC

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The eMMC is a 7.28 GiB part on USDHC3 (Linux `mmc0` on stock), "high speed DDR". The FAT partition starts at LBA 16; LBAs 1-15 are zero; `mmcblk0boot0/1` are 8 MiB each and erased. | stock regs (`/proc`, `/sys`) | 2026-12-17 |
| A 512-byte marker written at LBA 8 (between the MBR and the FAT) survives a WDOG reset and a power cycle, and leaves the FAT boot sector intact. This was the replacement idea for the dead LPGPR one-shot. It is **not used**: the group decided on no NAND/U-Boot changes, and writing raw eMMC breaks the repo's ZERO-FLASH rule. | measured | 2026-12-17 |
| Stock's USB mass-storage mode exports the **whole** `/dev/mmcblk0` to a host computer, so a host can rewrite LBA 0-15. | stock regs (gadget script on the unit) | 2026-12-17 |
| **FAT damage after unclean resets.** After several watchdog resets and power cycles in one day, the FAT volume mounted read-only with "clusters badly computed". `fsck.fat -n` on a full image found only two log files that had been open for writing across the resets, plus the free-cluster count. Repaired on the unit with a static `fsck.fat`; clean afterwards. | measured | 2026-12-17 |
| fsck lessons: take a full image first; kill everything with a cwd or open file on the volume; **check that `umount` really succeeded** before running fsck (we once ran it on the read-only-mounted volume); before any forced reset, stop the app and the menu runner and `sync`. | measured | 2026-12-17 |

## 5. U-Boot and NAND (hands off)

The group decision (2026-12-17) is **no NAND and no U-Boot changes**: stock U-Boot and stock kernel boot as shipped, and 6.12 is always reached by kexec. These facts are here so nobody repeats the investigation.

| Fact | How we know | Date |
| :--- | :--- | :--- |
| The U-Boot on NAND is 2009.08 (a 2016 build), not the newer U-Boot inside the update file. It has `source`, `run`, `itest`, `mw`, `nand`, `mmc`, `fatload`, but no hush `if`/`test`, no `usb`, `bootz` or `fdt`. It arms no watchdog and cannot read the panel buttons. | stock regs (`fw_printenv`, `/proc/mtd`) + static | 2026-12-17 |
| Its code runs low in DDR (around `0x17800000`), not at `0x4FF00000`. So "U-Boot relocates over `0x4FF00000` on a warm reset" is not supported by the binary; see [`corrections.md`](./corrections.md). | static | 2026-12-17 |
| The environment is one 128 KiB block in `mtd2` with a CRC and no redundant copy; `bootcmd` is `run bootcmd_nand`, two identical 10 MiB kernel banks. NAND `mtd8` (`reserve2`, 20 MiB) is erased and unused. | stock regs | 2026-12-17 |
| No HAB keys are fused, so the ROM's serial download mode would accept unsigned images. Whether that mode can be reached on the board is unknown. | stock regs (fuses) | 2026-12-17 |
| A direct U-Boot boot of 6.12 would not inherit stock's LDO-bypass setup, clocks or display state; who sets the PMIC LDO-bypass voltages in that case is open (brownout risk). One more reason it is parked. | inferred | 2026-12-17 |

## 6. Update-file read limits (stock side)

| Fact | How we know | Date |
| :--- | :--- | :--- |
| Stock's initramfs copies the rootfs archives and `pdj.tar.gz` out of NAND with **fixed lengths** equal to the stock file sizes (for example `rootfs2` 2,422,834 bytes, `pdj` 4,561,658 bytes). Anything packed past those lengths is silently cut off, and tar stops early. An over-long `pdj` loses its last members, which include the application start script. The emulator does not show this. | measured (missing files on a unit) + stock initramfs script | 2026-10-27 |
