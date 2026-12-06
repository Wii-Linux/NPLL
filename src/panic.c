/*
 * NPLL - Panic / error handling
 *
 * Copyright (C) 2025-2026 Techflash
 */

#include <stdio.h>
#include <npll/log_internal.h>
#include <stdbool.h>
#include <npll/console.h>
#include <npll/irq.h>
#include <npll/video.h>

void __attribute__((noreturn)) panic(const char *str) {
	IRQ_Disable();
	L_Method = LOG_METHOD_ALL_ODEV;
	_log_printf(LOG_FATAL, "PANIC", "%s\r\n", str);
	if (V_ActiveDriver)
		V_Flush();

	H_PlatOps->panic(str);
}
