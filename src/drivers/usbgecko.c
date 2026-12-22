/*
 * NPLL - EXI devices - USB Gecko
 *
 * Copyright (C) 2025-2026 Techflash
 *
 * Derived in part from the Linux USB Gecko udbg driver:
 * Copyright (C) 2008-2009 The GameCube Linux Team
 * Copyright (C) 2008,2009 Albert Herranz
 */

#include "npll/irq.h"
#define MODULE "GECKO"

#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/output.h>
#include <npll/drivers/exi.h>
#include <npll/elf.h>
#include <npll/timer.h>
#include <npll/allocator.h>
#include <npll/log.h>
#include <string.h>

REGISTER_DRIVER(usbgeckoDrv);

#define UG_LOAD_TIMEOUT_US (5 * 1000 * 1000)

extern struct exi_device_driver usbgeckoEXIDriver;
static uint slot = (uint)-1;
static uint activeCS = 0;
static bool suppressOutput = false;
static bool pollQueued = false;

static u16 usbgeckoTransaction(u16 tx, uint port) {
	u16 rx;
	bool irqs = IRQ_DisableSave();

	H_EXISelect(port, activeCS, 32);
	H_EXIRdWrImm(port, 2, &tx, &rx);
	H_EXIDeselect(port);
	IRQ_Restore(irqs);

	return rx;
}

static int usbgeckoIsAdapterPresent(uint port) {
	return usbgeckoTransaction(0x9000, port) == 0x0470;
}

static int usbgeckoTXReady(uint port) {
	return usbgeckoTransaction(0xc000, port) & 0x0400;
}

static int usbgeckoRXReady(uint port) {
	return usbgeckoTransaction(0xd000, port) & 0x0400;
}

static int usbgeckoGetChar(uint port) {
	u16 data;

	data = usbgeckoTransaction(0xa000, port);
	if (data & 0x0800)
		return data & 0xff;
	else
		return -1;
}

static int usbgeckoTryGetChar(uint port) {
	if (!usbgeckoRXReady(port))
		return -1;

	return usbgeckoGetChar(port);
}


static void usbgeckoWriteCharRaw(const char c) {
	while (!usbgeckoTXReady(slot)) {
		/* spin */
	}

	usbgeckoTransaction(0xb000u | (u16)((u16)c << 4), slot);
}

static void usbgeckoWriteChar(const struct outputDevice *dev, const char c) {
	(void)dev;
	if (suppressOutput)
		return;

	usbgeckoWriteCharRaw(c);
}

static void usbgeckoWriteStrRaw(const char *str) {
	while (*str) {
		usbgeckoWriteCharRaw(*str);
		str++;
	}
}

static void usbgeckoWriteBufRaw(const char *buf, uint len) {
	while (len) {
		usbgeckoWriteCharRaw(*buf);
		buf++;
		len--;
	}
}

static void usbgeckoWriteStr(const struct outputDevice *dev, const char *str) {
	(void)dev;
	if (suppressOutput)
		return;

	usbgeckoWriteStrRaw(str);
}

static u8 tinyBuf[16] = { 0 };
static u8 *buf;
static uint bufIdx = 0;
static u32 binSz = 0;
static u64 lastRxTB = 0;
static enum {
	STATE_IDLE = 0,
	STATE_GET_SIZE
} usbgeckoState = STATE_IDLE;
static const u8 bufMagic[8] = { 'N', 'P', 'L', 'L', 'B', 'I', 'N', 0x7f };
static const char ackMagic = 0x06;

static void usbgeckoAck(void) {
	usbgeckoWriteBufRaw(&ackMagic, sizeof(ackMagic));
}

static void usbgeckoResetMagicSearch(u8 data) {
	if (data == bufMagic[0]) {
		tinyBuf[0] = data;
		bufIdx = 1;
	}
	else {
		bufIdx = 0;
	}
}

static void usbgeckoResetState(void) {
	suppressOutput = false;
	usbgeckoState = STATE_IDLE;
	bufIdx = 0;
	lastRxTB = 0;
}

