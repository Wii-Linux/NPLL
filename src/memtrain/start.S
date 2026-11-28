/*
 * NPLL - MEM1 suspend training - entry point, context save and resume entry
 *
 * Copyright (C) 2026 Techflash
 */

#define __ASSEMBLY__
#include <npll/cpu.h>

.section .start, "ax"
.global _start
_start:
	# called with translation on, from NPLL: take our own stack and clear BSS
	mfmsr %r0
	rlwinm %r0, %r0, 0, 17, 15	# EE off
	rlwinm %r0, %r0, 0, 20, 18	# ME off
	mtmsr %r0
	isync

	lis %r1, __stack_top@h
	ori %r1, %r1, __stack_top@l
	addi %r1, %r1, -16
	li %r0, 0
	stw %r0, 0(%r1)

	lis %r3, __bss_start@h
	ori %r3, %r3, __bss_start@l
	lis %r4, __bss_end@h
	ori %r4, %r4, __bss_end@l
1:
	cmplw %r3, %r4
	bge 2f
	stw %r0, 0(%r3)
	addi %r3, %r3, 4
	b 1b
2:
	bl trainMain
3:
	b 3b

# memtrainJump(entry): into NPLL's load image, which turns translation off itself
.global memtrainJump
memtrainJump:
	sync
	isync
	mtlr %r3
	blr

.text

/* struct cpuCtx */
#define CTX_LR   84
#define CTX_CR   88
#define CTX_MSR  92
#define CTX_HID0 96
#define CTX_HID2 100
#define CTX_HID4 104
#define CTX_SPRG 108   /* 4 words */
#define CTX_SR   124   /* 16 words */
#define CTX_BAT  188   /* 32 words: IBAT0-3, DBAT0-3, IBAT4-7, DBAT4-7 (U, L pairs) */

.macro SAVE_SPR reg, off
	mfspr %r0, \reg
	stw %r0, \off(%r3)
.endm

.macro LOAD_SPR reg, off
	lwz %r0, \off(%r3)
	mtspr \reg, %r0
.endm

