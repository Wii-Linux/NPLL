/*
 * NPLL - Wii U File System (WFS), read-only
 *
 * Copyright (C) 2026 Techflash
 *
 * The WFS on-disk format handling is based on wfslib by koolkdev,
 * Copyright (C) 2017-2026 koolkdev, licensed under the MIT license.
 */

#define MODULE "wfs"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/endian.h>
#include <npll/fs.h>
#include <npll/hollywood/aes.h>
#include <npll/hollywood/otp.h>
#include <npll/hollywood/seeprom.h>
#include <npll/hollywood/sha1.h>
#include <npll/log.h>
#include <npll/partition.h>
#include <npll/scfm.h>
#include <npll/types.h>
#include <npll/utils.h>

#define WFS_VERSION                 0x01010800u
#define WFS_PHYSICAL_LOG2            12u
#define WFS_LOGICAL_LOG2             13u
#define WFS_PHYSICAL_SIZE            (1u << WFS_PHYSICAL_LOG2)
#define WFS_LOGICAL_SIZE             (1u << WFS_LOGICAL_LOG2)
#define WFS_MAX_BLOCK_SIZE           (1u << 19) /* 8 logical blocks * 8 large blocks */
#define WFS_HASH_SIZE                20u
#define WFS_MAX_FILES                16
#define WFS_MAX_ENTRY_SIZE           1024u
#define WFS_MAX_PATH                 512u
#define WFS_MAX_TREE_DEPTH           128u

#define WFS_METADATA_DIRECTORY_LEAF  0x20000000u
#define WFS_ENTRY_UNENCRYPTED        0x02000000u
#define WFS_ENTRY_LINK               0x04000000u
#define WFS_ENTRY_AREA_BASIC         0x10000000u
#define WFS_ENTRY_AREA_REGULAR       0x20000000u
#define WFS_ENTRY_QUOTA              0x40000000u
#define WFS_ENTRY_DIRECTORY          0x80000000u

enum wfsDeviceType {
	WFS_DEVICE_MLC = 0x136a,
	WFS_DEVICE_USB = 0x16a2
};

enum wfsFileLayout {
	WFS_LAYOUT_INLINE = 0,
	WFS_LAYOUT_BLOCKS = 1,
	WFS_LAYOUT_LARGE_BLOCKS = 2,
	WFS_LAYOUT_CLUSTERS = 3,
	WFS_LAYOUT_CLUSTER_METADATA = 4
};

struct wfsMetadataHeader {
	u32 flags;
	u8 hash[WFS_HASH_SIZE];
} __attribute__((packed));

struct wfsEntry {
	u32 flags;
	u32 sizeOnDisk;
	u32 ctime;
	u32 mtime;
	u32 unknown;
	u32 fileSize;
	u32 directoryBlock;
	u32 owner;
	u32 group;
	u32 mode;
	u8 metadataLog2Size;
	u8 sizeCategory;
	u8 filenameLength;
	u8 caseBitmap;
} __attribute__((packed));

struct wfsDeviceHeader {
	u32 iv;
	u32 version;
	u16 deviceType;
	u16 pad;
	struct wfsEntry rootQuota;
	u32 transactionsBlock;
	u32 transactionsBlocks;
	u32 unknown[2];
} __attribute__((packed));

struct wfsAreaHeader {
	u32 iv;
	u32 blocksCount;
	u32 rootDirectoryBlock;
	u32 shadowDirectory1;
	u32 shadowDirectory2;
	u8 depth;
	u8 blockSizeLog2;
	u8 largeBlockSizeLog2;
	u8 clusterBlockSizeLog2;
	u8 areaType;
	u8 zero;
	u16 remainderBlocks;
	u8 fragments[8 * 8];
	u32 fragmentsLog2BlockSize;
} __attribute__((packed));

struct wfsDirectoryTreeHeader {
	u16 root;
	u16 recordsCount;
} __attribute__((packed));

struct wfsDirectoryNodeHeader {
	u8 prefixLength;
	u8 keysCount;
} __attribute__((packed));

struct wfsDataBlockMetadata {
	u32 blockNumber;
	u8 hash[WFS_HASH_SIZE];
} __attribute__((packed));

struct wfsClusterMetadata {
	u32 blockNumber;
	u8 hash[8][WFS_HASH_SIZE];
} __attribute__((packed));

struct wfsArea {
	u32 physicalBlock;
	u32 blocksCount;
	u32 iv;
	u8 blockLog2;
};

struct wfsFd {
	bool open;
	struct wfsArea area;
	u32 metadataBlock;
	u16 metadataOffset;
	u32 size;
	u32 sizeOnDisk;
	u32 pos;
};

