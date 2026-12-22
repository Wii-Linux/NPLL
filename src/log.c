/*
 * NPLL - Logging
 *
 * Copyright (C) 2025-2026 Techflash
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <npll/drivers.h>
#include <npll/log_internal.h>
#include <npll/menu.h>
#include <npll/output.h>
#include <npll/utils.h>

enum logMethod L_Method = LOG_METHOD_ALL_ODEV;
#ifdef EMBEDDED
enum logLevel L_MinLevel = LOG_ERROR;
#else
enum logLevel L_MinLevel = LOG_WARNING;
#endif

static char *memlogStart = (char *)(MEM1_CACHED_BASE + 0x017c0000);
static char *memlogNext = (char *)(MEM1_CACHED_BASE + 0x017c0000);
static u32 maxSize = 0x00040000;

void L_GetMemlogBounds(const char **start, const char **end) {
	if (start)
		*start = memlogStart;
	if (end)
		*end = memlogNext;
}

static void memlogWriteChar(const char c) {
	char *removeEnd;
	u32 remaining;

	if ((uintptr_t)memlogNext >= ((uintptr_t)memlogStart + maxSize)) {
		removeEnd = memlogStart;

		while (removeEnd < memlogNext && *removeEnd != '\n')
			removeEnd++;
		if (removeEnd < memlogNext)
			removeEnd++;
		else
			removeEnd = memlogStart + 1;

		remaining = (u32)(memlogNext - removeEnd);
		memmove(memlogStart, removeEnd, remaining);
		memlogNext = memlogStart + remaining;
	}
	*memlogNext = c;
	memlogNext++;
}

const char *const L_LevelTag[LOG_LEVEL_COUNT] = {
	[LOG_VERBOSE] = "[VERB]",
	[LOG_INFO]    = "[INFO]",
	[LOG_WARNING] = "[WARN]",
	[LOG_ERROR]   = "[ERROR]",
	[LOG_FATAL]   = "[FATAL]",
};

const char *const L_LevelColor[LOG_LEVEL_COUNT] = {
	[LOG_VERBOSE] = "\x1b[0;1;30m", /* dark gray */
	[LOG_INFO]    = "\x1b[0;37m",   /* light gray */
	[LOG_WARNING] = "\x1b[0;1;33m", /* light yellow */
	[LOG_ERROR]   = "\x1b[0;31m",   /* dark red */
	[LOG_FATAL]   = "\x1b[0;1;31m", /* light red */
};

static bool atLineStart = true;

/* every output device that wants this level */
static void odevPutchar(enum logLevel level, char c, bool escape) {
	uint i;

#ifdef EMBEDDED
	if (level < L_MinLevel)
		return;
#endif

	for (i = 0; i < O_NumDevices; i++) {
		if (level < O_Devices[i]->minLogLevel)
			continue;
		if (escape && !O_Devices[i]->ansiEscSupport)
			continue;
		O_Devices[i]->writeChar(O_Devices[i], c);
	}
}

/* escape sequences only go to devices that can interpret them, never the memlog */
static void logWriteEscape(enum logLevel level, const char *seq) {
	if (L_Method != LOG_METHOD_ALL_ODEV)
		return;

	while (*seq)
		odevPutchar(level, *seq++, true);
}

static void logWriteChar(enum logLevel level, char c) {
	if (atLineStart) {
		memlogWriteChar((char)(L_LEVEL_MARK_BASE + level));
		atLineStart = false;
	}
	memlogWriteChar(c);
	if (c == '\n')
		atLineStart = true;

	switch (L_Method) {
	case LOG_METHOD_ALL_ODEV: {
		odevPutchar(level, c, false);
		break;
	}
	case LOG_METHOD_MENU_WINDOW: {
		if (c == '\n' && level >= L_MinLevel)
			UI_Invalidate();
		break;
	}
	case LOG_METHOD_NONE: {
		break;
	}
	default: {
		assert_unreachable();
	}
	}
}

static void logWriteStr(enum logLevel level, const char *str) {
	while (*str)
		logWriteChar(level, *str++);
}

static void logHeader(enum logLevel level, const char *module) {
	logWriteStr(level, module);
	logWriteStr(level, ": ");
	logWriteEscape(level, L_LevelColor[level]);
	logWriteStr(level, L_LevelTag[level]);
	logWriteEscape(level, L_COLOR_RESET);
	logWriteStr(level, ": ");
}

void _log_cont_puts(enum logLevel level, const char *str) {
	logWriteStr(level, str);
	logWriteChar(level, '\r');
	logWriteChar(level, '\n');
}

void _log_puts(enum logLevel level, const char *module, const char *str) {
	logHeader(level, module);
	_log_cont_puts(level, str);
}

static void logOut(char c, void *arg) {
	logWriteChar((enum logLevel)(uintptr_t)arg, c);
}

void _log_cont_printf(enum logLevel level, const char *fmt, ...) {
	va_list va;

	va_start(va, fmt);
	fctvprintf(logOut, (void *)(uintptr_t)level, fmt, va);
	va_end(va);
}

void _log_printf(enum logLevel level, const char *module, const char *fmt, ...) {
	va_list va;

	logHeader(level, module);
	va_start(va, fmt);
	fctvprintf(logOut, (void *)(uintptr_t)level, fmt, va);
	va_end(va);
}

void L_Init(void) {
	extern u32 __reloc_dest_start;

	/* Follow the relocated MEM1 image, including 48 MiB devkits. */
	if ((uintptr_t)&__reloc_dest_start < MEM2_CACHED_BASE) {
		memlogStart = (char *)((uintptr_t)&__reloc_dest_start + 0x00060000);
		memlogNext = memlogStart;
	}
	/*memlogWriteStr("In-Memory logger is now active\r\n"); */
	memset(memlogStart, 0, maxSize);
}

void L_MoveToWiiUMEM2(void) {
	u32 used = (u32)(memlogNext - memlogStart);
	char *newStart = (char *)NPLL_WIIU_MEMLOG_BASE;

	if (used > maxSize)
		used = maxSize;
	memcpy(newStart, memlogStart, used);
	memlogStart = newStart;
	memlogNext = newStart + used;
	if (used < maxSize)
		memset(memlogNext, 0, maxSize - used);
}
