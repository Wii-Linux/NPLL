/*
 * NPLL - Flipper/Hollywood Hardware - Drive Interface
 *
 * Copyright (C) 2026 Techflash
 *
 * Drive date checking / DVD-support logic based on: https://github.com/Aeplet/DiscDriveDateChecker
 *
 * Reset handling and format info from gc-linux's gcn-di driver:
 * Copyright (C) 2005-2009 The GameCube Linux Team
 * Copyright (C) 2005,2006,2007,2009 Albert Herranz
 *
 * Portions based on previous work by Scream|CT.
 *
 *
 * GameCube drive firmware patching based on Swiss: https://github.com/emukidid/swiss-gc/blob/master/cube/swiss/source/devices/dvd/dvd.c
 */

#include "di_firmware.h"
#define MODULE "DI"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <npll/block.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/endian.h>
#include <npll/flipper/di.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/types.h>
#include <npll/utils.h>
#include <npll/hollywood/gpio.h>

/* DI commands */
#define DI_CMD_INQUIRY       0x12000000
#define DI_CMD_SETEXTENSION  0x55010000
#define DI_CMD_READ_DISC_ID  0xa8000040
#define DI_CMD_READ_NORMAL   0xa8000000
#define DI_CMD_READ_DVDR     0xd0000000
#define DI_CMD_READ_PHYSINFO 0xad000000
#define DI_CMD_GET_STATUS    0xe0000000
#define DI_CMD_SET_STATUS    0xee060300
#define DI_CMD_DEBUG_BASE    0xfe110000
#define DI_CMD_DEBUG_WRITEMEM 0xfe010100
#define DI_CMD_DEBUG_READMEM 0xfe010000

/* [ff][01]MATSHITA[02][00] */
#define DI_CMD_GCN_UNLOCK1A  0xff014d41 /* [ff][01]MA */
#define DI_CMD_GCN_UNLOCK1B  0x54534849 /* TSHI */
#define DI_CMD_GCN_UNLOCK1C  0x54410200 /* TA[02][00] */

/* [ff][00]DVD-GAME[03][00] */
#define DI_CMD_GCN_UNLOCK2A  0xff004456 /* [ff][00]DV */
#define DI_CMD_GCN_UNLOCK2B  0x442d4741 /* D-GA */
#define DI_CMD_GCN_UNLOCK2C  0x4d450300 /* ME[03][00] */

/* debug bits */
#define DEBUG_STOP_DRIVE 0
#define DEBUG_START_DRIVE 0x100
#define DEBUG_ACCEPT_COPY 0x4000
#define DEBUG_DISC_CHECK 0x8000

/* DISR bits */
#define DI_SR_BRK        BIT(0)
#define DI_SR_DEINTMASK  BIT(1)
#define DI_SR_DEINT      BIT(2)
#define DI_SR_TCINTMASK  BIT(3)
#define DI_SR_TCINT      BIT(4)
#define DI_SR_BRKINTMASK BIT(5)
#define DI_SR_BRKINT     BIT(6)
#define DI_SR_INTMASKS   (DI_SR_DEINTMASK | DI_SR_TCINTMASK | DI_SR_BRKINTMASK)
#define DI_SR_INTS       (DI_SR_DEINT | DI_SR_TCINT | DI_SR_BRKINT)
#define DI_GCN_SR_UNLOCK   (DI_SR_DEINT | DI_SR_TCINT)
#define DI_GCN_SR_DMA_READ (DI_SR_DEINTMASK | DI_SR_DEINT | DI_SR_TCINTMASK | DI_SR_TCINT | DI_SR_BRKINTMASK)

/* DICVR bits */
#define DI_CVR_CVR        BIT(0)
#define DI_CVR_CVRINTMASK BIT(1)
#define DI_CVR_CVRINT     BIT(2)

/* DICR bits */
#define DI_CR_TSTART BIT(0)
#define DI_CR_DMA    BIT(1)

/* DI status bytes */
#define DI_STATUS_OK           0x00
#define DI_STATUS_LID_OPEN     0x01
#define DI_STATUS_DISC_CHANGED 0x02
#define DI_STATUS_NO_DISC      0x03
#define DI_STATUS_MOTOR_OFF    0x04
#define DI_STATUS_ID_NOT_READ  0x05

/* DI error codes */
#define DI_ERROR_OK                  0x000000
#define DI_ERROR_MOTOR_STOPPED       0x020400
#define DI_ERROR_DISC_ID_NOT_READ    0x020401
#define DI_ERROR_COVER_OPENED        0x023a00
#define DI_ERROR_SEEK_FAILED         0x030200
#define DI_ERROR_UNRECOVERABLE_READ  0x031100
#define DI_ERROR_PROTOCOL_ERROR      0x040800
#define DI_ERROR_ILLEGAL_COMMAND     0x052000
#define DI_ERROR_AUDIO_BUF_NOT_SET   0x052001
#define DI_ERROR_LBA_OUT_OF_RANGE    0x052100
#define DI_ERROR_ILLEGAL_CMD_FIELD   0x052400
#define DI_ERROR_ILLEGAL_AUDIO_CMD   0x052401
#define DI_ERROR_CONFIG_OUT_OF_PER   0x052402
/* TODO: find a real source for this; found this in CleanRip's driver but unnamed */
#define DI_ERROR_NORMAL_READ_ON_DVDR 0x053000
/* DeltaResero found this trying during DI_CMD_READ_PHYSINFO w/ an NROM */
#define DI_ERROR_READ_PINF_ON_NROM   0x053100
#define DI_ERROR_END_OF_USER_AREA    0x056300
#define DI_ERROR_MEDIA_CHANGED       0x062800
#define DI_ERROR_MEDIUM_REMOVAL_REQ  0x0b5a01

#define DI_STATUS_GET_STATUS(status) (u8)((status & 0xff000000) >> 24)
#define DI_STATUS_GET_ERR(status)    (status & 0x00ffffff)

