// SPDX-License-Identifier: GPL-2.0-only
/*
 * A model of the 2D core and of the etnaviv driver, to run blit2d.c on any computer.
 *
 * A job first goes through the driver's own command check (etnaviv_cmd_parser.c of the kernel), then its commands are
 * carried out the way the public register list describes them. Whatever that list does not allow ends the program:
 * unknown registers, pictures that are not there, pixels outside of them, reading what was just drawn without a
 * flush, a job without its last copy, or states of an earlier job that this one relies on.
 *
 * It shows that the commands say what they should. How the real core rounds, filters and dithers only an SP-16 can show.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <drm/drm.h>
#include <drm/etnaviv_drm.h>

typedef uint32_t u32;
typedef uint16_t u16;
struct device { int none; };
struct etnaviv_gpu { struct device *dev; };
static char said[256];
#define SAY(dev, ...) ((void)(dev), (void)snprintf(said, sizeof(said), __VA_ARGS__))
#define dev_err SAY
#define dev_warn_once SAY
#define dev_warn_ratelimited SAY
#define __init
#define __initconst
#define __must_check
#define ARRAY_SIZE(a) (sizeof(a) / sizeof(*(a)))
#define ALIGN(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define DECLARE_BITMAP(name, n) unsigned char name[n]
static void bitmap_set(unsigned char *map, unsigned int from, unsigned int n) { memset(map + from, 1, n); }
#define for_each_set_bit_from(bit, map, size) for (; (bit) < (size); (bit)++) if (!(map)[bit]) {} else
#include "parser.h"	/* the kernel's file without its #include lines */

#define DIE(...) do { printf("MODEL: " __VA_ARGS__); printf("\n"); exit(3); } while (0)
#define NEED(ok) do { if (!(ok)) DIE("line %d: %s", __LINE__, #ok); } while (0)

#define PICTURES 64
static struct { uint8_t *memory; size_t size; bool drawn; } pictures[PICTURES];	/* the handle is the place, 0 is none */
static u32 state[0x10000 / 4], where[0x10000 / 4];	/* where: the handle behind an address */
static bool known[0x10000 / 4];
static u32 fences;
static struct etnaviv_gpu gpu;
static unsigned long lazy;	/* BLIT_LAZY: the core keeps the last pixel of a job, and this many jobs have lost theirs */
static uint8_t *last_pixel;
static u32 before, last_bytes;
unsigned long model_draws, model_jobs, model_words;
int model_refuse;	/* this many jobs are not accepted */
static unsigned long hang;	/* BLIT_HANG: the number of a job that never runs */

static u32 get(u32 address)
{
	if (!known[address / 4])
		DIE("0x%04x is used but was not set in this job", address);
	return state[address / 4];
}

struct surface { uint8_t *memory; size_t size; u32 stride, format, handle; };

static struct surface surface(u32 address, u32 stride, u32 format)
{
	u32 handle = (get(address), where[address / 4]);

	NEED(handle && handle < PICTURES && pictures[handle].memory);
	NEED(format == 4 || format == 5 || format == 6 || format == 16);
	NEED(stride && !(stride >> 18));
	return (struct surface){ pictures[handle].memory, pictures[handle].size, stride, format, handle };
}

static uint8_t *at(const struct surface *s, u32 x, u32 y)
{
	u32 bytes = s->format == 16 ? 1 : s->format == 4 ? 2 : 4;
	size_t place = (size_t)y * s->stride + x * bytes;

	NEED(x * bytes + bytes <= s->stride && place + bytes <= s->size);
	return s->memory + place;
}

static u32 read_pixel(const struct surface *s, u32 x, u32 y)
{
	const uint8_t *p = at(s, x, y);
	u32 c;

	if (s->format == 16)	/* a mask takes its colour from GLOBAL_SRC_COLOR */
		return (u32)*p << 24 | (get(0x12c8) & 0xffffff);
	if (s->format == 4) {
		c = *(const uint16_t *)p;
		return (c >> 11) * 33 / 4 << 16 | (c >> 5 & 63) * 65 / 16 << 8 | (c & 31) * 33 / 4;
	}
	c = *(const u32 *)p;
	return c;	/* also the unused byte of a format without alpha */
}

static void write_pixel(const struct surface *s, u32 x, u32 y, u32 c)
{
	uint8_t *p = at(s, x, y);

	NEED(s->format != 16);
	last_pixel = p;
	last_bytes = s->format == 4 ? 2 : 4;
	memcpy(&before, p, last_bytes);
	if (s->format == 4)
		*(uint16_t *)p = (c >> 8 & 0xf800) | (c >> 5 & 0x7e0) | (c >> 3 & 31);
	else
		*(u32 *)p = c;
}

