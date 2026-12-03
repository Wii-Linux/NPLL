/*
 * NPLL - libc - ctype
 *
 * Copyright (C) 2026 Techflash
 *
 * Based on code from EverythingNet:
 * Copyright (C) 2023-2025 Techflash
 */

#ifndef _CTYPE_H
#define _CTYPE_H

extern int __attribute__((const)) isdigit(int ch);
extern int __attribute__((const)) isxdigit(int ch);
extern int __attribute__((const)) islower(int ch);
extern int __attribute__((const)) isupper(int ch);
extern int __attribute__((const)) isalpha(int ch);
extern int __attribute__((const)) isalnum(int ch);
extern int __attribute__((const)) isblank(int ch);
extern int __attribute__((const)) isspace(int ch);
extern int __attribute__((const)) ispunct(int ch);
extern int __attribute__((const)) toupper(int ch);
extern int __attribute__((const)) tolower(int ch);

#endif /* _CTYPE_H */
