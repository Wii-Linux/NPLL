/*
 * NPLL - Loadable image descriptors
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _IMAGE_H
#define _IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <npll/imgfmt.h>
#include <npll/types.h>

/*
 * An image's entry points, exactly one of these in its source (cleanupFn may be
 * NULL).  imgpack reads it out of the image's link; the main binary drops it.
 */
#define IMAGE_ENTRY(initFn, cleanupFn) \
	static void (*const imageEntry[2])(void) __attribute__((used, section(".imgentry"))) = { initFn, cleanupFn }

/*
 * A compressed image in the image store, as written by util/imgpack.  This
 * table stays uncompressed in the main binary, the images themselves don't.
 *
 * What the store holds for each image is one LZ4 block, which decodes to:
 *   [imageSize bytes][relocation list, relocSize bytes]
 * The image is allocated wherever there's room when it's loaded, its BSS
 * after it, and the list (see npll/imgfmt.h) says what to patch for that.
 *
 * Fields are big-endian already, matching the target.
 */
struct driverImage {
	/* the images this one calls into, loaded along with it: ids, 0 ends the list */
	u8 deps[IMG_MAX_DEPS];
	u32 compressedSize;
	/* sum of the compressed block's bytes as big-endian words, zero-padded */
	u32 sum;
	u32 imageSize;
	u32 relocSize;
	u32 bssSize;
	/* link-time address of the image's first byte; only an identity, it never runs there */
	u32 slot;
	/* link-time addresses of the driver's init and cleanup, or 0 */
	u32 init;
	u32 cleanup;
};

/*
 * Load an image, ready to run.  Reference counted: the first load allocates,
 * decompresses, relocates, and zeroes the BSS; the last unload wipes and frees.
 * Returns 0, or a negative errno (no memory, image store no longer usable or
 * corrupt, ...).
 */
extern int D_ImageLoad(uint id);
/* for the console's own image, which is needed before there's a heap */
extern int D_ImageLoadBoot(uint id);
extern void D_ImageUnload(uint id);
/* how many loads of it are outstanding, not counting other images which need it */
extern uint D_ImageRefs(uint id);
/*
 * Which image a code address belongs to, preferring a loaded one over one which
 * used to be there, for crash reports: `linkAddr` is what to look up in the
 * image's ELF.  NULL if it's not in any.
 */
extern const char *D_ImageFind(u32 addr, u32 *linkAddr, bool *loaded);
/* where the image's (runtime) init and cleanup are, NULL if it has none; only valid while loaded */
extern void (*D_ImageInit(uint id))(void);
extern void (*D_ImageCleanup(uint id))(void);

/*
 * Permanently drop the images marked (by id) from the store, to free its memory.
 * Those which a kept one calls into are unmarked and kept.  The offsets move
 * with the blocks, so a restart from the load image still works.
 */
extern void D_ImagePrune(bool *drop);
/* is a loaded image in [addr, addr + len)?  Executables can't be loaded over one */
extern bool D_ImageOverlaps(const void *addr, size_t len);

/*
 * The store header, followed by each image's offset from the start of the store
 * (0 if it was dropped) and then the (4-byte aligned) compressed blocks.
 */
struct imgStoreHdr {
	u32 magic;
	u32 version;
	u32 numImages;
	u32 size;
	u32 off[];
};

#endif /* _IMAGE_H */
