/*
 * NPLL - Filesystem core
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "fs"

#include <assert.h>
#include <npll/fs.h>
#include <npll/log.h>
#include <npll/partition.h>
#include <npll/types.h>
#include <npll/thread.h>
#include "fs/fat/glue.h"
#include "fs/ext4.h"
#include "fs/sffs.h"
#include "fs/iso9660.h"
#include "fs/wfs.h"

struct filesystem *FS_Mounted = NULL;
struct partition *FS_MountedPartition = NULL;
static bool initialized = false;
static struct threadMutex mountMutex;

void FS_Lock(void) {
	TH_Lock(&mountMutex);
}

void FS_Unlock(void) {
	TH_Unlock(&mountMutex);
}

static struct filesystem *filesystems[] = {
	&FS_FAT,
	&FS_exFAT,
	&FS_EXT4,
	&FS_WFS,
	&FS_SFFS,
	&FS_ISO9660
};


void FS_Init(void) {
	if (initialized)
		return;

	FS_Mounted = NULL;
	FS_MountedPartition = NULL;
	initialized = true;
}

void FS_Shutdown(void) {
	if (!initialized)
		return;

	assert(!FS_Mounted && !FS_MountedPartition);
	initialized = false;
}

int FS_Mount(struct filesystem *fs, struct partition *part) {
	int ret;

	assert_msg(initialized, "fs: FS_Mount w/o FS_Init");
	assert_msg(fs, "fs: FS_Mount with NULL filesystem");
	assert_msg(part, "fs: FS_Mount with NULL partition");
	assert_msg(fs->mount, "fs: filesystem has no mount op");

	/* unmount whatever is currently mounted */
	if (FS_Mounted)
		FS_Unmount();

	ret = fs->mount(fs, part);
	if (ret) {
		log_printf(LOG_ERROR, "failed to mount %s: %d\r\n", fs->name, ret);
		return ret;
	}

	FS_Mounted = fs;
	FS_MountedPartition = part;
	part->fsName = fs->name;
	log_printf(LOG_INFO, "mounted %s on partition %d of %s\r\n",
		   fs->name, part->index, part->bdev->name);
	return 0;
}

void FS_Unmount(void) {
	assert_msg(initialized, "fs: FS_Unmount w/o FS_Init");

	if (!FS_Mounted)
		return;

	if (FS_Mounted->unmount)
		FS_Mounted->unmount(FS_Mounted);

	log_printf(LOG_INFO, "unmounted %s\r\n", FS_Mounted->name);
	FS_Mounted = NULL;
	FS_MountedPartition = NULL;
}

int FS_Open(const char *path) {
	assert_msg(initialized, "fs: FS_Open w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Open with no mounted filesystem");
	assert_msg(FS_Mounted->open, "fs: filesystem has no open op");

	return FS_Mounted->open(FS_Mounted, path);
}

int FS_Create(const char *path) {
	assert_msg(initialized, "fs: FS_Create w/o FS_Init");
	if (!FS_Mounted || !FS_Mounted->create)
		return -1;
	return FS_Mounted->create(FS_Mounted, path);
}

ssize_t FS_Read(int fd, void *dest, size_t len) {
	assert_msg(initialized, "fs: FS_Read w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Read with no mounted filesystem");
	assert_msg(FS_Mounted->read, "fs: filesystem has no read op");

	return FS_Mounted->read(FS_Mounted, fd, dest, len);
}

ssize_t FS_Write(int fd, const void *src, size_t len) {
	assert_msg(initialized, "fs: FS_Write w/o FS_Init");
	if (!FS_Mounted || !FS_Mounted->write)
		return -1;
	return FS_Mounted->write(FS_Mounted, fd, src, len);
}

ssize_t FS_Seek(int fd, ssize_t off) {
	assert_msg(initialized, "fs: FS_Seek w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Seek with no mounted filesystem");
	assert_msg(FS_Mounted->seek, "fs: filesystem has no seek op");

	return FS_Mounted->seek(FS_Mounted, fd, off);
}

void FS_Close(int fd) {
	assert_msg(initialized, "fs: FS_Close w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Close with no mounted filesystem");
	assert_msg(FS_Mounted->close, "fs: filesystem has no close op");

	FS_Mounted->close(FS_Mounted, fd);
}

ssize_t FS_GetSize(int fd) {
	assert_msg(initialized, "fs: FS_GetSize w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_GetSize with no mounted filesystem");
	assert_msg(FS_Mounted->getSize, "fs: filesystem has no getSize");

	return FS_Mounted->getSize(FS_Mounted, fd);
}

struct filesystem *FS_Probe(struct partition *part) {
	int i;
	assert_msg(initialized, "fs: FS_Probe w/o FS_Init");
	part->fsName = NULL;

	for (i = 0; i < (int)(sizeof(filesystems) / sizeof(struct filesystem *)); i++) {
		assert_msg(filesystems[i], "fs: FS_Probe hit null filesystem ptr in `filesystems`");
		assert_msg(filesystems[i]->probe, "fs: filesystem has no probe op");

		if (!(filesystems[i]->flagMask & part->bdev->flags))
			continue;

		log_printf(LOG_VERBOSE, "FS_Probe loop %d (%s)\r\n", i, filesystems[i]->name);

		if (filesystems[i]->probe(filesystems[i], part)) {
			log_puts(LOG_VERBOSE, "Success");
			part->fsName = filesystems[i]->name;
			return filesystems[i];
		}
		else
			log_puts(LOG_VERBOSE, "Failed");
	}

	return NULL;
}
