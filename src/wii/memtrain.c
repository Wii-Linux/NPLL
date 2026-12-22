/*
 * NPLL - Wii - MEM1 suspend training
 *
 * Copyright (C) 2026 Techflash
 *
 * The training itself is a separate program in MEM2 (src/memtrain/).  This is
 * just the half that glues around it to the rest of NPLL.
 */

#define MODULE "memtrain"

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/flipper/vi.h>
#include <npll/fs.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/log_internal.h>
#include <npll/lowimage.h>
#include <npll/memtrain.h>
#include <npll/panic.h>
#include <npll/thread.h>
#include <npll/timer.h>
#include <npll/utils.h>
#include <npll/video.h>
#include "../fs/sffs.h"
#include "../memtrain/result.h"
#include "ios_fs.h"
#include "ios_ipc.h"
#include "mini_ipc.h"

#define MAP_DIR   "/npll"
#define MAP_PATH  "/npll/mem1crpt.inf"
/* the IOS used for saving */
#define SAVE_IOS  9
/* header, addresses, and the bad clocks */
#define MAP_MAX   (sizeof(struct pm_recovery_map) + 4 * PM_MAX_WORDS + 4)
/* where NPLL's own load image sits, and is entered */
#define NPLL_ENTRY (MEM1_CACHED_BASE + 0x4000u)

static u8 mapFile[MAP_MAX] __attribute__((aligned(32)));

#ifndef EMBEDDED
extern const u8 __memtrain_bin_start[], __memtrain_bin_end[];

static struct mtResult result __attribute__((aligned(32)));
static bool haveResult;
/* the map found on NAND at boot, which training can add to */
static u32 savedMap[4 + PM_MAX_WORDS];
static bool haveSavedMap;
static u32 savedBadClocks;
static bool appendRequested;
/* chosen on the intro menu */
static u32 durationMin = MT_DURATION_MIN_DEFAULT;
static bool largePriority;

static void __attribute__((noreturn)) restartNPLL(void) {
	log_puts(LOG_INFO, "Restarting NPLL");
	IRQ_Disable();
	dcache_flush((const void *)MEM1_CACHED_BASE, H_MEM1Size);
	icache_invalidate((void *)MEM1_CACHED_BASE, H_LowImageEnd - MEM1_CACHED_BASE);

	asm volatile("mtlr %0; blr" :: "r"(NPLL_ENTRY));
	__builtin_unreachable();
}

void H_MemTrainEarly(void) {
	struct mtResult *shared = (struct mtResult *)MT_RESULT_BASE;

	if (shared->magic != MT_MAGIC_DONE)
		return;
	memcpy(&result, shared, sizeof(result));
	/* only ever shown once */
	shared->magic = 0;
	dcache_flush(shared, sizeof(*shared));
	haveResult = true;
	/* the IOS we first started under, in case we were started again without it */
	H_ConsoleInfo.wii.bootIOS = result.bootIOS;
}

static bool memTrainHaveResult(void) {
	return haveResult;
}

static void __attribute__((noreturn)) memTrainThread(void *data) {
	u32 size = (u32)(__memtrain_bin_end - __memtrain_bin_start);
	void (*entry)(void) = (void (*)(void))MEMTRAIN_BASE;
	struct mtResult *shared = (struct mtResult *)MT_RESULT_BASE;

	(void)data;
	L_Method = LOG_METHOD_ALL_ODEV;
	log_printf(LOG_INFO, "\x1b[1;1H\x1b[2JMEM1 suspend training is running.\r\n");
	log_puts(LOG_INFO, "The screen stays off until it is finished, then NPLL comes back.");

	/* drop the analog signal once, before PrepareForExecEntry tears the I2C driver down */
	H_VIAnalogKill();
	H_PrepareForExecEntry();
	/* nothing may scan out of or write to memory from here on */
	H_VIDisable();
	IRQ_Disable();

	memset(shared, 0, sizeof(*shared));
	shared->magic = MT_MAGIC_PENDING;
	shared->bootIOS = H_ConsoleInfo.wii.bootIOS;
	shared->durationMin = durationMin;
	shared->largePriority = (uint)largePriority;
	if (appendRequested) {
		shared->append = 1;
		memcpy(shared->map, savedMap, sizeof(savedMap));
		shared->badClocks = savedBadClocks;
	}
	dcache_flush(shared, sizeof(*shared));

	/* we're on a MEM1 stack, so the whole of low MEM2 is ours */
	memcpy((void *)MEMTRAIN_BASE, __memtrain_bin_start, size);
	dcache_flush_icache_invalidate((const void *)MEMTRAIN_BASE, size);
	entry();
	__builtin_unreachable();
}

