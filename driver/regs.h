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
#define D11_DMA_IRQ_STATUS(channel)	(0x020 + 0x08 * (channel))
#define  D11_DMA_IRQ_ERRORS		GENMASK_U32(15, 10)
#define  D11_DMA_IRQ_RX_UNDERFLOW	BIT_U32(13)	/* no error */
#define  D11_DMA_IRQ_RX_OVERFLOW	BIT_U32(14)	/* of the FIFO */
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
#define  D11_MACCTL_BEACPROMISC		BIT_U32(20)	/* beacons of any BSS */
#define  D11_MACCTL_KEEP_CTL		BIT_U32(22)	/* control frames */
#define  D11_MACCTL_KEEP_BAD		BIT_U32(23)	/* frames with FCS errors */
#define  D11_MACCTL_PROMISC		BIT_U32(24)
#define  D11_MACCTL_RX_FILTER		(D11_MACCTL_BEACPROMISC | \
					 D11_MACCTL_KEEP_CTL | \
					 D11_MACCTL_KEEP_BAD | \
					 D11_MACCTL_PROMISC)
#define  D11_MACCTL_AWAKE		BIT_U32(26)
#define  D11_MACCTL_DISCPMQ		BIT_U32(30)
#define  D11_MACCTL_GMODE		BIT_U32(31)
#define D11_MACCMD			0x124
#define  D11_MACCMD_BEACONS		GENMASK_U32(1, 0)	/* to send */
#define D11_IRQ_STATUS			0x128
#define  D11_IRQ_MAC_SUSPENDED		BIT_U32(0)
#define  D11_IRQ_PHY_TX_ERROR		BIT_U32(11)
#define  D11_IRQ_UCODE_WATCHDOG		BIT_U32(13)
#define  D11_IRQ_TIMER1			BIT_U32(14)
#define  D11_IRQ_DMA			BIT_U32(15)
#define  D11_IRQ_UCODE_ERROR		BIT_U32(24)
#define  D11_IRQ_RFKILL			BIT_U32(28)
#define  D11_IRQ_TX_STATUS		BIT_U32(29)
#define  D11_IRQ_MAC_ERROR		BIT_U32(30)
#define D11_IRQ_MASK			0x12c
#define D11_TX_FIFO_PENDING		0x150
#define  D11_TX_FIFO_PENDING_FIFOS	GENMASK_U32(4, 0)	/* have work */
#define D11_UCODE_DEBUG			0x154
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
/* Status of the transmitted frames. All four are read twice for each status. */
#define D11_TX_STATUS(word)		(0x170 + 4 * (word))
#define  D11_TX_STATUS_NUM_WORDS	4
#define D11_TSF_LOW			0x180	/* latches the high word */
#define D11_TSF_HIGH			0x184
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
#define D11_MMIO_3DC			0x3dc	/* meaning unknown */
#define  D11_MMIO_3DC_VALUE		10000000
#define D11_PHY_VERSION			0x3e0	/* 16 bit */
#define  D11_PHY_VERSION_REV		GENMASK_U32(4, 0)
#define  D11_PHY_VERSION_TYPE		GENMASK_U32(11, 8)
#define   D11_PHY_TYPE_AC		11
#define D11_PHY_ADDR			0x3fc	/* 16 bit */
#define D11_PHY_DATA			0x3fe	/* 16 bit */
#define D11_UCODE_PC			0x490	/* looks like the program counter */
#define D11_PSM_PHY_HDR			0x492	/* 16 bit */
#define  D11_PSM_PHY_HDR_CLKEN		BIT_U32(1)	/* PHY clock on */
#define  D11_PSM_PHY_HDR_FORCE		BIT_U32(2)	/* force PHY clock */
#define D11_GPIO_OUT			0x49c	/* 16 bit */
#define D11_GPIO_ENABLE			0x49e	/* 16 bit */
#define D11_PSM_CORECTL			0x4f0	/* 16 bit */
#define  D11_PSM_CORECTL_BIT7		BIT_U32(7)	/* meaning unknown */
#define D11_TSF_CLK_FRAC_LOW		0x62e	/* 16 bit */
#define D11_TSF_CLK_FRAC_HIGH		0x630	/* 16 bit */
#define D11_RANDOM			0x65a	/* 16 bit */
#define D11_IFS_SLOT			0x684	/* 16 bit */
#define  D11_IFS_SLOT_SHORT		0x207
#define  D11_IFS_SLOT_LONG		0x212
#define D11_IFS_CTL			0x688	/* 16 bit */
#define  D11_IFS_CTL_KEEP		GENMASK_U32(11, 0)
#define  D11_IFS_CTL_EDCF		BIT_U32(2)	/* with the host flag */
#define D11_IFS_AIFSN			0x69c	/* 16 bit */
#define D11_FAST_PWRUP_DELAY		0x6a8	/* 16 bit, in us */
/* Parts of the channel for carrier sense, 16 bit; for the second see chan.h */
#define D11_CCA_SUBCHANNELS		0x6c6
#define D11_CCA_SUBCHANNELS_OTHER	0x6c8

