/*
 * NPLL - Wii - IOS IPC
 *
 * Copyright (C) 2025 Techflash
 *
 * Based on the IPC code of The Homebrew Channel Reloader Stub:
 *  Copyright (C) 2008 dhewg, #wiidev efnet
 *  Copyright (C) 2008 marcan, #wiidev efnet
 */

#define MODULE "IOS"

#include "ios_ipc.h"
#include <npll/types.h>
#include <npll/soc.h>
#include <npll/cpu.h>
#include <npll/cache.h>
#include <npll/utils.h>
#include <npll/timer.h>
#include <npll/log.h>
#include <string.h>

#define IPC_TIMEOUT (250 * 1000)
/* IOS may still be busy with whatever the previous app left it doing, so the first request gets longer */
#define IPC_FIRST_TIMEOUT (2 * 1000 * 1000)

#define IPC_PTR(x) ((u32)(uintptr_t)(void *)virtToPhys(x))

static u32 ipcTimeoutUs = IPC_FIRST_TIMEOUT;

static void ipc_bell(u32 w) {
	HW_IPC_PPCCTRL = (HW_IPC_PPCCTRL & 0x30) | w;
}

static int ipc_wait_ack(void) {
	u64 tb = mftb();
	while ((HW_IPC_PPCCTRL & 0x22) != 0x22) {
		if (T_HasElapsed(tb, ipcTimeoutUs)) {
			log_printf(LOG_ERROR, "Timeout waiting for IOS ack\r\n");
			return -1;
		}
	}
	udelay(100);

	return 0;
}

static int ipc_wait_reply(void) {
	u64 tb = mftb();
	while ((HW_IPC_PPCCTRL & 0x14) != 0x14) {
		if (T_HasElapsed(tb, ipcTimeoutUs)) {
			log_printf(LOG_ERROR, "Timeout waiting for IOS reply\r\n");
			return -1;
		}
	}
	udelay(100);

	return 0;
}

// Mid-level IPC access.

struct ipc {
	u32 cmd;
	int result;
	int fd;
	u32 arg[5];

	u32 user[8];
};

#define IPC_RING_SIZE 16

enum slotState { SLOT_FREE, SLOT_BUSY, SLOT_ABANDONED };

static struct ipc ipcRing[IPC_RING_SIZE] __attribute__((aligned(64)));
static u8 slotState[IPC_RING_SIZE];
static u32 slotAge[IPC_RING_SIZE];
static u32 slotClock;
static uint ringNext;

static struct ipc *ipc_alloc(void) {
	uint i, idx, oldest = 0;
	bool haveAbandoned = false;

	for (i = 0; i < IPC_RING_SIZE; i++) {
		idx = (ringNext + i) % IPC_RING_SIZE;
		if (slotState[idx] == SLOT_FREE) {
			ringNext = (idx + 1) % IPC_RING_SIZE;
			slotState[idx] = SLOT_BUSY;
			memset(&ipcRing[idx], 0, sizeof(ipcRing[idx]));
			return &ipcRing[idx];
		}
		if (slotState[idx] == SLOT_ABANDONED && (!haveAbandoned || (i32)(slotAge[idx] - slotAge[oldest]) < 0)) {
			oldest = idx;
			haveAbandoned = true;
		}
	}

	/* everything is stuck; recycle the oldest abandoned one and accept the risk */
	log_printf(LOG_WARNING, "IPC ring exhausted, recycling abandoned slot %u\r\n", oldest);
	slotState[oldest] = SLOT_BUSY;
	memset(&ipcRing[oldest], 0, sizeof(ipcRing[oldest]));
	return &ipcRing[oldest];
}

static uint ipc_slot(const struct ipc *req) {
	return (uint)(req - ipcRing);
}

static void ipc_free(struct ipc *req) {
	slotState[ipc_slot(req)] = SLOT_FREE;
}

static void ipc_abandon(struct ipc *req) {
	uint idx = ipc_slot(req);

	slotState[idx] = SLOT_ABANDONED;
	slotAge[idx] = slotClock++;
}

/* a reply showed up that wasn't for the request we're waiting on */
static void ipc_stray_reply(u32 reply) {
	uint i;

	for (i = 0; i < IPC_RING_SIZE; i++) {
		if (reply != IPC_PTR(&ipcRing[i]))
			continue;

		if (slotState[i] == SLOT_ABANDONED) {
			log_printf(LOG_WARNING, "Late IPC reply for abandoned slot %u, dropping\r\n", i);
			slotState[i] = SLOT_FREE;
		}
		else
			log_printf(LOG_WARNING, "Unexpected IPC reply for slot %u (state %u)\r\n", i, slotState[i]);
		return;
	}
	log_printf(LOG_WARNING, "Ignoring unknown IPC reply @ 0x%08x\r\n", reply);
}

/* get rid of ack/reply flags left over from whatever ran before us */
static void ipc_drain(void) {
	uint i, quiet = 0;
	u32 ctrl, reply;

	for (i = 0; i < 32 && quiet < 2; i++) {
		ctrl = HW_IPC_PPCCTRL;
		if ((ctrl & 0x14) == 0x14) {
			reply = HW_IPC_ARMMSG;
			ipc_bell(4);
			ipc_bell(8);
			ipc_stray_reply(reply);
			quiet = 0;
			continue;
		}
		if ((ctrl & 0x22) == 0x22) {
			ipc_bell(2);
			quiet = 0;
			continue;
		}
		quiet++;
		udelay(500);
	}
}

