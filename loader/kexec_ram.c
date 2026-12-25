/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kexec_ram.c - Volatile DDR3 kexec loader for stock TORAIZ SP-16 (3.0.101)
 *
 * Implements L1 module parameters (image_path, cmdline, load_addr, atags_addr)
 * and L2 /proc/kexec_ram/{image,dtb,initrd,cmdline,boot,status} staging
 * interface per LOADER-ABI-CONTRACT.md.
 */

#include <linux/init.h>
#ifdef SP16_DJS1000
#include <linux/utsname.h>
#include <generated/utsrelease.h>
#endif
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
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/magic.h>
#include <linux/mount.h>
#include <linux/mtd/mtd.h>
#include <linux/sched.h>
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
#define SP16_STOCK_PAGE_OFFSET      0x80000000UL
#define SP16_STOCK_PHYS_OFFSET      0x10000000UL

#define SP16_FEC0_PHYS              0x02188000UL
#define SP16_FEC_EIR                0x004U
#define SP16_FEC_EIR_GRA            (1U << 28)
#define SP16_FEC_EIMR               0x008U
#define SP16_FEC_ECR                0x024U
#define SP16_FEC_ECR_RESET          (1U << 0)
#define SP16_FEC_ECR_ETHEREN        (1U << 1)
#define SP16_FEC_TCR                0x0C4U
#define SP16_FEC_TCR_GTS            (1U << 0)

#define SP16_APBH_PHYS              0x00110000UL
#define SP16_APBH_CHANNELS          16U
#define SP16_APBH_SEMA(n)           (0x140U + (n) * 0x70U)
#define SP16_APBH_PENDING           0x00FF0000U
#define SP16_FLASH_IDLE_TRIES       50U
#define SP16_MTD_SCAN               32

#define SP16_USB_PHYS               0x02184000UL
#define SP16_USB_OTG_OFF            0x000U
#define SP16_USBH1_OFF              0x200U
#define SP16_USB_USBCMD             0x140U
#define SP16_USB_USBSTS             0x144U
#define SP16_USB_USBINTR            0x148U
#define SP16_USB_USBMODE            0x1A8U
#define SP16_USB_ENDPTPRIME         0x1B0U
#define SP16_USB_ENDPTFLUSH         0x1B4U
#define SP16_USB_ENDPTSTAT          0x1B8U
#define SP16_USB_USBCMD_RUN         (1U << 0)
#define SP16_USB_USBCMD_SCHED       (0x3U << 4)
#define SP16_USB_USBSTS_HCH         (1U << 12)
#define SP16_USB_USBSTS_SCHED       (0x3U << 14)
#define SP16_USB_USBMODE_CM         0x3U
#define SP16_USB_USBMODE_DEVICE     0x2U
#define SP16_USB_USBMODE_HOST       0x3U

#define SP16_SDMA_PHYS              0x020EC000UL
#define SP16_SDMA_STATSTOP          0x008U
#define SP16_SDMA_RESET             0x024U

#define SP16_USDHC_COUNT            4U
#define SP16_USDHC_PHYS(n)          (0x02190000UL + (n) * 0x4000UL)
#define SP16_USDHC_PRES_STATE       0x024U
/* Data line in use, write active, read active. */
#define SP16_USDHC_DATA_ACTIVE      0x00000302U

/* How long each part gets to stop. A USB host halts within 2 ms. */
#define SP16_STOP_POLL_US           10U
#define SP16_STOP_SHORT_US          1000U
#define SP16_STOP_USB_US            4000U
#define SP16_STOP_CARD_US           100000U

#define SP16_GPC_PHYS               0x020DC000UL
#define SP16_GPC_IMR1               0x008U
#define SP16_GPC_IMR2               0x00CU
#define SP16_GPC_IMR3               0x010U
#define SP16_GPC_IMR4               0x014U

#define SP16_GPT1_PHYS              0x02098000UL
#define SP16_GPT_CR                 0x00U
#define SP16_GPT_TSTAT              0x08U
#define SP16_GPT_IR                 0x0CU
#define SP16_GPT_TSTAT_CLEAR_ALL    0x3FU

#define SP16_SCU_PHYS               0x00A00000UL
#define SP16_SCU_CPU_STATUS         0x008U
#define SP16_SCU_INVALIDATE         0x00CU
#define SP16_GICC_OFF               0x100U
#define SP16_GICC_CTLR              0x000U
#define SP16_GICC_PMR               0x004U
#define SP16_GICC_IAR               0x00CU
#define SP16_GICC_EOIR              0x010U
#define SP16_GICC_SPURIOUS_IRQ      1023U

#define SP16_GIC_DIST_PHYS          0x00A01000UL
#define SP16_GIC_DIST_CTRL          0x000U
#define SP16_GIC_DIST_CTR           0x004U
#define SP16_GIC_DIST_ENABLE_CLEAR  0x180U
#define SP16_GIC_DIST_PENDING_CLEAR 0x280U
#define SP16_GIC_DIST_ACTIVE_CLEAR  0x380U
#define SP16_GIC_DIST_CPENDSGIR     0xF10U

#define SP16_PL310_PHYS             0x00A02000UL
#define SP16_PL310_INTR_CLEAR       0x220U
#define SP16_PL310_INTR_CLEAR_ALL   0x1FFU

#define SP16_SRC_PHYS               0x020D8000UL
#define SP16_SRC_SCR                0x000U
#define SP16_SRC_SCR_CORE1_3_ENABLE (0x7U << 22)
#define SP16_SRC_GPR3               0x028U
#define SP16_SRC_GPR_CLEAR_COUNT    6U

#define SP16_CCM_PHYS               0x020C4000UL
#define SP16_CCM_CLPCR              0x054U
#define SP16_CCM_CLPCR_SAFE_RUN     0x00000079U
#define SP16_CCM_CCGR1              0x06CU
#define SP16_CCM_CCGR1_ENET_MASK    (0x3U << 10)
#define SP16_CCM_CCGR1_GPT_MASK     (0x3U << 20)
#define SP16_CCM_CCGR1_GPU_MASK     (0xFU << 24)
#define SP16_CCM_CCGR3              0x074U
#define SP16_CCM_CCGR3_OPENVG_MASK  (0x3U << 30)
#define SP16_CCM_CCGR5              0x07CU
#define SP16_CCM_CCGR5_SDMA_MASK    (0x3U << 6)
#define SP16_CCM_CCGR6              0x080U
#define SP16_CCM_CCGR6_USBOH3_MASK  (0x3U << 0)
#define SP16_CCM_CCGR6_USDHC_MASK(n) (0x3U << (2U + (n) * 2U))
#define SP16_CCM_CCGR6_VPU_MASK     (0x3U << 14)

