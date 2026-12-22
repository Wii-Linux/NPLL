/*
 * NPLL - Image store and its tables, as produced by util/imgpack
 *
 * Copyright (C) 2026 Techflash
 */

/* extra fixups for the main binary, applied by the bootstrap; inside the relocated image */
.section .corefix, "a"
.balign 4
.global __corefix_start
__corefix_start:
.incbin "build/corefix.bin"

/* what's in the store and where its images link; stays uncompressed */
.section .rodata.D_ImageTable, "a"
.balign 4
.global D_ImageTable
D_ImageTable:
.incbin "build/imgdesc.bin"

/* the images; linked outside the relocated image, only ever read */
.section .imgstore, "a"
.balign 32
.incbin "build/imgstore.bin"

#ifdef EMBEDDED_CONFIG
/* the built-in npll.cfg, parsed in place */
.section .data.C_EmbeddedConfig, "aw"
.global C_EmbeddedConfig
C_EmbeddedConfig:
.incbin "build/gen/embedded.cfg"
.byte 0
#endif

.section .note.GNU-stack
