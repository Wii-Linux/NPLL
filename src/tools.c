/*
 * NPLL - Tools Menu
 *
 * Copyright (C) 2026 Techflash
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <npll/console.h>
#include <npll/hollywood/otp.h>
#include <npll/hollywood/seeprom.h>
#include <npll/memtrain.h>
#include <npll/menu.h>

#define VIEW_BUF_SIZE 6144

struct tbuf {
	char *buf;
	size_t len;
};

static void tbNew(struct tbuf *t) {
	t->buf = malloc(VIEW_BUF_SIZE);
	assert(t->buf);
	t->buf[0] = '\0';
	t->len = 0;
}

static void tbPrintf(struct tbuf *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void tbPrintf(struct tbuf *t, const char *fmt, ...) {
	va_list ap;
	int n;

	if (t->len >= VIEW_BUF_SIZE - 1)
		return;
	va_start(ap, fmt);
	n = vsnprintf(t->buf + t->len, VIEW_BUF_SIZE - t->len, fmt, ap);
	va_end(ap);
	if (n > 0) {
		t->len += (size_t)n;
		if (t->len > VIEW_BUF_SIZE - 1)
			t->len = VIEW_BUF_SIZE - 1;
	}
}

/* "Name: aabbcc...\r\n" */
static void tbHex(struct tbuf *t, const char *name, const void *data, size_t len) {
	const u8 *p = data;
	size_t i;

	tbPrintf(t, "%s: ", name);
	for (i = 0; i < len; i++)
		tbPrintf(t, "%02x", p[i]);

	tbPrintf(t, "\r\n");
}

#define HEX32(t, name, field) tbPrintf(t, "%s: %08x\r\n", name, (field))
#define HEX16(t, name, field) tbPrintf(t, "%s: %04x\r\n", name, (field))
#define HEXN(t, name, field)  tbHex(t, name, &(field), sizeof(field))

static void tbRaw(struct tbuf *t, const void *data, size_t len) {
	const u8 *p = data;
	size_t i, j;

	for (i = 0; i < len; i += 16) {
		tbPrintf(t, "%04x:", (uint)i);
		for (j = i; j < i + 16 && j < len; j++)
			tbPrintf(t, " %02x", p[j]);

		tbPrintf(t, "\r\n");
	}
}

/*
 * OTP
 */

static size_t otpSize(void) {
	return H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U ? sizeof(struct WiiUOTP) : sizeof(struct WiiOTP);
}

static void otpDecodeWii(struct tbuf *t, const struct WiiOTP *o) {
	HEXN(t, "Boot1 SHA-1", o->boot1Hash);
	HEXN(t, "Common key", o->commonKey);
	HEX32(t, "NG ID", o->ngID);
	HEXN(t, "NG private key", o->ngPrivateKey);
	HEXN(t, "NAND HMAC", o->nandHMAC);
	HEXN(t, "NAND key", o->nandKey);
	HEXN(t, "PRNG key", o->prngKey);
	HEXN(t, "Unknown", o->unk);
}