#define DVD_BLOCK_SIZE 2048
#define DI_TIMEOUT_PRESENCE_US  (100 * 1000)
#define DI_TIMEOUT_SHORT_US     (2 * 1000 * 1000)
#define DI_TIMEOUT_STATUS_US    (5 * 1000 * 1000)
#define DI_TIMEOUT_MEDIA_US     (30 * 1000 * 1000)
#define DI_TIMEOUT_READ_US      (30 * 1000 * 1000)
#define DI_TIMEOUT_PATCH_US     (60 * 1000 * 1000)
#define DI_MEDIA_SETTLE_US      (1500 * 1000)
#define DI_MEDIA_RETRY_US       (250 * 1000)
#define GCN_DISC_SIZE ((u64)712880 * DVD_BLOCK_SIZE)
#define WII_SL_DISC_SIZE ((u64)2294912 * DVD_BLOCK_SIZE)

REGISTER_DRIVER(diDrv);
struct diRegs {
	vu32 sr;
	vu32 cvr;
	vu32 cmdbuf[3];
	vu32 mar;
	vu32 length;
	vu32 cr;
	vu32 immbuf;
	vu32 cfg;
} __attribute__((packed));
static volatile struct diRegs *regs;
static u32 driveDate;
static u32 lastDICVR;
static bool bdevRegistered = false;
static bool usingWiiDVDRRead = false;
static bool patchedGCNMedia = false;
static bool mediaValidated = false;
/* Once set, no path other than shutdown itself may touch the command engine. */
static volatile bool diStopping = true;
static u32 completionStatus;

enum diMediaState {
	DI_MEDIA_EMPTY = 0,
	DI_MEDIA_ORIGINAL,
	DI_MEDIA_DVDR_REJECTED,
	DI_MEDIA_UNKNOWN
};

RESIDENT struct diInquiryResponse H_DIInquiryResp ALIGN(32) = { 0 };

struct discID {
	u8 bytes[32];
};

struct diPhysFormatInfo {
	u8 discCategoryAndVersion;
	u8 discSizeAndRate;
	u8 discStructure;
	u8 recordingDensity;
	u32 firstDataPSN;
	u32 lastDataPSN;
	u8 pad[2036];
} __attribute__((packed));

static const struct blockTransfer diTransfers[] = {
	{
		.size = DVD_BLOCK_SIZE,
		.mode = BLOCK_TRANSFER_MULTIPLE,
		.dmaAlign = 32
	}
};

static ssize_t diRead(struct blockDevice *bdev, void *dest, size_t len, u64 off);
static struct blockDevice diBdev = {
	.name = "di",
	.size = 0, /* calculate based on actual disc at runtime */
	.blockSize = DVD_BLOCK_SIZE,
	.drvData = NULL,
	.transfers = diTransfers,
	.numTransfers = sizeof(diTransfers) / sizeof(diTransfers[0]),
	.blockAlignMode = BLOCK_ALIGN_BOUNCE,
	.dmaAlignMode = BLOCK_ALIGN_BOUNCE,
	.read = diRead,
	.write = NULL,
	.probePartitions = true,
	.flags = BLOCK_FLAG_OPTICAL
};

static const char *dateToRevWii(u32 date) {
	switch (date) {
	case DMS_D2A_DATE: return "DMS or D2A";
	case D2B_DATE: return "D2B";
	case D2C_D2E_DATE: return "D2C or D2E";
	case D3_DATE: return "D3 or D3-2";
	case D4v1_DATE: return "D4v1";
	case D4v2_DATE_1:
	case D4v2_DATE_2: return "D4v2";
	case MINI_DATE: return "Wii Mini Disc Drive?";
	case WIIU_DATE_1: return "Wii U Drive 1";
	case WIIU_DATE_2: return "Wii U Drive 2";
	default: return "Unknown";
	}
}

static int diDoCMDTimeout(u32 cmdbuf0, u32 cmdbuf1, u32 cmdbuf2, void *data, uint dataLen, uint timeoutUs);
static int diReset(void) {
	uint attempts = 0;
	int ret;

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE) {
		PI_RESET = (PI_RESET & ~PI_RESET_DI) | 1;
		udelay(12);
		PI_RESET = PI_RESET | PI_RESET_DI | 1;
	}
	else {
		HW_GPIOB_DIR |= GPIO_DI_SPIN;
		HW_GPIOB_OUT &= ~GPIO_DI_SPIN;
		HW_RESETS &= ~RESETS_RSTB_DIRSTB;
		udelay(12);
		HW_RESETS |= RESETS_RSTB_DIRSTB;
	}

	/* mask all ints */
	regs->sr = regs->sr & ~(DI_SR_BRKINT | DI_SR_DEINT | DI_SR_TCINT | DI_SR_BRKINTMASK | DI_SR_DEINTMASK | DI_SR_TCINTMASK);
	regs->cvr = regs->cvr & ~(DI_CVR_CVRINTMASK | DI_CVR_CVRINT);

	/* ack all ints */
	regs->sr |= DI_SR_BRKINT | DI_SR_DEINT | DI_SR_TCINT;
	regs->cvr |= DI_CVR_CVRINT;

	/* unmask cvrint */
	regs->sr = (regs->sr & ~(DI_SR_BRKINT | DI_SR_DEINT | DI_SR_TCINT)) | DI_SR_BRKINTMASK | DI_SR_DEINTMASK | DI_SR_TCINTMASK;
	regs->cvr = (regs->cvr & ~DI_CVR_CVRINT) | DI_CVR_CVRINTMASK;

	while (attempts < 5) {
		attempts++;
		regs->immbuf = 0;
		barrier();

		ret = diDoCMDTimeout(DI_CMD_GET_STATUS, 0, 0, NULL, 0, DI_TIMEOUT_STATUS_US);
		if (ret == 0) {
			log_printf(LOG_INFO, "reset status took %d attempts\r\n", attempts);
			return 0;
		}
		else if (ret != -ETIMEDOUT)
			return ret;
	}

	log_puts(LOG_WARNING, "Drive did not respond");
	return -ENODEV;
}

static void diAckSR(u32 ints) {
	regs->sr = (regs->sr & DI_SR_INTMASKS) | (ints & DI_SR_INTS);
	barrier();
}

