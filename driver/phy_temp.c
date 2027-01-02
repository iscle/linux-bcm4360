// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Temperature of the chip
 *
 * The radio has a sensor for each chain, which a converter of the receiver
 * reads. There are four readings with the inputs of the sensor swapped in
 * different ways, so that the offsets of the circuit cancel out.
 */

#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/limits.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

/* The converter has 10 bits and a sign */
#define READING_MIN			(-512)
#define READING_MAX			511
#define READINGS_AVERAGE_SHIFT		3
#define READING_SETTLE_US		10

/* A result outside of this range cannot be right */
#define CELSIUS_MIN			(-20)
#define CELSIUS_MAX			150

/*
 * Largest differences between two measurements of the same temperature: between
 * the halves of the readings of one sensor, in units of the converter, and
 * between the sensors, in degrees C. A good card had up to 9 and 2, from 43 to
 * 61 degrees C. Each of the limits allows an error of about 5 degrees C, which
 * the limit for the temperature can take.
 */
#define HALVES_DIFF_MAX			40
#define CHAINS_DIFF_MAX			10

/*
 * Without a signal from the sensor, all readings are about the same. A real
 * signal is only as small as this from about 114 degrees C up.
 */
#define NO_SIGNAL_DIFF_MAX		8

/* The correction in the board data is relative to the first of these values */
#define TEMPOFFSET_ZERO			32
#define TEMPOFFSET_MIN			16
#define TEMPOFFSET_MAX			48

/* Constants of the sensor in radio revision 4 */
#define SENSOR_SCALE			8766
#define SENSOR_OFFSET			1902100
#define SENSOR_FRACTION			16384	/* one degree */
static const u16 sensor_gain[BCM4360_PHY_CHAINS] = { 527, 521 };

/**
 * struct temp_op - change of a PHY register that depends on the channel width
 * @reg: the register
 * @mask: bits to replace
 * @value: new value of these bits for each channel width
 */
struct temp_op {
	u16 reg;
	u16 mask;
	u16 value[BCM4360_PHY_NUM_WIDTHS];
};

static const struct bcm4360_reg_op temp_phy[] = {
	REG_CLEAR(PHY_ACCESS, 0x0040),
	REG_CLEAR(PHY_ACCESS, 0x0080),
	REG_CLEAR(PHY_ACCESS, 0x0100),
	REG_CLEAR(0x40f, 0x0200),
};

/* Connects the converter to the sensors instead of the receiver */
static const struct temp_op temp_phy_chain[] = {
	{ PHY_SWITCH_OVERRIDE, 0xffff, { 0x0440, 0x0440, 0x0440 } },
	{ PHY_OVERRIDE_ENABLE_727, 0x0002, { 0x0002, 0x0002, 0x0002 } },
	{ PHY_OVERRIDE_73C, 0x000e, { 0x0002, 0x0002, 0x0002 } },
	{ PHY_OVERRIDE_ENABLE_727, 0x0001, { 0x0001, 0x0001, 0x0001 } },
	{ PHY_OVERRIDE_73C, 0x0001, { 0x0001, 0x0001, 0x0001 } },
	{ 0x721, 0x0100, { 0x0100, 0x0100, 0x0100 } },
	{ 0x729, 0x0100, { 0x0000, 0x0000, 0x0000 } },
	{ PHY_OVERRIDE_720, 0x0020, { 0x0020, 0x0020, 0x0020 } },
	{ PHY_OVERRIDE_728, 0x0020, { 0x0020, 0x0020, 0x0020 } },
	{ PHY_OVERRIDE_720, 0x0040, { 0x0040, 0x0040, 0x0040 } },
	{ PHY_OVERRIDE_728, 0x0040, { 0x0000, 0x0000, 0x0000 } },
	{ PHY_OVERRIDE_720, 0x0010, { 0x0010, 0x0010, 0x0010 } },
	{ PHY_OVERRIDE_728, 0x0010, { 0x0010, 0x0010, 0x0010 } },
	{ 0x736, 0xffff, { 0x0154, 0x0154, 0x0154 } },
	{ 0x724, 0xffff, { 0x03ff, 0x03ff, 0x03ff } },
	{ PHY_OVERRIDE_73A, 0x0007, { 0x0003, 0x0002, 0x0000 } },
	{ PHY_OVERRIDE_ENABLE_725, 0x0020, { 0x0020, 0x0020, 0x0020 } },
	{ PHY_OVERRIDE_739, 0x007e, { 0x007a, 0x007a, 0x007e } },
	{ PHY_OVERRIDE_ENABLE_725, 0x0002, { 0x0002, 0x0002, 0x0002 } },
	{ PHY_OVERRIDE_73A, 0x0008, { 0x0000, 0x0000, 0x0008 } },
	{ PHY_OVERRIDE_ENABLE_725, 0x0040, { 0x0040, 0x0040, 0x0040 } },
	{ PHY_OVERRIDE_73A, 0x0010, { 0x0010, 0x0010, 0x0010 } },
	{ PHY_OVERRIDE_ENABLE_725, 0x0080, { 0x0080, 0x0080, 0x0080 } },
	{ PHY_OVERRIDE_73A, 0x0060, { 0x0040, 0x0000, 0x0000 } },
	{ PHY_OVERRIDE_ENABLE_725, 0x0100, { 0x0100, 0x0100, 0x0100 } },
	{ 0x734, 0x0007, { 0x0000, 0x0000, 0x0000 } },
	{ 0x722, 0x0004, { 0x0004, 0x0004, 0x0004 } },
};

