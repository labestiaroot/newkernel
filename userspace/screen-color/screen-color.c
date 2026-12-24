// SPDX-License-Identifier: GPL-2.0-only
/*
 * Changes the colours of the whole screen in the display hardware (kernel patches 0143 and 0149). No pixel is
 * redrawn, and it stays until the next call, also when this program or the one that draws has ended.
 *
 * screen-color normal
 * screen-color dim PERCENT     darker than the lowest step of the backlight goes
 * screen-color warm PERCENT    less blue and green, for the evening
 * screen-color night PERCENT   red light only, as bright as each colour was, for a dark stage
 * screen-color grey
 * screen-color gamma VALUE     above 1: brighter in the middle, below 1: darker, black and white stay. Beside the above
 *
 * For programs that draw on /dev/fb0. One that has the display open through DRM keeps others out: it has to set the
 * CTM and GAMMA_LUT properties of its CRTC itself, the way set() does.
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

static int fail(const char *what)
{
	fprintf(stderr, "screen-color: %s: %s\n", what, strerror(errno));
	return 1;
}

static int call(int card, unsigned long request, void *arg)
{
	int r;

	do
		r = ioctl(card, request, arg);
	while (r && errno == EINTR);
	return r;
}

/* Sets a property of the screen to a block of data, or to none */
static int set(int card, uint32_t crtc, const char *name, const void *data, uint32_t length)
{
	uint32_t ids[64];
	uint64_t values[64];
	struct drm_mode_obj_get_properties all = { .props_ptr = (uintptr_t)ids, .prop_values_ptr = (uintptr_t)values,
						   .count_props = 64, .obj_id = crtc, .obj_type = DRM_MODE_OBJECT_CRTC };
	struct drm_mode_create_blob blob = { .data = (uintptr_t)data, .length = length };

	if (call(card, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &all))
		return fail("no properties");
	for (uint32_t i = 0; i < all.count_props && i < 64; i++) {
		struct drm_mode_get_property p = { .prop_id = ids[i] };
		struct drm_mode_obj_set_property set = { .prop_id = ids[i], .obj_id = crtc, .obj_type = DRM_MODE_OBJECT_CRTC };

		if (call(card, DRM_IOCTL_MODE_GETPROPERTY, &p) || strcmp(p.name, name))
			continue;
		if (data && call(card, DRM_IOCTL_MODE_CREATEPROPBLOB, &blob))
			return fail("no room for the data");
		set.value = data ? blob.blob_id : 0;
		return call(card, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &set) ? fail(errno == EACCES ? "another program has the display" : "the display refuses") : 0;
	}
	errno = ENOTSUP;
	return fail(name);
}

/* Rows make red, green and blue of the result, columns take those of the picture. NULL: as drawn. */
static int set_matrix(int card, uint32_t crtc, const double *factors)
{
	struct drm_color_ctm matrix;

	for (int i = 0; factors && i < 9; i++)	/* a sign and 31.32 bits */
		matrix.matrix[i] = (uint64_t)((factors[i] < 0 ? -factors[i] : factors[i]) * 4294967296.0) | (uint64_t)(factors[i] < 0) << 63;
	return set(card, crtc, "CTM", factors ? &matrix : NULL, sizeof(matrix));
}

/* 0: as drawn. The display has one curve for the three colours. */
static int set_gamma(int card, uint32_t crtc, double gamma)
{
	struct drm_color_lut table[256] = { 0 };

	for (int i = 0; gamma && i < 256; i++)
		table[i].red = table[i].green = table[i].blue = pow(i / 255.0, 1 / gamma) * 65535 + 0.5;
	return set(card, crtc, "GAMMA_LUT", gamma ? table : NULL, sizeof(table));
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";
	double p = argc > 2 ? atof(argv[2]) / 100 : 0;
	double m[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	static const double seen[3] = { 0.2126, 0.7152, 0.0722 };	/* how bright each colour looks */
	int normal = argc == 2 && !strcmp(what, "normal"), grey = argc == 2 && !strcmp(what, "grey");
	double gamma = argc == 3 && !strcmp(what, "gamma") ? atof(argv[2]) : 0;

	if (argc == 3 && p > 0 && p <= 1 && !strcmp(what, "dim")) {
		m[0] = m[4] = m[8] = p;
	} else if (argc == 3 && p > 0 && p <= 1 && !strcmp(what, "warm")) {
		m[4] = 1 - 0.35 * p;
		m[8] = 1 - 0.7 * p;
	} else if (grey || (argc == 3 && p > 0 && p <= 1 && !strcmp(what, "night"))) {
		for (int i = 0; i < 9; i++)
			m[i] = grey ? seen[i % 3] : i < 3 ? seen[i] * p : 0;
	} else if (!normal && !(gamma >= 0.4 && gamma <= 3)) {
		fprintf(stderr, "usage: screen-color normal | grey | dim PERCENT | warm PERCENT | night PERCENT | gamma 0.4 TO 3\n");
		return 2;
	}
	for (int i = 0; i < 4; i++) {
		uint32_t crtcs[8];
		struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .count_crtcs = 8 };
		char path[32];
		int card;

		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		card = open(path, O_RDWR | O_CLOEXEC);
		if (card < 0)
			continue;
		if (!call(card, DRM_IOCTL_MODE_GETRESOURCES, &res) && res.count_crtcs)
			return (gamma ? 0 : set_matrix(card, crtcs[0], normal ? NULL : m)) ||
			       (gamma || normal ? set_gamma(card, crtcs[0], gamma) : 0);
		close(card);
	}
	errno = ENODEV;
	return fail("no screen");
}
