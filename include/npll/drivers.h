/*
 * NPLL - Driver helpers
 *
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _DRIVERS_H
#define _DRIVERS_H

#include <stdbool.h>
#include <npll/image.h>
#include <npll/imgids.h>
#include <npll/resident.h>
#include <npll/types.h>

enum driverState {
	DRIVER_STATE_NOT_READY,
	DRIVER_STATE_INITIALIZING,
	/* Initialization has acquired resources and cleanup is safe and required. */
	DRIVER_STATE_INITIALIZING_CLEANABLE,
	DRIVER_STATE_FAULTED,
	DRIVER_STATE_NO_HARDWARE,
	DRIVER_STATE_NEED_DEP,
	DRIVER_STATE_READY
};

enum driverType {
	DRIVER_TYPE_START,
	DRIVER_TYPE_CRITICAL,
	DRIVER_TYPE_GFX,
	DRIVER_TYPE_INPUT,
	DRIVER_TYPE_OTHER,
	DRIVER_TYPE_BLOCK,
	DRIVER_TYPE_END,
};

struct driver {
	const char *name;
	u8 mask;
	enum driverState state;
	enum driverType type;

	bool initOwnsMount;

	/*
	 * If init ends with no hardware, or faulted, nothing of the driver's is left
	 * registered anywhere (IRQ handlers, timers, bus and block devices, hooks):
	 * its image can go at once.  A driver which doesn't promise this, or that
	 * can get hardware later (hotplug), stays loaded.
	 */
	bool canUnload;

	/*
	 * The driver core leaves this one alone: whoever finds hardware for it loads
	 * it, and unloads it once that's gone again.
	 */
	bool onDemand;
	/* calls into an on-demand one which can block: it isn't unloaded meanwhile */
	uint busy;

	/*
	 * Where this driver's code lives, IMG_NONE if it's in the main binary.  A
	 * driver with an image has to leave init/cleanup unset: the driver core
	 * loads the image first, and fills them in from it.
	 */
	enum imageId image;
	void (*init)(void);
	void (*cleanup)(void);
};

/*
 * For a driver whose code is in a loadable image (see npll/image.h), the struct
 * stays in the main binary, and can't be static: the image refers to it.  The
 * image provides the driver's entry points with IMAGE_ENTRY.
 */
#define REGISTER_DRIVER(drv) \
	__attribute__((used, section(".drivers"))) struct driver drv

#define DECLARE_DRIVER(drv) \
	extern __attribute__((section(".drivers"))) struct driver drv

#define DRIVER_ALLOW_GAMECUBE (1 << 0)
#define DRIVER_ALLOW_WII      (1 << 1)
#define DRIVER_ALLOW_WIIU     (1 << 2)
#define DRIVER_ALLOW_ALL      (DRIVER_ALLOW_GAMECUBE | DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU)

extern struct driver __drivers_start[];
extern struct driver __drivers_end[];
extern u8 D_DriverMask;

/* drop the images of drivers (and consoles) this one doesn't have, before M_Init */
extern void D_PruneImages(void);
/* where the hooks into loadable drivers point while there's nothing behind them */
extern void D_Nop(void);
/*
 * Initialize core drivers and queue independent block-driver initialization
 */
extern void D_Init(void);
/* Join queued storage initialization after starting other subsystems */
extern void D_WaitForInit(void);
/*
 * Load the image of a driver which has one, and give the driver its entry
 * points.  Returns false (driver marked faulted) if that wasn't possible.
 */
extern bool D_DriverLoad(struct driver *drv);
/* the driver is done for good (it has no hardware, say): let go of its image */
extern void D_DriverUnload(struct driver *drv);
extern bool D_Initializing;

#endif /* _DRIVERS_H */
