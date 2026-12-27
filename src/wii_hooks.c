/*
 * NPLL - Wii entry points
 *
 * Copyright (C) 2026 Techflash
 *
 * The Wii support is loadable: this is the part which stays, and points into
 * it once it's up.  Until then, and on other consoles, these all fail.
 */

#include <errno.h>
#include <stddef.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/linux.h>
#include <npll/memtrain.h>
#include "wii/mini_ipc.h"

u8 netcfgTmp[NETCFG_SIZE];

static void *noStageMINI(enum miniVariant variant) {
	(void)variant;
	return NULL;
}

static bool noJumpMINI(void *image) {
	(void)image;
	return false;
}

static void noReloadIOS(u32 iosVer) {
	(void)iosVer;
}

static int noPreloadIOS(u32 iosVer) {
	(void)iosVer;
	return -ENODEV;
}

static int noPreloadChannel(u32 titleHi, u32 titleLo, u32 *iosVer) {
	(void)titleHi;
	(void)titleLo;
	(void)iosVer;
	return -ENODEV;
}

static enum MINI_Err noMINI(void) {
	return MINI_NOT_INIT;
}

static enum MINI_Err noIPCPost(u32 code, u32 tag, uint num_args, ...) {
	(void)code;
	(void)tag;
	(void)num_args;
	return MINI_NOT_INIT;
}

#ifndef EMBEDDED
static bool noResult(void) {
	return false;
}
#endif

void *(*H_WiiStageMINI)(enum miniVariant variant) = noStageMINI;
bool (*H_WiiJumpMINI)(void *image) = noJumpMINI;
void (*H_WiiReloadIOS)(u32 iosVer) = noReloadIOS;
int (*H_WiiPreloadIOS)(u32 iosVer) = noPreloadIOS;
int (*H_WiiPreloadChannel)(u32 titleHi, u32 titleLo, u32 *iosVer) = noPreloadChannel;
/* never reached: preloading the channel fails first */
void __attribute__((noreturn)) (*H_WiiBootChannel)(u32 titleHi, u32 titleLo, u32 iosVer);

enum MINI_Err (*MINI_ValidInfoHdr)(void) = noMINI;
enum MINI_Err (*MINI_Init)(void) = noMINI;
enum MINI_Err (*MINI_IPCPost)(u32 code, u32 tag, uint num_args, ...) = noIPCPost;

void (*H_MemTrainLoadMap)(void) = D_Nop;
void (*H_MemTrainSendMaps)(void) = D_Nop;
#ifndef EMBEDDED
bool (*H_MemTrainHaveResult)(void) = noResult;
void (*H_MemTrainBootDone)(void) = D_Nop;
struct menu *H_MemTrainMenu;
struct menu *H_MemTrainResultMenu;
#endif