# int CPU_SaveContext(struct cpuCtx *ctx)
.global CPU_SaveContext
CPU_SaveContext:
	stw %r1, 0(%r3)
	stw %r2, 4(%r3)
	stmw %r13, 8(%r3)
	mflr %r0
	stw %r0, CTX_LR(%r3)
	mfcr %r0
	stw %r0, CTX_CR(%r3)
	mfmsr %r0
	stw %r0, CTX_MSR(%r3)
	SAVE_SPR HID0, CTX_HID0
	SAVE_SPR HID2, CTX_HID2
	SAVE_SPR HID4, CTX_HID4
	SAVE_SPR SPRG0, CTX_SPRG+0
	SAVE_SPR SPRG1, CTX_SPRG+4
	SAVE_SPR SPRG2, CTX_SPRG+8
	SAVE_SPR SPRG3, CTX_SPRG+12

	mfsr %r0, 0
	stw %r0, CTX_SR+0(%r3)
	mfsr %r0, 1
	stw %r0, CTX_SR+4(%r3)
	mfsr %r0, 2
	stw %r0, CTX_SR+8(%r3)
	mfsr %r0, 3
	stw %r0, CTX_SR+12(%r3)
	mfsr %r0, 4
	stw %r0, CTX_SR+16(%r3)
	mfsr %r0, 5
	stw %r0, CTX_SR+20(%r3)
	mfsr %r0, 6
	stw %r0, CTX_SR+24(%r3)
	mfsr %r0, 7
	stw %r0, CTX_SR+28(%r3)
	mfsr %r0, 8
	stw %r0, CTX_SR+32(%r3)
	mfsr %r0, 9
	stw %r0, CTX_SR+36(%r3)
	mfsr %r0, 10
	stw %r0, CTX_SR+40(%r3)
	mfsr %r0, 11
	stw %r0, CTX_SR+44(%r3)
	mfsr %r0, 12
	stw %r0, CTX_SR+48(%r3)
	mfsr %r0, 13
	stw %r0, CTX_SR+52(%r3)
	mfsr %r0, 14
	stw %r0, CTX_SR+56(%r3)
	mfsr %r0, 15
	stw %r0, CTX_SR+60(%r3)

	SAVE_SPR IBAT0U, CTX_BAT+0
	SAVE_SPR IBAT0L, CTX_BAT+4
	SAVE_SPR IBAT1U, CTX_BAT+8
	SAVE_SPR IBAT1L, CTX_BAT+12
	SAVE_SPR IBAT2U, CTX_BAT+16
	SAVE_SPR IBAT2L, CTX_BAT+20
	SAVE_SPR IBAT3U, CTX_BAT+24
	SAVE_SPR IBAT3L, CTX_BAT+28
	SAVE_SPR DBAT0U, CTX_BAT+32
	SAVE_SPR DBAT0L, CTX_BAT+36
	SAVE_SPR DBAT1U, CTX_BAT+40
	SAVE_SPR DBAT1L, CTX_BAT+44
	SAVE_SPR DBAT2U, CTX_BAT+48
	SAVE_SPR DBAT2L, CTX_BAT+52
	SAVE_SPR DBAT3U, CTX_BAT+56
	SAVE_SPR DBAT3L, CTX_BAT+60
	SAVE_SPR IBAT4U, CTX_BAT+64
	SAVE_SPR IBAT4L, CTX_BAT+68
	SAVE_SPR IBAT5U, CTX_BAT+72
	SAVE_SPR IBAT5L, CTX_BAT+76
	SAVE_SPR IBAT6U, CTX_BAT+80
	SAVE_SPR IBAT6L, CTX_BAT+84
	SAVE_SPR IBAT7U, CTX_BAT+88
	SAVE_SPR IBAT7L, CTX_BAT+92
	SAVE_SPR DBAT4U, CTX_BAT+96
	SAVE_SPR DBAT4L, CTX_BAT+100
	SAVE_SPR DBAT5U, CTX_BAT+104
	SAVE_SPR DBAT5L, CTX_BAT+108
	SAVE_SPR DBAT6U, CTX_BAT+112
	SAVE_SPR DBAT6L, CTX_BAT+116
	SAVE_SPR DBAT7U, CTX_BAT+120
	SAVE_SPR DBAT7L, CTX_BAT+124
	li %r3, 0
	blr

.balign 4
.global cpuCtxPhysSlot
cpuCtxPhysSlot:
	.long 0

# resume vector given to MINI
.global CPU_ResumeEntry
CPU_ResumeEntry:
	li %r0, 0
	mtmsr %r0
	isync

	# physical address of the saved context
	bcl 20, 31, 1f
