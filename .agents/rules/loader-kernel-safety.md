---
description: "Hard safety, ABI, clean-room, and SoD invariants for SP-16 loader, stub, stock-kbuild, kernel, initramfs, bootmenu-app, tools, and toolchain."
trigger: glob
globs: "loader/**, stub/**, stock-kbuild/**, kernel/**, initramfs/**, bootmenu-app/**, tools/**, toolchain/**"
---

# Reglas Contextuales: `coreDirs` de `projects/newkernel`

- **SoD Estricto (`INV-13`):** Prohibido crear o modificar archivos en `tests/`. Escalar discrepancias de contrato a `chief-architect`.
- **`ZERO-FLASH`:** Prohibido escribir o abrir para escritura `/dev/mtd*`, `/dev/mtdblock*`, `/dev/ubi*`, `/dev/mmcblk0*`, `/dev/subucom_spi0.0` y `/dev/ttymxc1`.
- **Guardrails Físicos (`sp16_safety_preflight`):**
  - `H-05`: `/dev/gpiodrv` solo `O_WRONLY | O_CLOEXEC`; prohibido `read()` en pines `{5, 93, 126, 133, 134, 159}`.
  - `ERR-11`: Mantener `GPIO5_IO05` (`pin 133`) en `0` durante operación normal.
  - `INV-MS-BL`: Prohibido tocar `/sys/class/backlight/backlight*`; verificar `fstat()` `major:minor` antes de `ioctl 0x40047000` (`/dev/backlight` `156:0` vs `/dev/din_midi` `155:0`).
  - `INV-MS-WDG`: Prohibido abrir `/dev/watchdog` en herramientas o preflight normal.
  - `ERR-12`: Nunca llamar `mlockall(MCL_FUTURE)` bajo `3.0.101` + `galcore`.
- **Contratos ABI:** Respetar [`LOADER-ABI-CONTRACT.md`](../../docs/00-inception/LOADER-ABI-CONTRACT.md) (`vermagic`, `VMSPLIT_2G`, `PL310` `outer_flush_all`/`outer_disable`, `cpu_down(1..3)`, `r0=0`/`r1=0xFFFFFFFF`/`r2=phys_dtb_or_atags`, `fb0` `800x480` RGB565, `ramoops` `0x4FF00000`).
- **Portabilidad & Clean-Room (`INV-FW-03`):** BusyBox `ash` sin `sha256sum` (usar `openssl dgst -sha256`) y `case` con literales explícitos. Cero `.UPD`, `uImage`, claves `dm-crypt`, IPs RFC1918 literales, MACs, rutas de host o árboles kernel vendoreados en Git.
- **Studio v0.5.2 (`Code-First` & `OpenCode-First` SoD):** Consultar `docs/atlas/` (`code-atlas-indexer.js`) antes de editar `coreDirs` y usar `opencode-qa-offload.js --model auto-free` en 2 pases (`--mode plan --role opencode-qa-runner` / `--mode build --role <sod>` tras commit WIP), sin tocar jamás `tests/`.
