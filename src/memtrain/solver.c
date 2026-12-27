/*
 * NPLL - MEM1 suspend training - damage lists and strategy solver
 *
 * Copyright (C) 2026 Techflash
 */

#include "solver.h"

#define LINES    (PM_MEM1_BYTES / PM_LINE_BYTES)
#define REGIONS  (PM_MEM1_BYTES / PM_REGION_BYTES)
/* far above what any strategy can accept, so running out means they have all failed */
#define MAX_ENTRIES 32768
#define SLOTS       65536
#define LINE_MULTI  0xffffu
/* known bad from an earlier map, which bit it was isn't recorded */
#define LINE_SEEDED 0xfffeu

struct wordEntry {
	uint key;  /* address + 1, 0 = empty */
	uint xorBits;
	uint hits;
	uint firstCycle;
};

struct solverStats solverStats;

static struct wordEntry table[SLOTS];
/* per line: 0 = never bad, 1..256 = the one bit ever seen flipped + 1, or LINE_MULTI */
static u16 lineState[LINES];
static u8 regionSeen[REGIONS];
static uint lastLine, lastRegion;

void solverReset(void) {
	uint i;

	for (i = 0; i < SLOTS; i++)
		table[i].key = 0;
	for (i = 0; i < LINES; i++)
		lineState[i] = 0;
	for (i = 0; i < REGIONS; i++)
		regionSeen[i] = 0;
	for (i = 0; i < sizeof(solverStats); i++)
		((u8 *)&solverStats)[i] = 0;
}

void solverCycleBegin(void) {
	solverStats.cycleWords = solverStats.cycleLines = solverStats.cycleRegions = 0;
	solverStats.newWords = solverStats.newLines = solverStats.newRegions = 0;
	lastLine = lastRegion = ~0u;
}

static void noteLine(uint line, uint word, uint xorBits) {
	uint state = lineState[line], bit;

	if (!state) {
		solverStats.lines++;
		solverStats.newLines++;
	}
	if (state == LINE_MULTI)
		return;

	if (xorBits & (xorBits - 1))
		goto multi;
	bit = word * 32 + (uint)__builtin_ctz(xorBits) + 1;
	if (state && state != LINE_SEEDED && state != bit)
		goto multi;
	lineState[line] = (u16)bit;
	return;
multi:
	lineState[line] = LINE_MULTI;
	solverStats.multiBitLines++;
}

int solverBadWord(u32 phys, uint xorBits) {
	uint line = phys / PM_LINE_BYTES, region = phys / PM_REGION_BYTES;
	uint slot = ((phys >> 2) * 0x9e3779b1u) >> 16;

	solverStats.cycleWords++;
	if (line != lastLine) {
		solverStats.cycleLines++;
		lastLine = line;
	}
	if (region != lastRegion) {
		solverStats.cycleRegions++;
		lastRegion = region;
	}

	noteLine(line, (phys % PM_LINE_BYTES) / 4, xorBits);
	if (!regionSeen[region]) {
		regionSeen[region] = 1;
		solverStats.regions++;
		solverStats.newRegions++;
	}

	for (;; slot = (slot + 1) % SLOTS) {
		if (table[slot].key == phys + 1) {
			table[slot].xorBits |= xorBits;
			table[slot].hits++;
			return 0;
		}
		if (!table[slot].key)
			break;
	}
	if (solverStats.words >= MAX_ENTRIES) {
		solverStats.overflow = 1;
		return 0;
	}

	table[slot].key = phys + 1;
	table[slot].xorBits = xorBits;
	table[slot].hits = 1;
	table[slot].firstCycle = solverStats.cycles + 1;
	solverStats.words++;
	solverStats.newWords++;
	return 1;
}

static void seedRegion(u32 phys) {
	if (!regionSeen[phys / PM_REGION_BYTES]) {
		regionSeen[phys / PM_REGION_BYTES] = 1;
		solverStats.regions++;
	}
}

static void seedLine(u32 phys) {
	if (!lineState[phys / PM_LINE_BYTES]) {
		lineState[phys / PM_LINE_BYTES] = LINE_SEEDED;
		solverStats.lines++;
	}

	seedRegion(phys);
}

static void seedWord(u32 phys) {
	uint slot = ((phys >> 2) * 0x9e3779b1u) >> 16;

	for (; table[slot].key; slot = (slot + 1) % SLOTS)
		if (table[slot].key == phys + 1)
			return;

	table[slot].key = phys + 1;
	table[slot].xorBits = 0;
	table[slot].hits = 0;
	table[slot].firstCycle = 0;
	solverStats.words++;
	seedLine(phys);
}

void solverSeed(const struct pm_recovery_map *map) {
	uint i;

	for (i = 0; i < map->count; i++) {
		if (map->addr[i] >= PM_MEM1_BYTES)
			continue;
		switch (map->method & PM_RECOVERY_METHOD_MASK) {
		case PM_RECOVERY_WORDS:
			seedWord(map->addr[i] & ~3u);
			break;
		case PM_RECOVERY_FULL:
			seedRegion(map->addr[i]);
			break;
		case PM_RECOVERY_ECC:
			seedLine(map->addr[i]);
			break;
		default:
			break;
		}
	}

	switch (map->method & PM_RECOVERY_METHOD_MASK) {
	case PM_RECOVERY_WORDS:
		solverStats.fail[STRAT_ECC] = FAIL_NO_DATA;
		break;
	case PM_RECOVERY_FULL:
		solverStats.fail[STRAT_WORDS] = FAIL_NO_DATA;
		solverStats.fail[STRAT_ECC] = FAIL_NO_DATA;
		break;
	case PM_RECOVERY_ECC:
		solverStats.fail[STRAT_WORDS] = FAIL_NO_DATA;
		break;
	default:
		break;
	}
}

