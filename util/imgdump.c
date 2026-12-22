/*
 * NPLL - Build-time utilities - imgdump
 *
 * Copyright (C) 2026 Techflash
 *
 * Does what the loader does to one image of the store, on the host: decodes
 * it and patches it for where it's loaded, then writes out the result.  The
 * main binary moves by the bias, and each image by that less SHIFT times its
 * id, so that everything an image can refer to moves differently.  Used by
 * util/verify-images.sh to compare it to the same image linked directly at
 * its runtime address.
 *
 *   imgdump store.bin desc.bin index bias-hex > image.bin
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <npll/imgfmt.h>
#include <npll/lz4.h>

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static uint8_t *slurp(const char *path) {
	FILE *f = fopen(path, "rb");
	long n;
	uint8_t *b;

	if (!f) {
		perror(path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc((size_t)n);
	if (fread(b, 1, (size_t)n, f) != (size_t)n)
		exit(1);
	fclose(f);
	return b;
}

#define SHIFT 0x10000u

static uint32_t varint(const uint8_t **p) {
	uint32_t v = 0, shift = 0;
	uint8_t b;

	do {
		b = *(*p)++;
		v |= (uint32_t)(b & 0x7f) << shift;
		shift += 7;
	} while (b & 0x80);
	return v;
}

int main(int argc, char **argv) {
	uint8_t *st, *descs, *ds, *out;
	const uint8_t *rp, *re;
	uint32_t bias, id, off, cs, isz, rsz, tag, count, addr, v, by, i;
	uint32_t moved[IMGREL_DEP + IMG_MAX_DEPS] = { 0 };
	int ret;
	uint8_t *w;

	if (argc != 5)
		return 2;
	st = slurp(argv[1]);
	descs = slurp(argv[2]);
	id = (uint32_t)atoi(argv[3]) + 1;
	ds = descs + IMG_DESC_SIZE * (size_t)(id - 1);
	bias = (uint32_t)strtoul(argv[4], NULL, 16);
	off = be32(st + 16 + 4 * (size_t)(id - 1));
	cs = be32(ds + 4);
	isz = be32(ds + 12);
	rsz = be32(ds + 16);

	moved[IMGREL_SELF] = bias - SHIFT * id;
	moved[IMGREL_CORE] = bias;
	for (i = 0; i < IMG_MAX_DEPS && ds[i]; i++)
		moved[IMGREL_DEP + i] = bias - SHIFT * ds[i];

	out = malloc(isz + rsz);
	ret = LZ4_Decode(st + off, cs, out, isz + rsz);
	if (ret != (int)(isz + rsz)) {
		fprintf(stderr, "imgdump: decode returned %d\n", ret);
		return 1;
	}

	rp = out + isz;
	re = rp + rsz;
	while (rp < re) {
		tag = *rp++;
		count = varint(&rp);
		by = moved[IMGREL_TARGET(tag)];
		if (IMGREL_KIND(tag) != IMGREL_ABS32)
			by -= moved[IMGREL_SELF];
		for (addr = 0; count; count--) {
			addr += varint(&rp) << 2;
			w = out + addr;
			v = be32(w);
			if (IMGREL_KIND(tag) == IMGREL_BRANCH)
				v = (v & ~0x03fffffcu) | ((v + by) & 0x03fffffcu);
			else
				v += by;
			w[0] = (uint8_t)(v >> 24);
			w[1] = (uint8_t)(v >> 16);
			w[2] = (uint8_t)(v >> 8);
			w[3] = (uint8_t)v;
		}
	}

	fwrite(out, 1, isz, stdout);
	return 0;
}
