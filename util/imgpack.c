/*
 * NPLL - Build-time utilities - imgpack
 *
 * Copyright (C) 2026 Techflash
 *
 * Packs images (ELF files linked at their slot address, with their
 * relocations kept in, ld -q) into NPLL's image store: one LZ4 block each,
 * decoding to the image bytes followed by a list of the words in them
 * that need patching for where it was loaded (see npll/imgfmt.h).  Also writes the descriptor table for the main
 * binary.  See include/npll/image.h.
 *
 *   imgpack -o store.bin -d desc.bin image.elf ...
 *   imgpack --corefix main.elf -o corefix.bin
 *
 * The second form lists the pointers in the main binary that the bootstrap's
 * .fixup walk doesn't know about: those of the parts of objects which stay in
 * it, but were built for an image (without a .fixup).  A count, then the
 * linked address of each, padded to COREFIX_MAX entries.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "lz4enc.h"
#include "../include/npll/imgfmt.h"

#define SHT_PROGBITS 1
#define SHT_RELA     4
#define SHT_NOBITS   8
#define SHT_SYMTAB   2
#define SHF_ALLOC    2
#define SHN_ABS      0xfff1
#define SHN_UNDEF    0
#define R_PPC_ADDR32 1
#define R_PPC_REL24  10
#define R_PPC_REL14  11
#define R_PPC_PLTREL24 18
#define R_PPC_LOCAL24PC 23
#define R_PPC_REL32  26
#define R_PPC_NONE   0

struct sect {
	uint32_t type, flags, addr, off, size, link, info, align;
	const char *name;
};

struct elf {
	const char *path;
	uint8_t *data;
	size_t len;
	uint32_t shoff, shnum, shentsize, shstrndx;
	struct sect *sects;
};

static uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void putBe32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void die(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));
#include <stdarg.h>
#include <stdbool.h>
static void die(const char *fmt, ...) {
	va_list va;

	fprintf(stderr, "imgpack: ");
	va_start(va, fmt);
	vfprintf(stderr, fmt, va);
	va_end(va);
	fputc('\n', stderr);
	exit(1);
}

static uint8_t *slurp(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long n;

	if (!f)
		die("%s: %s", path, strerror(errno));
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)n + 1);
	if (fread(buf, 1, (size_t)n, f) != (size_t)n)
		die("%s: short read", path);
	fclose(f);
	*len = (size_t)n;
	return buf;
}

static void loadElf(struct elf *e, const char *path) {
	uint32_t i;
	const uint8_t *sh, *strsh;
	const char *strtab;

	e->path = path;
	e->data = slurp(path, &e->len);
	if (e->len < 52 || memcmp(e->data, "\177ELF\1\2", 6)) /* ELF32, big-endian */
		die("%s: not a 32-bit big-endian ELF", path);
	if (be16(e->data + 16) != 2)
		die("%s: not an executable (link the image, don't pass an object)", path);
	e->shoff = be32(e->data + 32);
	e->shentsize = be16(e->data + 46);
	e->shnum = be16(e->data + 48);
	e->shstrndx = be16(e->data + 50);
	if (!e->shoff || e->shoff + (size_t)e->shnum * e->shentsize > e->len)
		die("%s: bad section headers", path);

	e->sects = calloc(e->shnum, sizeof(*e->sects));
	strsh = e->data + e->shoff + (size_t)e->shstrndx * e->shentsize;
	strtab = (const char *)e->data + be32(strsh + 16);
	for (i = 0; i < e->shnum; i++) {
		sh = e->data + e->shoff + (size_t)i * e->shentsize;
		e->sects[i].name = strtab + be32(sh);
		e->sects[i].type = be32(sh + 4);
		e->sects[i].flags = be32(sh + 8);
		e->sects[i].addr = be32(sh + 12);
		e->sects[i].off = be32(sh + 16);
		e->sects[i].size = be32(sh + 20);
		e->sects[i].link = be32(sh + 24);
		e->sects[i].info = be32(sh + 28);
		e->sects[i].align = be32(sh + 32);
	}
}

