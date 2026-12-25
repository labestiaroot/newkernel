/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Draws with the 2D core (GC320) of the i.MX6 through the etnaviv driver, without OpenGL.
 *
 * For interfaces made of rectangles, 8-bit masks (letters, round corners, icons) and pictures. A program
 * opens the core once, makes its pictures, and then draws frames:
 *
 *	blit_begin(b, &screen);
 *	blit_fill(b, 0, 0, 800, 480, 0xff101010);
 *	blit_mask(b, &letters, 32, 0, 100, 40, 12, 20, 0xffffffff);
 *	blit_end(b);
 *	blit_wait(b, 1000);
 *
 * Colours are 0xAARRGGBB with straight alpha. The pixels of a BLIT_ARGB8888 picture have premultiplied alpha: red, green
 * and blue are already multiplied by it. Everything is cut to the target. A fault is remembered and comes back from
 * blit_end(), so the calls between need no checks.
 */
#ifndef BLIT2D_H
#define BLIT2D_H

#include <stddef.h>
#include <stdint.h>

enum blit_format { BLIT_RGB565 = 4, BLIT_XRGB8888 = 5, BLIT_ARGB8888 = 6, BLIT_A8 = 16 };	/* the core's own numbers */

struct blit_picture {
	uint32_t handle, stride;
	enum blit_format format;
	int width, height;
	size_t size;
	void *pixels;	/* write-combined: write it from start to end, don't read it */
};

struct blit;

struct blit *blit_open(void);	/* NULL and errno if there is no 2D core */
void blit_close(struct blit *b);

int blit_make(struct blit *b, struct blit_picture *p, int width, int height, enum blit_format format);
/* A buffer of another driver, such as one that the display shows. Width and stride must be multiples of 8 pixels.
 * Import it once: a second picture of it has the same handle, and blit_free() of one takes it from both. */
int blit_import(struct blit *b, struct blit_picture *p, int dmabuf, int width, int height, uint32_t stride, enum blit_format format);
void blit_free(struct blit *b, struct blit_picture *p);	/* also in the middle of a frame, if it is not the target */

/* Around each access of the CPU to a picture that the core uses, too. Waits up to MS for the core. */
int blit_cpu_begin(struct blit *b, struct blit_picture *p, int write, int ms);
int blit_cpu_end(struct blit *b, struct blit_picture *p);

void blit_begin(struct blit *b, const struct blit_picture *to);
/* These very pixels, not blended. For a target with alpha: premultiplied, 0 is transparent. */
void blit_clear(struct blit *b, int x, int y, int w, int h, uint32_t argb);
void blit_fill(struct blit *b, int x, int y, int w, int h, uint32_t argb);
/* MASK (BLIT_A8) from SX, SY in one colour */
void blit_mask(struct blit *b, const struct blit_picture *mask, int sx, int sy, int x, int y, int w, int h, uint32_t argb);
/*
 * A part of a picture. ALPHA from 0 to 255 dims it, also one without an alpha of its own. Not from the target onto
 * itself. With ALPHA below 255 the alpha that a BLIT_ARGB8888 target gets is wrong, its colours are right.
 */
void blit_copy(struct blit *b, const struct blit_picture *from, int sx, int sy, int x, int y, int w, int h, int alpha);
/*
 * SW x SH pixels as W x H pixels, smooth, in place of what was there. Not cut: both areas must lie inside their pictures.
 * Onto a target with alpha only from a picture with alpha.
 */
void blit_scale(struct blit *b, const struct blit_picture *from, int sx, int sy, int sw, int sh, int x, int y, int w, int h);
int blit_end(struct blit *b);			/* hands the frame to the core. 0 or a negative errno */
/*
 * For the last frame that was handed over. 0 or a negative errno. -EIO: the core hung, and a part of a frame since the last
 * call is missing. Only this function sees that, and only for the last 1,000 jobs.
 */
int blit_wait(struct blit *b, int ms);

/*
 * For tests: words written since blit_begin(). Scaling that starts at the edge of the first pixel, not in its middle.
 * Three ways to colour a mask, 0 to 2: the register list does not say which alpha the core multiplies a colour with.
 */
size_t blit_words(const struct blit *b);
void blit_scale_from_edge(struct blit *b, int on);
void blit_mask_way(struct blit *b, int way);

#endif
