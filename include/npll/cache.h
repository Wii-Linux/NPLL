/*
 * NPLL - Cache management
 *
 * Copyright (C) 2025-2026 Techflash
 *
 * Based on code in BootMii ppcskel:
 * Copyright (C) 2008, 2009	Hector Martin "marcan" <marcan@marcansoft.com>
 * Copyright (C) 2009			Haxx Enterprises <bushing@gmail.com>
 * Copyright (c) 2009		Sven Peter <svenpeter@gmail.com>
 *
 * Copyright (C) 2009		bLAStY <blasty@bootmii.org>
 * Copyright (C) 2009		John Kelley <wiidev@kelley.ca>
 *
 * Original license disclaimer:
 * This code is licensed to you under the terms of the GNU GPL, version 2;
 * see file COPYING or http://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
 *
 * Some routines and initialization constants originally came from the
 * "GAMECUBE LOW LEVEL INFO" document and sourcecode released by Titanik
 * of Crazy Nation and the GC Linux project.
*/

#ifndef _CACHE_H
#define _CACHE_H

#include <npll/types.h>
static inline void dcache_flush(const void *p, size_t len) {
	u32 a, b;

	a = (uintptr_t)p & ~0x1fu;
	b = ((uintptr_t)p + len + 0x1fu) & ~0x1fu;

	for ( ; a < b; a += 32)
		asm volatile("dcbst 0,%0" : : "b"(a) : "memory");

	asm volatile("sync ; isync" ::: "memory");
}

static inline void dcache_invalidate(void *p, size_t len) {
	u32 a, b;

	a = (uintptr_t)p & ~0x1fu;
	b = ((uintptr_t)p + len + 0x1fu) & ~0x1fu;

	for ( ; a < b; a += 32)
		asm volatile("dcbi 0,%0" : : "b"(a) : "memory");

	asm volatile("sync ; isync" ::: "memory");
}

static inline void dcache_flush_invalidate(void *p, size_t len) {
	u32 a, b;

	a = (uintptr_t)p & ~0x1fu;
	b = ((uintptr_t)p + len + 0x1fu) & ~0x1fu;

	for ( ; a < b; a += 32)
		asm volatile("dcbst 0,%0; dcbi 0,%0" : : "b"(a) : "memory");

	asm volatile("sync ; isync" ::: "memory");
}

static inline void dcache_flush_icache_invalidate(const void *p, size_t len) {
	u32 a, b;

	a = (uintptr_t)p & ~0x1fu;
	b = ((uintptr_t)p + len + 0x1fu) & ~0x1fu;

	for ( ; a < b; a += 32)
		asm volatile("dcbst 0,%0 ; sync ; icbi 0,%0" : : "b"(a) : "memory");

	asm volatile("sync ; isync" ::: "memory");
}

static inline void icache_invalidate(const void *p, size_t len) {
	u32 a, b;

	a = (uintptr_t)p & ~0x1fu;
	b = ((uintptr_t)p + len + 0x1fu) & ~0x1fu;

	for ( ; a < b; a += 32)
		asm volatile("icbi 0,%0" : : "b"(a) : "memory");

	asm volatile("sync ; isync" ::: "memory");
}

#define sync() asm volatile("sync; isync" ::: "memory")
#define barrier() asm volatile ("" ::: "memory")

#endif /* _CACHE_H */
