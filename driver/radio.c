// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Radio 2069 revision 4
 *
 * Lists of register changes have no comments on single registers because the
 * function of most of them is unknown.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>

#include "bcm4360.h"
#include "phy_internal.h"

#define RADIO_SETTLE_US			100
#define RCAL_TIMEOUT_US			100
#define RCCAL_RESET_US			35
#define RCCAL_SETTLE_US			100
#define RCCAL_TIMEOUT_US		10000
#define AFE_CAL_SETTLE_US		100
#define AFE_CAL_TIMEOUT_US		10
#define VCO_TIMEOUT_US			1000

/* Scale of the RC calibration result, 8 fractional bits */
#define RCCAL_FILTER_SCALE		0xc1

/* The synthesizer needs other values on this frequency (channel 4) */
#define FREQ_SPECIAL			2427

/* Connects the radio to the PHY and turns off parts of it */
static const struct bcm4360_reg_op phy_radio_prepare[] = {
	REG_WRITE(0x415, 0x0000),
	REG_WRITE(0x40e, 0x0000),
	REG_WRITE(0x40c, 0x2000),
	REG_CLEAR(PHY_RADIO_CTL, PHY_RADIO_CTL_POWER),
	REG_WRITE(PHY_RADIO_REG_417, 0x0000),
	REG_WRITE(0x416, 0x000d),
};

/* Reset pulse */
static const struct bcm4360_reg_op phy_radio_reset[] = {
	REG_CLEAR(PHY_RADIO_CTL, PHY_RADIO_CTL_POWER),
	REG_UPDATE(PHY_RADIO_CTL, PHY_RADIO_CTL_POWER, 0x0001),
};

static const struct bcm4360_reg_op phy_radio_off[] = {
	REG_WRITE(PHY_ALL_CHAINS(0x73e), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x739), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x73a), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x725), 0x1fff),
	REG_WRITE(PHY_ALL_CHAINS(0x729), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x721), 0xffff),
	REG_WRITE(PHY_ALL_CHAINS(0x728), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x720), 0x03ff),
	REG_CLEAR(PHY_RADIO_CTL, PHY_RADIO_CTL_OFF),
	REG_WRITE(PHY_RADIO_REG_417, 0x0000),
	REG_WRITE(0x416, 0x0001),
	REG_WRITE(0x410, 0x000f),
};

/* Values that differ from those after a reset, then corrections to them */
static const struct bcm4360_reg_op radio_defaults[] = {
	REG_WRITE(0x63a, 0x0000),
	REG_WRITE(0x63d, 0x000f),
	REG_WRITE(0x645, 0x3000),
	REG_WRITE(0x646, 0x0303),
	REG_WRITE(0x647, 0x36e2),
	REG_WRITE(0x649, 0x6000),
	REG_WRITE(0x64a, 0x0003),
	REG_WRITE(0x65e, 0x0ff4),
	REG_WRITE(0x666, 0x0b2d),
	REG_WRITE(0x667, 0x03ff),
	REG_WRITE(0x115, 0x3337),
	REG_WRITE(0x117, 0x1337),
	REG_WRITE(0x718, 0x7777),
	REG_WRITE(0x71c, 0x1000),
	REG_WRITE(0x726, 0x0100),
	REG_WRITE(0x727, 0x0002),
	REG_WRITE(0x761, 0x0100),
	REG_WRITE(0x407, 0x8382),
	REG_WRITE(0x55e, 0x0020),
	REG_WRITE(0x885, 0x0700),
	REG_WRITE(0x8e9, 0x01ce),
	REG_WRITE(0x8ea, 0x00ff),
	REG_WRITE(0x8ec, 0x06ff),
	REG_WRITE(0x972, 0x0600),

	REG_SET(0x96b, 0x0800),
	REG_SET(0x96b, 0x4000),
	REG_SET(0x96c, 0x0800),
	REG_SET(0x96b, 0x8000),
	REG_SET(0x96b, 0x1000),
	REG_SET(0x96b, 0x0004),
	REG_SET(0x407, 0x0002),
	REG_SET(0x55e, 0x0010),
};

static const struct bcm4360_reg_op radio_chain_defaults[] = {
	REG_CLEAR(0x126, 0x0200),
	REG_SET(0x126, 0x0100),
	REG_CLEAR(0x127, 0x0001),
	REG_SET(0x127, 0x0002),
	REG_CLEAR(0x06f, 0x0004),
	REG_CLEAR(0x06f, 0x0001),
	REG_CLEAR(0x06f, 0x0002),
	REG_CLEAR(0x065, 0x0001),
};

