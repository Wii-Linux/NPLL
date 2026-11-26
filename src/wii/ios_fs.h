/*
 * NPLL - Wii - IOS /dev/fs and other ISFS-related things
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _IOS_FS_H
#define _IOS_FS_H

#include <npll/types.h>

enum isfsIoctls {
	ISFS_CREATEDIR = 0x3,
	ISFS_DELETE = 0x7,
	ISFS_CREATEFILE = 0x9
};

/* errors */
#define ISFS_EEXIST     (-105)
#define ISFS_ENOENT     (-106)

/* used in CREATEFILE, CREATEDIR, SETATTR, and GETATTR */
struct isfsAttr {
	u32 owner;
	u16 group;
	char path[64];
	u8 ownerPerm, groupPerm, otherPerm, attributes;
} __attribute__((packed));

/* open /dev/fs, needed before any of the calls below */
extern int ISFS_Init(void);
extern void ISFS_Shutdown(void);
/* the arguments must be 32-byte aligned, a path in a 64 byte buffer */
extern i32 ISFS_CreateDir(struct isfsAttr *attr);
extern i32 ISFS_CreateFile(struct isfsAttr *attr);
extern i32 ISFS_Delete(const char *path);

#endif /* _IOS_FS_H */
