// SPDX-License-Identifier: GPL-2.0-only
/*
 * The 2D core (GC320) through the etnaviv driver. See blit2d.h.
 *
 * Register numbers and bits: the public register list of the etnaviv project (state_2d.xml). The order of the
 * set-up, the three empty states after each draw and the small copy at the end of a job, without which this
 * core can lose its last pixels: what the X driver xf86-video-armada does on the same core.
 */
#define _FILE_OFFSET_BITS 64
#include "blit2d.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/etnaviv_drm.h>
#ifdef BLIT_MODEL
#include BLIT_MODEL
#endif

enum {
	SRC_ADDRESS = 0x1200, SRC_ORIGIN = 0x1210, STRETCH_FACTOR = 0x1220, DEST_ADDRESS = 0x1228, PATTERN_CONFIG = 0x123c,
	PATTERN_MASK = 0x1248, ROP = 0x125c, ALPHA_CONTROL = 0x127c, VR_CONFIG = 0x1294, VR_SOURCE_IMAGE = 0x1298,
	VR_SOURCE_ORIGIN = 0x12a0, SRC_ROTATION_HEIGHT = 0x12b8, GLOBAL_SRC_COLOR = 0x12c8, PE_DITHER = 0x12e8,
	ROT_ANGLE = 0x12bc, FILTER_KERNEL = 0x1800, SEMAPHORE = 0x3808, FLUSH_CACHE = 0x380c,
};
enum { BIT_BLT = 2, HOR_FILTER_BLT = 5, VER_FILTER_BLT = 6 };	/* DEST_CONFIG, bits 12 to 15 */
enum { COPY = 0x30cccc, BRUSH = 0x30f0f0 };	/* ROP4: the source, the pattern */

/*
 * How a drawn pixel S and the target T come together, S * first + T * (1 - alpha of S). "Alpha of S" can be that of the
 * pixel, the global one or both multiplied. The first factor cannot be the alpha of S. "Normal" there is the alpha of the
 * target, for which a global one can stand in. So the colours have to be multiplied beforehand, or by the core.
 */
enum { ONE = 1u << 24, TARGET_ALPHA = 2u << 24, REST = 3u << 28, GLOBAL_TARGET = 1u << 12, GLOBAL = 1u << 8, BOTH_ALPHAS = 2u << 8 };
enum { OPAQUE, SOLID, COLOUR, PICTURE, DIM_PICTURE, DIM, MASK };	/* SOLID, DIM: a picture without alpha. MASK: the first of three ways */
static const struct { uint32_t modes, multiply; } blends[] = {
	[SOLID] = { ONE | GLOBAL, 0 },			/* a plain copy would leave the unused byte as the alpha of the target */
	[COLOUR] = { ONE | REST | GLOBAL, 0 },
	[PICTURE] = { ONE | REST, 0 },
	[DIM_PICTURE] = { TARGET_ALPHA | GLOBAL_TARGET | REST | BOTH_ALPHAS, 0 },
	[DIM] = { TARGET_ALPHA | GLOBAL_TARGET | REST | GLOBAL, 0 },
	[MASK] = { ONE | REST | BOTH_ALPHAS, 1 },		/* the core multiplies with the alpha of the pixel */
	[MASK + 1] = { ONE | REST | BOTH_ALPHAS, 1 },		/* with both alphas */
	/* bit 27 makes it the alpha of S, on some cores. The alpha that a target with one gets is too small. */
	[MASK + 2] = { TARGET_ALPHA | 1u << 27 | REST | BOTH_ALPHAS, 0 },
};
enum { TAPS = 9, PHASES = 17, KERNEL_WORDS = (TAPS * PHASES + 1) / 2 };

#define WORDS 16384	/* the kernel takes twice as many */
#define TAIL 112		/* what end_job() needs */
#define RELOCS 256
#define PICTURES 32
#define PLAIN 256
#define PROOFS 1024	/* jobs that blit_wait() can look back on */
#define UPRIGHT ~0x000bb33fu	/* neither picture is turned or mirrored. A 0 in a mask bit writes */
#define BOTH(x, y) ((uint32_t)(x) | (uint32_t)(y) << 16)

