/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-splash.c - show an app's splash BMP on the 6.12 framebuffer
 * (SP-16 boot contract 0.2, sections 2.1 and 6.4 step 2).
 *
 * Input: an uncompressed Windows BMP, 24 or 32 bits per pixel (BI_RGB, or
 * BI_BITFIELDS with the usual 8:8:8 masks), bottom-up or top-down, normally
 * 800x480. It is centred (cropped if larger) on a black screen.
 * Output: /dev/fb0 in whatever 16/24/32 bpp format the driver reports.
 *
 * Usage:
 *   sp16-splash [--fb /dev/fb0] [--release FILE [--wait-ms N]] FILE.bmp
 *   sp16-splash --fb FILE --geometry WxHxBPP FILE.bmp   (tests: a plain file as
 *                                                          RGB565 or XRGB8888)
 * Exit: 0 shown, 1 bad or unreadable BMP (nothing drawn), 2 usage, 3 fb error.
 *
 * --release FILE: the kernel keeps the boot display (imx_ipu_v3.
 * boot_display_hold_ms, kernel/patches/0090): once the picture is read and
 * checked, "0" is written to FILE (only when it holds a number other than 0),
 * which lets the display driver start; the picture is drawn as soon as the
 * framebuffer is there (--wait-ms, default 3000), so the old picture is
 * replaced by this one with as little black in between as possible. A bad BMP
 * still releases the display (exit 1).
 */

#define _XOPEN_SOURCE 700

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define SP16_SPLASH_MAX_FILE (16U * 1024U * 1024U)
#define SP16_SPLASH_MAX_DIM 4096

struct fbfmt {
	uint32_t w, h, bpp, stride;
	uint32_t roff, rlen, goff, glen, boff, blen;
};

static uint32_t le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

/* "0" into the hold parameter, if it holds a number other than 0 */
static void release_hold(const char *path)
{
	char buf[32];
	ssize_t n;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		return;
	}
	n = read(fd, buf, sizeof(buf) - 1U);
	close(fd);
	if (n <= 0) {
		return;
	}
	buf[n] = '\0';
	if (strtoul(buf, NULL, 10) == 0UL) {
		return;
	}
	fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0 || write(fd, "0\n", 2) != 2) {
		fprintf(stderr, "sp16-splash: cannot release the display hold (%s)\n", path);
	}
	if (fd >= 0) {
		close(fd);
	}
}

/* the framebuffer device, waiting for it up to wait_ms (it appears once the
 * display driver has started) */
static int open_fb(const char *fbdev, long wait_ms)
{
	struct timespec ts = { 0, 10L * 1000L * 1000L };
	long waited = 0L;
	int fd;

	for (;;) {
		fd = open(fbdev, O_RDWR | O_CLOEXEC);
		if (fd >= 0 || errno != ENOENT || waited >= wait_ms) {
			return fd;
		}
		(void)nanosleep(&ts, NULL);
		waited += 10L;
	}
}

static int read_file(const char *path, uint8_t **out, size_t *out_len)
{
	struct stat st;
	uint8_t *buf;
	size_t total = 0U;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0) {
		fprintf(stderr, "sp16-splash: open %s: %s\n", path, strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 54 ||
	    (uint64_t)st.st_size > SP16_SPLASH_MAX_FILE) {
		fprintf(stderr, "sp16-splash: %s: not a BMP-sized regular file\n", path);
		close(fd);
		return -1;
	}
	buf = malloc((size_t)st.st_size);
	if (buf == NULL) {
		close(fd);
		return -1;
	}
	while (total < (size_t)st.st_size) {
		ssize_t n = read(fd, buf + total, (size_t)st.st_size - total);
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n <= 0) {
			free(buf);
			close(fd);
			return -1;
		}
		total += (size_t)n;
	}
	close(fd);
	*out = buf;
	*out_len = total;
	return 0;
}

struct bmp {
	const uint8_t *px;
	int32_t w, h;
	int top_down;
	uint32_t bpp, row_bytes;
};

