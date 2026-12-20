/*
 * NPLL - Hollywood Hardware - AHB buffer maintenance
 *
 * Copyright (C) 2026 Techflash
 *
 * Based on MINI's memory.c, but without the arbiter quiescing.  It masks
 * the PPC's own access to the AHB (ARBCFGM13), so running it from the PPC
 * wedges the bus.
 */

#define MODULE "AHB"

#include <npll/console.h>
#include <npll/hollywood/ahb.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/soc.h>
#include <npll/utils.h>

#define FLUSH_TIMEOUT 1000000

void AHB_FlushTo(enum ahbClient client) {
	u32 mask = BIT(client), val;
	bool enabled;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII)
		return;

	enabled = IRQ_DisableSave();
	val = HW_AHM_RDBI;
	(void)HW_VERSION;

	/* hardware clears the bit when the client has filled its buffer */
	if (!(val & mask)) {
		HW_AHM_RDBI = val & ~mask;
		HW_AHM_RDBI = val | mask;
		HW_AHM_RDBI = val | mask;
		HW_AHM_RDBI = val | mask;
	}
	IRQ_Restore(enabled);
}

void AHB_FlushFrom(enum ahbClient client) {
	u16 req;
	int i;
	bool enabled;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII)
		return;

	switch (client) {
	case AHB_AES:
	case AHB_SHA1:
		req = 2;
		break;
	case AHB_EHCI:
		req = 4;
		break;
	default:
		req = 8;
		break;
	}

	enabled = IRQ_DisableSave();
	HW_MEM_FLUSHREQ = req;
	for (i = 0; i < FLUSH_TIMEOUT; i++)
		if (HW_MEM_FLUSHACK == req)
			break;
	HW_MEM_FLUSHREQ = 0;
	IRQ_Restore(enabled);

	if (i == FLUSH_TIMEOUT)
		log_printf(LOG_WARNING, "flush 0x%x did not ack\r\n", req);
}
