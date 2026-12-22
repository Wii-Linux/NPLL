/*
 * NPLL - Hollywood/Latte Hardware - AES Engine
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "AES"

#include <assert.h>
#include <errno.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/hollywood/aes.h>
#include <npll/hollywood/ahb.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/utils.h>

REGISTER_DRIVER(aesDrv);
struct aesRegs {
	vu32 ctrl;
	vu32 src;
	vu32 dest;
	vu32 key;
	vu32 iv;
};

static volatile struct aesRegs *const regs = (volatile struct aesRegs *)HOLLYWOOD_AES_BASE;

#define AES_CTRL_IV   BIT(12)
#define AES_CTRL_DEC  BIT(27)
#define AES_CTRL_ENA  BIT(28)
#define AES_CTRL_ERR  BIT(29)
#define AES_CTRL_IRQ  BIT(30)
#define AES_CTRL_EXEC BIT(31)

/*
 * The blocks field is only 12-bit, interpreted as [num blocks - 1], meaning
 * the max that the engine can encrypt/decrypt/copy in one go is 4096 blocks
 */
#define AES_MAX_BYTES (4096u * 16u)

static void aesIRQ(enum irqDev dev) {
	(void)dev;
}

static int aesReset(void) {
	bool irqs;
	u64 tb = mftb();

	irqs = IRQ_DisableSave();

	while (regs->ctrl & AES_CTRL_EXEC) {
		if (T_HasElapsed(tb, 100 * 1000)) {
			log_printf(LOG_ERROR, "timeout on AES eng to be free, ctrl=0x%08x\r\n", regs->ctrl);
			IRQ_Restore(irqs);
			return -ETIMEDOUT;
		}
	}

	/* it's ready, let's reset it */
	regs->ctrl = 0;
	while (regs->ctrl & AES_CTRL_EXEC) {
		if (T_HasElapsed(tb, 100 * 1000)) {
			log_printf(LOG_ERROR, "timeout on AES eng to reset, ctrl=0x%08x\r\n", regs->ctrl);
			IRQ_Restore(irqs);
			return -ETIMEDOUT;
		}
	}

	IRQ_Restore(irqs);
	return 0;
}

static int aesOp(const char *func, const void *in, void *out, u32 *iv, u32 *key, size_t size, u32 aesCtrlFlags) {
	int ret;
	u64 tb;
	u32 ctrl, elapsed, chunk;
	size_t origSize = size;
	const u8 *cursorIn = in, *cursorOut = out;
	bool irqs, first = true;

	assert(H_ConsoleInfo.hwCfg != CONSOLE_TYPE_GAMECUBE);

	irqs = IRQ_DisableSave();

	if (size < 16 || size & 15) {
		log_printf(LOG_ERROR, "%s: invalid size: %zu\r\n", func, size);
		IRQ_Restore(irqs);
		return -EINVAL;
	}
	if ((uintptr_t)in & 15 || !in) {
		log_printf(LOG_ERROR, "%s: invalid source: %08x\r\n", func, (u32)(uintptr_t)in);
		IRQ_Restore(irqs);
		return -EINVAL;
	}
	if ((uintptr_t)out & 15 || !out) {
		log_printf(LOG_ERROR, "%s: invalid dest: %08x\r\n", func, (u32)(uintptr_t)out);
		IRQ_Restore(irqs);
		return -EINVAL;
	}

	ret = aesReset();
	if (ret) {
		log_printf(LOG_ERROR, "%s: aesReset failed: %d\r\n", func, ret);
		IRQ_Restore(irqs);
		return ret;
	}

	if (iv) {
		barrier(); regs->iv = iv[0];
		barrier(); regs->iv = iv[1];
		barrier(); regs->iv = iv[2];
		barrier(); regs->iv = iv[3]; barrier();
	}

	if (key) {
		barrier(); regs->key = key[0];
		barrier(); regs->key = key[1];
		barrier(); regs->key = key[2];
		barrier(); regs->key = key[3]; barrier();
	}

	dcache_flush(in, (u32)size);
	dcache_invalidate(out, (u32)size);
	AHB_FlushTo(AHB_AES);

	while (size) {
		chunk = size > AES_MAX_BYTES ? AES_MAX_BYTES : (u32)size;
		ctrl = AES_CTRL_EXEC | AES_CTRL_IRQ | aesCtrlFlags | ((u32)(chunk / 16) - 1) | (first ? 0 : AES_CTRL_IV) | (!iv ? AES_CTRL_IV : 0);
		regs->src = (u32)(uintptr_t)virtToPhys(cursorIn);
		regs->dest = (u32)(uintptr_t)virtToPhys(cursorOut); barrier();
		regs->ctrl = ctrl;
		tb = mftb();
		while (regs->ctrl & AES_CTRL_EXEC) {
			if (T_HasElapsed(tb, 100 * 1000)) {
				log_printf(LOG_ERROR, "%s: timeout on AES eng to finish, ctrl=0x%08x\r\n", func, regs->ctrl);
				IRQ_Restore(irqs);
				return -ETIMEDOUT;
			}
			if (irqs && IRQ_CanWait(IRQDEV_AES)) {
				elapsed = T_ElapsedUsecs(tb);
				if (elapsed < 100 * 1000)
					IRQ_WaitLocked(IRQDEV_AES, 100 * 1000 - elapsed);
			}
		}

		cursorIn += chunk;
		cursorOut += chunk;
		size -= chunk;
		first = false;
	}

	IRQ_Restore(irqs);
	AHB_FlushFrom(AHB_AES);
	dcache_invalidate(out, (u32)origSize);
	return 0;
}

static int aesHookOp(enum aesMode mode, const void *in, void *out, u32 *iv, u32 *key, size_t size) {
	switch (mode) {
	case AES_MODE_ENCRYPT:
		return aesOp("H_AESEncrypt", in, out, iv, key, size, AES_CTRL_ENA);
	case AES_MODE_DECRYPT:
		return aesOp("H_AESDecrypt", in, out, iv, key, size, AES_CTRL_ENA | AES_CTRL_DEC);
	case AES_MODE_COPY:
		return aesOp("H_AESCopy", in, out, NULL, NULL, size, 0);
	}
	return -EINVAL;
}

static void aesInit(void) {
	int ret = aesReset();
	if (ret) {
		log_printf(LOG_ERROR, "aesReset failed: %d\r\n", ret);
		aesDrv.state = DRIVER_STATE_FAULTED;
		return;
	}
	IRQ_RegisterHandler(IRQDEV_AES, aesIRQ);
	IRQ_Unmask(IRQDEV_AES);
	H_AESOp = aesHookOp;
	aesDrv.state = DRIVER_STATE_READY;
}

static void aesCleanup(void) {
	H_AESOp = NULL;
	IRQ_Mask(IRQDEV_AES);
	aesReset();
	aesDrv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(aesDrv) = {
	.name = "Hollywood/Latte AES Engine",
	.mask = DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_OTHER,
	.image = IMG_aes
};

IMAGE_ENTRY(aesInit, aesCleanup);
