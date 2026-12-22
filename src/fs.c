/*
 * NPLL - Filesystem core
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "fs"

#include <assert.h>
#include <errno.h>
#include <npll/fs.h>
#include <npll/image.h>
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

/*
 * Load a filesystem's image (if it has one) for a partition which has it.  The
 * image is shared by everything in it, so what it set up (the ops) is done
 * on the first load and undone on the last.
 */
static int fsAcquire(struct filesystem *fs) {
	bool first;
	int ret;

	if (fs->image == IMG_NONE)
		return 0;

	first = !D_ImageRefs(fs->image);
	ret = D_ImageLoad(fs->image);
	if (ret)
		return ret;
	if (first)
		D_ImageInit(fs->image)();
	return 0;
}

static void fsRelease(struct filesystem *fs) {
	if (fs->image == IMG_NONE)
		return;

	/* a mounted filesystem has its partition, which has a reference */
	if (D_ImageRefs(fs->image) == 1) {
		assert_msg(FS_Mounted != fs, "fs: unloading a mounted filesystem");
		D_ImageCleanup(fs->image)();
	}
	D_ImageUnload(fs->image);
}

/*
 * Calls into a filesystem can block, and its device can go away meanwhile:
 * hold a reference so that the image outlives them.
 */
#define FS_PINNED(fs, call) do { \
	(void)fsAcquire(fs); \
	call; \
	fsRelease(fs); \
} while (0)

int FS_Mount(struct filesystem *fs, struct partition *part) {
	int ret;
	bool gone;

	assert_msg(initialized, "fs: FS_Mount w/o FS_Init");
	assert_msg(fs, "fs: FS_Mount with NULL filesystem");
	assert_msg(part, "fs: FS_Mount with NULL partition");
	assert_msg(fs->mount, "fs: filesystem has no mount op");

	/* unmount whatever is currently mounted */
	if (FS_Mounted)
		FS_Unmount();

	(void)fsAcquire(fs);
	ret = fs->mount(fs, part);
	/* only our reference is left: the partition was released while we were at it */
	gone = fs->image != IMG_NONE && D_ImageRefs(fs->image) == 1;
	if (!ret && gone) {
		if (fs->unmount)
			fs->unmount(fs);
		ret = -ENODEV;
	}
	fsRelease(fs);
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
	struct filesystem *fs;

	assert_msg(initialized, "fs: FS_Unmount w/o FS_Init");

	if (!FS_Mounted)
		return;

	fs = FS_Mounted;
	if (fs->unmount)
		FS_PINNED(fs, fs->unmount(fs));

	log_printf(LOG_INFO, "unmounted %s\r\n", FS_Mounted->name);
	FS_Mounted = NULL;
	FS_MountedPartition = NULL;
}

int FS_Open(const char *path) {
	struct filesystem *fs = FS_Mounted;
	int ret;

	assert_msg(initialized, "fs: FS_Open w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Open with no mounted filesystem");
	assert_msg(FS_Mounted->open, "fs: filesystem has no open op");

	FS_PINNED(fs, ret = fs->open(fs, path));
	return ret;
}

int FS_Create(const char *path) {
	struct filesystem *fs = FS_Mounted;
	int ret;

	assert_msg(initialized, "fs: FS_Create w/o FS_Init");
	if (!FS_Mounted || !FS_Mounted->create)
		return -1;
	FS_PINNED(fs, ret = fs->create(fs, path));
	return ret;
}

ssize_t FS_Read(int fd, void *dest, size_t len) {
	struct filesystem *fs = FS_Mounted;
	ssize_t ret;

	assert_msg(initialized, "fs: FS_Read w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Read with no mounted filesystem");
	assert_msg(FS_Mounted->read, "fs: filesystem has no read op");

	FS_PINNED(fs, ret = fs->read(fs, fd, dest, len));
	return ret;
}

ssize_t FS_Write(int fd, const void *src, size_t len) {
	struct filesystem *fs = FS_Mounted;
	ssize_t ret;

	assert_msg(initialized, "fs: FS_Write w/o FS_Init");
	if (!FS_Mounted || !FS_Mounted->write)
		return -1;
	FS_PINNED(fs, ret = fs->write(fs, fd, src, len));
	return ret;
}

ssize_t FS_Seek(int fd, ssize_t off) {
	struct filesystem *fs = FS_Mounted;
	ssize_t ret;

	assert_msg(initialized, "fs: FS_Seek w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Seek with no mounted filesystem");
	assert_msg(FS_Mounted->seek, "fs: filesystem has no seek op");

	FS_PINNED(fs, ret = fs->seek(fs, fd, off));
	return ret;
}

void FS_Close(int fd) {
	struct filesystem *fs = FS_Mounted;

	assert_msg(initialized, "fs: FS_Close w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_Close with no mounted filesystem");
	assert_msg(FS_Mounted->close, "fs: filesystem has no close op");

	FS_PINNED(fs, fs->close(fs, fd));
}

ssize_t FS_GetSize(int fd) {
	struct filesystem *fs = FS_Mounted;
	ssize_t ret;

	assert_msg(initialized, "fs: FS_GetSize w/o FS_Init");
	assert_msg(FS_Mounted, "fs: FS_GetSize with no mounted filesystem");
	assert_msg(FS_Mounted->getSize, "fs: filesystem has no getSize");

	FS_PINNED(fs, ret = fs->getSize(fs, fd));
	return ret;
}

void FS_ReleasePartition(struct partition *part) {
	struct filesystem *fs;

	FS_Lock();
	fs = part->fs;
	part->fs = NULL;
	if (fs)
		fsRelease(fs);
	FS_Unlock();
}

struct filesystem *FS_Probe(struct partition *part) {
	int i;
	struct filesystem *found = NULL;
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
			found = filesystems[i];
			break;
		}
		else
			log_puts(LOG_VERBOSE, "Failed");
	}

	/* the partition keeps what it has until it has something else */
	if (found != part->fs) {
		if (found && fsAcquire(found)) {
			log_printf(LOG_ERROR, "couldn't load %s\r\n", found->name);
			found = NULL;
		}
		FS_ReleasePartition(part);
		part->fs = found;
	}

	if (found)
		part->fsName = found->name;
	return found;
}
