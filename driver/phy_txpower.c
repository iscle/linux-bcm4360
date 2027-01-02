// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Settings of the PHY for the transmit power
 *
 * A loop in the PHY compares the reading of a power detector with a target and
 * changes the gain of the transmitter. Everything that the loop needs is set
 * here and read back.
 *
 * With the loop off, nothing would limit the power. With the power amplifiers
 * held off, the loop would see no power and raise the gain to its maximum. So
 * these two belong together: both are on, or both are off.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>

#include "bcm4360.h"
#include "phy_internal.h"
#include "txpower.h"

/* Time between the start of a frame and the reading of the detector */
#define DETECTOR_DELAY_HIGH_GAIN	0xc8	/* gain setting 5 and more */
#define DETECTOR_DELAY_GAIN_4		0xdc
#define DETECTOR_DELAY_LOW_GAIN		0x96

/* Entry of the RF sequencer table with the gain of the detector */
#define RFSEQ_PDET_GAIN(c)		(0x3cd + 0x10 * (c))

/* Gives the PHY control over the detector */
static const struct bcm4360_reg_op detector_phy_chain[] = {
	REG_SET(PHY_OVERRIDE_ENABLE_727, PHY_OVERRIDE_ENABLE_727_BIT2),
	REG_CLEAR(PHY_OVERRIDE_73C, PHY_OVERRIDE_73C_BIT4),
};

/* For an external power amplifier, which has a detector of its own */
static const struct bcm4360_reg_op detector_radio[] = {
	REG_SET(RADIO_TEST_MUX_CTL, RADIO_TEST_MUX_CTL_ENABLE),
	REG_WRITE(RADIO_TEST_MUX_549, 0x0000),
	REG_WRITE(RADIO_TEST_MUX_54A, 0x0000),
	REG_WRITE(RADIO_TEST_MUX_54B, 0x0000),
	REG_WRITE(RADIO_TEST_MUX_54C, 0x0000),
	REG_CLEAR(RADIO_RCAL_CTL, RADIO_RCAL_CTL_START),
};

static const struct bcm4360_reg_op detector_radio_chain1[] = {
	REG_UPDATE(RADIO_DETECTOR_REG_01A, RADIO_DETECTOR_REG_01A_BITS4_7,
		   RADIO_DETECTOR_REG_01A_VALUE),
	REG_SET(RADIO_DETECTOR_REG_01A, RADIO_DETECTOR_REG_01A_BIT2),
};

static const u16 detector_mux[BCM4360_PHY_CHAINS] = {
	RADIO_TEST_MUX_54B_CHAIN0, RADIO_TEST_MUX_54B_CHAIN1,
};

/* The same bits as in detector_mux */
#define DETECTOR_MUX_VALUE		0x0101

static const struct bcm4360_reg_op detector_radio_chain2[] = {
	REG_CLEAR(RADIO_DETECTOR_REG_01A, RADIO_DETECTOR_REG_01A_BITS8_9),
	REG_CLEAR(RADIO_DETECTOR_REG_017, RADIO_DETECTOR_REG_017_BIT1),
	REG_CLEAR(RADIO_DETECTOR_REG_01F, RADIO_DETECTOR_REG_01F_BIT2),
	REG_SET(RADIO_DETECTOR_REG_170, RADIO_DETECTOR_REG_170_BIT8),
};

/* The loop is off, and no initial gain is being loaded */
#define POWER_CTL_MASK			(PHY_TX_POWER_CTL_ENABLE | \
					 PHY_TX_POWER_CTL_LOAD | \
					 PHY_TX_POWER_CTL_BIT11 | \
					 PHY_TX_POWER_CTL_BIT10 | \
					 PHY_TX_POWER_CTL_BIT8)
#define POWER_CTL_VALUE			(PHY_TX_POWER_CTL_BIT10 | \
					 PHY_TX_POWER_CTL_BIT8)

