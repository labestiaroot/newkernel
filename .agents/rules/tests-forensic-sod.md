---
description: "Strict Forensic QA SoD rules for projects/newkernel/tests/: prohibit editing production code, forbid static source-string tests, and enforce real ABI/errno/pixel/QEMU assertions."
trigger: glob
globs: "tests/**"
---

# Reglas Contextuales: `tests/` (Forensic QA & SoD — `INV-13`, `INV-14`)

- **SoD Estricto (`INV-13`):** `qa-test-engineer` tiene **terminantemente prohibido** crear o modificar archivos en `loader/`, `stub/`, `stock-kbuild/`, `kernel/`, `initramfs/`, `bootmenu-app/`, `tools/` o `toolchain/`. Si un test descubre un bug en producción o una violación de `LOADER-ABI-CONTRACT.md`, conservar el fallo reproducible y escalar al Orquestador.
- **Prohibición de Tests Estáticos (`INV-14b`):** Prohibido validar código de producción leyendo fuentes con `readFileSync` / `cat` / `grep` + `.includes(...)` o regex en lugar de ejecutar código real. Toda prueba debe invocar extractores reales, módulos/funciones compiladas, simuladores de `/proc/kexec_ram`, QEMU ARMv7 o scripts `ash`/`sh` ejecutables contra `fixtures/`.
- **Aserciones Forenses Obligatorias:**
  - Verificar códigos de salida exactos de `launch-kernel.sh` (`0..4`) y preservación de estado/disco ante cualquier rechazo.
  - Verificar matriz de errnos de `kexec_ram` (`-EINVAL`, `-ENOENT`, `-ENOMEM`, `-EFAULT`, `-EBUSY`) con entradas malformadas (alineamiento, límites DDR3, colisión `ramoops` `0x4FF00000`, magic FDT/zImage inválido, `cmdline > 1024 B`).
  - Verificar píxeles RGB565 exactos de bandas `fb0` (`800x480`, `stride=1600`) y `Module.symvers` CRCs contra `fixtures/` sintéticos.
- **Higiene & Mutación (`L4`):** Ejecutar siempre en directorios temporales aislados dejando `git status --short` 100% limpio; `sh tests/run-all.sh` debe pasar al 100% y matar 100% de mutantes en sandbox. Cero placeholders o IPs/claves reales en `tests/`.
- **Studio v0.5.2 (`Code-First` & `OpenCode-First` SoD):** Consultar `docs/atlas/` (`code-atlas-indexer.js`) y ejecutar `opencode-qa-offload.js --model auto-free` en 2 pases (`--mode plan --role opencode-qa-runner` / `--mode build --role qa-test-engineer` tras commit WIP) manteniendo `tests/` estrictamente aislado de `coreDirs`.
