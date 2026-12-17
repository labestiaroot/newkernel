/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kexec_ram.c - Volatile DDR3 kexec loader for stock TORAIZ SP-16 (3.0.101)
 *
 * Implements L1 module parameters (image_path, cmdline, load_addr, atags_addr)
 * and L2 /proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status} staging
 * interface per LOADER-ABI-CONTRACT.md.
 */

#include <linux/init.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/gfp.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/cpumask.h>
#include <linux/kallsyms.h>
#include <linux/uaccess.h>
#include <linux/fb.h>
#include <linux/string.h>
#ifndef SP16_HOST_TEST
#include <linux/magic.h>
#include <linux/mount.h>
#endif
#include <asm/page.h>
#include <asm/io.h>
#include <asm/cacheflush.h>
#include <asm/outercache.h>
#include <asm/system.h>

#include "kexec_validate.h"
#include "kexec_trampoline_abi.h"

#if defined(SP16_HOST_TEST) && !defined(__KERNEL__)
extern const unsigned char sp16_kexec_trampoline_start[];
extern const unsigned char sp16_kexec_trampoline_end[];
#endif

#define SP16_MACH_TYPE_MX6Q_SABRESD 0x0F8CU
#define SP16_MAX_HOLD_PAGES         16384U
#define SP16_ATAGS_MIN_ADDR         0x10000100UL

#define SP16_GIC_DIST_PHYS          0x00A01000UL
#define SP16_GIC_DIST_CTRL          0x000U
#define SP16_GIC_DIST_CTR           0x004U
#define SP16_GIC_DIST_ENABLE_CLEAR  0x180U

#define SP16_RAMOOPS_MARKER_OFFSET  0x000FF000U
#define SP16_RAMOOPS_MARKER_PHYS    (SP16_RAMOOPS_START + SP16_RAMOOPS_MARKER_OFFSET)

#define SP16_IMX2_WDT_PHYS          0x020BC000UL
#define SP16_IMX2_WDT_WCR           0x00U
#define SP16_IMX2_WDT_WSR           0x02U
#define SP16_IMX2_WDT_WDE           (1U << 2)
#define SP16_IMX2_WDT_SEQ1          0x5555U
#define SP16_IMX2_WDT_SEQ2          0xAAAAU

#define SP16_FB0_WIDTH              800U
#define SP16_FB0_HEIGHT             480U
#define SP16_FB0_BPP                16U
#define SP16_FB0_STRIDE             1600U
#define SP16_FB0_SMEM_MIN           768000U
#define SP16_FB0_BAND0_PIXELS       64000U
#define SP16_FB0_BAND0_AMBER        0xFC00U

#define SP16_RAMOOPS_HDR_MAGIC      0x53503136U
#define SP16_RAMOOPS_HDR_VERSION    1U
#define SP16_RAMOOPS_HDR_STAGE      2U
#define SP16_RAMOOPS_HDR_BAND       0U

#ifdef SP16_HOST_TEST
#define SP16_TESTABLE
#else
#define SP16_TESTABLE static
#endif

static char *image_path = "";
#ifndef SP16_HOST_TEST
module_param(image_path, charp, 0444);
MODULE_PARM_DESC(image_path, "Absolute tmpfs path to zImage for immediate L1 kexec");
#endif

static char *cmdline = "";
#ifndef SP16_HOST_TEST
module_param(cmdline, charp, 0444);
MODULE_PARM_DESC(cmdline, "ASCII kernel command line (max 1023 chars)");
#endif

static unsigned long load_addr = 0x12000000UL;
#ifndef SP16_HOST_TEST
module_param(load_addr, ulong, 0444);
MODULE_PARM_DESC(load_addr, "Physical DDR3 load address (default 0x12000000)");
#endif

static unsigned long atags_addr = 0x00000000UL;
#ifndef SP16_HOST_TEST
module_param(atags_addr, ulong, 0444);
MODULE_PARM_DESC(atags_addr, "Physical ATAGS address (0 for appended/external DTB)");
#endif

static unsigned int wdt_timeout_sec = 0U;
#ifndef SP16_HOST_TEST
module_param(wdt_timeout_sec, uint, 0444);
MODULE_PARM_DESC(wdt_timeout_sec, "Optional pre-jump WDOG1 MMIO timeout in seconds (0=disabled, 10..128)");
#endif

static unsigned int ramoops_probe = 0U;
#ifndef SP16_HOST_TEST
module_param(ramoops_probe, uint, 0444);
MODULE_PARM_DESC(ramoops_probe, "Write SP16 pre-jump ramoops retention marker at 0x4FFFF000 (0|1)");
#endif

typedef void (*sp16_setup_mm_fn_t)(char mode);
typedef void (*sp16_flush_cache_fn_t)(void);
typedef void (*sp16_trampoline_fn_t)(uint32_t args_phys);

enum sp16_payload_kind {
	SP16_PAYLOAD_IMAGE = 0,
	SP16_PAYLOAD_DTB = 1,
	SP16_PAYLOAD_INITRD = 2
};

struct sp16_payload_buf {
	void **pages;
	size_t capacity_pages;
	size_t num_pages;
	size_t bytes;
};

struct sp16_staging_session {
	enum sp16_payload_kind kind;
	struct sp16_payload_buf pending;
	size_t max_bytes;
	size_t expected_bytes;
	int header_checked;
	int committed;
	int error;
};

struct sp16_kexec_state {
	struct mutex lock;
	struct sp16_payload_buf image;
	struct sp16_payload_buf dtb;
	struct sp16_payload_buf initrd;
	char cmdline[SP16_CMDLINE_MAX_LEN + 1U];
	int staging_active;
	int booting;
	struct proc_dir_entry *proc_dir;
	struct proc_dir_entry *proc_image;
	struct proc_dir_entry *proc_dtb;
	struct proc_dir_entry *proc_initrd;
	struct proc_dir_entry *proc_cmdline;
	struct proc_dir_entry *proc_boot;
	struct proc_dir_entry *proc_status;
};

static struct sp16_kexec_state g_state;
static sp16_flush_cache_fn_t g_proc_fin_fn = NULL;
#ifndef SP16_HOST_TEST
static void __iomem *g_gic_dist_base = NULL;
#endif

static uint32_t sp16_le32(const uint8_t *p)
{
	return ((uint32_t)p[0]) |
	       ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) |
	       ((uint32_t)p[3] << 24);
}

static uint32_t sp16_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) |
	       ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) |
	       ((uint32_t)p[3]);
}

#ifdef SP16_HOST_TEST
static inline void *sp16_alloc_order_va(unsigned int order)
{
	(void)order;
	return NULL;
}

static inline void sp16_free_order_va(void *va, unsigned int order)
{
	(void)va;
	(void)order;
}

static inline uint32_t sp16_va_to_phys(void *va)
{
	return (uint32_t)(unsigned long)va;
}
#else
static inline void *sp16_alloc_order_va(unsigned int order)
{
	return (void *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, order);
}

static inline void sp16_free_order_va(void *va, unsigned int order)
{
	if (va != NULL) {
		free_pages((unsigned long)va, order);
	}
}

static inline uint32_t sp16_va_to_phys(void *va)
{
	return (uint32_t)virt_to_phys(va);
}
#endif

static void sp16_payload_free(struct sp16_payload_buf *buf)
{
	size_t i;

	if (buf->pages != NULL) {
		for (i = 0U; i < buf->num_pages; i++) {
			if (buf->pages[i] != NULL) {
				sp16_free_order_va(buf->pages[i], 0U);
			}
		}
		vfree(buf->pages);
	}
	buf->pages = NULL;
	buf->capacity_pages = 0U;
	buf->num_pages = 0U;
	buf->bytes = 0U;
}

static int sp16_payload_init(struct sp16_payload_buf *buf, size_t max_bytes)
{
	size_t cap;

	memset(buf, 0, sizeof(*buf));
	cap = (max_bytes + PAGE_SIZE - 1U) / PAGE_SIZE;
	if (cap == 0U) {
		return -EINVAL;
	}
	buf->pages = vmalloc(cap * sizeof(void *));
	if (buf->pages == NULL) {
		return -ENOMEM;
	}
	memset(buf->pages, 0, cap * sizeof(void *));
	buf->capacity_pages = cap;
	return 0;
}

static void sp16_payload_replace(struct sp16_payload_buf *dst,
				 struct sp16_payload_buf *src)
{
	sp16_payload_free(dst);
	*dst = *src;
	memset(src, 0, sizeof(*src));
}

