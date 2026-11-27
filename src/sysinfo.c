/*
 * NPLL - System Information Menu
 *
 * Copyright (C) 2026 Techflash
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/console.h>
#include <npll/cpu.h>
#include <npll/flipper/vi.h>
#include <npll/fs.h>
#include <npll/menu.h>
#include <npll/soc.h>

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

		if (H_ConsoleInfo.gcn.variant == GCN_VARIANT_RETAIL)
			(void)0; /* no suffix for retail */
		else if (H_ConsoleInfo.gcn.variant == GCN_VARIANT_DEV_48M)
			strcat(tmp, " (GDEV/GBOX/TDEV)");
		else if (H_ConsoleInfo.gcn.variant == GCN_VARIANT_UNKNOWN)
			strcat(tmp, " (unknown variant)");
		else
			goto sysinfoBug;
	}
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII) {
		if (H_ConsoleInfo.emu == EMU_TYPE_NONE)
			strcpy(tmp, "Console Type: Nintendo Wii");
		else if (H_ConsoleInfo.emu == EMU_TYPE_IRONIC)
			strcpy(tmp, "Console Type: Ironic emulator (Wii)");
		else
			goto sysinfoBug;

		if (H_ConsoleInfo.wii.variant == WII_VARIANT_RETAIL)
			(void)0; /* no suffix for retail */
		else if (H_ConsoleInfo.wii.variant == WII_VARIANT_DEV_128M)
			strcat(tmp, " (NDEV/RVT-H)");
		else if (H_ConsoleInfo.wii.variant == WII_VARIANT_UNKNOWN)
			strcat(tmp, " (unknown variant)");
		else
			goto sysinfoBug;

		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
			strcat(tmp, " (GameCube BC mode)");
		else if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII)
			goto sysinfoBug; /* a Wii should not be anything other than GC/Wii; arguably this is a hardware detection bug */
	}
	else if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII_U) {
		strcpy(tmp, "Console Type: Nintendo Wii U");

		if (H_ConsoleInfo.wiiu.variant == WII_U_VARIANT_RETAIL)
			(void)0; /* no suffix for retail */
		else if (H_ConsoleInfo.wiiu.variant == WII_U_VARIANT_CAT_DEV)
			strcat(tmp, " (CAT-DEV)");
		/* TODO: other Wii U dev hw */
		else if (H_ConsoleInfo.wiiu.variant == WII_U_VARIANT_UNKNOWN)
			strcat(tmp, " (unknown variant)");
		else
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
	sysinfoBug:
		/* necessarily a sysinfo detection bug and not a hardware detection bug, as unknown hardware would have panicked during init */
		sprintf(tmp, "Console Type: Unknown (phys=%d, hwCfg=%d, soc=%d, emu=%d); if you are reading this, it is a sysinfo detection bug, please report it!", H_ConsoleInfo.physConsole, H_ConsoleInfo.hwCfg, H_ConsoleInfo.soc, H_ConsoleInfo.emu);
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