static uint32_t findSymbol(const struct elf *e, const char *name) {
	uint32_t i, j, n;
	const uint8_t *sym;
	const char *strtab;

	for (i = 0; i < e->shnum; i++) {
		if (e->sects[i].type != SHT_SYMTAB)
			continue;
		strtab = (const char *)e->data + e->sects[e->sects[i].link].off;
		n = e->sects[i].size / 16;
		for (j = 0; j < n; j++) {
			sym = e->data + e->sects[i].off + (size_t)j * 16;
			if (!strcmp(strtab + be32(sym), name) && be16(sym + 14) != SHN_UNDEF)
				return be32(sym + 4);
		}
	}
	die("%s: no symbol %s", e->path, name);
}

/* the two pointers IMAGE_ENTRY put there: init, and cleanup or 0 */
static void findEntry(const struct elf *e, uint32_t *init, uint32_t *cleanup) {
	uint32_t i;

	for (i = 0; i < e->shnum; i++) {
		if (strcmp(e->sects[i].name, ".imgentry"))
			continue;
		if (e->sects[i].size != 8)
			die("%s: more than one IMAGE_ENTRY", e->path);
		*init = be32(e->data + e->sects[i].off);
		*cleanup = be32(e->data + e->sects[i].off + 4);
		return;
	}
	die("%s: no IMAGE_ENTRY", e->path);
}

static int cmpU64(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return x < y ? -1 : x > y;
}

static size_t putVarint(uint8_t *p, uint32_t v) {
	size_t n = 0;

	while (v >= 0x80) {
		p[n++] = (uint8_t)(v | 0x80);
		v >>= 7;
	}
	p[n++] = (uint8_t)v;
	return n;
}

/* where the images packed so far are linked: later ones may call into them */
static struct {
	uint32_t start, end;
} packed[IMG_MAX];

/* what a reference to `addr` from the image at [base, bssEnd) is to */
static uint32_t refTarget(const struct elf *e, uint32_t addr, uint32_t base, uint32_t bssEnd,
			  size_t numImages, uint8_t *deps, uint32_t *numDeps) {
	uint32_t j, d;

	if (addr >= base && addr <= bssEnd)
		return IMGREL_SELF;
	for (j = 0; j < numImages; j++) {
		if (addr < packed[j].start || addr >= packed[j].end)
			continue;
		for (d = 0; d < *numDeps; d++)
			if (deps[d] == j + 1)
				return IMGREL_DEP + d;
		if (*numDeps == IMG_MAX_DEPS)
			die("%s: calls into more than %d images", e->path, IMG_MAX_DEPS);
		deps[*numDeps] = (uint8_t)(j + 1);
		return IMGREL_DEP + (*numDeps)++;
	}
	if (addr >= (numImages ? packed[0].start : base))
		die("%s: refers to %08x, which isn't in the main binary or an image before it", e->path, addr);
	return IMGREL_CORE;
}

static void writeFile(const char *path, const uint8_t *buf, size_t len) {
	FILE *f = fopen(path, "wb");

	if (!f || fwrite(buf, 1, len, f) != len || fclose(f))
		die("%s: %s", path, strerror(errno));
}

/*
 * What the images' halves of split objects are linked as, in the main
 * binary's link, is an address near zero: nothing in the main binary may
 * use one, it would silently end up pointing at whatever is there.
 */
static bool inOtherHalf(const struct elf *e, const struct sect *rela, uint32_t symIdx) {
	const uint8_t *sym = e->data + e->sects[rela->link].off + (size_t)symIdx * 16;
	uint16_t shndx = be16(sym + 14);

	if (!symIdx || shndx == SHN_UNDEF || shndx >= 0xff00 || be32(sym + 4) >= 0x80000000u)
		return false;
	return e->sects[shndx].flags & SHF_ALLOC;
}

