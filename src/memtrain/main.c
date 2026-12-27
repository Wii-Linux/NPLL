/*
 * NPLL - MEM1 suspend training
 *
 * Copyright (C) 2026 Techflash
 *
 * Finds the slowest idle clock at which MEM1 survives suspend (or, for live clock
 * switching, which clocks it survives being switched between), either
 * untouched or with a recovery method MINI can apply.  Broadway fills MEM1
 * with a pattern, MINI suspends, and after the resume Broadway looks for words
 * that changed.
 *
 * This is a standalone program in MEM2: nothing here can depend on MEM1, which
 * means we can't use exceptions either.
 *
 * While we can't reuse actual functions from NPLL itself, we can reuse
 * headers, macros, and and inline functions.  Some code from other parts of
 * NPLL is duplicated here as a result, sometimes hacked to not waste space
 * with non-Wii compatibility.
 *
 * MEM1 is copied aside first and put back at the end, and NPLL is then started
 * again from its load image to show the result.
 */

#include <npll/cpu.h>
#include <npll/cache.h>
#include <npll/drivers/exi.h>
#include <npll/flipper/exi.h>
#include <npll/hollywood/gpio.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/types.h>
#include <npll/utils.h>
#include <stdarg.h>
#include <stddef.h>
#include "npll/rtc.h"
#include "solver.h"
#include "result.h"

#define LINE            32u

#define TB_PER_US       (243 / 4)
#define TB_PER_MS       (TB_PER_US * 1000)

/* the last line of the first 16MB holds MINI's and the loaders' magic words */
#define SKIP_LINE       0x00ffffe0u

#define BASELINE_ROUNDS 4
#define BASELINE_HOLD_MS 2000
#define VERIFY_CYCLES   20
/* far fewer when each cycle can be minutes long */
#define VERIFY_CYCLES_LARGE 6
/* quiet cycles needed in large mode, there are far fewer of them */
#define QUIET_CYCLES_LARGE  5
#define IDLE_MS         10
#define PRINT_NEW_WORDS 24
/* after a clock first meets the pass conditions, keep learning until this long */
#define EXTEND_SECONDS    (durationMin * 60)
/* a burst: a cycle unlike the others, once the first rush of discoveries is over */
#define BURST_AFTER_CYCLE 20
#define BURST_NEW_WORDS   8
/* how much of one cycle, and of the final list, gets printed */
#define CYCLE_LOG_MAX     1024
#define LIST_MAX          4096

#define PM_CODE_SUPPORTED 0x00800000u
#define PM_CODE_SUSPEND   0x00800001u
#define PM_CODE_CLK_SWITCH 0x00800004u
#define PM_SWITCHED       BIT(31)
#define PM_MAGIC          0x574c6e78u
#define PM_VERSION_NEEDED 0x00010007u
#define WAKE_TIMEOUT      2u
#define OPT_LED_ON        BIT(0)
#define OPT_KEEP_FAN      BIT(2)
/* keep VI out of reset while idle, so the AVE doesn't drive a signal */
#define OPT_KEEP_VI       BIT(5)
/* damage is what's being measured here, MINI must not panic over it */
#define OPT_NO_VERIFY     BIT(6)

struct speed {
	u32 fxdiv;
	const char *name;
};

/* slowest first: the first one that passes is the answer */
static const struct speed speeds[MT_SPEEDS] = {
	{ PM_IDLE_DIV_81MHZ, "81MHz" },
	{ PM_IDLE_DIV_97MHZ, "97.2MHz" },
	{ PM_IDLE_DIV_121MHZ, "121.5MHz" },
	{ PM_IDLE_DIV_162MHZ, "162MHz" },
};

/*
 * Live switching.  It isn't hash checked in normal use, so it has to be surer than
 * suspend: more quiet cycles, and far more verification.  Cycles are cheap, nothing
 * is powered down.  It still has to be quick enough that people will run it.
 */
#define LIVE_CLOCKS         3
#define LIVE_PROBE_CYCLES   8     /* per transition */
#define PROBE_CYCLES        100
#define LIVE_QUIET_CYCLES   200
#define LIVE_VERIFY_CYCLES  200
/*
 * durationMin is how long the whole run takes if nothing goes wrong: what isn't
 * spent on the other checks is split between training and verifying.
 */
#define LIVE_OTHER_SECONDS  90
#define LIVE_PHASE_SECONDS  ((durationMin * 60 - LIVE_OTHER_SECONDS) / 2)
/* how much counts as the newest writes, when reporting where damage is */
#define NEWEST_BYTES        0x00100000u

static const struct speed liveSpeeds[LIVE_CLOCKS] = {
	{ PM_IDLE_DIV_194MHZ, "194.4MHz" },
	{ PM_IDLE_DIV_162MHZ, "162MHz" },
	{ PM_IDLE_DIV_138MHZ, "138.9MHz" },
};

extern u8 __payload_start[], __payload_end[];

/* the compiler may emit calls to these, defined at the end */
void *memset(void *d, int c, size_t n);

/* where MEM1 is kept while it's being tested */
#define MEM1_BACKUP     (MEM2_CACHED_BASE + 0x01000000)
/* NPLL's entry point in its load image */
#define NPLL_ENTRY      (MEM1_CACHED_BASE + 0x4000)
#define NPLL_IMAGE_SPAN 0x00100000u

extern void memtrainJump(u32 entry) __attribute__((noreturn));

#define result ((struct mtResult *)MT_RESULT_BASE)

/* timing */
static void spinOnTB(u64 ticks) {
	u64 start = mftb();
	while ((mftb() - start) < ticks);
}
void udelay(u32 usec) {
	spinOnTB((u64)TB_PER_US * usec);
}
bool T_HasElapsed(u64 startTB, u32 usecSince) {
	u64 tb, ticks;
	tb = mftb();
	ticks = (u64)TB_PER_US * usecSince;
	return (tb >= (startTB + ticks));
}

/* EXI, for USB Gecko output and the RTC */
static volatile struct exi_regs *exiRegs = (volatile struct exi_regs *)HOLLYWOOD_EXI_BASE;
static uint geckoChan = (uint)-1;

static uint exiSpeedFromMhz(uint mhz) {
	if (mhz > 32)
		return EXI_CSR_CLK_64MHZ;
	else if (mhz > 16)
		return EXI_CSR_CLK_32MHZ;
	else if (mhz > 8)
		return EXI_CSR_CLK_16MHZ;
	else if (mhz > 4)
		return EXI_CSR_CLK_8MHZ;
	else if (mhz > 2)
		return EXI_CSR_CLK_4MHZ;
	else if (mhz > 1)
		return EXI_CSR_CLK_2MHZ;

	return EXI_CSR_CLK_1MHZ;
}

