/*
 * NPLL - Loadable images
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "image"

#include <errno.h>
#include <npll/imgids.h>
#include <npll/allocator.h>
#include <string.h>
#include <npll/cache.h>
#include <npll/image.h>
#include <npll/log.h>
#include <npll/lowimage.h>
#include <npll/lz4.h>
#include <npll/thread.h>
#include <npll/timer.h>
#include <npll/types.h>
#include <npll/utils.h>

_Static_assert(sizeof(struct driverImage) == IMG_DESC_SIZE, "IMG_DESC_SIZE");

extern const struct driverImage D_ImageTable[IMG_MAX];
extern u8 __imgstore_start[];
extern u8 __reloc_dest_start[];

/* how far a branch can reach, less some slack for the size of the code */
#define BRANCH_REACH 0x01f00000u

static struct threadMutex imageMutex;
/* loads by users, and by the images which call into it */
static uint refs[IMG_MAX], depRefs[IMG_MAX];
/* where it is, or (not loaded) last was */
static u8 *bases[IMG_MAX];
static const char *const imageNames[] = { IMG_NAMES };

/* the store is in the load image, which never moved: undo what the relocation did to the symbol */
static struct imgStoreHdr *imageStore(void) {
	return (struct imgStoreHdr *)(__imgstore_start - H_RelocBias);
}

static bool imageLoaded(uint id) {
	return refs[id - 1] || depRefs[id - 1];
}

static u32 imageFootprint(const struct driverImage *img) {
	/* the relocation list sits where the BSS goes, and can be the larger of the two */
	return img->imageSize + (img->relocSize > img->bssSize ? img->relocSize : img->bssSize);
}

static u32 imageSum(const u8 *p, u32 len) {
	u32 sum = 0, w;
	const u8 *end = p + len;

	/* the last word is zero-padded, the way imgpack summed it */
	for (; end - p >= 4; p += 4)
		sum += ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
	if (p < end) {
		w = 0;
		for (len = 0; p < end; p++, len++)
			w |= (u32)*p << (24 - 8 * len);
		sum += w;
	}
	return sum;
}

static bool readVarint(const u8 **p, const u8 *end, u32 *out) {
	u32 shift = 0;
	u8 b;

	*out = 0;
	do {
		if (*p >= end || shift > 28)
			return false;
		b = *(*p)++;
		*out |= (u32)(b & 0x7f) << shift;
		shift += 7;
	} while (b & 0x80);
	return true;
}

/* `moved` is how far each thing the image can refer to is from where it was linked against */
static int imageRelocate(const struct driverImage *img, u8 *dst, const u32 *moved) {
	const u8 *rp = dst + img->imageSize;
	const u8 *rend = rp + img->relocSize;
	u32 tag, count, delta, off, w, by;
	u32 *word;
	i32 disp;

	while (rp < rend) {
		tag = *rp++;
		if (IMGREL_TARGET(tag) >= IMGREL_DEP + IMG_MAX_DEPS || !readVarint(&rp, rend, &count))
			return -EIO;
		by = moved[IMGREL_TARGET(tag)];
		if (IMGREL_KIND(tag) != IMGREL_ABS32)
			by -= moved[IMGREL_SELF];

		for (off = 0; count; count--) {
			if (!readVarint(&rp, rend, &delta))
				return -EIO;
			off += delta << 2;
			if (off + 4 > img->imageSize)
				return -EIO;
			word = (u32 *)(dst + off);
			w = *word;

			if (IMGREL_KIND(tag) != IMGREL_BRANCH) {
				*word = w + by;
				continue;
			}
			disp = ((i32)(w << 6) >> 6 & ~3) + (i32)by;
			if (disp < -0x02000000 || disp >= 0x02000000)
				return -ERANGE;
			*word = (w & ~0x03fffffcu) | ((u32)disp & 0x03fffffcu);
		}
	}
	return 0;
}

/*
 * Memory for an image, within branch range of the main binary (and so below it,
 * in the same pool).  Before there's a heap, it's carved off and reserved.
 */
