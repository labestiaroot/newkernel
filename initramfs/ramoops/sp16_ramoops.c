/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16_ramoops.c - Pure C99 ramoops probe record encoder/decoder and validator
 */

#include "sp16_ramoops.h"

#include <errno.h>
#include <string.h>

#define SP16_RAMOOPS_CRC32_POLY    0xEDB88320U
#define SP16_RAMOOPS_HDR_CRC_BYTES 28U
#define SP16_RAMOOPS_PHYS_END      0x4F0FFFFFU
#define SP16_RAMOOPS_MIN_REGION    4096U

static void write_le16(uint8_t *dst, uint16_t v)
{
	dst[0] = (uint8_t)(v & 0xFFU);
	dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void write_le32(uint8_t *dst, uint32_t v)
{
	dst[0] = (uint8_t)(v & 0xFFU);
	dst[1] = (uint8_t)((v >> 8) & 0xFFU);
	dst[2] = (uint8_t)((v >> 16) & 0xFFU);
	dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint16_t read_le16(const uint8_t *src)
{
	return (uint16_t)(((uint16_t)src[0]) |
			  ((uint16_t)src[1] << 8));
}

static uint32_t read_le32(const uint8_t *src)
{
	return ((uint32_t)src[0]) |
	       ((uint32_t)src[1] << 8) |
	       ((uint32_t)src[2] << 16) |
	       ((uint32_t)src[3] << 24);
}

static int has_prefix(const char *str, const char *prefix)
{
	return strncmp(str, prefix, strlen(prefix)) == 0;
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

static int ranges_overlap(uint32_t a_start, uint32_t a_len,
			  uint32_t b_start, uint32_t b_len,
			  int *out_overlap)
{
	uint32_t a_end;
	uint32_t b_end;

	if (a_len == 0U || b_len == 0U) {
		*out_overlap = 0;
		return 0;
	}
	if ((0xFFFFFFFFU - a_start) < (a_len - 1U)) {
		return -EINVAL;
	}
	if ((0xFFFFFFFFU - b_start) < (b_len - 1U)) {
		return -EINVAL;
	}

	a_end = a_start + (a_len - 1U);
	b_end = b_start + (b_len - 1U);
	*out_overlap = !(a_end < b_start || a_start > b_end);
	return 0;
}

uint32_t sp16_ramoops_crc32(const void *data, size_t len)
{
	const uint8_t *bytes;
	uint32_t crc;
	size_t i;
	int bit;

	if (data == NULL || len == 0U) {
		return 0U;
	}

	bytes = (const uint8_t *)data;
	crc = 0xFFFFFFFFU;
	for (i = 0U; i < len; i++) {
		crc ^= (uint32_t)bytes[i];
		for (bit = 0; bit < 8; bit++) {
			if ((crc & 1U) != 0U) {
				crc = (crc >> 1) ^ SP16_RAMOOPS_CRC32_POLY;
			} else {
				crc >>= 1;
			}
		}
	}

	return crc ^ 0xFFFFFFFFU;
}

int sp16_ramoops_validate_region(uint32_t phys_base, uint32_t size,
				 uint32_t load_addr, uint32_t load_size,
				 uint32_t gpu_base)
{
	uint32_t region_end;
	int overlap;

	if (phys_base != SP16_RAMOOPS_PHYS_BASE) {
		return -EINVAL;
	}
	if (size < SP16_RAMOOPS_MIN_REGION || size > SP16_RAMOOPS_SIZE) {
		return -EINVAL;
	}
	if ((0xFFFFFFFFU - phys_base) < (size - 1U)) {
		return -EINVAL;
	}
	region_end = phys_base + (size - 1U);
	if (region_end > SP16_RAMOOPS_PHYS_END) {
		return -EINVAL;
	}

	overlap = 0;
	if (ranges_overlap(phys_base, size, load_addr, load_size, &overlap) != 0 ||
	    overlap != 0) {
		return -EINVAL;
	}

	overlap = 0;
	if (ranges_overlap(phys_base, size, gpu_base, SP16_RAMOOPS_GPU_POOL_LEN,
			   &overlap) != 0 ||
	    overlap != 0) {
		return -EINVAL;
	}

	return 0;
}

int sp16_ramoops_is_forbidden_path(const char *path)
{
	static const char *const blocked_dev[] = {
		"mtd",
		"ubi",
		"mmcblk0",
		"subucom_spi0.0",
		"ttymxc1",
		"gpiodrv",
		"watchdog"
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
		if (i > 4095U) {
			return 1;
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

int sp16_ramoops_encode(uint8_t *out_buf, size_t out_cap,
			const struct sp16_ramoops_record_hdr *meta,
			const uint8_t *payload, size_t payload_len,
			size_t *out_len)
{
	uint32_t payload_crc;
	uint32_t header_crc;
	size_t total_len;

	if (out_buf == NULL || meta == NULL) {
		return -EINVAL;
	}
	if (meta->stage > 6U || meta->band > 6U) {
		return -EINVAL;
	}
	if (payload_len > SP16_RAMOOPS_MAX_PAYLOAD) {
		return -EINVAL;
	}
	if (payload_len > 0U && payload == NULL) {
		return -EINVAL;
	}

	total_len = (size_t)SP16_RAMOOPS_HEADER_BYTES + payload_len;
	if (out_cap < total_len) {
		return -EINVAL;
	}

	payload_crc = (payload_len == 0U) ? 0U : sp16_ramoops_crc32(payload, payload_len);

	write_le32(out_buf + 0x00, SP16_RAMOOPS_PROBE_MAGIC);
	write_le16(out_buf + 0x04, SP16_RAMOOPS_VERSION);
	out_buf[0x06] = meta->stage;
	out_buf[0x07] = meta->band;
	write_le32(out_buf + 0x08, meta->seq);
	write_le32(out_buf + 0x0C, meta->wdt_armed);
	write_le32(out_buf + 0x10, meta->fb_paddr);
	write_le32(out_buf + 0x14, (uint32_t)payload_len);
	write_le32(out_buf + 0x18, payload_crc);

	header_crc = sp16_ramoops_crc32(out_buf, SP16_RAMOOPS_HDR_CRC_BYTES);
	write_le32(out_buf + 0x1C, header_crc);

	if (payload_len > 0U) {
		memcpy(out_buf + SP16_RAMOOPS_HEADER_BYTES, payload, payload_len);
	}

	if (out_len != NULL) {
		*out_len = total_len;
	}
	return 0;
}

int sp16_ramoops_decode(const uint8_t *buf, size_t buf_len,
			struct sp16_ramoops_record_hdr *out_hdr,
			uint8_t *out_payload, size_t out_payload_cap)
{
	struct sp16_ramoops_record_hdr hdr;
	uint32_t calc_hdr_crc;
	uint32_t calc_payload_crc;

	if (buf == NULL || out_hdr == NULL) {
		return -EINVAL;
	}
	if (buf_len < SP16_RAMOOPS_HEADER_BYTES) {
		return -EINVAL;
	}

	hdr.magic = read_le32(buf + 0x00);
	hdr.version = read_le16(buf + 0x04);
	hdr.stage = buf[0x06];
	hdr.band = buf[0x07];
	hdr.seq = read_le32(buf + 0x08);
	hdr.wdt_armed = read_le32(buf + 0x0C);
	hdr.fb_paddr = read_le32(buf + 0x10);
	hdr.payload_len = read_le32(buf + 0x14);
	hdr.payload_crc32 = read_le32(buf + 0x18);
	hdr.header_crc32 = read_le32(buf + 0x1C);

	if (hdr.magic != SP16_RAMOOPS_PROBE_MAGIC ||
	    hdr.version != SP16_RAMOOPS_VERSION ||
	    hdr.stage > 6U || hdr.band > 6U) {
		return -EPROTO;
	}

	calc_hdr_crc = sp16_ramoops_crc32(buf, SP16_RAMOOPS_HDR_CRC_BYTES);
	if (calc_hdr_crc != hdr.header_crc32) {
		return -EPROTO;
	}

	if (hdr.payload_len > SP16_RAMOOPS_MAX_PAYLOAD) {
		return -EPROTO;
	}
	if ((buf_len - SP16_RAMOOPS_HEADER_BYTES) < (size_t)hdr.payload_len) {
		return -EINVAL;
	}

	calc_payload_crc = (hdr.payload_len == 0U)
			 ? 0U
			 : sp16_ramoops_crc32(buf + SP16_RAMOOPS_HEADER_BYTES,
					      (size_t)hdr.payload_len);
	if (calc_payload_crc != hdr.payload_crc32) {
		return -EPROTO;
	}

	if (out_payload != NULL && hdr.payload_len > 0U) {
		if (out_payload_cap < (size_t)hdr.payload_len) {
			return -EINVAL;
		}
		memcpy(out_payload, buf + SP16_RAMOOPS_HEADER_BYTES,
		       (size_t)hdr.payload_len);
	}

	*out_hdr = hdr;
	return 0;
}
