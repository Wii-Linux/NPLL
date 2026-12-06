/*
 * NPLL - System Information Menu
 *
 * Copyright (C) 2026 Techflash
 *
 * IPL identification from:
 * https://github.com/emukidid/swiss-gc/blob/master/cube/swiss/source/gui/info.c
 */

#include "npll/hollywood/seeprom.h"
#define MODULE "sysinfo"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/console.h>
#include <npll/cpu.h>
#include <npll/flipper/di.h>
#include <npll/flipper/vi.h>
#include <npll/fs.h>
#include <npll/log.h>
#include <npll/menu.h>
#include <npll/soc.h>

/*
 * FIXME: this is only used for sysinfo so I don't really have anywhere better
 * to put it, but this is not a great place.
 */
static uint decodeWiiDVDDevCode(u16 devCode) {
	if (devCode == DVD_DEVCODE_RETAIL_WII)
		return WII_VARIANT_RVL_001 | WII_VARIANT_RVL_101 | WII_VARIANT_RVL_201;
	else if (devCode == DVD_DEVCODE_RVT_R)
		return WII_VARIANT_RVT_R;
	else if (devCode == DVD_DEVCODE_RVT_H)
		return WII_VARIANT_RVT_H;
	else if (devCode == DVD_DEVCODE_NDEV)
		return WII_VARIANT_NDEV;
	else if (devCode == DVD_DEVCODE_RVA)
		return WII_VARIANT_NDEV;
	else {
		log_printf(LOG_WARNING, "Unknown DVD device code: 0x%04x\r\n", devCode);
		return 0;
	}
}

static void recalcVarGCN(void) {
	uint hwPossible, iplPossible, dvdPossible, candidate;
	uint *target;
	u16 devCode;
	bool targetGCN, targetWiiBC, targetWiiUBC;
	bool haveIPLRev, haveDVDDevCode, iplAndDVDAgree;
	char *iplRev;

	assert(H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE);
	targetGCN = H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE;
	targetWiiBC = H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII;
	targetWiiUBC = H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U;
	assert(targetGCN || targetWiiBC || targetWiiUBC);
	target = targetGCN ?
		(uint *)&H_ConsoleInfo.gcn.variant : targetWiiBC ?
		(uint *)&H_ConsoleInfo.wii.variant : (uint *)&H_ConsoleInfo.wiiu.variant;

	/* set by init */
	hwPossible = *target;

	/*
	 * We ideally should know something by this point.  If we don't (no
	 * system-hardware-provided evidence available in the current hardware
	 * config), try against everything.
	 */
	if (!hwPossible) {
		log_puts(LOG_WARNING, "current variant is unknown, trying against everything possible");
		hwPossible = targetGCN ?
			(uint)GCN_VARIANT_ANY : targetWiiBC ?
			(uint)WII_VARIANT_ANY : (uint)WII_U_VARIANT_ANY;
	}


	/* NULL iplRev string means read failed or was dummy data */
	iplRev = H_ConsoleInfo.gcn.iplRev;
	haveIPLRev = !!iplRev;
	/* date=0 means no/dead drive */
	devCode = H_DIInquiryResp.devCode;
	haveDVDDevCode = !!H_DIInquiryResp.date;

	if (haveIPLRev) {
		assert(targetGCN);

		if (!strncmp(iplRev, "TDEV", 4) || !strncmp(iplRev, "DEV  Revision 0.1", 17))
			iplPossible = GCN_VARIANT_TDEV;
		else if (!strncmp(iplRev + 5, "Revision 1.2", 12))
			iplPossible = GCN_VARIANT_DOL_101;
		else if (!strncmp(iplRev, "PAL ", 4) || !strncmp(iplRev, "NTSC", 4))
			iplPossible = GCN_VARIANT_DOL_001 | GCN_VARIANT_NR_RD | GCN_VARIANT_NPDP_RD;
		else if (!strncmp(iplRev, "MPAL", 4))
			iplPossible = GCN_VARIANT_DOL_002;
		else {
			log_printf(LOG_WARNING, "Unknown IPL revision: %s\r\n", iplRev);
			iplPossible = 0;
		}

		if (!(iplPossible & hwPossible)) {
			log_printf(LOG_WARNING, "iplPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", iplPossible, hwPossible);
			iplPossible = hwPossible;
		}
		iplPossible &= hwPossible;
	}
	else
		iplPossible = hwPossible;

	if (haveDVDDevCode) {
		if (targetGCN) {
			/* FIXME: where does TDEV sit? */
			if (devCode == DVD_DEVCODE_RETAIL_GC)
				dvdPossible = GCN_VARIANT_ANY_RETAIL;
			else if (devCode == DVD_DEVCODE_GDEV)
				dvdPossible = GCN_VARIANT_GDEV;
			/* indistinguishable from NPDP Reader */
			else if (devCode == DVD_DEVCODE_GBOX)
				dvdPossible = GCN_VARIANT_GBOX | GCN_VARIANT_NPDP_RD;
			else if (devCode == DVD_DEVCODE_NR_RD)
				dvdPossible = GCN_VARIANT_NR_RD;
			else {
				log_printf(LOG_WARNING, "Unknown DVD device code: 0x%04x\r\n", devCode);
				dvdPossible = 0;
			}
		}
		else if (targetWiiBC)
			dvdPossible = decodeWiiDVDDevCode(devCode);
		else if (targetWiiUBC) /* TODO */
			dvdPossible = 0;
		else
			assert_unreachable();


		if (!(dvdPossible & hwPossible)) {
			log_printf(LOG_WARNING, "dvdPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", dvdPossible, hwPossible);
			dvdPossible = hwPossible;
		}
		dvdPossible &= hwPossible;
	}
	else
		dvdPossible = hwPossible;

	iplAndDVDAgree = !!(iplPossible & dvdPossible);
	candidate = iplAndDVDAgree ? (iplPossible & dvdPossible) : (iplPossible | dvdPossible);

	/* candidate should only remove 0-or-more variants from hwPossible */
	assert(!(candidate & ~hwPossible));
	*target = candidate;
}