#endif /* EMBEDDED */

static const char *clockName(u32 fxdiv) {
	switch (fxdiv) {
	case PM_IDLE_DIV_81MHZ: return "81 MHz";
	case PM_IDLE_DIV_101MHZ: return "101.25 MHz";
	case PM_IDLE_DIV_121MHZ: return "121.5 MHz";
	case PM_IDLE_DIV_162MHZ: return "162 MHz";
	case PM_IDLE_DIV_54MHZ: return "54 MHz";
	default: return "?";
	}
}

#ifndef EMBEDDED
static const char *const methodNames[] = { "nothing to repair", "saved words", "saved regions", "ECC lines" };

/* " 81 MHz 121.5 MHz" style, for the menus */
static const char *badClockNames(u32 mask) {
	static const u32 divs[] = { PM_IDLE_DIV_81MHZ, PM_IDLE_DIV_101MHZ, PM_IDLE_DIV_121MHZ, PM_IDLE_DIV_162MHZ };
	static char names[64];
	size_t used = 0;
	uint i;

	names[0] = '\0';
	for (i = 0; i < sizeof(divs) / sizeof(divs[0]) && used < sizeof(names); i++) {
		if (mask & MT_CLOCK_BIT(divs[i]))
			used += (size_t)snprintf(names + used, sizeof(names) - used, "%s%s", used ? ", " : "", clockName(divs[i]));
	}
	return names;
}

static void startTraining(bool append) {
	/* MINI hands us its boundary as a physical address */
	if (!H_ConsoleInfo.wii.mem2Top || (uintptr_t)physToCached(H_ConsoleInfo.wii.mem2Top) < MEMTRAIN_BASE + MEMTRAIN_SIZE + 0x03000000u)
		panic("memtrain: no room in MEM2");

	appendRequested = append && haveSavedMap;
	TH_Handoff(POOL_MEM1, memTrainThread, NULL);
}

static void replaceCB(struct menuEntry *dummy) {
	(void)dummy;
	startTraining(false);
}

static void appendCB(struct menuEntry *dummy) {
	(void)dummy;
	startTraining(true);
}

#define INTRO_TEXT \
"NPLL will test suspending and resuming very rapidly to determine whether or not\n" \
"your console is susceptible to MEM1 corrupting during suspend, and how best to\n" \
"mitigate it if so.  If you skip this process, suspend and resume functionality\n" \
"will still work, but will be less power-efficient than it could be, as\n" \
"downclocking will be skipped.\n" \
"\n" \
"This process will take at least the chosen duration (5 minutes by default).  On\n" \
"healthy consoles (most), it should complete almost immediately after that has\n" \
"elapsed.  On consoles with heavily inconsistent memory corruption that cannot\n" \
"be conclusively identified, it may take much longer; however, this is unlikely.\n" \
"With the default, it will likely take between 5 to 10 minutes.  Small suspends\n" \
"mostly test very short suspends, with a few longer ones mixed in; large\n" \
"suspends only test longer ones (1 second and up), and are slower to converge.\n" \
"Small suspends test many more cycles, and thus catch more failures, but on some\n" \
"consoles, longer suspends can corrupt a bit more memory, so this is provided as\n" \
"an option as well.\n" \
"\n" \
"NPLL must turn off the video output during these tests due to hardware\n" \
"limitations.  You can tell that the test is still running as long as the disc\n" \
"slot LED (or power LED on Wii Mini) is still blinking.  If this LED is stuck on\n" \
"or stuck off for an exteneded period of time and the video signal has not\n" \
"come back, the test may have crashed.  If it is is still blinking, the test is\n" \
"still running.  When the process completes, NPLL will display the results\n" \
"onscreen.  You can watch logs of what's happening via USB Gecko if you have\n" \
"one.\n"

