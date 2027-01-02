/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Registers and tables of the PHY, registers of the radio
 *
 * There is no documentation for most of these registers. A name ending in the
 * number of the register means that its function is unknown. Registers that
 * only appear in a list of values have no name; the list tells what it is for.
 */

#ifndef BCM4360_PHY_REGS_H
#define BCM4360_PHY_REGS_H

#include <linux/bits.h>

/* Registers of chain @c, by the address for chain 0 */
#define PHY_CHAIN(reg, c)		((reg) + 0x200 * (c))
/* Write to the registers of all chains in the chip. Cannot be read. */
#define PHY_ALL_CHAINS(reg)		((reg) | 0x1000)

/* PHY registers, behind D11_PHY_ADDR */
#define PHY_REG_000			0x000
#define  PHY_REG_000_LOW		GENMASK_U32(3, 0)
#define PHY_BBCFG			0x001
#define  PHY_BBCFG_RESET_CCA		BIT_U32(14)
#define PHY_BANDCTL			0x003
#define  PHY_BANDCTL_5GHZ		BIT_U32(8)
#define PHY_CHAINS			0x00b
#define  PHY_CHAINS_NUM			GENMASK_U32(2, 0)
#define PHY_TABLE_ID			0x00d
#define PHY_TABLE_OFFSET		0x00e
#define PHY_TABLE_DATA_LOW		0x00f
#define PHY_TABLE_DATA_HIGH		0x010
#define PHY_TABLE_DATA_WIDE		0x011	/* entries of 48 bits */
#define PHY_SENSOR_VALUE		0x013
#define  PHY_SENSOR_VALUE_DATA		GENMASK_U32(11, 2)	/* signed */
#define PHY_CCA_SUBCHANNELS		0x042
#define  PHY_CCA_SUBCHANNELS_ALL	BIT_U32(15)
#define PHY_TX_POWER_CTL		0x070
#define  PHY_TX_POWER_CTL_ENABLE	GENMASK_U32(15, 13)
#define  PHY_TX_POWER_CTL_LOAD		BIT_U32(12)	/* initial gain */
#define  PHY_TX_POWER_CTL_BIT11		BIT_U32(11)
#define  PHY_TX_POWER_CTL_BIT10		BIT_U32(10)
#define  PHY_TX_POWER_CTL_BIT8		BIT_U32(8)	/* for radio rev 4 */
#define PHY_TX_DETECTOR_CTL		0x071
#define  PHY_TX_DETECTOR_CTL_DELAY	GENMASK_U32(7, 0)
#define  PHY_TX_DETECTOR_CTL_HIGH	GENMASK_U32(10, 8)
#define   PHY_TX_DETECTOR_CTL_HIGH_VALUE 4
#define PHY_TX_POWER_REG_072		0x072
#define  PHY_TX_POWER_REG_072_BIT0	BIT_U32(0)
#define  PHY_TX_POWER_REG_072_BIT2	BIT_U32(2)
#define  PHY_TX_POWER_REG_072_BIT14	BIT_U32(14)
#define PHY_CCK_TX_COEFF		0x0ec	/* first of 10 */
#define PHY_CLASSIFIER			0x140
#define  PHY_CLASSIFIER_TYPES		GENMASK_U32(2, 0)
#define   PHY_CLASSIFIER_NONE		4
#define   PHY_CLASSIFIER_5GHZ		6	/* no CCK */
#define   PHY_CLASSIFIER_2GHZ		7
#define PHY_RX_CHAINS			0x160
#define  PHY_RX_CHAINS_MASK		GENMASK_U32(2, 0)
#define PHY_PRIMARY_40			0x164
#define  PHY_PRIMARY_40_UPPER		BIT_U32(4)
#define PHY_GAIN_ACCESS			0x16c
#define  PHY_GAIN_ACCESS_ENABLE		BIT_U32(6)
#define PHY_REG_16E			0x16e
#define PHY_REG_16F			0x16f
#define PHY_REG_170			0x170
#define PHY_RESAMPLER_A_HIGH		0x199
#define PHY_RESAMPLER_A_LOW		0x19a
#define PHY_RESAMPLER_A_MID		0x19b
#define PHY_RESAMPLER_A_19C		0x19c
#define PHY_RESAMPLER_A_COPY		0x007	/* distance to the 2nd copy */
#define PHY_ACCESS			0x19e
#define  PHY_ACCESS_HOLD		BIT_U32(0)	/* during changes */
#define  PHY_ACCESS_TABLES		BIT_U32(1)	/* during table access */
#define PHY_REG_1B0			0x1b0
#define  PHY_REG_1B0_LDPC		BIT_U32(6)	/* receive LDPC */
#define  PHY_REG_1B0_BIT15		BIT_U32(15)
#define PHY_REG_1EC			0x1ec
#define  PHY_REG_1EC_VALUE		2
#define PHY_CCA_STATE			0x1f0
#define  PHY_CCA_STATE_READY		GENMASK_U32(4, 0)	/* any bit */
#define PHY_RX_SLOPE_CTL		0x211
#define  PHY_RX_SLOPE_CTL_ENABLE	BIT_U32(0)
#define PHY_CCK_REG_299			0x299
#define  PHY_CCK_REG_299_VALUE		0x4477
#define PHY_REG_2E4			0x2e4
#define PHY_CRS_SUBCHANNEL(n)		(0x2ed + 4 * (n))
#define  PHY_CRS_SUBCHANNEL_ENABLE	BIT_U32(4)
#define PHY_REG_304(n)			(0x304 + 3 * (n))
#define  PHY_REG_304_VALUE		0x4e51
#define PHY_PRIMARY_20			0x30f
#define  PHY_PRIMARY_20_POS		GENMASK_U32(15, 14)
#define PHY_REG_31C(n)			(0x31c + (n))
#define  PHY_REG_31C_2GHZ		0x00ff
#define  PHY_REG_31C_5GHZ		0x00bf	/* 20 and 40 MHz */
#define  PHY_REG_31C_80MHZ		0x0100
#define PHY_CRS_MIN_POWER(n)		(0x321 + 3 * (n))
#define  PHY_CRS_MIN_POWER_LOW		GENMASK_U32(7, 0)
#define  PHY_CRS_MIN_POWER_HIGH		GENMASK_U32(15, 8)	/* high gain */
#define   PHY_CRS_MIN_POWER_HIGH_VALUE	0x20
#define PHY_CRS_ENABLE			0x339
#define  PHY_CRS_ENABLE_ALL		0x0fff
#define PHY_ED_BUSY(n)			(0x33a + 2 * (n))
#define PHY_ED_IDLE(n)			(0x33c + 2 * (n))
#define PHY_TUNE_VALUE(n)		(0x371 + (n))
#define PHY_SENSOR_CTL			0x393
#define  PHY_SENSOR_CTL_ENABLE		BIT_U32(15)
#define PHY_SENSOR_SELECT		0x394
#define  PHY_SENSOR_SELECT_TEMP(c)	(0x110 + (c))	/* sensor of a chain */
#define PHY_CCK_TX_CTL			0x3a9
#define  PHY_CCK_TX_CTL_BIT6		BIT_U32(6)
#define  PHY_CCK_TX_CTL_BIT11		BIT_U32(11)
#define PHY_CCK_REG_3C1			0x3c1
#define  PHY_CCK_REG_3C1_VALUE		0x0010
#define PHY_REG_3C4			0x3c4
#define  PHY_REG_3C4_2GHZ		0x0668
#define PHY_RFSEQ_MODE			0x400
#define  PHY_RFSEQ_MODE_BIT0		BIT_U32(0)
#define  PHY_RFSEQ_MODE_MANUAL		GENMASK_U32(1, 0)
#define PHY_RFSEQ_CHAINS		0x401
#define  PHY_RFSEQ_CHAINS_TX		GENMASK_U32(2, 0)
#define  PHY_RFSEQ_CHAINS_RX		GENMASK_U32(6, 4)
#define  PHY_RFSEQ_CHAINS_SWITCH	GENMASK_U32(14, 12)
#define PHY_RFSEQ_TRIGGER		0x402
#define PHY_RFSEQ_STATUS		0x403
#define  PHY_RFSEQ_RX2TX		BIT_U32(0)	/* both registers */
#define  PHY_RFSEQ_TX2RX		BIT_U32(1)	/* both registers */
#define  PHY_RFSEQ_STATUS_CCA		BIT_U32(5)	/* CCA reset running */
#define PHY_REG_406			0x406
#define  PHY_REG_406_BIT3		BIT_U32(3)
#define  PHY_REG_406_HIGH		GENMASK_U32(15, 12)
#define PHY_RADIO_CTL			0x408
#define  PHY_RADIO_CTL_POWER		(GENMASK_U32(9, 6) | GENMASK_U32(2, 0))
#define   PHY_RADIO_CTL_STEP1		0x0006	/* while turning on */
#define  PHY_RADIO_CTL_STEP2		0x0c02	/* while turning on */
#define  PHY_RADIO_CTL_OFF		BIT_U32(1)	/* cleared to turn off */
#define PHY_FEM_CTL			0x40a
#define  PHY_FEM_CTL_BIT8		BIT_U32(8)
#define  PHY_FEM_CTL_BIT9		BIT_U32(9)
#define PHY_FEM_REG_414			0x414
#define  PHY_FEM_REG_414_VALUE		0x0555
#define PHY_RADIO_REG_417		0x417
#define  PHY_RADIO_REG_417_STEP2	0x000d	/* while turning on */
#define  PHY_RADIO_REG_417_ON		0x0004
#define PHY_FEM_PINS			0x418
#define  PHY_FEM_PINS_SELECT		GENMASK_U32(5, 2)