/*
 * ANATOP PMU_REG_CORE (F38, Stage 5A pd_pu): v6.12.120 imx6qdl.dtsi
 * anatop@20c8000, reg_pu anatop-reg-offset=0x140, vol-bit-shift=9,
 * vol-bit-width=5. anatop-regulator.c probe reads sel; sel==0x1F
 * (LDO_FET_FULL_ON) sets bypass=true, else vddpu defaults sel=22
 * (1.25V regulated) which violates min_dropout on fixed SW1C 1.25V
 * when gpc enables pd_pu. Pre-programming 0x1F<<9 here makes the
 * 6.12 boot detect bypass. GPU power-domains stay deleted in the
 * DTS until HIL proves the readback -- this write alone is inert
 * while pd_pu is absent (nothing enables VDD_PU regulation).
 */
#define SP16_ANATOP_PHYS            0x020C8000UL
#define SP16_ANATOP_REG1_TARG_OFF   0x140U
#define SP16_ANATOP_REG1_TARG_SHIFT 9U
#define SP16_ANATOP_REG1_TARG_MASK  (0x1FU << SP16_ANATOP_REG1_TARG_SHIFT)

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

static unsigned int bands = 1U;
#ifndef SP16_HOST_TEST
module_param(bands, uint, 0444);
MODULE_PARM_DESC(bands, "Paint the amber and cyan progress bands on fb0 (0|1, default 1)");
#endif

#ifndef SP16_HOST_TEST
static unsigned int ubi_devices = 0U;
module_param(ubi_devices, uint, 0444);
MODULE_PARM_DESC(ubi_devices, "Number of attached UBI devices, each with its own idle thread");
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
	char bootargs[SP16_CMDLINE_MAX_LEN + 1U];
	int staging_active;
	int booting;
	const char *stage;
	struct proc_dir_entry *proc_dir;
	struct proc_dir_entry *proc_image;
	struct proc_dir_entry *proc_dtb;
	struct proc_dir_entry *proc_initrd;
	struct proc_dir_entry *proc_cmdline;
	struct proc_dir_entry *proc_boot;
	struct proc_dir_entry *proc_status;
};

static struct sp16_kexec_state g_state;
#ifndef SP16_HOST_TEST
struct sp16_quiesce_mmio {
	void __iomem *fec0;
	void __iomem *usb;
	void __iomem *sdma;
	void __iomem *gpc;
	void __iomem *gpt1;
	void __iomem *scu;
	void __iomem *gicd;
	void __iomem *pl310;
	void __iomem *src;
	void __iomem *ccm;
	void __iomem *anatop;
	void __iomem *wdog;
	void __iomem *apbh;
	void __iomem *usdhc[SP16_USDHC_COUNT];
};

static struct sp16_quiesce_mmio g_mmio;
static struct mtd_info *g_nand;
static struct clk *g_apbh_clk;
#endif
/* The result digits in the new kernel's command line. They can cross a page. */
static uint8_t *g_quiesce_digits[SP16_HEX8_LEN];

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
	/* Stock 3.0.101 uses VMSPLIT_2G (PAGE_OFFSET=0x80000000, PHYS_OFFSET=0x10000000). */
	return (uint32_t)(((unsigned long)(va) - SP16_STOCK_PAGE_OFFSET) +
			  SP16_STOCK_PHYS_OFFSET);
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

/* Sample before staging, then hold the same range through the jump. */
static int sp16_fb0_lock(struct fb_info **locked)
{
	struct fb_info *info;

	*locked = NULL;
	if (num_registered_fb == 0) {
		return 0;
	}
	info = registered_fb[0];
	if (!info || !lock_fb_info(info)) {
		return -EBUSY;
	}
	if (registered_fb[0] != info || !info->fix.smem_start || !info->fix.smem_len) {
		unlock_fb_info(info);
		return -EBUSY;
	}
	*locked = info;
	return 0;
}

static int sp16_fb0_matches(const struct fb_info *info,
			    const struct sp16_kexec_layout *layout)
{
	if (!info) {
		return layout->fb_bytes == 0U;
	}
	return registered_fb[0] == info &&
	       info->fix.smem_start == layout->fb_start &&
	       info->fix.smem_len == layout->fb_bytes;
}

static int sp16_fb0_prepare_and_band0(struct fb_info *info,
				      const struct sp16_kexec_layout *layout,
				      uint32_t fb_paddr)
{
	struct fb_var_screeninfo var;
	u16 __iomem *fb_px;
	size_t i;

	if (!sp16_fb0_matches(info, layout)) {
		return -EBUSY;
	}
	if (!fb_paddr) {
		return 0;
	}
	if (!info || !sp16_fb0_geometry_valid(info)) {
		return -EBUSY;
	}
	if (info->var.xoffset != 0U || info->var.yoffset != 0U) {
		var = info->var;
		var.xoffset = 0U;
		var.yoffset = 0U;
		if (fb_pan_display(info, &var) ||
		    !sp16_fb0_matches(info, layout) || !sp16_fb0_geometry_valid(info)) {
			return -EBUSY;
		}
	}

	if (!bands) {
		return 0;
	}

	fb_px = (u16 __iomem *)info->screen_base;
	for (i = 0U; i < SP16_FB0_BAND0_PIXELS; i++) {
		writew((u16)SP16_FB0_BAND0_AMBER, fb_px + i);
	}
	wmb();
	return 0;
}

