/*
 * NPLL - Memory allocation
 *
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _ALLOCATOR_H
#define _ALLOCATOR_H

#include <npll/utils.h>
#include <stdint.h>

enum pool_idx {
	POOL_MEM1,
	POOL_MEM2,
	POOL_ANY
};

struct memRange {
	u32 start;
	u32 size;
};

extern void M_Init(void);
extern void M_ScrapeMIConfig(void);

/*
 * Permanently exclude a physical memory range from all pool allocations. Must
 * be called before the first allocation (e.g. from M_Init). `start` is a
 * physical address.
 */
extern void M_Reserve(u32 start, u32 size);

extern void *__attribute__((malloc, returns_nonnull, assume_aligned(32), alloc_size(2))) M_PoolAlloc(enum pool_idx pool, size_t size, size_t align);
extern void *__attribute__((malloc, assume_aligned(32), alloc_size(2))) M_PoolAllocAvoid(
	enum pool_idx pool, size_t size, size_t align, const struct memRange *avoid, size_t avoidCount);

extern void M_PoolStats(enum pool_idx pool, u32 *total, u32 *used, u32 *free_bytes, u32 *largest_alloc, u32 *largest_free);

extern void *__attribute__((malloc, returns_nonnull, assume_aligned(32), alloc_size(1))) malloc(size_t size);
extern void *__attribute__((malloc, returns_nonnull, assume_aligned(32), alloc_size(1, 2))) calloc(size_t num, size_t size);
extern void free(void *ptr);

#endif /* _ALLOCATOR_H */
