/*
 * NPLL - Console types
 *
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _CONSOLE_H
#define _CONSOLE_H

#include <npll/types.h>
/* XXX: hack around recursive include */
#ifndef BIT
#define BIT(nr) (1u << (nr))
#endif

enum consoleType {
	CONSOLE_TYPE_GAMECUBE = 1,
	CONSOLE_TYPE_WII,
	CONSOLE_TYPE_WII_U
};

/* see comment in soc.h */
enum gcnRev {
	PI_CHIPID_REV_A = 0x046500b0, /* some values pulled from Dolphin */
	PI_CHIPID_REV_B = 0x146500b1,
	PI_CHIPID_REV_C = 0x246500b1 /* only value I've seen on real hardware, YAGCD seems to verify that this is the only retail value */
};

/*
 * https://wiki.wii-linux.org/wiki/Wii_Hardware/Hollywood/Revisions
 * https://github.com/RedBeesRGD/spout/blob/main/include/console_info.h
 */
enum wiiRev {
	HW_VERSION_ES1_0 = 0x00,
	HW_VERSION_ES1_1 = 0x01,
	HW_VERSION_ES1_2 = 0x02,
	HW_VERSION_ES_HOLLYWOOD = 0x10,
	HW_VERSION_PROD_HOLLYWOOD = 0x11,
	HW_VERSION_ES_BOLLYWOOD = 0x20,
	HW_VERSION_PROD_BOLLYWOOD = 0x21
};

/* see values here: https://wiiubrew.org/wiki/Hardware/Latte_registers#LT_CHIPREVID */
enum wiiuRev {
	LT_CHIPREVID_REV_LATTE_A11 = 0xCAFE0010,
	LT_CHIPREVID_REV_LATTE_A12 = 0xCAFE0018,
	LT_CHIPREVID_REV_LATTE_A2X = 0xCAFE0021,
	LT_CHIPREVID_REV_LATTE_A3X = 0xCAFE0030,
	LT_CHIPREVID_REV_LATTE_A4X = 0xCAFE0040,
	LT_CHIPREVID_REV_LATTE_A5X = 0xCAFE0050,
	LT_CHIPREVID_REV_LATTE_B1X = 0xCAFE0060,
	LT_CHIPREVID_REV_LATTE_UNK = 0xCAFE0070,
};

struct platOps {
	void __attribute__((noreturn)) (*panic)(const char *str);
	void (*debugWriteChar)(const char c);
	void (*debugWriteStr)(const char *str);

	/* perform a hardware reboot */
	void (*reboot)(void);

	/* perform a hardware shutdown */
	void (*shutdown)(void);

	/* return to the loader */
	void (*exit)(void);

	/* eject inserted disc */
	void (*ejectDisc)(void);
};

enum socType {
	SOC_TYPE_FLIPPER,
	/* Detect Bollywood by rev */
	SOC_TYPE_HOLLYWOOD,
	SOC_TYPE_LATTE
};

enum emulatorType {
	/* real hardware as far as we can tell */
	EMU_TYPE_NONE,
	/* Dolphin is not supported, it lacks a lot of hardware that NPLL requires */
	/* the only currently supported emulator */
	EMU_TYPE_IRONIC
	/* other emulators may work but are not tested and not detected */
};

/*
 * TODO: It's reasonably to consider the Broadway Evaluation Board a GameCube,
 * but I'm not sure how it'd really be classified here.  Retail maybe?  Not
 * sure...
 */
enum gcnVariant {
	GCN_VARIANT_UNKNOWN = 0,
	GCN_VARIANT_DOL_001 = BIT(0),
	GCN_VARIANT_DOL_101 = BIT(1),
	/* Brazil/MPAL */
	GCN_VARIANT_DOL_002 = BIT(2),
	/* NPDP-GDEV */
	GCN_VARIANT_GDEV = BIT(3),
	/* NPDP-GBOX */
	GCN_VARIANT_GBOX = BIT(4),
	/* Tiny DEV: DOT-006 */
	GCN_VARIANT_TDEV = BIT(5),
	/* NR Reader: DOT-001 */
	GCN_VARIANT_NR_RD = BIT(6),
	/* NPDP Reader: DOT-002 */
	GCN_VARIANT_NPDP_RD = BIT(7),

