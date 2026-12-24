/*
 * NPLL - IRQ handling
 *
 * Copyright (C) 2026 Techflash
 */

#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <npll/cpu.h>
#include <npll/console.h>
#include <npll/soc.h>
#include <npll/irq.h>
#include <npll/log_internal.h>
#include <npll/panic.h>
#include <npll/thread.h>

static irqHandler_t IRQ_Handlers[IRQDEV_MAX];
static char waitChannels[IRQDEV_MAX];

struct irqDevInfo {
	vu32 *flipperReg;
	vu32 *hollywoodReg;
	vu32 *latteReg;
	u32 flipperMask;
	u32 hollywoodMask;
	u32 latteMask;
};

static struct irqDevInfo irqDevInfo[IRQDEV_MAX] = {
	/* GPIOB */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_GPIOB, HW_IRQDEV_GPIOB },
	/* GPIO */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_GPIO, HW_IRQDEV_GPIO },
	/* SDHCI0 */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_SDHCI0, HW_IRQDEV_SDHCI0 },
	/* SDHCI1 */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_SDHCI1, HW_IRQDEV_SDHCI1 },
	/* SDHCI2 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_SDHCI2 },
	/* SDHCI3 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_SDHCI3 },
	/* RSW */
	{ &PI_INTMR, &PI_INTMR, NULL, PI_IRQDEV_RSW, PI_IRQDEV_RSW, 0 },
	/* DI */
	{ &PI_INTMR, &HW_PPCIRQMASK, NULL, PI_IRQDEV_DI, HW_IRQDEV_DI, 0 },
	/* EHCI */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_EHCI, HW_IRQDEV_EHCI },
	/* OHCI0 */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_OHCI0, HW_IRQDEV_OHCI0 },
	/* OHCI1 */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_OHCI1, HW_IRQDEV_OHCI1 },
	/* NAND Interface */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_NAND_IF, HW_IRQDEV_NAND_IF },
	/* AES Engine */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_AES_ENG, HW_IRQDEV_AES_ENG },
	/* SI */
	{ &PI_INTMR, &PI_INTMR, &LATTE_PI_INTMR, PI_IRQDEV_SI, PI_IRQDEV_SI, PI_IRQDEV_SI },
	/* SHA1 Engine */
	{ NULL, &HW_PPCIRQMASK, &LT_PPC0INT1EN, 0, HW_IRQDEV_SHA1_ENG, HW_IRQDEV_SHA1_ENG },
	/* EHCI1 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_EHCI1 },
	/* OHCI2 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_OHCI2 },
	/* EHCI2 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_EHCI2 },
	/* OHCI3 */
	{ NULL, NULL, &LT_PPC0INT2EN, 0, 0, LT_IRQDEV_OHCI3 },
	/* PI Error */
	{ &PI_INTMR, &PI_INTMR, NULL, PI_IRQDEV_PI_ERR, PI_IRQDEV_PI_ERR, 0 }
};

static void getIrqDevInfo(enum irqDev dev, vu32 **reg, u32 *mask) {
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE) {
		*reg = irqDevInfo[dev].flipperReg;
		*mask = irqDevInfo[dev].flipperMask;
	}
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII) {
		*reg = irqDevInfo[dev].hollywoodReg;
		*mask = irqDevInfo[dev].hollywoodMask;
	}
	else if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		*reg = irqDevInfo[dev].latteReg;
		*mask = irqDevInfo[dev].latteMask;
	}
	else
		__builtin_unreachable();
}

bool IRQ_CanWait(enum irqDev dev) {
	vu32 *reg;
	u32 mask;
	getIrqDevInfo(dev, &reg, &mask);
	return TH_CanBlock() && reg && (*reg & mask) && IRQ_Handlers[dev];
}

void IRQ_WaitLocked(enum irqDev dev, unsigned int timeoutUsecs) {
	TH_WaitLocked(&waitChannels[dev], timeoutUsecs);
}

void IRQ_Mask(enum irqDev dev) {
	vu32 *reg;
	u32 mask;
	getIrqDevInfo(dev, &reg, &mask);

	if (reg)
		*reg &= ~mask;
}

void IRQ_Unmask(enum irqDev dev) {
	vu32 *reg;
	u32 mask;
	getIrqDevInfo(dev, &reg, &mask);

	if (reg)
		*reg |= mask;
}


