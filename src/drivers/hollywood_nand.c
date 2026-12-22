/*
 * NPLL - Drivers - Hollywood/Latte Hardware - NAND Interface
 *
 * Copyright (C) 2026 Techflash
 *
 * Mainly based on MINI's NAND code:
 * Copyright (C) 2008, 2009	Haxx Enterprises <bushing@gmail.com>
 * Copyright (C) 2008, 2009	Sven Peter <svenpeter@gmail.com>
 * Copyright (C) 2008, 2009	Hector Martin "marcan" <marcan@marcansoft.com>
 *
 * Wii U specifics based on linux-loader's NAND code:
 *  Copyright (C) 2021          rw-r-r-0644
 *  Copyright (C) 2016          SALT
 *  Copyright (C) 2016          Daz Jones <daz@dazzozo.com>
 *
 *  Copyright (C) 2008, 2009    Haxx Enterprises <bushing@gmail.com>
 *  Copyright (C) 2008, 2009    Sven Peter <svenpeter@gmail.com>
 *  Copyright (C) 2008, 2009    Hector Martin "marcan" <marcan@marcansoft.com>
 */

#define MODULE "hollywood_nand"

#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/fs.h>
#include <npll/hollywood/ahb.h>
#include <npll/irq.h>
#include <npll/linux.h>
#include <npll/memtrain.h>
#include <npll/log.h>
#include <npll/scfm.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/types.h>
#include <npll/soc.h>
#include <npll/utils.h>
#include <npll/wii_configs.h>
#include "../fs/sffs.h"

REGISTER_DRIVER(nandDrv);
#define NAND_ECC_SIZE 64
#define NAND_PAGE_SIZE 2048
#define NAND_SIZE (512 * 1024 * 1024)

#define NAND_BANK_DIV2    BIT(0)
#define NAND_BANK_DEVSEL  BIT(1)
#define NAND_BANK_FL_4    BIT(2) /* set by bsp:fla for revisions after latte A2X */

/*
 * FIXME: Wii IOS always sets the DIV2 bit, and linux-loader always set this
 * when accessing SLCCMPT, and cleared it when accessing the main SLC.
 * This is somewhat suspicious, as this is a timing configuration bit, not
 * a bank selection bit.
 */
#define NAND_BANK_SLCCMPT (0u | NAND_BANK_DIV2)
#define NAND_BANK_SLC     NAND_BANK_DEVSEL

/* NAND Commands */
#define NAND_CMD_RESET      0xff
#define NAND_CMD_CHIPID     0x90
#define NAND_CMD_GETSTATUS  0x70
#define NAND_CMD_ERASE_PRE  0x60
#define NAND_CMD_ERASE_POST 0xd0
#define NAND_CMD_READ_PRE   0x00
#define NAND_CMD_READ_POST  0x30
#define NAND_CMD_WRITE_PRE  0x80
#define NAND_CMD_WRITE_POST 0x10

/* NAND_CTRL bits */
#define NAND_CTRL_EXEC      BIT(31)
#define NAND_CTRL_IRQ       BIT(30)
#define NAND_CTRL_ERROR     BIT(29)
#define NAND_CTRL_WAIT      BIT(15)
#define NAND_CTRL_WR        BIT(14)
#define NAND_CTRL_RD        BIT(13)
#define NAND_CTRL_ECC       BIT(12)

/* NAND_CONFIG bits */
#define NAND_CONFIG_WP_WIIU BIT(31)
#define NAND_CONFIG_ENABLE  BIT(27)
/* magic values from linux-loader */
#define NAND_CONFIG_MAGIC_WIIU_INIT 0x743e3effu
#define NAND_CONFIG_MAGIC_WIIU_NORM 0x550f1effu
/* magic value from MINI */
#define NAND_CONFIG_MAGIC_WII 0x4b3e0e7fu

struct nandRegs {
	vu32 ctrl;
	vu32 config;
	vu32 addr1;
	vu32 addr2;
	vu32 databuf;
	vu32 eccbuf;
	vu32 bank;
	vu32 unk1;
	vu32 unk2;
	vu32 unk3;
	vu32 unk4;
	vu32 unk5;
	vu32 bankCtrl;
	vu32 unk6;
	vu32 unk7;
	vu32 unk8;
	vu32 unk9;
};

struct nandDevInfo {
	u32 bank;
};

static ssize_t nandRead(struct blockDevice *bdev, void *dest, size_t len, u64 off);

