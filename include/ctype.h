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

extern int isdigit(int ch);
extern int isxdigit(int ch);
extern int islower(int ch);
extern int isupper(int ch);
extern int isalpha(int ch);
extern int isalnum(int ch);
extern int isblank(int ch);
extern int isspace(int ch);
extern int ispunct(int ch);
extern int toupper(int ch);
extern int tolower(int ch);

#endif /* _CTYPE_H */