/* Turns the sensor on */
static const struct bcm4360_reg_op temp_radio[] = {
	REG_SET(0x161, 0x4000),
	REG_SET(RADIO_TEMP_INPUTS, 0x0001),
	REG_SET(0x161, 0x1000),
	REG_SET(0x017, 0x0001),
	REG_CLEAR(0x017, 0x0002),
	REG_SET(0x15f, 0x2000),
	REG_UPDATE(0x025, 0x03ff, 0x0091),
	REG_SET(0x15f, 0x4000),
	REG_UPDATE(0x024, 0x0700, 0x0300),
};

/* Settings of the inputs for each reading, in the order of the formula */
static const u16 temp_inputs[BCM4360_NUM_TEMP_READINGS] = {
	RADIO_TEMP_INPUTS_SWAP1,
	0,
	RADIO_TEMP_INPUTS_SWAP1 | RADIO_TEMP_INPUTS_SWAP2,
	RADIO_TEMP_INPUTS_SWAP2,
};

/*
 * Registers as they were before the measurement. There is a value for each
 * change, so that undoing them in reverse order restores everything even if a
 * register is changed more than once.
 */
struct temp_saved {
	u16 phy[ARRAY_SIZE(temp_phy)];
	u16 phy_chain[BCM4360_PHY_CHAINS][ARRAY_SIZE(temp_phy_chain)];
	u16 radio[BCM4360_PHY_CHAINS][ARRAY_SIZE(temp_radio)];
	u16 radio_ctl[BCM4360_PHY_CHAINS];
	u16 sensor_ctl;
	u16 sensor_select;
};

static u16 temp_phy_update(struct bcm4360 *bcm, u16 reg, u16 mask, u16 value)
{
	u16 old = bcm4360_phy_read(bcm, reg);

	bcm4360_phy_write(bcm, reg, (old & ~mask) | (value & mask));

	return old;
}

static void temp_prepare_chain(struct bcm4360 *bcm, unsigned int c,
			       struct temp_saved *saved)
{
	const enum bcm4360_phy_width width = bcm->phy.chan.width;
	unsigned int i;
	u16 reg;

	for (i = 0; i < ARRAY_SIZE(temp_phy_chain); i++)
		saved->phy_chain[c][i] =
			temp_phy_update(bcm,
					PHY_CHAIN(temp_phy_chain[i].reg, c),
					temp_phy_chain[i].mask,
					temp_phy_chain[i].value[width]);

	for (i = 0; i < ARRAY_SIZE(temp_radio); i++) {
		reg = RADIO_CHAIN(temp_radio[i].reg, c);
		saved->radio[c][i] = bcm4360_radio_read(bcm, reg);
		bcm4360_radio_update(bcm, reg, temp_radio[i].mask,
				     temp_radio[i].value);
	}
	saved->radio_ctl[c] = bcm4360_radio_read(bcm,
						 RADIO_CHAIN(RADIO_TEMP_CTL,
							     c));
}