static int sp16_write_ramoops_marker(uint32_t fb_paddr, uint32_t wdt_armed_sec)
{
	void __iomem *base;
	uint8_t hdr[32];
	uint32_t hdr_crc;
	size_t i;

	base = ioremap(SP16_RAMOOPS_MARKER_PHYS, PAGE_SIZE);
	if (base == NULL) {
		printk(KERN_WARNING
		       "kexec_ram: ioremap ramoops marker 0x%08x returned NULL; continuing handoff\n",
		       (unsigned int)SP16_RAMOOPS_MARKER_PHYS);
		return 0;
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
static inline uint32_t sp16_mmio_rd32(void __iomem *base, uint32_t off)
{
	return readl((const volatile void __iomem *)((const u8 __iomem *)base + off));
}

static inline void sp16_mmio_wr32(uint32_t val, void __iomem *base, uint32_t off)
{
	writel(val, (volatile void __iomem *)((u8 __iomem *)base + off));
}

static int sp16_map_one_mmio(void __iomem **slot, unsigned long phys, const char *name)
{
	if (*slot == NULL) {
		*slot = ioremap(phys, PAGE_SIZE);
	}
	if (*slot == NULL) {
		printk(KERN_ERR "kexec_ram: refused, no %s registers (0x%08lx)\n",
		       name, phys);
		return 1;
	}
	return 0;
}

/* A part that cannot be reached cannot be stopped, so all of them must map. */
static int sp16_map_quiesce_mmio(void)
{
	int missing = 0;
	uint32_t i;

	missing |= sp16_map_one_mmio(&g_mmio.ccm,   SP16_CCM_PHYS,      "CCM");
	missing |= sp16_map_one_mmio(&g_mmio.fec0,  SP16_FEC0_PHYS,     "FEC0");
	missing |= sp16_map_one_mmio(&g_mmio.usb,   SP16_USB_PHYS,      "USB");
	missing |= sp16_map_one_mmio(&g_mmio.sdma,  SP16_SDMA_PHYS,     "SDMA");
	missing |= sp16_map_one_mmio(&g_mmio.gpc,   SP16_GPC_PHYS,      "GPC");
	missing |= sp16_map_one_mmio(&g_mmio.gpt1,  SP16_GPT1_PHYS,     "GPT1");
	missing |= sp16_map_one_mmio(&g_mmio.scu,   SP16_SCU_PHYS,      "SCU/GICC");
	missing |= sp16_map_one_mmio(&g_mmio.gicd,  SP16_GIC_DIST_PHYS, "GICD");
	missing |= sp16_map_one_mmio(&g_mmio.pl310,  SP16_PL310_PHYS,    "PL310");
	missing |= sp16_map_one_mmio(&g_mmio.src,    SP16_SRC_PHYS,      "SRC");
	missing |= sp16_map_one_mmio(&g_mmio.anatop, SP16_ANATOP_PHYS,   "ANATOP");
	missing |= sp16_map_one_mmio(&g_mmio.wdog,   SP16_IMX2_WDT_PHYS, "WDOG1");
	missing |= sp16_map_one_mmio(&g_mmio.apbh,   SP16_APBH_PHYS,     "APBH");
	for (i = 0U; i < SP16_USDHC_COUNT; i++) {
		missing |= sp16_map_one_mmio(&g_mmio.usdhc[i], SP16_USDHC_PHYS(i), "USDHC");
	}
	return missing ? -ENOMEM : 0;
}

/*
 * Reset a stalled handoff back to stock. WDE cannot be cleared again, so call
 * this after the last step that can still fail. The new kernel feeds WDOG1.
 */
static int sp16_arm_imx2_wdt(uint32_t timeout_sec)
{
	uint16_t wcr;

	if (timeout_sec == 0U) {
		return 0;
	}
	if (timeout_sec < 10U || timeout_sec > 128U) {
		return -EINVAL;
	}
	if (g_mmio.wdog == NULL) {
		printk(KERN_ERR "kexec_ram: refused, no watchdog registers\n");
		return -ENOMEM;
	}
	wcr = sp16_kexec_wdt_wcr_value(readw(g_mmio.wdog + SP16_IMX2_WDT_WCR),
				       timeout_sec);
	writew((u16)(wcr & (uint16_t)(~SP16_IMX2_WDT_WDE)),
	       g_mmio.wdog + SP16_IMX2_WDT_WCR);
	writew(wcr, g_mmio.wdog + SP16_IMX2_WDT_WCR);
	writew((u16)SP16_IMX2_WDT_SEQ1, g_mmio.wdog + SP16_IMX2_WDT_WSR);
	writew((u16)SP16_IMX2_WDT_SEQ2, g_mmio.wdog + SP16_IMX2_WDT_WSR);
	wmb();
	return 0;
}

static void sp16_unmap_one_mmio(void __iomem **slot)
{
	if (*slot != NULL) {
		iounmap(*slot);
		*slot = NULL;
	}
}

static void sp16_unmap_quiesce_mmio(void)
{
	uint32_t i;

	for (i = 0U; i < SP16_USDHC_COUNT; i++) {
		sp16_unmap_one_mmio(&g_mmio.usdhc[i]);
	}
	sp16_unmap_one_mmio(&g_mmio.apbh);
	sp16_unmap_one_mmio(&g_mmio.wdog);
	sp16_unmap_one_mmio(&g_mmio.anatop);
	sp16_unmap_one_mmio(&g_mmio.src);
	sp16_unmap_one_mmio(&g_mmio.pl310);
	sp16_unmap_one_mmio(&g_mmio.gicd);
	sp16_unmap_one_mmio(&g_mmio.scu);
	sp16_unmap_one_mmio(&g_mmio.gpt1);
	sp16_unmap_one_mmio(&g_mmio.gpc);
	sp16_unmap_one_mmio(&g_mmio.sdma);
	sp16_unmap_one_mmio(&g_mmio.usb);
	sp16_unmap_one_mmio(&g_mmio.fec0);
	sp16_unmap_one_mmio(&g_mmio.ccm);
}

static int sp16_ccm_clk_active(uint32_t ccgr_off, uint32_t mask)
{
	return (sp16_mmio_rd32(g_mmio.ccm, ccgr_off) & mask) != 0U;
}

static void sp16_nand_release(void)
{
	if (g_apbh_clk != NULL) {
		clk_disable(g_apbh_clk);
		clk_put(g_apbh_clk);
		g_apbh_clk = NULL;
	}
	if (g_nand != NULL) {
		g_nand->resume(g_nand);
		put_mtd_device(g_nand);
		g_nand = NULL;
	}
}

/*
 * The UBI and UBIFS threads sleep interruptibly only when they have no work.
 * Every attached UBI device must show its thread, so that a stock kernel that
 * names them differently is refused. UBIFS ends its own on a read-only remount.
 */
static int sp16_flash_threads_idle(void)
{
	struct task_struct *task;
	unsigned int workers = 0U;
	int busy = 0;

	rcu_read_lock();
	for_each_process(task) {
		if (!strncmp(task->comm, "ubi", 3) &&
		    task->state != TASK_INTERRUPTIBLE) {
			busy = 1;
		}
		if (!strncmp(task->comm, "ubi_bgt", 7)) {
			workers++;
		}
	}
	rcu_read_unlock();
	if (workers == 0U || workers != ubi_devices) {
		printk(KERN_ERR "kexec_ram: %u UBI threads, expected %u\n",
		       workers, ubi_devices);
		return -ESRCH;
	}
	return busy ? -EBUSY : 0;
}

/*
 * Stock marks a bad block without taking the chip, so the hold alone does not
 * stop a thread that was already handling a failed erase. An idle thread has
 * finished that work, and any new work must take the held chip first. Other
 * tasks reach that code only through a writable filesystem or an open MTD or UBI
 * device, and the launcher refuses both. The driver waits for the chip itself
 * before it returns, so nothing is left running in the chip either.
 */
static int sp16_nand_quiet(void)
{
	unsigned int i;
	int rc;

	if (g_nand == NULL || g_apbh_clk == NULL) {
		printk(KERN_ERR "kexec_ram: refused, internal flash not held\n");
		return -EBUSY;
	}
	if (g_mmio.apbh == NULL) {
		printk(KERN_ERR "kexec_ram: refused, flash DMA registers unavailable\n");
		return -EBUSY;
	}
	rc = sp16_flash_threads_idle();
	if (rc) {
		printk(KERN_ERR "kexec_ram: refused, flash threads not idle (%d)\n",
		       rc);
		return rc;
	}
	for (i = 0U; i < SP16_APBH_CHANNELS; i++) {
		uint32_t sema = sp16_mmio_rd32(g_mmio.apbh, SP16_APBH_SEMA(i));

		if (sema & SP16_APBH_PENDING) {
			printk(KERN_ERR
			       "kexec_ram: refused, flash DMA channel %u pending (0x%08x)\n",
			       i, sema);
			return -EBUSY;
		}
	}
	return 0;
}

/*
 * Stop the internal flash before the jump. A UBI volume writes from its own
 * kernel thread even when its filesystem is read-only. The stock NAND driver's
 * suspend waits for the running operation and holds back every later one.
 * All partitions share the one chip, so one suspend covers them. Nothing may
 * read or write the flash until sp16_nand_release(). The DMA clock stays on
 * for sp16_nand_quiet(), which runs again right before the jump.
 */
static int sp16_nand_hold(void)
{
	struct clk *clk;
	unsigned int i;
	int rc;

	for (i = 0U; (rc = sp16_flash_threads_idle()) != 0; i++) {
		if (rc != -EBUSY || i == SP16_FLASH_IDLE_TRIES) {
			printk(KERN_ERR
			       "kexec_ram: refused, flash threads not idle (%d)\n",
			       rc);
			return rc;
		}
		msleep(100);
	}
	for (i = 0U; i < SP16_MTD_SCAN && g_nand == NULL; i++) {
		struct mtd_info *mtd = get_mtd_device(NULL, (int)i);

		if (IS_ERR(mtd)) {
			continue;
		}
		if (mtd->type != MTD_NANDFLASH || !mtd->suspend || !mtd->resume) {
			put_mtd_device(mtd);
			continue;
		}
		if (mtd->suspend(mtd)) {
			put_mtd_device(mtd);
			printk(KERN_ERR "kexec_ram: refused, internal flash did not suspend\n");
			return -EBUSY;
		}
		g_nand = mtd;
	}
	if (g_nand == NULL) {
		printk(KERN_ERR "kexec_ram: refused, no internal flash found\n");
		return -ENODEV;
	}

	/* The driver gates this clock between operations. */
	clk = clk_get(NULL, "mxs-dma-apbh");
	if (IS_ERR(clk)) {
		printk(KERN_ERR "kexec_ram: refused, no flash DMA clock\n");
		return -EBUSY;
	}
	if (clk_enable(clk)) {
		clk_put(clk);
		printk(KERN_ERR "kexec_ram: refused, flash DMA clock did not start\n");
		return -EBUSY;
	}
	g_apbh_clk = clk;
	return sp16_nand_quiet();
}

/*
 * Wait in real time for register bits, with interrupts off. Returns 1 once they
 * match and 0 when the time runs out.
 */
static int sp16_wait_bits(void __iomem *base, uint32_t off, uint32_t mask,
			  uint32_t want, uint32_t limit_us)
{
	uint32_t waited;

	for (waited = 0U; ; waited += SP16_STOP_POLL_US) {
		if ((sp16_mmio_rd32(base, off) & mask) == want) {
			return 1;
		}
		if (waited >= limit_us) {
			return 0;
		}
		udelay(SP16_STOP_POLL_US);
	}
}

static int sp16_stop_fec(void __iomem *base)
{
	int reset_done;

	sp16_mmio_wr32(0U, base, SP16_FEC_EIMR);
	/* Let the frame being sent finish. Without a link this never completes. */
	if ((sp16_mmio_rd32(base, SP16_FEC_ECR) & SP16_FEC_ECR_ETHEREN) != 0U) {
		sp16_mmio_wr32(SP16_FEC_EIR_GRA, base, SP16_FEC_EIR);
		sp16_mmio_wr32(sp16_mmio_rd32(base, SP16_FEC_TCR) |
			       SP16_FEC_TCR_GTS, base, SP16_FEC_TCR);
		(void)sp16_wait_bits(base, SP16_FEC_EIR, SP16_FEC_EIR_GRA,
				     SP16_FEC_EIR_GRA, SP16_STOP_SHORT_US);
	}
	sp16_mmio_wr32(SP16_FEC_ECR_RESET, base, SP16_FEC_ECR);
	reset_done = sp16_wait_bits(base, SP16_FEC_ECR, SP16_FEC_ECR_RESET, 0U,
				    SP16_STOP_SHORT_US);
	sp16_mmio_wr32(0U, base, SP16_FEC_ECR);
	return reset_done &&
	       sp16_wait_bits(base, SP16_FEC_ECR,
			      SP16_FEC_ECR_RESET | SP16_FEC_ECR_ETHEREN, 0U,
			      SP16_STOP_SHORT_US);
}

/* Each port can be a host, a device or unused. Only a host reports a halt. */
static int sp16_stop_usb_ctrl(void __iomem *usb_base, uint32_t ctrl_off)
{
	uint32_t cmd_off = ctrl_off + SP16_USB_USBCMD;
	uint32_t sts_off = ctrl_off + SP16_USB_USBSTS;
	uint32_t mode;
	uint32_t cmd;
	int stopped = 1;

	sp16_mmio_wr32(0U, usb_base, ctrl_off + SP16_USB_USBINTR);
	mode = sp16_mmio_rd32(usb_base, ctrl_off + SP16_USB_USBMODE) &
	       SP16_USB_USBMODE_CM;
	cmd = sp16_mmio_rd32(usb_base, cmd_off);

	if (mode == SP16_USB_USBMODE_HOST) {
		cmd &= ~SP16_USB_USBCMD_SCHED;
		sp16_mmio_wr32(cmd, usb_base, cmd_off);
		(void)sp16_wait_bits(usb_base, sts_off, SP16_USB_USBSTS_SCHED,
				     0U, SP16_STOP_USB_US);
	} else if (mode == SP16_USB_USBMODE_DEVICE &&
		   (sp16_mmio_rd32(usb_base, ctrl_off + SP16_USB_ENDPTSTAT) |
		    sp16_mmio_rd32(usb_base, ctrl_off + SP16_USB_ENDPTPRIME)) != 0U) {
		sp16_mmio_wr32(0xFFFFFFFFU, usb_base,
			       ctrl_off + SP16_USB_ENDPTFLUSH);
		stopped = sp16_wait_bits(usb_base, ctrl_off + SP16_USB_ENDPTFLUSH,
					 0xFFFFFFFFU, 0U, SP16_STOP_USB_US) &&
			  sp16_wait_bits(usb_base, ctrl_off + SP16_USB_ENDPTSTAT,
					 0xFFFFFFFFU, 0U, SP16_STOP_USB_US);
	}

	cmd &= ~(SP16_USB_USBCMD_SCHED | SP16_USB_USBCMD_RUN);
	sp16_mmio_wr32(cmd, usb_base, cmd_off);
	if (!sp16_wait_bits(usb_base, cmd_off, SP16_USB_USBCMD_RUN, 0U,
			    SP16_STOP_USB_US)) {
		stopped = 0;
	}
	if (mode == SP16_USB_USBMODE_HOST &&
	    !sp16_wait_bits(usb_base, sts_off, SP16_USB_USBSTS_HCH,
			    SP16_USB_USBSTS_HCH, SP16_STOP_USB_US)) {
		stopped = 0;
	}
	return stopped;
}

/* A stopped channel can still finish its current burst for up to 1 ms. */
static int sp16_stop_sdma(void __iomem *base)
{
	int stopped;

	sp16_mmio_wr32(0xFFFFFFFFU, base, SP16_SDMA_STATSTOP);
	udelay(SP16_STOP_SHORT_US);
	stopped = sp16_wait_bits(base, SP16_SDMA_STATSTOP, 0xFFFFFFFFU, 0U,
				 SP16_STOP_SHORT_US);
	sp16_mmio_wr32(1U, base, SP16_SDMA_RESET);
	return sp16_wait_bits(base, SP16_SDMA_RESET, 1U, 0U,
			      SP16_STOP_SHORT_US) && stopped;
}

/* The launcher made the storage read-only, so only wait for a last transfer. */
static int sp16_usdhc_idle(void)
{
	uint32_t i;
	int idle = 1;

	for (i = 0U; i < SP16_USDHC_COUNT; i++) {
		if (sp16_ccm_clk_active(SP16_CCM_CCGR6,
					SP16_CCM_CCGR6_USDHC_MASK(i)) &&
		    !sp16_wait_bits(g_mmio.usdhc[i], SP16_USDHC_PRES_STATE,
				    SP16_USDHC_DATA_ACTIVE, 0U,
				    SP16_STOP_CARD_US)) {
			idle = 0;
		}
	}
	return idle;
}

/*
 * Reading a GPU or VPU register without power hangs the bus, so this only
 * looks at the supply and the clocks. Call it before step 9 sets the supply.
 */
static int sp16_graphics_off(void)
{
	if ((sp16_mmio_rd32(g_mmio.anatop, SP16_ANATOP_REG1_TARG_OFF) &
	     SP16_ANATOP_REG1_TARG_MASK) == 0U) {
		return 1;
	}
	return !sp16_ccm_clk_active(SP16_CCM_CCGR1, SP16_CCM_CCGR1_GPU_MASK) &&
	       !sp16_ccm_clk_active(SP16_CCM_CCGR3, SP16_CCM_CCGR3_OPENVG_MASK) &&
	       !sp16_ccm_clk_active(SP16_CCM_CCGR6, SP16_CCM_CCGR6_VPU_MASK);
}

/* Returns the SP16_QUIESCE_* bits of the parts that did not confirm. */
static uint32_t sp16_quiesce_silicon_pre_mm(void)
{
	uint32_t failed = 0U;
	uint32_t ctr;
	uint32_t regs;
	uint32_t val;
	uint32_t iar;
	uint32_t i;

	/* 1. Stop Ethernet (only if ENET AIPS clock gate is enabled) */
	if (sp16_ccm_clk_active(SP16_CCM_CCGR1, SP16_CCM_CCGR1_ENET_MASK) &&
	    !sp16_stop_fec(g_mmio.fec0)) {
		failed |= SP16_QUIESCE_ETHERNET;
	}

	/* 2. Stop both USB ports (only if USBOH3 clock gate is enabled) */
	if (sp16_ccm_clk_active(SP16_CCM_CCGR6, SP16_CCM_CCGR6_USBOH3_MASK)) {
		if (!sp16_stop_usb_ctrl(g_mmio.usb, SP16_USBH1_OFF)) {
			failed |= SP16_QUIESCE_USB_HOST;
		}
		if (!sp16_stop_usb_ctrl(g_mmio.usb, SP16_USB_OTG_OFF)) {
			failed |= SP16_QUIESCE_USB_OTG;
		}
	}

	/* 3. Stop SDMA (only if its clock gate is enabled), then the read-only checks */
	if (sp16_ccm_clk_active(SP16_CCM_CCGR5, SP16_CCM_CCGR5_SDMA_MASK) &&
	    !sp16_stop_sdma(g_mmio.sdma)) {
		failed |= SP16_QUIESCE_SDMA;
	}
	if (!sp16_usdhc_idle()) {
		failed |= SP16_QUIESCE_SD_EMMC;
	}
	if (!sp16_graphics_off()) {
		failed |= SP16_QUIESCE_GRAPHICS;
	}

	/* 4. Mask GPC wakeup/interrupt mask registers IMR1..IMR4 */
	if (g_mmio.gpc != NULL) {
		sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gpc, SP16_GPC_IMR1);
		sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gpc, SP16_GPC_IMR2);
		sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gpc, SP16_GPC_IMR3);
		sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gpc, SP16_GPC_IMR4);
	}

	/* 5. Stop & clear GPT1 (only if GPT IPG clock gate is enabled) */
	if (sp16_ccm_clk_active(SP16_CCM_CCGR1, SP16_CCM_CCGR1_GPT_MASK)) {
		sp16_mmio_wr32(0U, g_mmio.gpt1, SP16_GPT_IR);
		sp16_mmio_wr32(SP16_GPT_TSTAT_CLEAR_ALL, g_mmio.gpt1, SP16_GPT_TSTAT);
		sp16_mmio_wr32(0U, g_mmio.gpt1, SP16_GPT_CR);
	}

	/* 6. Complete GICD & GICC disable, pending/active clear, and IAR->EOIR drain */
	if (g_mmio.gicd != NULL) {
		sp16_mmio_wr32(0U, g_mmio.gicd, SP16_GIC_DIST_CTRL);
		ctr = sp16_mmio_rd32(g_mmio.gicd, SP16_GIC_DIST_CTR);
		regs = (ctr & 0x1FU) + 1U;
		if (regs > 32U) {
			regs = 32U;
		}
		for (i = 0U; i < regs; i++) {
			sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gicd,
				       SP16_GIC_DIST_ENABLE_CLEAR + (i * 4U));
			sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gicd,
				       SP16_GIC_DIST_PENDING_CLEAR + (i * 4U));
			sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gicd,
				       SP16_GIC_DIST_ACTIVE_CLEAR + (i * 4U));
		}
		for (i = 0U; i < 4U; i++) {
			sp16_mmio_wr32(0xFFFFFFFFU, g_mmio.gicd,
				       SP16_GIC_DIST_CPENDSGIR + (i * 4U));
		}
	}
	if (g_mmio.scu != NULL) {
		for (i = 0U; i < 1024U; i++) {
			iar = sp16_mmio_rd32(g_mmio.scu, SP16_GICC_OFF + SP16_GICC_IAR);
			if ((iar & 0x3FFU) == SP16_GICC_SPURIOUS_IRQ) {
				break;
			}
			sp16_mmio_wr32(iar, g_mmio.scu, SP16_GICC_OFF + SP16_GICC_EOIR);
		}
		sp16_mmio_wr32(0xF0U, g_mmio.scu, SP16_GICC_OFF + SP16_GICC_PMR);
		sp16_mmio_wr32(0U, g_mmio.scu, SP16_GICC_OFF + SP16_GICC_CTLR);
	}

	/* 7. Cold-boot SMP reset: disable secondary cores in SRC & clear GPR3..8 + SCU tags */
	if (g_mmio.src != NULL) {
		val = sp16_mmio_rd32(g_mmio.src, SP16_SRC_SCR);
		val &= ~SP16_SRC_SCR_CORE1_3_ENABLE;
		sp16_mmio_wr32(val, g_mmio.src, SP16_SRC_SCR);
		for (i = 0U; i < SP16_SRC_GPR_CLEAR_COUNT; i++) {
			sp16_mmio_wr32(0U, g_mmio.src, SP16_SRC_GPR3 + (i * 4U));
		}
	}
	if (g_mmio.scu != NULL) {
		sp16_mmio_wr32(0U, g_mmio.scu, SP16_SCU_CPU_STATUS);
		sp16_mmio_wr32(0xFFFFU, g_mmio.scu, SP16_SCU_INVALIDATE);
	}

	/* 8. Reset CCM_CLPCR to safe RUN state so dirty 3.0.101 LPM bits do not break WFI */
	if (g_mmio.ccm != NULL) {
		sp16_mmio_wr32(SP16_CCM_CLPCR_SAFE_RUN, g_mmio.ccm, SP16_CCM_CLPCR);
	}

	/* 9. Pre-program PU LDO bypass (F38): REG1_TARG = 0x1F<<9 so the
	 * 6.12 anatop probe sees LDO_FET_FULL_ON and sets bypass=true
	 * before any pd_pu enable. Uses g_mmio.anatop pre-mapped before
	 * local_irq_disable().
	 */
	if (g_mmio.anatop != NULL) {
		uint32_t regval = sp16_mmio_rd32(g_mmio.anatop,
						 SP16_ANATOP_REG1_TARG_OFF);
		regval &= ~SP16_ANATOP_REG1_TARG_MASK;
		regval |= SP16_ANATOP_REG1_TARG_MASK;
		sp16_mmio_wr32(regval, g_mmio.anatop,
			       SP16_ANATOP_REG1_TARG_OFF);
	}

	wmb();
	return failed;
}