static void exiSelect(uint channel, uint cs, uint clkMhz) {
	u32 csr;

	csr = exiRegs->channels[channel].csr;
	csr &= (EXI_CSR_EXIINTMASK | EXI_CSR_TCINTMASK | EXI_CSR_EXTINTMASK);
	csr |= BIT((EXI_CSR_CS_SHIFT + cs)); /* set the appropriate CS bit */
	csr |= exiSpeedFromMhz(clkMhz);         /* set the appropriate CLK bits */
	exiRegs->channels[channel].csr = csr;     /* write CSR back */
}


static void exiDeselect(uint channel) {
	u32 csr;

	csr = exiRegs->channels[channel].csr;
	csr &= (EXI_CSR_EXIINTMASK | EXI_CSR_TCINTMASK | EXI_CSR_EXTINTMASK);
	exiRegs->channels[channel].csr = csr;
}

static int exiXferImm(uint channel, uint len, uint mode, const void *in, void *out) {
	u32 cr, data;

	if (len > 4 ||
	    !len    ||
	    channel > 2) {
		return -1;
	}

	/* read CR */
	cr = exiRegs->channels[channel].cr;

	/*
	 * transfer should not already be in progress or else
	 * we've done something very wrong
	 */
	if (cr & EXI_CR_TSTART)
		while (exiRegs->channels[channel].cr & EXI_CR_TSTART);


	/* get the desired data */
	if (mode & EXI_MODE_WRITE) {
		switch (len) {
		case 1:
			data = (u32)*(u8 *)in << 24;
			break;
		case 2:
			data = (u32)*(u16 *)in << 16;
			break;
		case 3:
			data = ((u32)((u8 *)in)[0] << 24);
			data |= ((u32)((u8 *)in)[1] << 16);
			data |= ((u32)((u8 *)in)[2] << 8);
			break;
		case 4:
			data = *(u32 *)in;
			break;
		default:
			return -1;
		}
	}
	else
		data = 0;

	/* give the EXI hardware our data */
	exiRegs->channels[channel].data = data;

	cr = 0;

	/* mode */
	if (mode == (EXI_MODE_READ | EXI_MODE_WRITE))
		cr |= EXI_CR_RW_RDWR;
	else if (mode == EXI_MODE_READ)
		cr |= EXI_CR_RW_RD;
	else if (mode == EXI_MODE_WRITE)
		cr |= EXI_CR_RW_WR;
	else
		return -1;

	cr |= ((len - 1) << EXI_CR_TLEN_SHIFT); /* length */
	cr |= EXI_CR_TSTART;              /* start the transfer */
	exiRegs->channels[channel].cr = cr; /* do it */

	/* spin until transfer done */
	while (exiRegs->channels[channel].cr & EXI_CR_TSTART);

	/* transfer done, read our data, if any */
	if (mode & EXI_MODE_READ) {
		data = exiRegs->channels[channel].data;

		/* write it back */
		switch (len) {
		case 1:
			*(u8 *)out = (u8)((data & 0xff000000) >> 24);
			break;
		case 2:
			*(u16 *)out = (u16)((data & 0xffff0000) >> 16);
			break;
		case 3:
			((u8 *)out)[0] = (u8)((data & 0xff000000) >> 24);
			((u8 *)out)[1] = (u8)((data & 0x00ff0000) >> 16);
			((u8 *)out)[2] = (u8)((data & 0x0000ff00) >> 8);
			break;
		case 4:
			*(u32 *)out = data;
			break;
		default:
			return -1;
		}
	}
	return 0;
}
#define exiReadImm(channel, len, out)     exiXferImm(channel, len, EXI_MODE_READ, NULL, out)
#define exiWriteImm(channel, len, in)     exiXferImm(channel, len, EXI_MODE_WRITE, in, NULL)
#define exiRdWrImm(channel, len, in, out) exiXferImm(channel, len, EXI_MODE_READ | EXI_MODE_WRITE, in, out)

static u16 tinyUGTransaction(u16 tx, uint port) {
	u16 rx = 0;
	exiSelect(port, 0, 32);
	exiRdWrImm(port, 2, &tx, &rx);
	exiDeselect(port);
	return rx;
}

static int tinyUGIsAdapterPresent(uint port) {
	return tinyUGTransaction(0x9000, port) == 0x0470;
}
static int tinyUGTXReady(uint port) {
	return tinyUGTransaction(0xc000, port) & 0x0400;
}
static void tinyUGInit(void) {
	if (tinyUGIsAdapterPresent(1))
		geckoChan = 1;
	else if (tinyUGIsAdapterPresent(0))
		geckoChan = 0;
	else {
		geckoChan = (uint)-1;
		return;
	}
}

static void putchar(const char c) {
	if (geckoChan == (uint)-1)
		return;

	while (!tinyUGTXReady(geckoChan));
	tinyUGTransaction(0xb000 | (u16)((u16)c << 4), geckoChan);
}
static void puts(const char *s) {
	if (geckoChan == (uint)-1)
		return;

	while (*s)
		putchar(*s++);

	putchar('\r');
	putchar('\n');
}

static void putNum(u32 v, u32 base, int width, char pad) {
	char buf[12];
	int n = 0;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	while (width-- > n)
		putchar(pad);
	while (n--)
		putchar(buf[n]);
}

/* stupid-simple printf */
static void __attribute__((format(printf, 1, 2))) printf(const char *fmt, ...) {
	va_list ap;
	const char *s;
	int width;
	char pad;

	va_start(ap, fmt);
	for (; *fmt; fmt++) {
		width = 0;
		pad = ' ';

		if (*fmt != '%') {
			putchar(*fmt);
			continue;
		}
		fmt++;
		if (*fmt == '0')
			pad = *fmt++;
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		if (*fmt == 's') {
			for (s = va_arg(ap, const char *); *s; s++)
				putchar(*s);
		}
		else if (*fmt == 'u')
			putNum(va_arg(ap, u32), 10, width, pad);
		else if (*fmt == 'x')
			putNum(va_arg(ap, u32), 16, width, pad);
		else
			putchar(*fmt);
	}
	va_end(ap);
}

/* wall clock in seconds, carries on across a Broadway reset */
static u32 rtcSeconds(void) {
	u32 v;

	exiSelect(RTC_CHAN, RTC_CS, 2);
	v = RTC_COUNTER; exiWriteImm(RTC_CHAN, 4, &v);
	exiReadImm(RTC_CHAN, 4, &v);
	exiDeselect(RTC_CHAN);
	return v;
}

/* for failures after which MINI can't be relied on */
/* TODO: should probably at least blink the slot LED or something */
static void __attribute__((noreturn)) halt(const char *why) {
	printf("TRAINING STOPPED: %s\r\n", why);
	puts("power cycle the console");
	while (true);
}

