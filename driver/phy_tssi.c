// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Reading of the power detectors without a signal
 *
 * The loop that controls the transmit power needs to know what the detectors
 * read while the power amplifiers are on and get no signal. So turn them on
 * for a moment: play a tone that consists of a single sample of 0, with the
 * gain of the transmitter at 0. All of this is read back before the amplifiers
 * can turn on.
 */

#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/minmax.h>
#include <linux/preempt.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

/*
 * A single reading would be enough for the power loop. More of them show if the
 * detector works, and how much it varies.
 */
#define NUM_READINGS_SHIFT		6

/* The converter has 10 bits with a sign */
#define READING_MIN			(-512)
#define READING_MAX			511

/* Distance to the end of the table with the power for each reading */
#define TABLE_MARGIN			8

/* A front-end whose detectors read too low */
#define PDET_GAIN_CORRECTED		25
#define FEM_SUBTYPE_CORRECTED		5
#define READING_CORRECTION		15

#define SETTLE_US			100
#define TONE_DELAY_US			15
#define TONE_TIMEOUT_US			1000
#define TONE_POLL_US			10

/*
 * The measurement takes about 1.5 ms. A longer one has been interrupted by
 * something, or the device does not respond, and is given up.
 */
#define MAX_TIME_US			10000

#define ALL_CHAINS			GENMASK(BCM4360_PHY_CHAINS - 1, 0)
#define TONE_CHAINS			(FIELD_PREP(PHY_RFSEQ_CHAINS_TX, \
						    ALL_CHAINS) | \
					 FIELD_PREP(PHY_RFSEQ_CHAINS_SWITCH, \
						    ALL_CHAINS))

/* Entry of the RF sequencer table with a setting for the radio */
#define RFSEQ_ENTRY_17E(c)		(0x17e + 0x10 * (c))
#define  RFSEQ_ENTRY_17E_LOW		GENMASK(2, 0)

/* One sample of 0 */
static const u32 tone_samples[] = { 0 };
static const struct bcm4360_phytab tone_tab =
	PHYTAB_DATA(PHYTAB_SAMPLES, 32, 0, tone_samples);

/* Set the gain of the transmitter to 0, and then make this effective */
static const struct bcm4360_reg_op mute_phy[] = {
	REG_WRITE(PHY_TX_GAIN_732, 0x0000),
	REG_WRITE(PHY_TX_GAIN_733, 0x0000),
	REG_WRITE(PHY_TX_GAIN_747, 0x0000),
	REG_CLEAR(PHY_TX_GAIN_734, PHY_TX_GAIN_734_BITS3_5),
	REG_SET(PHY_OVERRIDE_ENABLE_722, PHY_OVERRIDE_ENABLE_722_BIT0),
	REG_SET(PHY_OVERRIDE_ENABLE_722, PHY_OVERRIDE_ENABLE_722_BIT3),
};

static const u16 mute_tables[] = { 0x63, 0x73 };
#define MUTE_TABLE(i, c)		(mute_tables[i] + 4 * (c))

/*
 * Settings as they were before. There is a value for each change, so that
 * undoing them in reverse order restores everything.
 */
struct mute_saved {
	u16 chains;
	u16 phy[BCM4360_PHY_CHAINS][ARRAY_SIZE(mute_phy)];
	u16 gain[BCM4360_PHY_CHAINS][ARRAY_SIZE(mute_tables)];
	u16 radio_04e[BCM4360_PHY_CHAINS];
	u16 radio_166[BCM4360_PHY_CHAINS];
};

/**
 * bcm4360_idle_add() - take a reading of a detector into account
 * @detector: sums, which are 0 before the first reading
 * @reg: value of the register with the result of the converter
 */
void bcm4360_idle_add(struct bcm4360_idle_detector *detector, u16 reg)
{
	s16 val = sign_extend32(FIELD_GET(PHY_DETECTOR_VALUE_DATA, reg), 9);

	if (!detector->num || val < detector->min)
		detector->min = val;
	if (!detector->num || val > detector->max)
		detector->max = val;
	detector->sum += val;
	detector->num++;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_idle_add);