/* what's needed to read blocks, so that probing needn't disturb what's mounted */
struct wfsVolume {
	struct partition *part;
	struct wfsArea rootArea;
	u32 deviceIv;
	u32 sectors;
	u32 key[4];
	/* Extra 64 bytes hold SHA-1 padding. */
	u8 *buf;
	u8 shaDigest[WFS_HASH_SIZE] ALIGN(4);
	u8 savedHash[WFS_HASH_SIZE];
};

struct wfsState {
	struct wfsVolume vol;
	struct wfsFd files[WFS_MAX_FILES];
};

RESIDENT struct wfsState wfsState;

static u32 wfsPow2Ceil(u32 value) {
	u32 out = 1;
	if (!value)
		return 1;
	while (out < value && out < WFS_MAX_ENTRY_SIZE)
		out <<= 1;
	return out < value ? 0 : out;
}

static bool wfsRange(u32 offset, u32 size, u32 limit) {
	return offset <= limit && size <= limit - offset;
}

/* WFS always hashes sector-aligned (and therefore 64-byte-aligned) data. */
RESIDENT static int wfsHash(struct wfsVolume *vol, u8 *data, u32 len, u8 *inBlockHash, u8 digest[WFS_HASH_SIZE]) {
	u8 *pad;
	u64 bits;
	int ret;

	if (!data || !digest || !len || (len & 63))
		return -EINVAL;
	if (inBlockHash) {
		memcpy(vol->savedHash, inBlockHash, sizeof(vol->savedHash));
		memset(inBlockHash, 0xff, sizeof(vol->savedHash));
	}

	pad = data + len;
	pad[0] = 0x80;
	memset(pad + 1, 0, 55);
	bits = (u64)len << 3;
	*(u64 *)(pad + 56) = npll_cpu_to_be64(bits);
	ret = H_SHA1Process(data, (u32 *)digest, len + 64);

	if (inBlockHash)
		memcpy(inBlockHash, vol->savedHash, sizeof(vol->savedHash));
	return ret;
}

RESIDENT static bool wfsCheckHash(struct wfsVolume *vol, u8 *data, u32 len, u8 *inBlockHash, const u8 expected[WFS_HASH_SIZE]) {
	if (wfsHash(vol, data, len, inBlockHash, vol->shaDigest))
		return false;
	return !memcmp(vol->shaDigest, expected, WFS_HASH_SIZE);
}

RESIDENT u32 wfsPhysicalBlock(const struct wfsArea *area, u32 areaBlock) {
	return area->physicalBlock + (areaBlock << (area->blockLog2 - WFS_PHYSICAL_LOG2));
}

RESIDENT static bool wfsAreaBlockValid(const struct wfsArea *area, u32 areaBlock, u32 blocks) {
	return areaBlock <= area->blocksCount && blocks <= area->blocksCount - areaBlock;
}

RESIDENT int wfsReadBlock(struct wfsVolume *vol, const struct wfsArea *area, u32 areaBlock, u8 blockLog2, u32 len, bool encrypted, const u8 expectedHash[WFS_HASH_SIZE], bool metadata) {
	u32 physical, capacity, iv[4];
	ssize_t ret;

	if (!vol->buf) {
		log_puts(LOG_ERROR, "wfsReadBlock: !vol->buf");
		return -EINVAL;
	}

	if (blockLog2 < WFS_PHYSICAL_LOG2 || blockLog2 > 19) {
		log_printf(LOG_ERROR, "wfsReadBlock: blockLog2 (%u) invalid\r\n", blockLog2);
		return -EINVAL;
	}

	capacity = 1u << blockLog2;
	if (!len || len > capacity || (len & (vol->part->bdev->blockSize - 1)) || capacity > WFS_MAX_BLOCK_SIZE) {
		log_printf(LOG_ERROR, "wfsReadBlock: len (%u) and capacity (%u) invalid\r\n", len, capacity);
		return -ERANGE;
	}
	if (!wfsAreaBlockValid(area, areaBlock, 1u << (blockLog2 - area->blockLog2))) {
		log_printf(LOG_ERROR, "wfsReadBlock: !wfsAreaBlockValid()\r\n");
		return -ERANGE;
	}

	physical = wfsPhysicalBlock(area, areaBlock);
	/*
	 * Read through the SCFM overlay so recent-but-unflushed writes (cached on
	 * the SLC) are seen. SCFM indexes whole-device sectors, so use the
	 * device-absolute offset. With no overlay installed this is a plain read.
	 */
	ret = S_SCFMReadMLC(vol->part->bdev, vol->buf,
		vol->part->offset + (u64)physical * WFS_PHYSICAL_SIZE, len);
	if (ret != (ssize_t)len) {
		log_printf(LOG_ERROR, "wfsReadBlock: read failed: %d\r\n", (int)ret);
		return -EIO;
	}

	if (encrypted) {
		iv[0] = len;
		/*
		 * wfslib's CalcIV adds the block's offset from the area start in
		 * device sector units.
		 */
		iv[1] = (area->iv ^ vol->deviceIv) +
			((physical - area->physicalBlock) * (WFS_PHYSICAL_SIZE / vol->part->bdev->blockSize));
		iv[2] = vol->sectors;
		iv[3] = vol->part->bdev->blockSize;
		ret = H_AESDecrypt(vol->buf, vol->buf, iv, vol->key, len);
		if (ret) {
			log_printf(LOG_ERROR, "wfsReadBlock: H_AESDecrypt failed: %zd\r\n", ret);
			return -EIO;
		}
	}

	if (metadata) {
		struct wfsMetadataHeader *header = (struct wfsMetadataHeader *)vol->buf;
		if (!wfsCheckHash(vol, vol->buf, len, header->hash, header->hash)) {
			log_puts(LOG_ERROR, "wfsReadBlock: wfsCheckHash failed on metadata");
			return -EIO;
		}
	}
	else if (expectedHash && !wfsCheckHash(vol, vol->buf, len, NULL, expectedHash)) {
		log_puts(LOG_ERROR, "wfsReadBlock: wfsCheckHash failed on data");
		return -EIO;
	}

	return 0;
}