static volatile struct nandRegs *const regs = (volatile struct nandRegs *)HOLLYWOOD_NAND_BASE;
static const struct blockTransfer nandTransfers[] = {
	/* ECC only; ECC needs insane alignment */
	{
		.size = NAND_ECC_SIZE,
		.mode = BLOCK_TRANSFER_EXACT,
		.dmaAlign = 128
	},
	/* data only */
	{
		.size = NAND_PAGE_SIZE,
		.mode = BLOCK_TRANSFER_EXACT,
		.dmaAlign = 32
	},
	/* data + ECC */
	{
		.size = NAND_PAGE_SIZE + NAND_ECC_SIZE,
		.mode = BLOCK_TRANSFER_EXACT,
		.dmaAlign = 128
	}
};

static struct nandDevInfo wiiNANDInfo = { .bank = 0 };
static struct blockDevice wiiBdev;
static struct partition wiiBoot1Part = { .bdev = &wiiBdev, .index = 0, .offset = 0 * NAND_PAGE_SIZE, .size = 0x40 * NAND_PAGE_SIZE };
static struct partition wiiBoot2Part = { .bdev = &wiiBdev, .index = 1, .offset = 0x40 * NAND_PAGE_SIZE, .size = 0x1c0 * NAND_PAGE_SIZE };
static struct partition wiiSffsPart  = { .bdev = &wiiBdev, .index = 2, .offset = 0x200 * NAND_PAGE_SIZE, .size = 0x3fe00 * NAND_PAGE_SIZE };

static struct blockDevice wiiBdev = {
	.name = "nand0",
	.size = NAND_SIZE, /* TODO: calculate */
	.blockSize = NAND_PAGE_SIZE, /* for data this is technically right */
	.drvData = &wiiNANDInfo,
	.transfers = nandTransfers,
	.numTransfers = sizeof(nandTransfers) / sizeof(nandTransfers[0]),
	.blockAlignMode = BLOCK_ALIGN_REJECT,
	.dmaAlignMode = BLOCK_ALIGN_BOUNCE,
	.read = nandRead,
	.write = NULL,
	.partitions = { &wiiBoot1Part, &wiiBoot2Part, &wiiSffsPart },
	.numPartitions = 3,
	.probePartitions = false,
	.flags = BLOCK_FLAG_HLWD_NAND
};

static struct nandDevInfo wiiuSLCInfo = { .bank = NAND_BANK_SLC };
static struct blockDevice wiiuSLCBdev;
static struct partition wiiuSLCSFFSPart = { .bdev = &wiiuSLCBdev, .index = 0, .offset = 0, .size = NAND_SIZE };

static struct blockDevice wiiuSLCBdev = {
	.name = "nand0",
	.size = NAND_SIZE, /* TODO: calculate */
	.blockSize = NAND_PAGE_SIZE, /* for data this is technically right */
	.drvData = &wiiuSLCInfo,
	.transfers = nandTransfers,
	.numTransfers = sizeof(nandTransfers) / sizeof(nandTransfers[0]),
	.blockAlignMode = BLOCK_ALIGN_REJECT,
	.dmaAlignMode = BLOCK_ALIGN_BOUNCE,
	.read = nandRead,
	.write = NULL,
	.partitions = { &wiiuSLCSFFSPart },
	.numPartitions = 1,
	.probePartitions = false,
	.flags = BLOCK_FLAG_HLWD_NAND
};

static struct nandDevInfo wiiuSLCCmptNANDInfo = { .bank = NAND_BANK_SLCCMPT };
static struct blockDevice wiiuSLCCmptBdev;
static struct partition wiiuSLCCmptSFFSPart  = { .bdev = &wiiuSLCCmptBdev, .index = 0, .offset = 0x200 * NAND_PAGE_SIZE, .size = 0x3fe00 * NAND_PAGE_SIZE };

static struct blockDevice wiiuSLCCmptBdev = {
	.name = "nand1",
	.size = NAND_SIZE, /* TODO: calculate */
	.blockSize = NAND_PAGE_SIZE, /* for data this is technically right */
	.drvData = &wiiuSLCCmptNANDInfo,
	.transfers = nandTransfers,
	.numTransfers = sizeof(nandTransfers) / sizeof(nandTransfers[0]),
	.blockAlignMode = BLOCK_ALIGN_REJECT,
	.dmaAlignMode = BLOCK_ALIGN_BOUNCE,
	.read = nandRead,
	.write = NULL,
	.partitions = { &wiiuSLCCmptSFFSPart },
	.numPartitions = 1,
	.probePartitions = false,
	.flags = BLOCK_FLAG_HLWD_NAND
};

