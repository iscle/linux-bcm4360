/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Register definitions
 *
 * Names follow b43 and brcmsmac where these drivers have one.
 */

#ifndef BCM4360_REGS_H
#define BCM4360_REGS_H

#include <linux/bits.h>

/* Registers of the 802.11 core */
#define  D11_DMA_IRQ_RX_DONE		BIT_U32(16)
#define D11_DMA_RX_IRQ_MASK		0x024	/* DMA channel 0 */
#define D11_RX_IRQ_LAZY			0x100	/* DMA channel 0 */
#define  D11_RX_IRQ_LAZY_FRAMES		GENMASK_U32(31, 24)
#define D11_MACCTL			0x120
#define  D11_MACCTL_ENABLED		BIT_U32(0)
#define  D11_MACCTL_PSM_RUN		BIT_U32(1)
#define  D11_MACCTL_PSM_JMP0		BIT_U32(2)
#define  D11_MACCTL_IHR_ENABLED		BIT_U32(10)
#define  D11_MACCTL_GPOUTSMSK		GENMASK_U32(15, 14)
#define  D11_MACCTL_INFRA		BIT_U32(17)
#define  D11_MACCTL_AP			BIT_U32(18)
#define  D11_MACCTL_AWAKE		BIT_U32(26)
#define  D11_MACCTL_DISCPMQ		BIT_U32(30)
#define  D11_MACCTL_GMODE		BIT_U32(31)
#define D11_IRQ_STATUS			0x128
#define  D11_IRQ_MAC_SUSPENDED		BIT_U32(0)
#define  D11_IRQ_TIMER1			BIT_U32(14)
#define D11_IRQ_MASK			0x12c
#define D11_PHY_DEBUG			0x158
#define  D11_PHY_DEBUG_RADIO_OFF	BIT_U32(16)	/* hardware radio switch */
#define D11_MAC_CAPS			0x15c
#define  D11_MAC_CAPS_TXBM_QUADS	GENMASK_U32(11, 3)	/* 4 blocks each */
#define D11_OBJ_ADDR			0x160
#define  D11_OBJ_ADDR_INDEX		GENMASK_U32(15, 0)
#define  D11_OBJ_ADDR_SEL		GENMASK_U32(23, 16)
#define   D11_OBJ_UCODE			0
#define   D11_OBJ_SHM			1
#define   D11_OBJ_SCR			2
#define   D11_OBJ_AMT			4
#define  D11_OBJ_ADDR_AUTOINC		GENMASK_U32(25, 24)	/* write and read */
#define D11_OBJ_DATA			0x164
#define D11_OBJ_DATA_HIGH		0x166
#define D11_TSF_CFP_REP			0x188
#define D11_TSF_CFP_START		0x18c
#define D11_CLKCTL			0x1e0
#define  D11_CLKCTL_FORCE_HT		BIT_U32(1)
#define  D11_CLKCTL_PLL_REQ		GENMASK_U32(9, 8)	/* 802.11 and PHY PLL */
#define  D11_CLKCTL_HAVE_HT		BIT_U32(17)
#define  D11_CLKCTL_PLL_READY		GENMASK_U32(25, 24)	/* 802.11 and PHY PLL */
#define D11_DMA_TX(fifo)		(0x200 + 0x40 * (fifo))
#define D11_DMA_RX0			0x220
#define D11_RADIO_ADDR			0x3d8	/* 16 bit */
#define D11_RADIO_DATA			0x3da	/* 16 bit */
#define D11_PHY_VERSION			0x3e0	/* 16 bit */
#define  D11_PHY_VERSION_REV		GENMASK_U32(4, 0)
#define  D11_PHY_VERSION_TYPE		GENMASK_U32(11, 8)
#define   D11_PHY_TYPE_AC		11
#define D11_PHY_ADDR			0x3fc	/* 16 bit */
#define D11_PHY_DATA			0x3fe	/* 16 bit */
#define D11_PSM_PHY_HDR			0x492	/* 16 bit */
#define  D11_PSM_PHY_HDR_CLKEN		BIT_U32(1)	/* PHY clock on */
#define  D11_PSM_PHY_HDR_FORCE		BIT_U32(2)	/* force PHY clock */
#define D11_GPIO_OUT			0x49c	/* 16 bit */
#define D11_GPIO_ENABLE			0x49e	/* 16 bit */
#define D11_PSM_CORECTL			0x4f0	/* 16 bit */
#define  D11_PSM_CORECTL_BIT7		BIT_U32(7)	/* meaning unknown */
#define D11_TSF_CLK_FRAC_LOW		0x62e	/* 16 bit */
#define D11_TSF_CLK_FRAC_HIGH		0x630	/* 16 bit */
#define D11_IFS_CTL			0x688	/* 16 bit */
#define  D11_IFS_CTL_KEEP		GENMASK_U32(11, 0)
#define D11_IFS_AIFSN			0x69c	/* 16 bit */
#define D11_FAST_PWRUP_DELAY		0x6a8	/* 16 bit, in us */