static int parse_bmp(const uint8_t *d, size_t len, struct bmp *b)
{
	uint32_t off, hdr, comp;
	int32_t h;
	uint64_t need;

	if (len < 54U || d[0] != 'B' || d[1] != 'M') {
		return -1;
	}
	off = le32(d + 10);
	hdr = le32(d + 14);
	if (hdr < 40U || 14U + (uint64_t)hdr > len) {
		return -1;
	}
	b->w = (int32_t)le32(d + 18);
	h = (int32_t)le32(d + 22);
	if (le16(d + 26) != 1U) {
		return -1;
	}
	b->bpp = le16(d + 28);
	comp = le32(d + 30);
	if (b->bpp != 24U && b->bpp != 32U) {
		return -1;
	}
	if (comp == 3U) {
		/* BI_BITFIELDS: only the plain X8R8G8B8 layout */
		if (b->bpp != 32U || 14U + 40U + 12U > len ||
		    le32(d + 54) != 0x00FF0000U || le32(d + 58) != 0x0000FF00U ||
		    le32(d + 62) != 0x000000FFU) {
			return -1;
		}
	} else if (comp != 0U) {
		return -1;
	}
	if (h == INT32_MIN || b->w <= 0 || b->w > SP16_SPLASH_MAX_DIM || h == 0) {
		return -1;
	}
	b->top_down = h < 0;
	b->h = h < 0 ? -h : h;
	if (b->h > SP16_SPLASH_MAX_DIM) {
		return -1;
	}
	b->row_bytes = (((uint32_t)b->w * b->bpp + 31U) / 32U) * 4U;
	need = (uint64_t)off + (uint64_t)b->row_bytes * (uint64_t)b->h;
	if (off < 14U + hdr || need > len) {
		return -1;
	}
	b->px = d + off;
	return 0;
}

static uint32_t pack(const struct fbfmt *f, uint8_t r, uint8_t g, uint8_t bl)
{
	return ((uint32_t)(r >> (8U - f->rlen)) << f->roff) |
	       ((uint32_t)(g >> (8U - f->glen)) << f->goff) |
	       ((uint32_t)(bl >> (8U - f->blen)) << f->boff);
}

static void put_px(uint8_t *line, uint32_t x, const struct fbfmt *f, uint32_t v)
{
	if (f->bpp == 16U) {
		line[2U * x] = (uint8_t)v;
		line[2U * x + 1U] = (uint8_t)(v >> 8);
	} else if (f->bpp == 24U) {
		line[3U * x] = (uint8_t)v;
		line[3U * x + 1U] = (uint8_t)(v >> 8);
		line[3U * x + 2U] = (uint8_t)(v >> 16);
	} else {
		line[4U * x] = (uint8_t)v;
		line[4U * x + 1U] = (uint8_t)(v >> 8);
		line[4U * x + 2U] = (uint8_t)(v >> 16);
		line[4U * x + 3U] = (uint8_t)(v >> 24);
	}
}

static void render(uint8_t *fbmem, const struct fbfmt *f, const struct bmp *b)
{
	uint32_t y, x;
	int32_t ox = ((int32_t)f->w - b->w) / 2;
	int32_t oy = ((int32_t)f->h - b->h) / 2;
	uint32_t bypp = b->bpp / 8U;

	for (y = 0U; y < f->h; y++) {
		uint8_t *line = fbmem + (size_t)y * f->stride;
		int32_t sy = (int32_t)y - oy;

		memset(line, 0, (size_t)f->w * (f->bpp / 8U));
		if (sy < 0 || sy >= b->h) {
			continue;
		}
		{
			uint32_t row = b->top_down ? (uint32_t)sy : (uint32_t)(b->h - 1 - sy);
			const uint8_t *src = b->px + (size_t)row * b->row_bytes;
			for (x = 0U; x < f->w; x++) {
				int32_t sx = (int32_t)x - ox;
				const uint8_t *p;
				if (sx < 0 || sx >= b->w) {
					continue;
				}
				p = src + (size_t)sx * bypp; /* B, G, R[, X] */
				put_px(line, x, f, pack(f, p[2], p[1], p[0]));
			}
		}
	}
}

