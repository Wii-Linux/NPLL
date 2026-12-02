/*
 * NPLL - Flipper/Hollywood Hardware - Drive Interface
 *
 * Copyright (C) 2025-2026 Techflash
 *
 * Drive date checking / DVD-support logic based on: https://github.com/Aeplet/DiscDriveDateChecker
 *
 * DVD device codes from:
 *   - https://github.com/koopthekoopa/wii-ipl/blob/f4c09f4001c5a0b9af734ad1e3f80a54c5e5723c/libs/RVL_SDK/src/os/OS.c#L197
 *   - https://github.com/emukidid/swiss-gc/blob/a6d22a02fe833719994cc1e41eeb426e4d01615a/cube/swiss/source/gui/info.c#L123
 *   - https://github.com/emukidid/swiss-gc/blob/a6d22a02fe833719994cc1e41eeb426e4d01615a/cube/swiss/source/devices/dvd/deviceHandler-DVD.c#L544
 *   - https://github.com/RedBeesRGD/spout/blob/main/include/console_info.h#L103
 *   - My own testing
 */

#ifndef _FLIPPER_DI_H
#define _FLIPPER_DI_H

#include <npll/types.h>

/* Wii drive dates to drivechip names */
#define DMS_D2A_DATE 0x20060526
#define D2B_DATE     0x20060907
#define D2C_D2E_DATE 0x20070213
#define D3_DATE      0x20080714
#define D4v1_DATE    0x20081218
#define D4v2_DATE_1  0x20091121
#define D4v2_DATE_2  0x20101207
#define MINI_DATE    0x20120629
#define WIIU_DATE_1  0x20110628
#define WIIU_DATE_2  0x20120712

struct diInquiryResponse {
	u16 rev;
	u16 devCode;
	u32 date; /* e.g. 0x20080714 */
	u32 pad[6];
} __attribute__((packed));
extern struct diInquiryResponse H_DIInquiryResp;

/* Swiss calls this an "NROM Reader".  This is in my retail GameCube. */
#define DVD_DEVCODE_RETAIL_GC       0x0000
/*
 * Swiss calls a console with this drive "DOT-001", and calls the drive
 * "NR Reader".
 * RVL_SDK doesn't handle this device code.
 */
#define DVD_DEVCODE_NR_RD           0x0001
/*
 * Swiss calls this "RVL-ROM Reader".
 * This is in my retail Wiis.
 * RVL_SDK treats this as retail.
 */
#define DVD_DEVCODE_RETAIL_WII      0x0002
/*
 * Swiss calls this "RVL-R Reader", probably the drive for RVT-Rs.
 * RVL_SDK treats this as retail.
 */
#define DVD_DEVCODE_RVT_R           0x0003
#define DVD_DEVCODE_DDH             0x0100
/*
 * Swiss differentiates them via DolphinOS development console bit in lowmem...
 * that comes from the IPL, not hardware... is there some way to tell the
 * difference hardware-wise?
 *
 * Swiss also calls the drive itself (any that has this device code) an
 * "NPDP Reader".
 */
#define DVD_DEVCODE_GBOX            0x0200
#define DVD_DEVCODE_NPDP_RD         0x0200
#define DVD_DEVCODE_GDEV            0x0201
#define DVD_DEVCODE_NDEV            0x0202
/*
 * Swiss calls this "RVL-H Reader", probably the drive for RVT-Hs.
 * Interestingly RVL_SDK treats this as retail despite RVT-H nominally being a
 * development console (128MiB MEM2).
 */
#define DVD_DEVCODE_RVT_H           0x0203
/* RVL_SDK directly treats this as RVA */
#define DVD_DEVCODE_RVA             0x0300

#endif /* _FLIPPER_DI_H */
