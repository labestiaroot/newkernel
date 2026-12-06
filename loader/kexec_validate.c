/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kexec_validate.c - Shared pure validation functions for SP-16 kexec_ram
 *
 * Strictly C89-compatible for Linux 3.0.101 (-std=gnu89) and host C99
 * (-std=c99 -Wall -Wextra -Werror). Zero dynamic allocations, zero I/O.
 */

#include "kexec_validate.h"

#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/string.h>
#else
#include <errno.h>
#include <string.h>
#endif

static uint32_t sp16_read_le32(const uint8_t *p)
{
	return ((uint32_t)p[0]) |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint32_t sp16_read_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) |
	       ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) |
	       ((uint32_t)p[3]);
}

static int sp16_has_prefix(const char *str, const char *prefix)
{
	size_t plen;

	plen = strlen(prefix);
	return strncmp(str, prefix, plen) == 0;
}

static const char *sp16_skip_slash_dot(const char *p)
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

int sp16_kexec_validate_load_addr(uint32_t load_addr, uint32_t image_size)
{
	uint32_t end_inclusive;

	if ((load_addr & 0x3U) != 0U) {
		return -EINVAL;
	}
	if (load_addr < SP16_DDR3_MIN_LOAD_ADDR ||
	    load_addr > SP16_DDR3_MAX_LOAD_ADDR) {
		return -EINVAL;
	}
	if (image_size == 0U) {
		return 0;
	}
	if ((0xFFFFFFFFU - load_addr) < (image_size - 1U)) {
		return -EINVAL;
	}
	end_inclusive = load_addr + (image_size - 1U);
	if (end_inclusive > SP16_DDR3_MAX_LOAD_ADDR) {
		return -EINVAL;
	}
	if (!(end_inclusive < SP16_RAMOOPS_START ||
	      load_addr > SP16_RAMOOPS_END)) {
		return -EINVAL;
	}
	return 0;
}

int sp16_kexec_validate_zimage(const uint8_t *buf, size_t len)
{
	uint32_t magic;
	uint32_t z_start;
	uint32_t z_end;
	uint32_t header_size;
	const uint8_t *tail;
	size_t tail_len;
	uint32_t fdt_totalsize;

	if (buf == NULL) {
		return -EINVAL;
	}
	if (len < SP16_ZIMAGE_MIN_SIZE || len > SP16_ZIMAGE_MAX_SIZE) {
		return -EINVAL;
	}
	magic = sp16_read_le32(buf + 0x24);
	if (magic != SP16_ZIMAGE_MAGIC) {
		return -EINVAL;
	}
	z_start = sp16_read_le32(buf + 0x28);
	z_end = sp16_read_le32(buf + 0x2C);
	if (z_end < z_start) {
		return -EINVAL;
	}
	header_size = z_end - z_start;
	if ((size_t)header_size > len) {
		return -EINVAL;
	}
	if (len > (size_t)header_size) {
		tail = buf + (size_t)header_size;
		tail_len = len - (size_t)header_size;
		if (tail_len >= 4U && sp16_read_be32(tail) == SP16_FDT_MAGIC) {
			if (tail_len < SP16_DTB_MIN_SIZE) {
				return -EINVAL;
			}
			fdt_totalsize = sp16_read_be32(tail + 4U);
			if (fdt_totalsize < SP16_DTB_MIN_SIZE ||
			    fdt_totalsize > SP16_DTB_MAX_SIZE ||
			    (size_t)fdt_totalsize > tail_len) {
				return -EINVAL;
			}
		}
	}
	return 0;
}

int sp16_kexec_validate_dtb(const uint8_t *buf, size_t len)
{
	uint32_t magic;
	uint32_t totalsize;

	if (buf == NULL) {
		return -EINVAL;
	}
	if (len < SP16_DTB_MIN_SIZE || len > SP16_DTB_MAX_SIZE) {
		return -EINVAL;
	}
	magic = sp16_read_be32(buf);
	if (magic != SP16_FDT_MAGIC) {
		return -EINVAL;
	}
	totalsize = sp16_read_be32(buf + 4);
	if (totalsize != (uint32_t)len) {
		return -EINVAL;
	}
	return 0;
}