static int parse_geometry(const char *s, struct fbfmt *f)
{
	unsigned int w, h, bpp;

	if (sscanf(s, "%ux%ux%u", &w, &h, &bpp) != 3 || w == 0U || h == 0U ||
	    w > 4096U || h > 4096U || (bpp != 16U && bpp != 32U)) {
		return -1;
	}
	f->w = w;
	f->h = h;
	f->bpp = bpp;
	f->stride = w * (bpp / 8U);
	if (bpp == 16U) {
		f->roff = 11U; f->rlen = 5U; f->goff = 5U; f->glen = 6U; f->boff = 0U; f->blen = 5U;
	} else {
		f->roff = 16U; f->rlen = 8U; f->goff = 8U; f->glen = 8U; f->boff = 0U; f->blen = 8U;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *fbdev = "/dev/fb0";
	const char *geometry = NULL;
	const char *file = NULL;
	const char *release = NULL;
	long wait_ms = 3000L;
	struct fbfmt f;
	struct bmp b;
	uint8_t *data = NULL;
	size_t len = 0U;
	size_t maplen;
	uint8_t *fbmem;
	int fd;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--fb") == 0 && i + 1 < argc) {
			fbdev = argv[++i];
		} else if (strcmp(argv[i], "--geometry") == 0 && i + 1 < argc) {
			geometry = argv[++i];
		} else if (strcmp(argv[i], "--release") == 0 && i + 1 < argc) {
			release = argv[++i];
		} else if (strcmp(argv[i], "--wait-ms") == 0 && i + 1 < argc) {
			wait_ms = strtol(argv[++i], NULL, 10);
			if (wait_ms < 0L || wait_ms > 60000L) {
				wait_ms = 3000L;
			}
		} else if (argv[i][0] != '-' && file == NULL) {
			file = argv[i];
		} else {
			file = NULL;
			break;
		}
	}
	if (file == NULL) {
		fprintf(stderr, "Usage: %s [--fb DEV] [--geometry WxHxBPP] [--release FILE [--wait-ms N]] FILE.bmp\n",
			argv[0]);
		if (release != NULL) {
			release_hold(release);
		}
		return 2;
	}

	if (read_file(file, &data, &len) != 0 || parse_bmp(data, len, &b) != 0) {
		fprintf(stderr, "sp16-splash: %s: not a 24/32-bit uncompressed BMP\n", file);
		free(data);
		if (release != NULL) {
			release_hold(release);
		}
		return 1;
	}

	memset(&f, 0, sizeof(f));
	if (release != NULL) {
		release_hold(release);
	}
	fd = open_fb(fbdev, release != NULL ? wait_ms : 0L);
	if (fd < 0) {
		fprintf(stderr, "sp16-splash: open %s: %s\n", fbdev, strerror(errno));
		free(data);
		return 3;
	}
	if (geometry != NULL) {
		if (parse_geometry(geometry, &f) != 0) {
			fprintf(stderr, "sp16-splash: bad --geometry\n");
			close(fd);
			free(data);
			return 2;
		}
	} else {
		struct fb_var_screeninfo v;
		struct fb_fix_screeninfo fx;
		if (ioctl(fd, FBIOGET_VSCREENINFO, &v) != 0 ||
		    ioctl(fd, FBIOGET_FSCREENINFO, &fx) != 0) {
			fprintf(stderr, "sp16-splash: %s is not a framebuffer\n", fbdev);
			close(fd);
			free(data);
			return 3;
		}
		f.w = v.xres;
		f.h = v.yres;
		f.bpp = v.bits_per_pixel;
		f.stride = fx.line_length;
		f.roff = v.red.offset; f.rlen = v.red.length;
		f.goff = v.green.offset; f.glen = v.green.length;
		f.boff = v.blue.offset; f.blen = v.blue.length;
		if ((f.bpp != 16U && f.bpp != 24U && f.bpp != 32U) ||
		    f.rlen == 0U || f.rlen > 8U || f.glen == 0U || f.glen > 8U ||
		    f.blen == 0U || f.blen > 8U || f.w == 0U || f.h == 0U ||
		    f.stride < f.w * (f.bpp / 8U) ||
		    (uint64_t)f.stride * f.h > (uint64_t)fx.smem_len) {
			fprintf(stderr, "sp16-splash: unsupported fb format %ux%u %u bpp\n",
				f.w, f.h, f.bpp);
			close(fd);
			free(data);
			return 3;
		}
	}

	maplen = (size_t)f.stride * f.h;
	fbmem = MAP_FAILED;
	if (geometry == NULL) {
		fbmem = mmap(NULL, maplen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	}
	if (fbmem == MAP_FAILED) {
		/* a plain file (tests) or no mmap: draw in RAM and write it out */
		uint8_t *tmp = calloc(1U, maplen);
		size_t done = 0U;
		if (tmp == NULL) {
			close(fd);
			free(data);
			return 3;
		}
		render(tmp, &f, &b);
		while (done < maplen) {
			ssize_t n = pwrite(fd, tmp + done, maplen - done, (off_t)done);
			if (n < 0 && errno == EINTR) {
				continue;
			}
			if (n <= 0) {
				break;
			}
			done += (size_t)n;
		}
		free(tmp);
		close(fd);
		free(data);
		if (done != maplen) {
			fprintf(stderr, "sp16-splash: write %s failed\n", fbdev);
			return 3;
		}
	} else {
		render(fbmem, &f, &b);
		(void)msync(fbmem, maplen, MS_SYNC);
		munmap(fbmem, maplen);
		{
			/* 6.12 has no fbcon (kernel/configs/sp16.config), so
			 * nothing has set the mode yet: show page 0 (fb0 is
			 * two pages tall) and switch the display on. */
			struct fb_var_screeninfo v;
			if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0) {
				v.xoffset = 0U;
				v.yoffset = 0U;
				(void)ioctl(fd, FBIOPAN_DISPLAY, &v);
			}
			(void)ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
		}
		close(fd);
		free(data);
	}
	printf("SP16_SPLASH_SHOWN: %dx%d on %ux%u %u bpp\n", b.w, b.h, f.w, f.h, f.bpp);
	return 0;
}
