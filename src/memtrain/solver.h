/*
 * NPLL - MEM1 suspend training - damage lists and strategy solver
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _MEMTRAIN_SOLVER_H
#define _MEMTRAIN_SOLVER_H

#include <npll/types.h>
#include "../../external/mini/recovery.h"

/* success conditions are only acted on after this long at one clock... */
#define SOLVER_MIN_SECONDS  60
/* ...and once nothing new has shown up for this many cycles (500 normally) */
extern uint solverQuietCycles;
/* what each strategy has room for */
extern uint solverLimits[];

/* in order of preference: cheapest for Starlet first */
enum solverStrategy {
	STRAT_WORDS,
	STRAT_FULL,
	STRAT_ECC,
	STRAT_COUNT
};

enum solverFail {
	FAIL_NONE,
	FAIL_TOO_LARGE,    /* a single cycle (or a single ECC line) is more than can be handled */
	FAIL_INCONSISTENT, /* each cycle fits, the union over all cycles doesn't */
	FAIL_NO_DATA       /* the map being added to doesn't say enough for this one */
};

enum solverVerdict {
	VERDICT_CONTINUE,
	VERDICT_PASS,
	VERDICT_FAIL
};

struct solverStats {
	uint cycles;
	uint cycleWords, cycleLines, cycleRegions;
	uint newWords, newLines, newRegions;
	uint words, lines, regions, multiBitLines;
	uint overflow;
	enum solverFail fail[STRAT_COUNT];
	uint quiet[STRAT_COUNT];
};

extern struct solverStats solverStats;

extern void solverReset(void);
/*
 * Start from what an earlier map already covers, straight after solverReset().  A map
 * only records what to repair, so strategies needing more than that are ruled out.
 */
extern void solverSeed(const struct pm_recovery_map *map);
extern void solverCycleBegin(void);
/* addresses must be passed in ascending order within a cycle; returns 1 if never seen before */
extern int solverBadWord(u32 phys, u32 xorBits);
extern void solverCycleEnd(void);
/* method is set to a PM_RECOVERY_* value on VERDICT_PASS */
extern enum solverVerdict solverVerdict(uint elapsedSeconds, uint *method);
extern void solverBuildMap(uint method, struct pm_recovery_map *map);
/* words that have only ever been bad once: many of them mean more are likely unseen */
extern uint solverSingletons(void);
/* iterate the word list in no particular order: returns 0 past the end */
extern int solverWord(uint *iter, u32 *phys, uint *xorBits, uint *hits);
/*
 * Iterate the word list by ascending address: *next starts at 0, returns 0 past the
 * end.  firstCycle counts from 1 at the last solverReset().
 */
extern int solverNextWord(uint *next, u32 *phys, uint *xorBits, uint *hits, uint *firstCycle);

#endif /* _MEMTRAIN_SOLVER_H */
