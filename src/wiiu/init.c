/*
 * NPLL - Wii U Init
 *
 * Copyright (C) 2025 Techflash
 */

#define MODULE "WiiU"

#include <npll/image.h>
#include <npll/types.h>
#include <npll/soc.h>
#include <npll/console.h>
#include <npll/init.h>
#include <npll/timer.h>
#include <npll/utils.h>
#include <npll/drivers.h>
#include <npll/usb.h>
#include <npll/cpu.h>
#include <npll/cache.h>
#include <npll/i2c.h>
#include <npll/latte/ipc.h>
#include <npll/latte/smc.h>
#include <npll/hollywood/gpio.h>
#include <npll/menu.h>
#include <npll/video.h>
#include <npll/log.h>
#include <npll/wiimote.h>

enum wiiuRev H_WiiURev;


static void wiiuDebugChar(const char c) {
	u32 msg;

	msg = LATTE_IPC_CMD_PRINT | ((u32)c << 16);

	/* linux-loader sits on the "legacy" Hollywood IPC block */
	HW_IPC_PPCMSG = msg; /* set our data */
	HW_IPC_PPCCTRL = HW_IPC_PPCCTRL_X1; /* tell Starbuck we're ready */

	/* spin until Starbuck processes our message */
	while (HW_IPC_PPCCTRL & HW_IPC_PPCCTRL_X1);
}

static void wiiuDebugStr(const char *str) {
	while (*str) {
		wiiuDebugChar(*str);
		str++;
	}
}

static __attribute__((noreturn)) void wiiuReboot(void) {
	WM_BluetoothDisconnectAll();
	HW_IPC_PPCMSG = LATTE_IPC_CMD_REBOOT; /* set our data */
	HW_IPC_PPCCTRL = HW_IPC_PPCCTRL_X1; /* tell Starbuck we're ready */

	while (1); /* hang in the hopes that it'll eventually process it */
}

/* TODO: a lot of this should probably be moved into linux-loader so that Linux can do it too */
static void powerOffWiFi(void) {
	u8 value;
	int ret;

	ret = H_WiiUSMCReadRegister(SMC_REG_DEVICE_ENABLE, &value);
	if (ret) {
		log_printf(LOG_ERROR, "WiFi shutdown: SMC read failed: %d\r\n", ret);
		goto disableMode;
	}
	mdelay(100);
	ret = H_WiiUSMCWriteRegister(SMC_REG_DEVICE_ENABLE, (u8)(value & ~SMC_DEVICE_WIFI24));
	if (ret) {
		log_printf(LOG_ERROR, "WiFi shutdown: SMC write failed: %d\r\n", ret);
		goto disableMode;
	}
	mdelay(100);
disableMode:
	HW_GPIO_ENABLE |= GPIO_WIFI_MODE;
	HW_GPIO_OWNER |= GPIO_WIFI_MODE;
	HW_GPIOB_OUT &= ~GPIO_WIFI_MODE;
	HW_GPIO_OUT &= ~GPIO_WIFI_MODE;
	HW_GPIOB_DIR |= GPIO_WIFI_MODE;
	HW_GPIO_DIR |= GPIO_WIFI_MODE;
}

static __attribute__((noreturn)) void wiiuShutdown(void) {
	WM_BluetoothDisconnectAll();
	powerOffWiFi();
	USBHID_PowerOffDRC();
	USB_Shutdown();
	/* put DRH into standby */
	HW_GPIO_ENABLE |= GPIO_DWIFI_MODE;
	HW_GPIOB_OUT &= ~GPIO_DWIFI_MODE;
	HW_GPIO_OUT &= ~GPIO_DWIFI_MODE;
	HW_GPIOB_DIR |= GPIO_DWIFI_MODE;
	HW_GPIO_DIR |= GPIO_DWIFI_MODE;
	HW_GPIO_OWNER |= GPIO_DWIFI_MODE;
	mdelay(100);
	/* send final reset command */
	H_WiiUSMCSendCmd(SMC_CMD_RESET_WIFI5);
	mdelay(155);
	HW_IPC_PPCMSG = LATTE_IPC_CMD_POWEROFF; /* set our data */
	HW_IPC_PPCCTRL = HW_IPC_PPCCTRL_X1; /* tell Starbuck we're ready */

	while (1); /* hang in the hopes that it'll eventually process it */
}

