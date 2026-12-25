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

#ifndef ENOSPC
#define ENOSPC 28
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

static void sp16_write_be32(uint8_t *p, uint32_t val)
{
	p[0] = (uint8_t)((val >> 24) & 0xFFU);
	p[1] = (uint8_t)((val >> 16) & 0xFFU);
	p[2] = (uint8_t)((val >> 8) & 0xFFU);
	p[3] = (uint8_t)(val & 0xFFU);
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

/* A non-empty range [start, start + bytes) that does not wrap past 4 GiB. */
static int sp16_range_valid(uint32_t start, uint32_t bytes)
{
	return bytes != 0U && (0xFFFFFFFFU - start) >= (bytes - 1U);
}

static int sp16_ranges_overlap(uint32_t a, uint32_t a_bytes,
			       uint32_t b, uint32_t b_bytes)
{
	return a <= b + (b_bytes - 1U) && b <= a + (a_bytes - 1U);
}

int sp16_kexec_zimage_table_offset(const uint8_t *hdr, size_t hdr_len,
				   uint32_t image_len, uint32_t *table_off)
{
	uint32_t off;

	if (hdr == NULL || table_off == NULL ||
	    hdr_len < SP16_ZIMAGE_TABLE_OFF + 4U) {
		return -EINVAL;
	}
	if (sp16_read_le32(hdr + SP16_ZIMAGE_ENDIAN_OFF) != SP16_ZIMAGE_ENDIAN_LE ||
	    sp16_read_le32(hdr + SP16_ZIMAGE_EXT_OFF) != SP16_ZIMAGE_EXT_MAGIC) {
		return -EINVAL;
	}
	off = sp16_read_le32(hdr + SP16_ZIMAGE_TABLE_OFF);
	if ((off & 0x3U) != 0U || off < SP16_ZIMAGE_TABLE_OFF + 4U ||
	    off > image_len || image_len - off < SP16_ZIMAGE_TABLE_BYTES) {
		return -EINVAL;
	}
	*table_off = off;
	return 0;
}

int sp16_kexec_parse_zimage_table(const uint8_t *table, size_t table_len,
				  uint32_t image_len,
				  struct sp16_zimage_sizes *out)
{
	uint32_t piggy_off;

	if (table == NULL || out == NULL ||
	    table_len < SP16_ZIMAGE_TABLE_BYTES) {
		return -EINVAL;
	}
	/* Word count including itself, then the tag and its values. */
	if (sp16_read_le32(table) != SP16_ZIMAGE_TABLE_BYTES / 4U ||
	    sp16_read_le32(table + 20) != SP16_ZIMAGE_HEAP_BYTES ||
	    sp16_read_le32(table + 4) != SP16_ZIMAGE_KRNL_SIZE) {
		return -EINVAL;
	}
	piggy_off = sp16_read_le32(table + 8);
	if (piggy_off < SP16_ZIMAGE_TABLE_OFF + 4U ||
	    piggy_off > image_len || image_len - piggy_off < 4U) {
		return -EINVAL;
	}
	out->piggy_size_off = piggy_off;
	out->bss_bytes = sp16_read_le32(table + 12);
	out->text_offset = sp16_read_le32(table + 16);
	return 0;
}

int sp16_kexec_validate_layout(const struct sp16_kexec_layout *layout)
{
	uint32_t kernel_start;
	uint32_t kernel_bytes;
	uint32_t image_end;

	if (layout == NULL || layout->image_bytes == 0U ||
	    layout->copy_bytes < layout->image_bytes ||
	    layout->copy_bytes > SP16_STAGING_MAX_BYTES) {
		return -EINVAL;
	}
	if (sp16_kexec_validate_load_addr(layout->load_addr,
					  layout->copy_bytes) != 0) {
		return -EINVAL;
	}

	/* The decompressor works after the zImage, before the next payload. */
	image_end = layout->load_addr + layout->image_bytes;
	if (layout->next_dst != 0U &&
	    (layout->next_dst < image_end ||
	     layout->next_dst - layout->load_addr >= layout->copy_bytes ||
	     layout->next_dst - image_end < SP16_ZIMAGE_BSS_PAD_BYTES)) {
		return -EINVAL;
	}

	/*
	 * The kernel and its BSS must end at or below the zImage, so the
	 * decompressor never relocates itself over the DTB or initrd.
	 */
	if (layout->text_offset >= ~SP16_ZRELADDR_MASK + 1U ||
	    layout->kernel_image_bytes == 0U ||
	    (0xFFFFFFFFU - layout->kernel_image_bytes) <
		    layout->kernel_bss_bytes) {
		return -EINVAL;
	}
	kernel_start = (layout->load_addr & SP16_ZRELADDR_MASK) +
		       layout->text_offset;
	kernel_bytes = layout->kernel_image_bytes + layout->kernel_bss_bytes;
	if (kernel_start < SP16_DDR3_MIN_LOAD_ADDR ||
	    kernel_start > layout->load_addr ||
	    layout->load_addr - kernel_start < kernel_bytes) {
		return -EINVAL;
	}

	/* The live framebuffer is neither copied over nor decompressed over. */
	if (layout->fb_bytes != 0U) {
		if (!sp16_range_valid(layout->fb_start, layout->fb_bytes)) {
			return -EINVAL;
		}
		if (sp16_ranges_overlap(layout->fb_start, layout->fb_bytes,
					layout->load_addr, layout->copy_bytes) ||
		    sp16_ranges_overlap(layout->fb_start, layout->fb_bytes,
					kernel_start, kernel_bytes)) {
			return -EINVAL;
		}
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
	if (header_size == 0U || (size_t)header_size > len) {
		return -EINVAL;
	}
	if (len > (size_t)header_size) {
		tail = buf + (size_t)header_size;
		tail_len = len - (size_t)header_size;
		if (tail_len >= 4U) {
			if (sp16_read_be32(tail) != SP16_FDT_MAGIC) {
				return -EINVAL;
			}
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
	uint32_t off_dt_struct;
	uint32_t off_dt_strings;
	uint32_t off_mem_rsvmap;
	uint32_t version;
	uint32_t last_comp_version;
	uint32_t size_dt_strings;
	uint32_t size_dt_struct;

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
	totalsize = sp16_read_be32(buf + 4U);
	if (totalsize != (uint32_t)len) {
		return -EINVAL;
	}
	off_dt_struct = sp16_read_be32(buf + 8U);
	off_dt_strings = sp16_read_be32(buf + 12U);
	off_mem_rsvmap = sp16_read_be32(buf + 16U);
	version = sp16_read_be32(buf + 20U);
	last_comp_version = sp16_read_be32(buf + 24U);
	size_dt_strings = sp16_read_be32(buf + 32U);
	size_dt_struct = sp16_read_be32(buf + 36U);

	if (version < 17U || last_comp_version > 17U ||
	    last_comp_version > version) {
		return -EINVAL;
	}
	if (off_mem_rsvmap < SP16_DTB_MIN_SIZE ||
	    off_mem_rsvmap > totalsize ||
	    (off_mem_rsvmap & 0x3U) != 0U) {
		return -EINVAL;
	}
	if (off_dt_struct < SP16_DTB_MIN_SIZE ||
	    off_dt_struct > totalsize ||
	    (off_dt_struct & 0x3U) != 0U) {
		return -EINVAL;
	}
	if (off_dt_strings < SP16_DTB_MIN_SIZE ||
	    off_dt_strings > totalsize) {
		return -EINVAL;
	}
	if (size_dt_struct > (totalsize - off_dt_struct) ||
	    (size_dt_struct & 0x3U) != 0U) {
		return -EINVAL;
	}
	if (size_dt_strings > (totalsize - off_dt_strings)) {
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
		"gpiodrv",
		"watchdog",
		"mem",
		"kmem",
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

void sp16_kexec_format_hex8(char *dst, uint32_t val)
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

/* Append "KEY0x" and eight hex digits as one more word. */
static int sp16_cmdline_append_hex(char *cmdline, size_t cap, size_t cur_len,
				   const char *key, size_t key_len,
				   uint32_t val)
{
	size_t add_len;
	size_t pos;

	add_len = key_len + SP16_HEX8_LEN + ((cur_len > 0U) ? 1U : 0U);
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
	memcpy(cmdline + pos, key, key_len);
	pos += key_len;
	sp16_kexec_format_hex8(cmdline + pos, val);
	pos += SP16_HEX8_LEN;
	cmdline[pos] = '\0';
	return 0;
}

/* Returns cap when the command line has no end within it. */
static size_t sp16_cmdline_len(const char *cmdline, size_t cap)
{
	size_t len = 0U;

	while (len < cap && cmdline[len] != '\0') {
		len++;
	}
	return len;
}

int sp16_kexec_append_fb_paddr(char *cmdline, size_t cap, uint32_t fb_paddr)
{
	static const char key[] = "sp16_fb_paddr=0x";
	size_t cur_len;

	if (cmdline == NULL || cap == 0U) {
		return -EINVAL;
	}
	if ((fb_paddr & 0xFFFU) != 0U) {
		return -EINVAL;
	}
	if (fb_paddr < 0x10000000U || fb_paddr >= SP16_RAMOOPS_START) {
		return -EINVAL;
	}

	cur_len = sp16_cmdline_len(cmdline, cap);
	if (cur_len >= cap) {
		return -EINVAL;
	}
	if (sp16_cmdline_has_fb_paddr(cmdline, cur_len)) {
		return 0;
	}
	return sp16_cmdline_append_hex(cmdline, cap, cur_len, key,
				       sizeof(key) - 1U, fb_paddr);
}

static const char sp16_quiesce_key[] = "sp16_quiesce=0x";

/*
 * The result is known only right before the jump, after the command line is
 * already in place. Reserve its digits here. This must be the last word.
 */
int sp16_kexec_append_quiesce(char *cmdline, size_t cap)
{
	size_t cur_len;

	if (cmdline == NULL || cap == 0U) {
		return -EINVAL;
	}
	cur_len = sp16_cmdline_len(cmdline, cap);
	if (cur_len >= cap) {
		return -EINVAL;
	}
	return sp16_cmdline_append_hex(cmdline, cap, cur_len, sp16_quiesce_key,
				       sizeof(sp16_quiesce_key) - 1U,
				       SP16_QUIESCE_UNKNOWN);
}

/* Returns the offset of the reserved digits in the DTB, or 0 without any. */
size_t sp16_kexec_find_quiesce(const uint8_t *dtb, size_t len)
{
	const size_t key_len = sizeof(sp16_quiesce_key) - 1U;
	const size_t word_len = key_len + SP16_HEX8_LEN + 1U;
	char word[sizeof(sp16_quiesce_key) + SP16_HEX8_LEN];
	size_t i;

	if (dtb == NULL || len < word_len) {
		return 0U;
	}
	memcpy(word, sp16_quiesce_key, key_len);
	sp16_kexec_format_hex8(word + key_len, SP16_QUIESCE_UNKNOWN);
	word[word_len - 1U] = '\0';
	for (i = 0U; i <= len - word_len; i++) {
		if (memcmp(dtb + i, word, word_len) == 0) {
			return i + key_len;
		}
	}
	return 0U;
}

#define SP16_FDT_BEGIN_NODE 0x00000001U
#define SP16_FDT_END_NODE   0x00000002U
#define SP16_FDT_PROP       0x00000003U
#define SP16_FDT_NOP        0x00000004U
#define SP16_FDT_END        0x00000009U

struct sp16_fdt_hdr {
	uint32_t totalsize;
	uint32_t off_dt_struct;
	uint32_t off_dt_strings;
	uint32_t off_mem_rsvmap;
	uint32_t size_dt_strings;
	uint32_t size_dt_struct;
};

/* The properties of the node being scanned that make it a memory node. */
struct sp16_fdt_mem_node {
	int is_memory;
	size_t reg_off;
	size_t reg_len;
};

struct sp16_fdt_chosen_scan {
	size_t root_end;
	int found_chosen;
	size_t chosen_end;
	int bootargs_found;
	size_t bootargs_off;
	size_t bootargs_old_pad;
	int initrd_start_found;
	size_t initrd_start_off;
	size_t initrd_start_old_pad;
	int initrd_end_found;
	size_t initrd_end_off;
	size_t initrd_end_old_pad;
	uint32_t addr_cells;
	uint32_t size_cells;
	uint32_t mem_base;
	int mem_found;
	int mem_covers_base;
};

static size_t sp16_fdt_align4(size_t n)
{
	return (n + 3U) & ~((size_t)3U);
}

static void sp16_fdt_load_hdr(const uint8_t *fdt, struct sp16_fdt_hdr *h)
{
	h->totalsize = sp16_read_be32(fdt + 4U);
	h->off_dt_struct = sp16_read_be32(fdt + 8U);
	h->off_dt_strings = sp16_read_be32(fdt + 12U);
	h->off_mem_rsvmap = sp16_read_be32(fdt + 16U);
	h->size_dt_strings = sp16_read_be32(fdt + 32U);
	h->size_dt_struct = sp16_read_be32(fdt + 36U);
}

static void sp16_fdt_store_hdr(uint8_t *fdt, const struct sp16_fdt_hdr *h)
{
	sp16_write_be32(fdt + 4U, h->totalsize);
	sp16_write_be32(fdt + 8U, h->off_dt_struct);
	sp16_write_be32(fdt + 12U, h->off_dt_strings);
	sp16_write_be32(fdt + 16U, h->off_mem_rsvmap);
	sp16_write_be32(fdt + 32U, h->size_dt_strings);
	sp16_write_be32(fdt + 36U, h->size_dt_struct);
}

static int sp16_fdt_find_string(const uint8_t *fdt, const struct sp16_fdt_hdr *h,
				const char *str, uint32_t *out_off)
{
	size_t slen;
	size_t i;
	const uint8_t *stab;

	slen = strlen(str) + 1U;
	if (slen > (size_t)h->size_dt_strings) {
		return 0;
	}
	stab = fdt + h->off_dt_strings;
	for (i = 0U; i <= (size_t)h->size_dt_strings - slen; i++) {
		if ((i == 0U || stab[i - 1U] == '\0') &&
		    memcmp(stab + i, str, slen) == 0) {
			*out_off = (uint32_t)i;
			return 1;
		}
	}
	return 0;
}

static int sp16_fdt_str_eq(const uint8_t *fdt, const struct sp16_fdt_hdr *h,
			   uint32_t nameoff, const char *target)
{
	size_t tlen;

	tlen = strlen(target) + 1U;
	if (nameoff >= h->size_dt_strings) {
		return 0;
	}
	if (tlen > (size_t)(h->size_dt_strings - nameoff)) {
		return 0;
	}
	return memcmp(fdt + h->off_dt_strings + nameoff, target, tlen) == 0;
}

/* Finish one node: see whether its regions hold the base being looked for. */
static void sp16_fdt_end_mem_node(const uint8_t *fdt,
				  struct sp16_fdt_mem_node *node,
				  struct sp16_fdt_chosen_scan *out)
{
	size_t off;

	if (node->is_memory) {
		for (off = 0U; node->reg_len - off >= 8U; off += 8U) {
			uint32_t base;
			uint32_t size;

			base = sp16_read_be32(fdt + node->reg_off + off);
			size = sp16_read_be32(fdt + node->reg_off + off + 4U);
			if (size == 0U) {
				continue;
			}
			out->mem_found = 1;
			if (out->mem_base >= base &&
			    out->mem_base - base < size) {
				out->mem_covers_base = 1;
			}
		}
	}
	memset(node, 0, sizeof(*node));
}

static int sp16_fdt_scan(const uint8_t *fdt, const struct sp16_fdt_hdr *h,
			 uint32_t mem_base, struct sp16_fdt_chosen_scan *out)
{
	struct sp16_fdt_mem_node mem_node;
	size_t cur;
	size_t end;
	unsigned int depth;
	int in_chosen;
	int found_root;
	int found_end;

	memset(out, 0, sizeof(*out));
	memset(&mem_node, 0, sizeof(mem_node));
	out->addr_cells = 1U;
	out->size_cells = 1U;
	out->mem_base = mem_base;
	if (h->size_dt_struct < 4U) {
		return -EINVAL;
	}

	cur = (size_t)h->off_dt_struct;
	end = cur + (size_t)h->size_dt_struct;
	depth = 0U;
	in_chosen = 0;
	found_root = 0;
	found_end = 0;

	while (cur <= end - 4U) {
		uint32_t tok;

		tok = sp16_read_be32(fdt + cur);
		if (tok == SP16_FDT_BEGIN_NODE) {
			size_t name_pos;
			size_t name_len;
			size_t pad_name;

			name_pos = cur + 4U;
			name_len = 0U;
			while ((name_pos + name_len) < end &&
			       fdt[name_pos + name_len] != '\0') {
				name_len++;
			}
			if ((name_pos + name_len) >= end) {
				return -EINVAL;
			}
			pad_name = sp16_fdt_align4(name_len + 1U);
			if (pad_name > (end - name_pos)) {
				return -EINVAL;
			}
			if (depth == 0U) {
				if (found_root || name_len != 0U) {
					return -EINVAL;
				}
				found_root = 1;
			} else if (depth == 1U && !out->found_chosen &&
				   name_len == 6U &&
				   memcmp(fdt + name_pos, "chosen", 6U) == 0) {
				out->found_chosen = 1;
				in_chosen = 1;
			}
			sp16_fdt_end_mem_node(fdt, &mem_node, out);
			depth++;
			cur = name_pos + pad_name;
		} else if (tok == SP16_FDT_END_NODE) {
			if (depth == 0U) {
				return -EINVAL;
			}
			if (in_chosen && depth == 2U) {
				out->chosen_end = cur;
				in_chosen = 0;
			} else if (depth == 1U) {
				out->root_end = cur;
			}
			sp16_fdt_end_mem_node(fdt, &mem_node, out);
			depth--;
			cur += 4U;
		} else if (tok == SP16_FDT_PROP) {
			uint32_t prop_len;
			uint32_t nameoff;
			size_t pad_prop;

			if ((end - cur) < 12U) {
				return -EINVAL;
			}
			prop_len = sp16_read_be32(fdt + cur + 4U);
			nameoff = sp16_read_be32(fdt + cur + 8U);
			if (nameoff >= h->size_dt_strings) {
				return -EINVAL;
			}
			if ((size_t)prop_len > (end - (cur + 12U))) {
				return -EINVAL;
			}
			if (prop_len > 0xFFFFFFFCU) {
				return -EINVAL;
			}
			pad_prop = sp16_fdt_align4((size_t)prop_len);
			if (pad_prop > (end - (cur + 12U))) {
				return -EINVAL;
			}
			/* These can change the ARM decompressor's chosen RAM base. */
			if (sp16_fdt_str_eq(fdt, h, nameoff, "linux,usable-memory") ||
			    sp16_fdt_str_eq(fdt, h, nameoff, "linux,usable-memory-range")) {
				return -EINVAL;
			}
			if (sp16_fdt_str_eq(fdt, h, nameoff, "device_type")) {
				mem_node.is_memory = prop_len == 7U &&
					memcmp(fdt + cur + 12U, "memory", 7U) == 0;
			} else if (sp16_fdt_str_eq(fdt, h, nameoff, "reg")) {
				mem_node.reg_off = cur + 12U;
				mem_node.reg_len = (size_t)prop_len;
			} else if (depth == 1U && prop_len == 4U &&
				   sp16_fdt_str_eq(fdt, h, nameoff,
						   "#address-cells")) {
				out->addr_cells = sp16_read_be32(fdt + cur + 12U);
			} else if (depth == 1U && prop_len == 4U &&
				   sp16_fdt_str_eq(fdt, h, nameoff,
						   "#size-cells")) {
				out->size_cells = sp16_read_be32(fdt + cur + 12U);
			}
			if (in_chosen && depth == 2U) {
				if (!out->bootargs_found &&
				    sp16_fdt_str_eq(fdt, h, nameoff, "bootargs")) {
					out->bootargs_found = 1;
					out->bootargs_off = cur;
					out->bootargs_old_pad = pad_prop;
				} else if (!out->initrd_start_found &&
					   sp16_fdt_str_eq(fdt, h, nameoff,
							   "linux,initrd-start")) {
					out->initrd_start_found = 1;
					out->initrd_start_off = cur;
					out->initrd_start_old_pad = pad_prop;
				} else if (!out->initrd_end_found &&
					   sp16_fdt_str_eq(fdt, h, nameoff,
							   "linux,initrd-end")) {
					out->initrd_end_found = 1;
					out->initrd_end_off = cur;
					out->initrd_end_old_pad = pad_prop;
				}
			}
			cur += 12U + pad_prop;
		} else if (tok == SP16_FDT_NOP) {
			cur += 4U;
		} else if (tok == SP16_FDT_END) {
			if (depth != 0U) {
				return -EINVAL;
			}
			found_end = 1;
			break;
		} else {
			return -EINVAL;
		}
	}

	if (!found_root || !found_end || out->root_end == 0U) {
		return -EINVAL;
	}
	return 0;
}

static int sp16_fdt_scan_chosen(const uint8_t *fdt, const struct sp16_fdt_hdr *h,
				struct sp16_fdt_chosen_scan *out)
{
	return sp16_fdt_scan(fdt, h, 0U, out);
}

/*
 * The decompressor keeps the RAM base it takes from its own address only if a
 * memory node covers it. Otherwise it unpacks at the lowest declared region,
 * which the layout checks know nothing about. With no region it keeps the base.
 */
int sp16_fdt_check_mem_base(const uint8_t *fdt, size_t len, uint32_t load_addr)
{
	struct sp16_fdt_hdr h;
	struct sp16_fdt_chosen_scan scan;
	int rc;

	rc = sp16_kexec_validate_dtb(fdt, len);
	if (rc != 0) {
		return rc;
	}
	sp16_fdt_load_hdr(fdt, &h);
	rc = sp16_fdt_scan(fdt, &h, load_addr & SP16_ZRELADDR_MASK, &scan);
	if (rc != 0) {
		return rc;
	}
	if (scan.addr_cells != 1U || scan.size_cells != 1U) {
		return -EINVAL;
	}
	return (!scan.mem_found || scan.mem_covers_base) ? 0 : -EINVAL;
}

static void sp16_fdt_shift_right(uint8_t *fdt, struct sp16_fdt_hdr *h,
				 size_t pos, size_t delta, int grow_struct,
				 int grow_strings)
{
	if (delta == 0U) {
		return;
	}
	if (pos < (size_t)h->totalsize) {
		memmove(fdt + pos + delta, fdt + pos,
			(size_t)h->totalsize - pos);
	}
	if (grow_struct) {
		h->size_dt_struct += (uint32_t)delta;
	}
	if (grow_strings) {
		h->size_dt_strings += (uint32_t)delta;
	}
	if ((size_t)h->off_dt_strings >= pos && !grow_strings) {
		h->off_dt_strings += (uint32_t)delta;
	}
	if ((size_t)h->off_dt_struct >= pos && !grow_struct) {
		h->off_dt_struct += (uint32_t)delta;
	}
	if ((size_t)h->off_mem_rsvmap >= pos) {
		h->off_mem_rsvmap += (uint32_t)delta;
	}
	h->totalsize += (uint32_t)delta;
}

static void sp16_fdt_shift_left(uint8_t *fdt, struct sp16_fdt_hdr *h,
				size_t pos, size_t shrink)
{
	if (shrink == 0U) {
		return;
	}
	if (pos < (size_t)h->totalsize) {
		memmove(fdt + pos - shrink, fdt + pos,
			(size_t)h->totalsize - pos);
	}
	h->size_dt_struct -= (uint32_t)shrink;
	if ((size_t)h->off_dt_strings >= pos) {
		h->off_dt_strings -= (uint32_t)shrink;
	}
	if ((size_t)h->off_mem_rsvmap >= pos) {
		h->off_mem_rsvmap -= (uint32_t)shrink;
	}
	h->totalsize -= (uint32_t)shrink;
}

static uint32_t sp16_fdt_ensure_string(uint8_t *fdt, struct sp16_fdt_hdr *h,
				       const char *str)
{
	uint32_t off;
	size_t slen;
	size_t add_len;
	size_t insert_pos;

	if (sp16_fdt_find_string(fdt, h, str, &off)) {
		return off;
	}
	slen = strlen(str) + 1U;
	add_len = slen;
	if (h->off_dt_strings < h->off_dt_struct) {
		add_len = sp16_fdt_align4(slen);
	}
	insert_pos = (size_t)h->off_dt_strings + (size_t)h->size_dt_strings;
	off = h->size_dt_strings;
	sp16_fdt_shift_right(fdt, h, insert_pos, add_len, 0, 1);
	memcpy(fdt + insert_pos, str, slen);
	if (add_len > slen) {
		memset(fdt + insert_pos + slen, 0, add_len - slen);
	}
	return off;
}

static int sp16_fdt_upsert_chosen_prop(uint8_t *fdt, struct sp16_fdt_hdr *h,
				       const char *name, const uint8_t *val,
				       size_t val_len)
{
	struct sp16_fdt_chosen_scan scan;
	uint32_t nameoff;
	size_t new_pad;
	int found;
	size_t prop_off;
	size_t old_pad;
	int rc;

	nameoff = 0U;
	if (!sp16_fdt_find_string(fdt, h, name, &nameoff)) {
		return -EINVAL;
	}
	rc = sp16_fdt_scan_chosen(fdt, h, &scan);
	if (rc != 0 || !scan.found_chosen) {
		return -EINVAL;
	}

	new_pad = sp16_fdt_align4(val_len);
	found = 0;
	prop_off = 0U;
	old_pad = 0U;
	if (strcmp(name, "bootargs") == 0 && scan.bootargs_found) {
		found = 1;
		prop_off = scan.bootargs_off;
		old_pad = scan.bootargs_old_pad;
	} else if (strcmp(name, "linux,initrd-start") == 0 &&
		   scan.initrd_start_found) {
		found = 1;
		prop_off = scan.initrd_start_off;
		old_pad = scan.initrd_start_old_pad;
	} else if (strcmp(name, "linux,initrd-end") == 0 &&
		   scan.initrd_end_found) {
		found = 1;
		prop_off = scan.initrd_end_off;
		old_pad = scan.initrd_end_old_pad;
	}

	if (found) {
		size_t val_end_old;

		val_end_old = prop_off + 12U + old_pad;
		if (new_pad > old_pad) {
			sp16_fdt_shift_right(fdt, h, val_end_old,
					     new_pad - old_pad, 1, 0);
		} else if (old_pad > new_pad) {
			sp16_fdt_shift_left(fdt, h, val_end_old,
					    old_pad - new_pad);
		}
		sp16_write_be32(fdt + prop_off + 4U, (uint32_t)val_len);
		sp16_write_be32(fdt + prop_off + 8U, nameoff);
		if (new_pad > val_len) {
			memset(fdt + prop_off + 12U + val_len, 0,
			       new_pad - val_len);
		}
		memcpy(fdt + prop_off + 12U, val, val_len);
	} else {
		size_t ins;

		ins = scan.chosen_end;
		sp16_fdt_shift_right(fdt, h, ins, 12U + new_pad, 1, 0);
		sp16_write_be32(fdt + ins + 0U, SP16_FDT_PROP);
		sp16_write_be32(fdt + ins + 4U, (uint32_t)val_len);
		sp16_write_be32(fdt + ins + 8U, nameoff);
		if (new_pad > val_len) {
			memset(fdt + ins + 12U + val_len, 0,
			       new_pad - val_len);
		}
		memcpy(fdt + ins + 12U, val, val_len);
	}
	return 0;
}

int sp16_fdt_patch_chosen(uint8_t *fdt, size_t fdt_cap, size_t *fdt_len_io,
			  const char *bootargs, uint32_t initrd_start,
			  uint32_t initrd_end)
{
	struct sp16_fdt_hdr h;
	struct sp16_fdt_chosen_scan scan;
	int do_bootargs;
	int do_initrd;
	size_t bootargs_len;
	size_t bootargs_pad;
	size_t add_str;
	size_t add_bytes;
	size_t sub_bytes;
	size_t peak_size;
	size_t final_size;
	uint32_t dummy_off;
	uint8_t be_u32[4];
	int rc;

	if (fdt == NULL || fdt_len_io == NULL) {
		return -EINVAL;
	}
	if (*fdt_len_io > fdt_cap) {
		return -EINVAL;
	}
	rc = sp16_kexec_validate_dtb(fdt, *fdt_len_io);
	if (rc != 0) {
		return rc;
	}

	sp16_fdt_load_hdr(fdt, &h);
	if (h.off_dt_struct < h.off_dt_strings) {
		if (h.size_dt_struct > (h.off_dt_strings - h.off_dt_struct)) {
			return -EINVAL;
		}
	} else {
		if (h.size_dt_strings > (h.off_dt_struct - h.off_dt_strings)) {
			return -EINVAL;
		}
	}

	rc = sp16_fdt_scan_chosen(fdt, &h, &scan);
	if (rc != 0) {
		return rc;
	}

	do_bootargs = (bootargs != NULL && bootargs[0] != '\0') ? 1 : 0;
	do_initrd = (initrd_end > initrd_start) ? 1 : 0;
	if (!do_bootargs && !do_initrd) {
		return 0;
	}

	add_str = 0U;
	add_bytes = 0U;
	sub_bytes = 0U;
	bootargs_len = 0U;
	bootargs_pad = 0U;

	if (!scan.found_chosen) {
		add_bytes += 16U;
	}
	if (do_bootargs) {
		bootargs_len = strlen(bootargs) + 1U;
		if (bootargs_len > (size_t)SP16_DTB_MAX_SIZE) {
			return -ENOSPC;
		}
		bootargs_pad = sp16_fdt_align4(bootargs_len);
		if (!sp16_fdt_find_string(fdt, &h, "bootargs", &dummy_off)) {
			add_str += strlen("bootargs") + 1U;
		}
		if (scan.bootargs_found) {
			if (bootargs_pad > scan.bootargs_old_pad) {
				add_bytes += bootargs_pad - scan.bootargs_old_pad;
			} else {
				sub_bytes += scan.bootargs_old_pad - bootargs_pad;
			}
		} else {
			add_bytes += 12U + bootargs_pad;
		}
	}
	if (do_initrd) {
		if (!sp16_fdt_find_string(fdt, &h, "linux,initrd-start",
					  &dummy_off)) {
			add_str += strlen("linux,initrd-start") + 1U;
		}
		if (!sp16_fdt_find_string(fdt, &h, "linux,initrd-end",
					  &dummy_off)) {
			add_str += strlen("linux,initrd-end") + 1U;
		}
		if (scan.initrd_start_found) {
			if (4U > scan.initrd_start_old_pad) {
				add_bytes += 4U - scan.initrd_start_old_pad;
			} else {
				sub_bytes += scan.initrd_start_old_pad - 4U;
			}
		} else {
			add_bytes += 16U;
		}
		if (scan.initrd_end_found) {
			if (4U > scan.initrd_end_old_pad) {
				add_bytes += 4U - scan.initrd_end_old_pad;
			} else {
				sub_bytes += scan.initrd_end_old_pad - 4U;
			}
		} else {
			add_bytes += 16U;
		}
	}

	if (add_str > 0U && h.off_dt_strings < h.off_dt_struct) {
		add_str = sp16_fdt_align4(add_str) + 12U;
	}
	if (add_str > (fdt_cap - (size_t)h.totalsize)) {
		return -ENOSPC;
	}
	if (add_bytes > (fdt_cap - (size_t)h.totalsize - add_str)) {
		return -ENOSPC;
	}
	peak_size = (size_t)h.totalsize + add_str + add_bytes;
	final_size = peak_size - sub_bytes;
	if (peak_size > (size_t)SP16_DTB_MAX_SIZE ||
	    final_size > (size_t)SP16_DTB_MAX_SIZE) {
		return -ENOSPC;
	}

	if (do_bootargs) {
		(void)sp16_fdt_ensure_string(fdt, &h, "bootargs");
	}
	if (do_initrd) {
		(void)sp16_fdt_ensure_string(fdt, &h, "linux,initrd-start");
		(void)sp16_fdt_ensure_string(fdt, &h, "linux,initrd-end");
	}

	if (!scan.found_chosen) {
		size_t ins;

		rc = sp16_fdt_scan_chosen(fdt, &h, &scan);
		if (rc != 0) {
			return rc;
		}
		ins = scan.root_end;
		sp16_fdt_shift_right(fdt, &h, ins, 16U, 1, 0);
		sp16_write_be32(fdt + ins + 0U, SP16_FDT_BEGIN_NODE);
		memcpy(fdt + ins + 4U, "chosen\0\0", 8U);
		sp16_write_be32(fdt + ins + 12U, SP16_FDT_END_NODE);
	}

	if (do_bootargs) {
		rc = sp16_fdt_upsert_chosen_prop(fdt, &h, "bootargs",
						 (const uint8_t *)bootargs,
						 bootargs_len);
		if (rc != 0) {
			return rc;
		}
	}
	if (do_initrd) {
		sp16_write_be32(be_u32, initrd_start);
		rc = sp16_fdt_upsert_chosen_prop(fdt, &h, "linux,initrd-start",
						 be_u32, 4U);
		if (rc != 0) {
			return rc;
		}
		sp16_write_be32(be_u32, initrd_end);
		rc = sp16_fdt_upsert_chosen_prop(fdt, &h, "linux,initrd-end",
						 be_u32, 4U);
		if (rc != 0) {
			return rc;
		}
	}

	sp16_fdt_store_hdr(fdt, &h);
	*fdt_len_io = (size_t)h.totalsize;
	return 0;
}
