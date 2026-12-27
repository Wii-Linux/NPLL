/*
 * NPLL - MEM1 suspend training
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _MEMTRAIN_H
#define _MEMTRAIN_H

#include <stdbool.h>
#include <npll/menu.h>
#include <npll/types.h>

/* where the payload runs from, must match src/memtrain/payload.ld */
#define MEMTRAIN_BASE 0x90100000u
#define MEMTRAIN_SIZE 0x00600000u

/* these point into the Wii image once it's up */

/* explains the training and offers to start it */
extern struct menu *H_MemTrainMenu;
/* what came out of it, and whether to keep it */
extern struct menu *H_MemTrainResultMenu;

/* points the hooks here */
extern void memTrainSetHooks(void);

/* the menus themselves, in the Wii image */
extern struct menu UI_MemTrainMenu;
extern struct menu UI_MemTrainResultMenu;

/* early in boot, once MEM2 is mapped: checksum our load image, collect a result */
extern void H_MemTrainEarly(void);
extern bool (*H_MemTrainHaveResult)(void);
/* with the drivers up: save anything which can't wait for the user */
extern void (*H_MemTrainBootDone)(void);
/* with SFFS mounted: give a saved MEM1 map to MINI */
extern void (*H_MemTrainLoadMap)(void);
/* give the loaded maps to a MINI which was just started */
extern void (*H_MemTrainSendMaps)(void);

#endif /* _MEMTRAIN_H */