/**
 * bcm4360_idle_limit() - calculate how high a detector may read when idle
 * @est_power: power that belongs to each reading, see &struct bcm4360_txpower;
 *	bcm4360_est_power() makes sure that it does not rise
 * @target: power for the power loop
 *
 * A signal raises the reading, and the power loop looks up the power in the
 * entry (1025 + idle - reading) / 8 of the table, where idle is the reading
 * without a signal. At the highest possible reading this is (514 + idle) / 8.
 * The loop cannot see more power than that entry has. If this was less than the
 * target, the loop would raise the gain to its maximum.
 *
 * Return: the highest usable value. If no value is usable, this is lower than
 * any reading.
 */
int bcm4360_idle_limit(const u16 *est_power, u8 target)
{
	int i;

	/* The entry for the lowest power that is not below the target */
	for (i = BCM4360_NUM_EST_POWER - 1; i >= 0; i--)
		if ((s8)est_power[i] >= target)
			break;

	/* The scale needs a negative value in any case */
	return min(8 * (i - TABLE_MARGIN) - 514, -1);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_idle_limit);

/**
 * bcm4360_idle_finish() - calculate the average of the readings
 * @detector: the readings; the result is stored there as well
 * @board: board data
 * @limit: see bcm4360_idle_limit()
 *
 * A reading at the end of the range does not tell how far the signal is outside
 * of it. The result is not valid then, and neither if readings are missing or
 * the tone has ended before the last one. A detector that is not connected and
 * reads something in between is not found. This is only possible with a signal.
 */
void bcm4360_idle_finish(struct bcm4360_idle_detector *detector,
			 const struct bcm4360_board *board, int limit)
{
	int value = detector->sum >> NUM_READINGS_SHIFT;

	if (board->fem_2g.pdet_gain == PDET_GAIN_CORRECTED &&
	    FIELD_GET(BCM4360_BFL3_FEM_SUBTYPE, board->boardflags3) ==
	    FEM_SUBTYPE_CORRECTED)
		value += READING_CORRECTION;

	detector->value = value;
	detector->limit = limit;
	detector->valid = detector->num == BIT(NUM_READINGS_SHIFT) &&
			  detector->played && detector->min > READING_MIN &&
			  detector->max < READING_MAX && value <= limit;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_idle_finish);

/* Also lets all chains take part in what the RF sequencer does */
static void idle_mute(struct bcm4360 *bcm, struct mute_saved *saved)
{
	unsigned int c, i;
	u16 access, reg;

	saved->chains = bcm4360_phy_read(bcm, PHY_RFSEQ_CHAINS);
	bcm4360_phy_update(bcm, PHY_RFSEQ_CHAINS,
			   PHY_RFSEQ_CHAINS_TX | PHY_RFSEQ_CHAINS_SWITCH,
			   TONE_CHAINS);

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		for (i = 0; i < ARRAY_SIZE(mute_phy); i++) {
			reg = PHY_CHAIN(mute_phy[i].reg, c);
			saved->phy[c][i] = bcm4360_phy_read(bcm, reg);
			bcm4360_phy_update(bcm, reg, mute_phy[i].mask,
					   mute_phy[i].value);
		}
		for (i = 0; i < ARRAY_SIZE(mute_tables); i++) {
			saved->gain[c][i] =
				bcm4360_phytab_read16(bcm, PHYTAB_TX_COEFF,
						      MUTE_TABLE(i, c));
			bcm4360_phytab_write16(bcm, PHYTAB_TX_COEFF,
					       MUTE_TABLE(i, c), 0);
		}

		reg = RADIO_CHAIN(RADIO_TX_REG_04E, c);
		saved->radio_04e[c] = bcm4360_radio_read(bcm, reg);
		i = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ,
					  RFSEQ_ENTRY_17E(c));
		bcm4360_radio_update(bcm, reg, RADIO_TX_REG_04E_BITS9_11,
				     FIELD_PREP(RADIO_TX_REG_04E_BITS9_11,
						i & RFSEQ_ENTRY_17E_LOW));
		reg = RADIO_CHAIN(RADIO_TX_REG_166, c);
		saved->radio_166[c] = bcm4360_radio_read(bcm, reg);
		bcm4360_radio_set(bcm, reg, RADIO_TX_REG_166_BIT1);
	}
	bcm4360_phytab_write(bcm, &tone_tab);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	fsleep(SETTLE_US);
}