struct blit {
	int card;
	uint32_t pipe, fence;
	int error, open, submitted;
	unsigned int words, relocs, pictures;
	size_t written;
	uint32_t jobs, proven;	/* handed over, and how many of them have been looked at */
	struct blit_picture to, plain, spare, half;	/* plain: a mask, 255 everywhere. spare: numbers of jobs, their copies by the core, a pixel to lose. half: between the passes of blit_scale() */
	/* What the core has been told in this job. 0 pictures, colours and commands are never valid, or come with a flag. */
	uint32_t source, source_format, target, command, rop, blend_colour, brush;
	int blend, brush_known, ratio[2], whole_step, mask_way;
	uint32_t stream[WORDS];
	struct drm_etnaviv_gem_submit_reloc reloc[RELOCS];
	struct drm_etnaviv_gem_submit_bo picture[PICTURES];
};

static void put(struct blit *b, uint32_t word) { b->stream[b->words++] = word; }

/* COUNT states follow. The core reads pairs of words, so an even count needs one more: see even(). */
static void load(struct blit *b, uint32_t address, unsigned int count) { put(b, 1u << 27 | count << 16 | address >> 2); }
static void even(struct blit *b) { if (b->words & 1) put(b, 0); }

static void put_picture(struct blit *b, const struct blit_picture *p, uint32_t use)
{
	unsigned int i;

	for (i = 0; i < b->pictures && b->picture[i].handle != p->handle; i++)
		;
	if (i == b->pictures)
		b->picture[b->pictures++] = (struct drm_etnaviv_gem_submit_bo){ .handle = p->handle };
	b->picture[i].flags |= use;
	b->reloc[b->relocs++] = (struct drm_etnaviv_gem_submit_reloc){ .submit_offset = b->words * 4, .reloc_idx = i };
	put(b, 0);
}

/* Without an alpha in the format the core ignores a global one, or takes the unused byte for it */
static uint32_t with_alpha(enum blit_format format) { return format == BLIT_XRGB8888 ? BLIT_ARGB8888 : format; }

static void set_source(struct blit *b, const struct blit_picture *p, uint32_t format, int sx, int sy)
{
	load(b, SRC_ADDRESS, 5);
	put_picture(b, p, ETNA_SUBMIT_BO_READ);
	put(b, p->stride);
	put(b, p->width);
	put(b, (format & 15) | format << 24);	/* absolute origin, from memory */
	put(b, BOTH(sx, sy));
	load(b, SRC_ROTATION_HEIGHT, 2);		/* and ROT_ANGLE */
	put(b, p->height);
	put(b, UPRIGHT);
	even(b);
	b->source = p->handle;
	b->source_format = format;
}

static void set_target(struct blit *b, const struct blit_picture *p, uint32_t command)
{
	load(b, DEST_ADDRESS, 4);
	put_picture(b, p, ETNA_SUBMIT_BO_WRITE);
	put(b, p->stride);
	put(b, 0);
	put(b, with_alpha(p->format) | command << 12);
	even(b);
	load(b, ROP + 4, 2);	/* CLIP_TOP_LEFT, CLIP_BOTTOM_RIGHT */
	put(b, 0);
	put(b, BOTH(p->width, p->height));
	even(b);
	b->target = p->handle;
	b->command = command;
}

static void set_rop(struct blit *b, uint32_t rop)
{
	if (b->rop == rop)
		return;
	load(b, ROP, 1);
	put(b, rop);
	b->rop = rop;
}

/* COLOUR as the core shall see it. Its alpha is the global one. */
static void set_blend(struct blit *b, int blend, uint32_t colour)
{
	if (b->blend == blend && (blend == OPAQUE || b->blend_colour == colour))
		return;
	load(b, ALPHA_CONTROL, 2);
	put(b, blend == OPAQUE ? 0 : 1 | (colour >> 24) << 16 | (colour >> 24) << 24);
	put(b, blends[blend].modes);
	even(b);
	if (blend != OPAQUE) {
		load(b, GLOBAL_SRC_COLOR, 3);	/* and GLOBAL_DEST_COLOR, COLOR_MULTIPLY_MODES */
		put(b, colour);
		put(b, colour & 0xff000000);
		put(b, blends[blend].multiply);
	}
	b->blend = blend;
	b->blend_colour = colour;
}

