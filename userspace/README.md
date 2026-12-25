# userspace: small programs and libraries for apps on Linux 6.12

Nothing here goes into the image. Copy what an app needs, or build it with the command in its folder.

| Folder | What |
| :--- | :--- |
| [`blit2d/`](blit2d/README.md) | Draw rectangles, letters and pictures with the 2D core, without OpenGL |
| [`screen-color/`](screen-color/screen-color.c) | Dim, warm, grey or red-only screen, or another gamma curve, set in the display hardware. Needs the `CTM` and `GAMMA_LUT` properties (kernel patches 0143 and 0151) and names the one a kernel has not |

Neither has run on an SP-16 yet.

```sh
arm-linux-gnueabihf-gcc -static -O2 -mcpu=cortex-a9 -D__user= -I HEADERS -o screen-color screen-color/screen-color.c -lm
screen-color night 60
screen-color normal
```

`HEADERS` is a folder in which `drm` is the kernel's `include/uapi/drm`.