static void recalcVarWii(void) {
	uint hwPossible, nandPossible, dvdPossible, candidate;
	uint *target;
	u16 devCode;
	bool targetWii, targetvWii;
	bool haveDVDDevCode, nandAndDVDAgree;
	char *nandModel;

	assert(H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII);
	targetWii = H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII;
	targetvWii = H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U;
	assert(targetWii || targetvWii);
	target = targetWii ?
		(uint *)&H_ConsoleInfo.wii.variant : (uint *)&H_ConsoleInfo.wiiu.variant;

	/* set by init */
	hwPossible = *target;

	/*
	 * We ideally should know something by this point.  If we don't (no
	 * system-hardware-provided evidence available in the current hardware
	 * config), try against everything.
	 */
	if (!hwPossible) {
		log_puts(LOG_WARNING, "current variant is unknown, trying against everything possible");
		hwPossible = targetWii ? (uint)WII_VARIANT_ANY : (uint)WII_U_VARIANT_ANY;
	}


	nandModel = H_ConsoleInfo.wii.settingTxtModel;
	/* date=0 means no/dead drive */
	devCode = H_DIInquiryResp.devCode;
	haveDVDDevCode = !!H_DIInquiryResp.date;

	if (targetWii) {
		if (!strncmp(nandModel, "RVL-001", 7))
			nandPossible = WII_VARIANT_RVL_001;
		else if (!strncmp(nandModel, "RVL-101", 7))
			nandPossible = WII_VARIANT_RVL_101;
		else if (!strncmp(nandModel, "RVL-201", 7))
			nandPossible = WII_VARIANT_RVL_201;
		else if (!strncmp(nandModel, "RVT-001", 7))
			nandPossible = WII_VARIANT_NDEV | WII_VARIANT_RVA;
		/*
		 * TODO: assuming these have their normal model numbers, I haven't actually
		 * seen anything specify how they're reported in setting.txt
		 */
		else if (!strncmp(nandModel, "RVT-002", 7))
			nandPossible = WII_VARIANT_RVT_R;
		else if (!strncmp(nandModel, "RVT-005", 7))
			nandPossible = WII_VARIANT_RVT_H;
		else {
			log_printf(LOG_WARNING, "Unknown model from SFFS setting.txt: %s\r\n", nandModel);
			nandPossible = 0;
		}

		if (!(nandPossible & hwPossible)) {
			log_printf(LOG_WARNING, "nandPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", nandPossible, hwPossible);
			nandPossible = hwPossible;
		}
		nandPossible &= hwPossible;
	}
	else
		nandPossible = hwPossible;

	if (haveDVDDevCode) {
		if (targetWii)
			dvdPossible = decodeWiiDVDDevCode(devCode);
		else if (targetvWii) /* TODO */
			dvdPossible = 0;
		else
			assert_unreachable();


		if (!(dvdPossible & hwPossible)) {
			log_printf(LOG_WARNING, "dvdPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", dvdPossible, hwPossible);
			dvdPossible = hwPossible;
		}
		dvdPossible &= hwPossible;
	}
	else
		dvdPossible = hwPossible;

	nandAndDVDAgree = !!(nandPossible & dvdPossible);
	candidate = nandAndDVDAgree ? (nandPossible & dvdPossible) : (nandPossible | dvdPossible);

	/* candidate should only remove 0-or-more variants from hwPossible */
	assert(!(candidate & ~hwPossible));
	*target = candidate;
}