static u8 *imageAlloc(u32 size, bool boot) {
	uintptr_t core = (uintptr_t)__reloc_dest_start;
	bool mem2 = core >= MEM2_CACHED_BASE;
	struct memRange above;
	u8 *p;

	if (boot) {
		/* the Wii U's memory log is just below us */
		p = (u8 *)(((mem2 ? NPLL_WIIU_MEMLOG_BASE : core) - size) & ~31u);
		M_Reserve((u32)(uintptr_t)virtToPhys(p), size);
		return p;
	}

	above.start = (u32)(uintptr_t)virtToPhys(core);
	above.size = 0x40000000;
	p = M_PoolAllocAvoid(mem2 ? POOL_MEM2 : POOL_MEM1, size, 32, &above, 1);
	if (p && core - (uintptr_t)p > BRANCH_REACH) {
		free(p);
		p = NULL;
	}
	return p;
}

static int imageGet(uint id, bool boot);
static void imagePut(uint id);

static void imagePutDeps(const struct driverImage *img, uint count) {
	while (count--) {
		depRefs[img->deps[count] - 1]--;
		imagePut(img->deps[count]);
	}
}

static int imageInstall(uint id, bool boot) {
	const struct driverImage *img = &D_ImageTable[id - 1];
	const struct imgStoreHdr *hdr = imageStore();
	const u8 *store = (const u8 *)hdr;
	u32 moved[IMGREL_DEP + IMG_MAX_DEPS] = { 0 };
	u32 total = imageFootprint(img), off;
	uint i, dep;
	u8 *dst;
	int ret;

	if (!H_LowImageUsable())
		return -ESTALE;
	if (hdr->magic != IMGSTORE_MAGIC || hdr->version != IMGSTORE_VERSION || id > hdr->numImages)
		return -EINVAL;
	off = hdr->off[id - 1];
	if (!off)
		return -ENOENT;
	if (off > hdr->size || img->compressedSize > hdr->size - off)
		return -EINVAL;
	if (imageSum(store + off, img->compressedSize) != img->sum) {
		log_printf(LOG_ERROR, "image %u: checksum mismatch, image store is damaged\r\n", id);
		return -EIO;
	}

	for (i = 0; i < IMG_MAX_DEPS && (dep = img->deps[i]); i++) {
		/* (imgpack only lets an image use the ones before it, so this ends) */
		ret = dep < id ? imageGet(dep, boot) : -EINVAL;
		if (ret) {
			imagePutDeps(img, i);
			return ret;
		}
		depRefs[dep - 1]++;
		moved[IMGREL_DEP + i] = (u32)(uintptr_t)bases[dep - 1] - D_ImageTable[dep - 1].slot;
	}

	dst = imageAlloc(total, boot);
	if (!dst) {
		imagePutDeps(img, i);
		return -ENOMEM;
	}
	moved[IMGREL_SELF] = (u32)(uintptr_t)dst - img->slot;
	moved[IMGREL_CORE] = H_RelocBias;

	ret = LZ4_Decode(store + off, img->compressedSize, dst, img->imageSize + img->relocSize);
	if (ret != (int)(img->imageSize + img->relocSize)) {
		log_printf(LOG_ERROR, "image %u: decode returned %d\r\n", id, ret);
		ret = -EIO;
	}
	else
		ret = imageRelocate(img, dst, moved);
	if (ret) {
		if (!boot)
			free(dst);
		imagePutDeps(img, i);
		return ret;
	}

	/* the list sat where the BSS goes */
	memset(dst + img->imageSize, 0, total - img->imageSize);
	dcache_flush_icache_invalidate(dst, total);
	bases[id - 1] = dst;
	return 0;
}

/* make sure it's there; the caller counts its reference */
static int imageGet(uint id, bool boot) {
	int ret;
	u64 start;

	if (imageLoaded(id))
		return 0;

	start = mftb();
	ret = imageInstall(id, boot);
	if (ret)
		log_printf(LOG_ERROR, "failed to load image %s: %d\r\n", imageNames[id - 1], ret);
	else
		log_printf(LOG_VERBOSE, "loaded image %s at %08x in %u us\r\n", imageNames[id - 1],
			   (u32)(uintptr_t)bases[id - 1], T_ElapsedUsecs(start));
	return ret;
}

/* after a reference was dropped */
static void imagePut(uint id) {
	const struct driverImage *img = &D_ImageTable[id - 1];
	u8 *dst = bases[id - 1];
	uint i;

	if (imageLoaded(id))
		return;

	/* all-zero is an illegal instruction: running unloaded code ends in an exception */
	memset(dst, 0, imageFootprint(img));
	dcache_flush_icache_invalidate(dst, imageFootprint(img));
	free(dst);
	for (i = 0; i < IMG_MAX_DEPS && img->deps[i]; i++)
		;
	imagePutDeps(img, i);
}