static void durationCB(struct menuEntry *dummy);
static void priorityCB(struct menuEntry *dummy);
static struct menuEntry durationEntry = { .selected = durationCB };
static struct menuEntry priorityEntry = { .selected = priorityCB };

static void updateConfigNames(void) {
	snprintf(durationEntry.name, sizeof(durationEntry.name), "Duration: %u minutes", durationMin);
	snprintf(priorityEntry.name, sizeof(priorityEntry.name), "Priority: %s suspends",
		 largePriority ? "large" : "small");
}

static void durationCB(struct menuEntry *dummy) {
	(void)dummy;
	durationMin += MT_DURATION_MIN_STEP;
	if (durationMin > MT_DURATION_MIN_MAX)
		durationMin = MT_DURATION_MIN_DEFAULT;
	updateConfigNames();
	UI_Redraw();
}

static void priorityCB(struct menuEntry *dummy) {
	(void)dummy;
	largePriority = !largePriority;
	updateConfigNames();
	UI_Redraw();
}

static char introText[320];
static struct menuEntry introBackEntry = { .name = "Back", .selected = UI_UpLevel };
static struct menuEntry replaceEntry = { .selected = replaceCB };

static struct menuEntry appendEntry = { .selected = appendCB };
static struct menuEntry *introEntries[5] = { &introBackEntry };

static void introInit(struct menu *m) {
	const struct pm_recovery_map *map = (const struct pm_recovery_map *)savedMap;
	uint n = 1;

	updateConfigNames();
	introEntries[n++] = &durationEntry;
	introEntries[n++] = &priorityEntry;

	if (haveSavedMap) {
		if (map->fxdiv)
			snprintf(introText, sizeof(introText), "The results of this test have already been saved to your NAND:\r\n%s, %s (%u entries)",
				 clockName(map->fxdiv), map->method < 4 ? methodNames[map->method] : "?", map->count);
		else
			snprintf(introText, sizeof(introText), "No usable idle clock has been saved to your NAND yet.");

		if (savedBadClocks)
			snprintf(introText + strlen(introText), sizeof(introText) - strlen(introText),
				 "\r\nLeft MEM1 stuck until powered off: %s", badClockNames(savedBadClocks));

		strcpy(appendEntry.name, map->fxdiv ? "Append: retest and add to the saved map" :
		       "Continue: train, skipping those clocks");
		introEntries[n++] = &appendEntry;
		strcpy(replaceEntry.name, savedBadClocks ? "Replace: train from scratch, retrying all clocks" :
		       "Replace: train from scratch");
	}
	else {
		strcpy(replaceEntry.name, "Start training");
	}
	introEntries[n++] = &replaceEntry;

	m->numEntries = n;
	m->content = haveSavedMap ? introText : INTRO_TEXT;
}

struct menu UI_MemTrainMenu = {
	.header = "NPLL - MEM1 Suspend Training",
	.footer = FOOTER_CONTROLS,
	.entries = introEntries,
	.numEntries = 1,
	.entryCapacity = 5,
	.init = introInit,
};

/* save using ISFS since our own SFFS driver is read-only */
static struct isfsAttr isfsAttr __attribute__((aligned(32)));
static char isfsPath[64] __attribute__((aligned(32)));

static void setAttr(const char *path) {
	memset(&isfsAttr, 0, sizeof(isfsAttr));
	snprintf(isfsAttr.path, sizeof(isfsAttr.path), "%s", path);
	isfsAttr.ownerPerm = 3;
	isfsAttr.groupPerm = 3;
	isfsAttr.otherPerm = 1;
}

/* account for IOS having a stroke after we just reloaded it */
#define SAVE_ATTEMPTS  20
#define SAVE_SETTLE_MS 1000
#define SAVE_RETRY_MS  250