	GCN_VARIANT_ANY_RETAIL = GCN_VARIANT_DOL_001 | GCN_VARIANT_DOL_002 | GCN_VARIANT_DOL_101,
	/*
	 * TODO: is this right?  Info is scarce, as far as I can tell only
	 * GDEV/GBOX/TDEV have 48MiB main RAM, NR and NPDP Reader don't.
	 */
	GCN_VARIANT_ANY_DEV_24M = GCN_VARIANT_NR_RD | GCN_VARIANT_NPDP_RD,
	GCN_VARIANT_ANY_DEV_48M = GCN_VARIANT_GDEV | GCN_VARIANT_GBOX | GCN_VARIANT_TDEV,

	GCN_VARIANT_ANY_24M = GCN_VARIANT_ANY_RETAIL | GCN_VARIANT_ANY_DEV_24M,
	GCN_VARIANT_ANY_48M = GCN_VARIANT_ANY_DEV_48M,
	GCN_VARIANT_ANY = GCN_VARIANT_ANY_24M | GCN_VARIANT_ANY_48M
};

enum wiiVariant {
	WII_VARIANT_UNKNOWN = 0,
	/* Standard */
	WII_VARIANT_RVL_001 = BIT(0),
	/* Family Edition */
	WII_VARIANT_RVL_101 = BIT(1),
	/* Mini */
	WII_VARIANT_RVL_201 = BIT(2),
	/* Revolution Arcade; TODO: do these have a known fixed HW_VERSION, or can they have both? */
	/*
	 * RVA and RVT-R I believe use retail keys and have 64MiB MEM2, so these are
	 * nominally retail consoles, despite not literally being sold at retail
	 * stores
	 */
	WII_VARIANT_RVA = BIT(3),
	WII_VARIANT_RVT_R = BIT(4),
	/*
	 * Somewhat dubious classification; it uses dev keys and has 128MiB MEM2, but
	 * RVL_SDK treats it as retail... I think it's better to call it dev
	 */
	WII_VARIANT_RVT_H = BIT(5),
	WII_VARIANT_NDEV = BIT(6),

	/* Hollywood/Vegas SoCs (HW_VERSION=0x11) */
	WII_VARIANT_ANY_RETAIL_HW = WII_VARIANT_RVL_001 | WII_VARIANT_RVA | WII_VARIANT_RVT_R,
	/* Bollywood SoCs (HW_VERSION=0x21) */
	WII_VARIANT_ANY_RETAIL_BW = WII_VARIANT_RVL_001 | WII_VARIANT_RVL_101 | WII_VARIANT_RVL_201 | WII_VARIANT_RVA | WII_VARIANT_RVT_R,
	WII_VARIANT_ANY_RETAIL = WII_VARIANT_ANY_RETAIL_HW | WII_VARIANT_ANY_RETAIL_BW,
	WII_VARIANT_ANY_DEV_128M = WII_VARIANT_RVT_H | WII_VARIANT_NDEV,

	WII_VARIANT_ANY_64M = WII_VARIANT_ANY_RETAIL,
	WII_VARIANT_ANY_128M = WII_VARIANT_ANY_DEV_128M,

	WII_VARIANT_ANY_HW = WII_VARIANT_ANY_RETAIL_HW | WII_VARIANT_ANY_DEV_128M,
	WII_VARIANT_ANY_BW = WII_VARIANT_ANY_RETAIL_BW | WII_VARIANT_ANY_DEV_128M,

	WII_VARIANT_ANY = WII_VARIANT_ANY_64M | WII_VARIANT_ANY_128M
};

enum wiiuVariant {
	WII_U_VARIANT_UNKNOWN = 0,
	WII_U_VARIANT_WUP_001 = BIT(0),
	WII_U_VARIANT_WUP_101 = BIT(1),
	WII_U_VARIANT_CAT_DEV = BIT(2),
	/* TODO: there should be more devkits here */

	WII_U_VARIANT_ANY_RETAIL = WII_U_VARIANT_WUP_001 | WII_U_VARIANT_WUP_101,
	WII_U_VARIANT_ANY_DEV_3G = WII_U_VARIANT_CAT_DEV,

	WII_U_VARIANT_ANY_2G = WII_U_VARIANT_ANY_RETAIL,
	WII_U_VARIANT_ANY_3G = WII_U_VARIANT_ANY_DEV_3G,
	WII_U_VARIANT_ANY = WII_U_VARIANT_ANY_2G | WII_U_VARIANT_ANY_3G
};

/*
 * Set means that it was attempted, not necessarily successful (e.g. IPL ROM on
 * Wii BC, DI devcode w/ dead/missing drive, etc).  keyed against hwCfg, not
 * physConsole, but used to classify physConsole variants.  Not particularly
 * effective when physConsole != hwCfg.  Specically, for a Wii in GC BC mode,
 * only the DI devcode is useful; likewise, for a Wii U in vWii, more than
 * likely nothing is useful.
 */
