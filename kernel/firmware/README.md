# `kernel/firmware/` — Redistributable firmware built into the SP-16 kernel

No firmware binary is stored in this repo (INV-FW-03). `kernel/build.sh` fetches the file
below from linux-firmware.git at the pinned commit into the build directory
(`$BUILD_DIR/firmware/`) and refuses it unless the SHA-256 matches. Offline:
`SP16_SDMA_FW=/path/to/sdma-imx6q.bin`; to build without it: `SP16_SDMA_FW=none`.

| File | Source | Licence |
|---|---|---|
| `imx/sdma/sdma-imx6q.bin` | linux-firmware.git (`git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git`), path `imx/sdma/sdma-imx6q.bin`, WHENCE lists version 3.3, the file header says 3.6 and imx-sdma logs `loaded firmware 3.6`; last changed in upstream commit `d5960573d75820e2bcdec107126b446a39c8a3c5`; fetched at upstream HEAD `100fdccfa910d30b5cdf62a85e016687b45ca270` | NXP redistributable, unmodified binary, see [`LICENSE.sdma-firmware`](./LICENSE.sdma-firmware) (upstream `LICENSES/LICENSE.sdma-firmware`) |

SHA-256 of `sdma-imx6q.bin`: `8295b3a4e1aa7b41cabca166da2357848fd172203893e94ecb84fe42143f495e` (2970 bytes).

## How it is used
`kernel/build.sh` adds `CONFIG_EXTRA_FIRMWARE="imx/sdma/sdma-imx6q.bin"` and
`CONFIG_EXTRA_FIRMWARE_DIR=$BUILD_DIR/firmware` to its generated build-time fragment
(absolute path, so it never goes into `configs/sp16.config`). `imx-sdma` (built in,
`CONFIG_IMX_SDMA=y`) requests the file at probe and finds it inside the kernel image;
no `/lib/firmware` in the initramfs is needed.

The file is optional: when it cannot be fetched, `build.sh` prints a warning and the kernel
builds without it. `imx-sdma` then runs on the i.MX6Q ROM scripts only. SSI audio DMA
uses ROM scripts (`app_2_mcu` / `mcu_2_app`); ECSPI TX DMA on i.MX6Q (ERR009165) needs
the RAM script `mcu_2_ecspi` from this file, without it `spi-imx` is expected to fall
back to PIO.
