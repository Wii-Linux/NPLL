/*
 * NPLL - Top-Level Init
 *
 * Copyright (C) 2025-2026 Techflash
 */

#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/config.h>
#include <npll/console.h>
#include <npll/cpu.h>
#include <npll/drivers.h>
#include <npll/exceptions.h>
#include <npll/fs.h>
#include <npll/image.h>
#include <npll/init.h>
#include <npll/irq.h>
#include <npll/log_internal.h>
#include <npll/lowimage.h>
#include <npll/memtrain.h>
#include <npll/menu.h>
#include <npll/output.h>
#include <npll/panic.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/types.h>
#include <npll/utils.h>
#include <npll/usb.h>
#include <string.h>

struct consoleInfo H_ConsoleInfo = { };
struct platOps *H_PlatOps = NULL;
u32 H_MEM1Size = MEM1_SIZE_GCN;
u32 H_MEM2Size = 0;

extern void mainLoop(void);

#ifdef EMBEDDED_CONFIG
/* the libogc-style argv slot in entry.S, which the loader fills in */
struct loaderArgv {
	u32 magic;
	const char *cmdline;
	u32 length;
};
extern u8 __argv[];

char C_LaunchPath[256];

static void captureLaunchPath(void) {
	/* .init isn't relocated with the rest of us */
	const struct loaderArgv *argv = (const struct loaderArgv *)(__argv - H_RelocBias);
	u32 phys, len;

	if (argv->magic != 0x5f617267) /* "_arg" */
		return;

	phys = (u32)(uintptr_t)virtToPhys(argv->cmdline);
	len = argv->length;
	if (len > sizeof(C_LaunchPath))
		len = sizeof(C_LaunchPath);

	if (phys >= MEM2_PHYS_BASE && phys < MEM2_PHYS_BASE + H_MEM2Size) {
		/* not mapped on Wii yet, H_InitWii sets up the same mapping again */
		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
			setbat(2, SETBAT_TYPE_BOTH, MEM2_CACHED_BASE | 0x1fff, MEM2_PHYS_BASE | 2);
	}
	else if (!phys || phys >= H_MEM1Size)
		return;

	memcpy(C_LaunchPath, physToCached(phys), len);
	/* only the first argument is of any use, and it has to be whole */
	if (!memchr(C_LaunchPath, '\0', len))
		C_LaunchPath[0] = '\0';
}
#endif

/* bring in the code for the console we detected, and hand over to it */
static void __attribute__((noreturn)) loadPlatform(enum imageId id) {
	void (*entry)(void);

#ifdef EMBEDDED_CONFIG
	/* before anything else gets a chance to write over it */
	captureLaunchPath();
#endif

	/* nothing to panic through yet */
	if (D_ImageLoadBoot(id) || !(entry = D_ImageInit(id)))
		while (1);
	entry();
	__builtin_unreachable();
}