static int diWaitIdle(uint timeoutUs) {
	u64 tb;
	u32 elapsed;
	bool enabled;

	tb = mftb();
	while (regs->cr & DI_CR_TSTART) {
		enabled = IRQ_DisableSave();
		if (T_HasElapsed(tb, timeoutUs)) {
			IRQ_Restore(enabled);
			return -ETIMEDOUT;
		}
		if ((regs->cr & DI_CR_TSTART) && enabled && IRQ_CanWait(IRQDEV_DI)) {
			elapsed = T_ElapsedUsecs(tb);
			if (elapsed < timeoutUs)
				IRQ_WaitLocked(IRQDEV_DI, timeoutUs - elapsed);
		}
		IRQ_Restore(enabled);
		if (!IRQ_CanWait(IRQDEV_DI))
			mdelay(1);
	}

	return 0;
}

static int diDoCMDTimeout(u32 cmdbuf0, u32 cmdbuf1, u32 cmdbuf2, void *data, uint dataLen, uint timeoutUs) {
	u32 sr, residual;
	int ret;
	bool irqs;

	if (diStopping)
		return -EINTR;

	ret = diWaitIdle(timeoutUs);
	if (ret) {
		log_printf(LOG_ERROR, "timed out waiting for DI idle; CR=%08x\r\n", regs->cr);
		return ret;
	}

	/* Make the stop check and command launch indivisible with cleanup. */
	irqs = IRQ_DisableSave();
	if (diStopping) {
		IRQ_Restore(irqs);
		return -EINTR;
	}

	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
		if (cmdbuf0 == DI_CMD_GCN_UNLOCK1A || cmdbuf0 == DI_CMD_GCN_UNLOCK2A)
			regs->sr |= DI_GCN_SR_UNLOCK;
		else if (data)
			regs->sr = DI_GCN_SR_DMA_READ;
		else
			diAckSR(DI_SR_DEINT | DI_SR_TCINT);
	}
	else
		diAckSR(DI_SR_INTS);

	completionStatus = 0;
	regs->sr = (regs->sr & ~DI_SR_INTS) | DI_SR_INTMASKS;
	regs->cmdbuf[0] = cmdbuf0;
	regs->cmdbuf[1] = cmdbuf1;
	regs->cmdbuf[2] = cmdbuf2;
	dcache_flush_invalidate(data, dataLen);
	regs->mar = (uintptr_t)virtToPhys(data);
	regs->length = dataLen;
	barrier();
	regs->cr = DI_CR_TSTART | (data ? DI_CR_DMA : 0);
	IRQ_Restore(irqs);

	ret = diWaitIdle(timeoutUs);
	if (diStopping)
		return -EINTR;
	if (ret) {
		log_puts(LOG_ERROR, "timed out waiting on cmd");
		log_printf(LOG_ERROR, "cmd: %08x %08x %08x\r\n", cmdbuf0, cmdbuf1, cmdbuf2);
		log_printf(LOG_ERROR, "DMA of %uB @ %08x\r\n", dataLen, (u32)(uintptr_t)data);
		log_printf(LOG_ERROR, "CR=%08x\r\n", regs->cr);
		return -ETIMEDOUT;
	}

	sr = (regs->sr | completionStatus) & DI_SR_INTS;
	diAckSR(sr);
	if (sr & DI_SR_BRKINT)
		return -EINTR;
	if (sr & DI_SR_DEINT)
		return -EIO;
	if (data) {
		residual = regs->length;
		if (residual) {
			log_printf(LOG_ERROR, "cmd %08x incomplete DMA: %uB left of %uB\r\n", cmdbuf0, residual, dataLen);
			return -EIO;
		}
		dcache_invalidate(data, dataLen);
	}

	return 0;
}

static int diUnlockGC(void) {
	int ret;

	/* [ff][01]MATSHITA[02][00] */
	ret = diDoCMDTimeout(DI_CMD_GCN_UNLOCK1A, DI_CMD_GCN_UNLOCK1B, DI_CMD_GCN_UNLOCK1C, NULL, 0, DI_TIMEOUT_SHORT_US);
	/* expected to produce DEINT */
	if (ret && ret != -EIO) {
		log_printf(LOG_ERROR, "GC unlock 1 failed: %d SR=%08x\r\n", ret, regs->sr);
		return ret;
	}

	/* [ff][00]DVD-GAME[03][00] */
	ret = diDoCMDTimeout(DI_CMD_GCN_UNLOCK2A, DI_CMD_GCN_UNLOCK2B, DI_CMD_GCN_UNLOCK2C, NULL, 0, DI_TIMEOUT_SHORT_US);
	if (ret)
		log_printf(LOG_ERROR, "GC unlock 2 failed: %d SR=%08x\r\n", ret, regs->sr);

	return ret;
}

static const char *diStatusUpperToStr(u8 status) {
	switch (status) {
	case DI_STATUS_OK: return "OK";
	case DI_STATUS_LID_OPEN: return "Lid Open";
	case DI_STATUS_DISC_CHANGED: return "No Disc/Disc Changed";
	case DI_STATUS_NO_DISC: return "No Disc";
	case DI_STATUS_MOTOR_OFF: return "Motor Off";
	case DI_STATUS_ID_NOT_READ: return "Disc ID Not Read";
	default: return NULL;
	}
}

static const char *diStatusErrToStr(u32 error) {
	switch (error) {
	case DI_ERROR_OK: return "OK";
	case DI_ERROR_MOTOR_STOPPED: return "Motor Stopped";
	case DI_ERROR_DISC_ID_NOT_READ: return "Disc ID Not Read";
	case DI_ERROR_COVER_OPENED: return "Medium Not Present/Cover Opened";
	case DI_ERROR_SEEK_FAILED: return "Seek Failed";
	case DI_ERROR_UNRECOVERABLE_READ: return "Unrecoverable Read";
	case DI_ERROR_PROTOCOL_ERROR: return "Protocol Error";
	case DI_ERROR_ILLEGAL_COMMAND: return "Illegal Command";
	case DI_ERROR_AUDIO_BUF_NOT_SET: return "Audio Buffer Not Set";
	case DI_ERROR_LBA_OUT_OF_RANGE: return "LBA Out Of Range";
	case DI_ERROR_ILLEGAL_CMD_FIELD: return "Illegal Command Field";
	case DI_ERROR_ILLEGAL_AUDIO_CMD: return "Illegal Audio Command";
	case DI_ERROR_CONFIG_OUT_OF_PER: return "Config Out Of Period";
	case DI_ERROR_NORMAL_READ_ON_DVDR: return "Normal Read on DVD-R";
	case DI_ERROR_READ_PINF_ON_NROM: return "Read Physical Format Info on NROM";
	case DI_ERROR_END_OF_USER_AREA: return "End Of User Area On Track";
	case DI_ERROR_MEDIA_CHANGED: return "Media Changed";
	case DI_ERROR_MEDIUM_REMOVAL_REQ: return "Operator Medium Removal Request";
	default: return NULL;
	}
}