static void checkNotInImage(const struct elf *e, const struct sect *rela, uint32_t symIdx, uint32_t where) {
	const struct sect *symtab = &e->sects[rela->link];
	const uint8_t *sym = e->data + symtab->off + (size_t)symIdx * 16;
	uint16_t shndx = be16(sym + 14);
	const char *strtab = (const char *)e->data + e->sects[symtab->link].off;

	if (!inOtherHalf(e, rela, symIdx))
		return;
	die("%s: refers to %s (at %08x), which is only in the other half of a split object",
	    e->path, be32(sym) ? strtab + be32(sym) : e->sects[shndx].name, where);
}

/*
 * .got2 has both halves' entries, so the above can't look at it as a whole.
 * Instead, follow what the code in this link loads out of it (the main binary's
 * resident code, or an image's): the usual
 * `bcl; mflr r30; lwz rN, d(r30); add r30, rN, r30` prologue, then every
 * `lwz rD, off(r30)`.  What it gets this way has to be in the same link: a
 * literal the resident code uses has to be resident, and a resident object an
 * image uses can't be static.
 */
static void checkGot2(const struct elf *e, const char *codeName) {
	const struct sect *code = NULL, *got2 = NULL, *rela = NULL;
	uint32_t i, j, n, w, addr, lr = 0, r30 = 0, val = 0, rn = 32, entry;
	bool haveLr = false, haveGot = false;
	int32_t d;

	for (i = 0; i < e->shnum; i++) {
		if (!strcmp(e->sects[i].name, codeName))
			code = &e->sects[i];
		else if (!strcmp(e->sects[i].name, ".got2") && e->sects[i].type == SHT_PROGBITS)
			got2 = &e->sects[i];
		else if (!strcmp(e->sects[i].name, ".rela.got2"))
			rela = &e->sects[i];
	}
	if (!code || !got2 || !rela || code->type != SHT_PROGBITS)
		return;

	for (i = 0; i < code->size; i += 4) {
		w = be32(e->data + code->off + i);
		addr = code->addr + i;
		d = (int16_t)(w & 0xffff);
		if (w == 0x429f0005u) { /* bcl 20,31,.+4 */
			lr = addr + 4;
			haveLr = true;
			haveGot = false;
		}
		else if ((w & 0xffff0000u) == 0x94210000u) /* stwu r1: somebody else's prologue */
			haveLr = haveGot = false;
		else if (haveLr && !haveGot && (w & 0xfc1f0000u) == 0x801e0000u) { /* lwz rn, d(r30) */
			entry = lr + (uint32_t)d;
			if (entry >= code->addr && entry + 4 <= code->addr + code->size) {
				val = be32(e->data + code->off + (entry - code->addr));
				rn = (w >> 21) & 31;
			}
		}
		else if (haveLr && !haveGot && rn < 32 &&
		         (w == (0x7fc0f214u | (rn << 16)) || w == (0x7fde0214u | (rn << 11)))) { /* add r30 */
			r30 = lr + val;
			haveGot = true;
			rn = 32;
		}
		else if (haveGot && (w & 0xfc1f0000u) == 0x801e0000u) { /* lwz rD, off(r30) */
			entry = r30 + (uint32_t)d;
			if (entry < got2->addr || entry >= got2->addr + got2->size)
				continue;
			n = rela->size / 12;
			for (j = 0; j < n; j++) {
				const uint8_t *r = e->data + rela->off + (size_t)j * 12;

				if (be32(r) == entry)
					checkNotInImage(e, rela, be32(r + 4) >> 8, addr);
			}
		}
	}
}