static void copyMEM1(u32 dst, u32 src) {
	u32 a;

	for (a = 0; a < PM_MEM1_BYTES; a += 4) {
		/* MINI's and the loaders' words are never ours to write */
		if ((a & ~(LINE - 1)) == SKIP_LINE)
			continue;
		*(vu32 *)(uintptr_t)(dst + a) = *(vu32 *)(uintptr_t)(src + a);
	}
	dcache_flush((const void *)(uintptr_t)dst, PM_MEM1_BYTES);
}

static void __attribute__((noreturn)) returnToNPLL(enum mtStatus status, u32 seconds) {
	u32 a;

	result->status = status;
	result->seconds = seconds;
	result->magic = MT_MAGIC_DONE;
	dcache_flush(result, sizeof(*result));

	puts("restoring MEM1 and restarting NPLL");
	copyMEM1(MEM1_CACHED_BASE, MEM1_BACKUP);
	for (a = NPLL_ENTRY; a < NPLL_ENTRY + NPLL_IMAGE_SPAN; a += LINE)
		asm volatile("icbi 0,%0" :: "b"(a) : "memory");

	sync();
	memtrainJump(NPLL_ENTRY);
}

/* MINI IPC */

struct ipcReq {
	u32 code, tag, args[6];
};

struct ipcInfo {
	u32 magicVersion; /* 'IPC', then the version byte; PI can't do sub-32-bit uncached reads */
	u32 mem2Boundary, in, inSize, out, outSize;
};

static volatile struct ipcReq *inQueue, *outQueue;
static u32 inSize, outSize, inTail, outHead;
static u32 nextTag = 0x4d540001u; /* 'MT' */

static void ipcInit(void) {
	u32 ptr = *(vu32 *)(MEM2_UNCACHED_BASE + MEM2_SIZE_WII - 4);
	const volatile struct ipcInfo *info;

	if (ptr < MEM2_PHYS_BASE || ptr >= MEM2_PHYS_BASE + MEM2_SIZE_WII)
		halt("no MINI infohdr");

	info = (const volatile struct ipcInfo *)(MEM2_UNCACHED_BASE | (ptr & 0x1fffffffu));
	if (info->magicVersion != 0x49504301u)
		halt("bad MINI infohdr");

	inQueue = (volatile struct ipcReq *)(MEM2_UNCACHED_BASE | (info->in & 0x1fffffffu));
	outQueue = (volatile struct ipcReq *)(MEM2_UNCACHED_BASE | (info->out & 0x1fffffffu));
	inSize = info->inSize;
	outSize = info->outSize;
	inTail = HW_IPC_PPCMSG & 0xffff;
	outHead = HW_IPC_PPCMSG >> 16;
}

static u32 ipcPost(u32 code, const u32 *args) {
	u32 i, tag = nextTag++;

	inQueue[inTail].code = code;
	inQueue[inTail].tag = tag;
	for (i = 0; i < 6; i++)
		inQueue[inTail].args[i] = args[i];

	inTail = (inTail + 1) & (inSize - 1);
	sync();
	HW_IPC_PPCMSG = (HW_IPC_PPCMSG & 0xffff0000u) | inTail;
	HW_IPC_PPCCTRL = 1;
	return tag;
}

static int ipcPending(void) {
	return (HW_IPC_ARMMSG & 0xffff) != outHead;
}

static void ipcRecv(u32 code, u32 tag, struct ipcReq *reply) {
	uint i;
	u64 start;

	for (;;) {
		start = mftb();

		while (!ipcPending()) {
			if (T_HasElapsed(start, 500 * 1000))
				halt("no reply from MINI");
		}

		reply->code = outQueue[outHead].code;
		reply->tag = outQueue[outHead].tag;
		for (i = 0; i < 6; i++)
			reply->args[i] = outQueue[outHead].args[i];

		outHead = (outHead + 1) & (outSize - 1);
		HW_IPC_PPCMSG = (HW_IPC_PPCMSG & 0x0000ffffu) | (outHead << 16);
		if (reply->code == code && reply->tag == tag)
			return;

		printf("(ignoring stray IPC reply %08x)\r\n", reply->code);
	}
}

/* layout shared with start.S */
struct cpuCtx {
	u32 gpr[21];
	u32 lr, cr, msr;
	u32 hid0, hid2, hid4;
	u32 sprg[4];
	u32 sr[16];
	u32 bat[32];
	u32 pad[3];
};

static struct cpuCtx cpuCtx __attribute__((aligned(32)));

extern int CPU_SaveContext(struct cpuCtx *ctx) __attribute__((returns_twice));
extern void CPU_ResumeEntry(void);
extern u32 cpuCtxPhysSlot;

/* everything of ours must be in MEM2 itself, the caches are lost with the reset */
static void flushSelf(void) {
	dcache_flush(__payload_start, (u32)(__payload_end - __payload_start));
}

struct suspendResult {
	u32 fixed, uncorrectable;
};

/* chosen by the user in NPLL */
static u32 durationMin = MT_DURATION_MIN_DEFAULT;
static u32 largePriority;

static u32 rngState;

static u32 rnd(void) {
	if (!rngState)
		rngState = (u32)mftb() | 1;
	rngState ^= rngState << 13;
	rngState ^= rngState >> 17;
	rngState ^= rngState << 5;
	return rngState;
}

/* uniform in [lo, hi] */
static u32 rndRange(u32 lo, u32 hi) {
	return lo + rnd() % (hi - lo + 1);
}

/*
 * How long to stay suspended, in ms.  Small priority: mostly tiny ones, with the
 * occasional longer one, the shorter of those more common.  Large priority:
 * only 1s up to a limit scaled by the duration, each power of two equally likely.
 */
static u32 pickHoldMs(void) {
	u32 r, k, maxMs, ms;

	if (!largePriority) {
		r = rnd() % 100;
		if (r < 85)
			return IDLE_MS;
		if (r < 93)
			return rndRange(50, 500);
		if (r < 97)
			return rndRange(500, 2000);
		if (r < 99)
			return rndRange(2000, 6000);
		return rndRange(6000, 15000);
	}

	maxMs = 60 * (durationMin / 5) * 1000;
	for (k = 0; (2u << k) * 1000 <= maxMs; k++);
	k = rnd() % (k + 1);
	ms = rndRange((1u << k) * 1000, (2u << k) * 1000 - 1);
	return ms > maxMs ? maxMs : ms;
}

/* nothing but a reset from MINI gets us out of this, and it keeps the bus quiet meanwhile */
static void __attribute__((noreturn)) dozeForever(void) {
	mtspr(HID0, (mfspr(HID0) & ~(HID0_NAP | HID0_SLEEP)) | HID0_DOZE);
	while (true)
		mtmsr(mfmsr() | MSR_POW);
}

