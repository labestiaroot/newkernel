/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * fb_postcode.h - SP-16 /dev/fb0 800x480 RGB565 Zero-UART Postcode API
 *
 * Implements the LOADER-ABI-CONTRACT.md Section 4 framebuffer geometry,
 * band offsets, RGB565 colors, and sp16_fb_paddr= cmdline formatter.
 */

#ifndef SP16_FB_POSTCODE_H
#define SP16_FB_POSTCODE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP16_FB_WIDTH       800U
#define SP16_FB_HEIGHT      480U
#define SP16_FB_BPP         16U
#define SP16_FB_STRIDE      1600U
#define SP16_FB_SMEM_LEN    768000U
#define SP16_FB_BAND_HEIGHT 80U
#define SP16_FB_BAND_BYTES  128000U

enum sp16_fb_band {
	SP16_FB_BAND_0   = 0,
	SP16_FB_BAND_1   = 1,
	SP16_FB_BAND_2   = 2,
	SP16_FB_BAND_3   = 3,
	SP16_FB_BAND_4   = 4,
	SP16_FB_BAND_5   = 5,
	SP16_FB_BAND_ERR = 6
};

uint16_t sp16_fb_band_color(enum sp16_fb_band band);
int sp16_fb_band_bounds(enum sp16_fb_band band, size_t *byte_off, size_t *byte_len);
int sp16_fb_paint_band(uint8_t *buf, size_t buf_len, enum sp16_fb_band band);
int sp16_fb_parse_band_name(const char *s, enum sp16_fb_band *out);
int sp16_fb_format_paddr_cmdline(uint32_t smem_start, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* SP16_FB_POSTCODE_H */
