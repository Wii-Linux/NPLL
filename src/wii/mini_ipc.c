/*
 * NPLL - Wii - Mini IPC
 * Copyright (C) 2026 Techflash
 *
 * Derived from Wii-Linux arch/powerpc/platforms/embedded6xx/hlwd-ipc-mini.c:
 * Copyright (C) 2025 Michael "Techflash" Garofalo <officialTechflashYT@gmail.com>
 *
 * Derived from BootMii ppcskel's 'ipc.c':
 * Copyright (C) 2008, 2009	Hector Martin "marcan" <marcan@marcansoft.com>
 * Copyright (C) 2009		Andre Heider "dhewg" <dhewg@wiibrew.org>
 * Copyright (C) 2009		John Kelley <wiidev@kelley.ca>
 */

#define MODULE "MINI"
#include <assert.h>
#include <string.h>
#include <npll/console.h>
#include <npll/log.h>
#include <npll/panic.h>
#include <npll/soc.h>
#include <npll/timer.h>
#include <npll/types.h>
#include <npll/utils.h>
#include "mini_ipc.h"

/* PI can't do sub-32-bit uncached accesses, so only ever touch MINI's memory as words */
struct infohdr {
	vu32 magic_version; /* 'IPC', then the version byte */
	void *mem2_boundary;
	volatile struct ipc_request_mini *ipc_in;
	u32 ipc_in_size;
	volatile struct ipc_request_mini *ipc_out;
	u32 ipc_out_size;
};

struct mini_state {
	struct infohdr *infohdr;                      /* MINI infohdr */
	u16 out_head;                                 /* Out head */
	u16 in_tail;                                  /* In tail */
	u32 in_size;                                  /* In queue size */
	u32 out_size;                                 /* Out queue size */
	volatile struct ipc_request_mini *in_queue;   /* In queue pointer */
	volatile struct ipc_request_mini *out_queue;  /* Out queue pointer */
	u32 cur_tag;                                  /* Current request number ("tag") */
};

static struct mini_state state;
static bool initialized = false;

static enum MINI_Err miniValidInfoHdr(void) {
	uintptr_t infohdr_ptr;
	struct infohdr *infohdr;
	u32 magic_version;

	/* read the infohdr pointer from the region we just mapped */
	infohdr_ptr = *(u32 *)(MEM2_UNCACHED_BASE + MEM2_SIZE_WII - 4);

	if (infohdr_ptr < MEM2_PHYS_BASE || infohdr_ptr >= (MEM2_PHYS_BASE + MEM2_SIZE_WII) || (infohdr_ptr & 3)) {
		/* log_printf("bogus infohdr ptr 0x%08x\r\n", infohdr_ptr); */
		return MINI_BAD_INFOHDR_PTR;
	}

	infohdr_ptr = (uintptr_t)physToUncached(infohdr_ptr);
	infohdr = (struct infohdr *)infohdr_ptr;

	/* valid infohdr? */
	magic_version = infohdr->magic_version;
	if ((magic_version & 0xffffff00) != 0x49504300) {
		/*log_printf("invalid IPC magic: 0x%08x\r\n", magic_version);*/
		return MINI_BAD_INFOHDR_MAGIC;
	}

	if ((magic_version & 0xff) != 1) {
		/*log_printf("unknown IPC version %d\r\n", magic_version & 0xff);*/
		return MINI_BAD_INFOHDR_VERSION;
	}

	return MINI_OK;
}

static enum MINI_Err miniInit(void) {
	u32 ppcmsg;
	uintptr_t infohdr_ptr;
	struct ipc_request_mini req;
	struct infohdr *infohdr;
	enum MINI_Err ret;

	/* intentionally does not check initialized so that it can be called again while reloading */
	ret = MINI_ValidInfoHdr();
	if (ret != MINI_OK)
		return ret;

	/* set up our internal state */
	memset(&state, 0, sizeof(state));

	/* read the infohdr pointer from the region we just mapped */
	infohdr_ptr = *(u32 *)(MEM2_UNCACHED_BASE + MEM2_SIZE_WII - 4);
	infohdr_ptr = (uintptr_t)physToUncached(infohdr_ptr);
	infohdr = (struct infohdr *)infohdr_ptr;