void __attribute__((noreturn)) init(void) {
	u32 hw_version, lt_chiprevid;

	/* Initialize super early in-memory logging */
	L_Init();

	/*
	 * Alright, first thing's first.  What console are we?
	 * This is actually not a trivial question to answer.
	 * The algorithm I came up with (improvements welcome), is:
	 * 1. Check HW_VERSION.
	 * 2. Is it nonsense?  If so, we must be a GameCube.  Otherwise continue.
	 * 3. Check LT_CHIPREVID.
	 * 4. Is it nonsense?  If so (and we know HW_VERSION is valid from above),
	 *    then we must be a Wii (or vWii).  If it's valid, continue.
	 * 5. Is LT_PIMCOMPAT non-zero?  If so, it must be a Wii U in Wii U mode.
	 *    If not, it must be a Wii U in vWii mode.
	 */
	hw_version = HW_VERSION;
	/* all SoCs have PI_CHIPID, so record it */
	H_ConsoleInfo.flipperRev = PI_CHIPID;

	switch (hw_version) {
	/* TODO: more valid types known to exist, including one that's 0; should gather more info */
	case HW_VERSION_PROD_HOLLYWOOD:
	case HW_VERSION_PROD_BOLLYWOOD: {
		H_ConsoleInfo.hwCfg = CONSOLE_TYPE_WII;
		H_ConsoleInfo.physConsole = CONSOLE_TYPE_WII;
		H_ConsoleInfo.soc = SOC_TYPE_HOLLYWOOD;
		H_ConsoleInfo.hlwdRev = hw_version;
		break;
	}
	default: {
		H_ConsoleInfo.hwCfg = CONSOLE_TYPE_GAMECUBE;
		H_ConsoleInfo.physConsole = CONSOLE_TYPE_GAMECUBE;
		H_ConsoleInfo.soc = SOC_TYPE_FLIPPER;
		break;
	}
	}

	/* it's a GameCube, there is nothing else to determine */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE) {
		M_ScrapeMIConfig();
		H_ConsoleInfo.gcn.variant = H_MEM1Size == MEM1_SIZE_TDEV ?
			GCN_VARIANT_ANY_48M : H_MEM1Size == MEM1_SIZE_GCN ?
			GCN_VARIANT_ANY_24M : GCN_VARIANT_UNKNOWN;

		_log_puts(LOG_INFO, "INIT", (H_ConsoleInfo.gcn.variant == GCN_VARIANT_ANY_48M) ?
			"Detected hardware: Nintendo GameCube (GDEV/GBOX/TDEV)" : H_ConsoleInfo.gcn.variant == GCN_VARIANT_ANY_24M ?
			"Detected hardware: Nintendo GameCube (DOL-001/DOL-101/NR Reader/NPDP Reader)" : "Detected hardware: Nintendo GameCube (unknown)");
		T_Init();
		CPU_Init();
		loadPlatform(IMG_gcn);
		__builtin_unreachable();
	}

	/* it might be a Wii or a Wii U... check LT_CHIPREVID */
	lt_chiprevid = LT_CHIPREVID;

	/*
	 * Quick check, do we even have the magic signature?  If not, it's certainly a Wii...
	 * or Wii U in vWii mode whilst we don't have perms in AHBPROT, which works almost
	 * the same way (short of one minor GPIO quirk), but we can still detect that
	 * once we've gained AHBPROT perms in H_InitWii.
	 */
	if ((lt_chiprevid & 0xFFFF0000) != 0xCAFE0000) {
		_log_puts(LOG_INFO, "INIT", "Detected hardware: Nintendo Wii");
detectedWii:
		M_ScrapeMIConfig();
		/* Pessimistic guess; once we perms in AHBPROT we can extract it from the DDR controller */
		H_MEM2Size = MEM2_SIZE_WII;
		H_ConsoleInfo.wii.variant = (hw_version & 0xf0) == 0x20 ? WII_VARIANT_ANY_BW : WII_VARIANT_ANY_HW;
		T_Init();
		CPU_Init();
		loadPlatform(IMG_wii);
		__builtin_unreachable();
	}

	/* it's a Wii U, check if we're in vWii compat mode */
	/* if LT_PIMCOMPAT == 0, we probably don't have AHBPROT fully set yet; guess vWii */
	if (LT_PIMCOMPAT && !(LT_PIMCOMPAT & LT_PIMCOMPAT_PPC_COMPAT)) {
		H_ConsoleInfo.hwCfg = CONSOLE_TYPE_WII_U;
		H_ConsoleInfo.physConsole = CONSOLE_TYPE_WII_U;
		H_ConsoleInfo.soc = SOC_TYPE_LATTE;
		H_MEM1Size = MEM1_SIZE_WIIU;
		H_MEM2Size = MEM2_SIZE_WIIU;
		H_ConsoleInfo.hlwdRev = hw_version;
		H_ConsoleInfo.latteRev = lt_chiprevid;
		/* we don't detect Wii U stuff yet, just assume retail */
		H_ConsoleInfo.wiiu.variant = WII_U_VARIANT_ANY_RETAIL;
		L_MoveToWiiUMEM2();
		_log_puts(LOG_INFO, "INIT", "Detected hardware: Nintendo Wii U (native)");
		T_Init();
		CPU_Init();
		loadPlatform(IMG_wiiu);
		__builtin_unreachable();
	}
	else {
		_log_puts(LOG_INFO, "INIT", "Detected hardware: Nintendo Wii U (vWii)");
		H_ConsoleInfo.hwCfg = CONSOLE_TYPE_WII;
		H_ConsoleInfo.physConsole = CONSOLE_TYPE_WII_U;
		H_ConsoleInfo.soc = SOC_TYPE_LATTE;
		goto detectedWii;
	}
	__builtin_unreachable();
}

#ifdef EMBEDDED
static void __attribute__((noreturn)) runEmbedded(void) {
#ifdef EMBEDDED_EXIT
	if (!H_PlatOps->exit)
		panic("No loader to exit to");
	TH_Quiesce();
	H_PlatOps->exit();
	panic("Failed to exit to the loader");
#else
	C_BootEmbedded();
	panic("Failed to boot the default entry");
#endif
}
#endif

void __attribute__((noreturn)) I_InitCommon(void) {
	TRACE();
	/* we must have figured it out by now */
	H_SetVarEv(VAREV_MEMCTL);
	O_DebugInit();
	E_Init();
	IRQ_Init();
	IRQ_Enable();
	D_PruneImages();
	M_Init();
	TH_Init();
	B_Init();
	FS_Init();
	#ifndef EMBEDDED
	UI_Init();
	#ifndef DEBUG_ONLY_LOGS
	L_Method = LOG_METHOD_MENU_WINDOW;
	#endif
	#endif
	T_EnableEvents();
	D_Init();
	USB_Start();
	D_WaitForInit();
	TH_BootComplete();
	#ifdef EMBEDDED
	runEmbedded();
	#else
	H_MemTrainBootDone();
	_log_puts(LOG_INFO, "INIT", "Driver initialization done, entering mainLoop");
	mainLoop();
	#endif
	__builtin_unreachable();
}
