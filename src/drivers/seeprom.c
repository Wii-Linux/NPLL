/*
 * NPLL - Drivers - Hollywood/Latte Hardware - Atmel 93C56/93C66 SPI EEPROM
 *
 * Copyright (C) 2026 Techflash
 *
 * Vaguely based on MINI's SEEPROM code:
 * Copyright (C) 2008, 2009	Sven Peter <svenpeter@gmail.com>
 *
 * Based on the datasheet:
 * https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/doc0172Z.pdf
 */

#include <assert.h>
#include <npll/console.h>
#include <npll/drivers.h>
#include <npll/hollywood/gpio.h>
#include <npll/hollywood/seeprom.h>
#include <npll/resident.h>
#include <npll/timer.h>
#include <npll/types.h>

REGISTER_DRIVER(eepDrv);
RESIDENT struct seeprom H_SEEPROMContents;
#define eepDelay() udelay(5)

/*
 * These EEPROMs use SPI somewhat unusually, where the host clocks out:
 * - Start bit
 * - Command (2 bits)
 * - Address (8 bits)
 * - Optional: Data (8 bits)
 * ... on MOSI, whilst the EEPROM returns nothing useful on MISO.
 *
 * And then on the next clocks, the EEPROM may return some data on MISO.
 */

/* bits */
/* start + opcode + addr */
#define EEP_STD_TX_LEN   11
/* data */
#define EEP_READ_RX_LEN  16
/* start + opcode + addr + data */
#define EEP_WRITE_TX_LEN 27

#define EEP_START BIT(10)
#define EEP_OPCODE_SHIFT 8
#define EEP_EXT_OP_SHIFT 6
#define EEP_ADDR_SHIFT 0

#define EEP_MK_OP(x) (EEP_START | ((x) << EEP_OPCODE_SHIFT))
#define EEP_MK_EXT_OP(x) (EEP_OP_EXT | ((x) << EEP_EXT_OP_SHIFT))

/* main opcodes */
#define EEP_OP_EXT   EEP_MK_OP(0b00)
#define EEP_OP_WRITE EEP_MK_OP(0b01)
#define EEP_OP_READ  EEP_MK_OP(0b10)
#define EEP_OP_ERASE EEP_MK_OP(0b11)

/* extended opcodes */
#define EEP_OP_EWDS  EEP_MK_EXT_OP(0b00)
#define EEP_OP_WRAL  EEP_MK_EXT_OP(0b01)
#define EEP_OP_ERAL  EEP_MK_EXT_OP(0b10)
#define EEP_OP_EWEN  EEP_MK_EXT_OP(0b11)

#define eepDelay() udelay(5)

static void eepSPIWrite(u32 val, uint numBits) {
	assert(numBits <= 32);
	while (numBits--) {
		if (val & BIT(numBits))
			HW_GPIOB_OUT |= GPIO_EEP_MOSI;
		else
			HW_GPIOB_OUT &= ~GPIO_EEP_MOSI;

		eepDelay();
		HW_GPIOB_OUT |= GPIO_EEP_CLK;
		eepDelay();
		HW_GPIOB_OUT &= ~GPIO_EEP_CLK;
		eepDelay();
	}
}

static u16 eepSPIRead(uint numBits) {
	u16 ret = 0;
	assert(numBits <= 16);

	while (numBits--) {
		ret <<= 1;
		HW_GPIOB_OUT |= GPIO_EEP_CLK;
		eepDelay();
		HW_GPIOB_OUT &= ~GPIO_EEP_CLK;
		eepDelay();
		ret |= !!(HW_GPIOB_IN & GPIO_EEP_MISO);
	}

	return ret;
}

static u16 eepReadWord(u8 offset) {
	u16 ret;

	HW_GPIOB_OUT |= GPIO_EEP_CS;
	eepSPIWrite(EEP_OP_READ | offset, EEP_STD_TX_LEN);
	ret = eepSPIRead(EEP_READ_RX_LEN);
	HW_GPIOB_OUT &= ~GPIO_EEP_CS;
	eepDelay();

	return ret;
}

static void eepRead(u16 *buf, u8 offset, uint numWords) {
	assert(buf);
	assert(((uint)offset + numWords) <= EEP_WORDS_LT);

	HW_GPIOB_OUT &= ~(GPIO_EEP_CLK | GPIO_EEP_CS);
	eepDelay();

	while (numWords--)
		*buf++ = eepReadWord(offset++);
}

static void eepInit(void) {
	uint numWords = H_ConsoleInfo.soc == SOC_TYPE_LATTE ?
		EEP_WORDS_LT : EEP_WORDS_HW;

	eepRead((u16 *)&H_SEEPROMContents, 0, numWords);
	H_SetVarEv(VAREV_SEEPROM_CONSOLETYPE);
	eepDrv.state = DRIVER_STATE_READY;
}

REGISTER_DRIVER(eepDrv) = {
	.name = "Atmel 93C56/93C66 SPI EEPROM",
	.mask = DRIVER_ALLOW_WII | DRIVER_ALLOW_WIIU,
	.state = DRIVER_STATE_NOT_READY,
	.type = DRIVER_TYPE_OTHER,
	.image = IMG_eep
};

IMAGE_ENTRY(eepInit, NULL);
