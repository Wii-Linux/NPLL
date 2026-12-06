/*
 * NPLL - MEM1 suspend training - results
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _MEMTRAIN_RESULT_H
#define _MEMTRAIN_RESULT_H

#include <npll/types.h>
#include "../../external/mini/recovery.h"

/*
 * Low MEM2, below the training program and far from anything NPLL or IOS puts in
 * MEM2 early on
 */
#define MT_RESULT_BASE    0x90080000u
#define MT_MAGIC_PENDING  0x4d54504e  /* 'MTPN': NPLL started a training */
#define MT_MAGIC_DONE     0x4d545253  /* 'MTRS': there's a result to show */

enum mtStatus {
	MT_PASS,       /* map is usable */
	MT_UNUSABLE,   /* no idle clock works */
	MT_DEFECTIVE   /* MEM1 is bad without any suspend */
};

enum mtOutcome {
	MT_NOT_TRIED,
	MT_PASSED,
	MT_FAILED,        /* damage can't be covered */
	MT_VERIFY_FAILED  /* covered on paper, but verification found damage */
};

#define MT_SPEEDS 4

#define MT_DURATION_MIN_DEFAULT 5
#define MT_DURATION_MIN_MAX     60
#define MT_DURATION_MIN_STEP    5

struct mtSpeed {
	uint fxdiv, outcome, words, cycles, bursts;
};

struct mtResult {
	uint magic;
	enum mtStatus status;
	int bootIOS;
	uint seconds;
	int saveError;           /* set by NPLL if saving failed */
	uint saveStep;
	struct mtSpeed speed[MT_SPEEDS];
	uint append;     /* from NPLL, add to the saved map, which is in map[] */
	uint seeded;     /* entries of the saved map the result was built on */
	uint durationMin;    /* from NPLL, how long to train at each clock */
	uint largePriority;  /* from NPLL, only try the longer suspends */

	/*
	 * A struct pm_recovery_map: the result, valid if status == MT_PASS (and on the
	 * way in, the saved map to add to)
	 */
	uint map[4 + PM_MAX_WORDS] __attribute__((aligned(32)));
};

#endif /* _MEMTRAIN_RESULT_H */
