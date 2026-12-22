/*
 * NPLL - Logging
 *
 * Copyright (C) 2026 Techflash
 */

#ifndef _LOG_INTERNAL_H
#define _LOG_INTERNAL_H

/*
 * Log levels, lowest to highest severity.
 *  VERBOSE: debug spam
 *  INFO:    something noteworthy going on, good or bad
 *  WARNING: noteworthy, bad, and unusual, but not necessarily a problem
 *  ERROR:   some problem has occurred
 *  FATAL:   panic messages and related preceding messages
 */
enum logLevel {
	LOG_VERBOSE,
	LOG_INFO,
	LOG_WARNING,
	LOG_ERROR,
	LOG_FATAL,
	LOG_LEVEL_COUNT
};

/* each line in the in-memory log is prefixed with a byte of (L_LEVEL_MARK_BASE + level) */
#define L_LEVEL_MARK_BASE 1

enum logMethod {
	LOG_METHOD_ALL_ODEV,
	LOG_METHOD_MENU_WINDOW,
	LOG_METHOD_NONE,
};

extern enum logMethod L_Method;
/* minimum level shown in the debug logs window of the UI, or anywhere for EMBEDDED */
extern enum logLevel L_MinLevel;
extern void L_Init(void);
extern void L_MoveToWiiUMEM2(void);
extern void L_GetMemlogBounds(const char **start, const char **end);

/* indicator text (e.g. "[WARN]") and ANSI color sequence for each level */
extern const char *const L_LevelTag[LOG_LEVEL_COUNT];
extern const char *const L_LevelColor[LOG_LEVEL_COUNT];
#define L_COLOR_RESET "\x1b[0m"

/* "<module>: [LVL] <message>" */
extern void _log_puts(enum logLevel level, const char *module, const char *str);
extern void _log_printf(enum logLevel level, const char *module, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
/* continue / extend a line that was already started, no header */
extern void _log_cont_puts(enum logLevel level, const char *str);
extern void _log_cont_printf(enum logLevel level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#endif /* _LOG_INTERNAL_H */