	state.infohdr = infohdr;
	state.in_size = infohdr->ipc_in_size;
	state.out_size = infohdr->ipc_out_size;

	/* map the in queue */
	state.in_queue = physToUncached(infohdr->ipc_in);

	/* map the out queue */
	state.out_queue = physToUncached(infohdr->ipc_out);

	/* read in_tail and out_head from IPC hardware registers */
	ppcmsg = HW_IPC_PPCMSG;
	state.in_tail = (u16)(ppcmsg & 0xffff);
	state.out_head = (u16)(ppcmsg >> 16);

	state.cur_tag = 1;

	log_printf(LOG_VERBOSE, "initial in tail: %d, out head: %d\r\n", state.in_tail, state.out_head);

	log_puts(LOG_VERBOSE, "running trivial tests:");
	initialized = true;
	ret = MINI_IPCExchange(&req, IPC_MINI_CODE_PING, 6, 3, 0);
	log_printf(LOG_VERBOSE, " * fast ping: %d\r\n", ret);
	if (ret != MINI_OK)
		return ret;
	ret = MINI_IPCExchange(&req, IPC_MINI_CODE_SLWPING, 400, 3, 0);
	log_printf(LOG_VERBOSE, " * slow ping: %d\r\n", ret);
	if (ret != MINI_OK)
		return ret;
	ret = MINI_IPCExchange(&req, IPC_MINI_CODE_GETVERS, 6, 3, 0);
	log_printf(LOG_VERBOSE, " * getvers: %d (version: 0x%08x)\r\n", ret, req.args[0]);
	if (ret != MINI_OK)
		return ret;

	H_ConsoleInfo.wii.mem2Top = infohdr->mem2_boundary;

	return MINI_OK;
}

static u16 peek_outtail(void) {
	u32 val = HW_IPC_ARMMSG;
	assert(initialized);
	return (u16)(val & 0xffff);
}

static u16 peek_inhead(void) {
	u32 val = HW_IPC_ARMMSG;
	assert(initialized);
	return (u16)(val >> 16);
}

static void poke_intail(void) {
	u32 val;
	assert(initialized);

	val = HW_IPC_PPCMSG;
	val &= 0xffff0000;
	val |= state.in_tail;
	HW_IPC_PPCMSG = val;
}

static void poke_outhead(void) {
	u32 val;
	assert(initialized);

	val = HW_IPC_PPCMSG;
	val &= 0x0000ffff;
	val |= ((u32)state.out_head << 16);
	HW_IPC_PPCMSG = val;
}

static int inqueue_full(void) {
	return peek_inhead() == ((state.in_tail + 1) & (state.in_size - 1));
}

enum MINI_Err MINI_IPCVpost(u32 code, u32 tag, uint num_args, va_list args) {
	int i = 0, arg = 0;
	if (!initialized)
		return MINI_NOT_INIT;

	assert(num_args <= 6);

	if (inqueue_full()) {
		log_puts(LOG_WARNING, "in queue full, this might be bad...");
		while (inqueue_full()) {
			mdelay(5);
			i++;
			if (i > 200 && i % 200 == 0) {
				log_printf(LOG_WARNING, "Starlet is probably stuck!  Still waiting on inhead %d != %d\r\n",
						peek_inhead(), ((state.in_tail + 1) & (state.in_size - 1)));
			}
			/* if Starlet can't process 1 IPC message in 10 entire seconds, it's definetly hosed */
			if (i > 10000) {
				log_puts(LOG_ERROR, "abandoning all hope for submitting this request, "
					"Starlet is locked up; please reboot the system to restore functionality.");
				return MINI_TIMEOUT;
			}
		}
	}
	/* prepare our message */
	state.in_queue[state.in_tail].code = code;
	state.in_queue[state.in_tail].tag = tag;
	while (num_args--)
		state.in_queue[state.in_tail].args[arg++] = va_arg(args, u32);

	state.in_tail = (u16)((state.in_tail + 1) & (state.in_size - 1));

	/* send it off */
	poke_intail();
	HW_IPC_PPCCTRL = HW_IPC_PPCCTRL_X1;

	/* success, Starlet is processing it */
	return MINI_OK;
}