static int usbgeckoWaitChar(u32 timeoutUsecs) {
	u64 startTB;
	int ret;

	startTB = mftb();
	while (!T_HasElapsed(startTB, timeoutUsecs)) {
		ret = usbgeckoTryGetChar(slot);
		if (ret != -1)
			return ret;
	}

	return -1;
}

static int usbgeckoReceivePayload(void) {
	int ret;

	/* Payload receive is deliberately blocking: the USB Gecko FIFO is small,
	 * so returning to the normal callback loop here can drop bytes.
	 */
	while ((u32)bufIdx != binSz) {
		ret = usbgeckoWaitChar(UG_LOAD_TIMEOUT_US);
		if (ret == -1)
			return -1;

		buf[bufIdx] = (u8)(ret & 0xff);
		bufIdx++;
	}

	return 0;
}

static void usbgeckoLaunchPayload(void) {
	int ret;

	suppressOutput = false;
	log_puts(LOG_INFO, "Preparing to launch...");

	ret = ELF_CheckValid(buf);
	if (ret) {
		log_printf(LOG_ERROR, "Invalid ELF: %d\r\n", ret);
		free(buf);
		buf = NULL;
		usbgeckoResetState();
		return;
	}

	/* valid ELF, let's load it... */
	log_puts(LOG_INFO, "Launching ELF, goodbye!");
	ret = ELF_LoadMem(buf);
	log_printf(LOG_ERROR, "ELF launch failed: %d\r\n", ret);
	free(buf);
	buf = NULL;
	usbgeckoResetState();
}

static void usbgeckoPoll(void *dummy) {
	int ret;
	u8 data;
	(void)dummy;

	if (slot == (uint)-1)
		return;

	if (usbgeckoState != STATE_IDLE && lastRxTB && T_HasElapsed(lastRxTB, UG_LOAD_TIMEOUT_US)) {
		free(buf);
		buf = NULL;
		usbgeckoResetState();
		log_puts(LOG_ERROR, "USB Gecko receive timed out");
	}

again:
	/* try to get a byte */
	ret = usbgeckoTryGetChar(slot);

	if (ret == -1) /* didn't get anything */
		return;

	/* we got a byte */
	data = (u8)(ret & 0xff);
	lastRxTB = mftb();

	switch (usbgeckoState) {
	case STATE_IDLE: {
		tinyBuf[bufIdx] = data;
		bufIdx++;

		/* is what we have so far right? */
		if (memcmp(tinyBuf, bufMagic, bufIdx)) {
			usbgeckoResetMagicSearch(data);
			break;
		}

		/* yes, do we have enough? */
		if (bufIdx != sizeof(bufMagic))
			break; /* not yet */

		/* yes, move on to the next state */
		suppressOutput = true;
		usbgeckoState = STATE_GET_SIZE;
		lastRxTB = mftb();
		bufIdx = 0;
		break;
	}
	case STATE_GET_SIZE: {
		tinyBuf[bufIdx] = data;
		bufIdx++;

		/* do we have enough? */
		if (bufIdx != 4)
			break; /* not yet */

		/* yes, interpret the size as a big-endian 32-bit integer */
		binSz = ((u32)tinyBuf[0] << 24) |
			((u32)tinyBuf[1] << 16) |
			((u32)tinyBuf[2] << 8) |
			(u32)tinyBuf[3];

		/* is it sensical? */
		/* a binary of 16M should never OOM, even on GameCube (though the load would fail since it'd overwrite itself) - any larger doesn't make any sense to load over USB Gecko anyways since it'd be so miserably slow */
		if (binSz > (16 * 1024 * 1024) || binSz <= sizeof(Elf32_Ehdr)) {
			/* hey now you can't do that */
			usbgeckoResetState();
			log_printf(LOG_ERROR, "Cannot possibly receive binary of nonsense size: %u\r\n", binSz);
			break;
		}

		/* allocate our scratch buffer in MEM2 if possible */
		if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
			buf = M_PoolAlloc(POOL_MEM1, binSz, 4);
		else
			buf = M_PoolAlloc(POOL_MEM2, binSz, 4);

		if (!buf) {
			usbgeckoResetState();
			log_printf(LOG_ERROR, "Memory allocation for binary of size %u failed\r\n", binSz);
			break;
		}

		memset(buf, 0, binSz);

		/* yes, we can receive that */
		log_printf(LOG_INFO, "Receiving binary with size: %u...\r\n", binSz);
		bufIdx = 0;
		usbgeckoAck();
		ret = usbgeckoReceivePayload();
		if (ret) {
			uint received = bufIdx;
			u32 expected = binSz;

			free(buf);
			buf = NULL;
			usbgeckoResetState();
			log_printf(LOG_ERROR, "USB Gecko receive timed out after %u/%u bytes\r\n", received, expected);
			break;
		}
		usbgeckoAck();
		usbgeckoLaunchPayload();
		break;
	}
	}

	goto again;
}