static int corefix(const char *elfPath, const char *outPath) {
	struct elf e;
	uint32_t i, j, n, count = 0, *fix, nFix, srcStart, srcEnd;
	uint32_t *list = malloc(sizeof(uint32_t) * 65536);
	uint8_t *out;

	loadElf(&e, elfPath);
	checkGot2(&e, ".resident");
	srcStart = findSymbol(&e, "__reloc_source_start") & 0x7fffffffu;
	srcEnd = findSymbol(&e, "__reloc_source_end") & 0x7fffffffu;

	/* what .fixup already covers */
	fix = NULL;
	nFix = 0;
	for (i = 0; i < e.shnum; i++) {
		if (strcmp(e.sects[i].name, ".fixup"))
			continue;
		nFix = e.sects[i].size / 4;
		fix = malloc(nFix * sizeof(*fix) + 4);
		for (j = 0; j < nFix; j++)
			fix[j] = be32(e.data + e.sects[i].off + (size_t)j * 4);
	}

	for (i = 0; i < e.shnum; i++) {
		struct sect *s = &e.sects[i], *target;
		const uint8_t *r;
		uint32_t where, k;
		bool covered;

		if (s->type != SHT_RELA)
			continue;
		target = &e.sects[s->info];
		/* .got2 is added to wholesale, and .fixup is the list itself */
		if (!(target->flags & SHF_ALLOC) || target->type != SHT_PROGBITS || !strcmp(target->name, ".got2") || !strcmp(target->name, ".fixup"))
			continue;
		if ((target->addr & 0x7fffffffu) < srcStart || (target->addr & 0x7fffffffu) >= srcEnd)
			continue;
		n = s->size / 12;
		for (j = 0; j < n; j++) {
			r = e.data + s->off + (size_t)j * 12;
			where = be32(r);
			checkNotInImage(&e, s, be32(r + 4) >> 8, where);
			if ((be32(r + 4) & 0xff) != R_PPC_ADDR32)
				continue;
			covered = false;
			for (k = 0; k < nFix; k++)
				if (fix[k] == where) {
					covered = true;
					break;
				}
			if (covered)
				continue;
			if (count >= COREFIX_MAX)
				die("%s: more than %d pointers need the extra fixup list", e.path, COREFIX_MAX);
			list[count++] = where;
		}
	}

	out = calloc(1, 4 + COREFIX_MAX * 4);
	putBe32(out, count);
	for (i = 0; i < count; i++)
		putBe32(out + 4 + (size_t)i * 4, list[i]);
	writeFile(outPath, out, 4 + COREFIX_MAX * 4);
	printf("imgpack: %s: %u extra fixups\n", e.path, count);
	return 0;
}