static void recalcVarWiiU(void) {
	uint hwPossible, eepPossible, eMMCPossible, candidate;
	uint *target;
	u32 eepConsoleType, eMMCMiB;
	bool boardCfgAndMMCAgree;

	assert(H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U);
	assert(H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U);
	target = (uint *)&H_ConsoleInfo.wiiu.variant;

	/* set by init */
	hwPossible = *target;

	/*
	 * We ideally should know something by this point.  If we don't (no
	 * system-hardware-provided evidence available in the current hardware
	 * config), try against everything.
	 */
	if (!hwPossible) {
		log_puts(LOG_WARNING, "current variant is unknown, trying against everything possible");
		hwPossible = (uint)WII_U_VARIANT_ANY;
	}


	eepConsoleType = H_SEEPROMContents.wiiu.boardConfig.consoleType;
	eMMCMiB = (u32)(H_ConsoleInfo.wiiu.eMMCSize / 1024u / 1024u);

	if (eepConsoleType == EEP_WIIU_BOARDCONFIG_CONSOLETYPE_WUP)
		eepPossible = WII_U_VARIANT_ANY_RETAIL;
	else if (eepConsoleType == EEP_WIIU_BOARDCONFIG_CONSOLETYPE_CAT_DEV)
		eepPossible = WII_U_VARIANT_CAT_DEV;
	else {
		log_printf(LOG_WARNING, "Unhandled eepConsoleType 0x%04x\r\n", eepConsoleType);
		eepPossible = 0;
	}

	if (!(eepPossible & hwPossible)) {
		log_printf(LOG_WARNING, "eepPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", eepPossible, hwPossible);
		eepPossible = hwPossible;
	}
	eepPossible &= hwPossible;

	/* the sizes are weird */
	if (eMMCMiB > 6 * 1024 && eMMCMiB < 10 * 1024)
		eMMCPossible = WII_U_VARIANT_WUP_001;
	else if (eMMCMiB > 29 * 1024 && eMMCMiB < 34 * 1024)
		eMMCPossible = WII_U_VARIANT_WUP_101;
	else {
		log_printf(LOG_WARNING, "Weird eMMC size: %u MiB\r\n", eMMCMiB);
		eMMCPossible = 0;
	}

	if (!(eMMCPossible & hwPossible)) {
		log_printf(LOG_WARNING, "eMMCPossible (%08x) has no overlap with hwPossible (%08x), ignoring it\r\n", eMMCPossible, hwPossible);
		eMMCPossible = hwPossible;
	}
	eMMCPossible &= hwPossible;

	boardCfgAndMMCAgree = !!(eepPossible & eMMCPossible);
	candidate = boardCfgAndMMCAgree ? (eepPossible & eMMCPossible) : (eepPossible | eMMCPossible);

	/* candidate should only remove 0-or-more variants from hwPossible */
	assert(!(candidate & ~hwPossible));
	*target = candidate;
}