bool IRQ_DisableSave(void) {
	u32 msr;
	bool ret;

	asm("mfmsr	%0" : "=r" (msr));
	ret = !!(msr & MSR_EE);

	if (ret)
		IRQ_Disable();

	/* else already disabled, no need */

	return ret;
}

static void piErrIRQHandler(enum irqDev dev) {
	static const char *const reasons[] = {
		[PI_ESR_NO_ERROR] = "No error",
		[PI_ESR_MISALIGNED_ADDR] = "Misaligned address",
		[PI_ESR_INCORRECT_TT] = "Incorrect transfer type",
		[PI_ESR_UNSUPP_XFER_SZ] = "Unsupported transfer size",
		[PI_ESR_ADDR_OUT_OF_RNG] = "Address out of range",
		[PI_ESR_WRT_TO_ROM] = "Write to ROM",
		[PI_ESR_RD_FROM_PI_FIFO] = "Read from PI FIFO",
		[PI_ESR_RESERVED] = "Reserved"
	};
	u32 esr, ear;
	(void)dev;

	esr = PI_ESR;
	ear = PI_EAR;

	L_Method = LOG_METHOD_ALL_ODEV;
	_log_printf(LOG_FATAL, "IRQ", "PI error: %s (PIESR=0x%08x) at address 0x%08x\r\n", reasons[esr & PI_ESR_RESERVED], esr, ear);
	panic("Got PI error");
}

void IRQ_Init(void) {
	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII_U) {
		/* mask all Flipper IRQs */
		PI_INTMR = 0;

		/* ack all Flipper IRQs */
		PI_INTSR = PI_INTSR;
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII) {
		/* unmask Hollywood IRQs in the Flipper PIC */
		PI_INTMR |= PI_IRQDEV_HLWD;

		/* mask and ack all Hollywood IRQs */
		HW_PPCIRQMASK = 0;
		HW_PPCIRQFLAG = HW_PPCIRQFLAG;
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		/* mask and ack all Latte IRQs */
		LT_PPC0INT1EN = 0;
		LT_PPC0INT2EN = 0;
		LT_PPC0INT1STS = LT_PPC0INT1STS;
		LT_PPC0INT2STS = LT_PPC0INT2STS;

		LT_PPC1INT1EN = 0;
		LT_PPC1INT2EN = 0;
		LT_PPC1INT1STS = LT_PPC1INT1STS;
		LT_PPC1INT2STS = LT_PPC1INT2STS;

		LT_PPC2INT1EN = 0;
		LT_PPC2INT2EN = 0;
		LT_PPC2INT1STS = LT_PPC2INT1STS;
		LT_PPC2INT2STS = LT_PPC2INT2STS;

		/* mask and ack all IRQs in the Latte PI */
		LATTE_PI_INTMR = 0;
		LATTE_PI_INTMR0 = 0;
		LATTE_PI_INTMR1 = 0;
		LATTE_PI_INTMR2 = 0;
		LATTE_PI_INTSR = LATTE_PI_INTSR;
		LATTE_PI_INTSR0 = LATTE_PI_INTSR0;
		LATTE_PI_INTSR1 = LATTE_PI_INTSR1;
		LATTE_PI_INTSR2 = LATTE_PI_INTSR2;

		/* unmask Latte IRQs in the Latte PI */
		LATTE_PI_INTMR |= PI_IRQDEV_LATTE;
	}

	/* clear all handlers */
	memset(IRQ_Handlers, 0, sizeof(IRQ_Handlers));

	/* no-op on Wii U, it has no register for this */
	IRQ_RegisterHandler(IRQDEV_PI_ERR, piErrIRQHandler);
	IRQ_Unmask(IRQDEV_PI_ERR);
}

static void IRQ_DoHandle(enum irqDev dev) {
	if (IRQ_Handlers[dev])
		IRQ_Handlers[dev](dev);

	TH_Wake(&waitChannels[dev]);
}