static int sp16_payload_append_page(struct sp16_payload_buf *buf,
				    void **out_page)
{
	void *pg;

	if (buf->num_pages >= buf->capacity_pages) {
		return -EINVAL;
	}
	pg = sp16_alloc_order_va(0U);
	if (pg == NULL) {
		return -ENOMEM;
	}
	buf->pages[buf->num_pages] = pg;
	buf->num_pages++;
	*out_page = pg;
	return 0;
}

static int sp16_payload_read_bytes(const struct sp16_payload_buf *buf,
				   size_t offset, uint8_t *dst, size_t count)
{
	size_t copied;

	if (offset > buf->bytes || count > (buf->bytes - offset)) {
		return -EINVAL;
	}
	copied = 0U;
	while (copied < count) {
		size_t pos;
		size_t pg_idx;
		size_t pg_off;
		size_t chunk;
		const uint8_t *pg_ptr;

		pos = offset + copied;
		pg_idx = pos / PAGE_SIZE;
		pg_off = pos % PAGE_SIZE;
		if (pg_idx >= buf->num_pages || buf->pages[pg_idx] == NULL) {
			return -EINVAL;
		}
		chunk = PAGE_SIZE - pg_off;
		if (chunk > (count - copied)) {
			chunk = count - copied;
		}
		pg_ptr = (const uint8_t *)buf->pages[pg_idx];
		memcpy(dst + copied, pg_ptr + pg_off, chunk);
		copied += chunk;
	}
	return 0;
}

static int sp16_payload_validate_zimage(const struct sp16_payload_buf *buf)
{
	uint8_t hdr[SP16_ZIMAGE_MIN_SIZE];
	uint8_t tail_hdr[8];
	uint32_t magic;
	uint32_t z_start;
	uint32_t z_end;
	uint32_t header_size;
	size_t tail_len;
	uint32_t fdt_totalsize;
	int rc;

	if (buf->bytes < SP16_ZIMAGE_MIN_SIZE ||
	    buf->bytes > SP16_ZIMAGE_MAX_SIZE) {
		return -EINVAL;
	}
	rc = sp16_payload_read_bytes(buf, 0U, hdr, sizeof(hdr));
	if (rc != 0) {
		return rc;
	}
	magic = sp16_le32(hdr + 0x24);
	if (magic != SP16_ZIMAGE_MAGIC) {
		return -EINVAL;
	}
	z_start = sp16_le32(hdr + 0x28);
	z_end = sp16_le32(hdr + 0x2C);
	if (z_end < z_start) {
		return -EINVAL;
	}
	header_size = z_end - z_start;
	if (header_size == 0U || (size_t)header_size > buf->bytes) {
		return -EINVAL;
	}
	if (buf->bytes > (size_t)header_size) {
		tail_len = buf->bytes - (size_t)header_size;
		if (tail_len >= 4U) {
			size_t to_read;

			to_read = (tail_len >= 8U) ? 8U : 4U;
			rc = sp16_payload_read_bytes(buf, (size_t)header_size,
						     tail_hdr, to_read);
			if (rc != 0) {
				return rc;
			}
			if (sp16_be32(tail_hdr) != SP16_FDT_MAGIC) {
				return -EINVAL;
			}
			if (tail_len < SP16_DTB_MIN_SIZE) {
				return -EINVAL;
			}
			fdt_totalsize = sp16_be32(tail_hdr + 4U);
			if (fdt_totalsize < SP16_DTB_MIN_SIZE ||
			    fdt_totalsize > SP16_DTB_MAX_SIZE ||
			    (size_t)fdt_totalsize > tail_len) {
				return -EINVAL;
			}
		}
	}
	return 0;
}

