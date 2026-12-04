/*
 * NPLL - H_PlatOps debugging
 *
 * Copyright (C) 2025-2026 Techflash
 */

#include <string.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/output.h>

static void debugConWriteChar(const struct outputDevice *dev, const char c) {
	(void)dev;
	if (!H_PlatOps || !H_PlatOps->debugWriteChar)
		return;

	H_PlatOps->debugWriteChar(c);
}

static void debugConWriteStr(const struct outputDevice *dev, const char *str) {
	(void)dev;
	if (!H_PlatOps)
		return;

	if (H_PlatOps->debugWriteStr) {
		H_PlatOps->debugWriteStr(str);
		return;
	}
	else if (H_PlatOps->debugWriteChar) {
		while (*str) {
			debugConWriteChar(dev, *str);
			str++;
		}
	}
	return;
}

static const struct outputDevice outDev = {
	.writeChar = debugConWriteChar,
	.writeStr = debugConWriteStr,
	.name = "H_PlatOps Debug Console",
	.driver = NULL,
	/* possible but cannot be garuanteed */
	.ansiEscSupport = false,
	.rows = 80,
	.columns = 25
};

static bool active = false;

bool O_DebugActive(void) {
	return active;
}

/* also used to bring the console back when the last real device is removed */
void O_DebugInit(void) {
	if (active)
		return;

	active = true;

	O_AddDevice(&outDev);
	debugConWriteStr(&outDev, "H_PlatOps Debug Console initialized\r\n");
}

void O_DebugCleanup(void) {
	if (!active)
		return;

	active = false;
	O_RemoveDevice(&outDev);
}
