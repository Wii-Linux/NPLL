/*
 * NPLL - libc - string
 *
 * Copyright (C) 2025-2026 Techflash
 *
 * Based on code from EverythingNet:
 * Copyright (C) 2023-2025 Techflash
 */
#include <stddef.h>

/* attribute helpers: -ffreestanding disables builtin knowledge of these */
#define _STR_PURE __attribute__((pure, nonnull))
#define _STR_NONNULL __attribute__((nonnull))

extern int _STR_PURE memcmp(const void *s1, const void *s2, size_t n);
extern void * _STR_NONNULL memcpy(void *dest, const void *src, size_t n);
extern void * _STR_NONNULL memmove(void *dest, const void *src, size_t n);
extern void * _STR_NONNULL memset(void *s, int c, size_t len);
extern void * _STR_PURE memchr(const void *s, int c, size_t n);
extern char * _STR_NONNULL strcat(char *dest, const char *src);
extern int _STR_PURE strcmp(const char *str1, const char *str2);
extern int _STR_PURE strncmp(const char *str1, const char *str2, size_t n);
extern int _STR_PURE strcasecmp(const char *str1, const char *str2);
extern int _STR_PURE strncasecmp(const char *str1, const char *str2, size_t n);
extern char * _STR_NONNULL strcpy(char *dest, const char *src);
extern size_t _STR_PURE strlen(const char *str);
extern size_t _STR_PURE strnlen(const char *str, size_t maxlen);
extern char * _STR_PURE strchr(const char *s, int c);
extern char * _STR_PURE strrchr(const char *s, int c);
extern char * _STR_PURE strstr(const char *haystack, const char *needle);
extern char * __attribute__((malloc, nonnull)) strdup(const char *s);
