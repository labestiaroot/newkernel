/* SPDX-License-Identifier: GPL-2.0-only */
@ kexec_trampoline.S - Position-independent ARMv7-A 1:1 MMU-off trampoline
@
@ Executed on CPU0 with VA == PA identity mapping covering this <= 4 KiB
@ page, chunk descriptors, staged image pages, and destination load_addr.
@ Relies strictly on CPU registers; zero stack or DDR heap accesses.
@
@ Entry:
@   r0 = physical address of struct sp16_kexec_trampoline_args

#include "kexec_trampoline_abi.h"

	.syntax unified
	.arch armv7-a
	.arm
	.text
	.balign 4

	.globl sp16_kexec_trampoline_start
	.globl sp16_kexec_trampoline_end
	.type sp16_kexec_trampoline_start, %function

sp16_kexec_trampoline_start:
	@ 1. Mask IRQ and FIQ
	cpsid	if

	@ 2. Preserve physical args pointer in r8
	mov	r8, r0

	@ 2b. Clean and invalidate ARMv7 L1 D-cache by set/way (DCCISW) before SCTLR.M|C|I=0
	mrc	p15, 1, r0, c0, c0, 1		@ read CLIDR
	ands	r0, r0, #0x07			@ Ctype1 (bits 2:0)
	cmp	r0, #2
	blt	.Ll1_dcache_done		@ skip if no L1 D-cache / unified

	mov	r10, #0				@ CSSELR = 0 (Level 1 Data/Unified)
	mcr	p15, 2, r10, c0, c0, 0		@ write CSSELR
	isb					@ synchronize CSSELR selection
	mrc	p15, 1, r1, c0, c0, 0		@ read CCSIDR

	and	r2, r1, #0x07			@ LineSize = log2(words) - 2
	add	r2, r2, #4			@ r2 = log2(line bytes)

	movw	r4, #0x03FF
	ands	r4, r4, r1, lsr #3		@ r4 = max way index (Assoc - 1)
	clz	r5, r4				@ r5 = way bit shift in DCCISW

	movw	r7, #0x7FFF
	ands	r7, r7, r1, lsr #13		@ r7 = max set index (NumSets - 1)

.Ll1_way_loop:
	mov	r9, r7				@ r9 = set index
.Ll1_set_loop:
	orr	r11, r10, r4, lsl r5		@ level (0) | (way << way_shift)
	orr	r11, r11, r9, lsl r2		@ |= (set << set_shift)
	mcr	p15, 0, r11, c7, c14, 2		@ DCCISW
	subs	r9, r9, #1
	bge	.Ll1_set_loop
	subs	r4, r4, #1
	bge	.Ll1_way_loop

.Ll1_dcache_done:
	dsb
	isb

	@ 3. Read SCTLR, clear M (0x1), C (0x4), I (0x1000), write SCTLR
	mrc	p15, 0, r4, c1, c0, 0
	bic	r4, r4, #0x1000
	bic	r4, r4, #0x0005
	mcr	p15, 0, r4, c1, c0, 0
	dsb
	isb

	@ 4. Invalidate L1 I-cache (ICIALLU), BTB (BPIALL), unified TLB (TLBIALL)
	mov	r4, #0
	mcr	p15, 0, r4, c7, c5, 0
	mcr	p15, 0, r4, c7, c5, 6
	mcr	p15, 0, r4, c8, c7, 0
	dsb
	isb

	@ 4b. Sanitize Cortex-A9 ACTLR (clear SMP/FW/prefetch bits 0x4F)
	mrc	p15, 0, r4, c1, c0, 1
	bic	r4, r4, #0x4F
	mcr	p15, 0, r4, c1, c0, 1
	dsb
	isb

	@ 4c. Disable SCU (SCU_CTRL bit 0 at physical 0x00A00000) with MMU/caches off
	movw	r4, #0x0000
	movt	r4, #0x00A0
	ldr	r5, [r4]
	bic	r5, r5, #1
	str	r5, [r4]
	dsb
	isb

	@ 5. Verify magic ("SP16") before copying staged image chunks
	ldr	r4, [r8, #TRAMP_OFF_MAGIC]
	movw	r5, #(SP16_KEXEC_TRAMPOLINE_MAGIC & 0xFFFF)
	movt	r5, #((SP16_KEXEC_TRAMPOLINE_MAGIC >> 16) & 0xFFFF)
	cmp	r4, r5
	bne	.Ltramp_halt

	@ Copy chunks: {phys_src, phys_dst, word_count}
	ldr	r4, [r8, #TRAMP_OFF_CHUNK_CNT]
	cmp	r4, #0
	beq	.Lchunks_done
	ldr	r9, [r8, #TRAMP_OFF_CHUNKS_PA]
	cmp	r9, #0
	beq	.Lchunks_done

.Lchunk_loop:
	ldr	r5, [r9, #TRAMP_CHUNK_SRC]
	ldr	r6, [r9, #TRAMP_CHUNK_DST]
	ldr	r10, [r9, #TRAMP_CHUNK_WORDS]
	cmp	r10, #0
	beq	.Lnext_chunk

.Lword_loop:
	ldr	r7, [r5], #4
	str	r7, [r6], #4
	subs	r10, r10, #1
	bne	.Lword_loop

.Lnext_chunk:
	add	r9, r9, #TRAMP_CHUNK_SIZE
	subs	r4, r4, #1
	bne	.Lchunk_loop

.Lchunks_done:
	@ 6. Optional Band-1 Cyan (0x07FF RGB565, y=80..159, +0x1F400) if fb_smem_start != 0
	ldr	r4, [r8, #TRAMP_OFF_FB_SMEM]
	cmp	r4, #0
	beq	.Lfb_done
	movw	r5, #(SP16_FB0_BAND1_OFFSET_BYTES & 0xFFFF)
	movt	r5, #((SP16_FB0_BAND1_OFFSET_BYTES >> 16) & 0xFFFF)
	add	r4, r4, r5
	movw	r5, #(SP16_FB0_BAND1_CYAN_WORD & 0xFFFF)
	movt	r5, #((SP16_FB0_BAND1_CYAN_WORD >> 16) & 0xFFFF)
	movw	r6, #SP16_FB0_BAND1_WORDS

.Lfb_loop:
	str	r5, [r4], #4
	subs	r6, r6, #1
	bne	.Lfb_loop

.Lfb_done:
	@ 7. Commit writes, load ARM Linux boot ABI registers, and jump
	dsb
	isb
	ldr	r0, [r8, #TRAMP_OFF_R0_VAL]
	ldr	r1, [r8, #TRAMP_OFF_R1_VAL]
	ldr	r2, [r8, #TRAMP_OFF_R2_VAL]
	ldr	r3, [r8, #TRAMP_OFF_ENTRY_PHYS]
	cmp	r3, #0
	beq	.Ltramp_halt
	bx	r3

.Ltramp_halt:
	wfi
	b	.Ltramp_halt

	.ltorg
	.size sp16_kexec_trampoline_start, . - sp16_kexec_trampoline_start
sp16_kexec_trampoline_end:

	.section .note.GNU-stack,"",%progbits