static void diStatusToStr(u32 status, char *buf, uint len) {
	u8 upperStatus;
	u32 err;
	const char *statusStr, *errStr;
	upperStatus = DI_STATUS_GET_STATUS(status);
	err = DI_STATUS_GET_ERR(status);

	statusStr = diStatusUpperToStr(upperStatus);
	errStr = diStatusErrToStr(err);

	if (statusStr && errStr)
		snprintf(buf, len, "[ %s, %s ]", statusStr, errStr);
	else if (statusStr && !errStr)
		snprintf(buf, len, "[ %s, Unknown (0x%06x) ]", statusStr, err);
	else if (!statusStr && errStr)
		snprintf(buf, len, "[ Unknown (0x%02x), %s ]", upperStatus, errStr);
	else if (!statusStr && !errStr)
		snprintf(buf, len, "[ Unknown (0x%02x), Unknown (0x%06x) ]", upperStatus, err);
	else
		assert_unreachable();
}

static int diGetStatusRaw(u32 *status) {
	int ret;

	regs->immbuf = 0;
	barrier();

	ret = diDoCMDTimeout(DI_CMD_GET_STATUS, 0, 0, NULL, 0, DI_TIMEOUT_STATUS_US);
	if (ret)
		return ret;

	*status = regs->immbuf;
	return 0;
}

static u32 diGetStatus(void) {
	u32 status;
	int ret;

	ret = diGetStatusRaw(&status);
	if (ret)
		return (u32)ret;

	return status;
}

static int diWaitForStatus(const char *ctx, u32 *status) {
	u64 tb;
	int ret;

	tb = mftb();
	do {
		ret = diGetStatusRaw(status);
		if (!ret)
			return 0;
		if (diStopping)
			return -EINTR;

		msleep(10);
	} while (!T_HasElapsed(tb, 30 * 1000 * 1000));

	log_printf(LOG_ERROR, "%s: DI did not become ready; ret=%d CR=%08x SR=%08x\r\n", ctx, ret, regs->cr, regs->sr);
	return ret ? ret : -ETIMEDOUT;
}

static bool diStatusIsNoDisc(u32 status) {
	return DI_STATUS_GET_STATUS(status) == DI_STATUS_NO_DISC ||
	    DI_STATUS_GET_ERR(status) == DI_ERROR_COVER_OPENED;
}

static bool diStatusIsMediaChanged(u32 status) {
	return DI_STATUS_GET_STATUS(status) == DI_STATUS_DISC_CHANGED ||
	    DI_STATUS_GET_ERR(status) == DI_ERROR_MEDIA_CHANGED;
}

static int diReadRaw(void *dest, size_t len, u64 off) {
	u32 cmdbuf1, cmdbuf2, cmd;

	if ((off % DVD_BLOCK_SIZE) || (len % DVD_BLOCK_SIZE))
		return -EINVAL;

	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE || !usingWiiDVDRRead) {
		if (off >> 2 > 0xffffffff)
			return -EINVAL;
		cmd = DI_CMD_READ_NORMAL;
		cmdbuf1 = (u32)(off >> 2);
		cmdbuf2 = (u32)len;
	}
	else {
		cmd = DI_CMD_READ_DVDR;
		cmdbuf1 = (u32)(off / DVD_BLOCK_SIZE);
		cmdbuf2 = (u32)(len / DVD_BLOCK_SIZE);
	}

	return diDoCMDTimeout(cmd, cmdbuf1, cmdbuf2, dest, (uint)len, DI_TIMEOUT_READ_US);
}

static ssize_t diRead(struct blockDevice *bdev, void *dest, size_t len, u64 off) {
	int ret;
	(void)bdev;

	ret = diReadRaw(dest, len, off);
	if (ret)
		return -1;

	return (ssize_t)len;
}

static int diReadDiscSize(u64 *size) {
	struct diPhysFormatInfo info ALIGN(32);
	u32 first, last, sectors;
	int ret;

	memset(&info, 0, sizeof(info));
	ret = diDoCMDTimeout(DI_CMD_READ_PHYSINFO, 0, 0, &info, sizeof(info), DI_TIMEOUT_MEDIA_US);
	if (ret) {
		if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
			*size = GCN_DISC_SIZE;
			log_printf(LOG_WARNING, "Using fallback GameCube disc size: %llu bytes\r\n", *size);
			return 0;
		}

		/* Wii drives refuse this for original Wii discs (053100) */
		if (!usingWiiDVDRRead) {
			*size = WII_SL_DISC_SIZE;
			log_printf(LOG_WARNING, "No physical format info (%d); using fallback Wii single-layer disc size: %llu bytes\r\n", ret, *size);
			return 0;
		}

		log_printf(LOG_ERROR, "Read physical format info failed: %d\r\n", ret);
		return ret;
	}

	first = npll_be32_to_cpu(info.firstDataPSN);
	last = npll_be32_to_cpu(info.lastDataPSN);
	if (last < first || (!usingWiiDVDRRead && !first && !last)) {
		if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
			*size = GCN_DISC_SIZE;
			log_printf(LOG_WARNING, "Using fallback GameCube disc size: %llu bytes\r\n", *size);
			return 0;
		}

		*size = WII_SL_DISC_SIZE;
		log_printf(LOG_WARNING, "Using fallback Wii single-layer disc size: %llu bytes\r\n", *size);
		return 0;
	}

	sectors = last - first + 1;
	*size = (u64)sectors * DVD_BLOCK_SIZE;
	log_printf(LOG_VERBOSE, "Disc format: first PSN=%08x last PSN=%08x, size=%llu bytes\r\n", first, last, *size);
	return 0;
}