static void idle_unmute(struct bcm4360 *bcm, const struct mute_saved *saved)
{
	unsigned int c;
	u16 access;
	int i;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_radio_write(bcm, RADIO_CHAIN(RADIO_TX_REG_166, c),
				    saved->radio_166[c]);
		bcm4360_radio_write(bcm, RADIO_CHAIN(RADIO_TX_REG_04E, c),
				    saved->radio_04e[c]);
		for (i = 0; i < ARRAY_SIZE(mute_tables); i++)
			bcm4360_phytab_write16(bcm, PHYTAB_TX_COEFF,
					       MUTE_TABLE(i, c),
					       saved->gain[c][i]);
		for (i = ARRAY_SIZE(mute_phy) - 1; i >= 0; i--)
			bcm4360_phy_write(bcm, PHY_CHAIN(mute_phy[i].reg, c),
					  saved->phy[c][i]);
	}
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	bcm4360_phy_write(bcm, PHY_RFSEQ_CHAINS, saved->chains);
}

static void tone_prepare(struct bcm4360 *bcm)
{
	udelay(TONE_DELAY_US);
	/* Probably clears itself. If not, the tone would end at once. */
	if (bcm4360_phy_read(bcm, PHY_TONE_CTL) & PHY_TONE_CTL_STOP)
		bcm4360_phy_clear(bcm, PHY_TONE_CTL, PHY_TONE_CTL_STOP);
	bcm4360_phy_clear(bcm, PHY_TONE_REG_471, PHY_TONE_REG_471_BIT0);
	bcm4360_phy_write(bcm, PHY_TONE_LAST_SAMPLE,
			  ARRAY_SIZE(tone_samples) - 1);
	bcm4360_phy_write(bcm, PHY_TONE_LOOPS, PHY_TONE_LOOPS_ENDLESS);
	bcm4360_phy_write(bcm, PHY_TONE_WAIT, PHY_TONE_WAIT_VALUE);
}

/* Does not sleep and does not report errors, see idle_read_all() */
static int tone_start(struct bcm4360 *bcm)
{
	u16 mode, access, val;
	int err;

	mode = bcm4360_phy_set_saved(bcm, PHY_RFSEQ_MODE, PHY_RFSEQ_MODE_BIT0);
	bcm4360_phy_clear(bcm, PHY_TONE_CTL, PHY_TONE_CTL_BIT2);
	bcm4360_phy_clear(bcm, PHY_TONE_CTL, PHY_TONE_CTL_START);
	bcm4360_phy_clear(bcm, PHY_IQ_CAL_CTL, PHY_IQ_CAL_CTL_TONE);

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	bcm4360_phy_set(bcm, PHY_TONE_CTL, PHY_TONE_CTL_START);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	err = read_poll_timeout_atomic(bcm4360_phy_read, val,
				       val == U16_MAX ||
				       !(val & PHY_RFSEQ_RX2TX),
				       TONE_POLL_US, TONE_TIMEOUT_US, false,
				       bcm, PHY_RFSEQ_STATUS);
	if (val == U16_MAX)
		return -EIO;
	if (err)
		return err;
	bcm4360_phy_write(bcm, PHY_RFSEQ_MODE, mode);

	return 0;
}

static int tone_stop(struct bcm4360 *bcm)
{
	u16 status = bcm4360_phy_read(bcm, PHY_TONE_STATUS);
	int err;

	if (status & PHY_TONE_STATUS_PLAYING)
		bcm4360_phy_set(bcm, PHY_TONE_CTL, PHY_TONE_CTL_STOP);
	if (status & PHY_TONE_STATUS_IQ_CAL)
		bcm4360_phy_clear(bcm, PHY_IQ_CAL_CTL, PHY_IQ_CAL_CTL_TONE_ON);
	bcm4360_phy_clear(bcm, PHY_TONE_CTL, PHY_TONE_CTL_BIT2);

	err = bcm4360_phy_poll(bcm, PHY_TONE_STATUS,
			       PHY_TONE_STATUS_PLAYING | PHY_TONE_STATUS_IQ_CAL,
			       0, TONE_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "the tone does not stop, status 0x%04x",
				     bcm4360_phy_read(bcm, PHY_TONE_STATUS));

	return bcm4360_phy_cca_reset(bcm);
}

