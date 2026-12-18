/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16_ramoops.h - SP-16 DDR3 upper-RAM ramoops probe record ABI & bounds
 *
 * Shared 32-byte little-endian record layout at 0x4F000000..0x4F0FFFFF (1 MiB)
 * for Zero-UART post-reset crash/boot stage telemetry.
 */

#ifndef SP16_RAMOOPS_H
#define SP16_RAMOOPS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP16_RAMOOPS_PHYS_BASE    0x4F000000U
#define SP16_RAMOOPS_SIZE         0x00100000U
#define SP16_RAMOOPS_PROBE_MAGIC  0x53503136U
#define SP16_RAMOOPS_VERSION      1U
#define SP16_RAMOOPS_HEADER_BYTES 32U
#define SP16_RAMOOPS_MAX_PAYLOAD  4096U
#define SP16_RAMOOPS_GPU_POOL_LEN 0x01000000U

struct sp16_ramoops_record_hdr {
	uint32_t magic;
	uint16_t version;
	uint8_t stage;
	uint8_t band;
	uint32_t seq;
	uint32_t wdt_armed;
	uint32_t fb_paddr;
	uint32_t payload_len;
	uint32_t payload_crc32;
	uint32_t header_crc32;
};

uint32_t sp16_ramoops_crc32(const void *data, size_t len);

int sp16_ramoops_validate_region(uint32_t phys_base, uint32_t size,
				 uint32_t load_addr, uint32_t load_size,
				 uint32_t gpu_base);

int sp16_ramoops_is_forbidden_path(const char *path);

int sp16_ramoops_encode(uint8_t *out_buf, size_t out_cap,
			const struct sp16_ramoops_record_hdr *meta,
			const uint8_t *payload, size_t payload_len,
			size_t *out_len);

int sp16_ramoops_decode(const uint8_t *buf, size_t buf_len,
			struct sp16_ramoops_record_hdr *out_hdr,
			uint8_t *out_payload, size_t out_payload_cap);

#ifdef __cplusplus
}
#endif

#endif /* SP16_RAMOOPS_H */
