/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kexec_validate.h - Shared ABI & bounds validator for SP-16 kexec_ram.ko
 *
 * Compiles cleanly both under Linux 3.0.101 (-std=gnu89, __KERNEL__) and
 * host C99 (-std=c99 -Wall -Wextra -Werror, !__KERNEL__) for unit fuzzing.
 */
#ifndef SP16_KEXEC_VALIDATE_H
#define SP16_KEXEC_VALIDATE_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stddef.h>
#include <stdint.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define SP16_DDR3_MIN_LOAD_ADDR  0x10008000U
#define SP16_DDR3_MAX_LOAD_ADDR  0x4BEFFFFFU

#define SP16_RAMOOPS_START       0x4FF00000U
#define SP16_RAMOOPS_END         0x4FFFFFFFU

#define SP16_ZIMAGE_MIN_SIZE     64U
#define SP16_ZIMAGE_MAX_SIZE     33554432U
#define SP16_ZIMAGE_MAGIC        0x016F2818U

#define SP16_DTB_MIN_SIZE        40U
#define SP16_DTB_MAX_SIZE        2097152U
#define SP16_FDT_MAGIC           0xD00DFEEDU

#define SP16_INITRD_MAX_SIZE     33554432U
#define SP16_CMDLINE_MAX_LEN     1023U
#define SP16_HEX8_LEN            8U

/*
 * sp16_quiesce= on the new kernel's command line: the parts that did not
 * confirm their stop. sp16_quiesce_text in initramfs/sp16-bootlib.sh names them.
 */
#define SP16_QUIESCE_ETHERNET    (1U << 0)
#define SP16_QUIESCE_USB_HOST    (1U << 1)
#define SP16_QUIESCE_USB_OTG     (1U << 2)
#define SP16_QUIESCE_SDMA        (1U << 3)
#define SP16_QUIESCE_SD_EMMC     (1U << 4)
#define SP16_QUIESCE_GRAPHICS    (1U << 5)
#define SP16_QUIESCE_UNKNOWN     0xFFFFFFFFU

/* The whole copy (zImage, pad, DTB, initrd) stays inside this window. */
#define SP16_STAGING_MAX_BYTES   0x04000000U
/* Room after the zImage for the decompressor's BSS, stack and heap. */
#define SP16_ZIMAGE_BSS_PAD_BYTES 0x00400000U

/* zImage header words and the kernel size table the decompressor links in. */
#define SP16_ZIMAGE_ENDIAN_OFF   0x30U
#define SP16_ZIMAGE_ENDIAN_LE    0x04030201U
#define SP16_ZIMAGE_EXT_OFF      0x34U
#define SP16_ZIMAGE_EXT_MAGIC    0x45454545U
#define SP16_ZIMAGE_TABLE_OFF    0x38U
#define SP16_ZIMAGE_TABLE_BYTES  24U
#define SP16_ZIMAGE_HEAP_BYTES   65536U
#define SP16_ZIMAGE_KRNL_SIZE    0x5A534C4BU
/* AUTO_ZRELADDR puts the kernel in the 128 MiB block of the zImage. */
#define SP16_ZRELADDR_MASK       0xF8000000U

struct sp16_zimage_sizes {
	uint32_t piggy_size_off;
	uint32_t bss_bytes;
	uint32_t text_offset;
};

struct sp16_kexec_layout {
	uint32_t load_addr;
	uint32_t image_bytes;
	uint32_t next_dst;
	uint32_t copy_bytes;
	uint32_t kernel_image_bytes;
	uint32_t kernel_bss_bytes;
	uint32_t text_offset;
	uint32_t fb_start;
	uint32_t fb_bytes;
};

int sp16_kexec_validate_load_addr(uint32_t load_addr, uint32_t image_size);
int sp16_kexec_zimage_table_offset(const uint8_t *hdr, size_t hdr_len,
				   uint32_t image_len, uint32_t *table_off);
int sp16_kexec_parse_zimage_table(const uint8_t *table, size_t table_len,
				  uint32_t image_len,
				  struct sp16_zimage_sizes *out);
int sp16_kexec_validate_layout(const struct sp16_kexec_layout *layout);
int sp16_kexec_validate_zimage(const uint8_t *buf, size_t len);
int sp16_kexec_validate_dtb(const uint8_t *buf, size_t len);
int sp16_kexec_validate_initrd(size_t len);
int sp16_kexec_validate_cmdline(const char *buf, size_t len,
				char *out, size_t out_cap);
int sp16_kexec_validate_image_path(const char *path);
int sp16_kexec_validate_boot_trigger(const char *buf, size_t len,
				     size_t image_bytes, uint32_t online_cpus,
				     int busy);
int sp16_kexec_validate_wdt_timeout(uint32_t timeout_sec);
uint16_t sp16_kexec_wdt_wcr_value(uint16_t cur_wcr, uint32_t timeout_sec);
int sp16_kexec_append_fb_paddr(char *cmdline, size_t cap, uint32_t fb_paddr);
int sp16_kexec_append_quiesce(char *cmdline, size_t cap);
size_t sp16_kexec_find_quiesce(const uint8_t *dtb, size_t len);
void sp16_kexec_format_hex8(char *dst, uint32_t val);
int sp16_fdt_check_mem_base(const uint8_t *fdt, size_t len,
			    uint32_t load_addr);
int sp16_fdt_patch_chosen(uint8_t *fdt, size_t fdt_cap, size_t *fdt_len_io,
			  const char *bootargs, uint32_t initrd_start,
			  uint32_t initrd_end);

#ifdef __cplusplus
}
#endif

#endif /* SP16_KEXEC_VALIDATE_H */
