/*
 * NPLL - libc - stdlib
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _STDLIB_H
#define _STDLIB_H

/* gets us malloc/free */
#include <npll/allocator.h>
/* for NULL and whatnot */
#include <stddef.h>

typedef int (*qsortCmpFn_t) (const void *, const void *);

extern long strtol(const char *str, char **endPtr, int base);
extern unsigned long strtoul(const char *str, char **endPtr, int base);
extern long long strtoll(const char *str, char **endPtr, int base);
extern unsigned long long strtoull(const char *str, char **endPtr, int base);
extern void qsort(void *base, size_t nel, size_t width, qsortCmpFn_t comp);

#endif /* _STDLIB_H */
