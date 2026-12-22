/*
 * NPLL - Low-MEM1 load image
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _LOWIMAGE_H
#define _LOWIMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <npll/types.h>

/*
 * The image we were loaded as stays in low MEM1 for the whole run, and is
 * only ever read: MEM1 training restarts NPLL from it, and the compressed
 * image store (.imgstore) lives in it.  It is kept out of the allocator, and
 * anything which loads an executable over it must say so first.
 */

/* where the end of the load image (including the image store) is, set by entry.S */
extern u32 H_LowImageEnd;
/* how far the runtime image was moved from its link address, set by entry.S */
extern u32 H_RelocBias;

/* keep the load image out of the allocator, early in M_Init */
extern void H_LowImageReserve(void);

/*
 * An executable is about to be written to [addr, addr + len).  If that
 * touches the load image, the image store can't be trusted anymore.
 */
extern void H_LowImageClobber(const void *addr, size_t len);

/*
 * No more loading from the image store: we're on our way out.  Anything
 * that was needed is already loaded.
 */
extern void H_LowImageFreeze(void);

/* can things still be loaded from the image store? */
extern bool H_LowImageUsable(void);

#endif /* _LOWIMAGE_H */
