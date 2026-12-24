/*
 * NPLL - EXI devices - GameCube Memory Card
 *
 * Copyright (C) 2026 Techflash
 *
 * Ported from the Linux gcn-memory-card driver:
 * Copyright (C) 2026 Techflash
 *
 * Portions based on libogc's card.c:
 * Copyright (C) 2004
 * Michael Wiedenbauer (shagkur)
 * Dave Murphy (WinterMute)
 *
 * Portions based on Dolphin Emulator's EXI_DeviceMemoryCard.h:
 * Copyright 2008 Dolphin Emulator Project
 */

#define MODULE "memcard"

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <npll/allocator.h>
#include <npll/block.h>
#include <npll/drivers.h>
#include <npll/drivers/exi.h>
#include <npll/irq.h>
#include <npll/log.h>
#include <npll/thread.h>
#include <npll/timer.h>
#include <npll/types.h>

REGISTER_DRIVER(memcardDrv);

/* the EXI core finds this one by name, the entry points are filled in by memcardInit */
RESIDENT struct exi_device_driver memcardEXIDriver = {
	.name = "Memory Card"
};

/* Memory Card commands, from Dolphin */
#define MC_CMD_READARRAY        0x52
#define MC_CMD_READSTATUS       0x83
#define MC_CMD_SECTORERASE      0xf1
#define MC_CMD_PAGEPROGRAM      0xf2

/* ReadStatus bits */
#define MC_STATUS_BUSY          0x80
#define MC_STATUS_UNLOCKED      0x40
#define MC_STATUS_ERASEERROR    0x10
#define MC_STATUS_PROGRAMERROR  0x08
#define MC_STATUS_READY         0x01

#define MC_SECTOR_SIZE          512
#define MC_PAGE_SIZE            128
#define MC_BLOCK_SIZE           8192
#define MC_DRAM_WORDS           0x420
#define MC_NUM_SLOTS            2

struct memcardSlot {
	struct exi_device *dev;
	struct blockDevice bdev;
	struct threadMutex lock;
	bool registered;
	u32 latency;
	/* erase block buffer, for read-modify-write */
	u8 *block;
};

static struct memcardSlot memcardSlots[MC_NUM_SLOTS];
static u32 randNext;

/* Latency is encoded in identifier bits 10..8. */
static const u16 cardLatencies[8] = {
	4, 8, 16, 32, 64, 128, 256, 512
};

static const struct blockTransfer memcardTransfers[] = {
	{
		.size = MC_SECTOR_SIZE,
		.mode = BLOCK_TRANSFER_MULTIPLE,
		.dmaAlign = 32
	}
};

/*
 * One transaction keeps CS asserted over the command, latency and data phases.
 * At most one of rx/tx may be set.
 */
static int memcardTransfer(struct exi_device *dev, const u8 *cmd, uint cmdLen,
			   uint latency, void *rx, const void *tx, uint len) {
	static const u32 zero = 0;
	uint mode = tx ? EXI_MODE_WRITE : EXI_MODE_READ;
	u8 *data = tx ? (u8 *)tx : rx;
	uint i, chunk;
	bool irqs;
	int ret = 0;

	irqs = IRQ_DisableSave();
	H_EXISelect(dev->channel, dev->cs, dev->max_clk_mhz);

	for (i = 0; !ret && i < cmdLen; i += chunk) {
		chunk = (cmdLen - i > 4) ? 4 : cmdLen - i;
		ret = H_EXIWriteImm(dev->channel, chunk, &cmd[i]);
	}

	for (i = 0; !ret && i < latency; i += chunk) {
		chunk = (latency - i > 4) ? 4 : latency - i;
		ret = H_EXIWriteImm(dev->channel, chunk, &zero);
	}

	if (!ret && len && ptrAligned(data, 32) && !(len & 31))
		ret = H_EXIXferDMA(dev->channel, data, len, mode);
	else {
		for (i = 0; !ret && i < len; i += chunk) {
			chunk = (len - i > 4) ? 4 : len - i;
			ret = H_EXIXferImm(dev->channel, chunk, mode, &data[i], &data[i]);
		}
	}

	H_EXIDeselect(dev->channel);
	IRQ_Restore(irqs);

	return ret;
}

/*
 * The authentication protocol's cipher reimplemented in C.
 */

