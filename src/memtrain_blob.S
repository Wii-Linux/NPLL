/*
 * NPLL - MEM1 suspend training - payload blob
 *
 * Copyright (C) 2026 Techflash
 */

.section .rodata.memtrain, "a"
.balign 32
.global __memtrain_bin_start, __memtrain_bin_end
__memtrain_bin_start:
	.incbin "build/memtrain/payload.bin"
__memtrain_bin_end:

.section .note.GNU-stack
