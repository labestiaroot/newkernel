# Contributing to `newkernel`

Thank you for helping develop `newkernel` (**Strategy A: Zero-Flash Volatile Mainline Linux `6.12 LTS` for Pioneer DJ TORAIZ SP-16**, `GPL-2.0-only`). Every contribution MUST uphold the hardware survival, clean-room, Separation of Duties (`SoD`), and forensic QA invariants defined in [`AGENTS.md`](AGENTS.md), [`craftsman.config.json`](craftsman.config.json), and [`docs/00-inception/THREAT-MODEL.md`](docs/00-inception/THREAT-MODEL.md).

---

## 1. Non-Negotiable Core Principles

1. **Zero-Flash Storage Immunity (`INV-NK-01`):**
   - Never open for writing, erase, format, or flash `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0`, or `/dev/ttymxc1`.
   - All payloads execute from volatile DDR3 (`tmpfs` / `kexec_ram.ko`) and removable FAT32 USB media (`BOOTMENU_STICK`).
2. **Clean-Room Hygiene (`INV-FW-03`):**
   - **Never** commit official firmware images (`.UPD`, extracted `uImage`, `.ko` binaries), `dm-crypt` key filenames or key bytes, literal RFC 1918 IPv4 addresses (use `${SP16_IP}` or RFC 5737 `192.0.2.x` / link-local `169.254.16.16`), real hardware MAC addresses (use `XX:XX:XX:XX:XX:XX`), OCOTP serials, or local host absolute paths (use `${WORKSPACE_ROOT}`).
   - **Never** vendor upstream Linux, BusyBox, or Dropbear source trees (`INV-NK-09`); pin upstream versions/hashes in lockfiles (`stock-kbuild/upstream-ref.lock.json`, `kernel/upstream-ref.lock.json`) and ship patches/configs only.
3. **Strict Separation of Duties (`SoD`, `INV-NK-10`):**
   - Production code lives in `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/`, and `toolchain/` ([`.agents/rules/loader-kernel-safety.md`](.agents/rules/loader-kernel-safety.md)).
   - Verification suites live exclusively in `tests/` ([`.agents/rules/tests-forensic-sod.md`](.agents/rules/tests-forensic-sod.md)).
   - Never use static source-string tests (`fs.readFileSync`, `cat`, `grep` matching source code) in `tests/` (`forbidStaticStringTests: true`); tests must compile/execute real C, POSIX shell, PowerShell, or Python code against synthetic fixtures.

---

## 2. Hardware Survival Guardrails (`sp16_safety_preflight`)

Any C, C++, assembly, or POSIX shell code targeting the SP-16 MUST pass `sp16_safety_preflight` (`0` `BLOCK` findings) and obey these lethal-trap rules:

| Trap / Invariant | Lethal / Breaking Behavior | Mandatory Rule |
| :--- | :--- | :--- |
| **`H-05` (`/dev/gpiodrv`)** | `read()` on `/dev/gpiodrv` calls `gpio_direction_input()`; reading pin `93` (`SABRESD_POWER_OFF`) cuts `12 V` power instantly; pin `159` returns `-EFAULT`. | Open `/dev/gpiodrv` strictly `O_WRONLY \| O_CLOEXEC`, never `read()` pins `{5, 93, 126, 133, 134, 159}`; use `/sys/kernel/debug/gpio` or `libgpiod` v2 (`/dev/gpiochip*` in Mainline `6.12`). |
| **`ERR-11` (`GPIO5_IO05`)** | Pin `133` (`SEL_xDSF/THRU`) selects where the analog filter sits: `1` = in the `MAIN` analog path (`AK4458` -> filter -> `MAIN`), `0` = on the send/return loop with `MAIN` direct. Stock `EP085` writes `1` only in filter `MASTER` + `ACTIVE`. | Boot level `0`: DTS `dsf-thru-init` (`output-low` + `pioneer,release-after-init`, patch `0007`) sets it at `gpio5` probe and releases the line; only the audio application drives it afterwards, as an output (`gpio-cdev` line `SEL_xDSF_THRU`). `LMT_xOFF_ON` (pin `134`) is handled the same way, boot level `0` (limiter off). |
| **`ERR-12` (`mlockall` + `galcore`)** | `mlockall(MCL_FUTURE)` causes kernel `BUG_ON` and `mmap_sem` deadlock with Vivante `galcore`. | Use `mlockall(MCL_CURRENT)` only; Mainline `6.12` uses open `etnaviv` (zero `galcore`). |
| **`INV-MS-BL` (Backlight)** | Writing `/sys/class/backlight/backlight*` on stock `3.0.101` triggers `do_DataAbort` Kernel Oops; `0x40047000UL` collides between `/dev/backlight` (`156:0`) and `/dev/din_midi` (`155:0`). | Never touch `/sys/class/backlight/backlight*` on `3.0.101`; verify `fstat()` `major:minor` for `0x40047000UL`; use `pwm-backlight` on `PWM2` in `6.12`. |
| **`INV-MS-WDG` (`/dev/watchdog`)** | Stock `imx2-wdt` compiles `CONFIG_WATCHDOG_NOWAYOUT=y`; opening `/dev/watchdog` starts an irrevocable `60 s` reset timer. | Normal userland/preflight tools must **never** open `/dev/watchdog` (inspect `/proc/[0-9]*/fd` passively). |
| **`CDC-SPI-32` (`AD7147`)** | Sending `0x40017006UL` (`CDC_IOC_WR_RESET`) to `/dev/cdc_spi2.0` triggers a `2,000 ms` blocking kernel `msleep`. | Never issue `0x40017006UL`. |
| **`EP085_Main_R` Teardown** | Sending `SIGSEGV` or `SIGABRT` triggers `DebugSub::launchGdbserver`, which formats `/dev/mtd12`. | Stop `EP085_Main_R` strictly via **`SIGTERM` only** (`killall -TERM EP085_Main_R`), never `SIGSEGV`/`SIGABRT`/`SIGKILL`. |

---

## 3. Local Build, Test & Forensic QA Gates

Before opening a pull request, run all host verification suites cleanly from `${WORKSPACE_ROOT}/projects/newkernel`:

```sh
# 1. Clean-room & Markdown link checks
python3 tools/check-cleanroom.py --root .
python3 tools/check-markdown-links.py --root .

# 2. Changelog & version parity (Keep a Changelog 1.1.0)
python3 tools/changelog.py --check "$(cat VERSION)"

# 3. Build host diagnostic C99 tools (must leave initramfs/ clean)
make -C initramfs/fb_postcode BUILD_DIR=../../work/build-diag clean all
make -C initramfs/ramoops BUILD_DIR=../../work/build-diag clean all
make -C initramfs/rt_audio BUILD_DIR=../../work/build-diag clean all

# 4. Run full repository test suite (100% pass, 0 skipped, 0 static source-string tests)
python3 -m unittest discover -s tests -v
# or via runner:
sh tests/run-all.sh

# 5. QEMU ARMv7 sabrelite smoke check (when kernel/initramfs artifacts are built)
sh tests/qemu-smoke.sh
```

- **Mutation & Coverage Thresholds ([`craftsman.config.json`](craftsman.config.json)):** `forbidStaticStringTests: true`, `100%` sandboxed mutation score (`12/12` `M-01..M-12` killed in [`docs/00-inception/SPEC-TO-TEST-MATRIX.md`](docs/00-inception/SPEC-TO-TEST-MATRIX.md)), and `0` mocks in production `coreDirs`.

---

## 4. Commit, Changelog & Pull Request Conventions

1. **Conventional Commits:** Prefix commit messages with a clear type and scope (`feat(kernel): ...`, `fix(loader): ...`, `docs(bringup): ...`, `test(wave5): ...`, `chore(ci): ...`).
2. **Keep a Changelog 1.1.0:** Update [`CHANGELOG.md`](CHANGELOG.md) under `## [Unreleased]` (or the target `SemVer` heading matching [`VERSION`](VERSION)) and verify with `python3 tools/changelog.py --check "$(cat VERSION)"`.
3. **Pull Request Checklist:** Complete all items in [`.github/PULL_REQUEST_TEMPLATE.md`](.github/PULL_REQUEST_TEMPLATE.md), verify `git status` leaves zero untracked build artifacts (`work/`/`out/`), and link relevant runbooks or QA reports in `docs/`.

See [`SECURITY.md`](SECURITY.md) for coordinated vulnerability and hardware-safety reporting, and [`USAGE.md`](USAGE.md) for deployment instructions.