static int lsrnrxShift(u16 axh)
{
	if ((axh & 0x3f) == 0)
		return 0;
	if (axh & 0x40)
		return (int)(axh & 0x3f) - 0x40;
	return (int)(axh & 0x3f);
}

static i64 lsrnrxApply(i64 v, u16 axh)
{
	int shift = lsrnrxShift(axh);

	if (shift > 0)
		return v << shift;
	if (shift < 0)
		return v >> (-shift);
	return v;
}

/*
 * 40-bit sign extension, and the accumulator's rare individual .m/.l
 * field views.
 */
static inline i64 sext40(i64 v)
{
	return (i64)((u64)v << 24) >> 24;
}

static inline u16 accM(i64 ac)
{
	return (u16)(ac >> 16);
}

static inline u16 accL(i64 ac)
{
	return (u16)ac;
}

static inline i64 accWithM(i64 ac, u16 newm)
{
	return (ac & ~(i64)0xFFFF0000) | ((i64)(u16)newm << 16);
}

static inline i64 accWithL(i64 ac, u16 newl)
{
	return (ac & ~(i64)0xFFFF) | (u16)newl;
}

struct memcardCipherState {
	u16 ar1;
	u16 ar2;
	u16 ix2;
	u16 ax_l1;
	i64 ac0;
	i64 ac1;
};

static struct memcardCipherState iromFunc06e5(u16 *dram, const u8 *accel_bytes,
						u16 ar1, u16 ar2, u16 ar3,
						u16 ix3, u16 wr0, u16 ax_h0,
						i64 ac0, i64 ac1, int byte_idx)
{
	struct memcardCipherState out;
	u16 ax_l1, ax_h1, ax_l0;
	u16 ix2;

	/* Decode the next input byte into two nibbles. */
	ax_l1 = accel_bytes[byte_idx] >> 4;
	ac0 = accWithL(ac0, accel_bytes[byte_idx] & 0xF);
	ix2 = accL(ac0);
	ac0 = sext40(ac0 << 20);
	ac0 = accWithM(ac0, accM(ac0) | ax_h0);
	ax_h1 = dram[ar2 & 0x41f];
	ar2++;
	ac0 = sext40(ac0 << 16);
	ax_h0 = dram[ar2 & 0x41f];
	ar2++;
	ac0 = sext40(ac0 >> 16);
	ar2--;
	ac1 = sext40(ac1 << 24);
	ac0 = accWithM(ac0, accM(ac0) ^ accM(ac1));
	ar2--;
	ac1 = accWithM(ac1, ax_l1);
	ac1 = sext40(ac1 << 12);
	ac0 = accWithM(ac0, accM(ac0) ^ accM(ac1));
	ar2--;
	ax_l0 = accM(ac0);
	ac0 = accWithL(ac0, dram[ar1 & 0x41f]);
	ar1--;
	ac0 = accWithM(ac0, dram[ar1 & 0x41f]);
	ar1++;
	ac0 = sext40(ac0 + (u32)ax_l0);
	dram[ar1 & 0x41f] = accL(ac0);
	ar1--;
	ac1 = accWithM(ac1, dram[ar2 & 0x41f]);
	ar2--;
	dram[ar1 & 0x41f] = accM(ac0);
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h0);
	ar1++;
	ax_l0 = dram[ar3 & 0x41f];
	ac1 = sext40((ac1 & 0xFFFFFFFFFFLL) >> 16);
	ar3++;
	ac1 = accWithM(ac1, dram[ar2 & 0x41f]);
	ar2--;
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h1);
	ac1 = sext40(ac1 + ac0);
	ac0 = accWithL(ac0, dram[ar3 & 0x41f]);
	ar3++;
	ac0 = sext40(ac0 + 0x1);
	ar3--;
	dram[ar3 & 0x41f] = accL(ac0);
	ar3++;
	ac0 = sext40(ac0 + (u32)ax_l0);
	ax_l0 = dram[ar2 & 0x41f];
	ar2++;
	ac0 = sext40(ac0 << 35);
	ac0 = sext40((ac0 & 0xFFFFFFFFFFLL) >> 35);
	ac0 = sext40(-ac0);
	ac0 = sext40(ac0 << 16);
	ac0 = sext40(ac0 - 0x80000);
	ax_h0 = accM(ac0);
	ac0 = sext40(ac0 + 0x280000);
	ax_h1 = accM(ac0);
	ac0 = sext40(ac1);
	ac0 = sext40(ac0 << 8);
	ar3 = wr0;
	ac0 = sext40(lsrnrxApply(ac0 & 0xFFFFFFFFFFLL, ax_h0));
	ar2--;
	ac1 = sext40(lsrnrxApply(ac1 & 0xFFFFFFFFFFLL, ax_h1));
	ar2--;
	ac0 = sext40(ac0 + ac1);
	ax_h0 = dram[ar2 & 0x41f];
	ar2++;
	ac0 = sext40(ac0 + (i32)(((u32)ax_h0 << 16) | ax_l0));
	ac1 = accWithL(ac1, dram[ar3 & 0x41f]);
	ar3++;
	dram[ar2 & 0x41f] = accL(ac0);
	ar2--;
	dram[ar2 & 0x41f] = accM(ac0);
	ac0 = accWithM(ac0, dram[ar1 & 0x41f]);
	ac1 = accWithM(ac1, dram[ar1 & 0x41f]);
	ar1--;
	ac1 = accWithM(ac1, accM(ac1) ^ 0xffff);
	ax_h0 = dram[ar2 & 0x41f];
	ar2++;
	ax_h1 = dram[ar3 & 0x41f];
	ar3 = (u16)(ar3 + (i16)ix3);
	ac0 = accWithM(ac0, accM(ac0) & ax_h1);
	ax_h1 = dram[ar2 & 0x41f];
	ar2++;
	ac1 = accWithM(ac1, accM(ac1) & ax_h1);
	ax_h1 = accM(ac0);
	ac1 = accWithM(ac1, accM(ac1) | ax_h1);
	ax_h1 = accL(ac1);

	dram[ar3 & 0x41f] = accM(ac1);
	ar3--;
	ac0 = accWithM(ac0, dram[ar1 & 0x41f]);
	ac0 = accWithM(ac0, accM(ac0) & ax_h1);
	ac1 = accWithM(ac1, dram[ar1 & 0x41f]);
	ar1++;
	ac1 = accWithM(ac1, accM(ac1) ^ 0xffff);
	ax_h1 = accM(ac0);
	ac1 = accWithM(ac1, accM(ac1) & ax_h0);
	ar1--;
	ac1 = accWithM(ac1, accM(ac1) | ax_h1);
	ar2++;
	dram[ar3 & 0x41f] = accM(ac1);
	ar3 = (u16)(ar3 + (i16)ix3);
	ax_h1 = dram[ar3 & 0x41f];
	ar3++;
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h1);
	ax_h1 = dram[ar1 & 0x41f];
	ar1++;
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h1);
	ax_h1 = dram[ar2 & 0x41f];
	ar2++;
	ac1 = sext40((ac1 & 0xFFFFFFFFFFLL) >> 16);
	ax_h0 = dram[ar3 & 0x41f];
	ar3 = (u16)(ar3 + (i16)ix3);
	ac1 = accWithM(ac1, dram[ar3 & 0x41f]);
	ar3++;
	dram[ar2 & 0x41f] = accL(ac1);
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h0);
	ar2++;
	ac1 = accWithM(ac1, accM(ac1) ^ ax_h1);
	dram[ar2 & 0x41f] = accM(ac1);
	ar2--;
	out.ar1 = ar1;
	out.ar2 = ar2;
	out.ix2 = ix2;
	out.ax_l1 = ax_l1;
	out.ac0 = ac0;
	out.ac1 = ac1;
	return out;
}

static void dspCipher(u32 d_word, u32 e_word, u8 out[8], u16 *dram)
{
	u8 accel_bytes[8];
	u16 byte_sum = 0;
	u16 ar1 = 0x409, ar2 = 0x40e;
	u16 ax_h0;
	i64 ac0 = 0, ac1;
	uint i;

	/* The DSP accelerator reads the input words most significant byte first. */
	memcpy(accel_bytes, &d_word, sizeof(d_word));
	memcpy(accel_bytes + 4, &e_word, sizeof(e_word));
	for (i = 0; i < sizeof(accel_bytes); i++)
		byte_sum += accel_bytes[i];

	/* Seed the cipher state from the sum of the input bytes. */
	memset(dram, 0, MC_DRAM_WORDS * sizeof(*dram));
	dram[0x403] = sizeof(accel_bytes);
	/* Eight bytes sum to at most 2040, so the low word cannot carry. */
	dram[0x408] = 0x170a;
	dram[0x409] = 0x7489 + byte_sum;
	dram[0x40a] = 0x05ef;
	dram[0x40b] = 0xe0aa;
	dram[0x40c] = 0xdaf4;
	dram[0x40d] = 0xb157;
	dram[0x40e] = 0x6bbe;
	dram[0x40f] = 0xc3b6;
	dram[0x410] = byte_sum + sizeof(accel_bytes);

	/* The first byte primes the state; process the remaining seven. */
	ac1 = 0x30000 | (accel_bytes[0] >> 4);
	ax_h0 = accel_bytes[0] & 0xf;
	for (i = 1; i < sizeof(accel_bytes); i++) {
		struct memcardCipherState state;

		state = iromFunc06e5(dram, accel_bytes, ar1, ar2, 0x410,
				       0xfffe, 0x40e, ax_h0, ac0, ac1, (int)i);
		ar1 = state.ar1;
		ar2 = state.ar2;
		ac0 = state.ac0;
		ac1 = state.ac1;
		if (i < sizeof(accel_bytes) - 1) {
			ac1 = accWithL(ac1, state.ax_l1);
			ax_h0 = state.ix2;
		}
	}

	memcpy(out, &dram[0x40a], sizeof(dram[0]));
	memcpy(out + 2, &dram[0x40b], sizeof(dram[0]));
	/* Only four response bytes are real. */
	memset(out + 4, 0, 4);
}

/*
 * PPC-side LFSR (the "exnor" stream cipher) + the RNG libogc
 * uses to pick seed addresses / dummy-read lengths.
 */

static u32 exnor(u32 a, u32 n) {
	while (n--) {
		u32 r = ~((a << 23) ^ ((a << 15) ^ (a ^ (a << 7))));
		a = (a << 1) | ((r >> 30) & 0x02);
	}

	return a;
}

static u32 exnorInit(u32 a, u32 n) {
	while (n--) {
		u32 r = ~((a >> 23) ^ ((a >> 15) ^ (a ^ (a >> 7))));
		a = (a >> 1) | ((r << 30) & 0x40000000);
	}

	return a;
}

static u32 bitrev(u32 v) {
	u32 r = 0, sh = 1, sh1 = 0, c;

	for (c = 0; c < 32; c++) {
		if (c <= 15) {
			r |= (v & (1u << c)) << ((31 - c) - sh1);
			sh1++;
		} else if (c == 31) {
			r |= v >> 31;
		} else {
			r |= (v & (1u << c)) >> sh;
			sh += 2;
		}
	}

	return r;
}

static u32 lfsrRound(u32 cipher, u32 n) {
	u32 v = exnor(cipher, n);
	u32 r = ~((v << 23) ^ ((v << 15) ^ (v ^ (v << 7))));

	return v | (r >> 31);
}

static u32 lfsrRoundInit(u32 cipher, u32 n) {
	u32 v = exnorInit(cipher, n);
	u32 r = ~((v >> 23) ^ ((v >> 15) ^ (v ^ (v >> 7))));

	return v | ((r << 31) & 0x80000000);
}

static u32 randomWord(void) {
	randNext = (randNext * 0x41c64e6du) + 12345u;
	return (randNext >> 16) & 0x7fff;
}

static u32 cardInitVal(void) {
	randNext = (u32)mftb();
	return (0x7fec8000u | randomWord()) & ~0xfffu;
}

static u32 dummyLen(void) {
	u32 val, cnt = 0, shift = 1;

	do {
		randNext = (u32)mftb() << shift;
		shift++;
		if (shift > 16)
			shift = 1;
		val = (randomWord() & 0x1f) + 1;
		cnt++;
	} while (val < 4 && cnt < 10);

	return val < 4 ? 4 : val;
}

static int cardReadArrayUnlock(struct memcardSlot *card, u32 addr, void *buf, u32 len, bool flag) {
	u8 cmd[5] = { MC_CMD_READARRAY };

	addr &= 0xfffff000u;
	if (!flag) {
		cmd[1] = (u8)((addr & 0x60000000u) >> 29);
		cmd[2] = (u8)((addr & 0x1fe00000u) >> 21);
		cmd[3] = (u8)((addr & 0x00180000u) >> 19);
		cmd[4] = (u8)((addr & 0x0007f000u) >> 12);
	} else {
		cmd[1] = (u8)(addr >> 24);
		cmd[2] = (u8)((addr & 0x00ff0000u) >> 16);
	}

	return memcardTransfer(card->dev, cmd, sizeof(cmd), card->latency, buf, NULL, len);
}

/* software unlock, drive the full handshake using the software cipher */
static int softwareUnlock(struct memcardSlot *card) {
	u32 arrayAddr, len1, len2, len3, len4, cipher, d, e, key, val;
	u8 tmp[64], out[8];
	u16 *dram;

	/* Step 1: random seed READARRAY */
	arrayAddr = cardInitVal();
	len1 = dummyLen();
	if (cardReadArrayUnlock(card, arrayAddr, tmp, len1, false))
		return -1;

	/* Step 2: derive initial cipher state from seed addr + first len */
	cipher = bitrev(lfsrRoundInit(arrayAddr, (len1 << 3) + 1));

	/* Step 3: read the 20-byte challenge */
	len2 = dummyLen();
	if (cardReadArrayUnlock(card, 0, tmp, len2 + 20, true))
		return -1;

	memcpy(&d, &tmp[12], sizeof(d));
	memcpy(&e, &tmp[16], sizeof(e));

	/* Step 4: XOR each with cipher, advance LFSR between */
	cipher = lfsrRound(cipher, 32);
	cipher = lfsrRound(cipher, 32);
	cipher = lfsrRound(cipher, 32);
	d ^= cipher;
	cipher = lfsrRound(cipher, 32);
	e ^= cipher;
	cipher = lfsrRound(cipher, len2 << 3);
	cipher = lfsrRound(cipher, 33);

	/* Step 5: run software cipher on (d, e) */
	dram = malloc(MC_DRAM_WORDS * sizeof(*dram));
	dspCipher(d, e, out, dram);
	free(dram);
	memcpy(&key, out, sizeof(key));

	/*
	 * Step 6: the two trigger READARRAYs. The card's internal state
	 * machine checks these addresses; if they match what it expects
	 * (a function of `key`, its own LFSR, and the per-card secret),
	 * it flips the UNLOCKED status bit.
	 */
	val = (key ^ cipher) & ~0xffffu;
	len3 = dummyLen();
	if (cardReadArrayUnlock(card, val, tmp, len3, true))
		return -1;
	cipher = lfsrRound(cipher, ((len3 + card->latency + 4) << 3) + 1);

	val = ((key << 16) ^ cipher) & ~0xffffu;
	len4 = dummyLen();
	return cardReadArrayUnlock(card, val, tmp, len4, true);
}

/*
 * Raw sector read/write/erase.
 *
 * ReadArray/PageProgram both take a 4-byte address assembled as
 *   addr = (AD1<<17) | (AD2<<9) | ((AD3&3)<<7) | (BA&0x7F)
 * i.e. a plain byte address, with BA's 7 bits giving the 128-byte PageProgram
 * buffer its natural alignment. SectorErase only sends AD1/AD2.
 *
 * A ReadArray or PageProgram address increments only its low 9 bits as bytes
 * are clocked in/out, wrapping at a 512-byte boundary rather than advancing
 * to the next one.  So, each transaction here re-sends the full 4-byte
 * address and stays within a single 128-byte page, never spanning that
 * 512-byte wrap.
 */
static void rawCommand(u8 cmd[5], u8 op, u32 addr) {
	cmd[0] = op;
	cmd[1] = (u8)(addr >> 17);
	cmd[2] = (u8)(addr >> 9);
	cmd[3] = (u8)((addr >> 7) & 3);
	cmd[4] = (u8)(addr & 0x7f);
}

static int rawReadStatus(struct memcardSlot *card, u8 *status) {
	static const u8 cmd[2] = { MC_CMD_READSTATUS, 0 };

	return memcardTransfer(card->dev, cmd, sizeof(cmd), 0, status, NULL, 1);
}

/*
 * Completion polling belongs after erase/program.
 * The card can report 0xc1 immediately after a successful unlock.
 */
static int rawWaitReady(struct memcardSlot *card) {
	u64 tb = mftb();
	u8 status;

	while (true) {
		if (rawReadStatus(card, &status))
			return -1;
		if (!(status & MC_STATUS_UNLOCKED) ||
		    (status & (MC_STATUS_ERASEERROR | MC_STATUS_PROGRAMERROR))) {
			log_printf(LOG_ERROR, "%s: card status error: 0x%02x\r\n", card->bdev.name, status);
			return -1;
		}
		if (!(status & MC_STATUS_BUSY) && (status & MC_STATUS_READY))
			return 0;
		if (T_HasElapsed(tb, 2000 * 1000)) {
			log_printf(LOG_ERROR, "%s: card ready timeout: status=0x%02x\r\n", card->bdev.name, status);
			return -1;
		}
		usleep(1000);
	}
}