/*
 * The register list leaves open which alpha the core multiplies a colour with. BLIT_CORE: 0 that of the pixel, 1 that of the
 * pixel times the global one, 2 the bit does nothing for a mask, but bit 27 makes the first factor the alpha of the source.
 * What a factor means is taken from the X driver for this core: NORMAL (2) is the alpha of the other picture.
 */
static int core;

static u32 blend(u32 from, u32 from_format, u32 to, u32 to_format)
{
	u32 modes = get(0x1280), multiply = get(0x12d0), global = get(0x12c8) >> 24, other = get(0x12cc) >> 24;
	u32 pixel = from >> 24, a = pixel, first, rest, out = 0;

	NEED(from_format == 6 || from_format == 16 || modes >> 8 & 3);	/* or it has no alpha */

	NEED((modes & ~0x7f003300u) == 0 && multiply <= 1);
	NEED((get(0x127c) & ~0xffff0000u) == 1);
	if (modes >> 8 & 3) {
		NEED((modes >> 8 & 3) < 3 && from_format != 5);	/* or the unused byte is the alpha */
		a = (modes >> 8 & 3) == 1 ? global : (a * global + 127) / 255;
	}
	NEED((modes >> 12 & 3) < 2);
	if (modes >> 12 & 1)
		NEED(to_format != 5);	/* or the global alpha is ignored */
	first = modes >> 24 & 7;
	NEED(first == 1 || (first == 2 && (modes >> 12 & 1 || modes >> 27 & 1)));
	first = first == 1 ? 255 : modes >> 27 & 1 && core == 2 ? a : modes >> 12 & 1 ? other : to >> 24;
	NEED(modes >> 28 == 3 || modes >> 28 == 0);
	rest = modes >> 28 ? 255 - a : 0;
	for (int s = 0; s < 32; s += 8) {
		u32 c = s < 24 ? from >> s & 255 : a, v;	/* a global alpha takes the place of the other */

		if (multiply && s < 24 && core < 2)
			c = (c * (core ? a : pixel) + 127) / 255;
		v = (c * first + (to >> s & 255) * rest + 127) / 255;
		out |= (v > 255 ? 255 : v) << s;
	}
	return out;
}

static void upright(void)
{
	NEED((get(0x12bc) & 0xbb33f) == 0 && !(get(0x1208) >> 16) && !(get(0x1230) >> 16));	/* not turned, not mirrored */
}

static void draw(u32 topleft, u32 bottomright)
{
	u32 config = get(0x1234), x1 = topleft & 0xffff, y1 = topleft >> 16, x2 = bottomright & 0xffff, y2 = bottomright >> 16;
	struct surface to = surface(0x1228, get(0x122c), config & 31), from = { 0 };
	u32 rop = get(0x125c), cut1 = get(0x1260), cut2 = get(0x1264);
	bool brush = rop == 0x30f0f0, blended = get(0x127c) & 1;

	NEED(config >> 12 == 2);	/* BIT_BLT */
	NEED(brush || rop == 0x30cccc);
	NEED(x1 < x2 && y1 < y2);
	NEED(get(0x12e8) == ~0u && get(0x12ec) == ~0u);
	model_draws++;
	if (brush) {
		NEED(!blended && get(0x123c) == 0xc0 && get(0x1248) == ~0u && get(0x124c) == ~0u);
	} else {
		u32 source = get(0x120c);

		NEED((source & ~0x1f00000fu) == 0 && (source & 15) == (source >> 24 & 15));
		from = surface(0x1200, get(0x1204), source >> 24);
		NEED(!pictures[from.handle].drawn || from.handle == to.handle);
		NEED(from.format != 16 || blended);
		upright();
	}
	for (u32 y = y1; y < y2; y++)
		for (u32 x = x1; x < x2; x++) {
			u32 c;

			if (x < (cut1 & 0xffff) || x >= (cut2 & 0xffff) || y < cut1 >> 16 || y >= cut2 >> 16)
				continue;
			c = brush ? get(0x1254) : read_pixel(&from, (get(0x1210) & 0xffff) + x - x1, (get(0x1210) >> 16) + y - y1);
			write_pixel(&to, x, y, blended ? blend(c, from.format, read_pixel(&to, x, y), to.format) : c);
		}
	pictures[to.handle].drawn = true;
}

static int weight(int phase, int tap)
{
	int i = (phase > 16 ? 32 - phase : phase) * 9 + (phase > 16 ? 8 - tap : tap);

	return (int16_t)(get(0x1800 + i / 2 * 4) >> (i & 1) * 16);
}