/* returns 0, or an IOS error with *step saying where */
static int storeMap(u32 *step) {
	const struct pm_recovery_map *map = (const struct pm_recovery_map *)result.map;
	struct pm_recovery_map *record = (struct pm_recovery_map *)mapFile;
	u32 len = 0;
	int fd, ret;

	if (result.status == MT_PASS) {
		len = 16 + 4 * map->count;
		if (map->magic != PM_RECOVERY_MAGIC || len > sizeof(mapFile)) {
			*step = 0;
			return -1;
		}
		memcpy(mapFile, map, len);
	}
	else if (result.badClocks) {
		/* nothing usable, but the clocks to avoid are still worth keeping */
		memset(record, 0, sizeof(*record));
		record->magic = PM_RECOVERY_MAGIC;
		record->method = PM_RECOVERY_NONE;
		len = sizeof(*record);
	}

	if (len && result.badClocks) {
		memcpy(mapFile + len, &result.badClocks, 4);
		len += 4;
	}

	*step = 1;
	ret = ISFS_Init();
	if (ret)
		return ret;

	*step = 2;
	setAttr(MAP_DIR);
	ret = ISFS_CreateDir(&isfsAttr);
	if (ret && ret != ISFS_EEXIST)
		return ret;

	*step = 3;
	setAttr(MAP_DIR);
	ret = ISFS_CreateDir(&isfsAttr);
	if (ret != ISFS_EEXIST)
		return ret ? ret : -1;

	/* nuke old map so we can replace it with the new one */
	*step = 4;
	memset(isfsPath, 0, sizeof(isfsPath));
	snprintf(isfsPath, sizeof(isfsPath), "%s", MAP_PATH);
	ret = ISFS_Delete(isfsPath);
	if (ret && ret != ISFS_ENOENT)
		return ret;

	if (!len)
		return 0;

	*step = 5;
	setAttr(MAP_PATH);
	ret = ISFS_CreateFile(&isfsAttr);
	if (ret)
		return ret;

	*step = 6;
	setAttr(MAP_PATH);
	ret = ISFS_CreateFile(&isfsAttr);
	if (ret != ISFS_EEXIST)
		return ret ? ret : -1;

	*step = 7;
	fd = IOS_Open(isfsPath, IOS_MODE_WRITE);
	if (fd < 0)
		return fd;

	*step = 8;
	ret = IOS_Write(fd, mapFile, len);
	if (ret != (int)len) {
		IOS_Close(fd);
		return ret < 0 ? ret : -1;
	}

	*step = 9;
	return IOS_Close(fd);
}

static int storeMapRetrying(u32 *step) {
	uint attempt;
	int ret = -1;

	mdelay(SAVE_SETTLE_MS);
	for (attempt = 1; attempt <= SAVE_ATTEMPTS; attempt++) {
		ret = storeMap(step);
		if (!ret) {
			ISFS_Shutdown();
			return 0;
		}

		log_printf(LOG_ERROR, "Save attempt %u failed at step %u: %d\r\n", attempt, *step, ret);
		/* start over with a clean slate, also close /dev/fs */
		IOS_Reset();
		mdelay(SAVE_RETRY_MS);
	}
	return ret;
}

static void __attribute__((noreturn)) saveThread(void *data) {
	struct mtResult *shared = (struct mtResult *)MT_RESULT_BASE;
	u32 iosVer = (u32)(uintptr_t)data, step = 0;
	int ret;

	L_Method = LOG_METHOD_ALL_ODEV;
	log_printf(LOG_INFO, "\x1b[1;1H\x1b[2JSaving the MEM1 map through IOS%u...\r\n", iosVer);
	H_PrepareForExecEntry();
	H_VIDisable();

	/* will trash heap data in MEM2 */
	H_WiiReloadIOS(iosVer);

	ret = storeMapRetrying(&step);
	if (ret)
		log_printf(LOG_ERROR, "Saving failed at step %u: %d\r\n", step, ret);
	else
		log_puts(LOG_INFO, "Saved");

	if (ret || result.status == MT_STUCK) {
		/*
		 * show the result again after the restart with the error, so it can be
		 * retried, or to ask for the power off
		 */
		result.recorded = !ret;
		result.saveError = ret;
		result.saveStep = step;
		result.magic = MT_MAGIC_DONE;
		memcpy(shared, &result, sizeof(result));
		dcache_flush(shared, sizeof(*shared));
	}

	restartNPLL();
}

