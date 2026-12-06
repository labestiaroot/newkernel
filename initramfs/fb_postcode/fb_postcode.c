/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * fb_postcode.c - Pure C99 Zero-UART /dev/fb0 RGB565 postcode band library
 */

#include "fb_postcode.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define SP16_FB_PADDR_MIN        0x10000000U
#define SP16_FB_PADDR_MAX        0x4FEFFFFFU
#define SP16_FB_CMDLINE_BUF_MIN  25U

uint16_t sp16_fb_band_color(enum sp16_fb_band band)
{
	switch (band) {
	case SP16_FB_BAND_0:
		return 0xFC00U;
	case SP16_FB_BAND_1:
		return 0x07FFU;
	case SP16_FB_BAND_2:
		return 0x001FU;
	case SP16_FB_BAND_3:
		return 0xF81FU;
	case SP16_FB_BAND_4:
		return 0xFFE0U;
	case SP16_FB_BAND_5:
		return 0x07E0U;
	case SP16_FB_BAND_ERR:
		return 0xF800U;
	default:
		return 0U;
	}
}

int sp16_fb_band_bounds(enum sp16_fb_band band, size_t *byte_off, size_t *byte_len)
{
	size_t idx;

	if (byte_off == NULL || byte_len == NULL) {
		return -EINVAL;
	}

	switch (band) {
	case SP16_FB_BAND_0:
	case SP16_FB_BAND_1:
	case SP16_FB_BAND_2:
	case SP16_FB_BAND_3:
	case SP16_FB_BAND_4:
	case SP16_FB_BAND_5:
		idx = (size_t)band;
		break;
	case SP16_FB_BAND_ERR:
		idx = 5U;
		break;
	default:
		return -EINVAL;
	}

	*byte_off = idx * (size_t)SP16_FB_BAND_BYTES;
	*byte_len = (size_t)SP16_FB_BAND_BYTES;
	return 0;
}

int sp16_fb_paint_band(uint8_t *buf, size_t buf_len, enum sp16_fb_band band)
{
	size_t off;
	size_t len;
	size_t i;
	uint16_t color;
	uint8_t lo;
	uint8_t hi;

	if (buf == NULL || buf_len < (size_t)SP16_FB_SMEM_LEN) {
		return -EINVAL;
	}
	if (sp16_fb_band_bounds(band, &off, &len) != 0) {
		return -EINVAL;
	}
	color = sp16_fb_band_color(band);
	if (color == 0U) {
		return -EINVAL;
	}
	if (off > buf_len || len > (buf_len - off)) {
		return -EINVAL;
	}

	lo = (uint8_t)(color & 0xFFU);
	hi = (uint8_t)((color >> 8) & 0xFFU);
	for (i = 0U; i < len; i += 2U) {
		buf[off + i] = lo;
		buf[off + i + 1U] = hi;
	}

	return 0;
}

int sp16_fb_parse_band_name(const char *s, enum sp16_fb_band *out)
{
	if (s == NULL || out == NULL) {
		return -EINVAL;
	}

	if (strcmp(s, "0") == 0) {
		*out = SP16_FB_BAND_0;
		return 0;
	}
	if (strcmp(s, "1") == 0) {
		*out = SP16_FB_BAND_1;
		return 0;
	}
	if (strcmp(s, "2") == 0) {
		*out = SP16_FB_BAND_2;
		return 0;
	}
	if (strcmp(s, "3") == 0) {
		*out = SP16_FB_BAND_3;
		return 0;
	}
	if (strcmp(s, "4") == 0) {
		*out = SP16_FB_BAND_4;
		return 0;
	}
	if (strcmp(s, "5") == 0) {
		*out = SP16_FB_BAND_5;
		return 0;
	}
	if (strcmp(s, "6") == 0 || strcmp(s, "err") == 0 || strcmp(s, "ERR") == 0) {
		*out = SP16_FB_BAND_ERR;
		return 0;
	}

	return -EINVAL;
}

int sp16_fb_format_paddr_cmdline(uint32_t smem_start, char *out, size_t out_len)
{
	int written;

	if (out == NULL || out_len < SP16_FB_CMDLINE_BUF_MIN) {
		return -EINVAL;
	}
	if ((smem_start & 0xFFFU) != 0U) {
		return -EINVAL;
	}
	if (smem_start < SP16_FB_PADDR_MIN || smem_start > SP16_FB_PADDR_MAX) {
		return -EINVAL;
	}

	written = snprintf(out, out_len, "sp16_fb_paddr=0x%08x",
			   (unsigned int)smem_start);
	if (written < 0 || (size_t)written >= out_len) {
		return -EINVAL;
	}

	return 0;
}