/* Offsets within a DMA engine */
#define D11_DMA_CTL			0x00
#define  D11_DMA_CTL_ENABLE		BIT_U32(0)
#define  D11_DMA_CTL_TX_SUSPEND		BIT_U32(1)
#define  D11_DMA_CTL_RX_OFFSET		GENMASK_U32(7, 1)	/* in bytes */
#define  D11_DMA_CTL_TX_READS		GENMASK_U32(8, 6)
#define  D11_DMA_CTL_NO_PARITY		BIT_U32(11)
#define  D11_DMA_CTL_BURST_LEN		GENMASK_U32(20, 18)
#define  D11_DMA_CTL_PREFETCH		GENMASK_U32(23, 21)
#define  D11_DMA_CTL_PREFETCH_THRESH	GENMASK_U32(25, 24)
#define D11_DMA_PTR			0x04
#define D11_DMA_ADDR_LOW		0x08
#define D11_DMA_ADDR_HIGH		0x0c
/* The engine reaches the memory of the host with this added to an address */
#define  D11_DMA_ADDR_HIGH_HOST		0x80000000
#define D11_DMA_STATUS0			0x10
#define  D11_DMA_STATUS0_STATE		GENMASK_U32(31, 28)
#define   D11_DMA_STATE_DISABLED	0
#define   D11_DMA_STATE_IDLE		2
#define   D11_DMA_STATE_STOPPED		3
#define D11_DMA_STATUS1			0x14
#define  D11_DMA_STATUS1_ERROR		GENMASK_U32(31, 28)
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
#define D11_SHM_SLOT_TIME		0x010	/* in us */
#define D11_SHM_CORE_REV		0x016
#define D11_SHM_RX_MAX_LEN		0x020	/* without the header */
#define D11_SHM_RX_AMPDU_WATCHDOG	0x03c
#define D11_SHM_PAPD			0x024	/* for the predistortion */
#define  D11_PAPD_NONE			0xffff
#define D11_SHM_UCODE_STATE		0x040
#define  D11_UCODE_STATE_ACTIVE		2
#define  D11_UCODE_STATE_SUSPENDED	3
#define D11_SHM_SHORT_FALLBACK_LIMIT	0x044
#define D11_SHM_LONG_FALLBACK_LIMIT	0x046
#define D11_SHM_PHY_REV			0x050
#define D11_SHM_PHY_TYPE		0x052
/* A-MPDUs that the MAC has sent */
#define D11_SHM_TX_AMPDUS		0x054
/* The microcode copies it to D11_CCA_SUBCHANNELS after a transmission */
#define D11_SHM_CCA_SUBCHANNELS		0x05a
#define D11_SHM_ANT_SWAP_THRESHOLD	0x05c
/* Host flags: five words that are not next to each other */
#define D11_SHM_HOSTF1			0x05e
#define  D11_HOSTF1_RX_DIVERSITY	BIT_U32(0)
#define  D11_HOSTF1_BEACONS		BIT_U32(2)	/* sends beacons */
#define  D11_HOSTF1_BT_COEX		BIT_U32(4)	/* sends frames for it */
#define  D11_HOSTF1_EDCF			BIT_U32(8)
#define  D11_HOSTF1_ACK_GROUP		BIT_U32(10)	/* without a match */
#define  D11_HOSTF1_RADAR		BIT_U32(13)	/* radar detection */
#define D11_SHM_HOSTF2			0x060
#define D11_SHM_HOSTF3			0x062
#define  D11_HOSTF3_ANT_SELECT0		BIT_U32(0)
#define  D11_HOSTF3_ANT_SELECT1		BIT_U32(1)
#define D11_SHM_WORD_64			0x064	/* meaning unknown */
#define  D11_SHM_WORD_64_VALUE		0x480
#define D11_SHM_PROBE_RESP_TIME		0x074	/* time limit for an answer */
#define D11_SHM_HOSTF4			0x078
#define D11_SHM_MAX_BURST_FRAMES	0x080
#define D11_SHM_SYNTH_POWER_UP		0x094	/* in us */
#define D11_SHM_CHANSPEC		0x0a0	/* current channel */
/* Pause after a transmission in 1/16 of its time, or 0 */
#define D11_SHM_TX_PAUSE_CCK		0x0a4
#define D11_SHM_TX_PAUSE_OFDM		0x0b4	/* and everything else */
/* Duration in us of a CTS that the MAC sends when it is suspended, or 0 */
#define D11_SHM_CTS_TO_SELF		0x0b8
#define D11_SHM_RX_AMPDU_LIMIT		0x0ba
#define D11_SHM_MAC_CAPS_LOW		0x0c0
#define D11_SHM_MAC_CAPS_HIGH		0x0c2
#define D11_SHM_HOSTF5			0x0d4
#define  D11_HOSTF5_5GHZ		BIT_U32(3)
#define  D11_HOSTF5_PHY_BIT9		BIT_U32(9)	/* meaning unknown */
#define D11_SHM_TX_PAUSE_SELECT		0x0d6	/* 0 turns the pauses off */
#define D11_SHM_TEST_TX			0x0d8	/* sends test frames */

