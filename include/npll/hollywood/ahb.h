/*
 * NPLL - Hollywood Hardware - AHB buffer maintenance
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _HOLLYWOOD_AHB_H
#define _HOLLYWOOD_AHB_H

/*
 * The DMA engines on the Hollywood AHB read and write memory through buffers
 * in the memory interface.  Nothing keeps these coherent with memory, and the
 * CPU cache routines don't touch them.  The values are the client's bit in
 * HW_AHM_RDBI.
 *
 * On anything but a Wii, these do nothing.
 */
enum ahbClient {
	AHB_NAND = 1,
	AHB_AES,
	AHB_SHA1,
	AHB_EHCI,
	AHB_OHCI0,
	AHB_OHCI1,
	AHB_SDHC0,
	AHB_SDHC1
};

/* After the data is in memory and flushed from the cache, before the client reads it */
extern void AHB_FlushTo(enum ahbClient client);

/* After the client has written the data, before the cache is invalidated */
extern void AHB_FlushFrom(enum ahbClient client);

#endif /* _HOLLYWOOD_AHB_H */