static void recalculateVariant(void) {
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
		recalcVarGCN();
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
		recalcVarWii();
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
		recalcVarWiiU();
	else
		assert_unreachable();
}

void H_SetVarEv(enum variantEvidence ev) {
	enum variantEvidence req =
		H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE ?
		VAREV_ALL_GC : H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII ?
		VAREV_ALL_WII : H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U ?
		VAREV_ALL_WII_U : 0;
	if (!req)
		assert_unreachable();

	H_ConsoleInfo.varEv |= ev;
	if ((H_ConsoleInfo.varEv & req) == req)
		recalculateVariant();
}

#define SYSINFO_BUF_SIZE 8192

static void sysAppend(char *buf, const char *str) {
	size_t len = strlen(buf), room = SYSINFO_BUF_SIZE - 1 - len, n = strlen(str);

	if (n > room)
		n = room;
	memcpy(buf + len, str, n);
	buf[len + n] = '\0';
}

static void sysinfoMenuInit(struct menu *m);
static void sysinfoMenuCleanup(struct menu *m);

static struct menuEntry sysinfoBackEntry = { .name = "Back", .selected = UI_UpLevel };

static struct menuEntry *sysinfoMenuItems[] = {
	&sysinfoBackEntry,
};

struct menu UI_SysInfoMenu = {
	.header = "NPLL - System Information",
	.footer = FOOTER_CONTROLS,
	.entries = sysinfoMenuItems,
	.numEntries = 1,
	.entryCapacity = sizeof(sysinfoMenuItems) / sizeof(sysinfoMenuItems[0]),
	.init = sysinfoMenuInit,
	.cleanup = sysinfoMenuCleanup,
	.destroy = NULL,
	.previous = NULL
};

static char *_gcnFormatVar(void) {
	switch (H_ConsoleInfo.gcn.variant) {
	case GCN_VARIANT_UNKNOWN:
		return " (unknown variant)";
	case GCN_VARIANT_DOL_001:
		return " (DOL-001)";
	case GCN_VARIANT_DOL_101:
		return " (DOL-101)";
	case GCN_VARIANT_GDEV:
		return " (GDEV)";
	case GCN_VARIANT_GBOX:
		return " (GBOX)";
	case GCN_VARIANT_TDEV:
		return " (TDEV)";
	case GCN_VARIANT_NR_RD:
		return " (NR Reader)";
	case GCN_VARIANT_NPDP_RD:
		return " (NPDP Reader)";
	case GCN_VARIANT_ANY_RETAIL:
		return " (DOL-001/DOL-101)";
	case GCN_VARIANT_ANY_DEV_24M:
		return " (NR Reader/NPDP Reader)";
	case GCN_VARIANT_ANY_DEV_48M:
		return " (GDEV/GBOX/TDEV)";
	case GCN_VARIANT_ANY_24M:
		return " (DOL-001/DOL-101/NR Reader/NPDP Reader)";
	default: /* ?! */
		return NULL;
	}
}

static bool gcnFormatVar(char *tmp) {
	char *str = _gcnFormatVar();
	if (!str)
		return false;

	strcat(tmp, str);
	return true;
}

