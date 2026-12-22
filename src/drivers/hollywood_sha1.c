/*
 * NPLL - Hollywood/Latte Hardware - SHA-1 Engine
 *
 * Copyright (C) 2026 Techflash
 */

#define MODULE "SHA1"

#include <assert.h>
#include <errno.h>
#include <npll/cache.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/hollywood/ahb.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/thread.h>
#include <npll/utils.h>
#include <npll/hollywood/sha1.h>

REGISTER_DRIVER(sha1Drv);
struct sha1Regs {
	vu32 ctrl;
	vu32 src;
	vu32 h[5];
};

static volatile struct sha1Regs *const regs = (volatile struct sha1Regs *)HOLLYWOOD_SHA1_BASE;
static const u32 iv[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };

#define SHA_CTRL_EXEC BIT(31)
#define SHA_CTRL_IRQ BIT(30)
/*
 * The blocks field is only 10-bit, interpreted as [num blocks - 1], meaning
 * the max that the engine can hash in one go is 1024 blocks
 */
#define SHA_MAX_BYTES (1024u * 64u)
static void shaIRQ(enum irqDev dev) {
	(void)dev;
}

static int sha1Reset(void) {
	bool irqs;
	u64 tb = mftb();

	irqs = IRQ_DisableSave();

	while (regs->ctrl & SHA_CTRL_EXEC) {
		if (T_HasElapsed(tb, 100 * 1000)) {
			log_printf(LOG_ERROR, "timeout on SHA-1 eng to be free, ctrl=0x%08x\r\n", regs->ctrl);
			IRQ_Restore(irqs);
			return -ETIMEDOUT;
		}
	}

	/* it's ready, let's reset it */
	regs->ctrl = 0;
	while (regs->ctrl & SHA_CTRL_EXEC) {
		if (T_HasElapsed(tb, 100 * 1000)) {
			log_printf(LOG_ERROR, "timeout on SHA-1 eng to reset, ctrl=0x%08x\r\n", regs->ctrl);
			IRQ_Restore(irqs);
			return -ETIMEDOUT;
		}
	}

	IRQ_Restore(irqs);
	return 0;
}

static int sha1Process(const void *in, u32 *out, size_t size) {
	int ret;
	u64 tb;
	u32 ctrl, elapsed, chunk;
	const u8 *cursor = in;
	bool irqs;

	assert(H_ConsoleInfo.hwCfg != CONSOLE_TYPE_GAMECUBE);

	irqs = IRQ_DisableSave();

	if (size < 64 || size & 63) {
		log_printf(LOG_ERROR, "H_SHA1Process: invalid size: %zu\r\n", size);
		IRQ_Restore(irqs);
		return -EINVAL;
	}
	if ((uintptr_t)in & 63 || !in) {
		log_printf(LOG_ERROR, "H_SHA1Process: invalid source: %08x\r\n", (u32)(uintptr_t)in);
		IRQ_Restore(irqs);
		return -EINVAL;
	}
	if ((uintptr_t)out & 3 || !out) {
		log_printf(LOG_ERROR, "H_SHA1Process: invalid dest: %08x\r\n", (u32)(uintptr_t)out);
		IRQ_Restore(irqs);
		return -EINVAL;
	}

	ret = sha1Reset();
	if (ret) {
		log_printf(LOG_ERROR, "H_SHA1Process: sha1Reset failed: %d\r\n", ret);
		IRQ_Restore(irqs);
		return ret;
	}

	barrier(); regs->h[0] = iv[0];
	barrier(); regs->h[1] = iv[1];
	barrier(); regs->h[2] = iv[2];
	barrier(); regs->h[3] = iv[3];
	barrier(); regs->h[4] = iv[4]; barrier();

	dcache_flush(in, (u32)size);
	AHB_FlushTo(AHB_SHA1);

	while (size) {
		chunk = size > SHA_MAX_BYTES ? SHA_MAX_BYTES : (u32)size;
		ctrl = SHA_CTRL_EXEC | SHA_CTRL_IRQ | (chunk / 64 - 1);
		regs->src = (u32)(uintptr_t)virtToPhys(cursor); barrier();
		regs->ctrl = ctrl;
		tb = mftb();
		while (regs->ctrl & SHA_CTRL_EXEC) {
			if (T_HasElapsed(tb, 100 * 1000)) {
				log_printf(LOG_ERROR, "H_SHA1Process: timeout on SHA-1 eng to finish, ctrl=0x%08x\r\n", regs->ctrl);
				IRQ_Restore(irqs);
				return -ETIMEDOUT;
			}
			if (irqs && IRQ_CanWait(IRQDEV_SHA1)) {
				elapsed = T_ElapsedUsecs(tb);
				if (elapsed < 100 * 1000)
					IRQ_WaitLocked(IRQDEV_SHA1, 100 * 1000 - elapsed);
			}
		}
		cursor += chunk;
		size -= chunk;
	}

	barrier(); out[0] = regs->h[0];
	barrier(); out[1] = regs->h[1];
	barrier(); out[2] = regs->h[2];
	barrier(); out[3] = regs->h[3];
	barrier(); out[4] = regs->h[4]; barrier();

	IRQ_Restore(irqs);
	return 0;
}

static void sha1Init(void) {
	int ret = sha1Reset();
	if (ret) {
		log_printf(LOG_ERROR, "sha1Reset failed: %d\r\n", ret);
		sha1Drv.state = DRIVER_STATE_FAULTED;
		return;
	}
	IRQ_RegisterHandler(IRQDEV_SHA1, shaIRQ);
	IRQ_Unmask(IRQDEV_SHA1);
	H_SHA1Op = sha1Process;
	sha1Drv.state = DRIVER_STATE_READY;
}

static void sha1Cleanup(void) {
	H_SHA1Op = NULL;
	IRQ_Mask(IRQDEV_SHA1);
	sha1Reset();
	sha1Drv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(sha1Drv) = {
	.name = "Hollywood/Latte SHA-1 Engine",
	.mask = DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_OTHER,
	.image = IMG_sha1
};

IMAGE_ENTRY(sha1Init, sha1Cleanup);
