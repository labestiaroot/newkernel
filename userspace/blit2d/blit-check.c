// SPDX-License-Identifier: GPL-2.0-only
/*
 * Tries the 2D core through blit2d.c.
 * blit-check check             every kind of drawing into three formats, each pixel compared with the CPU's
 * blit-check time [SECONDS]    a frame of an interface 60 times a second: what it costs the CPU, against drawing it with the CPU
 * blit-check speed             how fast the core fills, copies and blends a whole screen
 * blit-check scale             what the smooth scaler makes of a step and of single lines, with the numbers
 * blit-check show [SECONDS]    the interface on the real screen, with two buffers and page flips, in 16 and 32 bit
 * Each of them first finds out how this core colours a mask, and draws that way.
 * Ends with 0 if all is well, 1 if not, 2 if it could not run, 3 if blit2d.c only needs the change that was named.
 */
#define _FILE_OFFSET_BITS 64
#include "blit2d.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <drm/drm_fourcc.h>
#ifdef BLIT_MODEL
#include BLIT_MODEL
#endif

#define W 800
#define H 480
#define FRAME 16807	/* us */
#ifdef BLIT_MODEL
#define AGAIN 1
#else
#define AGAIN 8
#endif

static struct blit *b;
static struct blit_picture letters, shades, photo16, photo32, photo_alpha;