enum variantEvidence {
	/* MI on GC/Wii, DDR controller on Wii/Wii U */
	VAREV_MEMCTL = BIT(0),
	VAREV_IPL_ROM = BIT(1),
	VAREV_SFFS_SETTINGTXT = BIT(2),
	VAREV_DI_DEVCODE = BIT(3),
	/*
	 * TODO: I doubt the extended SEEPROM info is accessible in vWii (very few
	 * Wii U-specifics are), but it's probably worth checking to verify
	 */
	VAREV_SEEPROM_CONSOLETYPE = BIT(4),
	VAREV_EMMC_SIZE = BIT(5),

	VAREV_ALL_GC = VAREV_MEMCTL | VAREV_IPL_ROM | VAREV_DI_DEVCODE,
	VAREV_ALL_WII = VAREV_MEMCTL | VAREV_SFFS_SETTINGTXT | VAREV_DI_DEVCODE,
	VAREV_ALL_WII_U = VAREV_MEMCTL | VAREV_SEEPROM_CONSOLETYPE | VAREV_EMMC_SIZE
};

enum cpuType {
	CPU_TYPE_GEKKO,
	CPU_TYPE_BROADWAY,
	CPU_TYPE_ESPRESSO
};

struct consoleInfo {
	/*
	 * What physical console (or if under emulation, emulated physical console) do we have?
	 * GameCube: GameCube
	 * Wii: Wii
	 * Wii U: Wii U
	 *
	 * Wii in BC: Wii
	 * Wii U in vWii: Wii U
	 */
	enum consoleType physConsole;

	/* What physical SoC are we using? */
	enum socType soc;

	/*
	 * What is this console configured to function as?
	 * GameCube: GameCube
	 * Wii: Wii
	 * Wii U: Wii U
	 *
	 * Wii in BC: GameCube
	 * Wii U in vWii: Wii
	 */
	enum consoleType hwCfg;

	/* What emulator are we running under? */
	enum emulatorType emu;

	/* Revisions */
	enum gcnRev flipperRev;
	enum wiiRev hlwdRev;
	enum wiiuRev latteRev;

	/* what general type of CPU is this? */
	enum cpuType cpu;
	/* CPU name, determined by PVR */
	const char *cpuName;

	enum variantEvidence varEv;

	/* FIXME: would like to make these a union so they're not wasting memory but vWii makes this annoying */
	struct {
		enum gcnVariant variant;
		char *iplRev;
	} gcn;
	struct {
		enum wiiVariant variant;
		int bootIOS;
		u64 bootTitleID;
		void *mem2Top;
		char settingTxtModel[16];
	} wii;
	struct {
		enum wiiuVariant variant;
		u8 smcFWRev, smcChipRev;
		u64 eMMCSize;
	} wiiu;
};

extern struct consoleInfo H_ConsoleInfo;
extern u32 H_MEM1Size, H_MEM2Size; /* accessible RAM in bytes, before reservations */
extern struct platOps *H_PlatOps;
extern void H_PrepareForExecEntry(void);

extern void (*H_PreEntryHook)(void);
extern bool H_PreEntryMEM1;
/* the builds of MINI we carry, see the MINI_VARIANTS in the Makefile */
enum miniVariant {
	MINI_VARIANT_BOOT,   /* SD, NAND, ELF loading: what we load when something wants 'minisd' */
	MINI_VARIANT_SELF,   /* power management only: what we run under */
	MINI_VARIANT_LINUX   /* power management and logs: what stays resident under everything else */
};
/* these point into the Wii image once it's up */
/* copies a variant into a MEM2 pool allocation, for H_WiiJumpMINI() later */
extern void *(*H_WiiStageMINI)(enum miniVariant variant);
/* hot-reloads MINI from a staged image, true once the new one is up (doesn't re-init our IPC state) */
extern bool (*H_WiiJumpMINI)(void *image);
extern void (*H_WiiReloadIOS)(u32 iosVer);
extern int (*H_WiiPreloadIOS)(u32 iosVer);
extern int (*H_WiiPreloadChannel)(u32 titleHi, u32 titleLo, u32 *iosVer);
extern void __attribute__((noreturn)) (*H_WiiBootChannel)(u32 titleHi, u32 titleLo, u32 iosVer);
extern void H_SetVarEv(enum variantEvidence ev);

#endif /* _CONSOLE_H */
