/*
 * NPLL - Drivers - Hollywood/Latte Hardware - SDMMC
 *
 * Copyright (C) 2025-2026 Techflash
 */

#define MODULE "hollywood_sdmmc"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers/mmc.h>
#include <npll/drivers/sdio.h>
#include <npll/drivers.h>
#include <npll/iostats.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/types.h>
#include <npll/utils.h>
#include "sdmmc/sdhc.h"

REGISTER_DRIVER(sdmmcDrv);
/* 4 max HCs (SDHCI0-3), 2 max cards (SD on SDHCI0, eMMC on SDHCI2) */
static sdio_host_dev_t sdioDev[4];
static mmc_card_t mmcDev[2];
static struct blockDevice sdmmcBdev[2];
static bool sdmmcRegistered[2];
static bool connectionReady, lastCardPresent;
static u32 evCounter;

/* the card detect line is bouncy while inserting, only init once it settles */
#define DEBOUNCE_US (500 * 1000)

static inline mmc_card_t bdevToMMC(struct blockDevice *bdev) {
	if (bdev == &sdmmcBdev[0])
		return mmcDev[0];
	else if (bdev == &sdmmcBdev[1])
		return mmcDev[1];
	else
		assert_unreachable();
}

static inline sdio_host_dev_t *irqToSDIO(enum irqDev dev) {
	switch (dev) {
	case IRQDEV_SDHCI0: return &sdioDev[0];
	case IRQDEV_SDHCI1: return &sdioDev[1];
	case IRQDEV_SDHCI2: return &sdioDev[2];
	case IRQDEV_SDHCI3: return &sdioDev[3];
	default: assert_unreachable();
	}
}

static const void *sdhcAddrs[4] = {
	(void *)HOLLYWOOD_SDHC0_BASE,
	(void *)HOLLYWOOD_SDHC1_BASE,
	(void *)LATTE_SDHC2_BASE,
	(void *)LATTE_SDHC3_BASE
};

static const int sdhcToBdevIdx[4] = {
	0,
	-1,
	1,
	-1
};

static const int sdmmcIRQTable[4] = {
	IRQDEV_SDHCI0,
	IRQDEV_SDHCI1,
	IRQDEV_SDHCI2,
	IRQDEV_SDHCI3
};

static const char *bdevNames[2] = {
	"sdhci0",
	"sdhci2"
};

static const struct blockTransfer sdmmcTransfers[] = {
	{
		.size = 512,
		.mode = BLOCK_TRANSFER_MULTIPLE,
		.dmaAlign = 32
	}
};

static ssize_t sdmmcRead(struct blockDevice *bdev, void *dest, size_t len, u64 off) {
	uint blkSize;
	size_t ret, startBlock, nblocks;

	if (!bdevToMMC(bdev)) {
		log_puts(LOG_ERROR, "sdmmcRead: bogus bdev");
		return -1;
	}

	blkSize = bdev->blockSize;
	startBlock = (size_t)(off / blkSize);
	nblocks = len / blkSize;

	IOSTATS_TB(tb);
	dcache_invalidate(dest, len);
	ret = (size_t)mmc_block_read(bdevToMMC(bdev), startBlock, nblocks, dest,
		(uintptr_t)virtToPhys(dest), NULL, NULL);
	if (ret != len)
		return -1;

	IOSTATS_ADD(devCount, 1);
	IOSTATS_ADD(devBytes, len);
	IOSTATS_ADD(devUsecs, T_ElapsedUsecs(tb));

	return (ssize_t)len;
}

static ssize_t sdmmcWrite(struct blockDevice *bdev, const void *src, size_t len, u64 off) {
	uint blkSize;
	size_t startBlock, nblocks;
	long ret;

	if (!bdevToMMC(bdev) || (bdev->flags & BLOCK_FLAG_READ_ONLY))
		return -1;

	blkSize = bdev->blockSize;
	startBlock = (size_t)(off / blkSize);
	nblocks = len / blkSize;

	dcache_flush(src, len);
	ret = mmc_block_write(bdevToMMC(bdev), startBlock, (uint)nblocks, src,
		(uintptr_t)virtToPhys(src), NULL, NULL);
	if (ret != (long)len)
		return -1;

	return (ssize_t)len;
}