/*
 * The slot LED changes once per suspend cycle: progress is visible as a steady
 * flashing, and a hang as the LED staying either on or off
 */
static int ledOn;

static void ledShow(void) {
	HW_GPIOB_DIR |= GPIO_SLOT_LED;
	if (ledOn)
		HW_GPIOB_OUT |= GPIO_SLOT_LED;
	else
		HW_GPIOB_OUT &= ~GPIO_SLOT_LED;
	sync();
}

/* for requests where MINI takes Broadway down, and restarts it afterwards */
static void cpuoff(u32 code, const u32 *args, struct ipcReq *reply) {
	static u32 tag;

	/* what has been filled in so far isn't part of flushSelf() */
	dcache_flush(result, sizeof(*result));
	cpuCtxPhysSlot = (u32)(uintptr_t)virtToPhys(&cpuCtx);
	dcache_flush(&cpuCtxPhysSlot, 4);

	if (CPU_SaveContext(&cpuCtx) == 0) {
		flushSelf();
		tag = ipcPost(code, args);
		flushSelf();

		/*
		 * A refusal is the only way a reply can show up before the resume, and it
		 * comes back at once: MINI waits 5ms before it touches us if it accepts
		 */
		mdelay(2);
		if (ipcPending()) {
			ipcRecv(code, tag, reply);
			halt("MINI refused the request");
		}
		dozeForever();
	}

	/* we just resumed, move the legacy blocks back to the AHB */
	HW_AIPPROT = HW_AIPPROT | AIPPROT_ENAHBIOPI;
	sync();
	ledShow();
	ipcRecv(code, tag, reply);
}

static void suspend(u32 fxdiv, u32 mapPhys, struct suspendResult *res) {
	struct ipcReq reply;
	u32 args[6], holdMs;

	ledOn = !ledOn;
	ledShow();

	args[0] = WAKE_TIMEOUT;
	holdMs = pickHoldMs();
	args[1] = holdMs / 1000;
	/* MINI has the LED while we're held, ask it to show the same */
	args[2] = (holdMs % 1000) | (((ledOn ? OPT_LED_ON : 0) | OPT_KEEP_FAN | OPT_KEEP_VI | OPT_NO_VERIFY) << 16);
	args[3] = (u32)(uintptr_t)virtToPhys((const void *)CPU_ResumeEntry);
	args[4] = fxdiv;
	args[5] = mapPhys;

	cpuoff(PM_CODE_SUSPEND, args, &reply);
	if (!reply.args[0])
		halt("MINI reports a bad suspend request");

	res->fixed = reply.args[1];
	res->uncorrectable = reply.args[2];
}

/* 0 for the stock clock, else 1 + the index in liveSpeeds[] */
static u32 curClock;

static void switchTo(u32 to, const struct pm_recovery_map *map, struct suspendResult *res) {
	struct ipcReq reply;
	u32 args[6] = { 0 };

	res->fixed = res->uncorrectable = 0;
	if (to == curClock)
		return;

	ledOn = !ledOn;
	ledShow();

	args[0] = (ledOn ? OPT_LED_ON : 0) | OPT_KEEP_FAN | OPT_KEEP_VI | OPT_NO_VERIFY;
	args[1] = (u32)(uintptr_t)virtToPhys((const void *)CPU_ResumeEntry);
	args[2] = to ? liveSpeeds[to - 1].fxdiv : 0;
	args[3] = (u32)(uintptr_t)virtToPhys(map);

	cpuoff(PM_CODE_CLK_SWITCH, args, &reply);
	if (!(reply.args[0] & PM_SWITCHED))
		halt("MINI refused the clock switch");

	curClock = to;
	res->fixed = reply.args[1];
	res->uncorrectable = reply.args[2];
}

static inline u32 pattern(u32 addr, u32 key) {
	u32 v = (addr ^ key) * 0x9e3779b1u;

	return v ^ (v >> 15);
}

/* odd passes use the complement of the pass before, so every cell gets to hold a 0 and a 1 */
static void patternParams(u32 pass, u32 *key, u32 *inv) {
	*key = (pass / 2 + 1) * 0x85ebca6bu;
	*inv = (pass & 1) ? ~0u : 0;
}

static u32 fillStart;
/* bad words among the last NEWEST_BYTES which were filled, in the last compare */
static u32 newestBad;
/* and which MiBs had bad words in them */
static u32 badMiBs;

static void randomFillStart(void) {
	fillStart = rnd() % (PM_MEM1_BYTES / NEWEST_BYTES) * NEWEST_BYTES;
}

static void fillMEM1(u32 pass) {
	u32 a, i, n, key, inv;
	vu32 *p;

	patternParams(pass, &key, &inv);
	for (n = 0; n < PM_MEM1_BYTES; n += LINE) {
		a = (fillStart + n) % PM_MEM1_BYTES;
		p = (vu32 *)(MEM1_CACHED_BASE + a);

		if (a == SKIP_LINE)
			continue;
		asm volatile("dcbz 0,%0" :: "b"(p) : "memory");
		for (i = 0; i < 8; i++)
			p[i] = pattern(a + i * 4, key) ^ inv;
		asm volatile("dcbf 0,%0" :: "b"(p) : "memory");
	}
	sync();
}

/* what the last compare found, so that an unusual cycle can be logged in full */
static struct {
	u32 addr, xorBits, isNew;
} cycleLog[CYCLE_LOG_MAX];
static u32 cycleLogged;

static void printCycleLog(void) {
	u32 i;

	/* address:flipped-bits, * marks words never seen before */
	for (i = 0; i < cycleLogged; i++)
		printf("%s%08x:%08x%s%s", (i % 4) ? " " : "    ", cycleLog[i].addr, cycleLog[i].xorBits,
		      cycleLog[i].isNew ? "*" : " ", (i % 4 == 3 || i == cycleLogged - 1) ? "\r\n" : "");
}

