/*
 * NPLL - Config file handling
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _CONFIG_H
#define _CONFIG_H

#include <npll/menu.h>

#define CONFIG_GLOBAL_TIMEOUT BIT(0)
#define CONFIG_GLOBAL_DEFAULT BIT(1)
#define CONFIG_GLOBAL_VI_MODE BIT(2)
#define CONFIG_DEFAULT_PENDING BIT(3)

/* argv[0] from whoever loaded us, empty if they didn't say */
extern char C_LaunchPath[256];

/* parse the built-in config and boot its default entry, only returns if that failed */
extern void C_BootEmbedded(void);

extern int C_Probe(struct menuEntry **entriesOut, int *timeoutOut, uint *defaultOut, uint *globalsOut);

/* Free any heap-allocated state behind a menuEntry produced by C_Probe. */
extern void C_FreeEntryData(struct menuEntry *entry);

#endif /* _CONFIG_H */