static void sdmmcRegisterBlock(struct blockDevice *bdev, const char *name) {
	long long capacity;

	capacity = mmc_card_capacity(bdevToMMC(bdev));
	if (capacity <= 0) {
		log_puts(LOG_ERROR, "failed to get card capacity");
		return;
	}

	memset(bdev, 0, sizeof(*bdev));
	bdev->name = (char *)name;
	bdev->size = (u64)capacity;
	bdev->blockSize = (u32)mmc_block_size(bdevToMMC(bdev));
	bdev->transfers = sdmmcTransfers;
	bdev->numTransfers = sizeof(sdmmcTransfers) / sizeof(sdmmcTransfers[0]);
	bdev->blockAlignMode = BLOCK_ALIGN_BOUNCE;
	bdev->dmaAlignMode = BLOCK_ALIGN_BOUNCE;
	bdev->read = sdmmcRead;
	bdev->write = sdmmcWrite;
	bdev->probePartitions = true;
	bdev->flags = BLOCK_FLAG_STANDARD;
	if (bdev == &sdmmcBdev[1] && H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
		bdev->flags |= BLOCK_FLAG_WIIU_MLC;
	if (mmc_card_read_only(bdevToMMC(bdev)) ||
	    (bdev == &sdmmcBdev[0] &&
	     !(sdio_get_present_state(&sdioDev[0]) & SDHC_PRES_STATE_WPSPL))) {
		bdev->flags |= BLOCK_FLAG_READ_ONLY;
		log_printf(LOG_WARNING, "%s is read-only\r\n", name);
	}


	B_RegisterAsync(bdev);
}

static void sdmmcCardInserted(void) {
	int ret;

	ret = mmc_init(&sdioDev[0], &mmcDev[0]);
	if (ret) {
		log_printf(LOG_ERROR, "mmc_init failed with %d\r\n", ret);
		return;
	}

	log_puts(LOG_INFO, "card init success in CB");
	sdmmcDrv.state = DRIVER_STATE_READY;
	sdmmcRegisterBlock(&sdmmcBdev[0], bdevNames[0]);
	sdmmcRegistered[0] = true;
}

static void sdmmcCardRemoved(void) {
	log_puts(LOG_INFO, "card removed!");

	sdmmcRegistered[0] = false;
	B_Unregister(&sdmmcBdev[0]);
	sdmmcDrv.state = DRIVER_STATE_NO_HARDWARE;
	free(mmcDev[0]);
	mmcDev[0] = NULL;
	memset(&sdmmcBdev[0], 0, sizeof(sdmmcBdev[0]));

	if (sdio_reset(&sdioDev[0]))
		log_puts(LOG_ERROR, "sdmmcCB: host reset after removal failed");
}

/*
 * Runs from the timer thread once a card detect edge has settled.
 * Removals are queued with no delay, insertions after DEBOUNCE_US.
 */
static void sdmmcConnectionEvent(void *data) {
	bool present;

	if ((u32)(uintptr_t)data != evCounter || !connectionReady)
		return; /* bounced, or superseded by a newer edge */

	present = !!(sdio_get_present_state(&sdioDev[0]) & SDHC_PRES_STATE_CINST);
	if (present && !sdmmcRegistered[0])
		sdmmcCardInserted();
	else if (!present && sdmmcRegistered[0])
		sdmmcCardRemoved();
}

static void sdmmcQueueConnectionEvent(bool present) {
	/* ignore any pending edge, only the newest one matters */
	++evCounter;
	T_QueueEvent(present ? DEBOUNCE_US : 0, sdmmcConnectionEvent,
		(void *)(uintptr_t)evCounter);
}

static void sdmmcIRQ(enum irqDev dev) {
	sdio_host_dev_t *sdio = irqToSDIO(dev);
	bool present;

	if (!sdio->handle_irq)
		return;

	sdio_handle_irq(sdio, (int)dev);
	if (dev == IRQDEV_SDHCI0) {
		present = !!(sdio_get_present_state(&sdioDev[0]) & SDHC_PRES_STATE_CINST);
		if (present != lastCardPresent) {
			lastCardPresent = present;
			if (connectionReady)
				sdmmcQueueConnectionEvent(present);
		}
	}
}

static uint initializingHC;

static void sdmmcInitHost(void *arg) {
	uint i = (uint)(uintptr_t)arg;
	u32 pstate;
	int ret;
	void *addr;
	bool enabled;

	addr = (void *)sdhcAddrs[i];

	/* initialize the controller */
	ret = sdhc_init(addr, &sdmmcIRQTable[i], 1, &sdioDev[i]);
	if (ret) {
		log_printf(LOG_ERROR, "sdhc_init (SDHCI%d) failed with %d\r\n", i, ret);
		goto done;
	}
	// log_printf("sdhc_init (SDHCI%d) success\r\n", i);

	if (i == 0)
		lastCardPresent = !!(sdio_get_present_state(&sdioDev[0]) & SDHC_PRES_STATE_CINST);

	IRQ_Unmask((enum irqDev)sdmmcIRQTable[i]);
	ret = sdio_reset(&sdioDev[i]);
	if (ret) {
		log_printf(LOG_ERROR, "sdio_reset (SDHCI%d) failed with %d\r\n", i, ret);
		goto done;
	}

	/* initialize an attached MMC/SD Card */
	pstate = sdio_get_present_state(&sdioDev[i]);
	if (!(pstate & SDHC_PRES_STATE_CINST)) {
		log_printf(LOG_WARNING, "no card inserted (SDHCI%d)\r\n", i);
		goto done;
	}

	if (i != 0 && i != 2)
		goto done; /* don't do MMC init on WiFi/Toucan */

	ret = mmc_init(&sdioDev[i], &mmcDev[sdhcToBdevIdx[i]]);
	if (ret) {
		log_printf(LOG_ERROR, "mmc_init failed (SDHCI%d) with %d\r\n", i, ret);
		goto done;
	}
	log_printf(LOG_INFO, "mmc_init (SDHCI%d) success\r\n", i);

	sdmmcRegisterBlock(&sdmmcBdev[sdhcToBdevIdx[i]], bdevNames[sdhcToBdevIdx[i]]);
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U && i == 2) {
		H_ConsoleInfo.wiiu.eMMCSize = sdmmcBdev[sdhcToBdevIdx[i]].size;
		H_SetVarEv(VAREV_EMMC_SIZE);
	}
	sdmmcRegistered[sdhcToBdevIdx[i]] = true;

done:
	enabled = IRQ_DisableSave();
	initializingHC--;
	TH_Wake(&initializingHC);
	IRQ_Restore(enabled);
}