static const struct bcm4360_reg_op radio_rcal_start[] = {
	REG_SET(RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT6),
	REG_SET(RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7),
	REG_CLEAR(0x8ed, 0x0600),
	REG_CLEAR(0x8ed, 0x1800),
	REG_SET(0x548, 0x0001),
	REG_WRITE(0x549, 0x0000),
	REG_WRITE(0x54a, 0x0000),
	REG_WRITE(0x54b, 0x0000),
	REG_WRITE(0x54c, 0x0000),
	REG_CLEAR(RADIO_RCAL_CTL, RADIO_RCAL_CTL_START),
};

static const struct bcm4360_reg_op radio_rcal_stop[] = {
	REG_CLEAR(0x548, 0x0001),
	REG_CLEAR(RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT6),
	REG_CLEAR(RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7),
	REG_CLEAR(RADIO_RCAL_CTL, RADIO_RCAL_CTL_START),
};

static const struct bcm4360_reg_op radio_rccal_start[] = {
	REG_SET(RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7),
	REG_CLEAR(0x8ed, 0x0200),
	REG_SET(0x8ed, 0x0400),
};

/* What the passes of the RC calibration find out */
enum rccal_pass {
	RCCAL_LOWPASS,		/* capacitors of the low-pass filters */
	RCCAL_RADIO,		/* capacitors in the radio */
	RCCAL_DAC,		/* capacitors of the DAC buffers */
	RCCAL_NUM_PASSES,
};

#define RCCAL_PASS(_bit12, _select, _config, _target)			\
	{								\
		REG_UPDATE(RADIO_RCCAL_CTL, RADIO_RCCAL_CTL_BIT12,	\
			   FIELD_PREP_CONST(RADIO_RCCAL_CTL_BIT12,	\
					    _bit12)),			\
		REG_UPDATE(RADIO_RCCAL_CTL, RADIO_RCCAL_CTL_SELECT,	\
			   FIELD_PREP_CONST(RADIO_RCCAL_CTL_SELECT,	\
					    _select)),			\
		REG_UPDATE(RADIO_RCCAL_START, RADIO_RCCAL_START_CONFIG,	\
			   FIELD_PREP_CONST(RADIO_RCCAL_START_CONFIG,	\
					    _config)),			\
		REG_WRITE(RADIO_RCCAL_TARGET, _target),			\
	}

static const struct bcm4360_reg_op radio_rccal_passes[RCCAL_NUM_PASSES][4] = {
	[RCCAL_LOWPASS] = RCCAL_PASS(1, 0, 0x1c, 0x014a),
	[RCCAL_RADIO] = RCCAL_PASS(0, 2, 0x70, 0x0101),
	[RCCAL_DAC] = RCCAL_PASS(0, 1, 0x40, 0x011a),
};

/* Needed for RCCAL_DAC, the second one only during the calibration */
static const struct bcm4360_reg_op radio_rccal_dac[] = {
	REG_CLEAR(0x11d, 0x0004),
	REG_SET(0x171, 0x2000),
};

static const struct bcm4360_reg_op radio_rccal_dac_end[] = {
	REG_CLEAR(0x171, 0x2000),
};

static const struct bcm4360_reg_op radio_tune_special[] = {
	REG_WRITE(0x8d6, 0x0ce4),
	REG_UPDATE(0x8ec, 0x0070, 0x0050),
};

/* Undoes the change above that the channel table does not overwrite */
static const struct bcm4360_reg_op radio_tune_regular[] = {
	REG_UPDATE(0x8ec, 0x0070, 0x0070),
};

/* Replaces values of the channel table */
static const struct bcm4360_reg_op radio_tune_5ghz[] = {
	REG_WRITE(0x8c9, 0x0002),
	REG_WRITE(0x8ca, 0x0002),
	REG_WRITE(0x8cc, 0xff02),
	REG_WRITE(0x8c7, 0xffff),
	REG_WRITE(0x8c8, 0xffff),
};

static const struct bcm4360_reg_op radio_vco_prepare[] = {
	REG_CLEAR(0x8e5, 0x4000),
	REG_CLEAR(0x8d0, 0x0001),
	REG_CLEAR(0x8e8, 0x0040),
	REG_CLEAR(0x8dc, 0x2000),
};

static const struct bcm4360_reg_op radio_vco_enable[] = {
	REG_SET(0x8d0, 0x0001),
	REG_SET(0x8e8, 0x0040),
};

