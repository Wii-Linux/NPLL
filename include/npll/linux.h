/*
 * NPLL - PowerPC Linux direct-entry boot support
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _LINUX_H
#define _LINUX_H

#include <npll/allocator.h>
#include <npll/types.h>

#define NETCFG_SIZE 0x1b5cu

/*
 * net config.dat as read from SFFS.  Used by both halves of linux.c, but too big
 * to be RESIDENT, which would take up space in the load image: it's in wii_hooks.c.
 */
extern u8 netcfgTmp[NETCFG_SIZE];

struct linuxBootFiles {
	void *dtb;
	u32 dtbSize;
	void *initrd;
	u32 initrdSize;
};

extern int L_LoadAuxFile(int fd, enum pool_idx pool, void **dataOut, u32 extra, u32 *sizeOut);
extern int L_LoadAuxFileAvoid(int fd, enum pool_idx pool, void **dataOut, u32 extra, u32 *sizeOut,
			     const struct memRange *avoid, size_t avoidCount);
/*
 * Device tree handling is loadable: load it before anything which might write
 * over the load image, and call the rest only while it's loaded.
 */
extern int L_LoadDTBSupport(void);
extern void L_UnloadDTBSupport(void);
extern int (*L_RelocateNetConfigDat)(const struct memRange *avoid, size_t avoidCount);
extern int (*L_CollectReserved)(const void *fdt, struct memRange *ranges, size_t capacity, size_t *count);
extern bool (*L_RangeReserved)(const void *fdt, u32 start, u32 size);
extern int (*L_PrepareDTB)(struct linuxBootFiles *files, const char *cmdline);
extern int L_LoadNetConfigDatFromSFFS(void);

#endif /* _LINUX_H */