/* The same with the loop on */
#define POWER_CTL_LOOP_VALUE		(POWER_CTL_VALUE | \
					 PHY_TX_POWER_CTL_ENABLE)

/*
 * Gain with which the loop starts, 0 is the highest and 127 the lowest. The
 * usual value is 50, but this may be more than the target, and the loop needs
 * some frames to find out.
 */
#define INITIAL_INDEX			100
#define INDEX_LOAD_US			2

#define POWER_REG_072_BITS		(PHY_TX_POWER_REG_072_BIT0 | \
					 PHY_TX_POWER_REG_072_BIT2 | \
					 PHY_TX_POWER_REG_072_BIT14)

/**
 * bcm4360_phy_route_detector() - connect the power detectors
 * @bcm: the device; the MAC is suspended and the receiver is held
 *
 * Needed once after the start and after each change of the band. The detectors
 * have to stay connected.
 */
void bcm4360_phy_route_detector(struct bcm4360 *bcm)
{
	unsigned int c;

	bcm4360_phy_set(bcm, PHY_TX_POWER_REG_072, PHY_TX_POWER_REG_072_BIT2);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_apply(bcm, detector_phy_chain,
				  ARRAY_SIZE(detector_phy_chain),
				  PHY_CHAIN(0, c));

	bcm4360_radio_apply(bcm, detector_radio, ARRAY_SIZE(detector_radio), 0);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_radio_apply(bcm, detector_radio_chain1,
				    ARRAY_SIZE(detector_radio_chain1),
				    RADIO_CHAIN(0, c));
		bcm4360_radio_update(bcm, RADIO_TEST_MUX_54B, detector_mux[c],
				     DETECTOR_MUX_VALUE);
		bcm4360_radio_apply(bcm, detector_radio_chain2,
				    ARRAY_SIZE(detector_radio_chain2),
				    RADIO_CHAIN(0, c));
	}
}

/**
 * bcm4360_phy_load_tx_gain() - load the gain table of the transmitter
 * @bcm: the device; the MAC is suspended and the power loop off
 * @is_5ghz: the band
 *
 * Needed once after the start and after each change of the band.
 */
void bcm4360_phy_load_tx_gain(struct bcm4360 *bcm, bool is_5ghz)
{
	const struct bcm4360_phytab *tab = &bcm4360_phy_tx_gain_tables[is_5ghz];
	u16 access;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	bcm4360_phytab_write(bcm, tab);
	/* A part of the settings that bcm4360_phy_set_tx_power() checks */
	bcm->phy.tx_report.wrong_gains = bcm4360_phytab_compare(bcm, tab);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
}

static const struct bcm4360_board_fem *power_fem(const struct bcm4360 *bcm)
{
	return bcm->phy.chan.is_5ghz ? &bcm->board.fem_5g : &bcm->board.fem_2g;
}

static u8 power_detector_delay(const struct bcm4360 *bcm)
{
	const u8 gain = power_fem(bcm)->pdet_gain;

	if (gain >= 5)
		return DETECTOR_DELAY_HIGH_GAIN;

	return gain == 4 ? DETECTOR_DELAY_GAIN_4 : DETECTOR_DELAY_LOW_GAIN;
}

/* Returns the settings for both chains, or NULL if there are none */
static const u16 *power_detector_gain(const struct bcm4360 *bcm,
				      const struct bcm4360_txpower *power)
{
	const u8 gain = power_fem(bcm)->pdet_gain;
	unsigned int subband = 0;

	if (gain >= ARRAY_SIZE(bcm4360_pdet_gain_table))
		return NULL;
	if (bcm->phy.chan.is_5ghz)
		subband = power->subband + 1;

	return bcm4360_pdet_gain_table[gain][subband];
}

