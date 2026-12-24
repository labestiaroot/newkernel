# blit2d: draw with the 2D core, without OpenGL

The i.MX6Q has a separate core for 2D pictures, the GC320. The kernel's etnaviv driver already runs it, but no library for it comes with a Linux 6.12 image. This one is two files (`blit2d.c`, `blit2d.h`) with no dependency but libc. It fills rectangles, colours 8-bit masks (letters, round corners, icons), copies pictures with or without (premultiplied) alpha, and scales pictures smoothly. That covers an interface that consists of panels, text and images.

**Not run on an SP-16 yet.** It is checked against a model of the core only (below).

## Why

- A program that draws with OpenGL ES builds shaders, vertices and textures for the 3D core on every frame. Section 8.2 of [`AUDIO_CPU_EVIDENCE.md`](../../docs/AUDIO_CPU_EVIDENCE.md) measured 0.96 to 1.4 ms of CPU time per frame for one interface on 6.12, and 0.7 ms on stock.
- Here a frame is a list of register writes and one call to the kernel. An 800 x 480 test interface of 237 parts takes 3,190 words (counted). How much CPU time that is, the SP-16 has to show.
- The 2D core draws into the buffer that the display shows. Nothing is copied at the end of a frame.
- The 3D core stays off, if nothing else uses it.

## Use

```c
struct blit *b = blit_open();
struct blit_picture letters, screen;

blit_make(b, &letters, 1024, 64, BLIT_A8);                                  /* write letters.pixels once */
blit_import(b, &screen, dmabuf, 800, 480, pitch, BLIT_RGB565);              /* a dumb buffer of imx-drm, through PRIME */

blit_begin(b, &screen);
blit_fill(b, 0, 0, 800, 480, 0xff101010);                                   /* 0xAARRGGBB, straight alpha */
blit_mask(b, &letters, 32, 0, 100, 40, 12, 20, 0xffffffff);                 /* one letter in white */
blit_end(b);                                                                /* hands the frame over, does not wait */
```

Then show the buffer with a page flip. `blit_wait()` waits until the frame is drawn. It also reports a frame that a hung core has lost, which the driver's own wait calls done. `show()` in [`blit-check.c`](blit-check.c) does all of it, with two buffers. `blit2d.h` describes every call. One `struct blit` belongs to one thread.

## Tests

On any computer, against a model of the core. Every job goes through the command check of the kernel's own driver first, and the model refuses what the public register list does not allow:

```sh
python3 tests/blit2d.py PATH/TO/linux-6.12.120
```

On a unit under 6.12, `blit-check` needs etnaviv and, for `show`, the display to itself:

```sh
arm-linux-gnueabihf-gcc -static -O2 -mcpu=cortex-a9 -D__user= -I HEADERS -o blit-check blit-check.c blit2d.c -lm
```

`HEADERS` is a folder in which `drm` is the kernel's `include/uapi/drm`.

| Command | Shows |
| :--- | :--- |
| `blit-check check` | How this core colours a mask (next section), then every pixel of nine kinds of drawing, at 16 and 32 bit and with alpha, against the CPU's own result |
| `blit-check time` | CPU time per frame and when the picture is ready, for the test interface at 60 frames a second. The CPU draws the same for comparison |
| `blit-check speed` | Pixels per second for fills, copies and blending |
| `blit-check scale` | Where the scaler starts in the first pixel. The register list does not say, so the library offers both |
| `blit-check show` | The interface on the screen with page flips, late frames, and the pixels of both pages |

## Open until it has run on the chip

- **Masks.** The core has to multiply the colour of a letter with the alpha of the mask. The register list has a bit for that, but does not say whether the core takes the alpha before or after the global one is applied. `blit2d.c` knows three ways and starts with the first. `blit-check` tries all three, uses the right one and names it. If it is not the first, it says `CHANGE NEEDED`: then set `mask_way` in `blit_open()`. With the third way, a target with alpha gets too little of it.
- **Scaling.** The same for the point where the filter starts (`whole_step`).
- **Rounding.** `blit-check` allows 3 of 255 steps more or less than the CPU where something is blended, and one step of a 16-bit colour.

## Sources

Register names and meanings come from the public etnaviv register list (`rnndb/state_2d.xml`, MIT licence) and the kernel's headers. The order of a job and the meaning of the blend factors follow what the public X driver for this core (`xf86-video-armada`) does. No code was taken from either.