static enum MINI_Err miniIPCPost(u32 code, u32 tag, uint num_args, ...) {
	va_list args;
	enum MINI_Err ret;
	if (!initialized)
		return MINI_NOT_INIT;

	if (num_args > 0) {
		va_start(args, num_args);
		ret = MINI_IPCVpost(code, tag, num_args, args);
	}
	else
		ret = MINI_IPCVpost(code, tag, num_args, NULL);

	if (num_args > 0)
		va_end(args);

	return ret;
}

#define IPC_RECV_POLL_US 50
/* 5ms per attempt */
#define IPC_RECV_POLLS_PER_STEP (5000 / IPC_RECV_POLL_US)

/* TODO: IRQs? */
enum MINI_Err MINI_IPCRecv(struct ipc_request_mini *req, uint max_attempts) {
	uint i = 0, polls = 0;
	volatile struct ipc_request_mini *msg;
	if (!initialized)
		return MINI_NOT_INIT;

	while (peek_outtail() == state.out_head) {
		/* poll finely so a quick reply isn't stuck behind a 5ms sleep */
		udelay(IPC_RECV_POLL_US);
		if (++polls < IPC_RECV_POLLS_PER_STEP)
			continue;
		polls = 0;

		/* one "attempt" is still 5ms worth of polling */
		i++;
		if (i > 200 && i % 200 == 0) {
			log_printf(LOG_WARNING, "Starlet might be stuck!  Still waiting on outtail %d == %d\r\n",
				peek_outtail(), state.out_head);
		}
		if (i > 10000) {
			log_puts(LOG_ERROR, "abandoning all hope for receiving this request, "
				"Starlet is locked up; please reboot the system to restore functionality.");
			memset(req, 0, sizeof(struct ipc_request_mini));
			return MINI_TIMEOUT;
		}
		if (i > max_attempts && max_attempts > 1) {
			memset(req, 0, sizeof(struct ipc_request_mini));
			return MINI_TIMEOUT;
		}
	}

	/* we got a message! */
	msg = &state.out_queue[state.out_head];
	req->code = msg->code;
	req->tag = msg->tag;
	for (i = 0; i < 6; i++)
		req->args[i] = msg->args[i];

	/* update our state and hardware state accordingly */
	state.out_head = (u16)((state.out_head + 1) & (state.out_size - 1));
	poke_outhead();

	/* success, read your message */
	return MINI_OK;
}

enum MINI_Err MINI_IPCRecvTagged(struct ipc_request_mini *req, u32 code, u32 tag, uint max_recv_attempts, uint max_attempts) {
	enum MINI_Err error = 0;
	if (!initialized)
		return MINI_NOT_INIT;

	error = MINI_IPCRecv(req, max_recv_attempts);
	if (error)
		return error;
	while (req->code != code || req->tag != tag) {
		log_printf(LOG_ERROR, "Got response with wrong info!  Expecting: code=%d, tag=%d; Received: code=%d, tag=%d\r\n", code, tag, req->code, req->tag);
		error = MINI_TIMEOUT;

		max_attempts--;
		if (max_attempts <= 0)
			break;
		error = MINI_IPCRecv(req, max_recv_attempts);
		if (error)
			break;
	}

	return error;
}


enum MINI_Err MINI_IPCExchange(struct ipc_request_mini *req, u32 code, uint max_recv_attempts, uint max_attempts, uint num_args, ...) {
	va_list args;
	enum MINI_Err error = MINI_OK;

	if (!initialized)
		return MINI_NOT_INIT;

	if (num_args > 0) {
		va_start(args, num_args);

		/* send the message */
		error = MINI_IPCVpost(code, state.cur_tag, num_args, args);
	}
	else
		error = MINI_IPCVpost(code, state.cur_tag, num_args, NULL);

	if (error)
		goto out;

	/* get the reply */
	error = MINI_IPCRecvTagged(req, code, state.cur_tag, max_recv_attempts, max_attempts);
	if (error)
		goto out;

	/* increment our tag */
	state.cur_tag++;

out:
	if (num_args > 0)
		va_end(args);

	return error;
}

void miniSetHooks(void) {
	MINI_ValidInfoHdr = miniValidInfoHdr;
	MINI_Init = miniInit;
	MINI_IPCPost = miniIPCPost;
}