/* Registers of one chain, see PHY_CHAIN() and PHY_ALL_CHAINS() */
#define PHY_CHAIN_REG_601		0x601
#define PHY_RESAMPLER_B_HIGH		0x602
#define PHY_RESAMPLER_B_LOW		0x603
#define PHY_RESAMPLER_B2_HIGH		0x606
#define PHY_RESAMPLER_B2_LOW		0x607
#define PHY_TX_DETECTOR_LIMITS		0x641
#define  PHY_TX_DETECTOR_LIMITS_VALUE	0x7f80
#define PHY_TX_POWER_CAP		0x643
#define  PHY_TX_POWER_CAP_VALUE		GENMASK_U32(7, 0)	/* not 0 */
#define   PHY_TX_POWER_CAP_NONE		0x7f
#define PHY_CHAIN_REG_645		0x645
#define  PHY_CHAIN_REG_645_VALUE	0x025c
#define PHY_TX_POWER_TARGET		0x646
#define  PHY_TX_POWER_TARGET_VALUE	GENMASK_U32(7, 0)
#define PHY_PREDISTORTION		0x678
#define  PHY_PREDISTORTION_ENABLE	(BIT_U32(0) | GENMASK_U32(3, 2))
#define PHY_CHAIN_REG_690		0x690
#define PHY_RXIQ_COEFF_A		0x6a0
#define PHY_RXIQ_COEFF_B		0x6a1
#define PHY_CRS_CHAIN			0x6d4
#define  PHY_CRS_CHAIN_OFF		BIT_U32(14)
#define PHY_CHAIN_REG_6D8		0x6d8
#define PHY_GAIN_WORDS(n)		(0x6dc + 2 * (n))	/* pairs */
#define  PHY_GAIN_WORD1_LNA1		GENMASK_U32(3, 1)
#define  PHY_GAIN_WORD1_LNA2		GENMASK_U32(6, 4)
#define  PHY_GAIN_WORD1_TIA		GENMASK_U32(10, 7)
#define  PHY_GAIN_WORD2_TR_NORMAL	BIT_U32(2)
#define  PHY_GAIN_WORD2_TR_ATTEN	BIT_U32(3)
#define  PHY_GAIN_WORD2_BIQUAD0		GENMASK_U32(6, 4)
#define  PHY_GAIN_WORD2_BIQUAD1		GENMASK_U32(10, 8)
#define PHY_CLIP_SELECT			0x6ee
#define  PHY_CLIP_SELECT_NARROW_TAP	GENMASK_U32(1, 0)
#define  PHY_CLIP_SELECT_WIDE_RANGE	GENMASK_U32(3, 2)
#define PHY_TR_LOSS			0x6f9
#define  PHY_TR_LOSS_VALUE		GENMASK_U32(14, 8)
#define  PHY_TR_LOSS_LOW		GENMASK_U32(6, 0)
#define PHY_OVERRIDE_720		0x720
#define  PHY_OVERRIDE_720_BITS7_8	GENMASK_U32(8, 7)
#define PHY_OVERRIDE_ENABLE_725		0x725
#define  PHY_OVERRIDE_ENABLE_725_BIT2	BIT_U32(2)
#define  PHY_OVERRIDE_ENABLE_725_BIT10	BIT_U32(10)
#define PHY_TIA_REG_726			0x726
#define  PHY_TIA_REG_726_VALUE		0x000c
#define PHY_OVERRIDE_ENABLE_727		0x727
#define  PHY_OVERRIDE_ENABLE_727_BIT2	BIT_U32(2)
#define PHY_OVERRIDE_728		0x728
#define  PHY_OVERRIDE_728_BIT7		BIT_U32(7)
#define  PHY_OVERRIDE_728_BIT8		BIT_U32(8)
#define  PHY_OVERRIDE_728_BIT15		BIT_U32(15)
#define PHY_OVERRIDE_739		0x739
#define  PHY_OVERRIDE_739_BIT7		BIT_U32(7)
#define PHY_OVERRIDE_73A		0x73a
#define  PHY_OVERRIDE_73A_BIT8		BIT_U32(8)
#define PHY_TIA_REG_73B			0x73b
#define PHY_OVERRIDE_73C		0x73c
#define  PHY_OVERRIDE_73C_BIT4		BIT_U32(4)
#define PHY_SWITCH_OVERRIDE		0x73e
#define  PHY_SWITCH_OVERRIDE_AMPLIFIER	BIT_U32(12)	/* off if alone */
#define  PHY_SWITCH_OVERRIDE_PA_OFF	0x1c00
#define PHY_CRS_CHAIN1_OFFSET(n)	(0x910 + (n))	/* chain 1 only */

