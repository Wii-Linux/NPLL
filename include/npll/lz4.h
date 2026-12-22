/*
 * NPLL - LZ4 block decoder
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _LZ4_H
#define _LZ4_H

#include <stddef.h>
#include <stdint.h>

/*
 * Decode one LZ4 block (no frame) from src into dst.  Neither buffer is ever
 * accessed out of bounds, whatever src holds.  Returns the decoded size, or
 * a negative value if src is malformed or doesn't fit in dstCap.
 */
extern int LZ4_Decode(const uint8_t *src, size_t srcLen, uint8_t *dst, size_t dstCap);

#endif /* _LZ4_H */