static uint32_t premultiplied(uint32_t argb)
{
	uint32_t a = argb >> 24, out = argb & 0xff000000;

	for (int s = 0; s < 24; s += 8)
		out |= ((argb >> s & 255) * a + 127) / 255 << s;
	return out;
}

static void draw(struct blit *b, int x, int y, int w, int h)
{
	put(b, 4u << 27 | 1u << 8);
	put(b, 0);
	put(b, BOTH(x, y));
	put(b, BOTH(x + w, y + h));
	for (int i = 0; i < 3; i++) {
		load(b, 4, 1);
		put(b, 0);
	}
}

static void flush(struct blit *b)
{
	load(b, FLUSH_CACHE, 1);
	put(b, 1u << 3);		/* the 2D pixel engine */
	load(b, SEMAPHORE, 1);
	put(b, 1u | 7u << 8);		/* from the front end to the pixel engine */
	put(b, 9u << 27);		/* STALL until it is there */
	put(b, 1u | 7u << 8);
}

static void start_job(struct blit *b)
{
	b->words = b->relocs = b->pictures = 0;
	b->source = b->target = b->command = b->rop = 0;
	b->blend = -1;
	b->brush_known = 0;
	b->ratio[0] = b->ratio[1] = -1;
	load(b, PE_DITHER, 2);
	put(b, ~0u);
	put(b, ~0u);
	even(b);
	load(b, ROT_ANGLE, 1);
	put(b, UPRIGHT);
}

static int submit(struct blit *b)
{
	struct drm_etnaviv_gem_submit s = {
		.pipe = b->pipe, .exec_state = ETNA_PIPE_2D, .nr_bos = b->pictures, .bos = (uintptr_t)b->picture, .nr_relocs = b->relocs,
		.relocs = (uintptr_t)b->reloc, .stream = (uintptr_t)b->stream, .stream_size = b->words * 4,
	};

	while (ioctl(b->card, DRM_IOCTL_ETNAVIV_GEM_SUBMIT, &s))
		if (errno != EINTR && errno != EAGAIN)
			return -errno;
	b->fence = s.fence;
	b->submitted = 1;
	return 0;
}

static void end_job(struct blit *b)
{
	uint32_t job = b->jobs + 1, place = job % PROOFS;

	/* The core copies the number of the job. Then once more: this core can keep the last pixel it was told to draw. */
	((volatile uint32_t *)b->spare.pixels)[place] = job;
	set_blend(b, OPAQUE, 0);
	set_rop(b, COPY);
	set_source(b, &b->spare, b->spare.format, place, 0);
	set_target(b, &b->spare, BIT_BLT);
	draw(b, place, 1, 1, 1);
	draw(b, 0, 2, 1, 1);
	flush(b);
	for (int i = 0; i < 20; i++) {
		put(b, 3u << 27);
		put(b, 0);
	}
	b->written += b->words;
	if (!b->error)
		b->error = submit(b);
	if (!b->error)
		b->jobs = job;
}

/* Room for one more draw with all of its set-up. A full job goes to the core, and the next one tells it everything again. */
static int room(struct blit *b, unsigned int words)
{
	if (!b->open && !b->error)
		b->error = -EINVAL;
	if (b->error)
		return 0;
	if (b->words + words + TAIL > WORDS || b->relocs + 6 > RELOCS || b->pictures + 4 > PICTURES) {
		end_job(b);
		start_job(b);
	}
	return !b->error;
}

static int cut(const struct blit *b, int *sx, int *sy, int *x, int *y, int *w, int *h)
{
	if (*x < 0) { *w += *x; *sx -= *x; *x = 0; }
	if (*y < 0) { *h += *y; *sy -= *y; *y = 0; }
	if (*w > b->to.width - *x)
		*w = b->to.width - *x;
	if (*h > b->to.height - *y)
		*h = b->to.height - *y;
	return *w > 0 && *h > 0;
}