static void nandSetConfig(u32 bank, bool writeEnable) {
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
		return;

	regs->ctrl = 0;
	regs->config = 0;
	regs->config = (writeEnable ? 0 : NAND_CONFIG_WP_WIIU) |
		NAND_CONFIG_ENABLE |
		NAND_CONFIG_MAGIC_WIIU_NORM;
	regs->bank = bank | NAND_BANK_FL_4;
}

static void nandCalculateBufs(void **ecc, void **data, size_t len, void *buf) {
	if (len == NAND_ECC_SIZE) {
		*ecc = buf;
		*data = NULL;
	}
	else if (len == NAND_PAGE_SIZE) {
		*ecc = NULL;
		*data = buf;
	}
	else if (len == NAND_ECC_SIZE + NAND_PAGE_SIZE) {
		*ecc = buf + NAND_PAGE_SIZE;
		*data = buf;
	}
	else
		assert_unreachable();
}

static volatile bool nandCompleted;
static u32 nandCompletionStatus;
static void nandIRQ(enum irqDev dev) {
	(void)dev;
	if (regs->ctrl & NAND_CTRL_EXEC)
		return;

	nandCompletionStatus = regs->ctrl;
	nandCompleted = true;
	regs->ctrl = ~NAND_CTRL_EXEC;
}