static int ipc_send_request(struct ipc *req) {
	int ret;

	dcache_flush(req, sizeof *req);

	HW_IPC_PPCMSG = IPC_PTR(req);
	ipc_bell(1);

	ret = ipc_wait_ack();
	if (ret) {
		ipc_abandon(req);
		return ret;
	}

	ipc_bell(2);

	return 0;
}

static int ipc_send_twoack(struct ipc *req) {
	int ret;

	dcache_flush(req, sizeof *req);

	HW_IPC_PPCMSG = IPC_PTR(req);
	ipc_bell(1);

	/* IOS is going away and never replies, so the slot is free either way */
	ret = ipc_wait_ack();
	if (ret) {
		ipc_free(req);
		return ret;
	}

	ipc_bell(2);

	ret = ipc_wait_ack();
	if (ret) {
		ipc_free(req);
		return ret;
	}

	ipc_bell(2);
	ipc_bell(8);

	ipc_free(req);
	return 0;
}

static int ipc_recv_reply(struct ipc *req) {
	int ret;
	u32 reply;

	for (;;) {
		ret = ipc_wait_reply();
		if (ret) {
			ipc_abandon(req);
			return ret;
		}

		reply = HW_IPC_ARMMSG;
		ipc_bell(4);

		ipc_bell(8);

		if (reply == IPC_PTR(req))
			break;

		ipc_stray_reply(reply);
	}

	dcache_invalidate(req, sizeof *req);
	ipcTimeoutUs = IPC_TIMEOUT;

	return 0;
}

/* send, wait for the reply, and hand back the result with the slot released */
static int ipc_transact(struct ipc *req, int *result) {
	int ret;

	ret = ipc_send_request(req);
	if (ret)
		return ret;

	ret = ipc_recv_reply(req);
	if (ret)
		return ret;

	*result = req->result;
	ipc_free(req);
	return 0;
}

// High-level IPC access.

int IOS_Open(const char *filename, u32 mode) {
	struct ipc *req;
	int ret, result;

	dcache_flush((void*)filename, strlen(filename) + 1);
	req = ipc_alloc();

	req->cmd = 1;
	req->fd = 0;
	req->arg[0] = IPC_PTR(filename);
	req->arg[1] = mode;

	ret = ipc_transact(req, &result);
	return ret ? ret : result;
}

i32 IOS_Write(i32 fd, const void *buf, u32 len) {
	struct ipc *req;
	int ret, result;

	dcache_flush(buf, len);
	req = ipc_alloc();

	req->cmd = 4;
	req->fd = fd;
	req->arg[0] = IPC_PTR(buf);
	req->arg[1] = len;

	ret = ipc_transact(req, &result);
	return ret ? ret : result;
}

int IOS_Ioctl(int fd, u32 cmd, const void *in, u32 inLen, void *out, u32 outLen) {
	struct ipc *req;
	int ret, result;

	if (inLen)
		dcache_flush(in, inLen);
	if (outLen)
		dcache_flush(out, outLen);
	req = ipc_alloc();

	req->cmd = 6;
	req->fd = fd;
	req->arg[0] = cmd;
	req->arg[1] = inLen ? IPC_PTR(in) : 0;
	req->arg[2] = inLen;
	req->arg[3] = outLen ? IPC_PTR(out) : 0;
	req->arg[4] = outLen;

	ret = ipc_transact(req, &result);
	if (ret)
		return ret;

	if (outLen)
		dcache_invalidate(out, outLen);
	return result;
}

int IOS_Close(int fd) {
	struct ipc *req;
	int ret, result;

	req = ipc_alloc();

	req->cmd = 2;
	req->fd = fd;

	ret = ipc_transact(req, &result);
	return ret ? ret : result;
}

static int _ios_ioctlv(int fd, u32 cmd, u32 in_count, u32 out_count, ios_ioctlv_t *vec, int reboot) {
	u32 i;
	int ret, result;
	struct ipc *req = ipc_alloc();

	for (i = 0; i < in_count + out_count; i++) {
		if (addrIsValidCached(vec[i].data)) {
			dcache_flush(vec[i].data, vec[i].size);
			vec[i].data = virtToPhys(vec[i].data);
		}
	}

	dcache_flush(vec, (in_count + out_count) * sizeof *vec);

	req->cmd = 7;
	req->fd = fd;
	req->arg[0] = cmd;
	req->arg[1] = in_count;
	req->arg[2] = out_count;
	req->arg[3] = IPC_PTR(vec);

	if(reboot)
		return ipc_send_twoack(req);
	else {
		ret = ipc_transact(req, &result);
		if (ret)
			return ret;

		for (i = in_count; i < in_count + out_count; i++) {
			if (vec[i].data) {
				vec[i].data = physToCached(vec[i].data);
				dcache_invalidate(vec[i].data, vec[i].size);
			}
		}
		return result;
	}
}

int IOS_Ioctlv(int fd, u32 cmd, u32 in_count, u32 out_count, ios_ioctlv_t *vec) {
	return _ios_ioctlv(fd, cmd, in_count, out_count, vec, 0);
}

int IOS_IoctlvReboot(int fd, u32 cmd, u32 in_count, u32 out_count, ios_ioctlv_t *vec) {
	return _ios_ioctlv(fd, cmd, in_count, out_count, vec, 1);
}

void IOS_Reset(void) {
	int i;

	ipc_drain();
	HW_IPC_PPCCTRL = 0x38;


	log_printf(LOG_VERBOSE, "Closing file descriptors");
	for (i = 0; i < 32; i++) {
		IOS_Close(i);
		_log_cont_printf(LOG_VERBOSE, ".");
	}
	_log_cont_puts(LOG_VERBOSE, " Done.");
}
