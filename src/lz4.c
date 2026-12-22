/*
 * NPLL - LZ4 block decoder
 *
 * Copyright (C) 2026 Techflash
 */

#include <string.h>
#include <npll/lz4.h>

#define LZ4_MIN_MATCH 4

/* a run length continued by 255 bytes, then a final byte < 255 */
static int readLen(const uint8_t **sp, const uint8_t *end, size_t *len) {
	const uint8_t *s = *sp;
	uint8_t b;

	do {
		if (s >= end)
			return -1;
		b = *s++;
		*len += b;
		if (*len > 0x7fffffffu)
			return -1;
	} while (b == 255);

	*sp = s;
	return 0;
}

int LZ4_Decode(const uint8_t *src, size_t srcLen, uint8_t *dst, size_t dstCap) {
	const uint8_t *s = src, *sEnd = src + srcLen;
	uint8_t *d = dst, *dEnd = dst + dstCap;
	size_t litLen, matchLen, off;
	uint8_t token;

	if (!srcLen)
		return -1;

	for (;;) {
		token = *s++;

		litLen = token >> 4;
		if (litLen == 15 && readLen(&s, sEnd, &litLen))
			return -1;
		if (litLen > (size_t)(sEnd - s) || litLen > (size_t)(dEnd - d))
			return -1;
		memcpy(d, s, litLen);
		d += litLen;
		s += litLen;

		/* the last sequence only has literals */
		if (s == sEnd)
			break;

		if (sEnd - s < 2)
			return -1;
		off = (size_t)s[0] | ((size_t)s[1] << 8);
		s += 2;
		if (!off || off > (size_t)(d - dst))
			return -1;

		matchLen = token & 15;
		if (matchLen == 15 && readLen(&s, sEnd, &matchLen))
			return -1;
		matchLen += LZ4_MIN_MATCH;
		if (matchLen > (size_t)(dEnd - d))
			return -1;

		if (off >= matchLen) {
			memcpy(d, d - off, matchLen);
			d += matchLen;
		}
		else {
			/* overlapping, it repeats what it's writing */
			while (matchLen--) {
				*d = *(d - off);
				d++;
			}
		}

		/* a sequence's literals come first, so a block can't end on a match */
		if (s == sEnd)
			return -1;
	}

	return (int)(d - dst);
}