static __attribute__((noreturn)) void wiiuPanic(const char *str) {
	(void)str;

	wiiuDebugStr("PANIC: ");
	wiiuDebugStr(str);

	mdelay(10000);

	wiiuReboot();
}

static void wiiuEject(void) {
	H_WiiUSMCSendCmd(SMC_CMD_ODD_EJECT);
}

static struct platOps wiiuPlatOps = {
	.panic = wiiuPanic,
	.debugWriteChar = wiiuDebugChar,
	.debugWriteStr = wiiuDebugStr,
	.reboot = wiiuReboot,
	.shutdown = wiiuShutdown,
	.exit = NULL,
	.ejectDisc = wiiuEject
};

void __attribute__((noreturn)) H_InitWiiU(void) {
	u32 batl, batu, hid4;

	wiiuDebugStr("Hello from NPLL in H_InitWiiU\n");

	/* We'd better have AHBPROT... */
	if (HW_AHBPROT != 0xffffffff) {
		/*
		 * Uh oh.  This doesn't bode well.
		 * Unlikely, but depending on the config,
		 * we *might* just be able to set it and pray.
		 * Might as well try...
		 */
		HW_AHBPROT = 0xffffffff;
		if (HW_AHBPROT != 0xffffffff)
			wiiuPanic("Can't turn on AHBPROT, cannot continue."); /* well crap */
	}

	/* we have AHBPROT, safe to continue */

	/* set up SRAM access */
	HW_SRNPROT |= SRNPROT_AHPEN;

	/* set plat ops */
	H_PlatOps = &wiiuPlatOps;

	/*
	 * Map lower MEM2
	 */

	/* BPRN = MEM2_PHYS_BASE, WIMG=0000, PP=RW */
	batl = MEM2_PHYS_BASE | 2;

	/* BEPI = MEM2_CACHED_BASE, BL=256MB, Vs=1, Vp=1 */
	batu = MEM2_CACHED_BASE | 0x1fff;

	setbat(2, SETBAT_TYPE_BOTH, batu, batl);

	/* BPRN = MEM2_PHYS_BASE, WIMG=0101, PP=RW */
	batl = MEM2_PHYS_BASE | 0x2a;

	/* BEPI = MEM2_UNCACHED_BASE, BL=256MB, Vs=1, Vp=1 */
	batu = MEM2_UNCACHED_BASE | 0x1fff;

	setbat(3, SETBAT_TYPE_BOTH, batu, batl);


	/*
	 * Set up HID4 to set SBE so we can access more BATs
	 */
	hid4 = mfspr(HID4);
	hid4 |= HID4_SBE;
	mtspr(HID4, hid4);

	/* immediately zero out the other BATs */
	batl = 0x00000000;
	batu = 0x00000000;

	setbat(4, SETBAT_TYPE_BOTH, batu, batl);
	setbat(5, SETBAT_TYPE_BOTH, batu, batl);
	setbat(6, SETBAT_TYPE_BOTH, batu, batl);
	setbat(7, SETBAT_TYPE_BOTH, batu, batl);

	/*
	 * map higher portions of MEM2
	 */
	/* BPRN = second 256MB of MEM2, WIMG=0000, PP=RW */
	batl = (MEM2_PHYS_BASE + 0x10000000) | 2;

	/* BEPI = second 256MB of cached MEM2, BL=256MB, Vs=1, Vp=1 */
	batu = (MEM2_CACHED_BASE + 0x10000000) | 0x1fff;

	setbat(4, SETBAT_TYPE_BOTH, batu, batl);

	/* BPRN = second 256MB of MEM2, WIMG=0101, PP=RW */
	batl = (MEM2_PHYS_BASE + 0x10000000) | 0x2a;

	/* BEPI = second 256MB of uncached MEM2, BL=256MB, Vs=1, Vp=1 */
	batu = (MEM2_UNCACHED_BASE + 0x10000000) | 0x1fff;

	setbat(5, SETBAT_TYPE_BOTH, batu, batl);
	/*
	 * we can't map anything later due to intersecting w/ uncached MEM1+MMIO
	 * so this only gives us the first 512MB of MEM2.... that's still plenty
	 * though.
	 */


	/* we want to load Wii U drivers */
	D_DriverMask = DRIVER_ALLOW_WIIU;

	/* kick off the real init */
	wiiuDebugStr("About to enter I_InitCommon\n");
	I_InitCommon();

	wiiuPanic("I_InitCommon should not return");
	__builtin_unreachable();
}

IMAGE_ENTRY(H_InitWiiU, NULL);
