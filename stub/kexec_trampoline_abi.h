/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kexec_trampoline_abi.h - Shared ABI for SP-16 ARMv7 1:1 MMU-off trampoline
 *
 * Shared between loader/kexec_ram.ko (__KERNEL__, -std=gnu89), host/userland
 * tools/tests (-std=c99 -Wall -Wextra -Werror), and stub/kexec_trampoline.S.
 */

#ifndef SP16_KEXEC_TRAMPOLINE_ABI_H
#define SP16_KEXEC_TRAMPOLINE_ABI_H

#if defined(__ASSEMBLY__) || defined(__ASSEMBLER__)
#define SP16_KEXEC_TRAMPOLINE_MAGIC	0x53503136
#define SP16_KEXEC_TRAMPOLINE_MAX_BYTES	4096
#define SP16_FB0_BAND0_AMBER_WORD	0xFC00FC00
#define SP16_FB0_BAND0_WORDS		32000
#define SP16_FB0_BAND1_CYAN_WORD	0x07FF07FF
#define SP16_FB0_BAND1_OFFSET_BYTES	0x1F400
#define SP16_FB0_BAND1_WORDS		32000
#else
#define SP16_KEXEC_TRAMPOLINE_MAGIC	0x53503136U
#define SP16_KEXEC_TRAMPOLINE_MAX_BYTES	4096U
#define SP16_FB0_BAND0_AMBER_WORD	0xFC00FC00U
#define SP16_FB0_BAND0_WORDS		32000U
#define SP16_FB0_BAND1_CYAN_WORD	0x07FF07FFU
#define SP16_FB0_BAND1_OFFSET_BYTES	0x1F400U
#define SP16_FB0_BAND1_WORDS		32000U
#endif

/* Byte offsets into struct sp16_kexec_trampoline_args */
#define TRAMP_OFF_MAGIC		0
#define TRAMP_OFF_ENTRY_PHYS	4
#define TRAMP_OFF_R0_VAL	8
#define TRAMP_OFF_R1_VAL	12
#define TRAMP_OFF_R2_VAL	16
#define TRAMP_OFF_CHUNK_CNT	20
#define TRAMP_OFF_CHUNKS_PA	24
#define TRAMP_OFF_FB_SMEM	28
#define TRAMP_ARGS_SIZE		32

/* Byte offsets into struct sp16_kexec_chunk */
#define TRAMP_CHUNK_SRC		0
#define TRAMP_CHUNK_DST		4
#define TRAMP_CHUNK_WORDS	8
#define TRAMP_CHUNK_SIZE	12

#if !defined(__ASSEMBLY__) && !defined(__ASSEMBLER__)

#ifdef __KERNEL__
#include <linux/types.h>
typedef u32 sp16_u32_t;
#else
#include <stdint.h>
typedef uint32_t sp16_u32_t;
#endif

struct sp16_kexec_chunk {
	sp16_u32_t phys_src;
	sp16_u32_t phys_dst;
	sp16_u32_t word_count;
};

struct sp16_kexec_trampoline_args {
	sp16_u32_t magic;
	sp16_u32_t entry_phys;
	sp16_u32_t r0_val;
	sp16_u32_t r1_val;
	sp16_u32_t r2_val;
	sp16_u32_t chunk_count;
	sp16_u32_t chunks_phys;
	sp16_u32_t fb_smem_start;
};

#ifdef __KERNEL__
extern const unsigned char sp16_kexec_trampoline_start[];
extern const unsigned char sp16_kexec_trampoline_end[];
#endif

#endif /* !__ASSEMBLY__ && !__ASSEMBLER__ */

#endif /* SP16_KEXEC_TRAMPOLINE_ABI_H */