static int wfsLoadMetadata(const struct wfsArea *area, u32 areaBlock, u8 blockLog2) {
	return wfsReadBlock(&wfsState.vol, area, areaBlock, blockLog2, 1u << blockLog2, true, NULL, true);
}

/*
 * Every block's IV includes the device sector count from when it was formatted,
 * which needn't match the size of what it's on now.  CBC only XORs the IV into
 * the first 16 bytes, and the count lands within the root block's own hash, so
 * it can be recovered by comparing that with the hash of the rest of the block.
 */
RESIDENT static bool wfsValidateRoot(struct wfsVolume *vol) {
	struct wfsMetadataHeader *header;
	struct wfsDeviceHeader *device;
	struct wfsAreaHeader *area;
	struct wfsArea root = { .physicalBlock = 0,
		.blocksCount = (u32)(vol->part->bdev->size >> WFS_PHYSICAL_LOG2),
		.iv = 0, .blockLog2 = WFS_PHYSICAL_LOG2 };
	u8 blockLog2 = WFS_PHYSICAL_LOG2;

	header = (struct wfsMetadataHeader *)vol->buf;
	device = (struct wfsDeviceHeader *)(vol->buf + sizeof(*header));
	area = (struct wfsAreaHeader *)((u8 *)device + sizeof(*device));
	vol->sectors = 0;

	/* everything past the first 16 bytes is readable without the count */
	if (wfsReadBlock(vol, &root, 0, blockLog2, 1u << blockLog2, true, NULL, false))
		return false;
	if (device->version != WFS_VERSION) {
		log_printf(LOG_VERBOSE, "wfsValidateRoot: no WFS, or wrong key (version 0x%08x)\r\n", device->version);
		return false;
	}
	if (!(device->rootQuota.flags & WFS_ENTRY_AREA_BASIC) && (device->rootQuota.flags & WFS_ENTRY_AREA_REGULAR)) {
		blockLog2 = WFS_LOGICAL_LOG2;
		if (wfsReadBlock(vol, &root, 0, blockLog2, 1u << blockLog2, true, NULL, false))
			return false;
	}

	if (wfsHash(vol, vol->buf, 1u << blockLog2, header->hash, vol->shaDigest))
		return false;
	if (memcmp(header->hash, vol->shaDigest, 4) ||
		memcmp(header->hash + 8, vol->shaDigest + 8, WFS_HASH_SIZE - 8)) {
		log_puts(LOG_ERROR, "wfsValidateRoot: root block hash mismatch");
		return false;
	}
	vol->sectors = *(u32 *)(vol->buf + 8) ^ *(u32 *)(vol->shaDigest + 4);

	/*
	 * deviceType is informational: the known constants are not confirmed to
	 * be exhaustive, and a correct hash + version already proves this is a
	 * valid WFS image decrypted with the right key. Just note unexpected ones.
	 */
	if (device->deviceType != WFS_DEVICE_MLC && device->deviceType != WFS_DEVICE_USB)
		log_printf(LOG_WARNING, "wfsValidateRoot: unrecognized type 0x%04x (continuing)\r\n", device->deviceType);
	if (area->blockSizeLog2 != WFS_PHYSICAL_LOG2 && area->blockSizeLog2 != WFS_LOGICAL_LOG2) {
		log_printf(LOG_ERROR, "wfsValidateRoot: unsupported blockSizeLog2: 0x%04x\r\n", area->blockSizeLog2);
		return false;
	}
	if (area->blocksCount == 0) {
		log_puts(LOG_ERROR, "wfsValidateRoot: blocksCount is 0");
		return false;
	}

	vol->deviceIv = device->iv;
	vol->rootArea.physicalBlock = 0;
	vol->rootArea.blocksCount = area->blocksCount;
	vol->rootArea.iv = area->iv;
	vol->rootArea.blockLog2 = area->blockSizeLog2;
	return true;
}

