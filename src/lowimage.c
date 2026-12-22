/*
 * NPLL - Low-MEM1 load image
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "lowimage"

#include <npll/allocator.h>
#include <npll/image.h>
#include <npll/log.h>
#include <npll/lowimage.h>
#include <npll/resident.h>
#include <npll/utils.h>

extern u32 __lowimage_start, __reloc_source_end, __imgstore_start;

RESIDENT u32 H_LowImageEnd;
RESIDENT u32 H_RelocBias;
RESIDENT static bool clobbered;
RESIDENT static bool frozen;

/*
 * Physical address of one of the load image's linker symbols.  Our own code
 * is relocatable, so what it gets for a symbol is moved by the bias along
 * with the rest of the image, but the load image never moved.
 */
RESIDENT static inline u32 physOf(const void *p) {
	return (u32)(uintptr_t)virtToPhys((uintptr_t)p - H_RelocBias);
}

/* for something the caller already has as a real address */
RESIDENT static inline u32 physOfReal(const void *p) {
	return (u32)(uintptr_t)virtToPhys(p);
}

/* the image store can have been pruned since the link */
RESIDENT static inline u32 storeEnd(void) {
	const struct imgStoreHdr *hdr = (const struct imgStoreHdr *)((uintptr_t)&__imgstore_start - H_RelocBias);

	return physOf(&__imgstore_start) + hdr->size;
}

RESIDENT void H_LowImageReserve(void) {
	u32 start = physOf(&__lowimage_start);
	u32 imgStart = physOf(&__imgstore_start);
	u32 imgEnd = storeEnd();

	/* the runtime image is copied out of [start, source end), the image store follows everything */
	M_Reserve(start, physOf(&__reloc_source_end) - start);
	if (imgEnd > imgStart)
		M_Reserve(imgStart, imgEnd - imgStart);
}

RESIDENT void H_LowImageClobber(const void *addr, size_t len) {
	u32 start = physOfReal(addr), end = start + (u32)len;

	if (clobbered || !len)
		return;

	/* the whole image, not just the store: restarting from it needs all of it */
	if (start < storeEnd() && end > physOf(&__lowimage_start)) {
		clobbered = true;
		log_printf(LOG_INFO, "executable load at %08x-%08x overwrites the load image, no more image loading\r\n", start, end);
	}
}

RESIDENT void H_LowImageFreeze(void) {
	frozen = true;
}

RESIDENT bool H_LowImageUsable(void) {
	return !clobbered && !frozen;
}