static int diRegisterMedia(void) {
	int ret;

	if (!mediaValidated) {
		log_puts(LOG_ERROR, "refusing to register unvalidated DI media");
		return -ENOMEDIUM;
	}

	if (bdevRegistered) {
		B_Unregister(&diBdev);
		bdevRegistered = false;
		diBdev.size = 0;
	}

	ret = diReadDiscSize(&diBdev.size);
	if (ret) {
		diBdev.size = 0;
		return ret;
	}
	if (!diBdev.size) {
		log_puts(LOG_ERROR, "refusing to register zero-sized DI media");
		return -EIO;
	}

	B_Register(&diBdev);
	bdevRegistered = true;
	return 0;
}

static void diIRQHandler(enum irqDev dev) {
	u32 cvr, sr, srReason;
	(void)dev;

	cvr = regs->cvr;
	sr  = regs->sr;

	if (cvr & DI_CVR_CVRINT)
		regs->cvr = cvr | DI_CVR_CVRINT;

	srReason = sr & (DI_SR_BRKINT | DI_SR_DEINT | DI_SR_TCINT);
	if (srReason) {
		completionStatus |= srReason;
		regs->sr = sr | srReason;
	}
}

static bool diBufInteresting(const u8 *buf, size_t len) {
	size_t i;
	bool allZero = true, allFF = true;

	for (i = 0; i < len; i++) {
		if (buf[i] != 0)
			allZero = false;
		if (buf[i] != 0xff)
			allFF = false;
		if (!allZero && !allFF)
			return true;
	}

	return false;
}

static int diValidateMediaRead(void) {
	u8 buf[DVD_BLOCK_SIZE] ALIGN(32);
	int ret;

	memset(buf, 0, sizeof(buf));
	ret = diReadRaw(buf, sizeof(buf), 0);
	log_printf(LOG_VERBOSE, "DI validate sector 0: ret=%d status=%08x\r\n", ret, diGetStatus());
	if (!ret && diBufInteresting(buf, sizeof(buf))) {
		mediaValidated = true;
		return 0;
	}

	memset(buf, 0, sizeof(buf));
	ret = diReadRaw(buf, sizeof(buf), 16 * DVD_BLOCK_SIZE);
	log_printf(LOG_VERBOSE, "DI validate sector 16: ret=%d status=%08x ident=%02x%02x%02x%02x%02x\r\n",
		   ret, diGetStatus(), buf[1], buf[2], buf[3], buf[4], buf[5]);
	if (!ret && diBufInteresting(buf, sizeof(buf))) {
		mediaValidated = true;
		return 0;
	}

	mediaValidated = false;
	return ret ? ret : -EIO;
}

static enum diMediaState diClassifyProbe(int readIDRet, u32 status, const struct discID *discID) {
	if (!readIDRet) {
		log_printf(LOG_INFO, "Disc ID: %02x%02x%02x%02x%02x%02x\r\n",
			discID->bytes[0], discID->bytes[1], discID->bytes[2],
			discID->bytes[3], discID->bytes[4], discID->bytes[5]);
		return DI_MEDIA_ORIGINAL;
	}

	if (H_ConsoleInfo.physConsole != CONSOLE_TYPE_GAMECUBE &&
	    DI_STATUS_GET_ERR(status) == DI_ERROR_NORMAL_READ_ON_DVDR)
		return DI_MEDIA_DVDR_REJECTED;

	if (diStatusIsNoDisc(status))
		return DI_MEDIA_EMPTY;

	if (diStatusIsMediaChanged(status))
		return DI_MEDIA_UNKNOWN;

	return DI_MEDIA_UNKNOWN;
}

static int diTryGCNPatchOnRejectedMedia(int readIDRet, u32 status);

static int diProbeNewMedia(void) {
	struct discID discID ALIGN(32);
	enum diMediaState media;
	u64 mediaChangeStart;
	u32 status;
	char statusStr[128];
	int ret;

	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE) {
		ret = diUnlockGC();
		if (ret)
			return ret;
	}

	mediaChangeStart = mftb();
tryAgain:
	memset(&discID, 0, sizeof(discID));
	mediaValidated = false;

	ret = diDoCMDTimeout(DI_CMD_READ_DISC_ID, 0, 0x20, &discID, sizeof(discID), DI_TIMEOUT_MEDIA_US);
	status = diGetStatus();
	diStatusToStr(status, statusStr, sizeof(statusStr));
	media = diClassifyProbe(ret, status, &discID);
	log_printf(LOG_VERBOSE, "Drive status: %08x %s, read ID ret=%d, media=%d, gcnPatched=%d\r\n",
		   status, statusStr, ret, media, patchedGCNMedia);

	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_GAMECUBE && patchedGCNMedia && media != DI_MEDIA_ORIGINAL) {
		ret = diValidateMediaRead();
		if (!ret)
			return diRegisterMedia();
		log_printf(LOG_ERROR, "Patched GCN media validation failed: %d\r\n", ret);
	}

	if (media == DI_MEDIA_DVDR_REJECTED && H_ConsoleInfo.physConsole != CONSOLE_TYPE_GAMECUBE) {
		log_puts(LOG_INFO, "DVD-R style read commands required");
		usingWiiDVDRRead = true;
		ret = diValidateMediaRead();
		if (ret)
			return ret;
		return diRegisterMedia();
	}
	else if (media == DI_MEDIA_EMPTY) {
		log_puts(LOG_INFO, "No disc present");
		usingWiiDVDRRead = false;
		patchedGCNMedia = false;
		return -ENOMEDIUM;
	}
	else if (media == DI_MEDIA_UNKNOWN && diStatusIsMediaChanged(status)) {
		if (!T_HasElapsed(mediaChangeStart, DI_MEDIA_SETTLE_US)) {
			udelay(DI_MEDIA_RETRY_US);
			goto tryAgain;
		}
		usingWiiDVDRRead = false;
		ret = diTryGCNPatchOnRejectedMedia(ret, status);
		if (!ret)
			return diProbeNewMedia();
		log_puts(LOG_WARNING, "No media ready after lid close; leaving media unregistered");
		return ret;
	}
	else if (media == DI_MEDIA_UNKNOWN) {
		log_printf(LOG_ERROR, "Read Disc ID failed: %d\r\n", ret);
		usingWiiDVDRRead = false;
		ret = diTryGCNPatchOnRejectedMedia(ret, status);
		if (!ret)
			return diProbeNewMedia();
		return ret;
	}
	else {
		usingWiiDVDRRead = false;
		ret = diValidateMediaRead();
		if (ret)
			return ret;
		return diRegisterMedia();
	}
}