static int inside(const struct blit_picture *p, int x, int y, int w, int h)
{
	return x >= 0 && y >= 0 && w > 0 && h > 0 && w <= p->width - x && h <= p->height - y;
}

static void take(struct blit *b, const struct blit_picture *from, int sx, int sy, int x, int y, int w, int h, int blend, uint32_t colour)
{
	uint32_t format = blend == OPAQUE ? from->format : with_alpha(from->format);

	if (!room(b, 64))
		return;
	if (!inside(from, sx, sy, w, h) || from->handle == b->to.handle) {
		b->error = -EINVAL;
		return;
	}
	if (b->target != b->to.handle || b->command != BIT_BLT)
		set_target(b, &b->to, BIT_BLT);
	set_rop(b, COPY);
	set_blend(b, blend, colour);
	if (b->source != from->handle || b->source_format != format) {
		set_source(b, from, format, sx, sy);
	} else {
		load(b, SRC_ORIGIN, 1);
		put(b, BOTH(sx, sy));
	}
	draw(b, x, y, w, h);
}

void blit_clear(struct blit *b, int x, int y, int w, int h, uint32_t argb)
{
	int sx = 0, sy = 0;

	if (!cut(b, &sx, &sy, &x, &y, &w, &h) || !room(b, 64))
		return;
	if (b->target != b->to.handle || b->command != BIT_BLT)
		set_target(b, &b->to, BIT_BLT);
	set_blend(b, OPAQUE, 0);
	set_rop(b, BRUSH);
	if (!b->brush_known || b->brush != argb) {
		load(b, PATTERN_MASK, 4);
		put(b, ~0u);
		put(b, ~0u);
		put(b, 0);
		put(b, argb);
		even(b);
		load(b, PATTERN_CONFIG, 1);
		put(b, 3u << 6);	/* one colour, take it over */
		b->brush = argb;
		b->brush_known = 1;
	}
	draw(b, x, y, w, h);
}

void blit_fill(struct blit *b, int x, int y, int w, int h, uint32_t argb)
{
	int sx = 0, sy = 0;

	if (argb >> 24 == 255)
		blit_clear(b, x, y, w, h, argb);
	if (argb >> 24 == 255 || !(argb >> 24) || !cut(b, &sx, &sy, &x, &y, &w, &h))
		return;
	/* The pattern cannot be blended: a mask in this colour */
	for (int top = 0; top < h; top += PLAIN)
		for (int left = 0; left < w; left += PLAIN)
			take(b, &b->plain, 0, 0, x + left, y + top, w - left < PLAIN ? w - left : PLAIN,
			     h - top < PLAIN ? h - top : PLAIN, COLOUR, premultiplied(argb));
}

void blit_mask(struct blit *b, const struct blit_picture *mask, int sx, int sy, int x, int y, int w, int h, uint32_t argb)
{
	if (mask->format != BLIT_A8 && !b->error)
		b->error = -EINVAL;
	if (argb >> 24 && cut(b, &sx, &sy, &x, &y, &w, &h))
		take(b, mask, sx, sy, x, y, w, h, MASK + b->mask_way, b->mask_way ? argb : premultiplied(argb));
}

void blit_copy(struct blit *b, const struct blit_picture *from, int sx, int sy, int x, int y, int w, int h, int alpha)
{
	int own = from->format == BLIT_ARGB8888, whole = b->to.format == BLIT_ARGB8888 ? SOLID : OPAQUE;
	int blend = alpha == 255 ? (own ? PICTURE : whole) : own ? DIM_PICTURE : DIM;

	if ((from->format == BLIT_A8 || alpha > 255) && !b->error)
		b->error = -EINVAL;
	if (alpha > 0 && cut(b, &sx, &sy, &x, &y, &w, &h))
		take(b, from, sx, sy, x, y, w, h, blend, (uint32_t)alpha << 24);
}