int main(int argc, char **argv) {
	const char *storePath = NULL, *descPath = NULL;
	uint8_t *store, *desc;
	size_t storeCap = 0, storeLen, numImages = 0;
	int a;
	FILE *f;

	if (argc == 5 && !strcmp(argv[1], "--corefix") && !strcmp(argv[3], "-o"))
		return corefix(argv[2], argv[4]);

	for (a = 1; a < argc && argv[a][0] == '-'; a += 2) {
		if (!strcmp(argv[a], "-o") && a + 1 < argc)
			storePath = argv[a + 1];
		else if (!strcmp(argv[a], "-d") && a + 1 < argc)
			descPath = argv[a + 1];
		else
			die("usage: imgpack -o store.bin -d desc.bin image.elf ...");
	}
	if (!storePath || !descPath)
		die("usage: imgpack -o store.bin -d desc.bin image.elf ...");

	storeCap = 1 << 20;
	if (a >= argc)
		numImages = 0;
	store = calloc(1, storeCap);
	desc = calloc(IMG_MAX, IMG_DESC_SIZE);
	if (argc - a > IMG_MAX)
		die("too many images (%d max)", IMG_MAX);

	/* the header, then where each image's block is */
	storeLen = sizeof(uint32_t) * (4 + (size_t)(argc - a));

	for (; a < argc; a++) {
		struct elf e;
		uint32_t i, base, end, bssEnd, nRel = 0, relCap = 4096, prev, init, cleanup, sum = 0, imageSize, relocSize, bssSize;
		uint32_t numDeps = 0, group;
		uint8_t deps[IMG_MAX_DEPS] = { 0 };
		/* (tag << 32) | address */
		uint64_t *rel = malloc(relCap * sizeof(*rel));
		uint8_t *payload, *comp, *rp;
		size_t compSize, off, k;
		uint8_t *d;

		loadElf(&e, argv[a]);
		checkGot2(&e, ".text");

		/*
		 * The image is whatever the link script put between __image_start and
		 * __image_end (file-backed), and __image_end..__image_bss_end (BSS).
		 * Other allocated sections (the NOLOAD stand-ins for what lives in
		 * the main binary) aren't part of it.
		 */
		base = findSymbol(&e, "__image_start");
		end = findSymbol(&e, "__image_end");
		bssEnd = findSymbol(&e, "__image_bss_end");
		if (end <= base || bssEnd < end || (base & 3) || (end & 3))
			die("%s: bad __image_start/__image_end/__image_bss_end (%08x %08x %08x)", e.path, base, end, bssEnd);
		imageSize = end - base;
		bssSize = bssEnd - end;

		for (i = 0; i < e.shnum; i++) {
			struct sect *s = &e.sects[i];

			if (s->type != SHT_PROGBITS || !(s->flags & SHF_ALLOC) || !s->size || s->addr < base || s->addr >= end)
				continue;
			if (s->off + s->size > e.len || s->addr + s->size > end)
				die("%s: section %s runs off the file or the image", e.path, s->name);
		}

		payload = calloc(1, imageSize + 1);
		for (i = 0; i < e.shnum; i++) {
			struct sect *s = &e.sects[i];

			if (s->type == SHT_PROGBITS && (s->flags & SHF_ALLOC) && s->size && s->addr >= base && s->addr < end)
				memcpy(payload + (s->addr - base), e.data + s->off, s->size);
		}

		/* everything which depends on where the image, or what it refers to, ends up */
		for (i = 0; i < e.shnum; i++) {
			struct sect *s = &e.sects[i], *target;
			uint32_t n, j, type, where, symIdx, to, what, kind;
			const uint8_t *r, *sym;

			if (s->type != SHT_RELA)
				continue;
			target = &e.sects[s->info];
			if (!(target->flags & SHF_ALLOC) || target->addr < base || target->addr >= end)
				continue;
			if (target->align > 32)
				die("%s: %s wants more alignment than loading gives it", e.path, target->name);
			n = s->size / 12;
			for (j = 0; j < n; j++) {
				r = e.data + s->off + (size_t)j * 12;
				where = be32(r);
				type = be32(r + 4) & 0xff;
				symIdx = be32(r + 4) >> 8;
				if (type == R_PPC_NONE)
					continue;
				/*
				 * The shared .got2 has the other half's entries too, unused here (what
				 * the code loads out of it is checkGot2's job).  Nothing else may refer
				 * over there: a call would end up near address zero.
				 */
				if (inOtherHalf(&e, s, symIdx)) {
					if (!strcmp(target->name, ".got2"))
						continue;
					checkNotInImage(&e, s, symIdx, where);
				}
				if (where < base || where + 4 > end || (where & 3))
					die("%s: %s: relocation at %08x is outside the image or unaligned", e.path, target->name, where);
				sym = e.data + e.sects[s->link].off + (size_t)symIdx * 16;

				if (type == R_PPC_ADDR32)
					kind = IMGREL_ABS32;
				else if (type == R_PPC_REL24 || type == R_PPC_PLTREL24 || type == R_PPC_LOCAL24PC || type == R_PPC_REL14)
					kind = IMGREL_BRANCH;
				else if (type == R_PPC_REL32)
					kind = IMGREL_REL32;
				else
					die("%s: %s+%x: relocation type %u can't be applied at load time (build with -mrelocatable-lib -msdata=none)",
					    e.path, target->name, where - target->addr, type);

				/* weak and never defined: stays as it is */
				if (be16(sym + 14) == SHN_UNDEF && !be32(sym + 4))
					continue;
				/* by symbol: with the addend it can point anywhere (.got2 + 0x8000, say) */
				to = be32(sym + 4);

				what = refTarget(&e, to, base, bssEnd, numImages, deps, &numDeps);
				/* relative and within the image: moves with it */
				if (what == IMGREL_SELF && kind != IMGREL_ABS32)
					continue;
				if (type == R_PPC_REL14)
					die("%s: %s: conditional branch out of the image at %08x", e.path, target->name, where);
				if (nRel == relCap) {
					relCap *= 2;
					rel = realloc(rel, relCap * sizeof(*rel));
				}
				rel[nRel++] = ((uint64_t)IMGREL_TAG(what, kind) << 32) | where;
			}
		}
		qsort(rel, nRel, sizeof(*rel), cmpU64);
		for (i = 0, group = 0; i < nRel; i++)
			if (!i || rel[i] != rel[i - 1])
				rel[group++] = rel[i];
		nRel = group;

		/* a group per tag, delta-coded in words, 7 bits per byte, high bit = more follows */
		rp = malloc((size_t)nRel * 11 + 1);
		relocSize = 0;
		for (i = 0; i < nRel; i = group) {
			for (group = i; group < nRel && rel[group] >> 32 == rel[i] >> 32; group++)
				;
			rp[relocSize++] = (uint8_t)(rel[i] >> 32);
			relocSize += (uint32_t)putVarint(rp + relocSize, group - i);
			for (prev = base; i < group; i++) {
				relocSize += (uint32_t)putVarint(rp + relocSize, ((uint32_t)rel[i] - prev) >> 2);
				prev = (uint32_t)rel[i];
			}
		}
		payload = realloc(payload, imageSize + relocSize + 1);
		memcpy(payload + imageSize, rp, relocSize);

		findEntry(&e, &init, &cleanup);

		comp = malloc(lz4encBound(imageSize + relocSize));
		compSize = lz4enc(payload, imageSize + relocSize, comp);

		off = (storeLen + 3) & ~(size_t)3;
		if (off + compSize + 4 > storeCap)
			die("image store too large");
		memcpy(store + off, comp, compSize);
		for (k = 0; k < (compSize + 3) / 4; k++) {
			uint8_t w[4] = { 0 };

			memcpy(w, comp + k * 4, compSize - k * 4 < 4 ? compSize - k * 4 : 4);
			sum += be32(w);
		}

		d = desc + numImages * IMG_DESC_SIZE;
		putBe32(store + sizeof(uint32_t) * (4 + numImages), (uint32_t)off);
		packed[numImages].start = base;
		packed[numImages].end = bssEnd;
		memcpy(d + 0, deps, sizeof(deps));
		putBe32(d + 4, (uint32_t)compSize);
		putBe32(d + 8, sum);
		putBe32(d + 12, imageSize);
		putBe32(d + 16, relocSize);
		putBe32(d + 20, bssSize);
		putBe32(d + 24, base);
		putBe32(d + 28, init);
		putBe32(d + 32, cleanup);

		printf("imgpack: %s: image %u, relocs %u (%u B), bss %u -> %zu B (store offset %zu)\n",
		       e.path, imageSize, nRel, relocSize, bssSize, compSize, off);

		storeLen = off + compSize;
		numImages++;
		free(rel);
		free(rp);
		free(payload);
		free(comp);
	}

	storeLen = (storeLen + 31) & ~(size_t)31;
	putBe32(store + 0, IMGSTORE_MAGIC);
	putBe32(store + 4, IMGSTORE_VERSION);
	putBe32(store + 8, (uint32_t)numImages);
	putBe32(store + 12, (uint32_t)storeLen);

	f = fopen(storePath, "wb");
	if (!f || fwrite(store, 1, storeLen, f) != storeLen || fclose(f))
		die("%s: %s", storePath, strerror(errno));
	f = fopen(descPath, "wb");
	if (!f || fwrite(desc, IMG_DESC_SIZE, IMG_MAX, f) != IMG_MAX || fclose(f))
		die("%s: %s", descPath, strerror(errno));
	return 0;
}