#if 0
static int diReadMem32(u32 addr, u32 *dat) {
	int ret;

	if (diStopping)
		return -EINTR;
	ret = diWaitIdle(DI_TIMEOUT_PATCH_US);
	if (ret)
		return ret;

	regs->sr = 0x2E;
	regs->cvr = 0;
	regs->cmdbuf[0] = DI_CMD_DEBUG_READMEM;
	regs->cmdbuf[1] = addr;
	regs->cmdbuf[2] = 0x00010000;
	regs->immbuf = 0;
	regs->cr = DI_CR_TSTART;

	ret = diWaitIdle(DI_TIMEOUT_PATCH_US);
	if (ret) {
		log_printf(LOG_ERROR, "debug readmem timeout addr=%08x CR=%08x\r\n", addr, regs->cr);
		return ret;
	}

	*dat = regs->immbuf;
	return 0;
}
#endif

static int diWriteMem32(u32 addr, u32 dat) {
	int ret;
	bool irqs;

	/* Swiss does this jank, and I don't think it could be adapted well into a real command (DMA 0B to address 0?) */
	if (diStopping)
		return -EINTR;
	ret = diWaitIdle(DI_TIMEOUT_PATCH_US);
	if (ret)
		return ret;

	irqs = IRQ_DisableSave();
	if (diStopping) {
		IRQ_Restore(irqs);
		return -EINTR;
	}
	regs->sr = 0x2E;
	regs->cvr = 0;
	regs->cmdbuf[0] = DI_CMD_DEBUG_WRITEMEM;
	regs->cmdbuf[1] = addr;
	regs->cmdbuf[2] = 0x00040000;
	regs->mar = 0;
	regs->length = 0;
	regs->cr = DI_CR_TSTART | DI_CR_DMA;
	IRQ_Restore(irqs);
	ret = diWaitIdle(DI_TIMEOUT_PATCH_US);
	if (ret) {
		log_printf(LOG_ERROR, "debug writemem setup timeout addr=%08x CR=%08x\r\n", addr, regs->cr);
		return ret;
	}

	/* executing it as a command????? */
	irqs = IRQ_DisableSave();
	if (diStopping) {
		IRQ_Restore(irqs);
		return -EINTR;
	}
	regs->sr = 0x2E;
	regs->cvr = 0;
	regs->cmdbuf[0] = dat;
	regs->cr = DI_CR_TSTART;
	IRQ_Restore(irqs);
	ret = diWaitIdle(DI_TIMEOUT_PATCH_US);
	if (ret)
		log_printf(LOG_ERROR, "debug writemem data timeout addr=%08x dat=%08x CR=%08x\r\n", addr, dat, regs->cr);
	return ret;
}

#if 0
static int diReadMemArray(u32 addr, void *buf, u32 size) {
	u32 *ptr = (u32 *)buf;
	int ret;
	int rem = (int)size;

	while (rem > 0) {
		ret = diReadMem32(addr, ptr);
		if (ret)
			return ret;
		ptr++;
		addr += 4;
		rem -= 4;
	}

	return 0;
}
#endif

static int diWriteMemArray(u32 addr, const void *buf, u32 size) {
	const u32 *ptr = (const u32 *)buf;
	int ret;
	int rem = (int)size;

	while (rem > 0) {
		ret = diWriteMem32(addr, *ptr++);
		if (ret)
			return ret;
		addr += 4;
		rem -= 4;
	}

	return 0;
}

static const void *drivePatchPtr(void) {
	if (driveDate == 0x20020402)
		return &drive04firmware;
	if (driveDate == 0x20010608)
		return &drive06firmware;
	if (driveDate == 0x20010831)
		return &driveQfirmware;
	if (driveDate == 0x20020823)
		return &drive08firmware;
	return NULL;
}

static int diApplyGCNPatches(void) {
	const void *patchCode;
	int ret;

	patchCode = drivePatchPtr();
	if(patchCode == NULL)
		return -ENODEV;    /* Unsupported drive */

	log_printf(LOG_INFO, "Drive date %08x\r\n", driveDate);
	log_puts(LOG_VERBOSE, "Unlocking drive");
	ret = diUnlockGC();
	if (ret)
		return ret;
	log_puts(LOG_VERBOSE, "Write patch");
	ret = diWriteMemArray(0xff40d000, patchCode, 0x1F0);
	if (ret)
		return ret;
	ret = diWriteMem32(0x804c, 0x00d04000);
	if (ret)
		return ret;
	log_printf(LOG_VERBOSE, "Set extension %08x\r\n", diGetStatus());
	ret = diDoCMDTimeout(DI_CMD_SETEXTENSION, 0, 0, NULL, 0, DI_TIMEOUT_PATCH_US);
	if (ret)
		return ret;
	log_printf(LOG_VERBOSE, "Unlock again %08x\r\n", diGetStatus());
	ret = diUnlockGC();
	if (ret)
		return ret;
	log_printf(LOG_VERBOSE, "Debug Motor On %08x\r\n", diGetStatus());
	ret = diDoCMDTimeout(DI_CMD_DEBUG_BASE | DEBUG_ACCEPT_COPY | DEBUG_START_DRIVE, 1, 0, NULL, 0, DI_TIMEOUT_PATCH_US);
	if (ret && ret != -EIO)
		return ret;
	if (ret == -EIO)
		log_puts(LOG_WARNING, "Debug Motor On signaled DEINT; continuing");
	log_printf(LOG_VERBOSE, "Set Status %08x\r\n", diGetStatus());
	ret = diDoCMDTimeout(DI_CMD_SET_STATUS, 0, 0, NULL, 0, DI_TIMEOUT_PATCH_US);
	if (ret)
		return ret;
	log_printf(LOG_VERBOSE, "Set Status - done %08x\r\n", diGetStatus());
	patchedGCNMedia = true;
	return 0;
}