/* PHY tables */
#define PHYTAB_WIDTH			0x04
#define PHYTAB_RFSEQ			0x07
#define PHYTAB_FEM_CTL			0x0a
#define PHYTAB_GAIN_LIMIT		0x0b
#define PHYTAB_TX_COEFF			0x0c
#define PHYTAB_10			0x10
#define PHYTAB_RFSEQ_EXT		0x14
#define PHYTAB_TX_GAIN			0x20
#define PHYTAB_PDET_OFFSET		0x21
#define PHYTAB_EST_POWER(c)		(0x40 + 0x20 * (c))
#define PHYTAB_GAIN_DB(c)		(0x44 + 0x20 * (c))
#define PHYTAB_GAIN_CODE(c)		(0x45 + 0x20 * (c))

/* Radio registers, behind D11_RADIO_ADDR. Banks 0 to 2 belong to chains. */
#define RADIO_CHAIN(reg, c)		((reg) + 0x200 * (c))
#define RADIO_REVISION			0x000
#define  RADIO_REVISION_MASK		GENMASK_U32(7, 0)
#define RADIO_ID			0x001
#define  RADIO_ID_2069			0x2069
#define RADIO_TEMP_INPUTS		0x00e
#define  RADIO_TEMP_INPUTS_SWAP1	BIT_U32(1)
#define  RADIO_TEMP_INPUTS_SWAP2	BIT_U32(2)
#define RADIO_DETECTOR_REG_017		0x017
#define  RADIO_DETECTOR_REG_017_BIT1	BIT_U32(1)
#define RADIO_DETECTOR_REG_01A		0x01a
#define  RADIO_DETECTOR_REG_01A_BIT2	BIT_U32(2)
#define  RADIO_DETECTOR_REG_01A_BITS4_7	GENMASK_U32(7, 4)
#define  RADIO_DETECTOR_REG_01A_BITS8_9	GENMASK_U32(9, 8)
#define  RADIO_DETECTOR_REG_01A_VALUE	0x0014
#define RADIO_DETECTOR_REG_01F		0x01f
#define  RADIO_DETECTOR_REG_01F_BIT2	BIT_U32(2)
#define RADIO_CLIP_WIDE_2G		0x02c
#define RADIO_CLIP_WIDE_5G		0x033
#define  RADIO_CLIP_WIDE_LEVEL		GENMASK_U32(7, 4)
#define RADIO_FILTER_CAP_043		0x043
#define RADIO_CLIP_NARROW		0x045
#define RADIO_AFE_CAL_CTL		0x121
#define  RADIO_AFE_CAL_CTL_BIT12	BIT_U32(12)
#define RADIO_AFE_CAL_START		0x122
#define  RADIO_AFE_CAL_START_BITS	GENMASK_U32(3, 0)
#define RADIO_FILTER_CAP_126		0x126
#define  RADIO_FILTER_CAP		GENMASK_U32(4, 0)	/* both */
#define RADIO_AFE_CAL_STATUS		0x144
#define  RADIO_AFE_CAL_STATUS_DONE	GENMASK_U32(1, 0)
#define RADIO_TEMP_CTL			0x16e
#define  RADIO_TEMP_CTL_BIT0		BIT_U32(0)
#define  RADIO_TEMP_CTL_BIT1		BIT_U32(1)
#define RADIO_DETECTOR_REG_170		0x170
#define  RADIO_DETECTOR_REG_170_BIT8	BIT_U32(8)
#define RADIO_RCAL_CTL			0x40b
#define  RADIO_RCAL_CTL_START		BIT_U32(0)
#define  RADIO_RCAL_CTL_DONE		BIT_U32(3)
#define RADIO_REG_40C			0x40c
#define  RADIO_REG_40C_BIT4		BIT_U32(4)
#define RADIO_RCCAL_CTL			0x410
#define  RADIO_RCCAL_CTL_ENABLE		BIT_U32(0)
#define  RADIO_RCCAL_CTL_SELECT		GENMASK_U32(4, 3)
#define  RADIO_RCCAL_CTL_BIT12		BIT_U32(12)
#define RADIO_RCCAL_START		0x411
#define  RADIO_RCCAL_START_RUN		BIT_U32(0)
#define  RADIO_RCCAL_START_CONFIG	GENMASK_U32(15, 8)
#define RADIO_RCCAL_TARGET		0x412
#define RADIO_RCCAL_STATUS		0x413
#define  RADIO_RCCAL_STATUS_DONE	BIT_U32(4)
#define RADIO_RCCAL_COUNT0		0x414
#define RADIO_RCCAL_COUNT1		0x415
#define RADIO_RCCAL_RESULT		0x416
#define  RADIO_RCCAL_RESULT_FILTER	GENMASK_U32(4, 0)
#define  RADIO_RCCAL_RESULT_DAC		GENMASK_U32(9, 5)
/* Connects the detectors of the chains; also used by the R calibration */
#define RADIO_TEST_MUX_CTL		0x548
#define  RADIO_TEST_MUX_CTL_ENABLE	BIT_U32(0)
#define RADIO_TEST_MUX_549		0x549
#define RADIO_TEST_MUX_54A		0x54a
#define RADIO_TEST_MUX_54B		0x54b
#define  RADIO_TEST_MUX_54B_CHAIN0	GENMASK_U32(15, 8)
#define  RADIO_TEST_MUX_54B_CHAIN1	GENMASK_U32(7, 0)
#define RADIO_TEST_MUX_54C		0x54c
#define RADIO_REG_645			0x645
#define  RADIO_REG_645_BITS12_14	GENMASK_U32(14, 12)
#define RADIO_REG_723			0x723
#define  RADIO_REG_723_VALUE		0x83e0
#define RADIO_CAL_CLOCK			0x8ea
#define  RADIO_CAL_CLOCK_BIT6		BIT_U32(6)
#define  RADIO_CAL_CLOCK_BIT7		BIT_U32(7)
#define RADIO_VCO_STATUS		0x90b
#define  RADIO_VCO_STATUS_DONE		BIT_U32(8)

#endif /* BCM4360_PHY_REGS_H */