static int nandSendCommand(u32 command, u32 addrMask, u32 flags, u32 len) {
	bool enabled;

	if (regs->ctrl & NAND_CTRL_EXEC) {
		log_puts(LOG_ERROR, "command in progress while attempting to send command");
		log_printf(LOG_ERROR, "NAND_CTRL=0x%08x\r\n", regs->ctrl);
		return -EIO;
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
		regs->ctrl = ~NAND_CTRL_EXEC;

	regs->ctrl = 0;

	enabled = IRQ_DisableSave();
	nandCompleted = false;
	regs->ctrl = NAND_CTRL_EXEC | NAND_CTRL_IRQ | (addrMask << 24) | (command << 16) | flags | len;
	IRQ_Restore(enabled);

	return 0;
}

static void nandSetupDMA(void *data, void *ecc) {
	if (data)
		regs->databuf = (uintptr_t)virtToPhys(data);
	if (ecc)
		regs->eccbuf = (uintptr_t)virtToPhys(ecc);
}

static int nandWait(void) {
	u32 ctrl, elapsed;
	u64 tb = mftb();
	bool enabled;

	while (true) {
		enabled = IRQ_DisableSave();
		ctrl = nandCompleted ? nandCompletionStatus : regs->ctrl;

		if (ctrl & NAND_CTRL_ERROR) {
			log_printf(LOG_ERROR, "NAND error, ctrl=0x%08x\r\n", ctrl);
			IRQ_Restore(enabled);
			return -EIO;
		}
		if (!(ctrl & NAND_CTRL_EXEC)) {
			IRQ_Restore(enabled);
			return 0;
		}

		if (T_HasElapsed(tb, 500 * 1000)) {
			log_printf(LOG_ERROR, "NAND timeout, ctrl=0x%08x\r\n", ctrl);
			IRQ_Restore(enabled);
			return -EIO;
		}
		if (enabled && IRQ_CanWait(IRQDEV_NAND)) {
			elapsed = T_ElapsedUsecs(tb);
			if (elapsed < 500 * 1000)
				IRQ_WaitLocked(IRQDEV_NAND, 500 * 1000 - elapsed);
		}
		IRQ_Restore(enabled);

	}
}

static ssize_t nandRead(struct blockDevice *bdev, void *dest, size_t len, u64 off) {
	int err;
	void *data, *ecc;
	struct nandDevInfo *info = bdev->drvData;

	nandCalculateBufs(&ecc, &data, len, dest);

	nandSetConfig(info->bank, false);
	regs->addr1 = 0;
	regs->addr2 = (u32)(off / NAND_PAGE_SIZE);

	err = nandSendCommand(NAND_CMD_READ_PRE, 0x1f, 0, 0);
	if (err)
		return err;

	dcache_invalidate(dest, len);

	err = nandWait();
	if (err)
		return err;

	nandSetupDMA(data, ecc);

	err = nandSendCommand(NAND_CMD_READ_POST, 0, NAND_CTRL_WAIT | NAND_CTRL_RD | (ecc ? NAND_CTRL_ECC : 0), len);
	if (err)
		return err;

	err = nandWait();
	if (err)
		return err;

	AHB_FlushFrom(AHB_NAND);
	dcache_invalidate(dest, len);
	return (ssize_t)len;
}

static void nandCleanupWiiU(void) {
	uint i;

	regs->bankCtrl = 0;
	while (regs->bankCtrl & BIT(31))
		barrier();
	regs->bankCtrl = 0;

	for (i = 0; i < 0xc0; i += 0x18) {
		/* FIXME: wtf is this????? */
		*(u32 *)(((u8 *)regs) + 0x40 + i) = 0;
		*(u32 *)(((u8 *)regs) + 0x44 + i) = 0;
		*(u32 *)(((u8 *)regs) + 0x48 + i) = 0;
		*(u32 *)(((u8 *)regs) + 0x4c + i) = 0;
		*(u32 *)(((u8 *)regs) + 0x50 + i) = 0;
		*(u32 *)(((u8 *)regs) + 0x54 + i) = 0;
	}

	regs->ctrl = 0;
	while (regs->ctrl & NAND_CTRL_EXEC)
		barrier();
	regs->ctrl = 0;

	regs->config = NAND_CONFIG_MAGIC_WIIU_INIT;
	regs->bank = NAND_BANK_SLCCMPT;
}

static int nandResetWiiU(void) {
	int i, ret;

	for (i = 0; i < 2; i++) {
		nandCleanupWiiU();

		regs->config = NAND_CONFIG_MAGIC_WIIU_INIT | NAND_CONFIG_ENABLE;

		regs->bank = NAND_BANK_FL_4 | /* ??? */
			(i ? NAND_BANK_DEVSEL | NAND_BANK_DIV2 : NAND_BANK_DIV2);

		ret = nandSendCommand(NAND_CMD_RESET, 0, NAND_CTRL_WAIT, 0);
		if (ret)
			return ret;

		ret = nandWait();
		if (ret)
			return ret;
		regs->ctrl = 0;
	}

	nandSetConfig(NAND_BANK_SLC, false);
	return 0;
}

static int nandResetWii(void) {
	int ret;

	ret = nandSendCommand(NAND_CMD_RESET, 0, NAND_CTRL_WAIT, 0);
	if (ret)
		return ret;

	ret = nandWait();
	if (ret)
		return ret;

	regs->config = NAND_CONFIG_ENABLE;
	regs->config = NAND_CONFIG_MAGIC_WII;
	return 0;
}

static void nandInit(void) {
	int ret;

	IRQ_RegisterHandler(IRQDEV_NAND, nandIRQ);
	IRQ_Unmask(IRQDEV_NAND);
	log_printf(LOG_VERBOSE, "NAND_CONFIG=%08x\r\n", regs->config);

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		if (nandResetWiiU())
			goto failed;

		B_Register(&wiiuSLCBdev);
		/*
		 * The SLC's SFFS is now the mounted FS. Pull the SCFM write-cache
		 * image into RAM before the next B_Register remounts something else;
		 * the MLC WFS reads through it so recent (SCFM-only) writes are seen.
		 * Non-fatal: without it, MLC reads fall back to the (stale) eMMC.
		 */
		if (scfmDrv.state == DRIVER_STATE_READY && FS_Mounted == &FS_SFFS)
			ret = S_SCFMLoadFile("scfm.img");
		else
			ret = -ENODEV;
		if (ret)
			log_printf(LOG_ERROR, "SCFM load failed (%d); MLC view will be stale\r\n", ret);

		B_Register(&wiiuSLCCmptBdev);
	}
	else {
		if (nandResetWii())
			goto failed;

		B_Register(&wiiBdev);

		/*
		 * B_Register has just probed and mounted the Wii SFFS partition.
		 * Capture pairings and system video preferences before another device
		 * replaces the process-global filesystem mount.
		 * Also capture the networking config.dat at the same time.
		 */
		if (FS_Mounted == &FS_SFFS) {
			WC_LoadFromSFFS();
			L_LoadNetConfigDatFromSFFS();
			H_MemTrainLoadMap();
		}
	}

	nandDrv.state = DRIVER_STATE_READY;
	return;
failed:
	IRQ_Mask(IRQDEV_NAND);
	nandDrv.state = DRIVER_STATE_FAULTED;
}

static void nandCleanup(void) {
	IRQ_Mask(IRQDEV_NAND);
	if (nandDrv.state != DRIVER_STATE_READY)
		return;

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		B_Unregister(&wiiuSLCCmptBdev);
		B_Unregister(&wiiuSLCBdev);
		nandCleanupWiiU();
	}
	else {
		B_Unregister(&wiiBdev);
		nandResetWii();
	}

	nandDrv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(nandDrv) = {
	.name = "Hollywood/Latte NAND Interface",
	.mask = DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_BLOCK,
	.initOwnsMount = true,
	.image = IMG_nand
};

IMAGE_ENTRY(nandInit, nandCleanup);