/* Without a gain and a signal there is no output, whatever else is wrong */
static bool idle_is_mute(struct bcm4360 *bcm)
{
	struct bcm4360_phy_checks *checks = &bcm->phy.tx_report.mute;
	unsigned int c, i;
	u16 access, want;

	checks->num = 0;
	bcm4360_phy_check_reg(bcm, checks, "length of the tone",
			      PHY_TONE_LAST_SAMPLE, U16_MAX,
			      ARRAY_SIZE(tone_samples) - 1);
	bcm4360_phy_check_reg(bcm, checks, "repetitions of the tone",
			      PHY_TONE_LOOPS, U16_MAX, PHY_TONE_LOOPS_ENDLESS);
	bcm4360_phy_check_reg(bcm, checks, "start of the tone", PHY_TONE_WAIT,
			      U16_MAX, PHY_TONE_WAIT_VALUE);
	bcm4360_phy_check_reg(bcm, checks, "start of the tone",
			      PHY_TONE_REG_471, PHY_TONE_REG_471_BIT0, 0);
	bcm4360_phy_check_reg(bcm, checks, "chains", PHY_RFSEQ_CHAINS,
			      PHY_RFSEQ_CHAINS_TX | PHY_RFSEQ_CHAINS_SWITCH,
			      TONE_CHAINS);

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	bcm4360_phytab_check(bcm, checks, "sample", &tone_tab);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_check_reg(bcm, checks, "gain of 0, on",
				      PHY_CHAIN(PHY_OVERRIDE_ENABLE_722, c),
				      PHY_OVERRIDE_ENABLE_722_BIT0 |
				      PHY_OVERRIDE_ENABLE_722_BIT3,
				      PHY_OVERRIDE_ENABLE_722_BIT0 |
				      PHY_OVERRIDE_ENABLE_722_BIT3);
		bcm4360_phy_check_reg(bcm, checks, "gain",
				      PHY_CHAIN(PHY_TX_GAIN_732, c), U16_MAX,
				      0);
		bcm4360_phy_check_reg(bcm, checks, "gain",
				      PHY_CHAIN(PHY_TX_GAIN_733, c), U16_MAX,
				      0);
		bcm4360_phy_check_reg(bcm, checks, "gain",
				      PHY_CHAIN(PHY_TX_GAIN_747, c), U16_MAX,
				      0);
		bcm4360_phy_check_reg(bcm, checks, "gain",
				      PHY_CHAIN(PHY_TX_GAIN_734, c),
				      PHY_TX_GAIN_734_BITS3_5, 0);
		for (i = 0; i < ARRAY_SIZE(mute_tables); i++)
			bcm4360_phy_checks_add(checks,
					       &(struct bcm4360_phy_check) {
				.name = "gain in the baseband",
				.got = bcm4360_phytab_read16(bcm,
							     PHYTAB_TX_COEFF,
							     MUTE_TABLE(i, c)),
			});

		want = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ,
					     RFSEQ_ENTRY_17E(c));
		bcm4360_radio_check_reg(bcm, checks, "gain",
					RADIO_CHAIN(RADIO_TX_REG_04E, c),
					RADIO_TX_REG_04E_BITS9_11,
					FIELD_PREP(RADIO_TX_REG_04E_BITS9_11,
						   want & RFSEQ_ENTRY_17E_LOW));
		bcm4360_radio_check_reg(bcm, checks, "gain of 0, on",
					RADIO_CHAIN(RADIO_TX_REG_166, c),
					RADIO_TX_REG_166_BIT1,
					RADIO_TX_REG_166_BIT1);
		/* If held off, the amplifiers would not take part */
		bcm4360_phy_check_reg(bcm, checks, "amplifier",
				      PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				      PHY_SWITCH_OVERRIDE_AMPLIFIER, 0);
	}
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	return bcm4360_phy_checks_pass(checks);
}

/* Returns false if it takes too long */
static bool idle_read_chain(struct bcm4360 *bcm, unsigned int c,
			    struct bcm4360_idle_detector *detector,
			    ktime_t start)
{
	unsigned int i;

	udelay(SETTLE_US);
	bcm4360_phy_hold_converters(bcm);
	udelay(SETTLE_US);
	bcm4360_phy_write(bcm, PHY_SENSOR_SELECT, PHY_SENSOR_SELECT_CHAIN(c));
	bcm4360_phy_set(bcm, PHY_SENSOR_CTL, PHY_SENSOR_CTL_ENABLE);

	for (i = 0; i < BIT(NUM_READINGS_SHIFT); i++) {
		if (ktime_us_delta(ktime_get(), start) > MAX_TIME_US)
			return false;
		/* Belongs to each reading of the detector, its value does not */
		bcm4360_phy_read(bcm, PHY_SENSOR_VALUE);
		bcm4360_idle_add(detector,
				 bcm4360_phy_read(bcm, PHY_DETECTOR_VALUE));
	}
	detector->played = bcm4360_phy_read(bcm, PHY_TONE_STATUS) &
			   PHY_TONE_STATUS_PLAYING;

	return true;
}

