/*
 * NPLL - Section placement markers
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _RESIDENT_H
#define _RESIDENT_H

/*
 * Code, data, and state that lives in a source file which is otherwise
 * loadable (a driver, a filesystem, a platform's init code) but must stay in
 * the main binary regardless: RESIDENT.
 *
 * GCC will not put objects of different kinds (function, const, data, bss)
 * in one named section, so every marked object gets its own section, named
 * .resident.<n>, from which GCC derives the right flags for that kind.  The
 * marker is therefore the same for every kind of object; it works on functions, variables, and `static` ones alike.
 *
 * String literals the object uses are not marked by this, they land in
 * .rodata.str*.
 */
#define __SECTION_STR2(x) #x
#define __SECTION_STR(x) __SECTION_STR2(x)
#define RESIDENT __attribute__((section(".resident." __SECTION_STR(__COUNTER__))))

#endif /* _RESIDENT_H */