static int64_t clock_us(clockid_t which)
{
	struct timespec t;

	clock_gettime(which, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
static int64_t now(void) { return clock_us(CLOCK_MONOTONIC); }

static void must(int error, const char *what)
{
	if (!error)
		return;
	printf("FAIL: %s: %s\n", what, strerror(-error));
	exit(1);
}

/* ---- The CPU's side: the same pictures and the same drawing, in memory that it reads fast ---- */

struct sheet { enum blit_format format; int width, height; uint32_t *pixels; };	/* always 0xAARRGGBB */

static struct sheet c_letters, c_shades, c_photo16, c_photo32, c_photo_alpha;

static uint32_t rounded(enum blit_format format, uint32_t c)	/* what is left of a colour in this format */
{
	if (format == BLIT_RGB565) {
		uint32_t r = c >> 19 & 31, g = c >> 10 & 63, l = c >> 3 & 31;

		return 0xff000000 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | l << 3 | l >> 2;
	}
	return format == BLIT_XRGB8888 ? c | 0xff000000 : c;
}

/* C has been multiplied by its alpha A already. The alpha is mixed like a colour. */
static uint32_t over(uint32_t to, uint32_t c, uint32_t a)
{
	uint32_t out = 0;

	for (int s = 0; s < 32; s += 8) {
		uint32_t v = (c >> s & 255) + ((to >> s & 255) * (255 - a) + 127) / 255;

		out |= (v > 255 ? 255 : v) << s;
	}
	return out;
}

static uint32_t times(uint32_t c, uint32_t a)	/* all four parts */
{
	uint32_t out = 0;

	for (int s = 0; s < 32; s += 8)
		out |= ((c >> s & 255) * a + 127) / 255 << s;
	return out;
}

static uint32_t mix(uint32_t to, uint32_t c, uint32_t a)
{
	uint32_t out = 0;

	c |= 0xff000000;
	for (int s = 0; s < 32; s += 8)
		out |= (((c >> s & 255) * a + (to >> s & 255) * (255 - a) + 127) / 255) << s;
	return out;
}

static struct sheet sheet(int width, int height, enum blit_format format)
{
	struct sheet s = { format, width, height, calloc((size_t)width * height, 4) };

	if (!s.pixels)
		must(-ENOMEM, "memory");
	return s;
}

static void upload(const struct sheet *s, struct blit_picture *p)
{
	must(blit_make(b, p, s->width, s->height, s->format), "a picture");
	must(blit_cpu_begin(b, p, 1, 1000), "a picture for the CPU");
	for (int y = 0; y < s->height; y++) {
		uint8_t *line = (uint8_t *)p->pixels + (size_t)y * p->stride;

		for (int x = 0; x < s->width; x++) {
			uint32_t c = s->pixels[y * s->width + x];

			if (s->format == BLIT_A8)
				line[x] = c >> 24;
			else if (s->format == BLIT_RGB565)
				((uint16_t *)line)[x] = (c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 31);
			else
				((uint32_t *)line)[x] = s->format == BLIT_XRGB8888 ? c & 0xffffff : c;	/* the unused byte must not matter */
		}
	}
	must(blit_cpu_end(b, p), "a picture for the core");
}

static void download(struct blit_picture *p, uint32_t *to)
{
	must(blit_cpu_begin(b, p, 0, 1000), "the result");
	for (int y = 0; y < p->height; y++) {
		const uint8_t *line = (const uint8_t *)p->pixels + (size_t)y * p->stride;

		for (int x = 0; x < p->width; x++) {
			uint32_t c = p->format == BLIT_RGB565 ? ((const uint16_t *)line)[x] : ((const uint32_t *)line)[x];

			if (p->format == BLIT_RGB565)
				c = rounded(BLIT_RGB565, (c & 0xf800) << 8 | (c & 0x7e0) << 5 | (c & 31) << 3);
			*to++ = p->format == BLIT_ARGB8888 ? c : c | 0xff000000;
		}
	}
	must(blit_cpu_end(b, p), "the result");
}

/* A letter is 12 x 20, round corners are 8 x 8 below them. Shades: every alpha there is. */
enum { LETTERS = 64, LW = 12, LH = 20, CORNER = 8 };

static void make_pictures(void)
{
	c_letters = sheet(LETTERS * LW, LH + 2 * CORNER, BLIT_A8);
	for (int n = 0; n < LETTERS; n++)	/* strokes with soft edges, no two letters are alike */
		for (int y = 2; y < LH - 3; y++)
			for (int x = 1; x < LW - 2; x++) {
				int stroke = (n & 1 && x < 3) || (n & 2 && x > 6) || (n & 4 && y < 5) || (n & 8 && y > 13) || (n & 16 && y / 2 == 4) || x == y / 2 + n % 3;

				if (stroke)
					c_letters.pixels[y * c_letters.width + n * LW + x] = (uint32_t)(x & 1 ? 255 : 150 + n) << 24;
			}
	for (int y = 0; y < 2 * CORNER; y++)
		for (int x = 0; x < 2 * CORNER; x++) {
			int in = 0;

			for (int s = 0; s < 64; s++) {	/* 8 x 8 points in each pixel */
				int dx = 16 * x + 2 * (s & 7) + 1 - 16 * CORNER, dy = 16 * y + 2 * (s >> 3) + 1 - 16 * CORNER;

				in += dx * dx + dy * dy <= 256 * CORNER * CORNER;
			}
			c_letters.pixels[(LH + y) * c_letters.width + x] = (uint32_t)(in * 255 / 64) << 24;
		}
	c_shades = sheet(256, 64, BLIT_A8);
	for (int i = 0; i < 256 * 64; i++)
		c_shades.pixels[i] = (uint32_t)((i + i / 256 * 37) & 255) << 24;
	c_photo16 = sheet(W, 128, BLIT_RGB565);
	c_photo32 = sheet(W, 128, BLIT_XRGB8888);
	c_photo_alpha = sheet(W, 128, BLIT_ARGB8888);
	for (int i = 0; i < W * 128; i++) {
		uint32_t c = (uint32_t)i * 2654435761u;

		c_photo16.pixels[i] = rounded(BLIT_RGB565, c >> 8);
		c_photo32.pixels[i] = c >> 8 | 0xff000000;
		c_photo_alpha.pixels[i] = times(c >> 8 | 0xff000000, (uint32_t)(i + i / W * 5) & 255);
	}
	upload(&c_letters, &letters);
	upload(&c_shades, &shades);
	upload(&c_photo16, &photo16);
	upload(&c_photo32, &photo32);
	upload(&c_photo_alpha, &photo_alpha);
}

/* ---- One set of calls for the core and for the CPU ---- */

struct painter {
	struct sheet *cpu;	/* NULL: the core */
	int draws;
};

static const struct sheet *twin(const struct blit_picture *p)
{
	return p == &letters ? &c_letters : p == &shades ? &c_shades : p == &photo16 ? &c_photo16 : p == &photo32 ? &c_photo32 : &c_photo_alpha;
}

static void part(struct painter *p, const struct blit_picture *from, int sx, int sy, int x, int y, int w, int h, uint32_t argb, int alpha)
{
	p->draws++;
	if (!p->cpu) {
		if (!from)
			blit_fill(b, x, y, w, h, argb);
		else if (from->format == BLIT_A8)
			blit_mask(b, from, sx, sy, x, y, w, h, argb);
		else
			blit_copy(b, from, sx, sy, x, y, w, h, alpha);
		return;
	}
	const struct sheet *s = from ? twin(from) : NULL, *t = p->cpu;

	for (int row = y < 0 ? -y : 0; row < h && y + row < t->height; row++)
		for (int col = x < 0 ? -x : 0; col < w && x + col < t->width; col++) {
			uint32_t *to = &t->pixels[(y + row) * t->width + x + col], c, a;

			if (!s) {
				c = argb;
				a = argb >> 24;
			} else {
				c = s->pixels[(sy + row) * s->width + sx + col];
				a = c >> 24;
				if (s->format == BLIT_A8) {
					c = argb;
					a = (a * (argb >> 24) + 127) / 255;
				} else if (s->format == BLIT_ARGB8888) {
					c = times(c, (uint32_t)alpha);
					*to = rounded(t->format, over(*to, c, c >> 24));
					continue;
				} else {
					a = (a * alpha + 127) / 255;
				}
			}
			*to = rounded(t->format, a == 255 ? c | 0xff000000 : a ? mix(*to, c, a) : *to);
		}
}

static void clear(struct painter *p, uint32_t argb)
{
	if (!p->cpu)
		blit_clear(b, 0, 0, W, H, argb);
	for (int i = 0; p->cpu && i < W * H; i++)
		p->cpu->pixels[i] = argb;
}

static void fill(struct painter *p, int x, int y, int w, int h, uint32_t argb) { part(p, NULL, 0, 0, x, y, w, h, argb, 255); }

static void panel(struct painter *p, int x, int y, int w, int h, uint32_t argb)	/* with round corners: 7 draws */
{
	const int r = CORNER;

	fill(p, x + r, y, w - 2 * r, r, argb);
	fill(p, x, y + r, w, h - 2 * r, argb);
	fill(p, x + r, y + h - r, w - 2 * r, r, argb);
	for (int i = 0; i < 4; i++)
		part(p, &letters, i & 1 ? r : 0, LH + (i & 2 ? r : 0), i & 1 ? x + w - r : x, i & 2 ? y + h - r : y, r, r, argb, 255);
}

/* 237 parts, as many as the interface that was measured on stock: a background, 16 pads with names, a wave, a veil */
static void interface(struct painter *p, int frame)
{
	fill(p, 0, 0, W, H, 0xff101418);
	for (int i = 0; i < 16; i++) {
		int x = 16 + i % 8 * 97, y = 270 + i / 8 * 100;

		panel(p, x, y, 88, 88, (frame / 4 + i) % 16 ? 0xff28343e : 0xffd8a040);
		for (int k = 0; k < 4; k++)
			part(p, &letters, (i * 5 + k * 7) % LETTERS * LW, 0, x + 18 + k * LW, y + 34, LW, LH, 0xffe8e8e8, 255);
	}
	for (int i = 0; i < 59; i++) {
		int tall = 10 + (i * 37 + frame * 3) % 150;

		fill(p, 30 + i * 12, 150 - tall / 2, 9, tall, 0xff50b8c8);
	}
	fill(p, 200 + frame % 300, 60, 100, 180, 0x60ffffff);
}

/* ---- check ---- */

static int faults, change, way_now;	/* change: blit2d.c needs one that was named */

/* Colours a mask in the three ways that blit2d.c knows, and takes the one that this core gets right */
static int find_way(int tell)
{
	static const uint32_t colours[] = { 0xffc08040, 0x80c08040, 0x30ffffff };
	static const int shade[] = { 255, 192, 128, 40, 0 };
	int best = -1, least = 256;

	for (int way = 0; way < 3; way++) {
		struct blit_picture target;
		uint32_t got[16 * 3];
		int worst = 0;

		must(blit_make(b, &target, 16, 3, BLIT_XRGB8888), "a target");
		blit_mask_way(b, way);
		blit_begin(b, &target);
		blit_fill(b, 0, 0, 16, 3, 0xff204060);
		for (int i = 0; i < 15; i++)
			blit_mask(b, &shades, shade[i % 5], 0, i % 5, i / 5, 1, 1, colours[i / 5]);
		must(blit_end(b), "a mask");
		must(blit_wait(b, 2000), "a mask");
		download(&target, got);
		blit_free(b, &target);
		if (tell)
			printf("mask, way %d:", way);
		for (int i = 0; i < 15; i++) {
			uint32_t is = got[i / 5 * 16 + i % 5], want = mix(0xff204060, colours[i / 5], ((colours[i / 5] >> 24) * (uint32_t)shade[i % 5] + 127) / 255);

			for (int s = 0; s < 24; s += 8) {
				int d = abs((int)(is >> s & 255) - (int)(want >> s & 255));

				worst = d > worst ? d : worst;
			}
			if (tell)
				printf(" %06x", is & 0xffffff);
			if (tell && way == 2 && i == 14) {
				printf("\nwanted:     ");
				for (int k = 0; k < 15; k++)
					printf(" %06x", mix(0xff204060, colours[k / 5], ((colours[k / 5] >> 24) * (uint32_t)shade[k % 5] + 127) / 255) & 0xffffff);
			}
		}
		if (tell)
			printf("\n");
		if (worst < least && least > 3) {	/* the first one that is good enough */
			least = worst;
			best = way;
		}
	}
	blit_mask_way(b, best);
	way_now = best;
	change |= least <= 3 && best;
	if (tell || least > 3 || best)
		printf("%s: way %d colours a mask best, off by %d at most%s\n", least > 3 ? "FAIL" : "PASS", best, least, best ? ". CHANGE NEEDED: mask_way in blit_open()" : "");
	return least > 3;
}

static void compare(const char *what, struct blit_picture *target, struct sheet *want, int most, int with_alpha)
{
	uint32_t *got = malloc((size_t)W * H * 4);
	int wrong = 0, worst = 0, first = -1, step = want->format == BLIT_RGB565 && most ? 9 : most;

	if (!got)
		must(-ENOMEM, "memory");
	download(target, got);
	for (int i = 0; i < W * H; i++) {
		int off = 0;

		for (int s = 0; s < (with_alpha ? 32 : 24); s += 8) {
			int d = (int)(got[i] >> s & 255) - (int)(want->pixels[i] >> s & 255);

			d = d < 0 ? -d : d;
			off = d > off ? d : off;
		}
		worst = off > worst ? off : worst;
		if (off > step && !wrong++)
			first = i;
	}
	if (what || wrong)
		printf("%s: %s, %s: the furthest colour is off by %d (%d allowed)", wrong ? "FAIL" : "PASS",
		       want->format == BLIT_RGB565 ? "16 bit" : want->format == BLIT_XRGB8888 ? "32 bit" : "32 bit with alpha", what ? what : "drawn again", worst, step);
	if (wrong)
		printf(", %d pixels, the first in column %d, row %d: %08x instead of %08x", wrong, first % W, first / W,
		       got[first], want->pixels[first]);
	if (what || wrong)
		printf("\n");
	faults += wrong != 0;
	free(got);
}

static unsigned int seed = 1;
static int any(int below) { seed = seed * 1103515245 + 12345; return (int)((seed >> 8) % (unsigned int)below); }

static void check_one(int what, struct painter *p, enum blit_format format)
{
	seed = 1;
	clear(p, rounded(format, 0x60182430));	/* with alpha: a layer that can be seen through */
	switch (what) {
	case 0:	/* a lot of them, some over the edge, some of one pixel. More than one job. */
		for (int i = 0; i < 3000; i++) {
			int x = any(W + 40) - 20, y = any(H + 40) - 20, w = 1 + any(90), h = 1 + any(60);

			fill(p, x, y, w, h, rounded(format, 0xff000000 | (uint32_t)any(1 << 24)));
		}
		break;
	case 1:	/* side by side, so that no error is added to another */
		for (int i = 0; i < 8; i++)
			fill(p, i % 4 * 200 + 1, i / 4 * 90 + 1, 198, 88, (uint32_t)(i * 36 + 3) << 24 | (uint32_t)any(1 << 24));
		fill(p, 3, 190, 790, 285, 0x50ff9020);
		break;
	case 2:
		for (int i = 0; i < 21; i++)
			part(p, &shades, 0, 0, i % 3 * 260 + 5, i / 3 * 66 + 3, 256, 64, (uint32_t)(i % 4 ? 255 - i * 9 : 255) << 24 | (uint32_t)any(1 << 24), 255);
		break;
	case 3:
		for (int i = 0; i < 1500; i++)
			part(p, &letters, any(LETTERS) * LW, 0, i % 60 * 13 + 5, i / 60 * 19, LW, 19, 0xff000000 | (uint32_t)any(1 << 24), 255);
		break;
	case 4:	/* from every place to every place */
		for (int i = 0; i < 400; i++) {
			int w = 1 + any(120), h = 1 + any(100);

			part(p, format == BLIT_RGB565 ? &photo16 : &photo32, any(W - w), any(128 - h), any(W + 40) - 20, any(H + 40) - 20, w, h, 0, 255);
		}
		break;
	case 5:
		part(p, &photo32, 0, 0, 0, 0, W, 119, 0, 255);
		part(p, &photo_alpha, 0, 0, 0, 120, W, 119, 0, 255);
		break;
	case 6:
		part(p, &photo32, 0, 0, 0, 0, W, 119, 0, 100);
		part(p, &photo_alpha, 0, 0, 0, 120, W, 119, 0, 100);
		break;
	case 7:
		part(p, &photo16, 0, 0, 0, 0, W, 120, 0, 255);
		break;
	case 9:
		part(p, &photo16, 0, 0, 0, 0, W, 120, 0, 100);
		break;
	case 8:
		interface(p, 77);
	}
}

static int check_free(void);

static int check(void)
{
	static const struct { const char *name; int most; } cases[] = {
		{ "3000 rectangles", 0 }, { "see-through rectangles", 3 }, { "a mask with every shade", 3 }, { "1500 letters", 3 },
		{ "copies", 0 }, { "blended copies", 3 }, { "dimmed copies", 3 }, { "copies of a 16-bit picture", 3 }, { "an interface", 3 },
		{ "dimmed copies of a 16-bit picture", 3 },
	};
	static const enum blit_format formats[] = { BLIT_RGB565, BLIT_XRGB8888, BLIT_ARGB8888 };

	faults = find_way(1);
	for (int f = 0; f < 3; f++)
		for (int i = 0; i < 10; i++) {
			struct sheet want = sheet(W, H, formats[f]);
			struct blit_picture target;
			struct painter core = { NULL, 0 }, cpu = { &want, 0 };

			check_one(i, &cpu, formats[f]);
			for (int again = 0; again < AGAIN; again++) {	/* a core that loses pixels now and then */
				int before = faults;

				must(blit_make(b, &target, W, H, formats[f]), "a target");
				must(blit_cpu_begin(b, &target, 1, 1000), "a target for the CPU");
				memset(target.pixels, 0x5a, target.size);
				must(blit_cpu_end(b, &target), "a target for the core");
				blit_begin(b, &target);
				check_one(i, &core, formats[f]);
				must(blit_end(b), "a frame");
				must(blit_wait(b, 2000), "the end of a frame");
				/* A core that leaves the lowest bits 0 when it turns 16 bits into 32 is off by 7, and not wrong */
				compare(again ? NULL : cases[i].name, &target, &want, f && (i == 7 || i == 9) ? 7 : f == 2 && i == 4 ? 1 : cases[i].most,
					i != 6 && i != 9 && !(way_now == 2 && (i == 2 || i == 3 || i == 8)));	/* blit2d.h: then the alpha is wrong */
				blit_free(b, &target);
				if (faults != before)
					break;
			}
			free(want.pixels);
		}
	return check_free();
}

/* A picture goes in the middle of a frame that uses it, and the next one may get its number and another size */
static int check_free(void)
{
	struct sheet want = sheet(W, H, BLIT_XRGB8888), red = sheet(64, 64, BLIT_XRGB8888), blue = sheet(32, 90, BLIT_RGB565);
	struct blit_picture target, one;

	for (int i = 0; i < 64 * 64; i++)
		red.pixels[i] = 0xffff0000 | (uint32_t)i;
	for (int i = 0; i < 32 * 90; i++)
		blue.pixels[i] = rounded(BLIT_RGB565, 0xff0000ff | (uint32_t)i << 10);
	must(blit_make(b, &target, W, H, BLIT_XRGB8888), "a target");
	upload(&red, &one);
	blit_begin(b, &target);
	blit_fill(b, 0, 0, W, H, 0xff000000);
	blit_copy(b, &one, 0, 0, 10, 10, 64, 64, 255);
	blit_free(b, &one);
	upload(&blue, &one);
	blit_copy(b, &one, 0, 0, 100, 10, 32, 90, 255);
	blit_free(b, &one);
	must(blit_end(b), "a frame with pictures that are gone");
	must(blit_wait(b, 2000), "a frame with pictures that are gone");
	for (int i = 0; i < W * H; i++) {
		int x = i % W, y = i / W;

		want.pixels[i] = x >= 10 && x < 74 && y >= 10 && y < 74 ? red.pixels[(y - 10) * 64 + x - 10] :
				 x >= 100 && x < 132 && y >= 10 && y < 100 ? blue.pixels[(y - 10) * 32 + x - 100] : 0xff000000;
	}
	compare("pictures freed in the frame that uses them", &target, &want, 7, 0);
	blit_free(b, &target);
	free(want.pixels);
	free(red.pixels);
	free(blue.pixels);
	/* A frame without a target must fail, and the next one must not know of it */
	memset(&target, 0, sizeof(target));
	blit_begin(b, &target);
	if (!blit_end(b)) {
		printf("FAIL: a frame for no picture was accepted\n");
		faults++;
	}
	for (int i = 0; i < 2; i++) {
		int first, second;

		must(blit_make(b, &target, 64, 64, BLIT_XRGB8888), "a target");
		blit_begin(b, &target);
		blit_fill(b, 0, 0, 64, 64, 0xff000000);
		if (i)
			blit_free(b, &target);
#ifdef BLIT_MODEL
		else
			model_refuse = 1;
#endif
		blit_fill(b, 0, 0, 64, 64, 0xffffffff);
		first = blit_end(b);
		blit_free(b, &target);
		must(blit_make(b, &target, 64, 64, BLIT_XRGB8888), "a target");
		blit_begin(b, &target);
		blit_fill(b, 0, 0, 64, 64, 0xff000000);
		second = blit_end(b);
		second = second ? second : blit_wait(b, 1000);
		blit_free(b, &target);
#ifndef BLIT_MODEL
		if (!i)
			first = -1;	/* only the model refuses a job */
#endif
		if (!first || second) {
			printf("FAIL: a lost target or a refused job: %d, and in the next frame %d\n", first, second);
			faults++;
		}
	}
	return faults != 0;
}

/* ---- time, speed ---- */

static int by_size(const void *a, const void *c)
{
	int64_t x = *(const int64_t *)a, y = *(const int64_t *)c;

	return (x > y) - (x < y);
}

static int64_t busy(void)	/* us of work on all CPUs since the start: everything but idle and waiting for a disk */
{
	unsigned long long v[8] = { 0 };
	FILE *f = fopen("/proc/stat", "r");
	int n = f ? fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) : 0;

	if (f)
		fclose(f);
	return n < 5 ? 0 : -(int64_t)(v[3] + v[4]) * (1000000 / sysconf(_SC_CLK_TCK));
}

static void rest(int64_t us)
{
	struct timespec t = { us / 1000000, us % 1000000 * 1000 };

	while (us > 0 && nanosleep(&t, &t) && errno == EINTR)
		;
}

static int cost(int seconds)
{
	static const enum blit_format formats[] = { BLIT_RGB565, BLIT_XRGB8888 };
	int frames = (int)(seconds * 1000000LL / FRAME);
	int64_t *mine = calloc(frames, 8), *whole = calloc(frames, 8), idle, took;

	if (!mine || !whole)
		must(-ENOMEM, "memory");
	/* All that a 60 Hz program without any drawing costs, to be taken off below */
	idle = busy();
	took = now();
	for (int64_t end = now() + seconds * 1000000LL, next = now(); now() < end; next += FRAME)
		rest(next + FRAME - now());
	idle = busy() - idle;
	took = now() - took;
	for (int f = 0; f < 2; f++)
		for (int with_cpu = 0; with_cpu < 2; with_cpu++) {
			struct sheet memory = sheet(W, H, formats[f]);
			struct blit_picture target;
			int64_t before, next = now(), start = next;

			must(blit_make(b, &target, W, H, formats[f]), "a target");
			before = busy();
			for (int i = 0; i < frames; i++) {
				struct painter p = { with_cpu ? &memory : NULL, 0 };
				int64_t t = now(), c = clock_us(CLOCK_THREAD_CPUTIME_ID);

				if (with_cpu) {
					interface(&p, i);
				} else {
					blit_begin(b, &target);
					interface(&p, i);
					must(blit_end(b), "a frame");
				}
				mine[i] = clock_us(CLOCK_THREAD_CPUTIME_ID) - c;
				must(blit_wait(b, 2000), "the end of a frame");
				whole[i] = now() - t;
				next += FRAME;
				if (next < now())
					next = now();
				rest(next - now());
			}
			before = busy() - before - idle * (now() - start) / took;	/* slow frames make the loop longer */
			qsort(mine, frames, 8, by_size);
			qsort(whole, frames, 8, by_size);
			printf("%s with the %s: program %lld us of CPU time per frame (99 of 100: %lld), frame ready after %lld us (99 of 100: %lld)",
			       f ? "32 bit" : "16 bit", with_cpu ? "CPU, simple C" : "2D core", (long long)mine[frames / 2], (long long)mine[frames * 99 / 100],
			       (long long)whole[frames / 2], (long long)whole[frames * 99 / 100]);
			if (before)
				printf(", all CPUs %lld us per frame", (long long)(before / frames));
			if (!with_cpu)
				printf(", %zu words of commands", blit_words(b));
			printf("\n");
			blit_free(b, &target);
			free(memory.pixels);
		}
	free(mine);
	free(whole);
	return 0;
}

static int speed(void)
{
	static const enum blit_format formats[] = { BLIT_RGB565, BLIT_XRGB8888 };
	static const char *const names[] = { "fill", "copy", "blend" };

	for (int f = 0; f < 2; f++)
		for (int i = 0; i < 3; i++) {
			struct blit_picture target;
			int64_t t;

			must(blit_make(b, &target, W, H, formats[f]), "a target");
			t = now();
			for (int n = 0; n < 60; n++) {
				struct painter p = { 0 };

				blit_begin(b, &target);
				for (int y = 0; y < H; y += 120) {
					if (i == 0)
						fill(&p, 0, y, W, 120, 0xff000000 | (uint32_t)n * 0x10203);
					else
						part(&p, i == 2 ? &photo_alpha : f ? &photo32 : &photo16, 0, 0, 0, y, W, 120, 0, 255);
				}
				must(blit_end(b), "a frame");
			}
			must(blit_wait(b, 5000), "the last frame");
			t = now() - t;
			printf("%s, %s of a whole screen: %lld us, %lld million pixels a second\n", f ? "32 bit" : "16 bit", names[i],
			       (long long)t / 60, 60LL * W * H / (t ? t : 1));
			blit_free(b, &target);
		}
	return 0;
}

/* ---- scale ---- */

/* 0xAARRGGBB of a picture that grows by 6 a pixel: red to the right, green downwards, alpha and blue both ways */
static uint32_t slope(enum blit_format format, double x, double y)
{
	uint32_t c = (uint32_t)(255 - 3 * x - 3 * y + 0.5) << 24 | (uint32_t)(6 * x + 0.5) << 16 | (uint32_t)(6 * y + 0.5) << 8 | (uint32_t)(3 * x + 3 * y + 0.5);

	return format == BLIT_RGB565 ? rounded(format, c) : format == BLIT_XRGB8888 ? c | 0xff000000 : c;
}

/* Two pictures in one frame, both in width and height. The second needs a larger store between the passes. */
#define EMPTY 0xffff00ffu	/* in no picture: much red and blue, no green */
static void scale_whole(enum blit_format format)
{
	static const struct { int sx, sy, sw, sh, x, y, w, h; } parts[] = { { 6, 4, 32, 32, 20, 10, 48, 24 }, { 0, 0, 42, 42, 100, 2, 84, 60 } };
	struct sheet all = sheet(42, 42, format);
	struct blit_picture from, target;
	uint32_t *got = malloc(256 * 64 * 4);
	/* One row or column off is 8 or more. Green has 6 bits at 16 bit, the others 5 */
	int most = format == BLIT_RGB565 ? 13 : 3, green = format == BLIT_RGB565 ? 6 : 3, worst = 0, wrong = 0, outside = 0, empty = 0;

	if (!got)
		must(-ENOMEM, "memory");
	for (int i = 0; i < 42 * 42; i++)
		all.pixels[i] = slope(format, i % 42, i / 42);
	upload(&all, &from);
	must(blit_make(b, &target, 256, 64, format), "a target");
	blit_begin(b, &target);
	blit_clear(b, 0, 0, 256, 64, EMPTY);
	for (int i = 0; i < 2; i++)
		blit_scale(b, &from, parts[i].sx, parts[i].sy, parts[i].sw, parts[i].sh, parts[i].x, parts[i].y, parts[i].w, parts[i].h);
	must(blit_end(b), "scaled pictures");
	must(blit_wait(b, 1000), "scaled pictures");
	download(&target, got);
	for (int i = 0; i < 256 * 64; i++) {
		int x = i % 256, y = i / 256, in = -1;
		double px = 0, py = 0;

		for (int k = 0; k < 2; k++)
			if (x >= parts[k].x && x < parts[k].x + parts[k].w && y >= parts[k].y && y < parts[k].y + parts[k].h) {
				in = k;
				px = (x - parts[k].x + 0.5) * parts[k].sw / parts[k].w - 0.5;
				py = (y - parts[k].y + 0.5) * parts[k].sh / parts[k].h - 0.5;
			}
		if (in < 0) {
			outside += got[i] != EMPTY;
			continue;
		}
		if (px < 2 || py < 2 || px > parts[in].sw - 3 || py > parts[in].sh - 3) {
			empty += got[i] == EMPTY;	/* the edge, where the filter has pixels on one side only: any colour, but drawn */
			continue;
		}
		uint32_t want = slope(format, px + parts[in].sx, py + parts[in].sy);
		int off = 0, bad = 0;

		for (int s = 0; s < 32; s += 8) {
			int d = abs((int)(got[i] >> s & 255) - (int)(want >> s & 255));

			off = d > off ? d : off;
			bad |= d > (s == 8 ? green : most);
		}
		worst = off > worst ? off : worst;
		wrong += bad;
	}
	printf("%s: %s, two whole pictures: the furthest colour is off by %d (%d allowed, green %d), %d wrong pixels, %d beside the pictures, %d not drawn\n", wrong || outside || empty ? "FAIL" : "PASS",
	       format == BLIT_RGB565 ? "16 bit" : format == BLIT_XRGB8888 ? "32 bit" : "32 bit with alpha", worst, most, green, wrong, outside, empty);
	faults += wrong || outside || empty;
	blit_free(b, &from);
	blit_free(b, &target);
	free(all.pixels);
	free(got);
}

static int scale(void)
{
	static const struct { int from, to; } wide[] = { { 64, 64 }, { 64, 128 }, { 128, 80 }, { 64, 32 } };
	struct sheet lines = sheet(128, 16, BLIT_XRGB8888);
	struct blit_picture from, target;
	uint32_t *got = malloc(256 * 16 * 4);
	double worst[2] = { 0 };	/* source pixels, for a start in the middle and at the edge */
	int edge;

	if (!got)
		must(-ENOMEM, "memory");
	for (int y = 0; y < 16; y++)	/* one white column, further right a step to white. Blue grows from left to right. */
		for (int x = 0; x < 128; x++)
			lines.pixels[y * 128 + x] = 0xff000000 | (x == 16 ? 0xff0000 : 0) | (x >= 32 ? 0xff00 : 0) | (uint32_t)x * 2;
	upload(&lines, &from);
	must(blit_make(b, &target, 256, 16, BLIT_XRGB8888), "a target");
	for (int i = 0; i < 8; i++) {
		int m = wide[i / 2].from, n = wide[i / 2].to;
		double sum = 0, place = 0, shift = 0;

		blit_scale_from_edge(b, i & 1);
		blit_begin(b, &target);
		blit_fill(b, 0, 0, 256, 16, 0xff000000);
		/* Also in height, where all rows are the same: the first pass must not change anything. */
		blit_scale(b, &from, 0, 0, m, 8, 0, 0, n, 10);
		must(blit_end(b), "a scaled picture");
		must(blit_wait(b, 1000), "a scaled picture");
		download(&target, got);
		for (int x = 0; x < n; x++) {
			sum += got[x] >> 16 & 255;
			place += (got[x] >> 16 & 255) * (x + 0.5);
		}
		for (int x = n / 4; x < n * 3 / 4; x++)	/* the ramp, far from the edges: where does each pixel come from? */
			shift += (got[x] & 255) / 2.0 + 0.5 - (x + 0.5) * m / n;
		place = sum ? place / sum : -1;
		worst[i & 1] = fmax(worst[i & 1], fabs(place * m / n - 16.5));
		if (fabs(sum / 255 * m / n - 1) > 0.05) {
			printf("FAIL: the line has not kept its light\n");
			faults++;
		}
		printf("%d to %d pixels, from the %s: a line of 1 pixel has weight %.2f (right is %.2f) and its middle at %.2f (right is %.2f), the picture sits %.2f source pixels off\n",
		       m, n, i & 1 ? "edge" : "middle", sum / 255, (double)n / m, place, 16.5 * n / m, shift / (n / 2));
		printf("  red  ");
		for (int x = 14 * n / m; x < 14 * n / m + 14; x++)
			printf(" %3u", got[x] >> 16 & 255);
		printf("\n  green");
		for (int x = 30 * n / m; x < 30 * n / m + 14 && x < n; x++)
			printf(" %3u", got[x] >> 8 & 255);
		printf("\n");
	}
	for (int i = 0; i < 4; i++) {	/* the same downwards: green grows from top to bottom */
		int m = i < 2 ? 16 : 128, n = i < 2 ? 40 : 80;
		struct sheet slope = sheet(16, m, BLIT_XRGB8888);
		struct blit_picture tall, small;
		uint32_t out[16 * 80];
		double shift = 0;

		for (int y = 0; y < m; y++)
			for (int x = 0; x < 16; x++)
				slope.pixels[y * 16 + x] = 0xff000000 | (uint32_t)(y * 256 / m) << 8;
		upload(&slope, &tall);
		must(blit_make(b, &small, 16, n, BLIT_XRGB8888), "a target");
		blit_scale_from_edge(b, i & 1);
		blit_begin(b, &small);
		blit_scale(b, &tall, 0, 0, 16, m, 0, 0, 16, n);
		must(blit_end(b), "a scaled picture");
		must(blit_wait(b, 1000), "a scaled picture");
		download(&small, out);
		for (int y = n / 4; y < n * 3 / 4; y++)
			shift += (out[y * 16 + 8] >> 8 & 255) * (double)m / 256 + 0.5 - (y + 0.5) * m / n;
		worst[i & 1] = fmax(worst[i & 1], fabs(shift / (n / 2)));
		printf("%d to %d rows, from the %s: the picture sits %.2f source rows off\n", m, n, i & 1 ? "edge" : "middle", shift / (n / 2));
		blit_free(b, &tall);
		blit_free(b, &small);
		free(slope.pixels);
	}
	blit_free(b, &from);
	blit_free(b, &target);
	free(got);
	free(lines.pixels);
	/* A core that cuts off instead of rounding moves the picture by up to 0.3. The wrong start moves it by 0.8 or more. */
	edge = worst[0] > 0.4 && worst[1] <= 0.4;
	change |= edge;
	faults += worst[0] > 0.4 && !edge;
	printf("%s: up to %.2f source pixels off with a start in the middle of the first pixel, %.2f at its edge%s\n",
	       worst[0] > 0.4 && !edge ? "FAIL" : "PASS", worst[0], worst[1], edge ? ". CHANGE NEEDED: whole_step in blit_open()" : "");
	blit_scale_from_edge(b, edge);
	must(blit_make(b, &target, 64, 64, BLIT_ARGB8888), "a target");
	blit_begin(b, &target);
	blit_scale(b, &photo32, 0, 0, 32, 32, 0, 0, 64, 64);
	if (blit_end(b) != -EINVAL) {
		printf("FAIL: a picture without alpha was scaled onto one with alpha\n");
		faults++;
	}
	blit_free(b, &target);
	scale_whole(BLIT_RGB565);
	scale_whole(BLIT_XRGB8888);
	scale_whole(BLIT_ARGB8888);
	return faults != 0;
}

/* ---- show ---- */

#ifdef BLIT_MODEL
static int show(int seconds) { (void)seconds; return 0; }
#else
static void call(int card, unsigned long request, void *arg, const char *what)
{
	while (ioctl(card, request, arg))
		if (errno != EINTR)
			must(-errno, what);
}

static int show(int seconds)
{
	static struct drm_mode_modeinfo modes[256];
	uint32_t crtcs[8], connectors[8], connector = 0;
	struct drm_mode_crtc before = { 0 };
	int card = -1, bad = 0;

	for (int i = 0; i < 4 && !connector; i++) {
		struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)connectors, .count_crtcs = 8, .count_connectors = 8 };
		char path[32];

		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		card = open(path, O_RDWR | O_CLOEXEC);
		if (card < 0 || ioctl(card, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors) {
			close(card);
			continue;
		}
		for (uint32_t k = 0; k < res.count_connectors && !connector; k++) {
			struct drm_mode_get_connector look = { .connector_id = connectors[k] };
			struct drm_mode_get_connector c = { .connector_id = connectors[k], .modes_ptr = (uintptr_t)modes, .count_modes = 256 };

			if (!ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &look) && !ioctl(card, DRM_IOCTL_MODE_GETCONNECTOR, &c) && c.connection == 1 &&
			    c.count_modes && c.count_modes <= 256)
				connector = connectors[k];
		}
	}
	if (!connector) {
		printf("NOT RUN: no screen\n");
		return 2;
	}
	before.crtc_id = crtcs[0];
	call(card, DRM_IOCTL_MODE_GETCRTC, &before, "the screen before");
	for (int f = 0; f < 2; f++) {
		enum blit_format format = f ? BLIT_XRGB8888 : BLIT_RGB565;
		struct blit_picture page[2];
		struct drm_mode_create_dumb dumb[2];
		uint32_t fb[2];
		int frames = (int)(seconds * 1000000LL / FRAME), late = 0;
		int64_t *mine = calloc(frames, 8), last = 0;

		if (!mine)
			must(-ENOMEM, "memory");
		for (int i = 0; i < 2; i++) {
			struct drm_prime_handle prime = { 0 };
			struct drm_mode_map_dumb map = { 0 };
			struct drm_mode_fb_cmd2 add = { .width = W, .height = H, .pixel_format = f ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_RGB565 };

			dumb[i] = (struct drm_mode_create_dumb){ .width = W, .height = H, .bpp = f ? 32 : 16 };
			call(card, DRM_IOCTL_MODE_CREATE_DUMB, &dumb[i], "screen memory");
			prime.handle = add.handles[0] = dumb[i].handle;
			prime.flags = O_CLOEXEC | O_RDWR;
			add.pitches[0] = dumb[i].pitch;
			call(card, DRM_IOCTL_MODE_ADDFB2, &add, "a screen page");
			call(card, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime, "sharing a screen page");
			must(blit_import(b, &page[i], prime.fd, W, H, dumb[i].pitch, format), "the screen page for the core");
			close(prime.fd);
			fb[i] = add.fb_id;
			map.handle = dumb[i].handle;
			call(card, DRM_IOCTL_MODE_MAP_DUMB, &map, "a screen page for the CPU");
			page[i].size = dumb[i].size;	/* blit_free() takes it back */
			page[i].pixels = mmap(NULL, page[i].size, PROT_READ | PROT_WRITE, MAP_SHARED, card, map.offset);
			if (page[i].pixels == MAP_FAILED) {
				page[i].pixels = NULL;
				must(-errno, "a screen page for the CPU");
			}
		}
		for (int i = 0; i < frames; i++) {
			struct painter p = { 0 };
			struct pollfd wait = { .fd = card, .events = POLLIN };
			struct drm_event_vblank event;
			int64_t c = clock_us(CLOCK_THREAD_CPUTIME_ID), t;

			blit_begin(b, &page[i & 1]);
			interface(&p, i);
			must(blit_end(b), "a frame");
			mine[i] = clock_us(CLOCK_THREAD_CPUTIME_ID) - c;
			if (!i) {
				struct drm_mode_crtc set = { .set_connectors_ptr = (uintptr_t)&connector, .count_connectors = 1, .crtc_id = crtcs[0], .fb_id = fb[0], .mode_valid = 1, .mode = modes[0] };

				must(blit_wait(b, 1000), "the first frame");
				call(card, DRM_IOCTL_MODE_SETCRTC, &set, "the screen");
				continue;
			}
			/* The kernel flips when the core is done with the page */
			struct drm_mode_crtc_page_flip flip = { .crtc_id = crtcs[0], .fb_id = fb[i & 1], .flags = DRM_MODE_PAGE_FLIP_EVENT };

			call(card, DRM_IOCTL_MODE_PAGE_FLIP, &flip, "a flip");
			if (poll(&wait, 1, 1000) != 1 || read(card, &event, sizeof(event)) != sizeof(event))
				must(-ETIMEDOUT, "a flip");
			t = event.tv_sec * 1000000LL + event.tv_usec;
			late += last && t - last > FRAME * 3 / 2;
			last = t;
		}
		qsort(mine, frames, 8, by_size);
		printf("%s: %s on the screen: %d frames, %d late, %lld us of CPU time per frame (99 of 100: %lld)\n", late > frames / 200 ? "FAIL" : "PASS",
		       f ? "32 bit" : "16 bit", frames, late, (long long)mine[frames / 2], (long long)mine[frames * 99 / 100]);
		bad |= late > frames / 200;
		must(blit_wait(b, 1000), "the last frame");
		for (int i = frames - 2; i < frames; i++) {	/* both pages, as they were shown last */
			struct sheet want = sheet(W, H, format);
			struct painter cpu = { &want, 0 };

			interface(&cpu, i);
			compare(i & 1 ? "the second page of the screen" : "the first page of the screen", &page[i & 1], &want, 3, 0);
			free(want.pixels);
		}
		bad |= faults;
		if (before.fb_id && before.mode_valid) {
			before.set_connectors_ptr = (uintptr_t)&connector;
			before.count_connectors = 1;
			call(card, DRM_IOCTL_MODE_SETCRTC, &before, "the screen as before");
		}
		for (int i = 0; i < 2; i++) {
			struct drm_mode_destroy_dumb gone = { .handle = dumb[i].handle };

			blit_free(b, &page[i]);
			call(card, DRM_IOCTL_MODE_RMFB, &fb[i], "a screen page");
			call(card, DRM_IOCTL_MODE_DESTROY_DUMB, &gone, "screen memory");
		}
		free(mine);
	}
	close(card);
	return bad;
}
#endif

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";
	int seconds = argc > 2 ? atoi(argv[2]) : 10, result = 2, lost_way = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 3 || seconds < 1 || (strcmp(what, "check") && strcmp(what, "time") && strcmp(what, "speed") && strcmp(what, "scale") && strcmp(what, "show"))) {
		fprintf(stderr, "usage: blit-check check | time [SECONDS] | speed | scale | show [SECONDS]\n");
		return 2;
	}
	b = blit_open();
	if (!b) {
		printf("NOT RUN: no 2D core: %s\n", strerror(errno));
		return 2;
	}
	make_pictures();
	if (strcmp(what, "check"))
		lost_way = find_way(0);
	if (lost_way)
		printf("The colours of masks below are wrong\n");
	if (!strcmp(what, "check"))
		result = check();
	else if (!strcmp(what, "time"))
		result = cost(seconds);
	else if (!strcmp(what, "speed"))
		result = speed();
	else if (!strcmp(what, "scale"))
		result = scale();
	else
		result = show(seconds);
	blit_close(b);
	return result ? result : lost_way ? 1 : change ? 3 : 0;
}
