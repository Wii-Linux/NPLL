/*
 * NPLL - Threading
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _THREAD_H
#define _THREAD_H
#include <stdbool.h>
#include <npll/allocator.h>
#include <npll/types.h>

struct threadMutex {
	void *owner;
	uint depth;
};

extern void TH_Lock(struct threadMutex *mutex);
extern void TH_Unlock(struct threadMutex *mutex);

/* Pause starting new callbacks and join other active callbacks before teardown */
extern void TH_Quiesce(void);
extern void TH_Resume(void);
/*
 * Join other callbacks, then enter a new thread with IRQs and switching disabled.
 * The callback must not return. The calling thread is abandoned.
 */
extern void __attribute__((noreturn)) TH_Handoff(enum pool_idx pool, void (*callback)(void *), void *data);
extern void TH_Init(void);
extern void TH_BootComplete(void);
extern bool TH_CanBlock(void);
extern void TH_Yield(void);
extern void TH_Sleep(u32 usecs);
/*
 * Caller holds IRQs disabled across testing its condition and this call.
 * Returns with IRQs still disabled. A timeout is a wakeup, not completion.
 */
extern void TH_WaitLocked(const void *channel, u32 timeoutUsecs);
extern void TH_Wake(const void *channel);
extern void TH_InterruptEnter(void);
extern void TH_InterruptLeave(void);

#endif /* _THREAD_H */
