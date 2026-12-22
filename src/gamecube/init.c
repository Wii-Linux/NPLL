/*
 * NPLL - GameCube Init
 *
 * Copyright (C) 2025-2026 Techflash
 */

#define MODULE "GCN"
#include <npll/image.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/flipper/vi.h>
#include <npll/init.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/panic.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/tiny_usbgecko.h>
#include <npll/types.h>

enum gcnRev H_GCNRev = 0;
bool H_GCNIsDevkit = false;
char *H_GCNIPLRev = NULL;

static __attribute__((noreturn)) void gamecubeReboot(void) {
	/* try a PI reset */
	PI_RESET = 0x00;

	/* wacky, just hang */
	while (1);
}

static __attribute__((noreturn)) void gamecubePanic(const char *str) {
	(void)str;

	mdelay(2500);

	gamecubeReboot();
}

static __attribute__((noreturn)) void gamecubeExit(void) {
	void (*stub)(void);

	IRQ_Disable();
	H_PrepareForExecEntry();
	H_VIBlack();
	stub = (void (*)(void))(MEM1_CACHED_BASE + 0x1800);
	stub();
	__builtin_unreachable();
}

static struct platOps gamecubePlatOps = {
	.panic = gamecubePanic,
	.debugWriteChar = NULL,
	.debugWriteStr = NULL,
	.reboot = gamecubeReboot,
	.shutdown = NULL,
	.exit = NULL,
	.ejectDisc = NULL
};

void __attribute__((noreturn)) H_InitGameCube(void) {
	u32 *sig;
	vu32 *dicmdbuf0;

	/* we want to load GameCube drivers */
	D_DriverMask = DRIVER_ALLOW_GAMECUBE;

	/* set plat ops */
	H_PlatOps = &gamecubePlatOps;

	/* debug console */
	H_TinyUGInit();

	sig = (u32 *)(MEM1_CACHED_BASE + 0x1804);
	/* ASCII 'STUBHAXX' */
	if ((*sig++ == 0x53545542 || *sig++ == 0x53545542) && *sig == 0x48415858) {
		log_puts(LOG_INFO, "Detected Swiss-compatible reload stub");
		H_PlatOps->exit = gamecubeExit;
	}

	/*
	 * Hollywood w/ stock BC/MIOS keeps the DVD video disable bit in HW_COMPAT
	 * set.  Flipper has no such mechanism, so if DVD video read commands get
	 * filtered, it is definitive proof that this is a Hollywood SoC.  If they
	 * don't, it isn't necessarily proof that this is Flipper; cMIOS/cBC might
	 * have disabled the protection.  It would be extremely silly if they did, but
	 * it is possible, so just keep the initial guess that it's Flipper if the
	 * write does go through.
	 */
	dicmdbuf0 = (vu32 *)(FLIPPER_DI_BASE + 0x8);
	/* DVD read */
	*dicmdbuf0 = 0xd0000000; sync();
	/* the write was blocked, this is Hollywood */
	if (*dicmdbuf0 != 0xd0000000)
		H_ConsoleInfo.soc = SOC_TYPE_HOLLYWOOD;

	/*
	 * If we have a Hollywood SoC and Broadway CPU, it's reasonable to assume that
	 * this is effectively certain to be a Wii now.  No known hardware has
	 * Hollywood and Broadway whilst belonging to the GameCube family.  We can get
	 * further evidence once the EXI driver is up and tries to read the IPL ROM,
	 * but we're not there quite yet.  It'll load in just a moment, but not quite
	 * yet.  If we just have Broadway but not (necessarily) Hollywood, it could
	 * either be a Broadway Evaluation Board, or a Wii with cBC/cMIOS; we can't
	 * tell the difference, so don't try to guess.
	 */
	if (H_ConsoleInfo.soc == SOC_TYPE_HOLLYWOOD && H_ConsoleInfo.cpu == CPU_TYPE_BROADWAY)
		H_ConsoleInfo.physConsole = CONSOLE_TYPE_WII;

	/* kick off the real init */
	I_InitCommon();

	gamecubePanic("I_InitCommon should not return");
	__builtin_unreachable();

}

IMAGE_ENTRY(H_InitGameCube, NULL);