void IRQ_Handle(void) {
	u32 intsr = 0, ppcirqflag, ppc0intsts;

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII_U)
		intsr = PI_INTSR;

	if (intsr & PI_IRQDEV_PI_ERR)
		IRQ_DoHandle(IRQDEV_PI_ERR);

	if (H_ConsoleInfo.hwCfg != CONSOLE_TYPE_WII_U && (intsr & PI_IRQDEV_SI)) {
		IRQ_DoHandle(IRQDEV_SI);
		PI_INTSR = PI_IRQDEV_SI;
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_GAMECUBE && intsr & PI_IRQDEV_DI) {
		IRQ_DoHandle(IRQDEV_DI);
		PI_INTSR = PI_IRQDEV_DI;
	}
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII && intsr & PI_IRQDEV_RSW) {
		PI_INTSR = PI_IRQDEV_RSW;
		IRQ_DoHandle(IRQDEV_RSW);
	}
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII && intsr & PI_IRQDEV_HLWD) {
		ppcirqflag = HW_PPCIRQFLAG;
		PI_INTSR = PI_IRQDEV_HLWD;
		if (ppcirqflag & HW_IRQDEV_NAND_IF) {
			IRQ_DoHandle(IRQDEV_NAND);
			HW_PPCIRQFLAG = HW_IRQDEV_NAND_IF;
		}
		if (ppcirqflag & HW_IRQDEV_SHA1_ENG) {
			IRQ_DoHandle(IRQDEV_SHA1);
			HW_PPCIRQFLAG = HW_IRQDEV_SHA1_ENG;
		}
		if (ppcirqflag & HW_IRQDEV_AES_ENG) {
			IRQ_DoHandle(IRQDEV_AES);
			HW_PPCIRQFLAG = HW_IRQDEV_AES_ENG;
		}
		if (ppcirqflag & HW_IRQDEV_EHCI) {
			IRQ_DoHandle(IRQDEV_EHCI0);
			HW_PPCIRQFLAG = HW_IRQDEV_EHCI;
		}
		if (ppcirqflag & HW_IRQDEV_OHCI0) {
			IRQ_DoHandle(IRQDEV_OHCI0);
			HW_PPCIRQFLAG = HW_IRQDEV_OHCI0;
		}
		if (ppcirqflag & HW_IRQDEV_OHCI1) {
			IRQ_DoHandle(IRQDEV_OHCI1);
			HW_PPCIRQFLAG = HW_IRQDEV_OHCI1;
		}
		if (ppcirqflag & HW_IRQDEV_GPIOB) {
			HW_PPCIRQFLAG = HW_IRQDEV_GPIOB;
			IRQ_DoHandle(IRQDEV_GPIOB);
		}
		if (ppcirqflag & HW_IRQDEV_GPIO) {
			HW_PPCIRQFLAG = HW_IRQDEV_GPIO;
			IRQ_DoHandle(IRQDEV_GPIO);
		}
		if (ppcirqflag & HW_IRQDEV_SDHCI0) {
			HW_PPCIRQFLAG = HW_IRQDEV_SDHCI0;
			IRQ_DoHandle(IRQDEV_SDHCI0);
		}
		if (ppcirqflag & HW_IRQDEV_SDHCI1) {
			HW_PPCIRQFLAG = HW_IRQDEV_SDHCI1;
			IRQ_DoHandle(IRQDEV_SDHCI1);
		}
		if (ppcirqflag & HW_IRQDEV_DI) {
			IRQ_DoHandle(IRQDEV_DI);
			HW_PPCIRQFLAG = HW_IRQDEV_DI;
		}
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		intsr = LATTE_PI_INTSR;
		if (intsr & PI_IRQDEV_SI) {
			IRQ_DoHandle(IRQDEV_SI);
			LATTE_PI_INTSR = PI_IRQDEV_SI;
		}
		if (!(intsr & PI_IRQDEV_LATTE))
			return;

		ppc0intsts = LT_PPC0INT1STS;
		if (ppc0intsts & HW_IRQDEV_NAND_IF) {
			IRQ_DoHandle(IRQDEV_NAND);
			LT_PPC0INT1STS = HW_IRQDEV_NAND_IF;
		}
		if (ppc0intsts & HW_IRQDEV_SHA1_ENG) {
			IRQ_DoHandle(IRQDEV_SHA1);
			LT_PPC0INT1STS = HW_IRQDEV_SHA1_ENG;
		}
		if (ppc0intsts & HW_IRQDEV_AES_ENG) {
			IRQ_DoHandle(IRQDEV_AES);
			LT_PPC0INT1STS = HW_IRQDEV_AES_ENG;
		}
		if (ppc0intsts & HW_IRQDEV_EHCI) {
			IRQ_DoHandle(IRQDEV_EHCI0);
			LT_PPC0INT1STS = HW_IRQDEV_EHCI;
		}
		if (ppc0intsts & HW_IRQDEV_OHCI0) {
			IRQ_DoHandle(IRQDEV_OHCI0);
			LT_PPC0INT1STS = HW_IRQDEV_OHCI0;
		}
		if (ppc0intsts & HW_IRQDEV_OHCI1) {
			IRQ_DoHandle(IRQDEV_OHCI1);
			LT_PPC0INT1STS = HW_IRQDEV_OHCI1;
		}
		if (ppc0intsts & HW_IRQDEV_GPIOB) {
			LT_PPC0INT1STS = HW_IRQDEV_GPIOB;
			IRQ_DoHandle(IRQDEV_GPIOB);
		}
		if (ppc0intsts & HW_IRQDEV_GPIO) {
			LT_PPC0INT1STS = HW_IRQDEV_GPIO;
			IRQ_DoHandle(IRQDEV_GPIO);
		}
		if (ppc0intsts & HW_IRQDEV_SDHCI0) {
			LT_PPC0INT1STS = HW_IRQDEV_SDHCI0;
			IRQ_DoHandle(IRQDEV_SDHCI0);
		}
		if (ppc0intsts & HW_IRQDEV_SDHCI1) {
			LT_PPC0INT1STS = HW_IRQDEV_SDHCI1;
			IRQ_DoHandle(IRQDEV_SDHCI1);
		}

		ppc0intsts = LT_PPC0INT2STS;
		if (ppc0intsts & LT_IRQDEV_EHCI1) {
			IRQ_DoHandle(IRQDEV_EHCI1);
			LT_PPC0INT2STS = LT_IRQDEV_EHCI1;
		}
		if (ppc0intsts & LT_IRQDEV_OHCI2) {
			IRQ_DoHandle(IRQDEV_OHCI2);
			LT_PPC0INT2STS = LT_IRQDEV_OHCI2;
		}
		if (ppc0intsts & LT_IRQDEV_EHCI2) {
			IRQ_DoHandle(IRQDEV_EHCI2);
			LT_PPC0INT2STS = LT_IRQDEV_EHCI2;
		}
		if (ppc0intsts & LT_IRQDEV_OHCI3) {
			IRQ_DoHandle(IRQDEV_OHCI3);
			LT_PPC0INT2STS = LT_IRQDEV_OHCI3;
		}
		if (ppc0intsts & LT_IRQDEV_SDHCI2) {
			LT_PPC0INT2STS = LT_IRQDEV_SDHCI2;
			IRQ_DoHandle(IRQDEV_SDHCI2);
		}
		if (ppc0intsts & LT_IRQDEV_SDHCI3) {
			LT_PPC0INT2STS = LT_IRQDEV_SDHCI3;
			IRQ_DoHandle(IRQDEV_SDHCI3);
		}

		LATTE_PI_INTSR = PI_IRQDEV_LATTE;
	}

}

