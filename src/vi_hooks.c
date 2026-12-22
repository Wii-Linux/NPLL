/*
 * NPLL - Video interface entry points
 *
 * Copyright (C) 2026 Techflash
 *
 * The VI driver is loadable: this is the part which stays, and points into the
 * driver once it's up.
 */

#include <npll/drivers.h>
#include <npll/flipper/vi.h>

static int noModeTier(enum viModeChoiceIdx tier, enum viMode mode) {
	(void)tier;
	(void)mode;
	return 0;
}

int (*H_VISetModeTier)(enum viModeChoiceIdx tier, enum viMode mode) = noModeTier;
void (*H_VIDisable)(void) = D_Nop;
void (*H_VIAnalogKill)(void) = D_Nop;
void (*H_VIBlack)(void) = D_Nop;