static void temp_prepare(struct bcm4360 *bcm, struct temp_saved *saved)
{
	unsigned int c, i;

	for (i = 0; i < ARRAY_SIZE(temp_phy); i++)
		saved->phy[i] = temp_phy_update(bcm, temp_phy[i].reg,
						temp_phy[i].mask,
						temp_phy[i].value);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		temp_prepare_chain(bcm, c, saved);
	saved->sensor_ctl = bcm4360_phy_read(bcm, PHY_SENSOR_CTL);
	saved->sensor_select = bcm4360_phy_read(bcm, PHY_SENSOR_SELECT);
}

static void temp_restore(struct bcm4360 *bcm, const struct temp_saved *saved)
{
	unsigned int c;
	int i;

	bcm4360_phy_write(bcm, PHY_SENSOR_SELECT, saved->sensor_select);
	bcm4360_phy_write(bcm, PHY_SENSOR_CTL, saved->sensor_ctl);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_radio_write(bcm, RADIO_CHAIN(RADIO_TEMP_CTL, c),
				    saved->radio_ctl[c]);
		for (i = ARRAY_SIZE(temp_radio) - 1; i >= 0; i--)
			bcm4360_radio_write(bcm,
					    RADIO_CHAIN(temp_radio[i].reg, c),
					    saved->radio[c][i]);
		for (i = ARRAY_SIZE(temp_phy_chain) - 1; i >= 0; i--)
			bcm4360_phy_write(bcm,
					  PHY_CHAIN(temp_phy_chain[i].reg, c),
					  saved->phy_chain[c][i]);
	}

	for (i = ARRAY_SIZE(temp_phy) - 1; i >= 0; i--)
		bcm4360_phy_write(bcm, temp_phy[i].reg, saved->phy[i]);
}

/**
 * bcm4360_phy_hold_converters() - stop the converters for a moment
 * @bcm: the device; the MAC must be suspended
 *
 * Needed after their input has changed. It seems to start them afresh.
 */
void bcm4360_phy_hold_converters(struct bcm4360 *bcm)
{
	static const struct bcm4360_reg_op hold[] = {
		REG_SET(PHY_OVERRIDE_739, PHY_OVERRIDE_739_BIT7),
		REG_SET(PHY_OVERRIDE_73A, 0x0080),
		REG_SET(PHY_OVERRIDE_ENABLE_725, 0x0204),
	};
	u16 saved[BCM4360_PHY_CHAINS][ARRAY_SIZE(hold)];
	unsigned int c, i;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		for (i = 0; i < ARRAY_SIZE(hold); i++)
			saved[c][i] =
				bcm4360_phy_set_saved(bcm,
						      PHY_CHAIN(hold[i].reg, c),
						      hold[i].mask);
	udelay(1);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		for (i = 0; i < ARRAY_SIZE(hold); i++)
			bcm4360_phy_write(bcm, PHY_CHAIN(hold[i].reg, c),
					  saved[c][i]);
	udelay(1);
}

static s16 temp_read_converter(struct bcm4360 *bcm)
{
	unsigned int i;
	int sum = 0;
	u16 val;

	for (i = 0; i < BIT(READINGS_AVERAGE_SHIFT); i++) {
		val = bcm4360_phy_read(bcm, PHY_SENSOR_VALUE);
		sum += sign_extend32(FIELD_GET(PHY_SENSOR_VALUE_DATA, val), 9);
	}

	return sum >> READINGS_AVERAGE_SHIFT;
}

static void temp_read_sensor(struct bcm4360 *bcm, unsigned int c, s16 *reading)
{
	const u16 inputs = RADIO_CHAIN(RADIO_TEMP_INPUTS, c);
	const u16 ctl = RADIO_CHAIN(RADIO_TEMP_CTL, c);
	unsigned int i;

	bcm4360_phy_write(bcm, PHY_SENSOR_SELECT, PHY_SENSOR_SELECT_CHAIN(c));
	bcm4360_phy_set(bcm, PHY_SENSOR_CTL, PHY_SENSOR_CTL_ENABLE);

	for (i = 0; i < BCM4360_NUM_TEMP_READINGS; i++) {
		bcm4360_radio_set(bcm, ctl, RADIO_TEMP_CTL_BIT1);
		bcm4360_radio_update(bcm, inputs, RADIO_TEMP_INPUTS_SWAP1,
				     temp_inputs[i]);
		bcm4360_radio_set(bcm, ctl, RADIO_TEMP_CTL_BIT0);
		bcm4360_radio_update(bcm, inputs, RADIO_TEMP_INPUTS_SWAP2,
				     temp_inputs[i]);
		fsleep(READING_SETTLE_US);
		reading[i] = temp_read_converter(bcm);
	}
}

