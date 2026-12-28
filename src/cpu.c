/*
 * NPLL - CPU Cleanup
 *
 * Copyright (C) 2026 Techflash
 */

#include "npll/console.h"
#define MODULE "CPU"
#include <npll/cache.h>
#include <npll/cpu.h>
#include <npll/log.h>
#include <npll/utils.h>

static void flushRange(uintptr_t start, size_t size) {
	uintptr_t end = start + size;

	for (; start < end; start += 32)
		asm volatile("dcbf 0,%0" : : "b"(start) : "memory");
}

void CPU_DCacheFlushAll(void) {
	/*
	 * dcbf propagates a matching dirty block through L1 and L2 to memory.
	 * Walking every cacheable RAM address therefore cleans both caches before
	 * either cache is disabled or globally invalidated.
	 */
	flushRange(MEM1_CACHED_BASE, H_MEM1Size);
	if (H_MEM2Size)
		flushRange(MEM2_CACHED_BASE, H_MEM2Size);

	asm volatile("sync; isync" ::: "memory");
}

void CPU_L2Enable(void) {
	u32 l2cr, scratch;

	/* invalidating would throw away any dirty lines, so flush it all out first if it's already on */
	if (mfspr(L2CR) & L2CR_L2E) {
		/* the flush walks all of MEM2, which may not be (fully) mapped this early */
		if (H_MEM2Size)
			setbat(2, SETBAT_TYPE_DATA, MEM2_CACHED_BASE | 0x1fff, MEM2_PHYS_BASE | 2);
		if (H_MEM2Size > 0x10000000)
			setbat(3, SETBAT_TYPE_DATA, (MEM2_CACHED_BASE + 0x10000000) | 0x1fff,
				(MEM2_PHYS_BASE + 0x10000000) | 2);
		CPU_L2Disable();
	}

	/* invalidate and enable L2$ */
	log_puts(LOG_VERBOSE, "disable L1I$");
	mtspr(HID0, mfspr(HID0) & ~HID0_ICE); sync();
	log_puts(LOG_VERBOSE, "disabling");
	mtspr(L2CR, 0); sync();
	l2cr = L2CR_L2I;
	log_puts(LOG_VERBOSE, "invalidating");
	asm volatile(
		"mtspr 1017, %0\n" /* L2CR */
		"wait_inval_enable:\n"
		"mfspr %0, 1017\n" /* L2CR */
		"andi. %1, %0, 1\n" /* L2IP */
		"cmplwi %1, 0\n"
		"bne wait_inval_enable\n"
		: "+r"(l2cr), "=r"(scratch)
	);

	mtspr(L2CR, L2CR_L2I); sync();
	log_puts(LOG_VERBOSE, "waiting on inval");
	while (mfspr(L2CR) & L2CR_L2IP) barrier();
	log_puts(LOG_VERBOSE, "disabling");
	mtspr(L2CR, 0); sync();
	log_puts(LOG_VERBOSE, "enabling");
	mtspr(L2CR, L2CR_L2E);
	log_puts(LOG_VERBOSE, "enabling L1I$");
	mtspr(HID0, mfspr(HID0) | HID0_ICE); sync();
}

void CPU_L2Disable(void) {
	CPU_DCacheFlushAll();

	/* L2I must only be asserted while L2 is disabled. */
	mtspr(L2CR, 0); sync();
	mtspr(L2CR, L2CR_L2I); sync();
	while (mfspr(L2CR) & L2CR_L2IP) barrier();
	mtspr(L2CR, 0); sync();
}

struct cpuTypePair {
	enum cpuType type;
	const char *name;
};

static struct cpuTypePair _detectCPU(void) {
	u32 pvr = mfspr(PVR);