static void otpDecodeWiiU(struct tbuf *t, const struct WiiUOTP *o) {
	otpDecodeWii(t, &o->bank0);

	tbPrintf(t, "\r\n-- Bank 1 --\r\n");
	HEX32(t, "Boot0 config", o->bank1.boot0Config);
	HEX32(t, "IO strength config", o->bank1.iostrengthConfig);
	HEX32(t, "EEPROM clock length", o->bank1.eepromClkLen);
	HEX32(t, "Signature type", o->bank1.signatureType);
	HEXN(t, "Starbuck ancast key", o->bank1.starbuckAncastKey);
	HEXN(t, "EEPROM key", o->bank1.eepromKey);
	HEXN(t, "vWii common key", o->bank1.vWiiCommonkey);
	HEXN(t, "Wii U common key", o->bank1.wiiUCommonKey);

	tbPrintf(t, "\r\n-- Bank 2 --\r\n");
	HEXN(t, "SSL RSA key enc. key", o->bank2.sslRSAKeyEncryptionKey);
	HEXN(t, "IVS key", o->bank2.ivsKey);
	HEXN(t, "Wii media title key", o->bank2.wiiMediaTitleKey);
	HEXN(t, "XOR key", o->bank2.xorKey);
	HEXN(t, "Wii U backup key", o->bank2.wiiUBackupKey);
	HEXN(t, "SLC NAND key", o->bank2.slcNANDKey);

	tbPrintf(t, "\r\n-- Bank 3 --\r\n");
	HEXN(t, "MLC NAND key", o->bank3.mlcNANDKey);
	HEXN(t, "SHDD key", o->bank3.shddKey);
	HEXN(t, "DRH WLAN key", o->bank3.drhWLANKey);
	HEXN(t, "SLC NAND HMAC key", o->bank3.slcNANDHMACKey);

	tbPrintf(t, "\r\n-- Bank 4 --\r\n");
	HEX32(t, "Wii U device ID", o->bank4.wiiUDeviceID);
	HEXN(t, "Device private key", o->bank4.wiiUDevicePrivateKey);
	HEXN(t, "Unique cert private key", o->bank4.wiiUDeviceUniqueCertPrivateKey);
	HEXN(t, "RNG seed", o->bank4.rngSeed);

	tbPrintf(t, "\r\n-- Bank 5 --\r\n");
	HEX32(t, "Unique cert MS ID", o->bank5.uniqueCertMSID);
	HEX32(t, "Unique cert CA ID", o->bank5.uniqueCertCAID);
	HEX32(t, "Unique cert MS date", o->bank5.uniqueCertMSDate);
	HEXN(t, "Unique cert sig", o->bank5.uniqueCertSig);
	HEXN(t, "Diag ancast key", o->bank5.wiiUDiagAncastKey);

	tbPrintf(t, "\r\n-- Bank 6 --\r\n");
	HEX32(t, "Device auth MS ID", o->bank6.deviceAuthMSID);
	HEX32(t, "Device auth CA ID", o->bank6.deviceAuthCAID);
	HEX32(t, "Device auth MS date", o->bank6.deviceAuthMSDate);
	HEXN(t, "Device auth sig", o->bank6.deviceAuthSig);
	HEXN(t, "vWii Korean key", o->bank6.vWiiKoreanKey);
	HEXN(t, "Device auth common key", o->bank6.deviceAuthCommonKey);

	tbPrintf(t, "\r\n-- Bank 7 --\r\n");
	HEXN(t, "Boot1 key", o->bank7.boot1Key);
	HEX32(t, "Latte wafer position", o->bank7.latteWaferPos);
	HEX32(t, "Latte revision", o->bank7.latteRev);
	tbPrintf(t, "Latte ID: %.8s\r\n", o->bank7.latteID);
	HEX32(t, "Debug type", o->bank7.debugType);
}

static void otpDecodedInit(struct menu *m) {
	struct tbuf t;

	tbNew(&t);
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
		otpDecodeWiiU(&t, &H_OTPContents.wiiu);
	else
		otpDecodeWii(&t, &H_OTPContents.wii);

	m->content = t.buf;
}

static void otpRawInit(struct menu *m) {
	struct tbuf t;

	tbNew(&t);
	tbRaw(&t, &H_OTPContents, otpSize());
	m->content = t.buf;
}

/*
 * SEEPROM
 */

static size_t eepSize(void) {
	return (H_ConsoleInfo.soc == SOC_TYPE_LATTE ? EEP_WORDS_LT : EEP_WORDS_HW) * 2;
}

static void eepDecodeWii(struct tbuf *t, const struct WiiEEP *e) {
	uint i;

	HEX32(t, "MS ID", e->msID);
	HEX32(t, "CA ID", e->caID);
	HEX32(t, "NG key ID", e->ngKeyID);
	HEXN(t, "NG signature", e->ngSig);
	for (i = 0; i < 2; i++) {
		tbPrintf(t, "Boot2 counter %u: version %u, update tag %08x, checksum %04x\r\n", i,
			e->boot2Counters[i].boot2version, e->boot2Counters[i].updateTag,
			e->boot2Counters[i].checksum);
	}
	for (i = 0; i < 3; i++) {
		tbPrintf(t, "NAND counter %u: generation %08x, checksum %04x\r\n", i,
			e->nandCounters[i].nandGen, e->nandCounters[i].checksum);
	}
	HEXN(t, "Korean key", e->koreanKey);
	HEXN(t, "PRNG seed", e->prngSeed);
}