/* Returns an error if the tone does not start */
static int idle_read_all(struct bcm4360 *bcm, struct bcm4360_idle *idle,
			 ktime_t start)
{
	unsigned int c;
	int err;

	err = tone_start(bcm);
	if (err)
		return err;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		if (!idle_read_chain(bcm, c, &idle->detector[c], start))
			break;

	return 0;
}

/*
 * The only part in which the amplifiers can be on. They are held off again
 * before anything else is done, also after an error.
 *
 * Another task could delay this by any time, so do not let it run on this CPU.
 * Interrupts stay enabled, because they take much less time than MAX_TIME_US,
 * and other devices would have to wait. This is no guarantee: software cannot
 * limit the time if the CPU itself stops, for example for the firmware of the
 * computer. The amplifiers are then on for longer, but still without a signal.
 */
static int idle_read(struct bcm4360 *bcm, struct bcm4360_idle *idle)
{
	int err = 0, err_hold, err_stop;
	ktime_t start;
	bool released;

	preempt_disable();
	start = ktime_get();
	released = bcm4360_phy_release_amplifiers(bcm);
	if (released)
		err = idle_read_all(bcm, idle, start);
	err_hold = bcm4360_phy_hold_amplifiers(bcm);
	idle->time_us = ktime_us_delta(ktime_get(), start);
	preempt_enable();

	if (!released)
		return err_hold;
	if (err)
		err = bcm4360_error(bcm, err, "the tone does not start");
	err_stop = tone_stop(bcm);

	return err ?: err_hold ?: err_stop;
}

/**
 * bcm4360_phy_measure_idle() - read the power detectors without a signal
 * @bcm: the device, after bcm4360_phy_set_tx_power()
 * @power: the same settings as there
 * @idle: result; check if it is valid
 *
 * Turns the power amplifiers on for about 1.5 ms, but without a signal. To be
 * called only if the card may transmit on the channel. The result is for this
 * channel and the current gain of the detectors.
 *
 * The MAC must be suspended and the power loop off. May sleep.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error, the PHY needs a reset.
 */
int bcm4360_phy_measure_idle(struct bcm4360 *bcm,
			     const struct bcm4360_txpower *power,
			     struct bcm4360_idle *idle)
{
	u16 sensor_ctl, sensor_select;
	struct mute_saved saved;
	unsigned int c;
	int err;

	memset(idle, 0, sizeof(*idle));
	err = bcm4360_phy_check_tuned(bcm);
	if (err)
		return err;
	if (bcm4360_phy_read(bcm, PHY_TX_POWER_CTL) & PHY_TX_POWER_CTL_ENABLE)
		return bcm4360_error(bcm, -EBUSY,
				     "the power loop is on during a measurement");

	err = bcm4360_phy_hold_receiver(bcm);
	if (err)
		return err;
	idle_mute(bcm, &saved);
	/* Once more, as before each tone */
	err = bcm4360_phy_cca_reset(bcm);
	if (err)
		return err;
	sensor_ctl = bcm4360_phy_read(bcm, PHY_SENSOR_CTL);
	sensor_select = bcm4360_phy_read(bcm, PHY_SENSOR_SELECT);
	tone_prepare(bcm);

	idle->mute = idle_is_mute(bcm);
	if (idle->mute)
		err = idle_read(bcm, idle);
	/* The transmitter stays mute until the reset */
	if (err)
		return err;

	idle_unmute(bcm, &saved);
	bcm4360_phy_write(bcm, PHY_SENSOR_SELECT, sensor_select);
	bcm4360_phy_write(bcm, PHY_SENSOR_CTL, sensor_ctl);
	bcm4360_phy_release_receiver(bcm, bcm->phy.chan.is_5ghz);
	if (!bcm4360_is_present(bcm))
		return -ENODEV;

	idle->valid = idle->time_us <= MAX_TIME_US;
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_idle_finish(&idle->detector[c], &bcm->board,
				    bcm4360_idle_limit(power->est_power[c],
						       power->target[c]));
		idle->valid &= idle->detector[c].valid;
	}

	return 0;
}