static char *_wiiFormatVar(void) {
	/* shut up warnings */
	switch ((uint)H_ConsoleInfo.wii.variant) {
	case WII_VARIANT_RVL_001:
		return " (RVL-001)";
	case WII_VARIANT_RVL_101:
		return " (RVL-101: Family Edition)";
	case WII_VARIANT_RVL_201:
		return " (RVL-201: Wii mini)";
	case WII_VARIANT_RVA:
		return " (RVA-001: Revolution Arcade)";
	case WII_VARIANT_RVT_R:
		return " (RVT-R)";
	case WII_VARIANT_RVT_H:
		return " (RVT-H)";
	case WII_VARIANT_NDEV:
		return " (RVT-001: NDEV)";
	case WII_VARIANT_ANY_RETAIL_HW:
		return " (RVL-001/RVA/RVT-R)";
	case WII_VARIANT_ANY_RETAIL:
		return " (RVL-001/RVL-101/RVL-201/RVA/RVT-R)";
	case (WII_VARIANT_RVL_001 | WII_VARIANT_RVL_101 | WII_VARIANT_RVL_201):
		return " (RVL-001/RVL-101/RVL-201)";
	case WII_VARIANT_ANY_DEV_128M:
		return " (RVT-H/NDEV)";
	default: /* ?! */
		return NULL;
	}
}

static bool wiiFormatVar(char *tmp) {
	char *str = _wiiFormatVar();
	if (!str)
		return false;

	strcat(tmp, str);
	return true;
}

static char *_wiiuFormatVar(void) {
	switch (H_ConsoleInfo.wiiu.variant) {
	case WII_U_VARIANT_UNKNOWN:
		return " (unknown variant)";
	case WII_U_VARIANT_WUP_001:
		return " (WUP-001: 8GiB \"Basic\")";
	case WII_U_VARIANT_WUP_101:
		return " (WUP-101: 32GiB \"Deluxe\")";
	case WII_U_VARIANT_CAT_DEV:
		return " (CAT-DEV)";
	case WII_U_VARIANT_ANY_RETAIL:
		return " (WUP-001/WUP-101)";
	default: /* ?! */
		return NULL;
	}
}

static bool wiiuFormatVar(char *tmp) {
	char *str = _wiiuFormatVar();
	if (!str)
		return false;

	strcat(tmp, str);
	return true;
}