/* calls solverBadWord() for every changed word, returns how many; prints the first few new ones */
static u32 compareMEM1(u32 pass, u32 *printed) {
	u32 a, i, key, inv, bad = 0, want, got;
	vu32 *p;
	int isNew;

	cycleLogged = 0;
	newestBad = 0;
	badMiBs = 0;
	patternParams(pass, &key, &inv);
	for (a = 0; a < PM_MEM1_BYTES; a += LINE) {
		p = (vu32 *)(MEM1_CACHED_BASE + a);

		if (a == SKIP_LINE)
			continue;
		/* really read the memory, not a cached copy */
		asm volatile("dcbi 0,%0" :: "b"(p) : "memory");

		for (i = 0; i < 8; i++) {
			want = pattern(a + i * 4, key) ^ inv;
			got = p[i];

			if (got == want)
				continue;
			bad++;
			badMiBs |= BIT(a >> 20);
			if ((a + PM_MEM1_BYTES - fillStart) % PM_MEM1_BYTES >= PM_MEM1_BYTES - NEWEST_BYTES)
				newestBad++;

			isNew = solverBadWord(a + i * 4, got ^ want);

			if (cycleLogged < CYCLE_LOG_MAX) {
				cycleLog[cycleLogged].addr = a + i * 4;
				cycleLog[cycleLogged].xorBits = got ^ want;
				cycleLog[cycleLogged].isNew = (u32)isNew;
				cycleLogged++;
			}
			if (isNew && *printed < PRINT_NEW_WORDS) {
				(*printed)++;
				printf("  new bad word %08x: got %08x want %08x\r\n", a + i * 4, got, want);
			}
		}
	}
	return bad;
}

static union {
	struct pm_recovery_map map;
	u32 raw[4 + (PM_MAX_WORDS > PM_MAX_LINES ? PM_MAX_WORDS : PM_MAX_LINES)];
} mapBuf __attribute__((aligned(32)));

static const char *const methodNames[] = { "none (healthy)", "words", "full backup", "ECC" };
static const char *const failNames[] = { "ok", "too large", "inconsistent", "not in saved map" };

/* the saved map being added to, if any */
static union {
	struct pm_recovery_map map;
	u32 raw[4 + PM_MAX_WORDS];
} seedBuf;
static int appending;

static void printStatus(u32 seconds) {
	const struct solverStats *s = &solverStats;

	printf("  t=%us cycle %u: bad words %u this cycle; union %u words, %u lines (%u multi-bit), %u regions\r\n",
	      seconds, s->cycles, s->cycleWords, s->words, s->lines, s->multiBitLines, s->regions);
	printf("    words: %s, quiet %u; full: %s, quiet %u; ecc: %s, quiet %u\r\n",
	      failNames[s->fail[STRAT_WORDS]], s->quiet[STRAT_WORDS],
	      failNames[s->fail[STRAT_FULL]], s->quiet[STRAT_FULL],
	      failNames[s->fail[STRAT_ECC]], s->quiet[STRAT_ECC]);
}

static void printWordList(void) {
	u32 next = 0, addr, xorBits, hits, first, n = 0;

	printf("  %u words seen, %u of them only once\r\n", solverStats.words, solverSingletons());
	puts("    address  xor      hits first-cycle");
	while (n < LIST_MAX && solverNextWord(&next, &addr, &xorBits, &hits, &first)) {
		printf("    %08x %08x %4u %u\r\n", addr, xorBits, hits, first);
		n++;
	}
	if (n < solverStats.words)
		printf("    ...%u more not listed\r\n", solverStats.words - n);
}

/* a map with nothing to repair, only the flags */
static struct pm_recovery_map noRepair __attribute__((aligned(32)));

static void setNoRepair(u32 magic, u32 flags) {
	noRepair.magic = magic;
	noRepair.method = PM_RECOVERY_NONE | flags;
	noRepair.count = 0;
	noRepair.fxdiv = 0;
	dcache_flush(&noRepair, sizeof(noRepair));
}

/* returns how many words went bad without suspending, resets the solver */
static u32 fullSpeedRounds(const char *name) {
	u32 pass, bad = 0, printed = 0;

	printf("%s: %u rounds without suspending\r\n", name, BASELINE_ROUNDS);
	solverReset();
	for (pass = 0; pass < BASELINE_ROUNDS; pass++) {
		solverCycleBegin();
		fillMEM1(pass);
		mdelay(BASELINE_HOLD_MS);
		bad = compareMEM1(pass, &printed);
		solverCycleEnd();
		printf("  round %u: %u bad words\r\n", pass + 1, bad);
	}
	return solverStats.words;
}

static void baseline(void) {
	if (fullSpeedRounds("Baseline")) {
		printWordList();
		puts("RESULT: DEFECTIVE, MEM1 is corrupt without any suspend");
		returnToNPLL(MT_DEFECTIVE, 0);
	}
}

/*
 * Some words stop holding their value after a clock switch, until the console is
 * powered off, a reboot isn't enough.  Nothing can repair those, and nothing tested
 * afterwards means anything.
 */
static void checkStuck(const struct speed *speed, struct mtSpeed *summary, u32 start) {
	if (!fullSpeedRounds("Full-speed check"))
		return;

	printWordList();
	summary->outcome = MT_BROKE_MEM1;
	result->badClocks |= MT_CLOCK_BIT(speed->fxdiv);
	printf("RESULT: %s left MEM1 stuck, power off the console\r\n", speed->name);
	returnToNPLL(MT_STUCK, rtcSeconds() - start);
}

static int verify(const struct speed *speed, u32 method) {
	struct suspendResult res;
	u32 pass, bad, printed = 0, totalFixed = 0;
	u32 cycles = largePriority ? VERIFY_CYCLES_LARGE : VERIFY_CYCLES;

	dcache_flush(&mapBuf, sizeof(mapBuf));
	printf("Verifying %s with MINI recovery '%s', %u entries, %u cycles\r\n",
	      speed->name, methodNames[method], mapBuf.map.count, cycles);

	for (pass = 0; pass < cycles; pass++) {
		solverCycleBegin();
		randomFillStart();
		fillMEM1(pass);
		suspend(speed->fxdiv, (u32)(uintptr_t)virtToPhys(&mapBuf), &res);
		bad = compareMEM1(pass, &printed);
		solverCycleEnd();
		totalFixed += res.fixed;
		if (bad || res.uncorrectable) {
			printf("  FAILED at cycle %u: %u bad words left, %u fixed, %u uncorrectable lines\r\n",
			      pass + 1, bad, res.fixed, res.uncorrectable);
			printCycleLog();
			return 0;
		}
	}
	printf("  passed: MEM1 identical after every cycle, MINI repaired %u in total\r\n", totalFixed);
	return 1;
}

/*
 * Which writes get lost without committing isn't something to make assumptions about:
 * just try both ways, and see which one does worse.  Index 0 is with, 1 is without.
 */
static int commitNeeded(const u32 *words, const u32 *cycles) {
	printf("  with commit: %u bad words in %u cycles, without: %u in %u\r\n",
	       words[0], cycles[0], words[1], cycles[1]);
	result->probeWords[0] = words[0];
	result->probeWords[1] = words[1];

	/* more than half again as bad without it, per cycle */
	return 2 * (u64)words[1] * cycles[0] > 3 * (u64)words[0] * cycles[1];
}