static int rawSectorErase(struct memcardSlot *card, u32 addr) {
	u8 cmd[5];

	rawCommand(cmd, MC_CMD_SECTORERASE, addr);
	if (memcardTransfer(card->dev, cmd, 3, 0, NULL, NULL, 0))
		return -1;

	return rawWaitReady(card);
}

static int rawPageProgram(struct memcardSlot *card, u32 addr, const u8 *buf) {
	u8 cmd[5];

	rawCommand(cmd, MC_CMD_PAGEPROGRAM, addr);
	if (memcardTransfer(card->dev, cmd, sizeof(cmd), 0, NULL, buf, MC_PAGE_SIZE))
		return -1;

	return rawWaitReady(card);
}

static int cardRead(struct memcardSlot *card, u32 addr, u8 *buf, u32 len) {
	u8 cmd[5];

	while (len) {
		/*
		 * Clock the card's latency before collecting payload.  Without this,
		 * the beginning of a read can repeat its first byte and displace the
		 * remaining data.
		 */
		rawCommand(cmd, MC_CMD_READARRAY, addr);
		if (memcardTransfer(card->dev, cmd, sizeof(cmd), card->latency, buf, NULL, MC_PAGE_SIZE))
			return -1;
		addr += MC_PAGE_SIZE;
		buf += MC_PAGE_SIZE;
		len -= MC_PAGE_SIZE;
	}

	return 0;
}

static int cardWrite(struct memcardSlot *card, u32 addr, const u8 *buf, u32 len) {
	u32 base, offset, count, page;

	/*
	 * Flash writes require erasing 8 KiB. Preserve surrounding sectors.
	 * No dirty cache is retained after request completion.  An interrupted
	 * erase/program can lose the whole erase block; there is no journal.
	 */
	while (len) {
		base = addr & ~(MC_BLOCK_SIZE - 1u);
		offset = addr - base;
		count = MC_BLOCK_SIZE - offset;
		if (count > len)
			count = len;
		if (count != MC_BLOCK_SIZE && cardRead(card, base, card->block, MC_BLOCK_SIZE))
			return -1;
		memcpy(card->block + offset, buf, count);
		if (rawSectorErase(card, base))
			return -1;
		for (page = 0; page < MC_BLOCK_SIZE; page += MC_PAGE_SIZE) {
			if (rawPageProgram(card, base + page, card->block + page))
				return -1;
		}

		addr += count;
		buf += count;
		len -= count;
	}

	return 0;
}

static ssize_t memcardRead(struct blockDevice *bdev, void *dest, size_t len, u64 off) {
	struct memcardSlot *card = bdev->drvData;
	int ret = -1;

	TH_Lock(&card->lock);
	if (card->block)
		ret = cardRead(card, (u32)off, dest, (u32)len);
	TH_Unlock(&card->lock);

	return ret ? -1 : (ssize_t)len;
}

static ssize_t memcardWrite(struct blockDevice *bdev, const void *src, size_t len, u64 off) {
	struct memcardSlot *card = bdev->drvData;
	int ret = -1;

	TH_Lock(&card->lock);
	if (card->block)
		ret = cardWrite(card, (u32)off, src, (u32)len);
	TH_Unlock(&card->lock);

	return ret ? -1 : (ssize_t)len;
}

static void memcardUpdateDriverState(void) {
	uint i;

	for (i = 0; i < MC_NUM_SLOTS; i++) {
		if (memcardSlots[i].registered) {
			memcardDrv.state = DRIVER_STATE_READY;
			return;
		}
	}

	memcardDrv.state = DRIVER_STATE_NO_HARDWARE;
}

static void memcardRemove(struct memcardSlot *card) {
	if (card->registered) {
		B_Unregister(&card->bdev);
		card->registered = false;
	}

	/* wait out any I/O which is still going */
	TH_Lock(&card->lock);
	free(card->block);
	card->block = NULL;
	TH_Unlock(&card->lock);
	memcardUpdateDriverState();
}

/*
 * Failures still return 0, so that the EXI core keeps the device bound, rather
 * than retrying (and logging) on every hotplug scan.
 */
static int memcardProbeDevice(struct exi_device *dev) {
	static const u8 idCmd[2] = { 0, 0 };
	static char *const names[MC_NUM_SLOTS] = { "memcard-a", "memcard-b" };
	struct memcardSlot *card;
	struct blockDevice *bdev;
	u32 id, capacity;
	u8 status;

	if (dev->channel >= MC_NUM_SLOTS || dev->cs != 0)
		return -1;

	card = &memcardSlots[dev->channel];
	if (card->registered)
		return 0;
	card->dev = dev;
	bdev = &card->bdev;
	memset(bdev, 0, sizeof(*bdev));
	bdev->name = names[dev->channel];

	/* Read the card identifier independently of host enumeration */
	if (memcardTransfer(dev, idCmd, sizeof(idCmd), 0, &id, NULL, sizeof(id))) {
		log_printf(LOG_ERROR, "%s: card ID read failed\r\n", bdev->name);
		return 0;
	}

	capacity = id & 0xfc;
	if ((id & ~0x7fcu) || capacity < 4 || capacity > 128 || (capacity & (capacity - 1))) {
		log_printf(LOG_ERROR, "%s: bad card ID 0x%08x\r\n", bdev->name, id);
		return 0;
	}
	card->latency = cardLatencies[(id >> 8) & 7];

	if (rawReadStatus(card, &status)) {
		log_printf(LOG_ERROR, "%s: initial card status read failed\r\n", bdev->name);
		return 0;
	}
	log_printf(LOG_INFO, "%s: card ID=%08x, initial status=%02x, latency=%u\r\n",
		   bdev->name, id, status, card->latency);

	if (!(status & MC_STATUS_UNLOCKED) && softwareUnlock(card)) {
		log_printf(LOG_ERROR, "%s: card unlock transfer failed\r\n", bdev->name);
		return 0;
	}

	if (rawReadStatus(card, &status) || !(status & MC_STATUS_UNLOCKED)) {
		log_printf(LOG_ERROR, "%s: card remained locked: status=0x%02x\r\n", bdev->name, status);
		return 0;
	}

	card->block = malloc(MC_BLOCK_SIZE);
	bdev->size = capacity * 131072u;
	bdev->blockSize = MC_SECTOR_SIZE;
	bdev->drvData = card;
	bdev->transfers = memcardTransfers;
	bdev->numTransfers = sizeof(memcardTransfers) / sizeof(memcardTransfers[0]);
	bdev->blockAlignMode = BLOCK_ALIGN_BOUNCE;
	bdev->dmaAlignMode = BLOCK_ALIGN_BOUNCE;
	bdev->read = memcardRead;
	bdev->write = memcardWrite;
	bdev->probePartitions = true;
	bdev->flags = BLOCK_FLAG_STANDARD;

	B_RegisterAsync(bdev);
	card->registered = true;
	dev->drv_data = card;
	memcardUpdateDriverState();
	return 0;
}

static void memcardRemoveDevice(struct exi_device *dev) {
	memcardRemove(dev->drv_data);
	dev->drv_data = NULL;
}

static void memcardInit(void) {
	if (exiDrv.state != DRIVER_STATE_READY) {
		memcardDrv.state = DRIVER_STATE_NEED_DEP;
		return;
	}

	memset(memcardSlots, 0, sizeof(memcardSlots));
	memcardDrv.state = DRIVER_STATE_INITIALIZING;

	memcardEXIDriver.probe = memcardProbeDevice;
	memcardEXIDriver.remove = memcardRemoveDevice;
	(void)H_EXIRegisterDriver(&memcardEXIDriver);
	memcardUpdateDriverState();
}

static void memcardCleanup(void) {
	uint i;

	H_EXIUnregisterDriver(&memcardEXIDriver);
	memcardEXIDriver.probe = NULL;
	memcardEXIDriver.remove = NULL;
	for (i = 0; i < MC_NUM_SLOTS; i++)
		memcardRemove(&memcardSlots[i]);

	memcardDrv.state = DRIVER_STATE_NOT_READY;
}

REGISTER_DRIVER(memcardDrv) = {
	.name = "Memory Card",
	.mask = DRIVER_ALLOW_ALL,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_BLOCK,
	.image = IMG_memcard
};

IMAGE_ENTRY(memcardInit, memcardCleanup);