static struct bcm4360_phytab est_power_tab(const struct bcm4360_txpower *power,
					   unsigned int c)
{
	return (struct bcm4360_phytab) {
		.id = PHYTAB_EST_POWER(c),
		.width = 16,
		.count = ARRAY_SIZE(power->est_power[c]),
		.data = power->est_power[c],
	};
}

static struct bcm4360_phytab
pdet_offset_tab(const struct bcm4360_txpower *power)
{
	return (struct bcm4360_phytab) {
		.id = PHYTAB_PDET_OFFSET,
		.width = 32,
		.count = ARRAY_SIZE(power->pdet_offset),
		.data = power->pdet_offset,
	};
}

static void power_write_tables(struct bcm4360 *bcm,
			       const struct bcm4360_txpower *power,
			       const u16 *gain)
{
	struct bcm4360_phytab tab;
	unsigned int c;
	u16 access;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		tab = est_power_tab(power, c);
		bcm4360_phytab_write(bcm, &tab);
		if (gain)
			bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ,
					       RFSEQ_PDET_GAIN(c), gain[c]);
	}
	tab = pdet_offset_tab(power);
	bcm4360_phytab_write(bcm, &tab);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
}

static void power_write_registers(struct bcm4360 *bcm,
				  const struct bcm4360_txpower *power)
{
	unsigned int c;

	bcm4360_phy_update(bcm, PHY_TX_DETECTOR_CTL,
			   PHY_TX_DETECTOR_CTL_DELAY |
			   PHY_TX_DETECTOR_CTL_HIGH,
			   FIELD_PREP(PHY_TX_DETECTOR_CTL_DELAY,
				      power_detector_delay(bcm)) |
			   FIELD_PREP(PHY_TX_DETECTOR_CTL_HIGH,
				      PHY_TX_DETECTOR_CTL_HIGH_VALUE));
	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_BIT11);
	bcm4360_phy_set(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_BIT10);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_update(bcm, PHY_CHAIN(PHY_TX_POWER_CAP, c),
				   PHY_TX_POWER_CAP_VALUE,
				   PHY_TX_POWER_CAP_NONE);
		bcm4360_phy_update(bcm, PHY_CHAIN(PHY_TX_POWER_TARGET, c),
				   PHY_TX_POWER_TARGET_VALUE,
				   power->target[c]);
	}
}

/* With wrong limits, the loop could ignore the detector */
static void power_write_limits(struct bcm4360 *bcm)
{
	struct bcm4360_phy_tx_report *report = &bcm->phy.tx_report;
	unsigned int c;

	for (c = 0; !report->has_limits && c < BCM4360_PHY_CHAINS; c++)
		report->old_limits[c] =
			bcm4360_phy_read(bcm,
					 PHY_CHAIN(PHY_TX_DETECTOR_LIMITS, c));
	report->has_limits = true;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_TX_DETECTOR_LIMITS, c),
				  PHY_TX_DETECTOR_LIMITS_VALUE);
}

static void power_check_phy(struct bcm4360 *bcm, const char *name, u16 reg,
			    u16 mask, u16 want)
{
	bcm4360_phy_check_reg(bcm, &bcm->phy.tx_report.settings, name, reg,
			      mask, want);
}

static void power_check_radio(struct bcm4360 *bcm, u16 reg, u16 mask, u16 want)
{
	bcm4360_radio_check_reg(bcm, &bcm->phy.tx_report.settings,
				"detector routing", reg, mask, want);
}