static void eepDecodeWiiU(struct tbuf *t, const struct WiiUEEP *e) {
	tbPrintf(t, "-- Identity --\r\n");
	HEXN(t, "RNG seed", e->rngSeed);
	HEX32(t, "Espresso PPC PVR", e->espressoPackageInfo.ppcPVR);
	HEXN(t, "Espresso package ID", e->espressoPackageInfo.espressoPackageID);
	tbPrintf(t, "Latte wafer: X %u, Y %u\r\n", e->lattePackageInfo.latteWaferX, e->lattePackageInfo.latteWaferY);
	tbPrintf(t, "Latte package ID: %.8s\r\n", e->lattePackageInfo.lattePackageID);

	tbPrintf(t, "\r\n-- Board config --\r\n");
	HEX32(t, "CRC", e->boardConfig.crc);
	tbPrintf(t, "Size: %u, version: %u\r\n", e->boardConfig.size, e->boardConfig.version);
	HEX16(t, "Author", e->boardConfig.author);
	HEX16(t, "Board type", e->boardConfig.boardType);
	HEX16(t, "Board revision", e->boardConfig.boardRevision);
	HEX16(t, "Boot source", e->boardConfig.bootSource);
	tbPrintf(t, "DDR3: %u MiB, speed %04x, vendor %04x\r\n", e->boardConfig.ddr3Size,
		e->boardConfig.ddr3Speed, e->boardConfig.ddr3Vendor);
	tbPrintf(t, "PPC clock mult: %04x, IOP clock mult: %04x\r\n",
		e->boardConfig.ppcClockMultiplier, e->boardConfig.iopClockMultiplier);
	HEX16(t, "Video 1080p", e->boardConfig.video1080p);
	HEX16(t, "MOV passive reset", e->boardConfig.movPassiveReset);
	HEX16(t, "System PLL speed", e->boardConfig.sysPllSpeed);
	HEX16(t, "SATA device", e->boardConfig.sataDevice);
	HEX16(t, "Console type", e->boardConfig.consoleType);
	HEX32(t, "Device presence", e->boardConfig.devicePresence);

	tbPrintf(t, "\r\n-- Keys / seeds --\r\n");
	HEXN(t, "Drive key", e->driveKey);
	HEXN(t, "Factory key", e->factoryKey);
	HEXN(t, "SHDD seed", e->shddSeed);
	HEXN(t, "IVS seed", e->ivsSeed);
	HEX16(t, "Drive config", e->driveConfig);
	HEX16(t, "IVS config", e->ivsConfig);
	HEX16(t, "SHDD config", e->shddConfig);

	tbPrintf(t, "\r\n-- Versions --\r\n");
	HEX16(t, "Diag drive key wrapped", e->diagDriveKeyWrappedFlag);
	HEX16(t, "Diag boot1 version", e->diagBoot1Version);
	HEX16(t, "Installed content version", e->installedContentVersion);
	HEX16(t, "Installed finalizer version", e->installedFinalizerVersion);
	HEX16(t, "New content version", e->newContentVersion);
	HEX16(t, "New finalizer version", e->newFinalizerVersion);

	tbPrintf(t, "\r\n-- System product info --\r\n");
	HEX32(t, "Product area", e->sysProdInfo.productArea);
	HEX16(t, "EEPROM version", e->sysProdInfo.eepromVersion);
	HEX32(t, "Game region", e->sysProdInfo.gameRegion);
	HEX32(t, "NTSC/PAL", e->sysProdInfo.ntscPAL);
	HEXN(t, "WiFi 5GHz country code", e->sysProdInfo.wiFi5GHzCountryCode);
	tbPrintf(t, "Code ID: %.8s\r\n", e->sysProdInfo.codeID);
	tbPrintf(t, "Serial ID: %.12s\r\n", e->sysProdInfo.serialID);
	tbPrintf(t, "Model number: %.16s\r\n", e->sysProdInfo.modelNumber);

	tbPrintf(t, "\r\n-- CPU board log --\r\n");
	HEX16(t, "Version", e->cpuBoardLog.version);
	HEX16(t, "ID", e->cpuBoardLog.id);
	HEX32(t, "NG code", e->cpuBoardLog.NGCode);
	HEX32(t, "Date", e->cpuBoardLog.date);
	HEX16(t, "Time", e->cpuBoardLog.time);
	HEX32(t, "CRC32", e->cpuBoardLog.crc32);

	tbPrintf(t, "\r\n-- DCR/MCR --\r\n");
	HEX16(t, "MCR magic", e->dcrMcr.mcrMagic);
	HEX16(t, "MCR group", e->dcrMcr.mcrGroup);
	HEX16(t, "MCR diag", e->dcrMcr.mcrDiag);
	HEX16(t, "MCR flags", e->dcrMcr.mcrFlags);
	HEX32(t, "DCR status", e->dcrMcr.dcrStatus);
	HEX32(t, "DCR disk ID", e->dcrMcr.dcrDiskID);
	HEX16(t, "DCR magic", e->dcrMcr.dcrMagic);
	HEX16(t, "DCR file index", e->dcrMcr.dcrFileIndex);
	HEX16(t, "DCR state", e->dcrMcr.dcrState);
	tbPrintf(t, "DCR name: %.8s\r\n", e->dcrMcr.dcrName);
	HEX16(t, "CRC", e->dcrMcr.crc);

	tbPrintf(t, "\r\n-- Other --\r\n");
	HEXN(t, "Diag result", e->diagResult);
	HEX16(t, "Diag SDIO IO strength", e->diagSDIOIOStrengthFlag);
	tbPrintf(t, "MLC size: %u, crush log: %u\r\n", e->otherInfo.mlcSize, e->otherInfo.crushLog);

	tbPrintf(t, "\r\n-- Boot params (AES-128-ECB encrypted, shown raw) --\r\n");
	HEXN(t, "Boot params", e->bootParams);
	HEXN(t, "Unknown", e->unknown);
}