/* Counters of the microcode in the shared memory. They wrap. */
#define D11_SHM_TX_FRAMES		0x0e0	/* all except A-MPDUs */
#define D11_SHM_TX_RTS			0x0e2
#define D11_SHM_TX_CTS			0x0e4
#define D11_SHM_TX_ACK			0x0e6
#define D11_SHM_TX_NULL			0x0e8
#define D11_SHM_TX_BEACON		0x0ea
#define D11_SHM_TX_ERROR		0x0fc
#define D11_SHM_TX_PHY_ERROR		0x0fe
#define D11_SHM_RX_TOO_LONG		0x104
#define D11_SHM_RX_TOO_SHORT		0x106
#define D11_SHM_RX_BAD_HEADER		0x108
#define D11_SHM_RX_BAD_FCS		0x10a
#define D11_SHM_RX_BAD_PLCP		0x10c
#define D11_SHM_RX_NO_FRAME		0x10e	/* only carrier sense */
#define D11_SHM_RX_START		0x110
#define D11_SHM_RX_DATA			0x112	/* for this station */
#define D11_SHM_RX_DATA_OTHER		0x11e	/* for other stations */
#define D11_SHM_RX_MGMT_OTHER		0x120	/* for other stations */
#define D11_SHM_RX_MGMT_GROUP		0x12a
#define D11_SHM_RX_BEACON_OWN		0x12e
#define D11_SHM_RX_BEACON_OTHER		0x132
#define D11_SHM_RX_NOT_PRIMARY		0x14e	/* in the rest of the channel */
#define D11_SHM_TX_BLOCK_ACK		0x156
/*
 * The microcode attenuates the input of the receiver when a level reaches a
 * limit. These are the PHY register with the level, its limit, a mark that this
 * has happened, and another limit.
 */
#define D11_SHM_PHY_PARAM_180		0x180
#define  D11_PHY_PARAM_180		0x0527
#define D11_SHM_PHY_PARAM_182		0x182
#define  D11_PHY_PARAM_182		0x01f4
#define D11_SHM_PHY_PARAM_184		0x184
#define  D11_PHY_PARAM_184_LIMITED	0xdead
#define D11_SHM_PHY_PARAM_186		0x186
#define  D11_PHY_PARAM_186		0x0032
#define D11_SHM_UCODE_ERROR		0x1ae
/*
 * Tables with the address of a block for each legacy rate, in 16 bit words. The
 * index is the lower half of the first byte of the PLCP. The blocks are for the
 * answers that the MAC sends.
 */
#define D11_SHM_OFDM_RATE(code)		(0x1c0 + 2 * (code))
#define D11_SHM_CCK_RATE(code)		(0x200 + 2 * (code))
#define  D11_RATE_PHY_CTL1		0x0e	/* offset in a block */
#define   D11_PHY_CTL1_POWER_OFFSET	GENMASK_U32(8, 3)	/* 0.5 dB less */
/* Parameters for the access to the channel, a block for each transmit FIFO */
#define D11_SHM_EDCF(fifo, word)	(0x240 + 0x20 * (fifo) + 2 * (word))
#define  D11_EDCF_TXOP			0	/* in us */
#define  D11_EDCF_CW_MIN		1
#define  D11_EDCF_CW_MAX		2
#define  D11_EDCF_CW			3	/* current window */
#define  D11_EDCF_AIFS			4
#define  D11_EDCF_BACKOFF		5	/* random number */
#define  D11_EDCF_REGGAP		6	/* AIFS and random number */
#define  D11_EDCF_STATUS		7
#define   D11_EDCF_STATUS_NEW		BIT_U32(8)
#define  D11_EDCF_NUM_WORDS		16
/* With D11_HOSTF1_EDCF, the microcode uses these retry limits, not the others */
#define D11_SHM_EDCF_RETRY(fifo)	(0x300 + 2 * (fifo))
#define  D11_EDCF_RETRY_SHORT		GENMASK_U32(3, 0)
#define  D11_EDCF_RETRY_SHORT_FALLBACK	GENMASK_U32(7, 4)
#define  D11_EDCF_RETRY_LONG		GENMASK_U32(11, 8)
#define  D11_EDCF_RETRY_LONG_FALLBACK	GENMASK_U32(15, 12)
/* Chains for the frames that the MAC makes itself, a word for each kind */
#define D11_SHM_TX_CHAINS(n)		(0x5d4 + 2 * (n))
#define  D11_SHM_NUM_TX_CHAINS		5
/* The upper half has to be cleared after a change of the power targets */
#define D11_SHM_WORD_5DE		0x5de
#define  D11_SHM_WORD_5DE_KEEP		GENMASK_U32(7, 0)
/*
 * For the distance to another station, which the driver does not measure: its
 * command, and the copy of the microcode with the state. The microcode makes
 * the copy when bit 9 of D11_MACCMD is set, so never set that bit.
 */
#define D11_SHM_PHY_COMMAND		0x1838
#define D11_SHM_PHY_REQUESTS		0x183a	/* bit 9: a PHY sequence */

/* Scratch registers */
#define D11_SCR_CW_MIN			3
#define D11_SCR_CW_MAX			4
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