/* Offsets within a DMA engine */
#define D11_DMA_CTL			0x00
#define  D11_DMA_CTL_TX_SUSPEND		BIT_U32(1)
#define D11_DMA_STATUS0			0x10
#define  D11_DMA_STATUS0_STATE		GENMASK_U32(31, 28)
#define   D11_DMA_STATE_DISABLED	0
#define   D11_DMA_STATE_IDLE		2
#define   D11_DMA_STATE_STOPPED		3
#define D11_NUM_TX_FIFOS		6

/*
 * Transmit buffer manager, all registers 16 bit. TXBM_LIMIT0 and TXBM_LIMIT1
 * look like the largest and smallest number of blocks of a FIFO. The meaning
 * of the fields in TXBM_FIFO_DEF, TXBM_THRESHOLD and TXBM_CONFIG is unknown.
 */
#define D11_TXBM_FIFO_DEF		0x520
#define D11_TXBM_ALLOC_CMD		0x530
#define  D11_TXBM_ALLOC_FIFO		GENMASK_U32(2, 0)
#define  D11_TXBM_ALLOC_BLOCK		GENMASK_U32(11, 4)
#define  D11_TXBM_ALLOC_START		BIT_U32(15)	/* cleared when done */
#define D11_TXBM_ALLOC_COUNT		0x532
#define D11_TXBM_ALLOC_FIRST		0x534
#define D11_TXBM_ALLOC_LAST		0x536
#define D11_TXBM_CTL			0x540
#define  D11_TXBM_CTL_BUSY		BIT_U32(0)
#define  D11_TXBM_CTL_INIT		0x0005	/* includes the busy bit */
#define D11_TXBM_TOTAL			0x542
#define D11_TXBM_LATCH			0x548
#define  D11_TXBM_LATCH_SET		BIT_U32(4)
#define D11_TXBM_LIMIT0			0x54a
#define D11_TXBM_LIMIT1			0x54c
#define D11_TXBM_THRESHOLD		0x54e
#define D11_TXBM_CONFIG			0x550
#define  D11_TXBM_CONFIG_DEFAULT	0x740c

/* Size of the register window of a core */
#define D11_REG_SPACE			0x1000

/* I/O control register of the 802.11 core, in addition to BCMA_IOCTL_* */
#define D11_IOCTL_PHY_CLKEN		BIT_U32(2)
#define D11_IOCTL_PHY_RESET		BIT_U32(3)
#define D11_IOCTL_MACPHYCLKEN		BIT_U32(4)
#define D11_IOCTL_PHY_BW		GENMASK_U32(7, 6)
#define  D11_IOCTL_PHY_BW_20		1
#define D11_IOCTL_DAC_MODE		GENMASK_U32(9, 8)
#define  D11_IOCTL_DAC_MODE_AC		1
#define D11_IOCTL_GMODE			BIT_U32(13)

/*
 * Wrapper registers of the 802.11 core that look like a selection of signals
 * between the cores. The meaning of the values is unknown.
 */
#define D11_WRAP_OOB_SEL		0x160
#define  D11_WRAP_OOB_SEL_NO_LTR	0x02848180
#define  D11_WRAP_OOB_SEL_LTR		0x02838280
#define D11_WRAP_OOB_SEL_HIGH		0x164
#define  D11_WRAP_OOB_SEL_HIGH_VALUE	0x3

