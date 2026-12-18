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

#define SP16_RAMOOPS_START       0x4F000000U
#define SP16_RAMOOPS_END         0x4F0FFFFFU

#define SP16_ZIMAGE_MIN_SIZE     64U
#define SP16_ZIMAGE_MAX_SIZE     33554432U
#define SP16_ZIMAGE_MAGIC        0x016F2818U

#define SP16_DTB_MIN_SIZE        40U
#define SP16_DTB_MAX_SIZE        2097152U
#define SP16_FDT_MAGIC           0xD00DFEEDU

#define SP16_INITRD_MAX_SIZE     33554432U
#define SP16_CMDLINE_MAX_LEN     1023U

int sp16_kexec_validate_load_addr(uint32_t load_addr, uint32_t image_size);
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
int sp16_fdt_patch_chosen(uint8_t *fdt, size_t fdt_cap, size_t *fdt_len_io,
			  const char *bootargs, uint32_t initrd_start,
			  uint32_t initrd_end);

#ifdef __cplusplus
}
#endif

#endif /* SP16_KEXEC_VALIDATE_H */