static void power_check_registers(struct bcm4360 *bcm,
				  const struct bcm4360_txpower *power)
{
	unsigned int c;

	power_check_phy(bcm, "loop control, off", PHY_TX_POWER_CTL,
			POWER_CTL_MASK, POWER_CTL_VALUE);
	power_check_phy(bcm, "detector timing", PHY_TX_DETECTOR_CTL,
			PHY_TX_DETECTOR_CTL_DELAY | PHY_TX_DETECTOR_CTL_HIGH,
			FIELD_PREP(PHY_TX_DETECTOR_CTL_DELAY,
				   power_detector_delay(bcm)) |
			FIELD_PREP(PHY_TX_DETECTOR_CTL_HIGH,
				   PHY_TX_DETECTOR_CTL_HIGH_VALUE));
	power_check_phy(bcm, "detector on", PHY_TX_POWER_REG_072,
			POWER_REG_072_BITS, POWER_REG_072_BITS);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		power_check_phy(bcm, "target", PHY_CHAIN(PHY_TX_POWER_TARGET, c),
				PHY_TX_POWER_TARGET_VALUE, power->target[c]);
		power_check_phy(bcm, "cap", PHY_CHAIN(PHY_TX_POWER_CAP, c),
				PHY_TX_POWER_CAP_VALUE, PHY_TX_POWER_CAP_NONE);
		power_check_phy(bcm, "detector limits",
				PHY_CHAIN(PHY_TX_DETECTOR_LIMITS, c), U16_MAX,
				PHY_TX_DETECTOR_LIMITS_VALUE);
		power_check_phy(bcm, "predistortion, off",
				PHY_CHAIN(PHY_PREDISTORTION, c),
				PHY_PREDISTORTION_ENABLE, 0);
	}
}

static void power_check_routing(struct bcm4360 *bcm)
{
	unsigned int c;

	power_check_radio(bcm, RADIO_TEST_MUX_CTL, RADIO_TEST_MUX_CTL_ENABLE,
			  RADIO_TEST_MUX_CTL_ENABLE);
	power_check_radio(bcm, RADIO_TEST_MUX_54B, U16_MAX, DETECTOR_MUX_VALUE);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		power_check_phy(bcm, "detector routing",
				PHY_CHAIN(PHY_OVERRIDE_ENABLE_727, c),
				PHY_OVERRIDE_ENABLE_727_BIT2,
				PHY_OVERRIDE_ENABLE_727_BIT2);
		power_check_phy(bcm, "detector routing",
				PHY_CHAIN(PHY_OVERRIDE_73C, c),
				PHY_OVERRIDE_73C_BIT4, 0);
		power_check_radio(bcm, RADIO_CHAIN(RADIO_DETECTOR_REG_01A, c),
				  RADIO_DETECTOR_REG_01A_BIT2 |
				  RADIO_DETECTOR_REG_01A_BITS4_7 |
				  RADIO_DETECTOR_REG_01A_BITS8_9,
				  RADIO_DETECTOR_REG_01A_VALUE);
		power_check_radio(bcm, RADIO_CHAIN(RADIO_DETECTOR_REG_170, c),
				  RADIO_DETECTOR_REG_170_BIT8,
				  RADIO_DETECTOR_REG_170_BIT8);
	}
}

static void power_check_tables(struct bcm4360 *bcm,
			       const struct bcm4360_txpower *power,
			       const u16 *gain)
{
	struct bcm4360_phy_checks *checks = &bcm->phy.tx_report.settings;
	struct bcm4360_phytab tab;
	unsigned int c;
	u16 access;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		tab = est_power_tab(power, c);
		bcm4360_phytab_check(bcm, checks,
				     c ? "power table, chain 1" :
					 "power table, chain 0", &tab);
	}
	tab = pdet_offset_tab(power);
	bcm4360_phytab_check(bcm, checks, "detector offsets", &tab);
	bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
		.name = "gain table",
		.got = bcm->phy.tx_report.wrong_gains,
	});

	/* Without a setting for the detector, the check has to fail */
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
			.name = c ? "detector gain, chain 1" :
				    "detector gain, chain 0",
			.want = gain ? gain[c] : U16_MAX,
			.got = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ,
						     RFSEQ_PDET_GAIN(c)),
		});
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
}

