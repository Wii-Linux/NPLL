/*
 * NPLL - Build-time utilities - LZ4 block encoder
 *
 * Copyright (C) 2026 Techflash
 *
 * Hash-chain matcher with an optimal parse.  Emits a standard LZ4 block.
 */

#ifndef _LZ4ENC_H
#define _LZ4ENC_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define LZ4ENC_HASH_BITS 16
#define LZ4ENC_MAX_OFFSET 65535
/* the format keeps these at the end of a block as literals */
#define LZ4ENC_LAST_LITERALS 5
#define LZ4ENC_MF_LIMIT 12

static inline size_t lz4encBound(size_t n) {
	return n + n / 255 + 16;
}

static inline uint32_t lz4encRead32(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static inline uint8_t *lz4encLen(uint8_t *o, size_t len) {
	while (len >= 255) {
		*o++ = 255;
		len -= 255;
	}
	*o++ = (uint8_t)len;
	return o;
}

/* how far back along a hash chain to look for a longer match */
#define LZ4ENC_MAX_TRIES 4096
/* a match this long is taken as-is for what it covers, rather than searching inside it */
#define LZ4ENC_LONG_MATCH 1024

static inline uint32_t lz4encHash(const uint8_t *p) {
	return (lz4encRead32(p) * 2654435761u) >> (32 - LZ4ENC_HASH_BITS);
}

/* one sequence: literals, then a match unless this ends the block (matchLen == 0) */
static inline uint8_t *lz4encSeq(uint8_t *op, const uint8_t *lit, size_t litLen, size_t offset, size_t matchLen) {
	uint8_t *token = op++;

	if (litLen >= 15) {
		*token = 15 << 4;
		op = lz4encLen(op, litLen - 15);
	}
	else
		*token = (uint8_t)(litLen << 4);
	memcpy(op, lit, litLen);
	op += litLen;
	if (!matchLen)
		return op;

	*op++ = (uint8_t)offset;
	*op++ = (uint8_t)(offset >> 8);
	if (matchLen - 4 >= 15) {
		*token |= 15;
		op = lz4encLen(op, matchLen - 4 - 15);
	}
	else
		*token |= (uint8_t)(matchLen - 4);
	return op;
}

/*
 * dst must hold lz4encBound(n) bytes, returns the compressed size.
 *
 * This only runs at build time and the decoder doesn't care how hard we tried,
 * so: find the longest match at every position, then pick the cheapest path
 * through them from the end.
 */
static inline size_t lz4enc(const uint8_t *src, size_t n, uint8_t *dst) {
	uint32_t *head = malloc(sizeof(uint32_t) << LZ4ENC_HASH_BITS);
	uint32_t *prev = malloc(sizeof(uint32_t) * (n + 1));
	uint32_t *len = calloc(n + 1, sizeof(uint32_t)), *off = malloc(sizeof(uint32_t) * (n + 1));
	uint32_t *cost = malloc(sizeof(uint32_t) * (n + 1)), *pick = calloc(n + 1, sizeof(uint32_t));
	size_t i, l, best, anchor = 0, mfLimit = n > LZ4ENC_MF_LIMIT ? n - LZ4ENC_MF_LIMIT : 0;
	uint8_t *op = dst;
	uint32_t ref, tries, h, c;

	memset(head, 0xff, sizeof(uint32_t) << LZ4ENC_HASH_BITS);

	for (i = 0; i < mfLimit; i++) {
		h = lz4encHash(src + i);
		best = 3;
		tries = 0;
		/* (long runs would otherwise be quadratic) */
		if (i && len[i - 1] > LZ4ENC_LONG_MATCH) {
			len[i] = len[i - 1] - 1;
			off[i] = off[i - 1];
			tries = LZ4ENC_MAX_TRIES;
		}
		for (ref = head[h]; ref != 0xffffffffu && i - ref <= LZ4ENC_MAX_OFFSET && tries < LZ4ENC_MAX_TRIES; ref = prev[ref], tries++) {
			for (l = 0; i + l < n - LZ4ENC_LAST_LITERALS && src[ref + l] == src[i + l]; l++)
				;
			if (l > best) {
				best = l;
				len[i] = (uint32_t)l;
				off[i] = (uint32_t)(i - ref);
			}
		}
		prev[i] = head[h];
		head[h] = (uint32_t)i;
	}

	/* cost in bytes of encoding from i onwards; a literal is 1, a match its token and offset */
	cost[n] = 0;
	for (i = n; i-- > 0; ) {
		cost[i] = cost[i + 1] + 1;
		for (l = 4; l <= len[i]; l++) {
			/* very long matches are only worth taking whole */
			if (l > 64)
				l = len[i];
			c = 3 + (l >= 19 ? (uint32_t)(l - 19) / 255 + 1 : 0) + cost[i + l];
			if (c < cost[i]) {
				cost[i] = c;
				pick[i] = (uint32_t)l;
			}
		}
	}

	for (i = 0; i < n; ) {
		if (!pick[i]) {
			i++;
			continue;
		}
		op = lz4encSeq(op, src + anchor, i - anchor, off[i], pick[i]);
		i += pick[i];
		anchor = i;
	}
	op = lz4encSeq(op, src + anchor, n - anchor, 0, 0);

	free(head);
	free(prev);
	free(len);
	free(off);
	free(cost);
	free(pick);
	return (size_t)(op - dst);
}

#endif /* _LZ4ENC_H */
