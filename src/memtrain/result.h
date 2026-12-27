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
	MT_DEFECTIVE,  /* MEM1 is bad without any suspend */
	MT_STUCK       /* a clock left MEM1 bad until the console is powered off */
};

enum mtOutcome {
	MT_NOT_TRIED,
	MT_PASSED,
	MT_FAILED,        /* damage can't be covered */
	MT_VERIFY_FAILED, /* covered on paper, but verification found damage */
	MT_BROKE_MEM1,    /* MEM1 stayed bad at full speed afterwards */
	MT_SKIPPED,       /* known to do that, from the saved map */
	MT_UNSTABLE       /* live: MEM1 doesn't hold its contents while running at it */
};

#define MT_SPEEDS 4

/*
 * Clocks which left MEM1 stuck are kept as one extra word after the addresses in
 * /npll/mem1crpt.inf, which MINI doesn't look at.  With no usable clock to go
 * with it, the map has no entries and an fxdiv of 0.
 */
#define MT_CLOCK_BIT(fxdiv) (1u << ((fxdiv) / 4))

#define MT_DURATION_MIN_DEFAULT 5
#define MT_DURATION_MIN_MAX     60
#define MT_DURATION_MIN_STEP    5

struct mtSpeed {
	uint fxdiv, outcome, words, cycles, bursts;
};

/* one go at training live switching, for the result screen */
#define MT_ATTEMPTS 9

struct mtAttempt {
	uint clocks;     /* PM_LIVE_CLOCK_BIT()s */
	uint flags;      /* PM_RECOVERY_* flags */
	uint passed;
	uint cycles, badCycles;
	uint distinct;   /* different words seen going bad in training */
	/* the worst cycle: bad words, how many MiBs they were in, how many were among the newest writes */
	uint words, mibs, newest;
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
	uint badClocks;      /* MT_CLOCK_BIT()s: from NPLL, clocks to skip */
	uint recorded;       /* set by NPLL once an MT_STUCK result is saved */
	uint live;           /* from NPLL, train live clock switching instead of suspend */
	uint probeWords[2];  /* bad words in the last commit probe: with it, without it */
	uint numAttempts;
	struct mtAttempt attempts[MT_ATTEMPTS];

	/*
	 * A struct pm_recovery_map: the result, valid if status == MT_PASS (and on the
	 * way in, the saved map to add to).  For live training, it's a live map.
	 */
	uint map[4 + PM_MAX_WORDS] __attribute__((aligned(32)));
};

#endif /* _MEMTRAIN_RESULT_H */