/**
 * bcm4360_phy_set_tx_power() - prepare the control of the transmit power
 * @bcm: the device, after bcm4360_phy_set_channel()
 * @power: settings for the channel
 * @verified: set to true if all settings have the right value when they are
 *	read back. If not, the card must not transmit.
 *
 * Needed after each change of the channel or of a limit, and only possible
 * after bcm4360_phy_stop_loop(). Does not turn the power loop on and does not
 * emit a signal. The MAC must be suspended.
 *
 * Return: 0 or a negative error code, see bcm4360_phy_check_tuned().
 */
int bcm4360_phy_set_tx_power(struct bcm4360 *bcm,
			     const struct bcm4360_txpower *power,
			     bool *verified)
{
	struct bcm4360_phy_checks *checks = &bcm->phy.tx_report.settings;
	const u16 *gain;
	int err;

	*verified = false;
	checks->num = 0;
	/* These are for the last channel */
	bcm->phy.tx_report.mute.num = 0;
	bcm->phy.tx_report.transmit.num = 0;
	bcm->phy.tx_report.loop.num = 0;
	err = bcm4360_phy_check_tuned(bcm);
	if (err)
		return err;

	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_ENABLE);
	bcm4360_phy_set(bcm, PHY_TX_POWER_REG_072, PHY_TX_POWER_REG_072_BIT0);
	bcm4360_phy_set(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_BIT8);
	bcm4360_phy_set(bcm, PHY_TX_POWER_REG_072, PHY_TX_POWER_REG_072_BIT14);

	gain = power_detector_gain(bcm, power);
	power_write_registers(bcm, power);
	power_write_tables(bcm, power, gain);
	power_write_limits(bcm);

	power_check_registers(bcm, power);
	power_check_routing(bcm);
	power_check_tables(bcm, power, gain);
	if (!bcm4360_is_present(bcm))
		return -ENODEV;

	*verified = bcm4360_phy_checks_pass(checks);

	return 0;
}

/* Let the loop start from a certain gain */
static void loop_load_index(struct bcm4360 *bcm, unsigned int c)
{
	u16 ctl;

	bcm4360_phy_update(bcm, PHY_CHAIN(PHY_TX_INITIAL_INDEX, c),
			   PHY_TX_INITIAL_INDEX_VALUE, INITIAL_INDEX);

	bcm4360_phy_force_clocks(bcm, true);
	ctl = bcm4360_phy_read(bcm, PHY_TX_POWER_CTL);
	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_BIT15);
	bcm4360_phy_set(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_ENABLE_LOAD);
	bcm4360_phy_set(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_LOAD);
	udelay(INDEX_LOAD_US);
	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_LOAD);
	bcm4360_phy_write(bcm, PHY_TX_POWER_CTL, ctl);
	bcm4360_phy_force_clocks(bcm, false);
}

static bool loop_is_right(struct bcm4360 *bcm,
			  const struct bcm4360_txpower *power,
			  const struct bcm4360_idle *idle)
{
	struct bcm4360_phy_checks *checks = &bcm->phy.tx_report.loop;
	unsigned int c;

	checks->num = 0;
	bcm4360_phy_check_reg(bcm, checks, "loop control, on",
			      PHY_TX_POWER_CTL, POWER_CTL_MASK,
			      POWER_CTL_LOOP_VALUE);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_check_reg(bcm, checks, "detector without a signal",
				      PHY_CHAIN(PHY_TX_IDLE_DETECTOR, c),
				      PHY_TX_IDLE_DETECTOR_VALUE,
				      idle->detector[c].value &
				      PHY_TX_IDLE_DETECTOR_VALUE);
		bcm4360_phy_check_reg(bcm, checks, "initial gain",
				      PHY_CHAIN(PHY_TX_INITIAL_INDEX, c),
				      PHY_TX_INITIAL_INDEX_VALUE,
				      INITIAL_INDEX);
		bcm4360_phy_check_reg(bcm, checks, "gain",
				      PHY_CHAIN(PHY_TX_GAIN_INDEX, c),
				      PHY_TX_GAIN_INDEX_NOW,
				      FIELD_PREP(PHY_TX_GAIN_INDEX_NOW,
						 INITIAL_INDEX));
		bcm4360_phy_check_reg(bcm, checks, "target",
				      PHY_CHAIN(PHY_TX_POWER_TARGET, c),
				      PHY_TX_POWER_TARGET_VALUE,
				      power->target[c]);
		bcm4360_phy_check_reg(bcm, checks, "detector limits",
				      PHY_CHAIN(PHY_TX_DETECTOR_LIMITS, c),
				      U16_MAX, PHY_TX_DETECTOR_LIMITS_VALUE);
		bcm4360_phy_check_reg(bcm, checks, "predistortion, off",
				      PHY_CHAIN(PHY_PREDISTORTION, c),
				      PHY_PREDISTORTION_ENABLE, 0);
	}

	return bcm4360_phy_checks_pass(checks);
}