/* The caches are flushed after this, so the new kernel sees the digits. */
static void sp16_record_quiesce(uint32_t failed)
{
	char hex[SP16_HEX8_LEN];
	uint32_t i;

	if (g_quiesce_digits[0] == NULL) {
		return;
	}
	sp16_kexec_format_hex8(hex, failed);
	for (i = 0U; i < SP16_HEX8_LEN; i++) {
		*g_quiesce_digits[i] = (uint8_t)hex[i];
	}
}

static void sp16_pl310_clear_intr(void)
{
	if (g_mmio.pl310 != NULL) {
		sp16_mmio_wr32(SP16_PL310_INTR_CLEAR_ALL,
			       g_mmio.pl310, SP16_PL310_INTR_CLEAR);
		wmb();
	}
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
	sp16_record_quiesce(sp16_quiesce_silicon_pre_mm());
#endif
	setup_mm_fn(0);
	flush_fn();
	outer_flush_all();
	outer_disable();
#ifndef SP16_HOST_TEST
	sp16_pl310_clear_intr();
#endif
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

/* Call after the DTB pages reached their final place. Offset 0 means none. */
static void sp16_locate_quiesce_digits(const struct sp16_payload_buf *dtb,
				       size_t off)
{
	size_t i;

	memset(g_quiesce_digits, 0, sizeof(g_quiesce_digits));
	if (off == 0U || off + SP16_HEX8_LEN > dtb->bytes) {
		return;
	}
	for (i = 0U; i < SP16_HEX8_LEN; i++) {
		g_quiesce_digits[i] = (uint8_t *)dtb->pages[(off + i) / PAGE_SIZE] +
				      ((off + i) % PAGE_SIZE);
	}
}

/* Every refused launch names its step. Some steps say more themselves. */
static int sp16_log_refusal(int rc)
{
	if (rc != 0) {
		printk(KERN_ERR "kexec_ram: refused while %s (%d)\n",
		       g_state.stage, rc);
	}
	return rc;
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
	size_t quiesce_off;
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
	uint32_t table_off;
	uint8_t size_table[SP16_ZIMAGE_TABLE_BYTES];
	uint8_t piggy_size[4];
	struct sp16_zimage_sizes zsizes;
	struct sp16_kexec_layout layout;
	struct fb_info *fb;
#ifndef SP16_HOST_TEST
	unsigned long irq_flags;
#endif
	int rc;

	g_state.stage = "checking the image and layout";
	if (g_state.image.bytes < SP16_ZIMAGE_MIN_SIZE) {
		return -ENOENT;
	}
	if (sp16_kexec_validate_wdt_timeout((uint32_t)wdt_timeout_sec) != 0 ||
	    ramoops_probe > 1U) {
		return -EINVAL;
	}
	if (num_online_cpus() != 1U) {
		printk(KERN_ERR "kexec_ram: refused, %u CPUs online\n",
		       num_online_cpus());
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
	/* The trampoline stores whole words with the MMU off. */
	if ((header_size & 3U) != 0U) {
		return -EINVAL;
	}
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

	/* The decompressor's own size table gives the kernel it will unpack. */
	rc = sp16_kexec_zimage_table_offset(zimage_hdr, sizeof(zimage_hdr),
					    header_size, &table_off);
	if (rc != 0) {
		return rc;
	}
	rc = sp16_payload_read_bytes(&g_state.image, (size_t)table_off,
				     size_table, sizeof(size_table));
	if (rc != 0) {
		return rc;
	}
	rc = sp16_kexec_parse_zimage_table(size_table, sizeof(size_table),
					   header_size, &zsizes);
	if (rc != 0) {
		return rc;
	}
	if (zsizes.piggy_size_off < table_off + sizeof(size_table) ||
	    zsizes.text_offset != SP16_DDR3_MIN_LOAD_ADDR - SP16_STOCK_PHYS_OFFSET) {
		return -EINVAL;
	}
	rc = sp16_payload_read_bytes(&g_state.image,
				     (size_t)zsizes.piggy_size_off,
				     piggy_size, sizeof(piggy_size));
	if (rc != 0) {
		return rc;
	}

	image_dst = (uint32_t)load_addr;
	image_aligned = (uint32_t)PAGE_ALIGN(image_copy_bytes);
	dtb_dst = 0U;
	initrd_dst = 0U;
	total_dst_bytes = image_aligned;

	/* Scratch is live even when there is no following payload. */
	if (0xFFFFFFFFU - total_dst_bytes < SP16_ZIMAGE_BSS_PAD_BYTES) {
		return -EINVAL;
	}
	total_dst_bytes += SP16_ZIMAGE_BSS_PAD_BYTES;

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

	memset(&layout, 0, sizeof(layout));
	layout.load_addr = image_dst;
	layout.image_bytes = (uint32_t)image_copy_bytes;
	layout.next_dst = have_dtb ? dtb_dst : initrd_dst;
	layout.copy_bytes = total_dst_bytes;
	layout.kernel_image_bytes = sp16_le32(piggy_size);
	layout.kernel_bss_bytes = zsizes.bss_bytes;
	layout.text_offset = zsizes.text_offset;
	g_state.stage = "locking the framebuffer";
	rc = sp16_fb0_lock(&fb);
	if (rc) {
		return rc;
	}
	fb_smem_start = 0U;
	if (fb) {
		layout.fb_start = fb->fix.smem_start;
		layout.fb_bytes = fb->fix.smem_len;
		if (sp16_fb0_geometry_valid(fb)) {
			fb_smem_start = layout.fb_start;
		}
		unlock_fb_info(fb);
	}
	g_state.stage = "checking the memory layout";
	rc = sp16_kexec_validate_layout(&layout);
	if (rc != 0) {
		printk(KERN_ERR "kexec_ram: layout rejected (copy=%u kernel=%u+%u)\n",
		       total_dst_bytes, layout.kernel_image_bytes,
		       layout.kernel_bss_bytes);
		return rc;
	}

	g_state.stage = "finding kernel symbols";
	setup_mm_fn = (sp16_setup_mm_fn_t)kallsyms_lookup_name("setup_mm_for_reboot");
	flush_fn = (sp16_flush_cache_fn_t)kallsyms_lookup_name("v7_flush_kern_cache_all");
	if (setup_mm_fn == NULL || flush_fn == NULL) {
		printk(KERN_ERR "kexec_ram: missing required kernel symbols\n");
		return -ENOENT;
	}

	g_state.stage = "checking the trampoline size";
	tramp_size = (unsigned long)sp16_kexec_trampoline_end -
		     (unsigned long)sp16_kexec_trampoline_start;
	if (tramp_size == 0UL || tramp_size > PAGE_SIZE) {
		return -EINVAL;
	}

	g_state.stage = "building the command line";
	/* Do not retain a derived address across a failed handoff. */
	memcpy(g_state.bootargs, g_state.cmdline, sizeof(g_state.bootargs));
	if (fb_smem_start && sp16_kexec_append_fb_paddr(g_state.bootargs,
			sizeof(g_state.bootargs), fb_smem_start)) {
		return -EINVAL;
	}
	quiesce_off = 0U;
	if (have_dtb && sp16_kexec_append_quiesce(g_state.bootargs,
						  sizeof(g_state.bootargs))) {
		printk(KERN_WARNING
		       "kexec_ram: no room on the command line for the shutdown result\n");
	}

	if (have_dtb) {
		g_state.stage = "allocating the DTB copy";
		dtb_work = vmalloc(dtb_cap);
		if (dtb_work == NULL) {
			return -ENOMEM;
		}
		g_state.stage = "reading the DTB";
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
		rc = sp16_fdt_check_mem_base(dtb_work, dtb_src_len, image_dst);
		if (rc != 0) {
			printk(KERN_ERR "kexec_ram: the DTB memory does not cover the load address\n");
			vfree(dtb_work);
			return rc;
		}
		g_state.stage = "patching the DTB";
		patched_len = dtb_src_len;
		rc = sp16_fdt_patch_chosen(
			dtb_work, dtb_cap, &patched_len, g_state.bootargs,
			initrd_dst,
			(g_state.initrd.bytes > 0U)
				? (initrd_dst + (uint32_t)g_state.initrd.bytes)
				: 0U);
		if (rc != 0) {
			vfree(dtb_work);
			return rc;
		}
		quiesce_off = sp16_kexec_find_quiesce(dtb_work, patched_len);
		g_state.stage = "storing the patched DTB";
		rc = sp16_pack_buffer_pages(&patched_dtb, dtb_work, patched_len);
		vfree(dtb_work);
		dtb_work = NULL;
		if (rc != 0) {
			return rc;
		}
	}

	g_state.stage = "moving the image pages";
	rc = sp16_relocate_payload_conflicts(&g_state.image,
					     image_dst, total_dst_bytes);
	if (rc != 0) {
		sp16_payload_free(&patched_dtb);
		return rc;
	}
	if (have_dtb) {
		g_state.stage = "moving the DTB pages";
		rc = sp16_relocate_payload_conflicts(&patched_dtb,
						     image_dst, total_dst_bytes);
		if (rc != 0) {
			sp16_payload_free(&patched_dtb);
			return rc;
		}
	}
	sp16_locate_quiesce_digits(&patched_dtb, quiesce_off);
	g_state.stage = "moving the initrd pages";
	rc = sp16_relocate_payload_conflicts(&g_state.initrd,
					     image_dst, total_dst_bytes);
	if (rc != 0) {
		sp16_payload_free(&patched_dtb);
		return rc;
	}

	g_state.stage = "sizing the chunk list";
	/* One more chunk clears the word after the zImage. */
	max_chunks = 1U + g_state.image.num_pages +
		     (have_dtb ? patched_dtb.num_pages : 0U) +
		     g_state.initrd.num_pages;
	chunks_order = get_order(max_chunks * sizeof(struct sp16_kexec_chunk));
	if (chunks_order >= MAX_ORDER) {
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}

	g_state.stage = "allocating the trampoline page";
	tramp_page = sp16_alloc_safe_order_pages(0U, image_dst, total_dst_bytes);
	if (tramp_page == NULL) {
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}
	g_state.stage = "allocating the arguments page";
	args_page = sp16_alloc_safe_order_pages(0U, image_dst, total_dst_bytes);
	if (args_page == NULL) {
		sp16_free_order_va(tramp_page, 0U);
		sp16_payload_free(&patched_dtb);
		return -ENOMEM;
	}
	g_state.stage = "allocating the chunk list";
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
	/*
	 * The decompressor boots with whatever tree starts right after the
	 * zImage, ahead of the one in r2. Clear that word so that neither old
	 * RAM nor the image's own tail can pass for one. The space belongs to
	 * the decompressor's scratch area.
	 */
	chunks[chunk_count].phys_src = args_phys + (uint32_t)sizeof(*args);
	chunks[chunk_count].phys_dst = image_dst + header_size;
	chunks[chunk_count].word_count = 1U;
	chunk_count++;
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

	g_state.stage = "locking the framebuffer";
	rc = sp16_fb0_lock(&fb);
	if (rc) {
		goto release_pages;
	}
	g_state.stage = "checking the framebuffer again";
	rc = sp16_fb0_prepare_and_band0(fb, &layout, fb_smem_start);
	if (rc) {
		goto release_pages;
	}

	g_state.stage = "writing the trampoline";
	memcpy(tramp_virt, (const void *)sp16_kexec_trampoline_start, tramp_size);
	/* The zero word after the arguments is a chunk source. */
	memset(args_page, 0, PAGE_SIZE);
	args->magic = SP16_KEXEC_TRAMPOLINE_MAGIC;
	args->entry_phys = image_dst;
	args->r0_val = 0U;
	if (have_dtb) {
		args->r1_val = 0xFFFFFFFFU;
		args->r2_val = dtb_dst;
	} else {
		args->r1_val = 0xFFFFFFFFU;
		args->r2_val = 0U;
	}
	args->chunk_count = (uint32_t)chunk_count;
	args->chunks_phys = chunks_phys;
	/* The trampoline paints its band only when it has an address. */
	args->fb_smem_start = bands ? fb_smem_start : 0U;

	flush_icache_range((unsigned long)tramp_virt,
			   (unsigned long)tramp_virt + PAGE_SIZE);

#ifndef SP16_HOST_TEST
	g_state.stage = "mapping the controller registers";
	rc = sp16_map_quiesce_mmio();
	if (rc) {
		goto release_pages;
	}
	g_state.stage = "holding the internal flash";
	rc = sp16_nand_hold();
	if (rc) {
		goto release_pages;
	}
#endif
	if (ramoops_probe == 1U) {
		g_state.stage = "writing the ramoops marker";
		rc = sp16_write_ramoops_marker(fb_smem_start, (uint32_t)wdt_timeout_sec);
		if (rc) {
			goto release_pages;
		}
	}
	printk(KERN_INFO
	       "kexec_ram: handoff entry=0x%08x r1=0x%08x r2=0x%08x chunks=%u fb=0x%08x\n",
	       args->entry_phys, args->r1_val, args->r2_val,
	       args->chunk_count, args->fb_smem_start);
#ifndef SP16_HOST_TEST
	/* No stock thread may run between this check and the jump. */
	local_irq_save(irq_flags);
	g_state.stage = "checking the internal flash again";
	rc = sp16_nand_quiet();
	if (!rc) {
		g_state.stage = "arming the watchdog";
		rc = sp16_arm_imx2_wdt((uint32_t)wdt_timeout_sec);
	}
	if (rc) {
		local_irq_restore(irq_flags);
		goto release_pages;
	}
#endif

	g_state.booting = 1;
	tramp_fn = (sp16_trampoline_fn_t)(unsigned long)tramp_phys;
	sp16_kexec_ring0_quiesce_and_jump(flush_fn, setup_mm_fn,
					  tramp_fn, args_phys);
	rc = 0;
release_pages:
#ifndef SP16_HOST_TEST
	sp16_nand_release();
	sp16_unmap_quiesce_mmio();
#endif
	if (fb) {
		unlock_fb_info(fb);
	}
	sp16_free_order_va(chunks_page, chunks_order);
	sp16_free_order_va(args_page, 0U);
	sp16_free_order_va(tramp_page, 0U);
	sp16_payload_free(&patched_dtb);
	return rc;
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
		printk(KERN_ERR "kexec_ram: refused, the loader is busy\n");
		return -EBUSY;
	}
	g_state.stage = "checking the boot request";
	rc = sp16_kexec_validate_boot_trigger(cmd, count,
					      g_state.image.bytes,
					      num_online_cpus(),
					      g_state.booting || g_state.staging_active);
	if (rc != 0) {
		sp16_log_refusal(rc);
		mutex_unlock(&g_state.lock);
		return rc;
	}

	rc = sp16_log_refusal(sp16_kexec_execute_handoff());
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

#ifdef SP16_DJS1000
	/* With symbol versioning, module loading alone need not match the release. */
	if (strcmp(utsname()->release, UTS_RELEASE)) {
		printk(KERN_ERR "kexec_ram: refused, built for " UTS_RELEASE "\n");
		return -EINVAL;
	}
#endif
	memset(&g_state, 0, sizeof(g_state));
	mutex_init(&g_state.lock);
	g_state.stage = "checking the module options";

	rc = sp16_kexec_validate_wdt_timeout((uint32_t)wdt_timeout_sec);
	if (rc != 0) {
		return sp16_log_refusal(rc);
	}
	if (ramoops_probe > 1U) {
		return sp16_log_refusal(-EINVAL);
	}

	rc = sp16_kexec_validate_load_addr((uint32_t)load_addr, 0U);
	if (rc != 0) {
		return sp16_log_refusal(rc);
	}
	rc = sp16_validate_atags_addr(atags_addr, (uint32_t)load_addr, 0U);
	if (rc != 0) {
		return sp16_log_refusal(rc);
	}
	if (cmdline != NULL && cmdline[0] != '\0') {
		rc = sp16_kexec_validate_cmdline(cmdline, strlen(cmdline),
						 g_state.cmdline,
						 sizeof(g_state.cmdline));
		if (rc != 0) {
			return sp16_log_refusal(rc);
		}
	}

	if (image_path != NULL && image_path[0] != '\0') {
		g_state.stage = "reading the kernel image";
		rc = sp16_log_refusal(sp16_load_l1_image(image_path));
		if (rc != 0) {
			sp16_payload_free(&g_state.image);
			return rc;
		}
		rc = sp16_log_refusal(sp16_kexec_execute_handoff());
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
	sp16_unmap_quiesce_mmio();
#endif
	mutex_unlock(&g_state.lock);
	printk(KERN_INFO "kexec_ram: unloaded cleanly\n");
}

#ifndef SP16_HOST_TEST
module_init(sp16_kexec_ram_init);
module_exit(sp16_kexec_ram_exit);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("newkernel");
#ifdef SP16_DJS1000
MODULE_INFO(sampler_board, "djs1000");
MODULE_DESCRIPTION("DJS-1000 volatile DDR3 RAM kexec loader");
#else
MODULE_DESCRIPTION("TORAIZ SP-16 volatile DDR3 RAM kexec loader");
#endif
#endif
