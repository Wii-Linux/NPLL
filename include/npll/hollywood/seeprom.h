/*
 * NPLL - Hollywood/Latte Hardware - Atmel 93C56/93C66 SPI EEPROM
 *
 * Copyright (C) 2026 Techflash
 *
 * Data structures based on:
 * - https://wiibrew.org/wiki/Hardware/SEEPROM
 * - https://wiiubrew.org/wiki/Hardware/EEPROM
 */

#ifndef _HOLLYWOOD_SEEPROM_H
#define _HOLLYWOOD_SEEPROM_H

#include <npll/types.h>
#define EEP_WORDS_HW 128
#define EEP_WORDS_LT 256

struct WiiEEP {
	u32 msID;
	u32 caID;
	u32 ngKeyID;
	u8 ngSig[60];
	struct {
		union {
			struct {
				u8 boot2version;
				u8 unknown1;
				u8 unknown2;
				u8 pad;
				u32 updateTag;
			} __attribute__((packed));
			u16 data[4];
		};
		u16 checksum;
	} boot2Counters[2];
	struct {
		union {
			u32 nandGen;
			u16 data[2];
		} __attribute__((packed));
		u16 checksum;
	} nandCounters[3];
	u8 pad0[6];
	u8 koreanKey[16];
	u8 pad1[116];
	u16 prngSeed[2];
	u8 pad2[4];
} __attribute__((packed));

#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_WUP       0x0001
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_CAT_R     0x0002
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_CAT_DEV   0x0003
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_EV        0x0004
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_PROMO     0x0005
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_ORCHE_X   0x0006
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_WUIH      0x0007
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_WUIH_DEV  0x0008
#define EEP_WIIU_BOARDCONFIG_CONSOLETYPE_CDEV_WUIH 0x0009
struct WiiUEEP {
	u8 reserved1[0x12];
	u8 rngSeed[8];
	u8 resereved2[6];
	struct {
		u32 ppcPVR;
		u8 espressoPackageID[6];
		u8 unk[2];
	} __attribute__((packed)) espressoPackageInfo;
	struct {
		u16 latteWaferX;
		u16 latteWaferY;
		char lattePackageID[8];
	} __attribute__((packed)) lattePackageInfo;
	struct {
		u32 crc;
		u16 size;
		u16 version;
		u16 author;
		u16 boardType;
		u16 boardRevision;
		u16 bootSource;
		/* MiB */
		u16 ddr3Size;
		u16 ddr3Speed;
		u16 ppcClockMultiplier;
		u16 iopClockMultiplier;
		u16 video1080p;
		u16 ddr3Vendor;
		u16 movPassiveReset;
		u16 sysPllSpeed;
		u16 sataDevice;
		u16 consoleType;
		u32 devicePresence;
		u8 reserved[0x20];
	} __attribute__((packed)) boardConfig;
	u8 driveKey[16];
	u8 factoryKey[16];
	u8 shddSeed[16];
	u8 ivsSeed[16];
	u16 driveConfig;
	u16 ivsConfig;
	u16 shddConfig;
	u8 reserved3[0x6a];
	u16 diagDriveKeyWrappedFlag;
	u16 diagBoot1Version;
	u16 installedContentVersion;
	u16 installedFinalizerVersion;
	u16 newContentVersion;
	u16 newFinalizerVersion;
	u8 reserved4[4];
	struct {
		u32 productArea;
		u16 eepromVersion;
		u16 reserved;
		u32 gameRegion;
		u32 reserved2;
		u32 ntscPAL;
		u8 wiFi5GHzCountryCode[3];
		u8 wiFi5GHzCountryCodeRev;
		u8 codeID[8];
		u8 serialID[12];
		u32 reserved3;
		u8 modelNumber[16];
	} __attribute__((packed)) sysProdInfo;
	struct {
		u16 version;
		u16 id;
		u32 NGCode;
		u32 date;
		u16 time;
		u32 crc32;
	} __attribute__((packed)) cpuBoardLog;
	struct {
		u16 mcrMagic;
		u16 mcrGroup;
		u16 mcrDiag;
		u16 mcrFlags;
		u32 dcrStatus;
		u32 dcrDiskID;
		u16 dcrMagic;
		u16 dcrFileIndex;
		u16 dcrState;
		u8 dcrName[8];
		u16 crc;
	} __attribute__((packed)) dcrMcr;
	u16 diagResult[4];
	u16 reserved5;
	u16 diagSDIOIOStrengthFlag;
	struct {
		u8 mlcSize;
		u8 crushLog;
	} __attribute__((packed)) otherInfo;
	/* AES-128-ECB ebcrypted with EEPROM key */
	struct {
		struct {
			u16 bootConfig0;
			u16 bootConfig1;
			u32 nandConfig;
			u32 nandBank;
			u32 crc;
		} __attribute__((packed)) boot0Config;
		struct {
			u16 version;
			u16 sector;
			u8 reserved[8];
			u32 crc;
		} __attribute__((packed)) boot1VersionBlock[2];
	} __attribute__((packed)) bootParams;
	u8 unknown[16];
} __attribute__((packed));

struct seeprom {
	union {
		struct WiiEEP wii;
		struct WiiUEEP wiiu;
		u16 u16[EEP_WORDS_LT];
	};
} __attribute__((packed));
extern struct seeprom H_SEEPROMContents;

#endif /* _HOLLYWOOD_SEEPROM_H */
