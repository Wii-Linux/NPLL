/*
 * NPLL - Image store format constants, shared with the build-time utilities
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _IMGFMT_H
#define _IMGFMT_H

/* how many images the descriptor table has room for, and the main binary's own extra fixups */
#define IMG_MAX       40
#define COREFIX_MAX   512
/* size of one descriptor (struct driverImage) */
#define IMG_DESC_SIZE 36
/* how many other images one image may call into */
#define IMG_MAX_DEPS  4

/*
 * The relocation list after an image's bytes is a series of groups, each a tag
 * byte, a varint count, and that many varint deltas (in words, from the start
 * of the image) to the words to patch.  The tag says what is being referred
 * to, and how.  A pointer into the image itself or elsewhere gets however far
 * that moved added; a PC-relative one to elsewhere also has the image's own
 * movement taken off.
 */
#define IMGREL_TAG(target, kind) (((target) << 2) | (kind))
#define IMGREL_TARGET(tag)       ((tag) >> 2)
#define IMGREL_KIND(tag)         ((tag) & 3)
#define IMGREL_SELF   0
#define IMGREL_CORE   1
#define IMGREL_DEP    2 /* + index into the descriptor's deps */
#define IMGREL_ABS32  0
#define IMGREL_BRANCH 1 /* the displacement field of a `b`/`bl` */
#define IMGREL_REL32  2

/* "NIMG" then the version, as the first words of the image store */
#define IMGSTORE_MAGIC   0x4e494d47u
#define IMGSTORE_VERSION 2u

#endif /* _IMGFMT_H */
