/*
 * NPLL - MEM1 suspend training - payload
 *
 * Copyright (C) 2026 Techflash
 */
OUTPUT_FORMAT("elf32-powerpc", "elf32-powerpc", "elf32-powerpc");
OUTPUT_ARCH(powerpc:common);
ENTRY(_start);

MEMORY {
	/* keep in sync with MEMTRAIN_BASE / MEMTRAIN_SIZE in memtrain.h */
	MEM2 (rwx): ORIGIN = 0x90100000, LENGTH = 0x00600000
}

SECTIONS
{
	.text : {
		__payload_start = .;
		KEEP(*(.start))
		*(.text*)
		. = ALIGN(32);
	} > MEM2
	.rodata : { *(.rodata*) *(.sdata2*) . = ALIGN(32); } > MEM2
	.data : { *(.data*) *(.sdata*) *(.got*) . = ALIGN(32); } > MEM2
	.bss (NOLOAD) : {
		__bss_start = .;
		*(.sbss*) *(.dynsbss) *(.bss*) *(COMMON)
		. = ALIGN(32);
		__bss_end = .;
		. = . + 0x10000;
		__stack_top = .;
		__payload_end = .;
	} > MEM2
	/DISCARD/ : { *(.eh_frame*) *(.note*) }
}