/*
 * Nine weights for each of 17 places of the wanted point between two pixels, from the edge to the middle of the
 * pixel under tap 4. A tent as wide as the step, so that a smaller picture takes every pixel into account.
 */
static void set_filter(struct blit *b, int from, int to)
{
	int16_t weight[KERNEL_WORDS * 2] = { 0 };
	float wide = from > to ? (float)from / to : 1;

	if (b->ratio[0] == from && b->ratio[1] == to)
		return;
	if (wide > 4)
		wide = 4;
	for (int phase = 0; phase < PHASES; phase++) {
		float raw[TAPS], sum = 0;
		int left = 1 << 14;

		for (int i = 0; i < TAPS; i++) {
			float away = i - 4 + 0.5f - phase / 32.0f;

			if (away < 0)
				away = -away;
			raw[i] = away < wide ? 1 - away / wide : 0;
			sum += raw[i];
		}
		for (int i = 0; i < TAPS; i++)
			left -= weight[phase * TAPS + i] = (int16_t)(raw[i] / sum * (1 << 14) + 0.5f);
		weight[phase * TAPS + 4] += (int16_t)left;	/* always 1.0 together */
	}
	load(b, FILTER_KERNEL, KERNEL_WORDS);
	for (int i = 0; i < KERNEL_WORDS; i++)
		put(b, (uint16_t)weight[2 * i] | (uint32_t)(uint16_t)weight[2 * i + 1] << 16);
	even(b);
	b->ratio[0] = from;
	b->ratio[1] = to;
}

static void filter(struct blit *b, const struct blit_picture *from, int sx, int sy, int sw, int sh, const struct blit_picture *to,
		   int x, int y, int w, int h, int down)
{
	set_filter(b, down ? sh : sw, down ? h : w);
	set_source(b, from, from->format, 0, 0);
	set_target(b, to, down ? VER_FILTER_BLT : HOR_FILTER_BLT);
	set_blend(b, OPAQUE, 0);
	set_rop(b, COPY);
	load(b, STRETCH_FACTOR, 2);
	put(b, down ? 1u << 16 : ((uint32_t)sw << 16) / w);
	put(b, down ? ((uint32_t)sh << 16) / h : 1u << 16);
	even(b);
	load(b, VR_SOURCE_IMAGE, 2);
	put(b, BOTH(sx, sy));
	put(b, BOTH(sx + sw, sy + sh));
	even(b);
	/* The middle of the first pixel. A new pixel of W is SW / W old ones wide. */
	load(b, VR_SOURCE_ORIGIN, 4);	/* and VR_TARGET_WINDOW */
	put(b, ((uint32_t)sx << 16) + (b->whole_step ? 0 : down ? 1u << 15 : ((uint32_t)sw << 15) / w));
	put(b, ((uint32_t)sy << 16) + (b->whole_step ? 0 : down ? ((uint32_t)sh << 15) / h : 1u << 15));
	put(b, BOTH(x, y));
	put(b, BOTH(x + w, y + h));
	even(b);
	load(b, VR_CONFIG, 1);
	put(b, down ? ~0xbu | 1 : ~0xbu);	/* go */
}

void blit_scale(struct blit *b, const struct blit_picture *from, int sx, int sy, int sw, int sh, int x, int y, int w, int h)
{
	int own = from->format == BLIT_ARGB8888;
	int fits = (own || b->to.format != BLIT_ARGB8888) && inside(from, sx, sy, sw, sh) && inside(&b->to, x, y, w, h) && from->handle != b->to.handle &&
		   from->format != BLIT_A8 && sw < 32768 && sh < 32768;

	if (!room(b, 320))
		return;
	if (!fits) {
		b->error = -EINVAL;
		return;
	}
	if (sh == h) {
		filter(b, from, sx, sy, sw, sh, &b->to, x, y, w, h, 0);
		return;
	}
	if (sw == w) {
		filter(b, from, sx, sy, sw, sh, &b->to, x, y, w, h, 1);
		return;
	}
	if (sw > b->half.width || h > b->half.height) {
		struct blit_picture larger;

		b->error = blit_make(b, &larger, sw > b->half.width ? sw : b->half.width, h > b->half.height ? h : b->half.height, BLIT_XRGB8888);
		if (b->error)
			return;
		blit_free(b, &b->half);
		b->half = larger;
		if (b->error)
			return;
	}
	b->half.format = own ? BLIT_ARGB8888 : BLIT_XRGB8888;
	filter(b, from, sx, sy, sw, sh, &b->half, 0, 0, sw, h, 1);
	flush(b);
	filter(b, &b->half, 0, 0, sw, h, &b->to, x, y, w, h, 0);
}