static void sysinfoMenuInit(struct menu *m) {
	char tmp[256];
	char *name;
	uint i, j;
	u32 total, used, freeBytes, largestAlloc, largestFree;

	/* allocate scratch space */
	m->content = malloc(SYSINFO_BUF_SIZE);
	assert(m->content);
	memset(m->content, 0, SYSINFO_BUF_SIZE);

	/* step 1: report NPLL ver */
	sysAppend(m->content, "NPLL Version: " VERSION "\r\n");

	/* step 2: report console type */
	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
		strcpy(tmp, "Console Type: Nintendo GameCube");

		if (!gcnFormatVar(tmp))
			goto sysinfoBug;
	}
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII) {
		if (H_ConsoleInfo.emu == EMU_TYPE_NONE)
			strcpy(tmp, "Console Type: Nintendo Wii");
		else if (H_ConsoleInfo.emu == EMU_TYPE_IRONIC)
			strcpy(tmp, "Console Type: Ironic emulator (Wii)");
		else
			goto sysinfoBug;

		if (!wiiFormatVar(tmp))
			goto sysinfoBug;

		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
			strcat(tmp, " (GameCube BC mode)");
		else if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII)
			goto sysinfoBug; /* a Wii should not be anything other than GC/Wii; arguably this is a hardware detection bug */
	}
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U) {
		strcpy(tmp, "Console Type: Nintendo Wii U");

		if (!wiiuFormatVar(tmp))
			goto sysinfoBug;

		/* I doubt someone will get into GC compat mode from MIOS in vWii on a Wii U, but it should theoretically be possible, and it'd be really funny if they did */
		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
			strcat(tmp, " (GameCube BC mode)");
		else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
			strcat(tmp, " (vWii)");
		else if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII_U)
			goto sysinfoBug; /* no other mode exists, one must have been added w/o updating sysinfo */
	}
	else {
		int variant;
	sysinfoBug:
		variant = H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE ?
			(int)H_ConsoleInfo.gcn.variant : H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII ?
			(int)H_ConsoleInfo.wii.variant : H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U ?
			(int)H_ConsoleInfo.wiiu.variant : -1;
		/* necessarily a sysinfo detection bug and not a hardware detection bug, as unknown hardware would have panicked during init */
		sprintf(tmp, "Console Type: Unknown (phys=%d, hwCfg=%d, soc=%d, emu=%d, var=%d); if you are reading this, it is a sysinfo detection bug, please report it!", H_ConsoleInfo.physConsole, H_ConsoleInfo.hwCfg, H_ConsoleInfo.soc, H_ConsoleInfo.emu, variant);
	}

	sysAppend(m->content, tmp);
	sysAppend(m->content, "\r\n");


	/* step 3: report hardware revisions */

	/* step 3a: report Flipper revision if GameCube */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE) {
		switch (H_ConsoleInfo.flipperRev) {
		case PI_CHIPID_REV_A: {
			name = "A (?!)";
			break;
		}
		case PI_CHIPID_REV_B: {
			name = "B (?!)";
			break;
		}
		case PI_CHIPID_REV_C: {
			name = "C (retail)";
			break;
		}
		default: {
			name = NULL;
			break;
		}
		}

		if (name)
			sprintf(tmp, "Flipper SoC Revision: %s", name);
		else
			sprintf(tmp, "Flipper SoC Revision: Unknown (%08x) (?!)", H_ConsoleInfo.flipperRev);

		sysAppend(m->content, tmp);
		sysAppend(m->content, "\r\n");
	}

	/* step 3b: report Hollywood revision if Wii/Wii U */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		if (H_ConsoleInfo.soc == SOC_TYPE_HOLLYWOOD)
			name = "Hollywood SoC Revision";
		else if (H_ConsoleInfo.soc == SOC_TYPE_LATTE)
			name = "Hollywood SoC Revision (vWii Compat)";
		else
			name = "Hollywood SoC Revision (?)";

		if (H_ConsoleInfo.hlwdRev == HW_VERSION_PROD_HOLLYWOOD)
			sprintf(tmp, "%s: 0x11 (Production Hollywood)", name);
		else if (H_ConsoleInfo.hlwdRev == HW_VERSION_PROD_BOLLYWOOD)
			sprintf(tmp, "%s: 0x21 (Production Bollywood)", name);
		else
			sprintf(tmp, "%s: 0x%02x (Unknown?!?!?!)", name, H_ConsoleInfo.hlwdRev);

		sysAppend(m->content, tmp);
		sysAppend(m->content, "\r\n");
	}

	/* step 3c: report Latte revision if Wii U */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		switch (H_ConsoleInfo.latteRev) {
		case LT_CHIPREVID_REV_LATTE_A11: {
			name = "A11";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_A12: {
			name = "A12";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_A2X: {
			name = "A2X";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_A3X: {
			name = "A3X";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_A4X: {
			name = "A4X";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_A5X: {
			name = "A5X";
			break;
		}
		case LT_CHIPREVID_REV_LATTE_B1X: {
			name = "B1X";
			break;
		}
		default: {
			name = NULL;
			break;
		}
		}

		if (name)
			sprintf(tmp, "Latte SoC Revision: %s", name);
		else
			sprintf(tmp, "Latte SoC Revision: Unknown (%08x)", H_ConsoleInfo.latteRev);

		sysAppend(m->content, tmp);
		sysAppend(m->content, "\r\n");
	}

	/* step 3d: report SMC revision if Wii U */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		sprintf(tmp, "SMC Chip Revision: 0x%02x\r\nSMC Firmware Revision: 0x%02x", H_ConsoleInfo.wiiu.smcChipRev, H_ConsoleInfo.wiiu.smcFWRev);
		sysAppend(m->content, tmp);
		sysAppend(m->content, "\r\n");
	}

	/* step 3e: report IPL revision if GameCube */
	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
		sysAppend(m->content, "IPL revision: ");
		sysAppend(m->content, H_ConsoleInfo.gcn.iplRev ? H_ConsoleInfo.gcn.iplRev : "(read failed)");
		sysAppend(m->content, "\r\n");
	}

	/* step 3f: report drive info if GC/Wii */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII) {
		sprintf(tmp, "Drive date: (MM/DD/YYYY) %02x/%02x/%04x\r\n", (H_DIInquiryResp.date & 0x0000ff00) >> 8, H_DIInquiryResp.date & 0x000000ff, (H_DIInquiryResp.date & 0xffff0000) >> 16);
		sysAppend(m->content, tmp);
		sprintf(tmp, "Drive device code: 0x%04x\r\n", H_DIInquiryResp.devCode);
		sysAppend(m->content, tmp);
	}

	/* step 4: report boot method, if applicable */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE) /* TODO: Determine */
		sysAppend(m->content, "Boot method: Unknown\r\n");
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII) {
		if (H_ConsoleInfo.wii.bootIOS > 0) {
			sprintf(tmp, "Boot method: IOS %d", H_ConsoleInfo.wii.bootIOS);
			sysAppend(m->content, tmp);
		}
		else
			sysAppend(m->content, "Boot method: MINI");

		sysAppend(m->content, "\r\n");
	}
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) /* TODO: Determine */
		sysAppend(m->content, "Boot method: linux-loader\r\n");

	/* step 5: report video mode if GC/Wii */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII) {
		sysAppend(m->content, "Video mode: ");
		sysAppend(m->content, H_VIMode ? H_VIMode : "(not yet set)");
		sysAppend(m->content, "\r\n");
	}

	/* step 6: report CPU PVR */
	sprintf(tmp, "CPU PVR: 0x%08x (%s)\r\n", mfspr(PVR), H_ConsoleInfo.cpuName);
	sysAppend(m->content, tmp);

	/* step 7: memory */
	M_PoolStats(POOL_MEM1, &total, &used, &freeBytes, &largestAlloc, &largestFree);
	sprintf(tmp, "MEM1: %uK total/%uK used/%uK free/%uK max alloc/%uK max free range\r\n", total / 1024, used / 1024, freeBytes / 1024, largestAlloc / 1024, largestFree / 1024);
	sysAppend(m->content, tmp);
	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_GAMECUBE) {
		M_PoolStats(POOL_MEM2, &total, &used, &freeBytes, &largestAlloc, &largestFree);
		sprintf(tmp, "MEM2: %uK total/%uK used/%uK free/%uK max alloc/%uK max free range\r\n", total / 1024, used / 1024, freeBytes / 1024, largestAlloc / 1024, largestFree / 1024);
		sysAppend(m->content, tmp);
	}


	/* step 8: report attached storage */
	sysAppend(m->content, "Attached block devices ('[*]' = currently mounted):\r\n");
	for (i = 0; i < B_NumDevices; i++) {
		sprintf(tmp, "- %s: %llu bytes, %u partitions%s\r\n",
			B_Devices[i]->name, B_Devices[i]->size, B_Devices[i]->numPartitions,
			B_Devices[i]->flags & BLOCK_FLAG_READ_ONLY ? " [READ-ONLY]" : "");
		sysAppend(m->content, tmp);
		for (j = 0; j < B_Devices[i]->numPartitions; j++) {
			sprintf(tmp, "  - [%c] %u: %llu bytes @ 0x%llx%s%s%s\r\n",
				FS_MountedPartition == B_Devices[i]->partitions[j] ? '*' : ' ',
				j + 1, B_Devices[i]->partitions[j]->size, B_Devices[i]->partitions[j]->offset,
				B_Devices[i]->partitions[j]->fsName ? " (" : "",
				B_Devices[i]->partitions[j]->fsName ? B_Devices[i]->partitions[j]->fsName : "",
				B_Devices[i]->partitions[j]->fsName ? ")" : "");
			sysAppend(m->content, tmp);
		}
	}


	/* TODO: Clock speeds */
}

static void sysinfoMenuCleanup(struct menu *m) {
	free(m->content);
}
