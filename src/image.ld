/*
 * linkerscript for a loadable image (see util/imgpack.c)
 *
 * Linked at __slot, resolving the main binary's symbols from build/gen/core_syms.ld.
 * The resident parts of the objects (anything marked RESIDENT, the driver
 * struct) belong to the main binary, they only have to resolve here.
 */

INCLUDE build/gen/core_syms.ld
/* the images this one is allowed to use, linked before it */
INCLUDE build/gen/img_syms.ld
ENTRY(__image_start)

SECTIONS {
	. = __slot;
	__image_start = .;

	.text : {
		*(.text .text.*)
		. = ALIGN(4);
	}

	.rodata : {
		*(.rodata .rodata.*)
		*(.sdata2 .sdata2.*)
		. = ALIGN(4);
	}

	.data : {
		*(.data .data.*)
		*(.sdata .sdata.*)
		. = ALIGN(4);
	}

	/* shared by the object's resident half and the image, so it's in both links */
	.got2 : {
		*(.got2)
		. = ALIGN(4);
	}

	__image_end = .;

	/* IMAGE_ENTRY: for imgpack, not part of the image */
	.imgentry (INFO) : {
		KEEP(*(.imgentry))
	}

	.bss : {
		*(.bss .bss.*)
		*(.sbss .sbss.*)
		*(COMMON)
		. = ALIGN(4);
	}

	__image_bss_end = .;

	/* the other half, resolved and then thrown away */
	.resident_halves 0x0 (NOLOAD) : {
		*(.resident .resident.*)
		*(.drivers)
	}

	/DISCARD/ : {
		*(.comment)
		*(.note*)
		*(.eh_frame)
		*(.fixup)
	}
}