static const struct outputDevice outDev = {
	.writeChar = usbgeckoWriteChar,
	.writeStr = usbgeckoWriteStr,
	.name = "USB Gecko",
	.driver = &usbgeckoDrv,
	.ansiEscSupport = true,
	.columns = 80,
	.rows = 25
};

static int usbgeckoEXIProbe(struct exi_device *dev) {
	if (slot != (uint)-1)
		return -1;

	slot = dev->channel;
	activeCS = dev->cs;
	if (!usbgeckoIsAdapterPresent(slot)) {
		slot = (uint)-1;
		activeCS = 0;
		return -1;
	}

	dev->drv_data = &usbgeckoDrv;
	usbgeckoDrv.state = DRIVER_STATE_READY;

	usbgeckoWriteStr(&outDev, "USB Gecko driver is now enabled in ");
	usbgeckoWriteStr(&outDev, dev->name);
	usbgeckoWriteStr(&outDev, "\r\n");
	O_AddDevice(&outDev);

	if (!pollQueued) {
		T_QueueRepeatingEvent(10 * 1000, usbgeckoPoll, NULL);
		pollQueued = true;
	}

	return 0;
}

static void usbgeckoEXIRemove(struct exi_device *dev) {
	if (dev->drv_data)
		O_RemoveDevice(&outDev);

	free(buf);
	buf = NULL;
	dev->drv_data = NULL;
	slot = (uint)-1;
	activeCS = 0;
	usbgeckoResetState();
	usbgeckoDrv.state = DRIVER_STATE_NO_HARDWARE;
}

/* the EXI core finds this one by name, so it stays; the entry points are filled in by usbgeckoInit */
RESIDENT struct exi_device_driver usbgeckoEXIDriver = {
	.name = "USB Gecko"
};

static void usbgeckoInit(void) {
	if (exiDrv.state != DRIVER_STATE_READY) {
		usbgeckoDrv.state = DRIVER_STATE_NEED_DEP;
		return;
	}

	usbgeckoEXIDriver.probe = usbgeckoEXIProbe;
	usbgeckoEXIDriver.remove = usbgeckoEXIRemove;
	(void)H_EXIRegisterDriver(&usbgeckoEXIDriver);
	if (usbgeckoDrv.state != DRIVER_STATE_READY)
		usbgeckoDrv.state = DRIVER_STATE_NO_HARDWARE;
}

static void usbgeckoCleanup(void) {
	H_EXIUnregisterDriver(&usbgeckoEXIDriver);
	usbgeckoEXIDriver.probe = NULL;
	usbgeckoEXIDriver.remove = NULL;
	if (slot != (uint)-1)
		O_RemoveDevice(&outDev);
	slot = (uint)-1;
	usbgeckoDrv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(usbgeckoDrv) = {
	.name = "USB Gecko",
	.mask = DRIVER_ALLOW_ALL,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_CRITICAL,
	.image = IMG_usbgecko
};

IMAGE_ENTRY(usbgeckoInit, usbgeckoCleanup);