int sp16_kexec_validate_initrd(size_t len)
{
	if (len == 0U || len > SP16_INITRD_MAX_SIZE) {
		return -EINVAL;
	}
	return 0;
}

int sp16_kexec_validate_cmdline(const char *buf, size_t len,
				char *out, size_t out_cap)
{
	size_t trimmed;
	size_t i;
	unsigned char ch;

	if (buf == NULL || out == NULL || out_cap == 0U) {
		return -EINVAL;
	}
	trimmed = len;
	if (trimmed > 0U && buf[trimmed - 1U] == '\n') {
		trimmed--;
		if (trimmed > 0U && buf[trimmed - 1U] == '\r') {
			trimmed--;
		}
	}
	if (trimmed > SP16_CMDLINE_MAX_LEN) {
		return -EINVAL;
	}
	if (trimmed + 1U > out_cap) {
		return -EINVAL;
	}
	for (i = 0U; i < trimmed; i++) {
		ch = (unsigned char)buf[i];
		if (ch < 0x20U || ch > 0x7EU) {
			return -EINVAL;
		}
	}
	if (trimmed > 0U) {
		memcpy(out, buf, trimmed);
	}
	out[trimmed] = '\0';
	return 0;
}

int sp16_kexec_validate_image_path(const char *path)
{
	static const char *const forbidden_dev_nodes[] = {
		"mtd",
		"ubi",
		"mmcblk0",
		"subucom_spi0.0",
		"watchdog",
		"ttymxc1"
	};
	size_t i;
	size_t seg_start;
	size_t seg_len;
	size_t last_idx;
	unsigned char ch;
	const char *cursor;

	if (path == NULL || path[0] != '/' || path[1] == '\0') {
		return -EINVAL;
	}

	i = 0U;
	seg_start = 1U;
	while (path[i] != '\0') {
		ch = (unsigned char)path[i];
		if (ch < 0x20U || ch > 0x7EU) {
			return -EINVAL;
		}
		if (path[i] == '/') {
			seg_len = i - seg_start;
			if (seg_len == 2U &&
			    path[seg_start] == '.' &&
			    path[seg_start + 1U] == '.') {
				return -EINVAL;
			}
			seg_start = i + 1U;
		}
		i++;
		if (i > 4095U) {
			return -EINVAL;
		}
	}
	seg_len = i - seg_start;
	if (seg_len == 2U &&
	    path[seg_start] == '.' &&
	    path[seg_start + 1U] == '.') {
		return -EINVAL;
	}
	last_idx = i - 1U;
	if (path[last_idx] == '/') {
		return -EINVAL;
	}

	cursor = sp16_skip_slash_dot(path);
	if (sp16_has_prefix(cursor, "dev") && cursor[3] == '/') {
		cursor = sp16_skip_slash_dot(cursor + 4);
		for (i = 0U; i < sizeof(forbidden_dev_nodes) / sizeof(forbidden_dev_nodes[0]); i++) {
			if (sp16_has_prefix(cursor, forbidden_dev_nodes[i])) {
				return -EINVAL;
			}
		}
	} else if (sp16_has_prefix(cursor, "sys") && cursor[3] == '/') {
		cursor = sp16_skip_slash_dot(cursor + 4);
		if (sp16_has_prefix(cursor, "class") && cursor[5] == '/') {
			cursor = sp16_skip_slash_dot(cursor + 6);
			if (sp16_has_prefix(cursor, "backlight") &&
			    cursor[9] == '/') {
				cursor = sp16_skip_slash_dot(cursor + 10);
				if (sp16_has_prefix(cursor, "backlight")) {
					return -EINVAL;
				}
			}
		}
	}

	return 0;
}