void blit_begin(struct blit *b, const struct blit_picture *to)
{
	b->error = b->open || !to->handle || to->format == BLIT_A8 ? -EINVAL : 0;
	b->open = 1;
	b->to = *to;
	b->written = 0;
	start_job(b);
}

int blit_end(struct blit *b)
{
	if (b->open && !b->error)
		end_job(b);
	else if (!b->open)
		b->error = -EINVAL;
	b->open = 0;
	return b->error;
}

size_t blit_words(const struct blit *b) { return b->written; }
void blit_scale_from_edge(struct blit *b, int on) { b->whole_step = on; }
void blit_mask_way(struct blit *b, int way) { b->mask_way = way; }

static struct drm_etnaviv_timespec until(int ms)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	t.tv_sec += ms / 1000;
	t.tv_nsec += ms % 1000 * 1000000L;
	if (t.tv_nsec >= 1000000000L) {
		t.tv_nsec -= 1000000000L;
		t.tv_sec++;
	}
	return (struct drm_etnaviv_timespec){ .tv_sec = t.tv_sec, .tv_nsec = t.tv_nsec };
}

int blit_wait(struct blit *b, int ms)
{
	struct drm_etnaviv_wait_fence w = { .pipe = b->pipe, .fence = b->fence, .timeout = until(ms) };
	int error = 0;

	if (!b->submitted)
		return 0;
	while (ioctl(b->card, DRM_IOCTL_ETNAVIV_WAIT_FENCE, &w))
		if (errno != EINTR)
			return -errno;
	/* The driver also calls a job done that hung and was thrown away. Then its number is missing. */
	if (b->jobs - b->proven > PROOFS)
		b->proven = b->jobs - PROOFS;
	while (b->proven != b->jobs && !error) {
		uint32_t job = ++b->proven, place = job % PROOFS;

		if ((((volatile uint32_t *)b->spare.pixels)[b->spare.stride / 4 + place] ^ job) & 0xffffff)
			error = -EIO;
	}
	b->proven = b->jobs;
	return error;
}

int blit_cpu_begin(struct blit *b, struct blit_picture *p, int write, int ms)
{
	struct drm_etnaviv_gem_cpu_prep prep = { .handle = p->handle, .op = write ? ETNA_PREP_WRITE : ETNA_PREP_READ, .timeout = until(ms) };

	while (ioctl(b->card, DRM_IOCTL_ETNAVIV_GEM_CPU_PREP, &prep))
		if (errno != EINTR)
			return -errno;
	return 0;
}

int blit_cpu_end(struct blit *b, struct blit_picture *p)
{
	struct drm_etnaviv_gem_cpu_fini fini = { .handle = p->handle };

	return ioctl(b->card, DRM_IOCTL_ETNAVIV_GEM_CPU_FINI, &fini) ? -errno : 0;
}

void blit_free(struct blit *b, struct blit_picture *p)
{
	struct drm_gem_close close = { .handle = p->handle };

	if (b->open && !b->error && p->handle && p->handle == b->to.handle)
		b->error = -EINVAL;	/* nothing left to draw into */
	for (unsigned int i = 0; b->open && !b->error && i < b->pictures; i++)
		if (b->picture[i].handle == p->handle) {	/* the core gets what is drawn so far, and the kernel keeps the memory for it */
			end_job(b);
			start_job(b);
		}
	if (p->pixels)
		munmap(p->pixels, p->size);
	if (p->handle)
		ioctl(b->card, DRM_IOCTL_GEM_CLOSE, &close);
	memset(p, 0, sizeof(*p));
}