/* whether committing the newest writes first makes a difference */
static int probeSuspendCommit(const struct speed *speed) {
	struct suspendResult res;
	u32 pass, without, words[2] = { 0 }, cycles[2] = { 0 }, printed = 0;

	printf("%s: checking whether the newest writes need committing, %u cycles\r\n", speed->name, PROBE_CYCLES);
	solverReset();
	for (pass = 0; pass < PROBE_CYCLES; pass++) {
		without = pass & 1;
		setNoRepair(PM_RECOVERY_MAGIC, without ? PM_RECOVERY_NO_COMMIT : 0);
		solverCycleBegin();
		randomFillStart();
		fillMEM1(pass);
		suspend(speed->fxdiv, (u32)(uintptr_t)virtToPhys(&noRepair), &res);
		words[without] += compareMEM1(pass, &printed);
		cycles[without]++;
		solverCycleEnd();
	}
	return commitNeeded(words, cycles);
}

/* returns 1 with *method set if this clock is usable */
static int train(const struct speed *speed, const struct pm_recovery_map *seed, struct mtSpeed *summary, u32 *method,
		 u32 flags) {
	u64 t;
	struct suspendResult res;
	u32 start, now, pass = 0, printed = 0, fillTicks = 0, compareTicks = 0, bad;
	u32 firstPass = 0, bursts = 0, usualSum = 0, usualCycles = 0;
	enum solverVerdict verdict;

	printf("Training at %s idle\r\n", speed->name);
	solverReset();
	if (seed) {
		solverSeed(seed);
		printf("  starting from the saved map: %u words, %u lines, %u regions\r\n",
		      solverStats.words, solverStats.lines, solverStats.regions);
	}
	start = rtcSeconds();
	while (true) {
		solverCycleBegin();

		t = mftb();
		randomFillStart();
		fillMEM1(pass);
		fillTicks = (u32)(mftb() - t);

		setNoRepair(PM_RECOVERY_MAGIC, flags);
		suspend(speed->fxdiv, (u32)(uintptr_t)virtToPhys(&noRepair), &res);

		t = mftb();
		bad = compareMEM1(pass, &printed);
		compareTicks = (u32)(mftb() - t);

		solverCycleEnd();
		pass++;

		now = rtcSeconds() - start;
		verdict = solverVerdict(now, method);

		/* lots of new words, or far more bad ones than usual */
		if (pass > BURST_AFTER_CYCLE &&
		    (solverStats.newWords >= BURST_NEW_WORDS ||
		     (usualCycles && bad > usualSum / usualCycles * 3 / 2 + BURST_NEW_WORDS))) {
			bursts++;
			printf("  BURST %u at cycle %u, t=%us: %u bad words, %u new, %u new regions (usual %u)\r\n",
			      bursts, pass, now, bad, solverStats.newWords, solverStats.newRegions,
			      usualCycles ? usualSum / usualCycles : 0);
			printCycleLog();
		}
		else {
			usualSum += bad;
			usualCycles++;
		}

		if (pass <= 3 || !(pass % 10))
			printStatus(now);
		if (pass == 1 || pass == 10)
			printf("    fill %ums, compare %ums\r\n", fillTicks / TB_PER_MS, compareTicks / TB_PER_MS);
		if (verdict == VERDICT_FAIL)
			break;
		if (verdict != VERDICT_PASS)
			continue;
		if (!firstPass) {
			firstPass = pass;
			printf("  pass conditions first met at cycle %u, t=%us (%u words); continuing to %us\r\n",
			      pass, now, solverStats.words, EXTEND_SECONDS);
		}

		/* done once the extra time is up and things are quiet again */
		if (now >= EXTEND_SECONDS)
			break;
	}

	printStatus(now);
	printf("  %u cycles in %us, %u bursts, first pass at cycle %u\r\n", pass, now, bursts, firstPass);
	printWordList();

	summary->words = solverStats.words;
	summary->cycles = pass;
	summary->bursts = bursts;
	summary->outcome = verdict == VERDICT_FAIL ? MT_FAILED : MT_PASSED;

	if (verdict == VERDICT_FAIL) {
		printf("%s: UNRECOVERABLE (words %s, full %s, ecc %s)\r\n", speed->name,
		      failNames[solverStats.fail[STRAT_WORDS]], failNames[solverStats.fail[STRAT_FULL]],
		      failNames[solverStats.fail[STRAT_ECC]]);
		return 0;
	}
	printf("%s: candidate, recovery method '%s'\r\n", speed->name, methodNames[*method]);

	return 1;
}

static u32 edgeCount[LIVE_CLOCKS + 1][LIVE_CLOCKS + 1];
static u32 clockBad[LIVE_CLOCKS], clockCycles[LIVE_CLOCKS];
/* the least used way out of the current clock, mask being the liveSpeeds[] in use */
static u32 nextClock(u32 mask) {
	u32 to, best = 0, bestCount = ~0u, ties = 0;

	for (to = 0; to <= LIVE_CLOCKS; to++) {
		if (to == curClock || (to && !(mask & BIT(to - 1))))
			continue;
		if (edgeCount[curClock][to] < bestCount) {
			bestCount = edgeCount[curClock][to];
			best = to;
			ties = 1;
		}
		else if (edgeCount[curClock][to] == bestCount && !(rnd() % ++ties))
			best = to;
	}
	edgeCount[curClock][best]++;
	return best;
}

/* fill, switch to another clock, stay there for a bit, compare */
static u32 liveCycle(u32 pass, u32 mask, const struct pm_recovery_map *map, struct suspendResult *res,
		     u32 *printed) {
	u32 from = curClock, to, bad, r;

	randomFillStart();
	fillMEM1(pass);
	to = nextClock(mask);
	switchTo(to, map, res);

	/* mostly none, but it has to keep its contents while running there too */
	r = rnd() % 100;
	if (r >= 99)
		mdelay(rndRange(1000, 5000));
	else if (r >= 95)
		mdelay(rndRange(10, 500));

	bad = compareMEM1(pass, printed);
	if (from) {
		clockBad[from - 1] += bad;
		clockCycles[from - 1]++;
	}
	if (to) {
		clockBad[to - 1] += bad;
		clockCycles[to - 1]++;
	}
	return bad;
}

