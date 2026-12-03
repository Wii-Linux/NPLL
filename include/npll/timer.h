/*
 * NPLL - Timing
 *
 * Copyright (C) 2025 Techflash
 */

#ifndef _TIMER_H
#define _TIMER_H

#include <stdbool.h>
#include <npll/thread.h>
#include <npll/types.h>

/* get the timebase */
static inline u64 mftb(void) {
	u32 hi, hi2, lo;
	hi = hi2 = lo = 0;

	do {
		asm volatile("mftbu %0" : "=r"(hi));
		asm volatile("mftb  %0" : "=r"(lo));
		asm volatile("mftbu %0" : "=r"(hi2));
	/* avoid rollover */
	} while (hi != hi2);

	return (u64)(((u64)hi << 32) | lo);
}

static inline void mtdec(u32 val) {
	asm("mtdec	%0" : : "r" (val));
}

extern void udelay(u32 usec);
#define mdelay(ms) udelay((u32)(ms) * 1000u)
#define usleep(us) TH_Sleep(us)
#define msleep(ms) usleep((u32)(ms) * 1000u)
#define sleep(s) msleep((u32)(s) * 1000u)
extern void T_Init(void);
extern void T_EnableEvents(void);
extern bool T_HasElapsed(u64 startTB, u32 usecSince);
/*
 * microseconds elapsed since the timebase value [startTB], saturating.
 * u32 keeps this free of the 64-bit division helpers; the range is still
 * ~71s at Wii timebase, far more than any span worth measuring.
 */
extern u32 T_ElapsedUsecs(u64 startTB);
extern void T_QueueEvent(u32 fireInUsecs, void (*callback)(void *), void *cbData);
extern void T_QueueRepeatingEvent(u32 periodUsecs, void (*callback)(void *), void *cbData);
extern void T_CancelEvent(void (*callback)(void *), void *cbData);
extern void T_CancelRepeatingEvent(void (*callback)(void *), void *cbData);
extern void T_DECHandler(void);

#endif /* _TIMER_H */