static int bytes(enum blit_format format) { return format == BLIT_A8 ? 1 : format == BLIT_RGB565 ? 2 : 4; }

int blit_make(struct blit *b, struct blit_picture *p, int width, int height, enum blit_format format)
{
	uint32_t stride = ((uint32_t)width + 15 & ~15u) * bytes(format);
	struct drm_etnaviv_gem_new new = { .size = (uint64_t)stride * height, .flags = ETNA_BO_WC };
	struct drm_etnaviv_gem_info info = { 0 };
	int error;

	memset(p, 0, sizeof(*p));
	if (width < 1 || height < 1 || width > 8192 || height > 8192)
		return -EINVAL;
	if (ioctl(b->card, DRM_IOCTL_ETNAVIV_GEM_NEW, &new))
		return -errno;
	*p = (struct blit_picture){ .handle = new.handle, .stride = stride, .format = format, .width = width, .height = height, .size = new.size };
	info.handle = new.handle;
	if (!ioctl(b->card, DRM_IOCTL_ETNAVIV_GEM_INFO, &info)) {
		p->pixels = mmap(NULL, p->size, PROT_READ | PROT_WRITE, MAP_SHARED, b->card, info.offset);
		if (p->pixels != MAP_FAILED)
			return 0;
		p->pixels = NULL;
	}
	error = -errno;
	blit_free(b, p);
	return error;
}

int blit_import(struct blit *b, struct blit_picture *p, int dmabuf, int width, int height, uint32_t stride, enum blit_format format)
{
	struct drm_prime_handle prime = { .fd = dmabuf };

	memset(p, 0, sizeof(*p));
	if (width < 1 || height < 1 || width & 7 || stride < (uint32_t)width * bytes(format) || stride % (8 * bytes(format)) || format == BLIT_A8)
		return -EINVAL;
	if (ioctl(b->card, DRM_IOCTL_PRIME_FD_TO_HANDLE, &prime))
		return -errno;
	*p = (struct blit_picture){ .handle = prime.handle, .stride = stride, .format = format, .width = width, .height = height };
	return 0;
}

void blit_close(struct blit *b)
{
	if (!b)
		return;
	blit_free(b, &b->half);
	blit_free(b, &b->plain);
	blit_free(b, &b->spare);
	close(b->card);
	free(b);
}

struct blit *blit_open(void)
{
	static const char *const nodes[] = { "/dev/dri/renderD128", "/dev/dri/renderD129", "/dev/dri/card0", "/dev/dri/card1" };
	struct blit *b = calloc(1, sizeof(*b));
	int error = ENODEV;

	if (!b)
		return NULL;
	for (size_t i = 0; i < sizeof(nodes) / sizeof(*nodes); i++) {
		char name[16] = "";
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };

		b->card = open(nodes[i], O_RDWR | O_CLOEXEC);
		if (b->card < 0)
			continue;
		if (!ioctl(b->card, DRM_IOCTL_VERSION, &v) && !strcmp(name, "etnaviv"))
			for (b->pipe = 0; b->pipe < ETNA_MAX_PIPES; b->pipe++) {
				struct drm_etnaviv_param p = { .pipe = b->pipe, .param = ETNAVIV_PARAM_GPU_MODEL };

				if (!ioctl(b->card, DRM_IOCTL_ETNAVIV_GET_PARAM, &p) && p.value == 0x320)
					goto found;
			}
		close(b->card);
	}
	free(b);
	errno = error;
	return NULL;
found:
	error = blit_make(b, &b->spare, PROOFS, 3, BLIT_XRGB8888);
	if (!error)
		error = blit_make(b, &b->plain, PLAIN, PLAIN, BLIT_A8);
	if (!error)
		error = blit_cpu_begin(b, &b->plain, 1, 1000);
	if (!error) {
		memset(b->plain.pixels, 255, b->plain.size);
		error = blit_cpu_end(b, &b->plain);
	}
	if (error) {
		blit_close(b);
		errno = -error;
		return NULL;
	}
	return b;
}