/* the same as probeSuspendCommit(), for live switching */
static int probeCommit(u32 mask) {
	struct suspendResult res;
	u32 pass, total, without, words[2] = { 0 }, cycles[2] = { 0 }, states = 1, printed = 0, i;

	for (i = 0; i < LIVE_CLOCKS; i++)
		states += (mask >> i) & 1;
	total = LIVE_PROBE_CYCLES * states * (states - 1);

	printf("Checking whether the newest writes need committing, %u cycles\r\n", total);
	solverReset();
	for (pass = 0; pass < total; pass++) {
		/* at random, so that both get to see every transition */
		without = rnd() & 1;
		setNoRepair(PM_LIVE_MAGIC, without ? PM_RECOVERY_NO_COMMIT : 0);
		solverCycleBegin();
		words[without] += liveCycle(pass, mask, &noRepair, &res, &printed);
		cycles[without]++;
		solverCycleEnd();
	}
	switchTo(0, &noRepair, &res);

	return commitNeeded(words, cycles);
}

static void noteCycle(struct mtAttempt *att, u32 bad) {
	att->cycles++;
	if (!bad)
		return;

	att->badCycles++;
	if (bad > att->words) {
		att->words = bad;
		att->mibs = (u32)__builtin_popcount(badMiBs);
		att->newest = newestBad;
	}
}

/* train and verify one set of clocks and flags, returns 1 with mapBuf filled in if it holds up */
static int liveAttempt(u32 mask, u32 flags, struct mtAttempt *att) {
	struct suspendResult res;
	u32 start, now, pass = 0, printed = 0, method, clocks = 0, totalFixed = 0, bad, i;
	enum solverVerdict verdict;

	for (i = 0; i < LIVE_CLOCKS; i++)
		if (mask & BIT(i))
			clocks |= PM_LIVE_CLOCK_BIT(liveSpeeds[i].fxdiv);

	printf("Training live switching, clocks %x, %s, %s refresh\r\n", clocks,
	       flags & PM_RECOVERY_NO_COMMIT ? "no commit" : "commit",
	       flags & PM_RECOVERY_STOCK_REFRESH ? "stock" : "scaled");
	att->clocks = clocks;
	att->flags = flags;
	setNoRepair(PM_LIVE_MAGIC, flags);
	solverReset();
	start = rtcSeconds();
	do {
		solverCycleBegin();
		noteCycle(att, liveCycle(pass, mask, &noRepair, &res, &printed));
		solverCycleEnd();
		pass++;

		now = rtcSeconds() - start;
		verdict = solverVerdict(now, &method);
		if (!(pass % 50))
			printStatus(now);
	} while (verdict == VERDICT_CONTINUE || (verdict == VERDICT_PASS && now < LIVE_PHASE_SECONDS));
	switchTo(0, &noRepair, &res);
	att->distinct = solverStats.words;

	printStatus(now);
	printWordList();
	if (verdict == VERDICT_FAIL)
		return 0;

	solverBuildMap(method, &mapBuf.map);
	mapBuf.map.magic = PM_LIVE_MAGIC;
	mapBuf.map.method = method | flags;
	mapBuf.map.fxdiv = clocks;
	dcache_flush(&mapBuf, sizeof(mapBuf));

	printf("Verifying with recovery '%s', %u entries\r\n", methodNames[method], mapBuf.map.count);
	start = rtcSeconds();
	for (pass = 0; pass < LIVE_VERIFY_CYCLES || rtcSeconds() - start < LIVE_PHASE_SECONDS; pass++) {
		solverCycleBegin();
		bad = liveCycle(pass, mask, &mapBuf.map, &res, &printed);
		solverCycleEnd();
		noteCycle(att, bad);
		totalFixed += res.fixed;
		if (bad || res.uncorrectable) {
			printf("  FAILED at cycle %u: %u bad words left, %u fixed, %u uncorrectable lines\r\n",
			       pass + 1, bad, res.fixed, res.uncorrectable);
			printCycleLog();
			switchTo(0, &mapBuf.map, &res);
			return 0;
		}
	}
	switchTo(0, &mapBuf.map, &res);
	att->passed = 1;
	printf("  passed %u cycles, MINI repaired %u in total\r\n", pass, totalFixed);
	return 1;
}

static void __attribute__((noreturn)) liveDone(enum mtStatus status, u32 start) {
	u32 i;

	for (i = 0; i < LIVE_CLOCKS; i++) {
		result->speed[i].words = clockBad[i];
		result->speed[i].cycles = clockCycles[i];
	}
	printf("total %us\r\n", rtcSeconds() - start);
	returnToNPLL(status, rtcSeconds() - start);
}

/* must be at the stock clock */
static void liveCheckStuck(u32 start) {
	if (!fullSpeedRounds("Full-speed check"))
		return;

	printWordList();
	puts("RESULT: MEM1 is stuck, power off the console");
	liveDone(MT_STUCK, start);
}

static void __attribute__((noreturn)) trainLive(void) {
	struct suspendResult res;
	u32 i, j, mask = 0, flags, worst, start, words;
	struct mtAttempt spare, *att;

	solverLimits[STRAT_WORDS] = PM_LIVE_MAX_WORDS;
	solverLimits[STRAT_FULL] = PM_LIVE_MAX_REGIONS;
	solverLimits[STRAT_ECC] = PM_LIVE_MAX_LINES;
	solverQuietCycles = LIVE_QUIET_CYCLES;

	start = rtcSeconds();
	baseline();

	/* clocks which can't even be run at are out, nothing can repair that */
	for (i = 0; i < LIVE_CLOCKS; i++) {
		result->speed[i].fxdiv = liveSpeeds[i].fxdiv;
		setNoRepair(PM_LIVE_MAGIC, 0);
		switchTo(i + 1, &noRepair, &res);
		words = fullSpeedRounds(liveSpeeds[i].name);
		setNoRepair(PM_LIVE_MAGIC, 0);
		switchTo(0, &noRepair, &res);
		if (words) {
			result->speed[i].outcome = MT_UNSTABLE;
			clockBad[i] = words;
			liveCheckStuck(start);
		}
		else
			mask |= BIT(i);
	}

	while (mask) {
		for (i = 0; i < LIVE_CLOCKS; i++)
			if (mask & BIT(i))
				clockBad[i] = clockCycles[i] = 0;

		flags = probeCommit(mask) ? 0 : PM_RECOVERY_NO_COMMIT;
		liveCheckStuck(start);

		/* the cheapest set of flags first, give up on a clock once all have failed */
		while (true) {
			att = result->numAttempts < MT_ATTEMPTS ? &result->attempts[result->numAttempts++] : &spare;
			memset(att, 0, sizeof(*att));
			if (liveAttempt(mask, flags, att)) {
				for (i = 0; i < LIVE_CLOCKS; i++)
					if (mask & BIT(i))
						result->speed[i].outcome = MT_PASSED;
				for (j = 0; j < sizeof(result->map) / sizeof(result->map[0]) && j < sizeof(mapBuf) / 4; j++)
					result->map[j] = mapBuf.raw[j];
				puts("RESULT: live switching is usable");
				liveDone(MT_PASS, start);
			}
			liveCheckStuck(start);

			if (flags & PM_RECOVERY_NO_COMMIT)
				flags &= ~PM_RECOVERY_NO_COMMIT;
			else if (!(flags & PM_RECOVERY_STOCK_REFRESH))
				flags |= PM_RECOVERY_STOCK_REFRESH;
			else
				break;
		}

		worst = LIVE_CLOCKS;
		for (i = 0; i < LIVE_CLOCKS; i++)
			if ((mask & BIT(i)) && (worst == LIVE_CLOCKS || clockBad[i] > clockBad[worst]))
				worst = i;
		printf("Giving up on %s\r\n", liveSpeeds[worst].name);
		result->speed[worst].outcome = MT_FAILED;
		mask &= ~BIT(worst);
	}

	puts("RESULT: live switching is not usable");
	liveDone(MT_UNUSABLE, start);
}

