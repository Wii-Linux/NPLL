/*
 * NPLL - Build-time utilities - LZ4 decoder host test
 *
 * Copyright (C) 2026 Techflash
 *
 * Round trips the encoder through the decoder, and feeds the decoder
 * corrupt and truncated input while checking it stays inside its buffers.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lz4enc.h"
#include "../include/npll/lz4.h"

static uint32_t rng = 12345;
static uint32_t rnd(void) {
	rng = rng * 1664525u + 1013904223u;
	return rng >> 8;
}

static void fill(uint8_t *p, size_t n, int kind) {
	size_t i;

	for (i = 0; i < n; i++) {
		switch (kind) {
		case 0: p[i] = (uint8_t)rnd(); break;
		case 1: p[i] = 0; break;
		case 2: p[i] = (uint8_t)(i % 7); break;
		default: p[i] = (rnd() % 8) ? (uint8_t)(i / 13) : (uint8_t)rnd(); break;
		}
	}
}

int main(void) {
	static const size_t sizes[] = { 1, 2, 4, 11, 12, 13, 17, 100, 255, 256, 4096, 70000, 300000 };
	size_t si, n, cn, i, k;
	int kind, ret, fails = 0, corrupt = 0;
	uint8_t *in, *comp, *out, *guard;

	for (si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
		n = sizes[si];
		for (kind = 0; kind < 4; kind++) {
			in = malloc(n);
			comp = malloc(lz4encBound(n));
			out = malloc(n + 64);
			fill(in, n, kind);
			cn = lz4enc(in, n, comp);

			memset(out, 0xa5, n + 64);
			ret = LZ4_Decode(comp, cn, out, n);
			if (ret != (int)n || memcmp(in, out, n)) {
				printf("FAIL round trip n=%zu kind=%d ret=%d\n", n, kind, ret);
				fails++;
			}
			/* exact fit works, one byte short doesn't */
			if (n > 1 && LZ4_Decode(comp, cn, out, n - 1) >= 0) {
				printf("FAIL short dst accepted n=%zu kind=%d\n", n, kind);
				fails++;
			}

			/* corrupt: decode into a buffer with a guard, never touch the guard */
			guard = malloc(n + 64);
			for (k = 0; k < 300; k++) {
				uint8_t *c = malloc(cn);

				memcpy(c, comp, cn);
				if (k % 3 == 0)
					c[rnd() % cn] ^= (uint8_t)(1 + rnd() % 255);
				else if (k % 3 == 1)
					c[rnd() % cn] = 0xff; /* run lengths off the end */
				memset(guard, 0x5a, n + 64);
				ret = LZ4_Decode(c, k % 3 == 2 ? rnd() % (cn + 1) : cn, guard, n);
				for (i = n; i < n + 64; i++)
					if (guard[i] != 0x5a) {
						printf("FAIL guard clobbered n=%zu kind=%d k=%zu\n", n, kind, k);
						fails++;
						break;
					}
				if (ret < 0)
					corrupt++;
				free(c);
			}
			free(guard);
			free(in);
			free(comp);
			free(out);
		}
	}

	printf("%s: %d failures (%d rejected inputs)\n", fails ? "FAIL" : "PASS", fails, corrupt);
	return fails != 0;
}