static const struct bcm4360_reg_op radio_vco_start[] = {
	REG_SET(0x8dc, 0x2000),
};

/* Apply a list of changes to the radio registers of each chain */
static void radio_apply_chains(struct bcm4360 *bcm,
			       const struct bcm4360_reg_op *ops, size_t num)
{
	unsigned int c;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_radio_apply(bcm, ops, num, RADIO_CHAIN(0, c));
}

/* The radio keeps the result and uses it on its own */
static int radio_calibrate_resistors(struct bcm4360 *bcm)
{
	int err;

	bcm4360_radio_apply(bcm, radio_rcal_start,
			    ARRAY_SIZE(radio_rcal_start), 0);
	udelay(1);
	bcm4360_radio_set(bcm, RADIO_RCAL_CTL, RADIO_RCAL_CTL_START);

	err = bcm4360_radio_poll(bcm, RADIO_RCAL_CTL, RADIO_RCAL_CTL_DONE,
				 RADIO_RCAL_CTL_DONE, RCAL_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "resistor calibration does not finish");

	/* Belongs to the sequence, but the value is not used */
	bcm4360_radio_read(bcm, RADIO_RCAL_CTL);
	bcm4360_radio_apply(bcm, radio_rcal_stop, ARRAY_SIZE(radio_rcal_stop),
			    0);

	return 0;
}

static void radio_rccal_result(struct bcm4360 *bcm, enum rccal_pass pass)
{
	unsigned int c;
	u32 diff;
	u16 val;

	switch (pass) {
	case RCCAL_LOWPASS:
		diff = bcm4360_radio_read(bcm, RADIO_RCCAL_COUNT1);
		diff -= bcm4360_radio_read(bcm, RADIO_RCCAL_COUNT0);
		/* The driver writes this to the PHY tables later */
		bcm->phy.filter_cap = (diff * RCCAL_FILTER_SCALE) >> 8;
		break;
	case RCCAL_RADIO:
		val = FIELD_GET(RADIO_RCCAL_RESULT_FILTER,
				bcm4360_radio_read(bcm, RADIO_RCCAL_RESULT));
		for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
			bcm4360_radio_update(bcm,
					     RADIO_CHAIN(RADIO_FILTER_CAP_126,
							 c),
					     RADIO_FILTER_CAP, val);
			bcm4360_radio_update(bcm,
					     RADIO_CHAIN(RADIO_FILTER_CAP_043,
							 c),
					     RADIO_FILTER_CAP, val);
		}
		break;
	case RCCAL_DAC:
		bcm->phy.dac_cap =
			FIELD_GET(RADIO_RCCAL_RESULT_DAC,
				  bcm4360_radio_read(bcm, RADIO_RCCAL_RESULT));
		radio_apply_chains(bcm, radio_rccal_dac_end,
				   ARRAY_SIZE(radio_rccal_dac_end));
		break;
	default:
		break;
	}
}

static int radio_rccal_run(struct bcm4360 *bcm, enum rccal_pass pass)
{
	int err;

	bcm4360_radio_apply(bcm, radio_rccal_passes[pass],
			    ARRAY_SIZE(radio_rccal_passes[pass]), 0);
	if (pass == RCCAL_DAC)
		radio_apply_chains(bcm, radio_rccal_dac,
				   ARRAY_SIZE(radio_rccal_dac));

	bcm4360_radio_clear(bcm, RADIO_RCCAL_CTL, RADIO_RCCAL_CTL_ENABLE);
	udelay(1);
	bcm4360_radio_set(bcm, RADIO_RCCAL_CTL, RADIO_RCCAL_CTL_ENABLE);
	fsleep(RCCAL_RESET_US);
	bcm4360_radio_set(bcm, RADIO_RCCAL_START, RADIO_RCCAL_START_RUN);
	fsleep(RCCAL_SETTLE_US);

	err = bcm4360_radio_poll(bcm, RADIO_RCCAL_STATUS,
				 RADIO_RCCAL_STATUS_DONE,
				 RADIO_RCCAL_STATUS_DONE, RCCAL_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "RC calibration %u does not finish",
				     pass);

	bcm4360_radio_clear(bcm, RADIO_RCCAL_START, RADIO_RCCAL_START_RUN);
	radio_rccal_result(bcm, pass);
	bcm4360_radio_clear(bcm, RADIO_RCCAL_CTL, RADIO_RCCAL_CTL_ENABLE);

	return 0;
}