static int wfsLoadArea(const struct wfsArea *parent, u32 areaBlock, u8 blockLog2, struct wfsArea *out) {
	struct wfsAreaHeader *header;
	int ret;

	ret = wfsLoadMetadata(parent, areaBlock, blockLog2);
	if (ret)
		return ret;
	header = (struct wfsAreaHeader *)(wfsState.vol.buf + sizeof(struct wfsMetadataHeader));
	if ((header->blockSizeLog2 != WFS_PHYSICAL_LOG2 && header->blockSizeLog2 != WFS_LOGICAL_LOG2) ||
		!header->blocksCount)
		return -EIO;
	out->physicalBlock = wfsPhysicalBlock(parent, areaBlock);
	out->blocksCount = header->blocksCount;
	out->iv = header->iv;
	out->blockLog2 = header->blockSizeLog2;
	return 0;
}

static u32 wfsNodeSize(const struct wfsDirectoryNodeHeader *node, bool parent) {
	u32 size;
	bool hasLeaf;

	hasLeaf = node->keysCount && *((const u8 *)node + sizeof(*node) + node->prefixLength) == 0;
	size = sizeof(*node) + node->prefixLength + (u32)node->keysCount * 3;
	if (parent && hasLeaf)
		size += 2;
	return wfsPow2Ceil(size);
}

static int wfsTreeFind(const u8 *block, u32 blockSize, const char *key, bool parent, u32 *value) {
	const struct wfsDirectoryTreeHeader *tree;
	u32 nodeOff, pos = 0, steps = 0;

	if (blockSize < sizeof(struct wfsMetadataHeader) + 36)
		return -EIO;
	tree = (const struct wfsDirectoryTreeHeader *)(block + sizeof(struct wfsMetadataHeader) + 32);
	nodeOff = tree->root;
	if (!tree->recordsCount)
		return -ENOENT;
	while (++steps <= WFS_MAX_TREE_DEPTH) {
		const struct wfsDirectoryNodeHeader *node;
		const u8 *keys, *values;
		u32 nodeSize, i;
		bool hasLeaf;

		if (!wfsRange(nodeOff, sizeof(*node), blockSize))
			return -EIO;
		node = (const struct wfsDirectoryNodeHeader *)(block + nodeOff);
		nodeSize = wfsNodeSize(node, parent);
		if (!node->keysCount || !nodeSize || !wfsRange(nodeOff, nodeSize, blockSize))
			return -EIO;
		keys = (const u8 *)node + sizeof(*node) + node->prefixLength;
		hasLeaf = keys[0] == 0;
		for (i = 0; i < node->prefixLength; i++) {
			if (!key[pos] || (u8)key[pos] != *((const u8 *)node + sizeof(*node) + i))
				return -ENOENT;
			pos++;
		}
		values = (const u8 *)node + nodeSize - 2 - ((parent && hasLeaf) ? 2 : 0);
		if (!key[pos]) {
			if (!hasLeaf)
				return -ENOENT;
			if (parent)
				*value = *(const u32 *)values;
			else
				*value = *(const u16 *)values;
			return 0;
		}
		for (i = hasLeaf ? 1 : 0; i < node->keysCount; i++) {
			if (keys[i] == (u8)key[pos]) {
				nodeOff = *(const u16 *)(values - (i * 2));
				pos++;
				break;
			}
		}
		if (i == node->keysCount)
			return -ENOENT;
	}
	return -ELOOP;
}

/*
 * A directory-map parent tree maps split-point strings to leaf-block numbers.
 * Unlike a leaf tree, lookup selects the lexicographically greatest split
 * point not greater than the requested name.
 */
