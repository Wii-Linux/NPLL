/*
 * NPLL - Drivers - SDMMC - Compatibility with seL4
 *
 * Derived from seL4 projects_libs libsdhcdrivers:
 * Copyright 2017, Data61, CSIRO (ABN 41 687 119 230)
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#ifndef _INTERNAL_SDMMC_COMPAT_H
#define _INTERNAL_SDMMC_COMPAT_H

#define UNUSED __attribute__((unused))
#if 0
#define ZF_LOGD(...) _log_printf(LOG_VERBOSE, MODULE, __VA_ARGS__); _log_cont_puts(LOG_VERBOSE, "");
#else
#define ZF_LOGD(...) (void)0
#endif
#define ZF_LOGE(...) _log_printf(LOG_ERROR, MODULE, __VA_ARGS__); _log_cont_puts(LOG_ERROR, "");

#endif /* _INTERNAL_SDMMC_COMPAT_H */