static int radio_calibrate_rc(struct bcm4360 *bcm)
{
	enum rccal_pass pass;
	int err;

	bcm4360_radio_apply(bcm, radio_rccal_start,
			    ARRAY_SIZE(radio_rccal_start), 0);

	for (pass = 0; pass < RCCAL_NUM_PASSES; pass++) {
		err = radio_rccal_run(bcm, pass);
		if (err)
			return err;
	}

	bcm4360_radio_clear(bcm, RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7);

	return 0;
}

/**
 * bcm4360_radio_on() - turn the radio on and calibrate its components
 * @bcm: the device, after a reset of the PHY
 *
 * Does not emit a signal.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_radio_on(struct bcm4360 *bcm)
{
	u16 override;
	int err;

	/* All later values of this register derive from this one */
	override = bcm4360_phy_read(bcm, PHY_OVERRIDE_728);

	bcm4360_phy_apply(bcm, phy_radio_prepare, ARRAY_SIZE(phy_radio_prepare),
			  0);
	bcm4360_phy_write(bcm, PHY_OVERRIDE_728,
			  override & ~(PHY_OVERRIDE_728_BIT7 |
				       PHY_OVERRIDE_728_BIT8 |
				       PHY_OVERRIDE_728_BIT15));
	bcm4360_phy_set(bcm, PHY_OVERRIDE_720, PHY_OVERRIDE_720_BITS7_8);

	bcm4360_phy_apply(bcm, phy_radio_reset, ARRAY_SIZE(phy_radio_reset), 0);
	udelay(1);
	bcm4360_phy_clear(bcm, PHY_RADIO_CTL, PHY_RADIO_CTL_POWER);

	bcm4360_radio_apply(bcm, radio_defaults, ARRAY_SIZE(radio_defaults), 0);
	radio_apply_chains(bcm, radio_chain_defaults,
			   ARRAY_SIZE(radio_chain_defaults));

	bcm4360_radio_clear(bcm, RADIO_REG_40C, RADIO_REG_40C_BIT4);
	bcm4360_phy_update(bcm, PHY_RADIO_CTL, PHY_RADIO_CTL_POWER,
			   PHY_RADIO_CTL_STEP1);
	fsleep(RADIO_SETTLE_US);
	bcm4360_radio_set(bcm, RADIO_REG_40C, RADIO_REG_40C_BIT4);

	bcm4360_phy_write(bcm, PHY_RADIO_REG_417, PHY_RADIO_REG_417_STEP2);
	bcm4360_phy_update(bcm, PHY_RADIO_CTL,
			   PHY_RADIO_CTL_POWER | PHY_RADIO_CTL_STEP2,
			   PHY_RADIO_CTL_STEP2);
	bcm4360_phy_write(bcm, PHY_OVERRIDE_728,
			  override | PHY_OVERRIDE_728_BIT7 |
			  PHY_OVERRIDE_728_BIT8);
	fsleep(RADIO_SETTLE_US);
	bcm4360_phy_write(bcm, PHY_RADIO_REG_417, PHY_RADIO_REG_417_ON);
	bcm4360_phy_write(bcm, PHY_OVERRIDE_728,
			  override & ~PHY_OVERRIDE_728_BIT8);

	err = radio_calibrate_resistors(bcm);
	if (err)
		return err;

	return radio_calibrate_rc(bcm);
}

/**
 * bcm4360_radio_off() - turn the radio off
 * @bcm: the device
 */
void bcm4360_radio_off(struct bcm4360 *bcm)
{
	bcm4360_phy_apply(bcm, phy_radio_off, ARRAY_SIZE(phy_radio_off), 0);
}

/**
 * bcm4360_radio_tune() - tune the radio to a channel
 * @bcm: the device
 * @chan: the channel
 * @reset: the band or the channel width has changed, or the radio has not been
 *	tuned before
 *
 * Starts the calibration of the VCO. bcm4360_radio_wait_vco() has to be called
 * before the radio is used.
 */