static int wfsParentWalk(const u8 *block, u32 blockSize, u32 nodeOff, const char *target,
			 char key[WFS_MAX_PATH], u32 keyLen, char best[WFS_MAX_PATH],
			 u32 *bestValue, bool *found, u32 depth) {
	const struct wfsDirectoryNodeHeader *node;
	const u8 *keys, *values;
	u32 nodeSize, i;
	bool hasLeaf;

	if (depth >= WFS_MAX_TREE_DEPTH || !wfsRange(nodeOff, sizeof(*node), blockSize))
		return -EIO;
	node = (const struct wfsDirectoryNodeHeader *)(block + nodeOff);
	nodeSize = wfsNodeSize(node, true);
	if (!nodeSize || !node->keysCount || keyLen + node->prefixLength >= WFS_MAX_PATH ||
		!wfsRange(nodeOff, nodeSize, blockSize))
		return -EIO;
	memcpy(key + keyLen, (const u8 *)node + sizeof(*node), node->prefixLength);
	keyLen += node->prefixLength;
	key[keyLen] = '\0';
	keys = (const u8 *)node + sizeof(*node) + node->prefixLength;
	hasLeaf = keys[0] == 0;
	values = (const u8 *)node + nodeSize - 4;
	if (hasLeaf && strcmp(key, target) <= 0 && (!*found || strcmp(key, best) > 0)) {
		strcpy(best, key);
		*bestValue = *(const u32 *)values;
		*found = true;
	}
	values = (const u8 *)node + nodeSize - 2 - (hasLeaf ? 2 : 0);
	for (i = hasLeaf ? 1 : 0; i < node->keysCount; i++) {
		u32 child = *(const u16 *)(values - i * 2);
		int ret;
		if (keyLen + 1 >= WFS_MAX_PATH)
			return -EIO;
		key[keyLen] = (char)keys[i];
		key[keyLen + 1] = '\0';
		ret = wfsParentWalk(block, blockSize, child, target, key, keyLen + 1,
			best, bestValue, found, depth + 1);
		if (ret)
			return ret;
	}
	return 0;
}

static int wfsParentFind(const u8 *block, u32 blockSize, const char *target, u32 *value) {
	const struct wfsDirectoryTreeHeader *tree;
	char key[WFS_MAX_PATH], best[WFS_MAX_PATH];
	bool found = false;
	int ret;

	if (blockSize < sizeof(struct wfsMetadataHeader) + 36)
		return -EIO;
	tree = (const struct wfsDirectoryTreeHeader *)(block + sizeof(struct wfsMetadataHeader) + 32);
	if (!tree->recordsCount)
		return -ENOENT;
	key[0] = '\0';
	best[0] = '\0';
	ret = wfsParentWalk(block, blockSize, tree->root, target, key, 0,
		best, value, &found, 0);
	if (ret)
		return ret;
	return found ? 0 : -ENOENT;
}

static int wfsFindEntry(const struct wfsArea *area, u32 directoryBlock, const char *name,
			 struct wfsEntry *entry, u32 *metadataBlock, u16 *metadataOffset) {
	u32 childBlock, offset;
	int ret;

	ret = wfsLoadMetadata(area, directoryBlock, area->blockLog2);
	if (ret)
		return ret;
	if (((struct wfsMetadataHeader *)wfsState.vol.buf)->flags & WFS_METADATA_DIRECTORY_LEAF) {
		ret = wfsTreeFind(wfsState.vol.buf, 1u << area->blockLog2, name, false, &offset);
		if (ret)
			return ret;
		childBlock = directoryBlock;
	}
	else {
		ret = wfsParentFind(wfsState.vol.buf, 1u << area->blockLog2, name, &childBlock);
		if (ret)
			return ret;
		ret = wfsLoadMetadata(area, childBlock, area->blockLog2);
		if (ret)
			return ret;
		if (!(((struct wfsMetadataHeader *)wfsState.vol.buf)->flags & WFS_METADATA_DIRECTORY_LEAF))
			return -EIO;
		ret = wfsTreeFind(wfsState.vol.buf, 1u << area->blockLog2, name, false, &offset);
		if (ret)
			return ret;
	}
	if (offset > (1u << area->blockLog2) - sizeof(*entry))
		return -EIO;
	memcpy(entry, wfsState.vol.buf + offset, sizeof(*entry));
	if (entry->metadataLog2Size < 6 || entry->metadataLog2Size > 10 ||
		!wfsRange(offset, 1u << entry->metadataLog2Size, 1u << area->blockLog2))
		return -EIO;
	*metadataBlock = childBlock;
	*metadataOffset = (u16)offset;
	return 0;
}

static int wfsGetEntryData(const struct wfsFd *fd, struct wfsEntry *entry, u8 metadata[WFS_MAX_ENTRY_SIZE]) {
	int ret = wfsLoadMetadata(&fd->area, fd->metadataBlock, fd->area.blockLog2);
	if (ret)
		return ret;
	memcpy(entry, wfsState.vol.buf + fd->metadataOffset, sizeof(*entry));
	if (entry->metadataLog2Size < 6 || entry->metadataLog2Size > 10 ||
		!wfsRange(fd->metadataOffset, 1u << entry->metadataLog2Size, 1u << fd->area.blockLog2))
		return -EIO;
	memcpy(metadata, wfsState.vol.buf + fd->metadataOffset, 1u << entry->metadataLog2Size);
	return 0;
}

static int wfsDataLocation(const struct wfsFd *fd, u32 blockIndex, struct wfsEntry *entry,
		u8 metadata[WFS_MAX_ENTRY_SIZE], u32 *areaBlock, u8 *blockLog2, u8 hash[WFS_HASH_SIZE]) {
	u32 count, index, clustersPer;
	const u8 *end;
	struct wfsDataBlockMetadata const *single;
	struct wfsClusterMetadata const *cluster;

	if (entry->sizeCategory == WFS_LAYOUT_BLOCKS || entry->sizeCategory == WFS_LAYOUT_LARGE_BLOCKS) {
		count = (entry->sizeOnDisk + ((1u << (fd->area.blockLog2 + (entry->sizeCategory == WFS_LAYOUT_LARGE_BLOCKS ? 3 : 0))) - 1)) >>
			(fd->area.blockLog2 + (entry->sizeCategory == WFS_LAYOUT_LARGE_BLOCKS ? 3 : 0));
		if (blockIndex >= count || count > 5)
			return -EIO;
		end = metadata + (1u << entry->metadataLog2Size);
		single = (const struct wfsDataBlockMetadata *)(end - count * sizeof(*single));
		single += count - 1 - blockIndex;
		*areaBlock = single->blockNumber;
		*blockLog2 = (u8)(fd->area.blockLog2 +
			(entry->sizeCategory == WFS_LAYOUT_LARGE_BLOCKS ? 3u : 0u));
		memcpy(hash, single->hash, WFS_HASH_SIZE);
		return 0;
	}

	if (entry->sizeCategory == WFS_LAYOUT_CLUSTERS || entry->sizeCategory == WFS_LAYOUT_CLUSTER_METADATA) {
		u32 clusters;
		clustersPer = ((1u << fd->area.blockLog2) - sizeof(struct wfsMetadataHeader)) / sizeof(*cluster);
		if (clustersPer > 48)
			clustersPer = 48;
		if (!clustersPer)
			return -EIO;
		clusters = (entry->sizeOnDisk + ((1u << (fd->area.blockLog2 + 6)) - 1)) >>
			(fd->area.blockLog2 + 6);
		if (entry->sizeCategory == WFS_LAYOUT_CLUSTER_METADATA) {
			u32 metaIndex = blockIndex / (8 * clustersPer);
			u32 metaCount = (clusters + clustersPer - 1) / clustersPer;
			u32 metaBlock;
			end = metadata + (1u << entry->metadataLog2Size);
			if (metaIndex >= metaCount || metaCount > 237)
				return -EIO;
			metaBlock = ((const u32 *)(end - metaCount * sizeof(u32)))[metaCount - 1 - metaIndex];
			if (wfsLoadMetadata(&fd->area, metaBlock, fd->area.blockLog2))
				return -EIO;
			cluster = (const struct wfsClusterMetadata *)(wfsState.vol.buf + sizeof(struct wfsMetadataHeader));
			index = blockIndex % (8 * clustersPer);
			cluster += index / 8;
			index %= 8;
		}
		else {
			count = clusters;
			if (blockIndex / 8 >= count || count > 4)
				return -EIO;
			end = metadata + (1u << entry->metadataLog2Size);
			cluster = (const struct wfsClusterMetadata *)(end - count * sizeof(*cluster));
			cluster += count - 1 - (blockIndex / 8);
			index = blockIndex % 8;
		}
		*areaBlock = cluster->blockNumber + index * 8;
		*blockLog2 = fd->area.blockLog2 + 3;
		memcpy(hash, cluster->hash[index], WFS_HASH_SIZE);
		return 0;
	}
	return -EIO;
}

static int wfsOpen(struct filesystem *fs, const char *path) {
	struct wfsArea area;
	struct wfsEntry entry;
	char name[WFS_MAX_PATH];
	const char *p;
	u32 dirBlock, metadataBlock;
	u16 metadataOffset;
	int fd, ret;
	(void)fs;

	if (!path || !wfsState.vol.part)
		return -EINVAL;
	for (fd = 0; fd < WFS_MAX_FILES; fd++)
		if (!wfsState.files[fd].open)
			break;
	if (fd == WFS_MAX_FILES)
		return -EMFILE;

	area = wfsState.vol.rootArea;
	dirBlock = 3;
	p = path;
	while (*p == '/')
		p++;
	if (!*p)
		return -EISDIR;
	while (*p) {
		u32 n = 0;
		bool last;
		while (*p && *p != '/') {
			if (n + 1 >= sizeof(name))
				return -ENAMETOOLONG;
			name[n] = (*p >= 'A' && *p <= 'Z') ? *p + ('a' - 'A') : *p;
			n++; p++;
		}
		name[n] = '\0';
		while (*p == '/')
			p++;
		last = !*p;
		if (!strcmp(name, ".") || !strcmp(name, ".."))
			return -EINVAL;
		ret = wfsFindEntry(&area, dirBlock, name, &entry, &metadataBlock, &metadataOffset);
		if (ret)
			return ret;
		if (!last) {
			if (!(entry.flags & WFS_ENTRY_DIRECTORY) || (entry.flags & WFS_ENTRY_LINK))
				return -ENOTDIR;
			if (entry.flags & WFS_ENTRY_QUOTA) {
				u8 log2 = (entry.flags & WFS_ENTRY_AREA_BASIC) ? WFS_PHYSICAL_LOG2 : WFS_LOGICAL_LOG2;
				ret = wfsLoadArea(&area, entry.directoryBlock, log2, &area);
				if (ret)
					return ret;
				dirBlock = 3;
			}
			else
				dirBlock = entry.directoryBlock;
			continue;
		}
		if (entry.flags & WFS_ENTRY_LINK)
			return -ELOOP;
		if (entry.flags & WFS_ENTRY_DIRECTORY)
			return -EISDIR;
		memset(&wfsState.files[fd], 0, sizeof(wfsState.files[fd]));
		wfsState.files[fd].open = true;
		wfsState.files[fd].area = area;
		wfsState.files[fd].metadataBlock = metadataBlock;
		wfsState.files[fd].metadataOffset = metadataOffset;
		wfsState.files[fd].size = entry.fileSize;
		wfsState.files[fd].sizeOnDisk = entry.sizeOnDisk;
		if (wfsState.files[fd].size > wfsState.files[fd].sizeOnDisk) {
			memset(&wfsState.files[fd], 0, sizeof(wfsState.files[fd]));
			return -EIO;
		}
		return fd;
	}
	return -ENOENT;
}

static ssize_t wfsRead(struct filesystem *fs, int fd, void *dest, size_t len) {
	struct wfsFd *file;
	struct wfsEntry entry;
	u8 metadata[WFS_MAX_ENTRY_SIZE], hash[WFS_HASH_SIZE];
	u32 total = 0;
	int ret;
	(void)fs;
	if (fd < 0 || fd >= WFS_MAX_FILES || !wfsState.files[fd].open)
		return -EBADF;
	if (!dest)
		return -EINVAL;
	file = &wfsState.files[fd];
	if (file->pos >= file->size)
		return 0;
	if (len > file->size - file->pos)
		len = file->size - file->pos;
	ret = wfsGetEntryData(file, &entry, metadata);
	if (ret)
		return ret;
	if (entry.sizeCategory > WFS_LAYOUT_CLUSTER_METADATA)
		return -EIO;

	while (total < len) {
		u32 dataBlock, blockOffset, blockIndex, areaBlock, capacity, chunk;
		u8 blockLog2;
		if (entry.sizeCategory == WFS_LAYOUT_INLINE) {
			u32 start = (1u << entry.metadataLog2Size) - file->sizeOnDisk;
			if (file->sizeOnDisk > (1u << entry.metadataLog2Size) ||
				!wfsRange(start + file->pos, file->size - file->pos,
					1u << entry.metadataLog2Size))
				return total ? (ssize_t)total : -EIO;
			chunk = len - total;
			if (chunk > file->size - file->pos)
				chunk = file->size - file->pos;
			memcpy((u8 *)dest + total, metadata + start + file->pos, chunk);
			file->pos += chunk;
			total += chunk;
			continue;
		}
		blockLog2 = (u8)(file->area.blockLog2 +
			(entry.sizeCategory == WFS_LAYOUT_BLOCKS ? 0u : 3u));
		capacity = 1u << blockLog2;
		blockIndex = file->pos >> blockLog2;
		blockOffset = file->pos & (capacity - 1);
		ret = wfsDataLocation(file, blockIndex, &entry, metadata, &areaBlock, &blockLog2, hash);
		if (ret)
			return total ? (ssize_t)total : ret;
		capacity = 1u << blockLog2;
		dataBlock = capacity;
		if (dataBlock > file->size - (blockIndex * capacity))
			dataBlock = file->size - (blockIndex * capacity);
		dataBlock = (dataBlock + wfsState.vol.part->bdev->blockSize - 1) & ~(wfsState.vol.part->bdev->blockSize - 1);
		if (!dataBlock || dataBlock > capacity)
			return total ? (ssize_t)total : -EIO;
		ret = wfsReadBlock(&wfsState.vol, &file->area, areaBlock, blockLog2, dataBlock,
			!(entry.flags & WFS_ENTRY_UNENCRYPTED), hash, false);
		if (ret)
			return total ? (ssize_t)total : ret;
		chunk = capacity - blockOffset;
		if (chunk > len - total)
			chunk = len - total;
		if (chunk > file->size - file->pos)
			chunk = file->size - file->pos;
		memcpy((u8 *)dest + total, wfsState.vol.buf + blockOffset, chunk);
		file->pos += chunk;
		total += chunk;
	}
	return (ssize_t)total;
}