void IRQ_RegisterHandler(enum irqDev dev, irqHandler_t func) {
	assert(!IRQ_Handlers[dev]);
	IRQ_Handlers[dev] = func;
}

void IRQ_Shutdown(void) {
	/* mask and ack all IRQs */
	switch (H_ConsoleInfo.hwCfg) {
	case CONSOLE_TYPE_WII_U: {
		LT_PPC0INT1EN = 0;
		LT_PPC1INT1EN = 0;
		LT_PPC2INT1EN = 0;
		LT_PPC0INT2EN = 0;
		LT_PPC1INT2EN = 0;
		LT_PPC2INT2EN = 0;

		LT_PPC0INT1STS = LT_PPC0INT1STS;
		LT_PPC1INT1STS = LT_PPC1INT1STS;
		LT_PPC2INT1STS = LT_PPC2INT1STS;
		LT_PPC0INT2STS = LT_PPC0INT2STS;
		LT_PPC1INT2STS = LT_PPC1INT2STS;
		LT_PPC2INT2STS = LT_PPC2INT2STS;
	}
		/* fallthrough */
	case CONSOLE_TYPE_WII: {
		HW_PPCIRQMASK = 0;
		HW_PPCIRQFLAG = HW_PPCIRQFLAG;
		HW_RESETS |= RESETS_RSTB_DSP;
		/* hack for libogc */
		HW_PPCIRQMASK |= HW_IRQDEV_IPCB;
	}
		/* fallthrough */
	case CONSOLE_TYPE_GAMECUBE: {
		PI_INTMR = 0;
		PI_INTSR = PI_INTSR;
		break;
	}
	}
}
