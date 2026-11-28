/*
 * NPLL - Flipper/Hollywood/Latte Hardware - EXI
 *
 * Copyright (C) 2025-2026 Techflash
 *
 * Derived in part from the Linux spi-exi driver:
 * Copyright (C) 2025-2026 Techflash
 */

#ifndef _FLIPPER_EXI_H
#define _FLIPPER_EXI_H

#include <npll/types.h>

/*
 * Hardware register values, masks, and shifts
 */
#define EXI_CSR_EXIINTMASK   BIT(0)
#define EXI_CSR_EXIINT       BIT(1)
#define EXI_CSR_TCINTMASK    BIT(2)
#define EXI_CSR_TCINT        BIT(3)
#define EXI_CSR_CLK_SHIFT    4
#define EXI_CSR_CLK          (7u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_64MHZ    (6u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_32MHZ    (5u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_16MHZ    (4u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_8MHZ     (3u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_4MHZ     (2u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_2MHZ     (1u << EXI_CSR_CLK_SHIFT)
#define   EXI_CSR_CLK_1MHZ     (0u << EXI_CSR_CLK_SHIFT)
#define EXI_CSR_CS_SHIFT     7
#define EXI_CSR_CS           (7u << EXI_CSR_CS_SHIFT)
#define EXI_CSR_EXTINTMASK   BIT(10)
#define EXI_CSR_EXTINT       BIT(11)
#define EXI_CSR_EXT          BIT(12)
#define EXI_CSR_ROMDIS       BIT(13)

#define EXI_CR_TSTART        BIT(0)
#define EXI_CR_DMA           BIT(1)
#define EXI_CR_RW_SHIFT      2
#define EXI_CR_RW            (3u << EXI_CR_RW_SHIFT)
#define   EXI_CR_RW_RD         (0u << EXI_CR_RW_SHIFT)
#define   EXI_CR_RW_WR         (1u << EXI_CR_RW_SHIFT)
#define   EXI_CR_RW_RDWR       (2u << EXI_CR_RW_SHIFT)
#define EXI_CR_TLEN_SHIFT    4
#define EXI_CR_TLEN          (3u << EXI_CR_TLEN_SHIFT)

struct exi_channel_regs {
	vu32 csr;    /* Channel Status Register */
	vu32 mar;    /* DMA Memory Address Register */
	vu32 length; /* DMA Transfer Length */
	vu32 cr;     /* Control Register */
	vu32 data;   /* Immediate data */
};

struct exi_regs {
	volatile struct exi_channel_regs channels[3]; /* EXI has 3 channels, each with the above registers */
};

#endif /* _FLIPPER_EXI_H */
