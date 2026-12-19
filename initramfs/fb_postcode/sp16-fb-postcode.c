/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-fb-postcode.c - CLI for painting /dev/fb0 postcode bands and querying
 *                      the active DISP3 BG physical framebuffer address.
 */

#define _POSIX_C_SOURCE 200809L

#include "fb_postcode.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static int has_prefix(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

static const char *skip_slash_dot(const char *p)
{
	while (p[0] != '\0') {
		if (p[0] == '/') {
			p++;
			continue;
		}
		if (p[0] == '.' && (p[1] == '/' || p[1] == '\0')) {
			p++;
			continue;
		}
		break;
	}
	return p;
}

static int is_forbidden_target(const char *path)
{
	static const char *const blocked_dev[] = {
		"mtd",
		"ubi",
		"mmcblk0",
		"subucom_spi0.0",
		"ttymxc1",
		"gpiodrv",
		"watchdog",
		"mem",
		"kmem"
	};
	size_t i;
	size_t seg_start;
	const char *cursor;

	if (path == NULL || path[0] == '\0') {
		return 1;
	}

	seg_start = 0U;
	for (i = 0U; path[i] != '\0'; i++) {
		unsigned char ch = (unsigned char)path[i];
		if (ch < 0x20U || ch > 0x7EU) {
			return 1;
		}
		if (path[i] == '/') {
			if ((i - seg_start) == 2U &&
			    path[seg_start] == '.' &&
			    path[seg_start + 1U] == '.') {
				return 1;
			}
			seg_start = i + 1U;
		}
	}
	if ((i - seg_start) == 2U &&
	    path[seg_start] == '.' &&
	    path[seg_start + 1U] == '.') {
		return 1;
	}

	cursor = skip_slash_dot(path);
	if (has_prefix(cursor, "dev") && cursor[3] == '/') {
		cursor = skip_slash_dot(cursor + 4);
		for (i = 0U; i < sizeof(blocked_dev) / sizeof(blocked_dev[0]); i++) {
			if (has_prefix(cursor, blocked_dev[i])) {
				return 1;
			}
		}
	} else if (has_prefix(cursor, "sys") && cursor[3] == '/') {
		cursor = skip_slash_dot(cursor + 4);
		if (has_prefix(cursor, "class") && cursor[5] == '/') {
			cursor = skip_slash_dot(cursor + 6);
			if (has_prefix(cursor, "backlight") && cursor[9] == '/') {
				cursor = skip_slash_dot(cursor + 10);
				if (has_prefix(cursor, "backlight")) {
					return 1;
				}
			}
		}
	}

	return 0;
}

static void print_usage(const char *prog)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s --band <0|1|2|3|4|5|err> [--fb /dev/fb0 | --file <path>] [--pan-reset]\n"
		"  %s --query-paddr [--fb /dev/fb0] [--pan-reset]\n",
		prog, prog);
}

static int open_and_check_fb(const char *fb_path, int flags, int pan_reset,
			     struct fb_fix_screeninfo *finfo,
			     struct fb_var_screeninfo *vinfo)
{
	struct stat st;
	int fd;

	if (is_forbidden_target(fb_path)) {
		fprintf(stderr, "error: forbidden target path '%s'\n", fb_path);
		return -EINVAL;
	}

	fd = open(fb_path, flags | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "error: open('%s'): %s\n", fb_path, strerror(errno));
		return -errno;
	}

	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "error: fstat('%s'): %s\n", fb_path, strerror(errno));
		close(fd);
		return -errno;
	}

	if (!S_ISCHR(st.st_mode)) {
		fprintf(stderr, "error: '%s' is not a character device\n", fb_path);
		close(fd);
		return -EINVAL;
	}

	if (ioctl(fd, FBIOGET_FSCREENINFO, finfo) < 0) {
		fprintf(stderr, "error: FBIOGET_FSCREENINFO('%s'): %s\n",
			fb_path, strerror(errno));
		close(fd);
		return -errno;
	}

	if (ioctl(fd, FBIOGET_VSCREENINFO, vinfo) < 0) {
		fprintf(stderr, "error: FBIOGET_VSCREENINFO('%s'): %s\n",
			fb_path, strerror(errno));
		close(fd);
		return -errno;
	}

	if (pan_reset) {
		vinfo->xoffset = 0U;
		vinfo->yoffset = 0U;
		if (ioctl(fd, FBIOPAN_DISPLAY, vinfo) < 0) {
			fprintf(stderr, "error: FBIOPAN_DISPLAY('%s'): %s\n",
				fb_path, strerror(errno));
			close(fd);
			return -errno;
		}
	}

	return fd;
}

static int run_query_paddr(const char *fb_path, int pan_reset)
{
	struct fb_fix_screeninfo finfo;
	struct fb_var_screeninfo vinfo;
	char cmdline[32];
	int fd;
	int rc;

	fd = open_and_check_fb(fb_path, pan_reset ? O_RDWR : O_RDONLY,
			       pan_reset, &finfo, &vinfo);
	if (fd < 0) {
		return 1;
	}
	close(fd);

	rc = sp16_fb_format_paddr_cmdline((uint32_t)finfo.smem_start,
					  cmdline, sizeof(cmdline));
	if (rc != 0) {
		fprintf(stderr, "error: invalid smem_start 0x%08lx\n",
			(unsigned long)finfo.smem_start);
		return 1;
	}

	printf("%s\n", cmdline);
	return 0;
}