void bcm4360_radio_tune(struct bcm4360 *bcm,
			const struct bcm4360_phy_channel *chan, bool reset)
{
	unsigned int i;

	if (reset) {
		bcm4360_phy_set(bcm, PHY_OVERRIDE_728, PHY_OVERRIDE_728_BIT8);
		udelay(1);
		bcm4360_phy_clear(bcm, PHY_OVERRIDE_728, PHY_OVERRIDE_728_BIT8);
	}

	for (i = 0; i < ARRAY_SIZE(chan->tune->radio); i++)
		bcm4360_radio_write(bcm, bcm4360_radio_tune_regs[i],
				    chan->tune->radio[i]);

	if (chan->freq == FREQ_SPECIAL)
		bcm4360_radio_apply(bcm, radio_tune_special,
				    ARRAY_SIZE(radio_tune_special), 0);
	else
		bcm4360_radio_apply(bcm, radio_tune_regular,
				    ARRAY_SIZE(radio_tune_regular), 0);
	bcm4360_radio_set(bcm, RADIO_REG_645, RADIO_REG_645_BITS12_14);
	if (chan->is_5ghz)
		bcm4360_radio_apply(bcm, radio_tune_5ghz,
				    ARRAY_SIZE(radio_tune_5ghz), 0);
	/* Revision 4 needs another value than the one in the channel table */
	bcm4360_radio_write(bcm, RADIO_REG_723, RADIO_REG_723_VALUE);

	bcm4360_radio_apply(bcm, radio_vco_prepare,
			    ARRAY_SIZE(radio_vco_prepare), 0);
	fsleep(10);
	bcm4360_radio_apply(bcm, radio_vco_enable, ARRAY_SIZE(radio_vco_enable),
			    0);
	udelay(1);
	bcm4360_radio_apply(bcm, radio_vco_start, ARRAY_SIZE(radio_vco_start),
			    0);
}

/**
 * bcm4360_radio_wait_vco() - wait for the calibration of the VCO
 * @bcm: the device
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_radio_wait_vco(struct bcm4360 *bcm)
{
	int err;

	err = bcm4360_radio_poll(bcm, RADIO_VCO_STATUS, RADIO_VCO_STATUS_DONE,
				 RADIO_VCO_STATUS_DONE, VCO_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "VCO calibration does not finish");

	return 0;
}

/**
 * bcm4360_radio_calibrate_afe() - calibrate the converters
 * @bcm: the device, after a CCA reset
 *
 * Needed when the channel width has changed.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_radio_calibrate_afe(struct bcm4360 *bcm)
{
	static const u16 saved_regs[] = {
		PHY_OVERRIDE_739, PHY_OVERRIDE_73A, PHY_OVERRIDE_ENABLE_725,
	};
	u16 saved[BCM4360_PHY_CHAINS][ARRAY_SIZE(saved_regs)];
	unsigned int c, i;
	int err;

	bcm4360_radio_set(bcm, RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		for (i = 0; i < ARRAY_SIZE(saved_regs); i++)
			saved[c][i] = bcm4360_phy_read(bcm,
						       PHY_CHAIN(saved_regs[i],
								 c));
		bcm4360_phy_set(bcm, PHY_CHAIN(PHY_OVERRIDE_739, c),
				PHY_OVERRIDE_739_BIT7);
		bcm4360_phy_set(bcm, PHY_CHAIN(PHY_OVERRIDE_ENABLE_725, c),
				PHY_OVERRIDE_ENABLE_725_BIT2);
		bcm4360_radio_clear(bcm, RADIO_CHAIN(RADIO_AFE_CAL_CTL, c),
				    RADIO_AFE_CAL_CTL_BIT12);
	}
	fsleep(AFE_CAL_SETTLE_US);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_radio_set(bcm, RADIO_CHAIN(RADIO_AFE_CAL_CTL, c),
				  RADIO_AFE_CAL_CTL_BIT12);
		bcm4360_radio_set(bcm, RADIO_CHAIN(RADIO_AFE_CAL_START, c),
				  RADIO_AFE_CAL_START_BITS);
		err = bcm4360_radio_poll(bcm,
					 RADIO_CHAIN(RADIO_AFE_CAL_STATUS, c),
					 RADIO_AFE_CAL_STATUS_DONE,
					 RADIO_AFE_CAL_STATUS_DONE,
					 AFE_CAL_TIMEOUT_US);
		if (err)
			return bcm4360_error(bcm, err,
					     "converter calibration of chain %u does not finish",
					     c);
		bcm4360_radio_clear(bcm, RADIO_CHAIN(RADIO_AFE_CAL_START, c),
				    RADIO_AFE_CAL_START_BITS);

		for (i = 0; i < ARRAY_SIZE(saved_regs); i++)
			bcm4360_phy_write(bcm, PHY_CHAIN(saved_regs[i], c),
					  saved[c][i]);
	}

	bcm4360_radio_clear(bcm, RADIO_CAL_CLOCK, RADIO_CAL_CLOCK_BIT7);

	return 0;
}
