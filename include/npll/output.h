/*
 * NPLL - Character output
 *
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _OUTPUT_H
#define _OUTPUT_H

#include <npll/drivers.h>
#include <npll/log_internal.h>
#include <stdbool.h>

typedef void (*outputCallback_t)(void);

struct outputDevice {
	char *name;
	bool ansiEscSupport;
	uint rows;
	uint columns;
	struct driver *driver;
	void *priv;
	/* lowest log level this device outputs when logs go to every device; zero (LOG_VERBOSE) shows everything */
	enum logLevel minLogLevel;

	void (*writeChar)(const struct outputDevice *dev, const char c);
	void (*writeStr)(const struct outputDevice *dev, const char *str);
};

extern uint O_NumDevices;
extern const struct outputDevice *O_Devices[];
extern void O_AddDevice(const struct outputDevice *dev);
extern void O_RemoveDevice(const struct outputDevice *dev);
extern void O_DebugInit(void);
extern void O_DebugCleanup(void);
extern bool O_DebugActive(void);

#endif /* _OUTPUT_H */