static int paint_mapped_fd(int fd, const char *path, enum sp16_fb_band band, int sync_file)
{
	void *map;
	int rc;

	map = mmap(NULL, (size_t)SP16_FB_SMEM_LEN, PROT_READ | PROT_WRITE,
		   MAP_SHARED, fd, (off_t)0);
	if (map == MAP_FAILED) {
		fprintf(stderr, "error: mmap('%s'): %s\n", path, strerror(errno));
		return 1;
	}

	rc = sp16_fb_paint_band((uint8_t *)map, (size_t)SP16_FB_SMEM_LEN, band);
	if (rc != 0) {
		fprintf(stderr, "error: sp16_fb_paint_band failed (%d)\n", rc);
		munmap(map, (size_t)SP16_FB_SMEM_LEN);
		return 1;
	}

	if (sync_file) {
		if (msync(map, (size_t)SP16_FB_SMEM_LEN, MS_SYNC) < 0) {
			fprintf(stderr, "error: msync('%s'): %s\n",
				path, strerror(errno));
			munmap(map, (size_t)SP16_FB_SMEM_LEN);
			return 1;
		}
	}

	munmap(map, (size_t)SP16_FB_SMEM_LEN);

	if (sync_file && fsync(fd) < 0) {
		fprintf(stderr, "error: fsync('%s'): %s\n", path, strerror(errno));
		return 1;
	}

	return 0;
}

static int run_paint_file(const char *file_path, enum sp16_fb_band band)
{
	struct stat st;
	int fd;
	int ret;

	if (is_forbidden_target(file_path)) {
		fprintf(stderr, "error: forbidden target path '%s'\n", file_path);
		return 1;
	}

	fd = open(file_path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "error: open('%s'): %s\n", file_path, strerror(errno));
		return 1;
	}

	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "error: fstat('%s'): %s\n", file_path, strerror(errno));
		close(fd);
		return 1;
	}

	if (!S_ISREG(st.st_mode)) {
		fprintf(stderr, "error: '%s' is not a regular file\n", file_path);
		close(fd);
		return 1;
	}

	if (st.st_size < (off_t)SP16_FB_SMEM_LEN) {
		fprintf(stderr,
			"error: file '%s' size %lld is smaller than %u bytes\n",
			file_path, (long long)st.st_size, SP16_FB_SMEM_LEN);
		close(fd);
		return 1;
	}

	ret = paint_mapped_fd(fd, file_path, band, 1);
	close(fd);
	return ret;
}

static int run_paint_fb(const char *fb_path, enum sp16_fb_band band, int pan_reset)
{
	struct fb_fix_screeninfo finfo;
	struct fb_var_screeninfo vinfo;
	int fd;
	int ret;

	fd = open_and_check_fb(fb_path, O_RDWR, pan_reset, &finfo, &vinfo);
	if (fd < 0) {
		return 1;
	}

	if (finfo.smem_len < SP16_FB_SMEM_LEN ||
	    finfo.line_length != SP16_FB_STRIDE ||
	    vinfo.xres != SP16_FB_WIDTH ||
	    vinfo.yres != SP16_FB_HEIGHT ||
	    vinfo.bits_per_pixel != SP16_FB_BPP) {
		fprintf(stderr,
			"error: unexpected fb geometry (%ux%u @ %ubpp, stride=%u, smem=%u)\n",
			(unsigned int)vinfo.xres, (unsigned int)vinfo.yres,
			(unsigned int)vinfo.bits_per_pixel,
			(unsigned int)finfo.line_length,
			(unsigned int)finfo.smem_len);
		close(fd);
		return 1;
	}

	ret = paint_mapped_fd(fd, fb_path, band, 0);
	if (ret == 0) {
		/* No fbcon on 6.12: show page 0 and switch the display on
		 * (the fbdev emulation's first modeset). Harmless on stock. */
		vinfo.xoffset = 0U;
		vinfo.yoffset = 0U;
		(void)ioctl(fd, FBIOPAN_DISPLAY, &vinfo);
		(void)ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
	}
	close(fd);
	return ret;
}

int main(int argc, char **argv)
{
	const char *band_arg = NULL;
	const char *fb_path = NULL;
	const char *file_path = NULL;
	int query_paddr = 0;
	int pan_reset = 0;
	int i;
	enum sp16_fb_band band;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--band") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			band_arg = argv[++i];
		} else if (strcmp(argv[i], "--fb") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			fb_path = argv[++i];
		} else if (strcmp(argv[i], "--file") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			file_path = argv[++i];
		} else if (strcmp(argv[i], "--query-paddr") == 0) {
			query_paddr = 1;
		} else if (strcmp(argv[i], "--pan-reset") == 0) {
			pan_reset = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_usage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			print_usage(argv[0]);
			return 1;
		}
	}

	if (query_paddr && band_arg != NULL) {
		fprintf(stderr, "error: --query-paddr and --band are mutually exclusive\n");
		return 1;
	}
	if (!query_paddr && band_arg == NULL) {
		print_usage(argv[0]);
		return 1;
	}
	if (fb_path != NULL && file_path != NULL) {
		fprintf(stderr, "error: --fb and --file are mutually exclusive\n");
		return 1;
	}
	if (query_paddr && file_path != NULL) {
		fprintf(stderr, "error: --query-paddr cannot be combined with --file\n");
		return 1;
	}

	if (query_paddr) {
		return run_query_paddr(fb_path != NULL ? fb_path : "/dev/fb0", pan_reset);
	}

	if (sp16_fb_parse_band_name(band_arg, &band) != 0) {
		fprintf(stderr, "error: invalid band '%s'\n", band_arg);
		return 1;
	}

	if (file_path != NULL) {
		return run_paint_file(file_path, band);
	}

	return run_paint_fb(fb_path != NULL ? fb_path : "/dev/fb0", band, pan_reset);
}