1:
	mflr %r3
	addi %r3, %r3, cpuCtxPhysSlot-1b
	clrlwi %r3, %r3, 2
	lwz %r3, 0(%r3)

	# caches: off, invalidate, then back as they were
	lwz %r4, CTX_HID0(%r3)
	rlwinm %r5, %r4, 0, 18, 15        # clear ICE|DCE
	mtspr HID0, %r5
	sync
	isync
	ori %r6, %r5, (HID0_ICFI | HID0_DCFI)
	mtspr HID0, %r6
	sync
	isync
	mtspr HID0, %r4
	sync
	isync

	# HID4 first: HID4[SBE] makes BATs 4-7 usable
	LOAD_SPR HID2, CTX_HID2
	isync
	LOAD_SPR HID4, CTX_HID4
	sync
	isync

	lwz %r0, CTX_SR+0(%r3)
	mtsr 0, %r0
	lwz %r0, CTX_SR+4(%r3)
	mtsr 1, %r0
	lwz %r0, CTX_SR+8(%r3)
	mtsr 2, %r0
	lwz %r0, CTX_SR+12(%r3)
	mtsr 3, %r0
	lwz %r0, CTX_SR+16(%r3)
	mtsr 4, %r0
	lwz %r0, CTX_SR+20(%r3)
	mtsr 5, %r0
	lwz %r0, CTX_SR+24(%r3)
	mtsr 6, %r0
	lwz %r0, CTX_SR+28(%r3)
	mtsr 7, %r0
	lwz %r0, CTX_SR+32(%r3)
	mtsr 8, %r0
	lwz %r0, CTX_SR+36(%r3)
	mtsr 9, %r0
	lwz %r0, CTX_SR+40(%r3)
	mtsr 10, %r0
	lwz %r0, CTX_SR+44(%r3)
	mtsr 11, %r0
	lwz %r0, CTX_SR+48(%r3)
	mtsr 12, %r0
	lwz %r0, CTX_SR+52(%r3)
	mtsr 13, %r0
	lwz %r0, CTX_SR+56(%r3)
	mtsr 14, %r0
	lwz %r0, CTX_SR+60(%r3)
	mtsr 15, %r0

	LOAD_SPR IBAT0U, CTX_BAT+0
	LOAD_SPR IBAT0L, CTX_BAT+4
	LOAD_SPR IBAT1U, CTX_BAT+8
	LOAD_SPR IBAT1L, CTX_BAT+12
	LOAD_SPR IBAT2U, CTX_BAT+16
	LOAD_SPR IBAT2L, CTX_BAT+20
	LOAD_SPR IBAT3U, CTX_BAT+24
	LOAD_SPR IBAT3L, CTX_BAT+28
	LOAD_SPR DBAT0U, CTX_BAT+32
	LOAD_SPR DBAT0L, CTX_BAT+36
	LOAD_SPR DBAT1U, CTX_BAT+40
	LOAD_SPR DBAT1L, CTX_BAT+44
	LOAD_SPR DBAT2U, CTX_BAT+48
	LOAD_SPR DBAT2L, CTX_BAT+52
	LOAD_SPR DBAT3U, CTX_BAT+56
	LOAD_SPR DBAT3L, CTX_BAT+60
	LOAD_SPR IBAT4U, CTX_BAT+64
	LOAD_SPR IBAT4L, CTX_BAT+68
	LOAD_SPR IBAT5U, CTX_BAT+72
	LOAD_SPR IBAT5L, CTX_BAT+76
	LOAD_SPR IBAT6U, CTX_BAT+80
	LOAD_SPR IBAT6L, CTX_BAT+84
	LOAD_SPR IBAT7U, CTX_BAT+88
	LOAD_SPR IBAT7L, CTX_BAT+92
	LOAD_SPR DBAT4U, CTX_BAT+96
	LOAD_SPR DBAT4L, CTX_BAT+100
	LOAD_SPR DBAT5U, CTX_BAT+104
	LOAD_SPR DBAT5L, CTX_BAT+108
	LOAD_SPR DBAT6U, CTX_BAT+112
	LOAD_SPR DBAT6L, CTX_BAT+116
	LOAD_SPR DBAT7U, CTX_BAT+120
	LOAD_SPR DBAT7L, CTX_BAT+124
	isync

	LOAD_SPR SPRG0, CTX_SPRG+0
	LOAD_SPR SPRG1, CTX_SPRG+4
	LOAD_SPR SPRG2, CTX_SPRG+8
	LOAD_SPR SPRG3, CTX_SPRG+12

	# back to the saved translation state, effectively returning from CPU_SaveContext
	lwz %r0, CTX_LR(%r3)
	mtsrr0 %r0
	lwz %r0, CTX_MSR(%r3)
	mtsrr1 %r0
	lwz %r0, CTX_CR(%r3)
	mtcr %r0
	lwz %r1, 0(%r3)
	lwz %r2, 4(%r3)
	lmw %r13, 8(%r3)
	li %r3, 1
	rfi

.section .note.GNU-stack
_note:
