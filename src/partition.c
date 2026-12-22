/*
 * NPLL - Block device partitions
 *
 * Copyright (C) 2025-2026 Techflash
 */

#define MODULE "part"

#include <string.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/endian.h>
#include <npll/log.h>
#include <npll/partition.h>
#include <npll/types.h>
#include <npll/utils.h>

/*
 * Try to parse an MBR partition table from the first sector of the device.
 * Returns the number of valid partitions found, or 0 if no MBR was found.
 */
/* generous upper bound on EBRs walked, independent of how many yield partitions */
#define MAX_EBR_CHAIN 256

static uint probeMBR(struct blockDevice *bdev) {
	u8 ALIGN(32) _mbr[512];
	struct mbr *mbr;
	struct mbrEntry *entries;
	uint i, count = 0;
	int extIdx;
	ssize_t ret;
	u64 firstExtOff = 0, extendedOff = 0, nextOff;
	uint ebrCount = 0;

	mbr = (struct mbr *)_mbr;

	ret = B_ReadDevice(bdev, _mbr, 512, 0);
	if (ret != 512) {
		log_printf(LOG_ERROR, "read failed trying to probe for MBR: %zd\r\n", ret);
		return 0;
	}

	/* check MBR signature */
	if (mbr->sig[0] != 0x55 || mbr->sig[1] != 0xAA) {
		log_printf(LOG_VERBOSE, "no MBR signature, got %02x %02x\r\n", mbr->sig[0], mbr->sig[1]);
		return 0;
	}

	/* valid MBR */
	entries = mbr->entries;
	for (i = 0; i < 4 && count < MAX_PARTITIONS; i++) {
		if (entries[i].type == 0 || entries[i].sectors == 0)
			continue;

		if (entries[i].lbaStart == 0) {
			log_printf(LOG_WARNING, "part w/ valid type (0x%02x) & size (0x%04x sect) but 0 size, ignoring\r\n", entries[i].type, npll_le32_to_cpu(entries[i].sectors));
			continue;
		}

		/* stash an extended partition */
		if (entries[i].type == MBR_TYPE_EXTENDED_CHS) {
			log_puts(LOG_WARNING, "ignoring CHS-based extended partition");
			continue;
		}
		if (entries[i].type == MBR_TYPE_EXTENDED_LBA) {
			if (extendedOff) {
				log_puts(LOG_WARNING, "ignoring additional extended partition");
				continue;
			}
			firstExtOff = extendedOff = (u64)npll_le32_to_cpu(entries[i].lbaStart) * bdev->blockSize;
			continue;
		}

		bdev->partitions[count] = malloc(sizeof(struct partition));
		memset(bdev->partitions[count], 0, sizeof(struct partition));
		bdev->partitions[count]->bdev = bdev;
		bdev->partitions[count]->offset = (u64)npll_le32_to_cpu(entries[i].lbaStart) * bdev->blockSize;
		bdev->partitions[count]->size = (u64)npll_le32_to_cpu(entries[i].sectors) * bdev->blockSize;
		bdev->partitions[count]->type = entries[i].type;
		bdev->partitions[count]->index = count;
		count++;
	}

	/* consume all extended partitions */
	while (extendedOff && count < MAX_PARTITIONS) {
		/* a corrupt chain can loop without ever yielding a logical partition */
		if (++ebrCount > MAX_EBR_CHAIN) {
			log_puts(LOG_ERROR, "EBR chain too long, giving up");
			break;
		}
		log_printf(LOG_VERBOSE, "consuming extended partition @ 0x%llx, count=%d\r\n", extendedOff, count);

		ret = B_ReadDevice(bdev, _mbr, 512, extendedOff);
		if (ret != 512) {
			log_printf(LOG_ERROR, "read failed trying to probe for extended partitions: %zd\r\n", ret);
			return count; /* we at least got something */
		}

		if (mbr->sig[0] != 0x55 || mbr->sig[1] != 0xaa) {
			log_printf(LOG_VERBOSE, "no EBR signature, got %02x %02x\r\n", mbr->sig[0], mbr->sig[1]);
			return count;
		}

		/* consume the given partitions */
		extIdx = -1;
		for (i = 0; i < 4 && count < MAX_PARTITIONS; i++) {
			if (entries[i].type == 0 || entries[i].sectors == 0)
				continue;

			/*
			 * We don't support CHS extended partitions, but some disks have the CHS
			 * type but LBA fields populated.  Try to support that here.
			 */
			if (entries[i].type == MBR_TYPE_EXTENDED_CHS || entries[i].type == MBR_TYPE_EXTENDED_LBA) {
				if (extIdx != -1) {
					log_puts(LOG_WARNING, "ignoring additional extended partition in EBR");
					continue;
				}
				extIdx = (int)i;
				continue;
			}

			if (entries[i].lbaStart == 0) {
				log_printf(LOG_WARNING, "part w/ valid type (0x%02x) & size (0x%04x sect) but 0 size, ignoring\r\n", entries[i].type, npll_le32_to_cpu(entries[i].sectors));
				continue;
			}

			/* consume the logical partition */
			bdev->partitions[count] = malloc(sizeof(struct partition));
			memset(bdev->partitions[count], 0, sizeof(struct partition));
			bdev->partitions[count]->bdev = bdev;
			/* LBA Start is relative to the current EBR */
			bdev->partitions[count]->offset = ((u64)npll_le32_to_cpu(entries[i].lbaStart) * bdev->blockSize) + extendedOff;
			bdev->partitions[count]->size = (u64)npll_le32_to_cpu(entries[i].sectors) * bdev->blockSize;
			bdev->partitions[count]->type = entries[i].type;
			bdev->partitions[count]->index = count;
			count++;
		}

		/* are we there yet? */
		if (extIdx == -1) {
			log_puts(LOG_VERBOSE, "end of extended partitions");
			break;
		}
		else {
			if (entries[extIdx].lbaStart == 0) {
				log_puts(LOG_ERROR, "extended partition with lbaStart==0, cannot continue");
				break;
			}
			/* LBA Start of the next EBR is relative to the 1st EBR (why would they do that....) */
			nextOff = firstExtOff + ((u64)npll_le32_to_cpu(entries[extIdx].lbaStart) * bdev->blockSize);
			if (nextOff <= extendedOff) {
				log_puts(LOG_WARNING, "EBR chain does not advance, giving up");
				break;
			}
			extendedOff = nextOff;
		}
	}

	return count;
}

/*
 * Try to parse a GPT partition table from the device.
 * Returns the number of valid partitions found, or 0 if no MBR was found.
 */
#define MAX_GPT_ENTRIES 1024

static int probeGPT(struct blockDevice *bdev) {
	u8 ALIGN(32) _sect[512], nullGUID[16];
	struct mbr *pmbr;
	struct gpt *gpt;
	struct gptEntry *entry;
	ssize_t ret;
	size_t numEntries, entrySize, gptLBA, entriesLBA;
	u64 curOff;
	uint i, count;

	pmbr = (struct mbr *)_sect;
	gpt = (struct gpt *)_sect;
	entry = (struct gptEntry *)_sect;

	ret = B_ReadDevice(bdev, _sect, 512, 0);
	if (ret != 512) {
		log_printf(LOG_ERROR, "read failed trying to probe for PMBR: %zd\r\n", ret);
		return -1;
	}

	if (pmbr->sig[0] != 0x55 || pmbr->sig[1] != 0xAA) {
		log_printf(LOG_VERBOSE, "no PMBR signature, got %02x %02x\r\n", pmbr->sig[0], pmbr->sig[1]);
		return -1;
	}

	if (pmbr->entries[0].type != MBR_TYPE_GPT_PMBR)
		return 0; /* this is probably not a GPT's PMBR, rather a real MBR */

	gptLBA = npll_le32_to_cpu(pmbr->entries[0].lbaStart);
	ret = B_ReadDevice(bdev, _sect, 512, gptLBA * bdev->blockSize);
	if (ret != 512) {
		log_printf(LOG_ERROR, "read failed trying to probe for GPT: %zd\r\n", ret);
		return 0;
	}

	if (memcmp(gpt->magic, "EFI PART", sizeof(gpt->magic))) {
		log_puts(LOG_VERBOSE, "bad GPT magic");
		return 0;
	}

	if (gpt->hdrRev != 0x00000100) {
		log_printf(LOG_WARNING, "bad GPT rev: %08x\r\n", gpt->hdrRev);
		return 0;
	}

	entriesLBA = (size_t)npll_le64_to_cpu(gpt->entryArrayLBA);
	numEntries = npll_le32_to_cpu(gpt->numEntries);
	entrySize = npll_le32_to_cpu(gpt->entrySize);
	/* spec: 128 * 2^n; zero would never advance curOff, undersized would misparse */
	if (entrySize < sizeof(struct gptEntry) || entrySize > 512 || (entrySize & 7)) {
		log_printf(LOG_ERROR, "refusing to parse GPT with bad entry size %zd\r\n", entrySize);
		return 0;
	}
	if (numEntries > MAX_GPT_ENTRIES) {
		log_printf(LOG_WARNING, "GPT claims %zu entries, only scanning the first %u\r\n", numEntries, MAX_GPT_ENTRIES);
		numEntries = MAX_GPT_ENTRIES;
	}

	curOff = entriesLBA * bdev->blockSize;
	count = 0;
	memset(nullGUID, 0, sizeof(nullGUID));

	for (i = 0; i < numEntries && count < MAX_PARTITIONS; i++) {
		ret = B_ReadDevice(bdev, _sect, 512, curOff);
		if (ret != 512) {
			log_printf(LOG_ERROR, "read failed trying to probe for GPT entry: %zd\r\n", ret);
			return (int)count;
		}

		if (!memcmp(entry->typeGUID, nullGUID, sizeof(entry->typeGUID)))
			goto skip;
		if (npll_le64_to_cpu(entry->endLBA) < npll_le64_to_cpu(entry->startLBA)) {
			log_printf(LOG_WARNING, "GPT entry %u has end < start, ignoring\r\n", i);
			goto skip;
		}

		bdev->partitions[count] = malloc(sizeof(struct partition));
		memset(bdev->partitions[count], 0, sizeof(struct partition));
		bdev->partitions[count]->bdev = bdev;
		bdev->partitions[count]->offset = npll_le64_to_cpu(entry->startLBA) * bdev->blockSize;
		bdev->partitions[count]->size = ((npll_le64_to_cpu(entry->endLBA) - npll_le64_to_cpu(entry->startLBA)) + 1) * bdev->blockSize;
		bdev->partitions[count]->index = count;
		count++;

	skip:
		curOff += entrySize;
	}

	return (int)count;
}

void P_ProbePartitions(struct blockDevice *bdev) {
	int count;

	bdev->numPartitions = 0;
	memset(bdev->partitions, 0, sizeof(bdev->partitions));

	count = probeGPT(bdev);
	if (count < 0) /* no PMBR or I/O error; don't even bother checking for MBR */
		goto none;

	if (count > 0) {
		bdev->numPartitions = (uint)count;
		log_printf(LOG_INFO, "found %d GPT partition(s) on %s\r\n", count, bdev->name);
		return;
	}

	count = (int)probeMBR(bdev);
	if (count > 0) {
		bdev->numPartitions = (uint)count;
		log_printf(LOG_INFO, "found %d MBR partition(s) on %s\r\n", count, bdev->name);
		return;
	}

none:
	/* no recognized partition table; create a pseudo-partition spanning the entire device */
	bdev->partitions[0] = malloc(sizeof(struct partition));
	memset(bdev->partitions[0], 0, sizeof(struct partition));
	bdev->partitions[0]->bdev = bdev;
	bdev->partitions[0]->offset = 0;
	bdev->partitions[0]->size = bdev->size;
	bdev->partitions[0]->type = 0;
	bdev->partitions[0]->index = 0;
	bdev->numPartitions = 1;
	log_printf(LOG_INFO, "no partition table on %s, using whole device\r\n", bdev->name);
}