static int diTryGCNPatchOnRejectedMedia(int readIDRet, u32 status) {
	char statusStr[128];
	int ret;

	if (H_ConsoleInfo.physConsole != CONSOLE_TYPE_GAMECUBE || patchedGCNMedia || !drivePatchPtr())
		return -EAGAIN;
	if (!readIDRet || diStatusIsNoDisc(status))
		return -EAGAIN;

	diStatusToStr(status, statusStr, sizeof(statusStr));
	log_printf(LOG_WARNING, "GCN media may need firmware patch: read ID ret=%d status=%08x %s\r\n",
		   readIDRet, status, statusStr);
	log_puts(LOG_WARNING, "suspected stock GCN drive fw rejecting DVD-R, trying patches");
	ret = diApplyGCNPatches();
	if (ret) {
		log_printf(LOG_ERROR, "Firmware patch failed: %d\r\n", ret);
		log_puts(LOG_WARNING, "Resetting DI after failed firmware patch");
		diReset();
		return ret;
	}

	return 0;
}

/* can't rely on IRQs sadly, CVRINT only detects falling edge (open->closed) */
static void diCoverPoller(void *dummy) {
	static const char *const cvrToStr[2] = { "Closed", "Open" };
	int prevState, curState;
	u32 cvr, status;
	char statusStr[128];
	int ret;
	(void)dummy;
	if (diStopping)
		return;

	cvr = regs->cvr;
	prevState = !!(lastDICVR & DI_CVR_CVR);
	curState = !!(cvr & DI_CVR_CVR);
	lastDICVR = cvr;
	if (prevState == curState)
		return;

	log_printf(LOG_INFO, "DI Cover status: %s -> %s\r\n", cvrToStr[prevState], cvrToStr[curState]);

	status = diGetStatus();
	if (diStopping)
		return;
	diStatusToStr(status, statusStr, sizeof(statusStr));
	log_printf(LOG_VERBOSE, "Drive status: %08x %s\r\n", status, statusStr);

	if (curState) {
		if (bdevRegistered) {
			B_Unregister(&diBdev);
			bdevRegistered = false;
			diBdev.size = 0;
		}
		mediaValidated = false;
		usingWiiDVDRRead = false;
		patchedGCNMedia = false;
	}
	else if (!curState) {
		if (H_ConsoleInfo.physConsole != CONSOLE_TYPE_GAMECUBE) {
			log_puts(LOG_VERBOSE, "Resetting DI after lid close");
			diReset();
			if (diWaitForStatus("lid close reset", &status))
				return;
		}
		ret = diProbeNewMedia();
		if (ret == -EAGAIN)
			log_puts(LOG_WARNING, "DI media probe remains ambiguous; leaving media unregistered");
	}
}

static void diUnwedge(void) {
	if (diWaitIdle(DI_TIMEOUT_STATUS_US) == -ETIMEDOUT) {
		if (diDrv.state == DRIVER_STATE_NOT_READY)
			log_puts(LOG_ERROR, "DI still busy during shutdown!!");
		else if (diDrv.state == DRIVER_STATE_INITIALIZING ||
		    diDrv.state == DRIVER_STATE_INITIALIZING_CLEANABLE)
			log_puts(LOG_ERROR, "DI still busy during init!!");

		/* try to force it to go away */
		regs->sr |= DI_SR_BRK;

		/* welp */
		if (diWaitIdle(DI_TIMEOUT_STATUS_US) == -ETIMEDOUT)
			panic("DI is wedged!");

		/* phew, recovered */
	}
}

static bool diCanSkipReset(void) {
	u32 status;
	u8 state;
	int ret;

	if (H_ConsoleInfo.physConsole != CONSOLE_TYPE_WII)
		return false;

	ret = diGetStatusRaw(&status);
	if (ret) {
		log_printf(LOG_ERROR, "Pre-reset status request failed: %d\r\n", ret);
		return false;
	}

	/*
	 * "Lid Open" is what a Wii drive reports while empty; a reset doesn't
	 * change that, and inserting a disc gets its own reset anyway.
	 */
	state = DI_STATUS_GET_STATUS(status);
	if (state != DI_STATUS_OK && state != DI_STATUS_LID_OPEN &&
	    state != DI_STATUS_NO_DISC && state != DI_STATUS_ID_NOT_READ) {
		log_printf(LOG_VERBOSE, "Drive status %08x needs a reset\r\n", status);
		return false;
	}

	log_printf(LOG_VERBOSE, "Drive status %08x is usable, skipping reset\r\n", status);
	return true;
}

/*
 * A drive with a disc in it won't answer until the disc spins up (8-10s).
 * Resetting it with the inquiry still pending kills it until power-off.
 */
static int diWaitPresence(void) {
	u64 tb = mftb();
	u32 sr;

	log_puts(LOG_VERBOSE, "Drive busy, waiting for disc spin-up");
	while (regs->cr & DI_CR_TSTART) {
		if (T_HasElapsed(tb, DI_TIMEOUT_MEDIA_US)) {
			/* never answered; break it off before the reset */
			regs->sr |= DI_SR_BRK;
			msleep(100);
			return -ETIMEDOUT;
		}
		msleep(10);
	}

	/* Not dead, just spinning up */
	sr = regs->sr & DI_SR_INTS;
	diAckSR(sr);
	log_printf(LOG_VERBOSE, "Drive answered after %u ms (SR %02x)\r\n", T_ElapsedUsecs(tb) / 1000, sr);
	return 0;
}

/* reset the drive and wait for it to come back */
static int diResetAndWait(u32 *status) {
	if (diReset())
		return -ENODEV;
	if (diStopping)
		return -EINTR;

	return diWaitForStatus("init reset", status);
}