static void judge(enum solverStrategy s, uint cycle, uint total, uint limit) {
	if (solverStats.fail[s] != FAIL_NONE)
		return;
	if (cycle > limit)
		solverStats.fail[s] = FAIL_TOO_LARGE;
	else if (total > limit || solverStats.overflow)
		solverStats.fail[s] = FAIL_INCONSISTENT;
}

void solverCycleEnd(void) {
	uint newThings[STRAT_COUNT], s;

	solverStats.cycles++;
	judge(STRAT_WORDS, solverStats.cycleWords, solverStats.words, solverLimits[STRAT_WORDS]);
	judge(STRAT_FULL, solverStats.cycleRegions, solverStats.regions, solverLimits[STRAT_FULL]);
	judge(STRAT_ECC, solverStats.cycleLines, solverStats.lines, solverLimits[STRAT_ECC]);
	if (solverStats.multiBitLines && solverStats.fail[STRAT_ECC] == FAIL_NONE)
		solverStats.fail[STRAT_ECC] = FAIL_TOO_LARGE;

	newThings[STRAT_WORDS] = solverStats.newWords;
	newThings[STRAT_FULL] = solverStats.newRegions;
	newThings[STRAT_ECC] = solverStats.newLines;
	for (s = 0; s < STRAT_COUNT; s++)
		solverStats.quiet[s] = newThings[s] ? 0 : solverStats.quiet[s] + 1;
}

uint solverQuietCycles = 500;
uint solverLimits[STRAT_COUNT] = { PM_MAX_WORDS, PM_MAX_REGIONS, PM_MAX_LINES };

enum solverVerdict solverVerdict(uint elapsedSeconds, uint *method) {
	static const uint methods[STRAT_COUNT] = { PM_RECOVERY_WORDS, PM_RECOVERY_FULL, PM_RECOVERY_ECC };
	uint s;

	/* the current strategy is the cheapest one that hasn't failed */
	for (s = 0; s < STRAT_COUNT; s++)
		if (solverStats.fail[s] == FAIL_NONE)
			break;
	if (s == STRAT_COUNT)
		return VERDICT_FAIL;

	if (elapsedSeconds < SOLVER_MIN_SECONDS || solverStats.quiet[s] < solverQuietCycles)
		return VERDICT_CONTINUE;

	*method = solverStats.words || solverStats.lines || solverStats.regions ? methods[s] : PM_RECOVERY_NONE;
	return VERDICT_PASS;
}

int solverWord(uint *iter, u32 *phys, uint *xorBits, uint *hits) {
	for (; *iter < SLOTS; (*iter)++) {
		if (!table[*iter].key)
			continue;
		*phys = table[*iter].key - 1;
		*xorBits = table[*iter].xorBits;
		*hits = table[*iter].hits;
		(*iter)++;
		return 1;
	}
	return 0;
}

static const struct wordEntry *find(u32 phys) {
	uint slot = ((phys >> 2) * 0x9e3779b1u) >> 16;

	for (; table[slot].key; slot = (slot + 1) % SLOTS)
		if (table[slot].key == phys + 1)
			return &table[slot];
	return 0;
}

int solverNextWord(uint *next, u32 *phys, uint *xorBits, uint *hits, uint *firstCycle) {
	uint a;
	const struct wordEntry *e;

	for (a = *next; a < PM_MEM1_BYTES; a += 4) {
		/* skip whole lines that never had anything */
		if (!lineState[a / PM_LINE_BYTES]) {
			a |= PM_LINE_BYTES - 4;
			continue;
		}
		e = find(a);
		if (!e)
			continue;
		*phys = a;
		*xorBits = e->xorBits;
		*hits = e->hits;
		*firstCycle = e->firstCycle;
		*next = a + 4;
		return 1;
	}
	*next = a;
	return 0;
}

uint solverSingletons(void) {
	uint i, n = 0;

	for (i = 0; i < SLOTS; i++)
		n += table[i].key && table[i].hits == 1;
	return n;
}

/* the caller has made sure the method's strategy hasn't failed, so it fits */
void solverBuildMap(uint method, struct pm_recovery_map *map) {
	uint i = 0, n = 0, phys, xorBits, hits;

	map->magic = PM_RECOVERY_MAGIC;
	map->method = method;
	map->fxdiv = 0;	/* the caller knows which clock this is for */

	switch (method) {
	case PM_RECOVERY_WORDS:
		while (n < solverLimits[STRAT_WORDS] && solverWord(&i, &phys, &xorBits, &hits))
			map->addr[n++] = phys;
		break;
	case PM_RECOVERY_FULL:
		for (i = 0; i < REGIONS && n < solverLimits[STRAT_FULL]; i++)
			if (regionSeen[i])
				map->addr[n++] = i * PM_REGION_BYTES;
		break;
	case PM_RECOVERY_ECC:
		for (i = 0; i < LINES && n < solverLimits[STRAT_ECC]; i++)
			if (lineState[i])
				map->addr[n++] = i * PM_LINE_BYTES;
		break;
	default:
		break;
	}
	map->count = n;
}