	switch (pvr) {
	/*
	 * DDx.x labels originally calculated from Swiss, later
	 * from https://github.com/RedBeesRGD/spout/blob/main/include/console_info.h
	 *
	 * Only Gekko DD2.4e and 4.0 ever seen in retail consoles.
	 */
	case 0x00083203: return (struct cpuTypePair){ CPU_TYPE_GEKKO, "Gekko DD2.3a/2.3ei" };
	case 0x00083213: return (struct cpuTypePair){ CPU_TYPE_GEKKO, "Gekko DD2.3/2.3b/2.3e" };
	case 0x00083204: return (struct cpuTypePair){ CPU_TYPE_GEKKO, "Gekko DD2.4" };
	case 0x00083214: return (struct cpuTypePair){ CPU_TYPE_GEKKO, "Gekko DD2.4e" };
	case 0x00083410: return (struct cpuTypePair){ CPU_TYPE_GEKKO, "Gekko DD4.0" };
	/*
	 * DD1.2 was the first retail revision.  DD1.xi variants not seen in retail.
	 * DD2.0 is the most common revision.
	 */
	case 0x00087100: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.0" };
	case 0x00087110: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.01" };
	case 0x00087102: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.2" };
	case 0x00087112: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.2i" };
	case 0x00087103: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.3" };
	case 0x00087113: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD1.3i" };
	case 0x00087200: return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "Broadway DD2.0" };
	/* Only DD2.1 seen in retail */
	case 0x70010100: return (struct cpuTypePair){ CPU_TYPE_ESPRESSO, "Espresso DD1.0" };
	case 0x70010200: return (struct cpuTypePair){ CPU_TYPE_ESPRESSO, "Espresso DD2.0" };
	case 0x70010201: return (struct cpuTypePair){ CPU_TYPE_ESPRESSO, "Espresso DD2.1" };
	/* Intentionally fall through for unknown CPUs */
	}

	/*
	 * Well crap.  What in the world are we running on?
	 * Make a best guess based on the base part of the PVR.
	 * If that fails, guess based on console type.
	 */
	if ((pvr & 0xfffff000) == 0x00083000)
		return (struct cpuTypePair){ CPU_TYPE_GEKKO, "?? Unknown Gekko" };
	else if ((pvr & 0xfffff000) == 0x00087000)
		return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "?? Unknown Broadway" };
	else if ((pvr & 0xfffff000) == 0x70010000)
		return (struct cpuTypePair){ CPU_TYPE_ESPRESSO, "?? Unknown Espresso" };
	/* yikes */
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE)
		return (struct cpuTypePair){ CPU_TYPE_GEKKO, "?? Unknown (likely?) Gekko" };
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII)
		return (struct cpuTypePair){ CPU_TYPE_BROADWAY, "?? Unknown (likely?) Broadway" };
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U)
		return (struct cpuTypePair){ CPU_TYPE_ESPRESSO, "?? Unknown (likely?) Espresso" };
	/* what in the world?  how did we get here without a valid physConsole?  just panic at this point */
	else
		panic("CPU_Init entered with bogus PVR and bogus physConsole");
}

static void detectCPU(void) {
	struct cpuTypePair cpu = _detectCPU();
	H_ConsoleInfo.cpu = cpu.type;
	H_ConsoleInfo.cpuName = cpu.name;
}

void CPU_Init(void) {
	log_puts(LOG_VERBOSE, "hid");
	/* clean up the CPU state (mainly trying to repair crap libogc does), doesn't really have anywhere better to go */
	/* DPM/NHR/BHT/BTIC on, DCFA/SPD off */
	mtspr(HID0, (mfspr(HID0) & ~(HID0_DCFA | HID0_SPD)) | HID0_DPM | HID0_NHR | HID0_BHT | HID0_BTIC);
	/* we don't care about Paired Singles nor the Write Gather Pipe right now, sorry */
	mtspr(HID2, mfspr(HID2) & ~(HID2_LSQE | HID2_PSE | HID2_WPE));

	/* determine what CPU we actually have */
	detectCPU();

	/* Gekko doesn't have HID4, so gate off GCN here */
	/* ST0/LPE/(nonexistent)PS2_CTL off, L2_CCFI on, L2 Fetch Mode=64B, Bus Pipeline Depth=2, L2 2nd BCO on, L2 configured as 2-deep miss-under-miss cache */
	if (H_ConsoleInfo.cpu != CPU_TYPE_GEKKO)
		mtspr(HID4, (mfspr(HID4) & ~(HID4_ST0 | HID4_LPE | HID4_PS2_CTL)) | HID4_L2_CCFI | HID4_L2FM_64B | HID4_BPD_2 | HID4_BCO | HID4_L2MUM);

	mtmsr(mfmsr() & ~MSR_ME);

	CPU_L2Enable();
}