/**
 * bcm4360_phy_start_loop() - turn the power loop and the front-end on
 * @bcm: the device, after bcm4360_phy_set_tx_power()
 * @power: the same settings as there
 * @idle: valid result of bcm4360_phy_measure_idle() for the channel
 * @verified: set to true if the loop is on with the right settings. If not,
 *	everything is off again, and the card must not transmit.
 *
 * To be called only if nothing else is missing for transmission. Does not emit
 * a signal. The MAC must be suspended.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error, the PHY needs a reset.
 */
int bcm4360_phy_start_loop(struct bcm4360 *bcm,
			   const struct bcm4360_txpower *power,
			   const struct bcm4360_idle *idle, bool *verified)
{
	unsigned int c;
	int err;

	*verified = false;
	err = bcm4360_phy_check_tuned(bcm);
	if (err)
		return err;

	/* Not later, because the loop must never be on without them */
	if (!bcm4360_phy_release_amplifiers(bcm))
		return bcm4360_phy_hold_amplifiers(bcm);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_update(bcm, PHY_CHAIN(PHY_TX_IDLE_DETECTOR, c),
				   PHY_TX_IDLE_DETECTOR_VALUE,
				   idle->detector[c].value);
		loop_load_index(bcm, c);
	}

	bcm4360_phy_set(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_ENABLE);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		loop_load_index(bcm, c);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_clear(bcm, PHY_CHAIN(PHY_PREDISTORTION, c),
				  PHY_PREDISTORTION_FIXED);

	*verified = loop_is_right(bcm, power, idle);
	if (!bcm4360_is_present(bcm)) {
		*verified = false;
		return -ENODEV;
	}

	return *verified ? 0 : bcm4360_phy_stop_loop(bcm);
}

/**
 * bcm4360_phy_stop_loop() - turn the front-end and the power loop off
 * @bcm: the device; the MAC must be suspended
 *
 * Does nothing if they are off.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error, the PHY needs a reset.
 */
int bcm4360_phy_stop_loop(struct bcm4360 *bcm)
{
	struct bcm4360_phy_tx_report *report = &bcm->phy.tx_report;
	unsigned int c;
	int err;

	if (!bcm->phy.amplifiers)
		return 0;

	/* Go on after an error, the loop has to be off in any case */
	err = bcm4360_phy_hold_amplifiers(bcm);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		report->index[c] =
			FIELD_GET(PHY_TX_GAIN_INDEX_NOW,
				  bcm4360_phy_read(bcm,
						   PHY_CHAIN(PHY_TX_GAIN_INDEX,
							     c)));
	report->has_index = true;

	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL, PHY_TX_POWER_CTL_ENABLE);
	if (bcm4360_phy_read(bcm, PHY_TX_POWER_CTL) & PHY_TX_POWER_CTL_ENABLE)
		err = bcm4360_error(bcm, -EIO,
				    "the power loop cannot be turned off");

	return err;
}