static int imageRef(uint id, bool boot) {
	int ret;

	if (!id || id > IMG_MAX)
		return -EINVAL;

	TH_Lock(&imageMutex);
	ret = imageGet(id, boot);
	if (!ret)
		refs[id - 1]++;
	TH_Unlock(&imageMutex);
	return ret;
}

int D_ImageLoad(uint id) {
	return imageRef(id, false);
}

int D_ImageLoadBoot(uint id) {
	return imageRef(id, true);
}

void D_ImageUnload(uint id) {
	if (!id || id > IMG_MAX)
		return;

	TH_Lock(&imageMutex);
	if (refs[id - 1]) {
		refs[id - 1]--;
		imagePut(id);
	}
	TH_Unlock(&imageMutex);
}

void D_ImagePrune(bool *drop) {
	struct imgStoreHdr *hdr = imageStore();
	u8 *store = (u8 *)hdr;
	u32 end, size, i, dep;

	if (!H_LowImageUsable() || hdr->magic != IMGSTORE_MAGIC || hdr->version != IMGSTORE_VERSION)
		return;

	TH_Lock(&imageMutex);
	/* what a kept one calls into stays too; that's always an earlier one */
	for (i = hdr->numImages; i; i--) {
		for (dep = 0; !drop[i] && dep < IMG_MAX_DEPS && D_ImageTable[i - 1].deps[dep]; dep++)
			drop[D_ImageTable[i - 1].deps[dep]] = false;
	}

	/* the blocks are in id order, so everything only ever moves down */
	end = (u32)sizeof(*hdr) + hdr->numImages * (u32)sizeof(hdr->off[0]);
	for (i = 0; i < hdr->numImages; i++) {
		if (!hdr->off[i] || drop[i + 1]) {
			hdr->off[i] = 0;
			continue;
		}
		size = D_ImageTable[i].compressedSize;
		end = (end + 3) & ~3u;
		memmove(store + end, store + hdr->off[i], size);
		hdr->off[i] = end;
		end += size;
	}
	log_printf(LOG_VERBOSE, "image store: %u -> %u B\r\n", hdr->size, (end + 31) & ~31u);
	hdr->size = (end + 31) & ~31u;
	dcache_flush(store, hdr->size);
	TH_Unlock(&imageMutex);
}

bool D_ImageOverlaps(const void *addr, size_t len) {
	u32 start, physAddr = (u32)(uintptr_t)virtToPhys(addr);
	uint i;

	for (i = 0; i < sizeof(imageNames) / sizeof(imageNames[0]); i++) {
		if (!imageLoaded(i + 1))
			continue;
		start = (u32)(uintptr_t)virtToPhys(bases[i]);
		if (physAddr < start + imageFootprint(&D_ImageTable[i]) && start < physAddr + len)
			return true;
	}
	return false;
}

void (*D_ImageInit(uint id))(void) {
	const struct driverImage *img = &D_ImageTable[id - 1];

	return img->init ? (void (*)(void))(bases[id - 1] + (img->init - img->slot)) : NULL;
}

void (*D_ImageCleanup(uint id))(void) {
	const struct driverImage *img = &D_ImageTable[id - 1];

	return img->cleanup ? (void (*)(void))(bases[id - 1] + (img->cleanup - img->slot)) : NULL;
}

uint D_ImageRefs(uint id) {
	return (!id || id > IMG_MAX) ? 0 : refs[id - 1];
}

const char *D_ImageFind(u32 addr, u32 *linkAddr, bool *loaded) {
	const char *name = NULL;
	u32 off;
	uint i;

	for (i = 0; i < sizeof(imageNames) / sizeof(imageNames[0]); i++) {
		off = addr - (u32)(uintptr_t)bases[i];
		if (!bases[i] || off >= D_ImageTable[i].imageSize || (name && !imageLoaded(i + 1)))
			continue;

		name = imageNames[i];
		*linkAddr = D_ImageTable[i].slot + off;
		*loaded = imageLoaded(i + 1);
		if (*loaded)
			break;
	}
	return name;
}