static ssize_t wfsSeek(struct filesystem *fs, int fd, ssize_t off) {
	(void)fs;
	if (fd < 0 || fd >= WFS_MAX_FILES || !wfsState.files[fd].open)
		return -EBADF;
	if (off < 0 || (u32)off > wfsState.files[fd].size)
		return -1;
	wfsState.files[fd].pos = (u32)off;
	return off;
}

static void wfsClose(struct filesystem *fs, int fd) {
	(void)fs;
	if (fd >= 0 && fd < WFS_MAX_FILES)
		wfsState.files[fd].open = false;
}

static ssize_t wfsGetSize(struct filesystem *fs, int fd) {
	(void)fs;
	if (fd < 0 || fd >= WFS_MAX_FILES || !wfsState.files[fd].open)
		return -EBADF;
	return (ssize_t)wfsState.files[fd].size;
}

/*
 * USB storage is encrypted with a key which is itself derived from a seed in the
 * SEEPROM, by encrypting it (a single block, so ECB is CBC with a zero IV).
 */
RESIDENT static int wfsUSBKey(struct wfsVolume *vol) {
	u32 iv[4] = { 0 }, seedKey[4];
	int ret;

	/* the block buffer, as the AES engine wants its data aligned */
	memcpy(vol->buf, H_SEEPROMContents.wiiu.ivsSeed, sizeof(vol->key));
	memcpy(seedKey, H_OTPContents.wiiu.bank2.ivsKey, sizeof(seedKey));
	ret = H_AESEncrypt(vol->buf, vol->buf, iv, seedKey, sizeof(vol->key));
	if (!ret)
		memcpy(vol->key, vol->buf, sizeof(vol->key));
	return ret;
}

/*
 * On success the caller owns vol->buf; bufSize needs to fit what it'll read.
 *
 * Resident, but also called from the image, which can only reach it as a global
 * symbol under its own name: it mustn't be inlined there, or cloned.
 */
#if __has_attribute(noipa)
__attribute__((noipa))
#else
__attribute__((noinline))
#endif
VISIBLE RESIDENT bool wfsOpenVolume(struct wfsVolume *vol, struct partition *part, u32 bufSize) {
	memset(vol, 0, sizeof(*vol));
	vol->part = part;
	vol->buf = M_PoolAlloc(POOL_ANY, bufSize + 64, 64);

	if (!(part->bdev->flags & BLOCK_FLAG_WIIU_MLC) && !wfsUSBKey(vol) && wfsValidateRoot(vol))
		return true;

	/* the MLC, or a copy of it elsewhere */
	memcpy(vol->key, H_OTPContents.wiiu.bank3.mlcNANDKey, sizeof(vol->key));
	if (wfsValidateRoot(vol))
		return true;

	free(vol->buf);
	memset(vol, 0, sizeof(*vol));
	return false;
}

RESIDENT bool wfsProbe(struct filesystem *fs, struct partition *part) {
	struct wfsVolume vol;
	u32 sectorSize;
	(void)fs;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII_U || !part)
		return false;
	sectorSize = part->bdev->blockSize;
	if (sectorSize < 512 || sectorSize > WFS_PHYSICAL_SIZE || (sectorSize & (sectorSize - 1)))
		return false;
	if (!wfsOpenVolume(&vol, part, WFS_LOGICAL_SIZE))
		return false;
	free(vol.buf);
	return true;
}

static int wfsMount(struct filesystem *fs, struct partition *part) {
	(void)fs;
	memset(&wfsState, 0, sizeof(wfsState));
	return wfsOpenVolume(&wfsState.vol, part, WFS_MAX_BLOCK_SIZE) ? 0 : -ENODEV;
}

static void wfsUnmount(struct filesystem *fs) {
	(void)fs;
	free(wfsState.vol.buf);
	memset(&wfsState, 0, sizeof(wfsState));
}

VISIBLE RESIDENT struct filesystem FS_WFS = {
	.name = "WFS",
	.probe = wfsProbe,
	.flagMask = BLOCK_FLAG_STANDARD,
	.image = IMG_wfs
};

static void wfsImgInit(void) {
	FS_WFS.mount = wfsMount;
	FS_WFS.unmount = wfsUnmount;
	FS_WFS.open = wfsOpen;
	FS_WFS.close = wfsClose;
	FS_WFS.read = wfsRead;
	FS_WFS.seek = wfsSeek;
	FS_WFS.getSize = wfsGetSize;
}

static void wfsImgCleanup(void) {
	FS_WFS.mount = NULL;
	FS_WFS.unmount = NULL;
	FS_WFS.open = NULL;
	FS_WFS.close = NULL;
	FS_WFS.read = NULL;
	FS_WFS.seek = NULL;
	FS_WFS.getSize = NULL;
}

IMAGE_ENTRY(wfsImgInit, wfsImgCleanup);