static void diInit(void) {
	char status[128];
	u32 rawStatus;
	int ret;
	bool irqs, skippedReset;

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
		regs = (volatile struct diRegs *)FLIPPER_DI_BASE;
	else {
		regs = (volatile struct diRegs *)HOLLYWOOD_DI_BASE;
		HW_COMPAT &= ~HW_COMPAT_DVDVIDEO;
	}

	memset(&H_DIInquiryResp, 0, sizeof(H_DIInquiryResp));

	diDrv.state = DRIVER_STATE_INITIALIZING;
	diStopping = false;

	/* GC drive dosen't respond to inquiry before reset */
	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII) {
		irqs = IRQ_DisableSave();
		regs->sr = DI_SR_INTS;
		regs->cvr = DI_CVR_CVRINT;
		ret = diDoCMDTimeout(DI_CMD_INQUIRY, 0, sizeof(H_DIInquiryResp), &H_DIInquiryResp, sizeof(H_DIInquiryResp), DI_TIMEOUT_PRESENCE_US);
		IRQ_Restore(irqs);
		if (ret == -ETIMEDOUT)
			ret = diWaitPresence();
		irqs = IRQ_DisableSave();
		if (ret) {
			/* drive is dead, keep it in reset */
			if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII)
				HW_RESETS &= ~RESETS_RSTB_DIRSTB;
			else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE)
				PI_RESET = (PI_RESET & ~PI_RESET_DI) | 1;

			diStopping = true;
			diDrv.state = DRIVER_STATE_NO_HARDWARE;
		}
		else
			diDrv.state = DRIVER_STATE_INITIALIZING_CLEANABLE;

		IRQ_Restore(irqs);
		if (ret) {
			log_printf(LOG_ERROR, "Pre-reset inquiry failed (%d); treating drive as absent\r\n", ret);
			return;
		}
	}
	if (diStopping)
		return;

	/* From this point on, pre-exec cleanup must include us. */
	diDrv.state = DRIVER_STATE_INITIALIZING_CLEANABLE;

	IRQ_RegisterHandler(IRQDEV_DI, diIRQHandler);
	IRQ_Unmask(IRQDEV_DI);

	/* try to clean up already in-flight commands */
	diUnwedge();
	if (diStopping)
		return;

	/* reset the drive, unless it's fine as it is */
	skippedReset = diCanSkipReset();
	if (diStopping)
		return;
	if (!skippedReset) {
		diUnwedge();
		if (diReset()) {
			diDrv.state = DRIVER_STATE_NO_HARDWARE;
			return;
		}
	}
	if (diStopping)
		return;

	/* get an inquiry */
	diDoCMDTimeout(DI_CMD_INQUIRY, 0, sizeof(H_DIInquiryResp), &H_DIInquiryResp, sizeof(H_DIInquiryResp), DI_TIMEOUT_PRESENCE_US);
	if (diStopping)
		return;

	log_printf(LOG_INFO, "Drive date: (MM/DD/YYYY) %02x/%02x/%04x\r\n", (H_DIInquiryResp.date & 0x0000ff00) >> 8, H_DIInquiryResp.date & 0x000000ff, (H_DIInquiryResp.date & 0xffff0000) >> 16);
	if (H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII)
		log_printf(LOG_INFO, "Drive type: %s\r\n", dateToRevWii(H_DIInquiryResp.date));
	driveDate = H_DIInquiryResp.date;
	H_SetVarEv(VAREV_DI_DEVCODE);

	if (diWaitForStatus("init reset", &rawStatus)) {
		if (diStopping)
			return;
		log_puts(LOG_ERROR, "Failed to get drive status after reset, seems dead / disconnected");
		diDrv.state = DRIVER_STATE_NO_HARDWARE;
		return;
	}

	diStatusToStr(rawStatus, status, 128);
	log_printf(LOG_VERBOSE, "Drive status: %08x %s\r\n", rawStatus, status);

	mediaValidated = false;
	usingWiiDVDRRead = false;
	patchedGCNMedia = false;

	rawStatus = diGetStatus();
	if (diStopping)
		return;
	diStatusToStr(rawStatus, status, 128);
	log_printf(LOG_VERBOSE, "Drive status: %08x %s\r\n", rawStatus, status);

	lastDICVR = regs->cvr;
	if (!(lastDICVR & DI_CVR_CVR)) {
		ret = diProbeNewMedia();
		if (diStopping)
			return;

		/* the drive may not have been as usable as it claimed */
		if (skippedReset && ret && ret != -ENOMEDIUM && !(regs->cr & DI_CR_TSTART)) {
			log_printf(LOG_WARNING, "Probe without reset failed (%d), resetting\r\n", ret);
			if (diResetAndWait(&rawStatus)) {
				if (!diStopping)
					diDrv.state = DRIVER_STATE_NO_HARDWARE;
				return;
			}
			ret = diProbeNewMedia();
			if (diStopping)
				return;
		}

		if (ret == -EAGAIN)
			log_puts(LOG_WARNING, "Initial DI media probe remains ambiguous; leaving media unregistered");
	}

	T_QueueRepeatingEvent(200 * 1000, diCoverPoller, NULL);
	if (diStopping) {
		T_CancelRepeatingEvent(diCoverPoller, NULL);
		return;
	}

	rawStatus = diGetStatus();
	if (diStopping)
		return;
	diStatusToStr(rawStatus, status, 128);
	log_printf(LOG_VERBOSE, "Drive status: %08x %s\r\n", rawStatus, status);

	/* Do not let cleanup interleave with the final state publication. */
	irqs = IRQ_DisableSave();
	if (!diStopping)
		diDrv.state = DRIVER_STATE_READY;
	IRQ_Restore(irqs);
}

static void diCleanup(void) {
	/* Publish the stop condition before cancelling callbacks or waiting. */
	diStopping = true;
	diDrv.state = DRIVER_STATE_NOT_READY;
	T_CancelRepeatingEvent(diCoverPoller, NULL);

	if (bdevRegistered) {
		B_Unregister(&diBdev);
		bdevRegistered = false;
		diBdev.size = 0;
	}
	mediaValidated = false;
	usingWiiDVDRRead = false;
	patchedGCNMedia = false;

	IRQ_Mask(IRQDEV_DI);
	diUnwedge();
	diAckSR(DI_SR_INTS);
	regs->cvr = (regs->cvr & ~DI_CVR_CVRINTMASK) | DI_CVR_CVRINT;

}

REGISTER_DRIVER(diDrv) = {
	.name = "Flipper/Hollywood Drive Interface",
	.mask = DRIVER_ALLOW_GAMECUBE | DRIVER_ALLOW_WII,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_BLOCK,
	.image = IMG_di
};

IMAGE_ENTRY(diInit, diCleanup);