/* Shared memory, byte offsets of 16 bit words */
#define D11_SHM_UCODE_REV		0x000
#define D11_SHM_UCODE_PATCH		0x002
#define D11_SHM_CORE_REV		0x016
#define D11_SHM_PAPD			0x024	/* for the predistortion */
#define  D11_PAPD_NONE			0xffff
#define D11_SHM_UCODE_STATE		0x040
#define  D11_UCODE_STATE_SUSPENDED	3
#define D11_SHM_SHORT_FALLBACK_LIMIT	0x044
#define D11_SHM_LONG_FALLBACK_LIMIT	0x046
#define D11_SHM_ANT_SWAP_THRESHOLD	0x05c
/* Host flags: five words that are not next to each other */
#define D11_SHM_HOSTF1			0x05e
#define  D11_HOSTF1_RADAR		BIT_U32(13)	/* radar detection */
#define D11_SHM_HOSTF2			0x060
#define D11_SHM_HOSTF3			0x062
#define  D11_HOSTF3_ANT_SELECT0		BIT_U32(0)
#define  D11_HOSTF3_ANT_SELECT1		BIT_U32(1)
#define D11_SHM_HOSTF4			0x078
#define D11_SHM_MAX_BURST_FRAMES	0x080
#define D11_SHM_MAC_CAPS_LOW		0x0c0
#define D11_SHM_MAC_CAPS_HIGH		0x0c2
#define D11_SHM_HOSTF5			0x0d4
#define  D11_HOSTF5_PHY_BIT9		BIT_U32(9)	/* meaning unknown */

/* Parameters for the microcode that come with the PHY, meaning unknown */
#define D11_SHM_PHY_PARAM_180		0x180
#define  D11_PHY_PARAM_180		0x0527
#define D11_SHM_PHY_PARAM_182		0x182
#define  D11_PHY_PARAM_182		0x01f4
#define D11_SHM_PHY_PARAM_184		0x184
#define D11_SHM_PHY_PARAM_186		0x186
#define  D11_PHY_PARAM_186		0x0032

/* Scratch registers */
#define D11_SCR_SHORT_RETRY_LIMIT	6
#define D11_SCR_LONG_RETRY_LIMIT	7
/* Meaning unknown, but the initial values must not change it */
#define D11_SCR_PRESERVED		9

/* Address match table: 64 entries of two 32 bit words */
#define D11_AMT_WORDS			128

/* ChipCommon, in addition to BCMA_CC_* */
#define CC_CHIPCTL_FEM_PINS		BIT_U32(3)	/* front-end control */
#define CC_CHIPCTL_BT_COEX		BIT_U32(24)
#define CC_CHIPSTAT_BIT5		BIT_U32(5)	/* meaning unknown */
#define CC_OTPS_READY			BIT_U32(12)
#define CC_CAP_OTP_SIZE			GENMASK_U32(21, 19)
#define CC_OTPL_TYPE			GENMASK_U32(18, 16)
#define  CC_OTPL_TYPE_SUPPORTED		1
#define CC_OTPL_HW_WORD			GENMASK_U32(11, 4)
#define CC_OTPC1			0x0f4

/* Word of the OTP with the setting for a voltage regulator of the chip */
#define OTP_WORD_REGULATOR		0x10
#define  OTP_REGULATOR_CODE		GENMASK_U32(12, 8)

/* PMU regulator control 0 */
#define PMU_REGCTL0_MAC_OFF		BIT_U32(1)	/* clear while the MAC is in use */
#define PMU_REGCTL0_CODE		GENMASK_U32(24, 20)	/* see OTP_WORD_REGULATOR */

/* PCIe Gen2 core, in addition to BCMA_CORE_PCIE2_* */
#define PCIE2_CLKCTL_FORCED		BIT_U32(0)
#define PCIE2_CLKCTL_BIT4		BIT_U32(4)	/* meaning unknown */
#define PCIE2_SHADOW_CORE_INDEX		GENMASK_U32(15, 12)	/* first word */
#define PCIE2_SHADOW_PM_WORD		52
#define PCIE2_SHADOW_PM_CLOCK		GENMASK_U32(3, 1)
#define  PCIE2_SHADOW_PM_CLOCK_FIX	2
#define PCIE2_CFG_PM_CLOCK		0x4e0
#define  PCIE2_CFG_PM_CLOCK_VALUE	0x17

#endif /* BCM4360_REGS_H */