void trainMain(void) {
	struct ipcReq reply;
	u32 args[6] = { 0 }, tag, i, j, method, start, first = 0, badClocks, flags;
	int bootIOS, usable = 0;
	uint live;

	tinyUGInit();
	puts("\r\n=== MEM1 training ===");
	printf("HW_VERSION=%08x\r\n", HW_VERSION);

	ipcInit();

	tag = ipcPost(PM_CODE_SUPPORTED, args);
	ipcRecv(PM_CODE_SUPPORTED, tag, &reply);
	if (reply.args[0] != PM_MAGIC || reply.args[1] < PM_VERSION_NEEDED)
		halt("this MINI lacks the suspend support needed");

	printf("MINI power management version %08x\r\n", reply.args[1]);

	/* NPLL left what it knows; clear the rest */
	if (result->magic == MT_MAGIC_PENDING) {
		durationMin = result->durationMin;
		largePriority = result->largePriority;
		if (durationMin < MT_DURATION_MIN_DEFAULT || durationMin > MT_DURATION_MIN_MAX)
			durationMin = MT_DURATION_MIN_DEFAULT;
	}
	if (largePriority)
		solverQuietCycles = QUIET_CYCLES_LARGE;
	live = result->magic == MT_MAGIC_PENDING && result->live;
	printf("Duration %u minutes, %s\r\n", durationMin,
	       live ? "live switching" : largePriority ? "large suspends" : "small suspends");

	bootIOS = result->magic == MT_MAGIC_PENDING ? result->bootIOS : -1;
	appending = result->magic == MT_MAGIC_PENDING && result->append;
	badClocks = result->magic == MT_MAGIC_PENDING ? result->badClocks : 0;
	if (appending) {
		for (j = 0; j < sizeof(seedBuf) / 4; j++)
			seedBuf.raw[j] = result->map[j];
		appending = seedBuf.map.magic == PM_RECOVERY_MAGIC && seedBuf.map.count <= PM_MAX_WORDS;
	}
	memset(result, 0, sizeof(*result));
	result->bootIOS = bootIOS;
	result->badClocks = badClocks;
	result->live = live;
	if (live) {
		puts("keeping a copy of MEM1");
		copyMEM1(MEM1_BACKUP, MEM1_CACHED_BASE);
		trainLive();
	}
	for (i = 0; i < MT_SPEEDS; i++)
		result->speed[i].fxdiv = speeds[i].fxdiv;

	/* a map with no clock only records bad ones, there's nothing to add to */
	if (appending && !seedBuf.map.fxdiv)
		appending = 0;

	if (appending) {
		/* the slower clocks were already turned down when that map was made */
		for (i = 0; i < MT_SPEEDS && speeds[i].fxdiv != seedBuf.map.fxdiv; i++);

		if (i < MT_SPEEDS) {
			first = i;
			result->append = 1;
			result->seeded = seedBuf.map.count;
			printf("adding to the saved map: %s, %u entries\r\n", speeds[i].name, seedBuf.map.count);
		}
		else {
			appending = 0;
			puts("the saved map's clock isn't one we train, starting from scratch");
		}
	}

	puts("keeping a copy of MEM1");
	copyMEM1(MEM1_BACKUP, MEM1_CACHED_BASE);

	start = rtcSeconds();
	baseline();

	for (i = first; i < MT_SPEEDS; i++) {
		if (badClocks & MT_CLOCK_BIT(speeds[i].fxdiv)) {
			printf("Skipping %s, it left MEM1 stuck before\r\n", speeds[i].name);
			result->speed[i].outcome = MT_SKIPPED;
			continue;
		}

		/* a saved map already knows whether to commit */
		if (appending && i == first)
			flags = seedBuf.map.method & PM_RECOVERY_NO_COMMIT;
		else {
			flags = probeSuspendCommit(&speeds[i]) ? 0 : PM_RECOVERY_NO_COMMIT;
			checkStuck(&speeds[i], &result->speed[i], start);
		}

		/* without committing first, and if that doesn't hold up, with */
		while (true) {
			/* what the saved map says only holds for its own clock */
			if (train(&speeds[i], appending && i == first ? &seedBuf.map : 0, &result->speed[i], &method, flags)) {
				/* before the check below, which throws the training data away */
				solverBuildMap(method, &mapBuf.map);
				mapBuf.map.method |= flags;
				checkStuck(&speeds[i], &result->speed[i], start);

				usable = verify(&speeds[i], method);
				if (usable)
					break;
				result->speed[i].outcome = MT_VERIFY_FAILED;
			}
			checkStuck(&speeds[i], &result->speed[i], start);
			if (!(flags & PM_RECOVERY_NO_COMMIT))
				break;
			flags = 0;
		}
		if (!usable)
			continue;

		/* hand back the map which was just verified, with its clock */
		for (j = 0; j < sizeof(result->map) / sizeof(result->map[0]) && j < sizeof(mapBuf) / 4; j++)
			result->map[j] = mapBuf.raw[j];

		((struct pm_recovery_map *)result->map)->fxdiv = speeds[i].fxdiv;

		/* only still true if the clock we ended up with is the saved one */
		result->append = appending && i == first;

		printf("RESULT: idle at %s, recovery '%s'\r\n", speeds[i].name, methodNames[method]);
		printf("total %us\r\n", rtcSeconds() - start);
		returnToNPLL(MT_PASS, rtcSeconds() - start);
	}

	printf("RESULT: no idle clock is usable\r\ntotal %us\r\n", rtcSeconds() - start);
	returnToNPLL(MT_UNUSABLE, rtcSeconds() - start);
}

void *memset(void *d, int c, size_t n) {
	u8 *p = d;

	while (n--)
		*p++ = (u8)c;
	return d;
}

void *memcpy(void *d, const void *s, size_t n) {
	u8 *p = d;
	const u8 *q = s;

	while (n--)
		*p++ = *q++;
	return d;
}