static int sp16_payload_validate_dtb(const struct sp16_payload_buf *buf)
{
	uint8_t hdr[SP16_DTB_MIN_SIZE];
	uint32_t totalsize;
	uint32_t off_dt_struct;
	uint32_t off_dt_strings;
	uint32_t off_mem_rsvmap;
	uint32_t version;
	uint32_t last_comp_version;
	uint32_t size_dt_strings;
	uint32_t size_dt_struct;
	int rc;

	if (buf->bytes < SP16_DTB_MIN_SIZE || buf->bytes > SP16_DTB_MAX_SIZE) {
		return -EINVAL;
	}
	rc = sp16_payload_read_bytes(buf, 0U, hdr, sizeof(hdr));
	if (rc != 0) {
		return rc;
	}
	if (sp16_be32(hdr) != SP16_FDT_MAGIC) {
		return -EINVAL;
	}
	totalsize = sp16_be32(hdr + 4U);
	if (totalsize != (uint32_t)buf->bytes) {
		return -EINVAL;
	}
	off_dt_struct = sp16_be32(hdr + 8U);
	off_dt_strings = sp16_be32(hdr + 12U);
	off_mem_rsvmap = sp16_be32(hdr + 16U);
	version = sp16_be32(hdr + 20U);
	last_comp_version = sp16_be32(hdr + 24U);
	size_dt_strings = sp16_be32(hdr + 32U);
	size_dt_struct = sp16_be32(hdr + 36U);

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

static int sp16_phys_overlaps(uint32_t phys, uint32_t size,
			      uint32_t dst_start, uint32_t dst_bytes)
{
	uint32_t src_end;
	uint32_t dst_end;

	if (size == 0U || dst_bytes == 0U) {
		return 0;
	}
	if ((0xFFFFFFFFU - phys) < (size - 1U)) {
		return 1;
	}
	if ((0xFFFFFFFFU - dst_start) < (dst_bytes - 1U)) {
		return 1;
	}
	src_end = phys + (size - 1U);
	dst_end = dst_start + (dst_bytes - 1U);
	return !(src_end < dst_start || phys > dst_end);
}

static int sp16_phys_is_safe(uint32_t phys, uint32_t size,
			     uint32_t dst_start, uint32_t dst_bytes)
{
	if (sp16_phys_overlaps(phys, size, dst_start, dst_bytes)) {
		return 0;
	}
	if (sp16_phys_overlaps(phys, size, SP16_RAMOOPS_START,
			       (SP16_RAMOOPS_END - SP16_RAMOOPS_START) + 1U)) {
		return 0;
	}
	return 1;
}

static int sp16_validate_atags_addr(unsigned long addr, uint32_t load_start,
				    uint32_t total_bytes)
{
	if (addr == 0UL) {
		return 0;
	}
	if ((addr & 0x3UL) != 0UL) {
		return -EINVAL;
	}
	if (addr < SP16_ATAGS_MIN_ADDR ||
	    addr > (unsigned long)SP16_DDR3_MAX_LOAD_ADDR) {
		return -EINVAL;
	}
	if (total_bytes > 0U &&
	    sp16_phys_overlaps((uint32_t)addr, 4U, load_start, total_bytes)) {
		return -EINVAL;
	}
	return 0;
}

static void sp16_release_held_blocks(void **held, size_t count,
				     unsigned int order)
{
	size_t i;

	if (held == NULL) {
		return;
	}
	for (i = 0U; i < count; i++) {
		if (held[i] != NULL) {
			sp16_free_order_va(held[i], order);
		}
	}
	vfree(held);
}

static void *sp16_alloc_safe_order_pages(unsigned int order,
					 uint32_t dst_start,
					 uint32_t dst_bytes)
{
	void **held;
	size_t max_held;
	size_t held_count;
	void *va;
	uint32_t size;
	uint32_t phys;
	unsigned long step_pages;
	unsigned long held_pages;

	if (order >= MAX_ORDER) {
		return NULL;
	}
	step_pages = 1UL << order;
	if (step_pages > (unsigned long)SP16_MAX_HOLD_PAGES) {
		return NULL;
	}

	held = NULL;
	max_held = (size_t)((unsigned long)SP16_MAX_HOLD_PAGES / step_pages);
	held_count = 0U;
	size = (uint32_t)PAGE_SIZE << order;
	held_pages = 0UL;

	while (held_pages <= ((unsigned long)SP16_MAX_HOLD_PAGES - step_pages) &&
	       held_count < max_held) {
		va = sp16_alloc_order_va(order);
		if (va == NULL) {
			sp16_release_held_blocks(held, held_count, order);
			return NULL;
		}
		phys = sp16_va_to_phys(va);
		if (sp16_phys_is_safe(phys, size, dst_start, dst_bytes)) {
			sp16_release_held_blocks(held, held_count, order);
			return va;
		}
		if (held == NULL) {
			held = vmalloc(max_held * sizeof(void *));
			if (held == NULL) {
				sp16_free_order_va(va, order);
				return NULL;
			}
		}
		held[held_count] = va;
		held_count++;
		held_pages += step_pages;
	}

	sp16_release_held_blocks(held, held_count, order);
	return NULL;
}

static int sp16_relocate_payload_conflicts(struct sp16_payload_buf *buf,
					   uint32_t dst_start,
					   uint32_t dst_bytes)
{
	size_t i;
	uint32_t phys;
	void *safe_pg;

	for (i = 0U; i < buf->num_pages; i++) {
		phys = sp16_va_to_phys(buf->pages[i]);
		if (sp16_phys_is_safe(phys, (uint32_t)PAGE_SIZE,
				      dst_start, dst_bytes)) {
			continue;
		}
		safe_pg = sp16_alloc_safe_order_pages(0U, dst_start, dst_bytes);
		if (safe_pg == NULL) {
			return -ENOMEM;
		}
		memcpy(safe_pg, buf->pages[i], PAGE_SIZE);
		sp16_free_order_va(buf->pages[i], 0U);
		buf->pages[i] = safe_pg;
	}
	return 0;
}

static uint32_t sp16_crc32_ieee(const uint8_t *data, size_t len)
{
	uint32_t crc;
	size_t i;
	unsigned int bit;

	crc = 0xFFFFFFFFU;
	for (i = 0U; i < len; i++) {
		crc ^= (uint32_t)data[i];
		for (bit = 0U; bit < 8U; bit++) {
			if ((crc & 1U) != 0U) {
				crc = (crc >> 1) ^ 0xEDB88320U;
			} else {
				crc >>= 1;
			}
		}
	}
	return crc ^ 0xFFFFFFFFU;
}

static void sp16_put_le32(uint8_t *dst, uint32_t val)
{
	dst[0] = (uint8_t)(val & 0xFFU);
	dst[1] = (uint8_t)((val >> 8) & 0xFFU);
	dst[2] = (uint8_t)((val >> 16) & 0xFFU);
	dst[3] = (uint8_t)((val >> 24) & 0xFFU);
}

static int sp16_fb0_geometry_valid(const struct fb_info *info)
{
	return info->screen_base != NULL &&
	       info->var.xres == SP16_FB0_WIDTH &&
	       info->var.yres == SP16_FB0_HEIGHT &&
	       info->var.bits_per_pixel == SP16_FB0_BPP &&
	       info->fix.line_length == SP16_FB0_STRIDE &&
	       info->fix.smem_len >= SP16_FB0_SMEM_MIN;
}

static void sp16_fb0_query_cmdline_paddr(char *cmdline_buf, size_t cap,
					 uint32_t *out_fb_paddr)
{
	struct fb_info *info;
	uint32_t fb_paddr;

	*out_fb_paddr = 0U;
	if (num_registered_fb <= 0) {
		return;
	}
	info = registered_fb[0];
	if (info == NULL) {
		return;
	}
	if (!lock_fb_info(info)) {
		return;
	}
	if (!sp16_fb0_geometry_valid(info)) {
		unlock_fb_info(info);
		return;
	}

	fb_paddr = (uint32_t)info->fix.smem_start;
	*out_fb_paddr = fb_paddr;
	if (fb_paddr != 0U) {
		if (sp16_kexec_append_fb_paddr(cmdline_buf, cap, fb_paddr) != 0) {
			printk(KERN_WARNING
			       "kexec_ram: skipped sp16_fb_paddr cmdline append (fb=0x%08x)\n",
			       fb_paddr);
		}
	}
	unlock_fb_info(info);
}

static void sp16_fb0_prepare_and_band0(char *cmdline_buf, size_t cap,
				       uint32_t *out_fb_paddr)
{
	struct fb_info *info;
	struct fb_var_screeninfo var;
	uint32_t fb_paddr;
	u16 __iomem *fb_px;
	size_t i;

	*out_fb_paddr = 0U;
	if (num_registered_fb <= 0) {
		return;
	}
	info = registered_fb[0];
	if (info == NULL) {
		return;
	}
	if (!lock_fb_info(info)) {
		return;
	}

	if (!sp16_fb0_geometry_valid(info)) {
		unlock_fb_info(info);
		return;
	}

	if (info->var.xoffset != 0U || info->var.yoffset != 0U) {
		var = info->var;
		var.xoffset = 0U;
		var.yoffset = 0U;
		fb_pan_display(info, &var);
	}

	fb_paddr = (uint32_t)info->fix.smem_start;
	*out_fb_paddr = fb_paddr;
	if (fb_paddr != 0U) {
		if (sp16_kexec_append_fb_paddr(cmdline_buf, cap, fb_paddr) != 0) {
			printk(KERN_WARNING
			       "kexec_ram: skipped sp16_fb_paddr cmdline append (fb=0x%08x)\n",
			       fb_paddr);
		}
	}

	fb_px = (u16 __iomem *)info->screen_base;
	for (i = 0U; i < SP16_FB0_BAND0_PIXELS; i++) {
		writew((u16)SP16_FB0_BAND0_AMBER, fb_px + i);
	}
	wmb();

	unlock_fb_info(info);
}

static int sp16_write_ramoops_marker(uint32_t fb_paddr, uint32_t wdt_armed_sec)
{
	void __iomem *base;
	uint8_t hdr[32];
	uint32_t hdr_crc;
	size_t i;

	base = ioremap(SP16_RAMOOPS_MARKER_PHYS, PAGE_SIZE);
	if (base == NULL) {
		printk(KERN_ERR "kexec_ram: ioremap ramoops marker region failed\n");
		return -ENOMEM;
	}

	memset(hdr, 0, sizeof(hdr));
	sp16_put_le32(hdr + 0, SP16_RAMOOPS_HDR_MAGIC);
	hdr[4] = (uint8_t)(SP16_RAMOOPS_HDR_VERSION & 0xFFU);
	hdr[5] = (uint8_t)((SP16_RAMOOPS_HDR_VERSION >> 8) & 0xFFU);
	hdr[6] = (uint8_t)SP16_RAMOOPS_HDR_STAGE;
	hdr[7] = (uint8_t)SP16_RAMOOPS_HDR_BAND;
	sp16_put_le32(hdr + 8, 1U);
	sp16_put_le32(hdr + 12, wdt_armed_sec);
	sp16_put_le32(hdr + 16, fb_paddr);
	sp16_put_le32(hdr + 20, 0U);
	sp16_put_le32(hdr + 24, 0U);
	hdr_crc = sp16_crc32_ieee(hdr, 28U);
	sp16_put_le32(hdr + 28, hdr_crc);

	for (i = 0U; i < 8U; i++) {
		writel(sp16_le32(hdr + (i * 4U)),
		       (volatile void __iomem *)((u32 __iomem *)base + i));
	}
	wmb();
	iounmap(base);
	return 0;
}

static int sp16_arm_imx2_wdt(uint32_t timeout_sec)
{
	void __iomem *wdt_base;
	uint16_t cur_wcr;
	uint16_t new_wcr;

	if (timeout_sec < 10U || timeout_sec > 128U) {
		return -EINVAL;
	}
	wdt_base = ioremap(SP16_IMX2_WDT_PHYS, PAGE_SIZE);
	if (wdt_base == NULL) {
		printk(KERN_ERR "kexec_ram: ioremap WDOG1 MMIO failed\n");
		return -ENOMEM;
	}

	cur_wcr = readw((const volatile void __iomem *)((const u8 __iomem *)wdt_base + SP16_IMX2_WDT_WCR));
	new_wcr = sp16_kexec_wdt_wcr_value(cur_wcr, timeout_sec);

	writew((u16)(new_wcr & (uint16_t)(~SP16_IMX2_WDT_WDE)),
	       (volatile void __iomem *)((u8 __iomem *)wdt_base + SP16_IMX2_WDT_WCR));
	writew(new_wcr,
	       (volatile void __iomem *)((u8 __iomem *)wdt_base + SP16_IMX2_WDT_WCR));
	writew((u16)SP16_IMX2_WDT_SEQ1,
	       (volatile void __iomem *)((u8 __iomem *)wdt_base + SP16_IMX2_WDT_WSR));
	writew((u16)SP16_IMX2_WDT_SEQ2,
	       (volatile void __iomem *)((u8 __iomem *)wdt_base + SP16_IMX2_WDT_WSR));
	wmb();
	iounmap(wdt_base);
	return 0;
}

static uint32_t sp16_query_fb0_smem_start(void)
{
	struct fb_info *info;
	unsigned long smem;

	if (num_registered_fb <= 0) {
		return 0U;
	}
	info = registered_fb[0];
	if (info == NULL) {
		return 0U;
	}
	if (!lock_fb_info(info)) {
		return 0U;
	}
	smem = info->fix.smem_start;
	unlock_fb_info(info);
	return (uint32_t)smem;
}

static size_t sp16_append_chunks_bounded(struct sp16_kexec_chunk *chunks,
					 size_t cur_count,
					 const struct sp16_payload_buf *buf,
					 uint32_t dst_base,
					 size_t max_bytes)
{
	size_t i;
	size_t rem;
	uint32_t dst;
	uint32_t src_phys;
	size_t chunk_bytes;
	uint32_t words;
	int prev_full_page;

	rem = (max_bytes < buf->bytes) ? max_bytes : buf->bytes;
	dst = dst_base;
	prev_full_page = 0;

	for (i = 0U; i < buf->num_pages && rem > 0U; i++) {
		chunk_bytes = (rem >= PAGE_SIZE) ? PAGE_SIZE : rem;
		words = (uint32_t)((chunk_bytes + 3U) >> 2);
		src_phys = sp16_va_to_phys(buf->pages[i]);

		if (cur_count > 0U && prev_full_page &&
		    (chunks[cur_count - 1U].phys_src +
		     (chunks[cur_count - 1U].word_count << 2)) == src_phys &&
		    (chunks[cur_count - 1U].phys_dst +
		     (chunks[cur_count - 1U].word_count << 2)) == dst) {
			chunks[cur_count - 1U].word_count += words;
		} else {
			chunks[cur_count].phys_src = src_phys;
			chunks[cur_count].phys_dst = dst;
			chunks[cur_count].word_count = words;
			cur_count++;
		}

		prev_full_page = (chunk_bytes == PAGE_SIZE);
		dst += (uint32_t)PAGE_SIZE;
		rem -= chunk_bytes;
	}

	return cur_count;
}

#ifndef SP16_HOST_TEST
static void sp16_gic_dist_mask_all(void)
{
	uint32_t ctr;
	uint32_t regs;
	uint32_t i;

	if (g_gic_dist_base == NULL) {
		return;
	}
	writel(0U,
	       (volatile void __iomem *)((u8 __iomem *)g_gic_dist_base + SP16_GIC_DIST_CTRL));
	ctr = readl((const volatile void __iomem *)((const u8 __iomem *)g_gic_dist_base + SP16_GIC_DIST_CTR));
	regs = (ctr & 0x1FU) + 1U;
	if (regs > 32U) {
		regs = 32U;
	}
	for (i = 0U; i < regs; i++) {
		writel(0xFFFFFFFFU,
		       (volatile void __iomem *)((u8 __iomem *)g_gic_dist_base +
						 SP16_GIC_DIST_ENABLE_CLEAR + (i * 4U)));
	}
	wmb();
}
#endif

SP16_TESTABLE void sp16_kexec_ring0_quiesce_and_jump(
	sp16_flush_cache_fn_t flush_fn,
	sp16_setup_mm_fn_t setup_mm_fn,
	sp16_trampoline_fn_t tramp_fn,
	uint32_t args_phys)
{
	local_irq_disable();
	local_fiq_disable();
#ifndef SP16_HOST_TEST
	sp16_gic_dist_mask_all();
#endif
	setup_mm_fn(0);
	flush_fn();
	outer_flush_all();
	outer_disable();
	if (g_proc_fin_fn != NULL) {
		g_proc_fin_fn();
	}
	dsb();
	isb();

	tramp_fn(args_phys);

#ifdef SP16_HOST_TEST
	return;
#else
	while (1) {
		cpu_relax();
	}
#endif
}

static int sp16_pack_buffer_pages(struct sp16_payload_buf *dst,
				  const uint8_t *src, size_t len)
{
	size_t copied;
	void *pg;
	int rc;

	rc = sp16_payload_init(dst, len);
	if (rc != 0) {
		return rc;
	}
	copied = 0U;
	while (copied < len) {
		size_t chunk;

		rc = sp16_payload_append_page(dst, &pg);
		if (rc != 0) {
			sp16_payload_free(dst);
			return rc;
		}
		chunk = len - copied;
		if (chunk > PAGE_SIZE) {
			chunk = PAGE_SIZE;
		}
		memcpy(pg, src + copied, chunk);
		copied += chunk;
	}
	dst->bytes = len;
	return 0;
}

SP16_TESTABLE int sp16_kexec_execute_handoff(void)
{
	sp16_setup_mm_fn_t setup_mm_fn;
	sp16_flush_cache_fn_t flush_fn;
	sp16_trampoline_fn_t tramp_fn;
	unsigned long tramp_size;
	uint8_t zimage_hdr[SP16_ZIMAGE_MIN_SIZE];
	uint32_t z_start;
	uint32_t z_end;
	uint32_t header_size;
	size_t image_copy_bytes;
	int have_dtb;
	int dtb_from_appended;
	size_t dtb_src_len;
	size_t dtb_cap;
	size_t patched_len;
	uint8_t *dtb_work;
	struct sp16_payload_buf patched_dtb;
	uint32_t image_dst;
	uint32_t image_aligned;
	uint32_t dtb_dst;
	uint32_t initrd_dst;
	uint32_t total_dst_bytes;
	size_t max_chunks;
	size_t chunk_count;
	unsigned int chunks_order;
	void *tramp_page;
	void *args_page;
	void *chunks_page;
	void *tramp_virt;
	uint32_t tramp_phys;
	uint32_t args_phys;
	uint32_t chunks_phys;
	struct sp16_kexec_chunk *chunks;
	struct sp16_kexec_trampoline_args *args;
	uint32_t fb_smem_start;
	int rc;

	if (g_state.image.bytes < SP16_ZIMAGE_MIN_SIZE) {
		return -ENOENT;
	}
	if (sp16_kexec_validate_wdt_timeout((uint32_t)wdt_timeout_sec) != 0 ||
	    ramoops_probe > 1U) {
		return -EINVAL;
	}
	if (num_online_cpus() != 1U) {
		return -EBUSY;
	}

	rc = sp16_payload_validate_zimage(&g_state.image);
	if (rc != 0) {
		return rc;
	}
	rc = sp16_payload_read_bytes(&g_state.image, 0U, zimage_hdr,
				     sizeof(zimage_hdr));
	if (rc != 0) {
		return rc;
	}
	z_start = sp16_le32(zimage_hdr + 0x28);
	z_end = sp16_le32(zimage_hdr + 0x2C);
	header_size = z_end - z_start;
	image_copy_bytes = g_state.image.bytes;

	have_dtb = 0;
	dtb_from_appended = 0;
	dtb_src_len = 0U;
	dtb_cap = 0U;
	memset(&patched_dtb, 0, sizeof(patched_dtb));

	if (g_state.dtb.bytes > 0U) {
		rc = sp16_payload_validate_dtb(&g_state.dtb);
		if (rc != 0) {
			return rc;
		}
		have_dtb = 1;
		dtb_src_len = g_state.dtb.bytes;
		if (g_state.image.bytes > (size_t)header_size &&
		    (g_state.image.bytes - (size_t)header_size) >= SP16_DTB_MIN_SIZE) {
			image_copy_bytes = (size_t)header_size;
		}
	} else if (g_state.image.bytes > (size_t)header_size) {
		size_t tail_len;
		uint8_t tail_hdr[8];

		tail_len = g_state.image.bytes - (size_t)header_size;
		if (tail_len >= SP16_DTB_MIN_SIZE) {
			rc = sp16_payload_read_bytes(&g_state.image,
						     (size_t)header_size,
						     tail_hdr,
						     sizeof(tail_hdr));
			if (rc != 0) {
				return rc;
			}
			if (sp16_be32(tail_hdr) == SP16_FDT_MAGIC) {
				uint32_t fdt_totalsize;

				fdt_totalsize = sp16_be32(tail_hdr + 4U);
				if (fdt_totalsize < SP16_DTB_MIN_SIZE ||
				    fdt_totalsize > SP16_DTB_MAX_SIZE ||
				    (size_t)fdt_totalsize > tail_len) {
					return -EINVAL;
				}
				have_dtb = 1;
				dtb_from_appended = 1;
				dtb_src_len = (size_t)fdt_totalsize;
				image_copy_bytes = (size_t)header_size;
			}
		}
	}

	image_dst = (uint32_t)load_addr;
	image_aligned = (uint32_t)PAGE_ALIGN(image_copy_bytes);
	dtb_dst = 0U;
	initrd_dst = 0U;
	total_dst_bytes = image_aligned;

	if (have_dtb) {
		if (dtb_src_len > (size_t)SP16_DTB_MAX_SIZE) {
			return -EINVAL;
		}
		dtb_cap = (size_t)PAGE_ALIGN(dtb_src_len + 4096U);
		if (dtb_cap > (size_t)SP16_DTB_MAX_SIZE) {
			dtb_cap = (size_t)SP16_DTB_MAX_SIZE;
		}
		if ((0xFFFFFFFFU - total_dst_bytes) < (uint32_t)dtb_cap) {
			return -EINVAL;
		}
		dtb_dst = image_dst + total_dst_bytes;
		total_dst_bytes += (uint32_t)dtb_cap;
	}
	if (g_state.initrd.bytes > 0U) {
		uint32_t initrd_aligned;

		initrd_aligned = (uint32_t)PAGE_ALIGN(g_state.initrd.bytes);
		if ((0xFFFFFFFFU - total_dst_bytes) < initrd_aligned) {
			return -EINVAL;
		}
		initrd_dst = image_dst + total_dst_bytes;
		total_dst_bytes += initrd_aligned;
	}

	rc = sp16_kexec_validate_load_addr(image_dst, total_dst_bytes);
	if (rc != 0) {
		return rc;
	}
	rc = sp16_validate_atags_addr(atags_addr, image_dst, total_dst_bytes);
	if (rc != 0) {
		return rc;
	}

	setup_mm_fn = (sp16_setup_mm_fn_t)kallsyms_lookup_name("setup_mm_for_reboot");
	flush_fn = (sp16_flush_cache_fn_t)kallsyms_lookup_name("v7_flush_kern_cache_all");
	if (setup_mm_fn == NULL || flush_fn == NULL) {
		printk(KERN_ERR "kexec_ram: missing required kernel symbols\n");
		return -ENOENT;
	}

	tramp_size = (unsigned long)sp16_kexec_trampoline_end -
		     (unsigned long)sp16_kexec_trampoline_start;
	if (tramp_size == 0UL || tramp_size > PAGE_SIZE) {
		return -EINVAL;
	}

	sp16_fb0_query_cmdline_paddr(g_state.cmdline, sizeof(g_state.cmdline),
				     &fb_smem_start);

	if (have_dtb) {
		dtb_work = vmalloc(dtb_cap);
		if (dtb_work == NULL) {
			return -ENOMEM;
		}
		if (dtb_from_appended) {
			rc = sp16_payload_read_bytes(&g_state.image,
						     (size_t)header_size,
						     dtb_work, dtb_src_len);
		} else {
			rc = sp16_payload_read_bytes(&g_state.dtb, 0U,
						     dtb_work, dtb_src_len);
		}
		if (rc != 0) {
			vfree(dtb_work);
			return rc;
		}
		patched_len = dtb_src_len;
		rc = sp16_fdt_patch_chosen(
			dtb_work, dtb_cap, &patched_len, g_state.cmdline,
			initrd_dst,
			(g_state.initrd.bytes > 0U)
				? (initrd_dst + (uint32_t)g_state.initrd.bytes)
				: 0U);
		if (rc != 0) {
			vfree(dtb_work);
			return rc;
		}
		rc = sp16_pack_buffer_pages(&patched_dtb, dtb_work, patched_len);
		vfree(dtb_work);
		dtb_work = NULL;
		if (rc != 0) {
			return rc;
		}
	}

	rc = sp16_relocate_payload_conflicts(&g_state.image,
					     image_dst, total_dst_bytes);
	if (rc != 0) {
		sp16_payload_free(&patched_dtb);
		return rc;
	}
	if (have_dtb) {
		rc = sp16_relocate_payload_conflicts(&patched_dtb,
						     image_dst, total_dst_bytes);
		if (rc != 0) {
			sp16_payload_free(&patched_dtb);
			return rc;
		}
	}
	rc = sp16_relocate_payload_conflicts(&g_state.initrd,
					     image_dst, total_dst_bytes);
	if (rc != 0) {
		sp16_payload_free(&patched_dtb);
		return rc;
	}

	max_chunks = g_state.image.num_pages +
		     (have_dtb ? patched_dtb.num_pages : 0U) +
		     g_state.initrd.num_pages;
	if (max_chunks == 0U) {
		sp16_payload_free(&patched_dtb);
		return -ENOENT;
	}
	chunks_order = get_order(max_chunks * sizeof(struct sp16_kexec_chunk));
	if (chunks_order >= MAX_ORDER) {
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}

	tramp_page = sp16_alloc_safe_order_pages(0U, image_dst, total_dst_bytes);
	if (tramp_page == NULL) {
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}
	args_page = sp16_alloc_safe_order_pages(0U, image_dst, total_dst_bytes);
	if (args_page == NULL) {
		sp16_free_order_va(tramp_page, 0U);
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}
	chunks_page = sp16_alloc_safe_order_pages(chunks_order,
						  image_dst, total_dst_bytes);
	if (chunks_page == NULL) {
		sp16_free_order_va(args_page, 0U);
		sp16_free_order_va(tramp_page, 0U);
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}

	tramp_virt = tramp_page;
	tramp_phys = sp16_va_to_phys(tramp_page);
	args = (struct sp16_kexec_trampoline_args *)args_page;
	args_phys = sp16_va_to_phys(args_page);
	chunks = (struct sp16_kexec_chunk *)chunks_page;
	chunks_phys = sp16_va_to_phys(chunks_page);

	chunk_count = 0U;
	chunk_count = sp16_append_chunks_bounded(chunks, chunk_count,
						 &g_state.image, image_dst,
						 image_copy_bytes);
	if (have_dtb) {
		chunk_count = sp16_append_chunks_bounded(chunks, chunk_count,
							 &patched_dtb, dtb_dst,
							 patched_dtb.bytes);
	}
	if (g_state.initrd.bytes > 0U) {
		chunk_count = sp16_append_chunks_bounded(chunks, chunk_count,
							 &g_state.initrd,
							 initrd_dst,
							 g_state.initrd.bytes);
	}

	sp16_fb0_prepare_and_band0(g_state.cmdline, sizeof(g_state.cmdline),
				   &fb_smem_start);

	memcpy(tramp_virt, (const void *)sp16_kexec_trampoline_start, tramp_size);
	memset(args, 0, sizeof(*args));
	args->magic = SP16_KEXEC_TRAMPOLINE_MAGIC;
	args->entry_phys = image_dst;
	args->r0_val = 0U;
	if (have_dtb) {
		args->r1_val = 0xFFFFFFFFU;
		args->r2_val = dtb_dst;
	} else {
		args->r1_val = atags_addr ? SP16_MACH_TYPE_MX6Q_SABRESD : 0xFFFFFFFFU;
		args->r2_val = atags_addr ? (uint32_t)atags_addr : 0U;
	}
	args->chunk_count = (uint32_t)chunk_count;
	args->chunks_phys = chunks_phys;
	args->fb_smem_start = fb_smem_start;

	flush_icache_range((unsigned long)tramp_virt,
			   (unsigned long)tramp_virt + PAGE_SIZE);

	if (ramoops_probe == 1U) {
		rc = sp16_write_ramoops_marker(fb_smem_start,
					       (uint32_t)wdt_timeout_sec);
		if (rc != 0) {
			sp16_free_order_va(chunks_page, chunks_order);
			sp16_free_order_va(args_page, 0U);
			sp16_free_order_va(tramp_page, 0U);
			sp16_payload_free(&patched_dtb);
			return rc;
		}
	}

	if (wdt_timeout_sec >= 10U && wdt_timeout_sec <= 128U) {
		rc = sp16_arm_imx2_wdt((uint32_t)wdt_timeout_sec);
		if (rc != 0) {
			sp16_free_order_va(chunks_page, chunks_order);
			sp16_free_order_va(args_page, 0U);
			sp16_free_order_va(tramp_page, 0U);
			sp16_payload_free(&patched_dtb);
			return rc;
		}
	}

#ifndef SP16_HOST_TEST
	if (g_gic_dist_base == NULL) {
		g_gic_dist_base = ioremap(SP16_GIC_DIST_PHYS, PAGE_SIZE);
		if (g_gic_dist_base == NULL) {
			printk(KERN_WARNING
			       "kexec_ram: ioremap GIC dist 0x%08lx failed; continuing with local IRQ/FIQ mask\n",
			       SP16_GIC_DIST_PHYS);
		}
	}
#endif

	g_state.booting = 1;
	printk(KERN_INFO
	       "kexec_ram: handoff entry=0x%08x r1=0x%08x r2=0x%08x chunks=%u fb=0x%08x\n",
	       args->entry_phys, args->r1_val, args->r2_val,
	       args->chunk_count, args->fb_smem_start);

	tramp_fn = (sp16_trampoline_fn_t)(unsigned long)tramp_phys;
	sp16_kexec_ring0_quiesce_and_jump(flush_fn, setup_mm_fn,
					  tramp_fn, args_phys);
	sp16_payload_free(&patched_dtb);
	return 0;
}

static int sp16_load_l1_image(const char *path)
{
	struct file *filp;
	struct inode *inode;
	loff_t file_size;
	loff_t pos;
	struct sp16_payload_buf buf;
	mm_segment_t old_fs;
	void *pg;
	ssize_t nread;
	size_t to_read;
	int rc;

	rc = sp16_kexec_validate_image_path(path);
	if (rc != 0) {
		return rc;
	}

#ifndef SP16_HOST_TEST
	filp = filp_open(path, O_RDONLY | O_NOFOLLOW, 0);
#else
	filp = filp_open(path, O_RDONLY, 0);
#endif
	if (IS_ERR(filp)) {
		return (int)PTR_ERR(filp);
	}
	if (filp->f_path.dentry == NULL || filp->f_path.dentry->d_inode == NULL) {
		filp_close(filp, NULL);
		return -EINVAL;
	}
	inode = filp->f_path.dentry->d_inode;
	if (!S_ISREG(inode->i_mode)) {
		filp_close(filp, NULL);
		return -EINVAL;
	}
#ifndef SP16_HOST_TEST
	if (S_ISLNK(inode->i_mode) ||
	    filp->f_path.mnt == NULL ||
	    filp->f_path.mnt->mnt_sb == NULL ||
	    filp->f_path.mnt->mnt_sb->s_magic != TMPFS_MAGIC) {
		filp_close(filp, NULL);
		return -EINVAL;
	}
#endif
	file_size = i_size_read(inode);
	if (file_size < (loff_t)SP16_ZIMAGE_MIN_SIZE ||
	    file_size > (loff_t)SP16_ZIMAGE_MAX_SIZE) {
		filp_close(filp, NULL);
		return -EINVAL;
	}

	rc = sp16_payload_init(&buf, SP16_ZIMAGE_MAX_SIZE);
	if (rc != 0) {
		filp_close(filp, NULL);
		return rc;
	}

	pos = 0;
	old_fs = get_fs();
	set_fs(KERNEL_DS);

	while (pos < file_size) {
		rc = sp16_payload_append_page(&buf, &pg);
		if (rc != 0) {
			break;
		}
		to_read = (size_t)(file_size - pos);
		if (to_read > PAGE_SIZE) {
			to_read = PAGE_SIZE;
		}
		nread = vfs_read(filp, (char __user *)pg,
				 to_read, &pos);
		if (nread < 0) {
			rc = (int)nread;
			break;
		}
		if ((size_t)nread != to_read) {
			rc = -EIO;
			break;
		}
		buf.bytes += (size_t)nread;

		if (buf.num_pages == 1U) {
			const uint8_t *hdr;
			uint32_t z_start;
			uint32_t z_end;

			hdr = (const uint8_t *)pg;
			if (sp16_le32(hdr + 0x24) != SP16_ZIMAGE_MAGIC) {
				rc = -EINVAL;
				break;
			}
			z_start = sp16_le32(hdr + 0x28);
			z_end = sp16_le32(hdr + 0x2C);
			if (z_end < z_start ||
			    (loff_t)(z_end - z_start) > file_size) {
				rc = -EINVAL;
				break;
			}
		}
	}

	set_fs(old_fs);
	filp_close(filp, NULL);

	if (rc != 0) {
		sp16_payload_free(&buf);
		return rc;
	}

	rc = sp16_payload_validate_zimage(&buf);
	if (rc != 0) {
		sp16_payload_free(&buf);
		return rc;
	}

	rc = sp16_kexec_validate_load_addr((uint32_t)load_addr,
					   (uint32_t)buf.bytes);
	if (rc != 0) {
		sp16_payload_free(&buf);
		return rc;
	}

	sp16_payload_replace(&g_state.image, &buf);
	return 0;
}

static int sp16_proc_staging_open(struct inode *inode, struct file *file)
{
	struct sp16_staging_session *sess;
	enum sp16_payload_kind kind;
	size_t max_bytes;
	int rc;

	kind = (enum sp16_payload_kind)(unsigned long)PDE(inode)->data;
	if (kind == SP16_PAYLOAD_IMAGE) {
		max_bytes = SP16_ZIMAGE_MAX_SIZE;
	} else if (kind == SP16_PAYLOAD_DTB) {
		max_bytes = SP16_DTB_MAX_SIZE;
	} else if (kind == SP16_PAYLOAD_INITRD) {
		max_bytes = SP16_INITRD_MAX_SIZE;
	} else {
		return -EINVAL;
	}

	if (!mutex_trylock(&g_state.lock)) {
		return -EBUSY;
	}
	if (g_state.booting || g_state.staging_active) {
		mutex_unlock(&g_state.lock);
		return -EBUSY;
	}

	sess = kzalloc(sizeof(*sess), GFP_KERNEL);
	if (sess == NULL) {
		mutex_unlock(&g_state.lock);
		return -ENOMEM;
	}
	rc = sp16_payload_init(&sess->pending, max_bytes);
	if (rc != 0) {
		kfree(sess);
		mutex_unlock(&g_state.lock);
		return rc;
	}

	sess->kind = kind;
	sess->max_bytes = max_bytes;
	g_state.staging_active = 1;
	mutex_unlock(&g_state.lock);

	file->private_data = sess;
	return 0;
}

static ssize_t sp16_proc_staging_write(struct file *file,
				       const char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	struct sp16_staging_session *sess;
	size_t remaining;
	size_t offset_in_page;
	size_t chunk;
	void *pg;
	uint8_t *kaddr;
	int rc;

	sess = (struct sp16_staging_session *)file->private_data;
	if (sess == NULL) {
		return -EINVAL;
	}
	if (mutex_lock_interruptible(&g_state.lock) != 0) {
		return -ERESTARTSYS;
	}
	if (g_state.booting) {
		mutex_unlock(&g_state.lock);
		return -EBUSY;
	}
	if (sess->error != 0) {
		rc = sess->error;
		mutex_unlock(&g_state.lock);
		return rc;
	}
	if (*ppos < 0 || (size_t)*ppos != sess->pending.bytes) {
		sess->error = -EINVAL;
		sp16_payload_free(&sess->pending);
		mutex_unlock(&g_state.lock);
		return -EINVAL;
	}
	if (count == 0U && sess->pending.bytes == 0U) {
		sess->error = -EINVAL;
		sp16_payload_free(&sess->pending);
		mutex_unlock(&g_state.lock);
		return -EINVAL;
	}
	if (count > sess->max_bytes ||
	    sess->pending.bytes > (sess->max_bytes - count)) {
		sess->error = -EINVAL;
		sp16_payload_free(&sess->pending);
		mutex_unlock(&g_state.lock);
		return -EINVAL;
	}
	if (sess->kind == SP16_PAYLOAD_DTB &&
	    sess->expected_bytes > 0U &&
	    (sess->pending.bytes + count) > sess->expected_bytes) {
		sess->error = -EINVAL;
		sp16_payload_free(&sess->pending);
		mutex_unlock(&g_state.lock);
		return -EINVAL;
	}

	remaining = count;
	while (remaining > 0U) {
		offset_in_page = sess->pending.bytes & (PAGE_SIZE - 1U);
		if (offset_in_page == 0U) {
			rc = sp16_payload_append_page(&sess->pending, &pg);
			if (rc != 0) {
				sess->error = rc;
				sp16_payload_free(&sess->pending);
				mutex_unlock(&g_state.lock);
				return rc;
			}
		} else {
			pg = sess->pending.pages[sess->pending.num_pages - 1U];
		}

		chunk = PAGE_SIZE - offset_in_page;
		if (chunk > remaining) {
			chunk = remaining;
		}
		kaddr = (uint8_t *)pg;
		if (copy_from_user(kaddr + offset_in_page, ubuf, chunk) != 0UL) {
			sess->error = -EFAULT;
			sp16_payload_free(&sess->pending);
			mutex_unlock(&g_state.lock);
			return -EFAULT;
		}
		sess->pending.bytes += chunk;
		ubuf += chunk;
		remaining -= chunk;
	}

	if (!sess->header_checked) {
		const uint8_t *hdr;

		if (sess->kind == SP16_PAYLOAD_IMAGE &&
		    sess->pending.bytes >= SP16_ZIMAGE_MIN_SIZE) {
			uint32_t z_start;
			uint32_t z_end;

			hdr = (const uint8_t *)sess->pending.pages[0];
			if (sp16_le32(hdr + 0x24) != SP16_ZIMAGE_MAGIC) {
				sess->error = -EINVAL;
				sp16_payload_free(&sess->pending);
				mutex_unlock(&g_state.lock);
				return -EINVAL;
			}
			z_start = sp16_le32(hdr + 0x28);
			z_end = sp16_le32(hdr + 0x2C);
			if (z_end <= z_start ||
			    (size_t)(z_end - z_start) > SP16_ZIMAGE_MAX_SIZE) {
				sess->error = -EINVAL;
				sp16_payload_free(&sess->pending);
				mutex_unlock(&g_state.lock);
				return -EINVAL;
			}
			sess->expected_bytes = (size_t)(z_end - z_start);
			sess->header_checked = 1;
		} else if (sess->kind == SP16_PAYLOAD_DTB &&
			   sess->pending.bytes >= SP16_DTB_MIN_SIZE) {
			uint32_t totalsize;

			hdr = (const uint8_t *)sess->pending.pages[0];
			if (sp16_be32(hdr) != SP16_FDT_MAGIC) {
				sess->error = -EINVAL;
				sp16_payload_free(&sess->pending);
				mutex_unlock(&g_state.lock);
				return -EINVAL;
			}
			totalsize = sp16_be32(hdr + 4);
			if (totalsize < SP16_DTB_MIN_SIZE ||
			    totalsize > SP16_DTB_MAX_SIZE ||
			    sess->pending.bytes > (size_t)totalsize) {
				sess->error = -EINVAL;
				sp16_payload_free(&sess->pending);
				mutex_unlock(&g_state.lock);
				return -EINVAL;
			}
			sess->expected_bytes = (size_t)totalsize;
			sess->header_checked = 1;
		}
	}

	if (sess->kind == SP16_PAYLOAD_IMAGE) {
		rc = sp16_kexec_validate_load_addr((uint32_t)load_addr,
						   (uint32_t)sess->pending.bytes);
		if (rc != 0) {
			sess->error = rc;
			sp16_payload_free(&sess->pending);
			mutex_unlock(&g_state.lock);
			return rc;
		}
	} else if (sess->kind == SP16_PAYLOAD_DTB &&
		   sess->header_checked &&
		   sess->pending.bytes == sess->expected_bytes) {
		if (sp16_payload_validate_dtb(&sess->pending) == 0) {
			sp16_payload_replace(&g_state.dtb, &sess->pending);
			sess->committed = 1;
		} else {
			sess->error = -EINVAL;
			sp16_payload_free(&sess->pending);
			mutex_unlock(&g_state.lock);
			return -EINVAL;
		}
	}

	*ppos += (loff_t)count;
	mutex_unlock(&g_state.lock);
	return (ssize_t)count;
}

static int sp16_proc_staging_release(struct inode *inode, struct file *file)
{
	struct sp16_staging_session *sess;

	(void)inode;
	sess = (struct sp16_staging_session *)file->private_data;
	if (sess == NULL) {
		return 0;
	}

	mutex_lock(&g_state.lock);
	if (sess->error == 0 && !sess->committed && sess->pending.bytes > 0U) {
		if (sess->kind == SP16_PAYLOAD_IMAGE) {
			if (sess->header_checked &&
			    sess->pending.bytes >= SP16_ZIMAGE_MIN_SIZE &&
			    sess->pending.bytes >= sess->expected_bytes &&
			    sp16_payload_validate_zimage(&sess->pending) == 0 &&
			    sp16_kexec_validate_load_addr((uint32_t)load_addr,
							  (uint32_t)sess->pending.bytes) == 0) {
				sp16_payload_replace(&g_state.image, &sess->pending);
				sess->committed = 1;
			} else {
				printk(KERN_ERR "kexec_ram: rejected truncated or invalid zImage (%lu B, expected >= %lu B)\n",
				       (unsigned long)sess->pending.bytes,
				       (unsigned long)sess->expected_bytes);
			}
		} else if (sess->kind == SP16_PAYLOAD_DTB) {
			if (sess->header_checked &&
			    sess->pending.bytes == sess->expected_bytes &&
			    sp16_payload_validate_dtb(&sess->pending) == 0) {
				sp16_payload_replace(&g_state.dtb, &sess->pending);
				sess->committed = 1;
			} else {
				printk(KERN_ERR "kexec_ram: rejected truncated or invalid DTB (%lu B != %lu B)\n",
				       (unsigned long)sess->pending.bytes,
				       (unsigned long)sess->expected_bytes);
			}
		} else if (sess->kind == SP16_PAYLOAD_INITRD) {
			if (sp16_kexec_validate_initrd(sess->pending.bytes) == 0) {
				sp16_payload_replace(&g_state.initrd, &sess->pending);
				sess->committed = 1;
			}
		}
	}
	sp16_payload_free(&sess->pending);
	g_state.staging_active = 0;
	mutex_unlock(&g_state.lock);

	kfree(sess);
	file->private_data = NULL;
	return 0;
}

static ssize_t sp16_proc_cmdline_write(struct file *file,
				       const char __user *ubuf,
				       size_t count, loff_t *ppos)
{
	char *tmp;
	char *validated;
	int rc;

	(void)file;
	if (*ppos != 0) {
		return -EINVAL;
	}
	if (count > (SP16_CMDLINE_MAX_LEN + 2U)) {
		return -EINVAL;
	}

	tmp = kmalloc(SP16_CMDLINE_MAX_LEN + 4U, GFP_KERNEL);
	if (tmp == NULL) {
		return -ENOMEM;
	}
	validated = kmalloc(SP16_CMDLINE_MAX_LEN + 1U, GFP_KERNEL);
	if (validated == NULL) {
		kfree(tmp);
		return -ENOMEM;
	}

	if (count > 0U && copy_from_user(tmp, ubuf, count) != 0UL) {
		kfree(validated);
		kfree(tmp);
		return -EFAULT;
	}
	rc = sp16_kexec_validate_cmdline(tmp, count,
					 validated, SP16_CMDLINE_MAX_LEN + 1U);
	kfree(tmp);
	if (rc != 0) {
		kfree(validated);
		return rc;
	}

	if (!mutex_trylock(&g_state.lock)) {
		kfree(validated);
		return -EBUSY;
	}
	if (g_state.booting || g_state.staging_active) {
		mutex_unlock(&g_state.lock);
		kfree(validated);
		return -EBUSY;
	}
	memcpy(g_state.cmdline, validated, SP16_CMDLINE_MAX_LEN + 1U);
	mutex_unlock(&g_state.lock);
	kfree(validated);

	*ppos += (loff_t)count;
	return (ssize_t)count;
}

static ssize_t sp16_proc_boot_write(struct file *file,
				    const char __user *ubuf,
				    size_t count, loff_t *ppos)
{
	char cmd[16];
	int rc;

	(void)file;
	if (*ppos != 0) {
		return -EINVAL;
	}
	if (count == 0U || count > sizeof(cmd)) {
		return -EINVAL;
	}
	if (copy_from_user(cmd, ubuf, count) != 0UL) {
		return -EFAULT;
	}

	if (!mutex_trylock(&g_state.lock)) {
		return -EBUSY;
	}
	rc = sp16_kexec_validate_boot_trigger(cmd, count,
					      g_state.image.bytes,
					      num_online_cpus(),
					      g_state.booting || g_state.staging_active);
	if (rc != 0) {
		mutex_unlock(&g_state.lock);
		return rc;
	}

	rc = sp16_kexec_execute_handoff();
	mutex_unlock(&g_state.lock);
	return (rc != 0) ? rc : (ssize_t)count;
}

static ssize_t sp16_proc_status_read(struct file *file, char __user *ubuf,
				     size_t count, loff_t *ppos)
{
	char *buf;
	const char *state_str;
	unsigned long img_b;
	unsigned long dtb_b;
	unsigned long initrd_b;
	uint32_t fb_smem;
	unsigned int cpus;
	int len;
	ssize_t ret;

	(void)file;
	buf = kmalloc(1536U, GFP_KERNEL);
	if (buf == NULL) {
		return -ENOMEM;
	}

	if (mutex_lock_interruptible(&g_state.lock) != 0) {
		kfree(buf);
		return -ERESTARTSYS;
	}

	cpus = num_online_cpus();
	if (g_state.booting) {
		state_str = "booting";
	} else if (g_state.image.bytes == 0U) {
		state_str = "idle";
	} else if (cpus == 1U) {
		state_str = "ready";
	} else {
		state_str = "staged";
	}

	img_b = (unsigned long)g_state.image.bytes;
	dtb_b = (unsigned long)g_state.dtb.bytes;
	initrd_b = (unsigned long)g_state.initrd.bytes;
	fb_smem = sp16_query_fb0_smem_start();

	len = scnprintf(buf, 1536U,
			"state=%s\n"
			"image_bytes=%lu\n"
			"dtb_bytes=%lu\n"
			"initrd_bytes=%lu\n"
			"load_addr=0x%08lx\n"
			"atags_addr=0x%08lx\n"
			"online_cpus=%u\n"
			"fb0_smem_start=0x%08x\n"
			"wdt_timeout_sec=%u\n"
			"ramoops_probe=%u\n"
			"cmdline=%s\n",
			state_str, img_b, dtb_b, initrd_b,
			load_addr, atags_addr, cpus, fb_smem,
			wdt_timeout_sec, ramoops_probe,
			g_state.cmdline);

	mutex_unlock(&g_state.lock);

	ret = simple_read_from_buffer(ubuf, count, ppos, buf, (size_t)len);
	kfree(buf);
	return ret;
}

static const struct file_operations sp16_staging_fops = {
	.owner   = THIS_MODULE,
	.open    = sp16_proc_staging_open,
	.write   = sp16_proc_staging_write,
	.release = sp16_proc_staging_release,
	.llseek  = no_llseek,
};

static const struct file_operations sp16_cmdline_fops = {
	.owner  = THIS_MODULE,
	.write  = sp16_proc_cmdline_write,
	.llseek = no_llseek,
};

static const struct file_operations sp16_boot_fops = {
	.owner  = THIS_MODULE,
	.write  = sp16_proc_boot_write,
	.llseek = no_llseek,
};

static const struct file_operations sp16_status_fops = {
	.owner  = THIS_MODULE,
	.read   = sp16_proc_status_read,
	.llseek = default_llseek,
};

static void sp16_cleanup_proc(void)
{
	if (g_state.proc_dir == NULL) {
		return;
	}
	if (g_state.proc_status != NULL) {
		remove_proc_entry("status", g_state.proc_dir);
		g_state.proc_status = NULL;
	}
	if (g_state.proc_boot != NULL) {
		remove_proc_entry("boot", g_state.proc_dir);
		g_state.proc_boot = NULL;
	}
	if (g_state.proc_cmdline != NULL) {
		remove_proc_entry("cmdline", g_state.proc_dir);
		g_state.proc_cmdline = NULL;
	}
	if (g_state.proc_initrd != NULL) {
		remove_proc_entry("initrd", g_state.proc_dir);
		g_state.proc_initrd = NULL;
	}
	if (g_state.proc_dtb != NULL) {
		remove_proc_entry("dtb", g_state.proc_dir);
		g_state.proc_dtb = NULL;
	}
	if (g_state.proc_image != NULL) {
		remove_proc_entry("image", g_state.proc_dir);
		g_state.proc_image = NULL;
	}
	remove_proc_entry("kexec_ram", NULL);
	g_state.proc_dir = NULL;
}

SP16_TESTABLE int __init sp16_kexec_ram_init(void)
{
	int rc;

	memset(&g_state, 0, sizeof(g_state));
	mutex_init(&g_state.lock);

	rc = sp16_kexec_validate_wdt_timeout((uint32_t)wdt_timeout_sec);
	if (rc != 0) {
		return rc;
	}
	if (ramoops_probe > 1U) {
		return -EINVAL;
	}

	rc = sp16_kexec_validate_load_addr((uint32_t)load_addr, 0U);
	if (rc != 0) {
		return rc;
	}
	rc = sp16_validate_atags_addr(atags_addr, (uint32_t)load_addr, 0U);
	if (rc != 0) {
		return rc;
	}
	g_proc_fin_fn = (sp16_flush_cache_fn_t)kallsyms_lookup_name("cpu_v7_proc_fin");
	if (cmdline != NULL && cmdline[0] != '\0') {
		rc = sp16_kexec_validate_cmdline(cmdline, strlen(cmdline),
						 g_state.cmdline,
						 sizeof(g_state.cmdline));
		if (rc != 0) {
			return rc;
		}
	}

	if (image_path != NULL && image_path[0] != '\0') {
		rc = sp16_load_l1_image(image_path);
		if (rc != 0) {
			sp16_payload_free(&g_state.image);
			return rc;
		}
		rc = sp16_kexec_execute_handoff();
		sp16_payload_free(&g_state.image);
		return rc;
	}

	g_state.proc_dir = proc_mkdir("kexec_ram", NULL);
	if (g_state.proc_dir == NULL) {
		return -ENOMEM;
	}

	g_state.proc_image = proc_create_data("image", 0200, g_state.proc_dir,
					      &sp16_staging_fops,
					      (void *)(unsigned long)SP16_PAYLOAD_IMAGE);
	g_state.proc_dtb = proc_create_data("dtb", 0200, g_state.proc_dir,
					    &sp16_staging_fops,
					    (void *)(unsigned long)SP16_PAYLOAD_DTB);
	g_state.proc_initrd = proc_create_data("initrd", 0200, g_state.proc_dir,
					       &sp16_staging_fops,
					       (void *)(unsigned long)SP16_PAYLOAD_INITRD);
	g_state.proc_cmdline = proc_create_data("cmdline", 0200, g_state.proc_dir,
						&sp16_cmdline_fops, NULL);
	g_state.proc_boot = proc_create_data("boot", 0200, g_state.proc_dir,
					     &sp16_boot_fops, NULL);
	g_state.proc_status = proc_create_data("status", 0400, g_state.proc_dir,
					       &sp16_status_fops, NULL);

	if (g_state.proc_image == NULL || g_state.proc_dtb == NULL ||
	    g_state.proc_initrd == NULL || g_state.proc_cmdline == NULL ||
	    g_state.proc_boot == NULL || g_state.proc_status == NULL) {
		sp16_cleanup_proc();
		return -ENOMEM;
	}

	printk(KERN_INFO
	       "kexec_ram: L2 /proc/kexec_ram ready (load_addr=0x%08lx, PAGE_OFFSET=0x%lx)\n",
	       load_addr, (unsigned long)PAGE_OFFSET);
	return 0;
}

SP16_TESTABLE void __exit sp16_kexec_ram_exit(void)
{
	mutex_lock(&g_state.lock);
	sp16_cleanup_proc();
	sp16_payload_free(&g_state.initrd);
	sp16_payload_free(&g_state.dtb);
	sp16_payload_free(&g_state.image);
#ifndef SP16_HOST_TEST
	if (g_gic_dist_base != NULL) {
		iounmap(g_gic_dist_base);
		g_gic_dist_base = NULL;
	}
#endif
	mutex_unlock(&g_state.lock);
	printk(KERN_INFO "kexec_ram: unloaded cleanly\n");
}

#ifndef SP16_HOST_TEST
module_init(sp16_kexec_ram_init);
module_exit(sp16_kexec_ram_exit);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("newkernel");
MODULE_DESCRIPTION("TORAIZ SP-16 volatile DDR3 RAM kexec loader");
#endif