static void eepDecodedInit(struct menu *m) {
	struct tbuf t;

	tbNew(&t);
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U)
		eepDecodeWiiU(&t, &H_SEEPROMContents.wiiu);
	else
		eepDecodeWii(&t, &H_SEEPROMContents.wii);
	m->content = t.buf;
}

static void eepRawInit(struct menu *m) {
	struct tbuf t;

	tbNew(&t);
	tbRaw(&t, &H_SEEPROMContents, eepSize());
	m->content = t.buf;
}

static void viewCleanup(struct menu *m) {
	free(m->content);
	m->content = NULL;
}

static struct menuEntry viewBackEntry = { .name = "Back", .selected = UI_UpLevel };
static struct menuEntry *viewEntries[] = { &viewBackEntry };

#define VIEW_MENU(var, title, initfn) \
	static struct menu var = { \
		.header = title, \
		.footer = FOOTER_CONTROLS, \
		.entries = viewEntries, \
		.numEntries = 1, \
		.entryCapacity = 1, \
		.init = initfn, \
		.cleanup = viewCleanup, \
	}

VIEW_MENU(otpDecodedMenu, "NPLL - OTP (Decoded)", otpDecodedInit);
VIEW_MENU(otpRawMenu, "NPLL - OTP (Raw Hex)", otpRawInit);
VIEW_MENU(eepDecodedMenu, "NPLL - SEEPROM (Decoded)", eepDecodedInit);
VIEW_MENU(eepRawMenu, "NPLL - SEEPROM (Raw Hex)", eepRawInit);

static struct menuEntry otpDecodedEntry = { .name = "Decoded view", .selected = UI_SwitchCB, .data = { (uintptr_t)&otpDecodedMenu } };
static struct menuEntry otpRawEntry = { .name = "Raw hex view", .selected = UI_SwitchCB, .data = { (uintptr_t)&otpRawMenu } };
static struct menuEntry eepDecodedEntry = { .name = "Decoded view", .selected = UI_SwitchCB, .data = { (uintptr_t)&eepDecodedMenu } };
static struct menuEntry eepRawEntry = { .name = "Raw hex view", .selected = UI_SwitchCB, .data = { (uintptr_t)&eepRawMenu } };

static struct menuEntry *otpEntries[] = { &viewBackEntry, &otpDecodedEntry, &otpRawEntry };
static struct menuEntry *eepEntries[] = { &viewBackEntry, &eepDecodedEntry, &eepRawEntry };

static struct menu otpMenu = {
	.header = "NPLL - OTP Viewer",
	.footer = FOOTER_CONTROLS,
	.entries = otpEntries,
	.numEntries = 3,
	.entryCapacity = 3,
};

static struct menu eepMenu = {
	.header = "NPLL - SEEPROM Viewer",
	.footer = FOOTER_CONTROLS,
	.entries = eepEntries,
	.numEntries = 3,
	.entryCapacity = 3,
};

static struct menuEntry toolsMemTrainEntry = { .name = "MEM1 Suspend Training", .selected = UI_SwitchCB };
static struct menuEntry toolsOTPEntry = { .name = "OTP Viewer", .selected = UI_SwitchCB, .data = { (uintptr_t)&otpMenu } };
static struct menuEntry toolsEEPEntry = { .name = "SEEPROM Viewer", .selected = UI_SwitchCB, .data = { (uintptr_t)&eepMenu } };

static struct menuEntry *toolsEntries[4] = { &viewBackEntry };

static void toolsInit(struct menu *m) {
	uint n = 1;

	/* needs Hollywood/Bollywood power management and our MINI */
	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII && H_ConsoleInfo.physConsole == CONSOLE_TYPE_WII) {
		toolsMemTrainEntry.data[0] = (uintptr_t)H_MemTrainMenu;
		toolsEntries[n++] = &toolsMemTrainEntry;
	}

	if (H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII || H_ConsoleInfo.hwCfg == CONSOLE_TYPE_WII_U) {
		toolsEntries[n++] = &toolsOTPEntry;
		toolsEntries[n++] = &toolsEEPEntry;
	}

	m->numEntries = n;
}

struct menu UI_ToolsMenu = {
	.header = "NPLL - Tools",
	.footer = FOOTER_CONTROLS,
	.entries = toolsEntries,
	.numEntries = 1,
	.entryCapacity = sizeof(toolsEntries) / sizeof(toolsEntries[0]),
	.init = toolsInit,
};