static char resultText[1024];

static void __attribute__((format(printf, 1, 2))) resultAdd(const char *fmt, ...) {
	size_t used = strlen(resultText);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(resultText + used, sizeof(resultText) - used, fmt, ap);
	va_end(ap);
}

static void saveCB(struct menuEntry *dummy);
static void resultInit(struct menu *m);
static struct menuEntry saveEntry = { .selected = saveCB };
static struct menuEntry discardEntry = { .name = "Discard and continue", .selected = UI_UpLevel };
static void powerOffCB(struct menuEntry *dummy) {
	(void)dummy;
	H_PlatOps->shutdown();
}
static struct menuEntry powerOffEntry = { .name = "Power off the console", .selected = powerOffCB };
static struct menuEntry *resultEntries[2];

static void resultInit(struct menu *m) {
	static const char *const outcomes[] = { "not tried", "passed", "too much damage", "failed verification",
						"left MEM1 stuck", "skipped, left MEM1 stuck before" };
	const struct pm_recovery_map *map = (const struct pm_recovery_map *)result.map;
	const struct mtSpeed *s;
	uint i, n = 0;

	resultText[0] = '\0';
	resultAdd("Training took %u seconds.\n\n", result.seconds);

	switch (result.status) {
	case MT_PASS:
		resultAdd("Idle clock for suspend: %s\n", clockName(map->fxdiv));
		resultAdd("Repair after resume: %s (%u entries)\n",
			  map->method < 4 ? methodNames[map->method] : "?", map->count);
		if (result.append)
			resultAdd("Added to the saved map, which had %u entries.\n", result.seeded);
		break;
	case MT_DEFECTIVE:
		resultAdd("MEM1 is DEFECTIVE: it is corrupt even without suspending.\n");
		break;
	case MT_STUCK:
		resultAdd("Switching clocks left part of MEM1 STUCK until the console is powered off.\n");
		resultAdd("Training was stopped.  Power off (rebooting is not enough), then run it again.\n");
		if (result.recorded)
			resultAdd("The clock to avoid has been saved to your NAND.\n");
		else if (!result.saveError)
			resultAdd("The clock to avoid will be saved to your NAND once startup is done.\n");
		break;
	default:
		resultAdd("No idle clock works on this console; suspend will not downclock.\n");
		break;
	}

	resultAdd("\n");
	for (i = 0; i < MT_SPEEDS; i++) {
		s = &result.speed[i];

		if (s->outcome == MT_NOT_TRIED || s->outcome > MT_SKIPPED)
			continue;
		resultAdd("%s: %s - %u words, %u cycles, %u unusual\n", clockName(s->fxdiv),
			  outcomes[s->outcome], s->words, s->cycles, s->bursts);
	}

	if (result.saveError)
		resultAdd("\nSAVING FAILED at step %u, error %d.\n", result.saveStep, result.saveError);

	/* with MEM1 stuck, all that's left is saving that and powering off */
	if (result.status == MT_STUCK) {
		if (!result.recorded && result.saveError) {
			strcpy(saveEntry.name, "Retry saving");
			resultEntries[n++] = &saveEntry;
		}
		resultEntries[n++] = &powerOffEntry;
	}
	else {
		snprintf(saveEntry.name, sizeof(saveEntry.name), "%s", result.status == MT_PASS ?
			 "Save to NAND and restart NPLL" : result.badClocks ?
			 "Save the clocks to avoid and restart NPLL" : "Remove any saved map and restart NPLL");
		resultEntries[n++] = &saveEntry;
		resultEntries[n++] = &discardEntry;
	}

	m->numEntries = n;
	m->content = resultText;
}