int sp16_kexec_validate_boot_trigger(const char *buf, size_t len,
				     size_t image_bytes, uint32_t online_cpus,
				     int busy)
{
	int valid_cmd;

	if (buf == NULL) {
		return -EINVAL;
	}

	valid_cmd = 0;
	if (len == 1U && buf[0] == '1') {
		valid_cmd = 1;
	} else if (len == 2U && buf[0] == '1' && buf[1] == '\n') {
		valid_cmd = 1;
	} else if (len == 4U && memcmp(buf, "BOOT", 4U) == 0) {
		valid_cmd = 1;
	} else if (len == 5U && memcmp(buf, "BOOT\n", 5U) == 0) {
		valid_cmd = 1;
	}

	if (!valid_cmd) {
		return -EINVAL;
	}
	if (image_bytes == 0U) {
		return -ENOENT;
	}
	if (online_cpus != 1U || busy != 0) {
		return -EBUSY;
	}
	return 0;
}

int sp16_kexec_validate_wdt_timeout(uint32_t timeout_sec)
{
	if (timeout_sec == 0U) {
		return 0;
	}
	if (timeout_sec >= 10U && timeout_sec <= 128U) {
		return 0;
	}
	return -EINVAL;
}

uint16_t sp16_kexec_wdt_wcr_value(uint16_t cur_wcr, uint32_t timeout_sec)
{
	uint32_t clamped;
	uint16_t cleared;
	uint16_t wt_field;

	clamped = timeout_sec;
	if (clamped < 1U) {
		clamped = 1U;
	} else if (clamped > 128U) {
		clamped = 128U;
	}
	cleared = (uint16_t)(cur_wcr & (uint16_t)(~0xFF08U));
	wt_field = (uint16_t)((((clamped * 2U) - 1U) & 0xFFU) << 8);
	return (uint16_t)(cleared | wt_field | 0x0004U);
}

static void sp16_fmt_hex8(char *dst, uint32_t val)
{
	static const char hex_digits[] = "0123456789abcdef";
	size_t i;

	for (i = 0U; i < 8U; i++) {
		dst[i] = hex_digits[(val >> (28U - (4U * (uint32_t)i))) & 0xFU];
	}
}

static int sp16_cmdline_has_fb_paddr(const char *cmdline, size_t len)
{
	static const char key[] = "sp16_fb_paddr=";
	const size_t key_len = 14U;
	size_t i;

	if (len < key_len) {
		return 0;
	}
	for (i = 0U; i <= len - key_len; i++) {
		if ((i == 0U || cmdline[i - 1U] == ' ') &&
		    memcmp(cmdline + i, key, key_len) == 0) {
			return 1;
		}
	}
	return 0;
}

int sp16_kexec_append_fb_paddr(char *cmdline, size_t cap, uint32_t fb_paddr)
{
	static const char prefix[] = "sp16_fb_paddr=0x";
	const size_t prefix_len = 16U;
	const size_t hex_len = 8U;
	size_t cur_len;
	size_t add_len;
	size_t pos;

	if (cmdline == NULL || cap == 0U) {
		return -EINVAL;
	}
	if ((fb_paddr & 0xFFFU) != 0U) {
		return -EINVAL;
	}
	if (fb_paddr < 0x10000000U || fb_paddr >= SP16_RAMOOPS_START) {
		return -EINVAL;
	}

	cur_len = 0U;
	while (cur_len < cap && cmdline[cur_len] != '\0') {
		cur_len++;
	}
	if (cur_len >= cap) {
		return -EINVAL;
	}
	if (sp16_cmdline_has_fb_paddr(cmdline, cur_len)) {
		return 0;
	}

	add_len = prefix_len + hex_len + ((cur_len > 0U) ? 1U : 0U);
	if (cur_len > SP16_CMDLINE_MAX_LEN ||
	    add_len > (SP16_CMDLINE_MAX_LEN - cur_len)) {
		return -EINVAL;
	}
	if ((cur_len + add_len + 1U) > cap) {
		return -EINVAL;
	}

	pos = cur_len;
	if (cur_len > 0U) {
		cmdline[pos] = ' ';
		pos++;
	}
	memcpy(cmdline + pos, prefix, prefix_len);
	pos += prefix_len;
	sp16_fmt_hex8(cmdline + pos, fb_paddr);
	pos += hex_len;
	cmdline[pos] = '\0';
	return 0;
}