/*
 * A converter that does not work gives about the same value each time, or its
 * limit.
 *
 * Swapping the first input turns the sign of the signal. Below about 116
 * degrees C, both halves of the readings have to become smaller then. They are
 * about equal, because the second input only turns the offset of the circuit.
 */
static bool temp_chain_works(const s16 *reading)
{
	const int half1 = reading[1] - reading[0];
	const int half2 = reading[3] - reading[2];
	int high = READING_MIN;
	int low = READING_MAX;
	unsigned int i;

	for (i = 0; i < BCM4360_NUM_TEMP_READINGS; i++) {
		high = max(high, reading[i]);
		low = min(low, reading[i]);
	}
	if (low <= READING_MIN || high >= READING_MAX ||
	    high - low <= NO_SIGNAL_DIFF_MAX)
		return false;

	return half1 < 0 && half2 < 0 && abs(half1 - half2) <= HALVES_DIFF_MAX;
}

/**
 * bcm4360_temp_offset() - decode the correction from the board data
 * @stored: the value, which is signed
 *
 * Return: correction in degrees C, 0 if none is given.
 */
int bcm4360_temp_offset(u8 stored)
{
	if (!stored || stored == U8_MAX)
		return 0;

	return clamp((s8)stored, TEMPOFFSET_MIN, TEMPOFFSET_MAX) - TEMPOFFSET_ZERO;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_temp_offset);

/**
 * bcm4360_temperature_calc() - calculate the temperature
 * @temp: the readings; the results are stored there as well
 * @offset: see bcm4360_temp_offset()
 *
 * Without a signal from the sensor, the result is about 116 degrees C, which is
 * not valid, and above the limit as well.
 */
void bcm4360_temperature_calc(struct bcm4360_temperature *temp, int offset)
{
	bool works = true;
	unsigned int c;
	s64 sum = 0;
	s64 val;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		const s16 *m = temp->reading[c];

		works &= temp_chain_works(m);
		val = (m[1] - m[0] - m[2] + m[3]) * SENSOR_SCALE / 2;
		val = div_s64(val * 256, sensor_gain[c]);
		temp->chain[c] = div_s64(val + SENSOR_OFFSET, SENSOR_FRACTION) +
				 offset;
		sum += div_s64(val, BCM4360_PHY_CHAINS);
	}
	temp->celsius = div_s64(sum + SENSOR_OFFSET, SENSOR_FRACTION) + offset;
	/* They are on the same chip */
	works &= abs(temp->chain[0] - temp->chain[1]) <= CHAINS_DIFF_MAX;
	temp->valid = works && temp->celsius >= CELSIUS_MIN &&
		      temp->celsius <= CELSIUS_MAX;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_temperature_calc);

/**
 * bcm4360_phy_read_temperature() - measure the temperature of the chip
 * @bcm: the device, after bcm4360_phy_set_channel()
 * @temp: result; check if it is valid
 *
 * Does not emit a signal. The MAC must be suspended. May sleep, and takes less
 * than a millisecond.
 *
 * Return: 0 or a negative error code, see bcm4360_phy_check_tuned(). After an
 * error the result is not valid.
 */
int bcm4360_phy_read_temperature(struct bcm4360 *bcm,
				 struct bcm4360_temperature *temp)
{
	struct temp_saved saved;
	unsigned int c;
	int err;

	memset(temp, 0, sizeof(*temp));
	err = bcm4360_phy_check_tuned(bcm);
	if (err)
		return err;

	bcm4360_phy_force_clocks(bcm, true);
	temp_prepare(bcm, &saved);
	bcm4360_phy_hold_converters(bcm);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		temp_read_sensor(bcm, c, temp->reading[c]);
	temp_restore(bcm, &saved);
	bcm4360_phy_force_clocks(bcm, false);

	if (!bcm4360_is_present(bcm))
		return -ENODEV;
	bcm4360_temperature_calc(temp,
				 bcm4360_temp_offset(bcm->board.tempoffset));

	return 0;
}