static void startSave(void) {
	int ret;

	ret = H_WiiPreloadIOS(SAVE_IOS);
	if (ret) {
		log_printf(LOG_ERROR, "Can't save: IOS%u preload failed: %d\r\n", SAVE_IOS, ret);
		result.saveError = ret;
		result.saveStep = 0;
		resultInit(&UI_MemTrainResultMenu);
		UI_Invalidate();
		return;
	}

	result.saveError = 0;
	if (H_ConsoleInfo.wii.bootIOS <= 0)
		H_ConsoleInfo.wii.bootIOS = SAVE_IOS;

	TH_Handoff(POOL_MEM1, saveThread, (void *)(uintptr_t)SAVE_IOS);
}

static void saveCB(struct menuEntry *dummy) {
	(void)dummy;
	startSave();
}

struct menu UI_MemTrainResultMenu = {
	.header = "NPLL - MEM1 Suspend Training Result",
	.footer = FOOTER_CONTROLS,
	.entries = resultEntries,
	.numEntries = 0,
	.entryCapacity = 2,
	.init = resultInit,
};

static void memTrainBootDone(void) {
	/* failures are left for the user to retry */
	if (!haveResult || result.status != MT_STUCK || result.recorded || result.saveError)
		return;

	/* as for a menu action; only returns if the save couldn't be started */
	TH_Quiesce();
	startSave();
	TH_Resume();
}

#endif /* EMBEDDED */

static void memTrainLoadMap(void) {
	const struct pm_recovery_map *map = (const struct pm_recovery_map *)mapFile;
	struct ipc_request_mini req;
	ssize_t size, got, base;
	int fd;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII || H_ConsoleInfo.physConsole != CONSOLE_TYPE_WII || FS_Mounted != &FS_SFFS)
		return;

	fd = FS_Open(MAP_PATH);
	if (fd < 0) {
		log_puts(LOG_WARNING, "No MEM1 map saved: suspend won't downclock until training has been run");
		return;
	}

	size = FS_GetSize(fd);
	if (size < 16 || size > (ssize_t)sizeof(mapFile)) {
		log_printf(LOG_ERROR, "MEM1 map has a bad size: %d\r\n", (int)size);
		FS_Close(fd);
		return;
	}
	got = FS_Read(fd, mapFile, (size_t)size);
	FS_Close(fd);
	base = (ssize_t)(sizeof(*map) + 4 * map->count);
	if (got != size || map->magic != PM_RECOVERY_MAGIC || map->count > PM_MAX_WORDS ||
	    (size != base && size != base + 4)) {
		log_puts(LOG_ERROR, "MEM1 map is unreadable or corrupt, ignoring it");
		return;
	}
#ifndef EMBEDDED
	memcpy(savedMap, mapFile, (size_t)base);
	savedBadClocks = 0;
	if (size != base)
		memcpy(&savedBadClocks, mapFile + base, 4);
	haveSavedMap = true;
#endif

	if (!map->fxdiv) {
		log_puts(LOG_WARNING, "No usable idle clock saved: suspend won't downclock");
		return;
	}

	if (MINI_IPCExchange(&req, IPC_MINI_CODE_PM_SUPPORTED, 400, 3, 0) != MINI_OK ||
	    req.args[0] != IPC_MINI_PM_MAGIC || req.args[1] < IPC_MINI_PM_VERSION_MEM1MAP) {
		log_puts(LOG_ERROR, "This MINI can't take a MEM1 map");
		return;
	}

	dcache_flush(mapFile, (size_t)size);
	if (MINI_IPCExchange(&req, IPC_MINI_CODE_PM_LOAD_MEM1MAP, 400, 3, 1, (u32)(uintptr_t)virtToPhys(mapFile)) != MINI_OK || req.args[0] != 1) {
		log_puts(LOG_ERROR, "MINI rejected the MEM1 map");
		return;
	}
	log_printf(LOG_INFO, "MEM1 map loaded: suspend idle at %s, %u entries to repair\r\n",
		   clockName(map->fxdiv), map->count);
}

void memTrainSetHooks(void) {
	H_MemTrainLoadMap = memTrainLoadMap;
#ifndef EMBEDDED
	H_MemTrainHaveResult = memTrainHaveResult;
	H_MemTrainBootDone = memTrainBootDone;
	H_MemTrainMenu = &UI_MemTrainMenu;
	H_MemTrainResultMenu = &UI_MemTrainResultMenu;
#endif
}
