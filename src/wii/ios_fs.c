/*
 * NPLL - Wii - IOS /dev/fs and other ISFS-related things
 *
 * Copyright (C) 2026 Techflash
 */

#include "npll/cache.h"
#define MODULE "IOS-FS"
#include <errno.h>
#include <string.h>
#include <npll/log.h>
#include <npll/types.h>
#include <npll/utils.h>

#include "ios_ipc.h"
#include "ios_fs.h"

static int fsFd = -1;
extern int IOS_DevShaExploit(void);

int ISFS_Init(void) {
	static u8 *const start = (u8 *)(MEM2_CACHED_BASE + 0x033e0000);
	static u8 *const end = (u8 *)(MEM2_CACHED_BASE + 0x04000000);
	static const u8 find[] = { 0x42, 0x8b, 0xd0, 0x01, 0x25, 0x66 };
	static const u8 replace[] =  { 0x42, 0x8b, 0xe0, 0x01, 0x25, 0x66 };
	u8 *cur = start;
	bool matched = false;

	/* grant PPC root UID perms, also gives us AHBPROT=ffffffff if we didn't already; harmless if we did */
	IOS_DevShaExploit();

	/* patch it to let us actually get perms */
	while (cur < end) {
		/* check for potential match */
		if (!memcmp(cur, find, sizeof(find))) {
			matched = true;
			break;
		}

		cur++;
	}

	/* found it, patch it */
	if (matched) {
		log_printf(LOG_VERBOSE, "found ISFS permissions check @ 0x%08x, patching\n", (u32)(uintptr_t)cur);
		memcpy(cur, replace, sizeof(replace));
		dcache_flush(cur, sizeof(replace));
	}
	else
		log_puts(LOG_ERROR, "failed to patch ISFS permissions check, operations will probably fail");

	fsFd = IOS_Open("/dev/fs", IOS_MODE_NONE);
	if (fsFd < 0) {
		log_printf(LOG_ERROR, "/dev/fs open failed: %d\r\n", fsFd);
		return fsFd;
	}

	log_printf(LOG_VERBOSE, "/dev/fs fd: %d\r\n", fsFd);
	return 0;
}

void ISFS_Shutdown(void) {
	IOS_Close(fsFd);
	fsFd = -1;
}

i32 ISFS_CreateDir(struct isfsAttr *attr) {
	if (!attr || (uintptr_t)attr & 31 || fsFd == -1)
		return -EINVAL;

	return IOS_Ioctl(fsFd, ISFS_CREATEDIR, attr, sizeof(*attr), NULL, 0);
}

i32 ISFS_CreateFile(struct isfsAttr *attr) {
	if (!attr || (uintptr_t)attr & 31 || fsFd == -1)
		return -EINVAL;

	return IOS_Ioctl(fsFd, ISFS_CREATEFILE, attr, sizeof(*attr), NULL, 0);
}

i32 ISFS_Delete(const char *path) {
	if (!path || (uintptr_t)path & 31 || fsFd == -1)
		return -EINVAL;

	return IOS_Ioctl(fsFd, ISFS_DELETE, path, 64, NULL, 0);
}