static void scale(u32 kick)
{
	u32 config = get(0x1234), low = get(0x12a8), high = get(0x12ac), box1 = get(0x1298), box2 = get(0x129c);
	struct surface to = surface(0x1228, get(0x122c), config & 31), from = surface(0x1200, get(0x1204), get(0x120c) >> 24);
	bool down = kick & 1;

	NEED(!(kick & 8) && !(kick & 2) && config >> 12 == (down ? 6 : 5));
	NEED(!(get(0x127c) & 1) && !pictures[from.handle].drawn && from.format != 16);
	upright();
	for (u32 y = low >> 16; y < high >> 16; y++)
		for (u32 x = low & 0xffff; x < (high & 0xffff); x++) {
			u32 px = get(0x12a0) + (x - (low & 0xffff)) * get(0x1220), py = get(0x12a4) + (y - (low >> 16)) * get(0x1224);
			u32 place = down ? py : px, out = 0;
			int phase = place >> 11 & 31, sums[4] = { 0 };

			for (int tap = 0; tap < 9; tap++) {
				int line = (int)(place >> 16) + tap - 4, least = down ? box1 >> 16 : box1 & 0xffff, most = (down ? box2 >> 16 : box2 & 0xffff) - 1;
				u32 c;

				line = line < least ? least : line > most ? most : line;
				c = down ? read_pixel(&from, px >> 16, line) : read_pixel(&from, line, py >> 16);
				if (from.format != 6)	/* a byte without a meaning */
					c &= 0xffffff;
				for (int i = 0; i < 4; i++)
					sums[i] += (int)(c >> 8 * i & 255) * weight(phase, tap);
			}
			for (int i = 0; i < 4; i++) {
				int v = (sums[i] + (1 << 13)) >> 14;

				out |= (u32)(v < 0 ? 0 : v > 255 ? 255 : v) << 8 * i;
			}
			write_pixel(&to, x, y, out);
		}
	model_draws++;
	pictures[to.handle].drawn = true;
}

static bool allowed(u32 a)
{
	return a == 4 || (a >= 0x1200 && a < 0x1278) || (a >= 0x127c && a < 0x1284) || (a >= 0x1294 && a < 0x12b0) || (a >= 0x12b4 && a < 0x12c4) ||
	       (a >= 0x12c8 && a < 0x12d4) || (a >= 0x12e8 && a < 0x12f0) || (a >= 0x1800 && a < 0x1a00) || a == 0x3808 || a == 0x380c;
}

static void run(u32 *s, u32 n, const struct drm_etnaviv_gem_submit_reloc *r, u32 relocs, const struct drm_etnaviv_gem_submit_bo *bos)
{
	u32 i = 0, tail = 0, proof = 0, empty = 0, flushed = 0;	/* tail: how far the end of a job has come */
	bool drawing = false;

	memset(known, 0, sizeof(known));
	while (i < n) {
		u32 op = s[i] >> 27;

		NEED(!(i & 1));
		if (op == 1) {
			u32 count = s[i] >> 16 & 0x3ff, a = (s[i] & 0xffff) * 4;

			NEED(count && !(s[i] >> 26 & 1));
			for (u32 k = 1; k <= count; k++, a += 4) {
				if (!allowed(a))
					DIE("unknown register 0x%04x", a);
				state[a / 4] = s[i + k];
				known[a / 4] = true;
				if (relocs && r->submit_offset == (i + k) * 4) {
					bool writes = a == 0x1228;

					where[a / 4] = bos[r->reloc_idx].handle;
					NEED(!r->reloc_offset && bos[r->reloc_idx].flags & (writes ? ETNA_SUBMIT_BO_WRITE : ETNA_SUBMIT_BO_READ));
					r++;
					relocs--;
				}
				if (a == 0x1294)
					scale(s[i + k]);
				if (a == 0x380c) {
					NEED(s[i + k] == 8 && !drawing);
					flushed = 1;
				}
				if (a == 0x3808) {
					NEED(s[i + k] == 0x701 && flushed == 1);
					flushed = 2;
				}
				if (a == 4) {
					NEED(drawing && !s[i + k]);
					if (++empty == 3)
						drawing = false;
				} else {
					NEED(!drawing);
				}
			}
			i = ALIGN(i + 1 + count, 2);
		} else if (op == 4) {
			NEED((s[i] >> 8 & 255) == 1 && !drawing);	/* this core draws only the first rectangle of a copy */
			draw(s[i + 2], s[i + 3]);
			drawing = true;
			empty = 0;
			i += 4;
			/* its own pixel, in a picture that is not the target of anything else, after the number of the job */
			proof = where[0x1200 / 4] == where[0x1228 / 4] && s[i - 1] == s[i - 2] + (1u | 1u << 16) ? proof + (s[i - 2] >> 16 == proof + 1) : 0;
			tail = proof == 2;
			flushed = 0;
		} else if (op == 9) {
			NEED(s[i + 1] == 0x701 && flushed == 2);
			for (int k = 1; k < PICTURES; k++)
				pictures[k].drawn = false;
			if (tail == 1)
				tail = 2;
			i += 2;
		} else {
			NEED(op == 3);
			if (tail >= 2)
				tail++;
			i += 2;
		}
	}
	NEED(i == n && tail == 22 && !relocs);
	if (lazy) {
		memcpy(last_pixel, &before, last_bytes);
		lazy++;
	}
	model_jobs++;
	model_words += n;
}

