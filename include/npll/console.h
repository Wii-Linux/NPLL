/*
 * NPLL - Console types
 *
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _CONSOLE_H
#define _CONSOLE_H

#include <npll/types.h>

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

enum gcnVariant {
	GCN_VARIANT_UNKNOWN,
	/* DOL-001, DOL-101 */
	GCN_VARIANT_RETAIL,
	/* GDEV, GBOX, TDEV */
	GCN_VARIANT_DEV_48M,
};

enum wiiVariant {
	WII_VARIANT_UNKNOWN,
	/* RVL-001/Standard, RVL-101/Family Edition, RVL-201/Wii mini, RVT-R */
	WII_VARIANT_RETAIL,
	/* NDEV, RVT-H */
	WII_VARIANT_DEV_128M
};

enum wiiuVariant {
	WII_U_VARIANT_UNKNOWN,
	/* WUP-001/8GB, WUP-101/32GB */
	WII_U_VARIANT_RETAIL,
	/* CAT-DEV */
	WII_U_VARIANT_CAT_DEV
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
	} wii;
	struct {
		enum wiiuVariant variant;
		u8 smcFWRev, smcChipRev;
	} wiiu;
};

extern struct consoleInfo H_ConsoleInfo;
extern u32 H_MEM1Size, H_MEM2Size; /* accessible RAM in bytes, before reservations */
extern struct platOps *H_PlatOps;
extern void H_PrepareForExecEntry(void);

extern void (*H_PreEntryHook)(void);
extern bool H_PreEntryMEM1;
extern void H_WiiReloadIOS(u32 iosVer);
extern int H_WiiPreloadIOS(u32 iosVer);
extern int H_WiiPreloadChannel(u32 titleHi, u32 titleLo, u32 *iosVer);
extern void __attribute__((noreturn)) H_WiiBootChannel(u32 titleHi, u32 titleLo, u32 iosVer);

#endif /* _CONSOLE_H */