static void sdmmcInit(void) {
	uint i, maxHC;
	bool enabled;

	memset(sdioDev, 0, sizeof(sdioDev));
	memset(mmcDev, 0, sizeof(mmcDev));
	memset(sdmmcBdev, 0, sizeof(sdmmcBdev));
	memset(sdmmcRegistered, 0, sizeof(sdmmcRegistered));

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
		maxHC = 4;
	else
		maxHC = 2;

	IRQ_RegisterHandler(IRQDEV_SDHCI0, sdmmcIRQ);
	IRQ_RegisterHandler(IRQDEV_SDHCI1, sdmmcIRQ);
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		IRQ_RegisterHandler(IRQDEV_SDHCI2, sdmmcIRQ);
		IRQ_RegisterHandler(IRQDEV_SDHCI3, sdmmcIRQ);
	}

	initializingHC = maxHC;
	for (i = 0; i < maxHC; i++)
		T_QueueEvent(0, sdmmcInitHost, (void *)(uintptr_t)i);

	enabled = IRQ_DisableSave();
	while (initializingHC)
		TH_WaitLocked(&initializingHC, 0xffffffffu);
	IRQ_Restore(enabled);

	IRQ_Unmask(IRQDEV_SDHCI0);
	IRQ_Unmask(IRQDEV_SDHCI1);
	IRQ_Unmask(IRQDEV_SDHCI2);
	IRQ_Unmask(IRQDEV_SDHCI3);

	enabled = IRQ_DisableSave();
	sdmmcDrv.state = DRIVER_STATE_READY;
	connectionReady = true;
	/* catch any edge that happened while we were still initializing */
	if (lastCardPresent != sdmmcRegistered[0])
		sdmmcQueueConnectionEvent(lastCardPresent);
	IRQ_Restore(enabled);
}

static void sdmmcCleanup(void) {
	connectionReady = false;
	T_CancelEvent(sdmmcConnectionEvent, (void *)(uintptr_t)evCounter);
	++evCounter;
	IRQ_Mask(IRQDEV_SDHCI0);
	sdio_reset(&sdioDev[0]);
	IRQ_Mask(IRQDEV_SDHCI1);
	sdio_reset(&sdioDev[1]);
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		IRQ_Mask(IRQDEV_SDHCI2);
		sdio_reset(&sdioDev[2]);
		IRQ_Mask(IRQDEV_SDHCI3);
		sdio_reset(&sdioDev[3]);
	}

	if (sdmmcRegistered[0]) {
		sdmmcRegistered[0] = false;
		B_Unregister(&sdmmcBdev[0]);
		free(mmcDev[0]);
	}
	if (sdmmcRegistered[1]) {
		sdmmcRegistered[1] = false;
		B_Unregister(&sdmmcBdev[1]);
		free(mmcDev[1]);
	}
	sdmmcDrv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(sdmmcDrv) = {
	.name = "Hollywood/Latte SDMMC",
	.mask = DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_BLOCK,
	.image = IMG_sdmmc
};

IMAGE_ENTRY(sdmmcInit, sdmmcCleanup);