int model_ioctl(int card, unsigned long request, void *arg)
{
	(void)card;
	switch (request) {
	case DRM_IOCTL_VERSION:
		strcpy(((struct drm_version *)arg)->name, "etnaviv");
		etnaviv_validate_init();
		return 0;
	case DRM_IOCTL_ETNAVIV_GET_PARAM: {
		struct drm_etnaviv_param *p = arg;

		p->value = p->pipe == 1 ? 0x320 : 0x2000;
		return 0;
	}
	case DRM_IOCTL_ETNAVIV_GEM_NEW: {
		struct drm_etnaviv_gem_new *new = arg;
		int i = 1;

		NEED(new->flags == ETNA_BO_WC && new->size);
		while (i < PICTURES && pictures[i].memory)
			i++;
		NEED(i < PICTURES);
		pictures[i].size = new->size;	/* the real one rounds up to pages, so a fault here is one there only sometimes */
		pictures[i].memory = malloc(new->size);
		memset(pictures[i].memory, 0xa5, new->size);
		new->handle = i;
		return 0;
	}
	case DRM_IOCTL_ETNAVIV_GEM_INFO: {
		struct drm_etnaviv_gem_info *info = arg;

		info->offset = (uint64_t)info->handle << 12;
		return 0;
	}
	case DRM_IOCTL_GEM_CLOSE: {
		struct drm_gem_close *gone = arg;

		NEED(gone->handle < PICTURES && pictures[gone->handle].memory);
		free(pictures[gone->handle].memory);
		pictures[gone->handle].memory = NULL;
		return 0;
	}
	case DRM_IOCTL_ETNAVIV_GEM_SUBMIT: {
		struct drm_etnaviv_gem_submit *s = arg;
		struct drm_etnaviv_gem_submit_reloc *r = (void *)(uintptr_t)s->relocs;
		u32 *copy = malloc(s->stream_size + 1), last = 0, n = s->stream_size / 4;

		NEED(s->pipe == 1 && s->exec_state == ETNA_PIPE_2D && !(s->stream_size & 7) && s->stream_size <= 128 << 10 && !s->flags);
		memcpy(copy, (void *)(uintptr_t)s->stream, s->stream_size);
		for (u32 i = 0; i < s->nr_relocs; i++) {
			NEED(!(r[i].submit_offset & 3) && r[i].submit_offset / 4 < n && r[i].submit_offset / 4 >= last && r[i].reloc_idx < s->nr_bos);
			last = r[i].submit_offset / 4;
		}
		if (!etnaviv_cmd_validate_one(&gpu, copy, n, r, s->nr_relocs) || *said)
			DIE("the kernel says: %s", said);
		for (u32 i = 0; i < s->nr_bos; i++)
			for (u32 k = 0; k < i; k++)
				NEED(((struct drm_etnaviv_gem_submit_bo *)(uintptr_t)s->bos)[i].handle != ((struct drm_etnaviv_gem_submit_bo *)(uintptr_t)s->bos)[k].handle);
		if (model_refuse) {
			free(copy);
			model_refuse--;
			errno = ENOMEM;
			return -1;
		}
		if (model_jobs + 1 == hang)	/* thrown away by the driver, which still calls it done */
			model_jobs++;
		else
			run(copy, n, r, s->nr_relocs, (void *)(uintptr_t)s->bos);
		free(copy);
		s->fence = ++fences;
		return 0;
	}
	case DRM_IOCTL_ETNAVIV_WAIT_FENCE:
		NEED(((struct drm_etnaviv_wait_fence *)arg)->fence == fences);
		return 0;
	case DRM_IOCTL_ETNAVIV_GEM_CPU_PREP:
	case DRM_IOCTL_ETNAVIV_GEM_CPU_FINI:
		return 0;
	}
	DIE("unknown call %lx", request);
}

int model_open(const char *path, int flags, ...)
{
	(void)path; (void)flags;
	if (getenv("BLIT_CORE"))
		core = atoi(getenv("BLIT_CORE"));
	lazy = getenv("BLIT_LAZY") != NULL;
	hang = getenv("BLIT_HANG") ? atoi(getenv("BLIT_HANG")) : 0;
	return 3;
}
int model_close(int card) { (void)card; return 0; }
int model_munmap(void *at, size_t size) { (void)at; (void)size; return 0; }

void *model_mmap(void *at, size_t size, int prot, int flags, int card, off_t offset)
{
	(void)at; (void)prot; (void)flags; (void)card;
	NEED(offset >> 12 < PICTURES && size == pictures[offset >> 12].size);
	return pictures[offset >> 12].memory;
}
