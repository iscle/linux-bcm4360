// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Conditions for transmission
 *
 * Nothing in the card is known to keep it from sending with too much power,
 * while it is too hot, or while the computer cannot supply enough current. The
 * driver has to do that. Each condition counts as unmet until a check has
 * passed, and the MAC is enabled only after transmission has been stopped or if
 * all conditions are met.
 *
 * The external power amplifiers and the loop that controls the power are on
 * only while all conditions are met.
 *
 * At the moment the driver only receives, see rxonly.c. So the conditions are
 * never all met, because no channel is allowed. The other ones are checked
 * nevertheless, except for the power loop, which depends on them.
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/limits.h>
#include <linux/minmax.h>
#include <linux/seq_file.h>
#include <kunit/visibility.h>
#include <net/cfg80211.h>

#include "bcm4360.h"
#include "chan.h"
#include "phy_internal.h"
#include "txguard.h"

/* The limits for the temperature and the power are known for this board only */
#define BOARD_TYPE_KNOWN		0x0117
#define SUBBAND5G_VERSION_KNOWN		4
#define PA_BW_VERSION_KNOWN		0

/*
 * Temperatures in degrees C. This board could become hotter, but the limit has
 * to be below the 116 degrees that a sensor without a signal seems to show.
 */
#define TEMP_LIMIT			98
#define TEMP_HYSTERESIS_DEFAULT		5

/* Times in seconds */
#define TEMP_PERIOD_DEFAULT		10
#define TEMP_PERIOD_HOT			1
#define OVERHEATED_TIME			13

/* Input with which the computer asks for less power. It is low then. */
#define GPIO_SUPPLY			BIT(2)

/* The order in which transmit FIFOs have to be stopped */
static const u8 stop_fifos[] = { 1, 3, 0, 2, 4 };
#define STOP_TIMEOUT_US			80000
#define STOP_POLL_US			10

/* Entry of the address match table that lets the MAC answer frames */
#define AMT_ENTRY_ANSWER		0x3f

/*
 * Chains for the frames of the MAC itself: CCK, OFDM, one stream, two streams,
 * and HT or VHT. Only the first chain is used, so that two streams are not
 * possible. The last word must not be 0.
 */
static const u16 mac_tx_chains[D11_SHM_NUM_TX_CHAINS] = { 1, 1, 1, 0, 1 };
#define NUM_TX_CHAINS			1

/*
 * Where the MAC has its settings for the answers at each legacy rate: an entry
 * of the tables in the shared memory, and the address that it must contain. The
 * index in the tables is the code of the rate in the PLCP header.
 */
static const struct {
	u16 entry;
	u16 block;
} mac_rates[] = {
	{ D11_SHM_CCK_RATE(0xa), 0x524 },	/* 1 Mbit/s */
	{ D11_SHM_CCK_RATE(0x4), 0x532 },
	{ D11_SHM_CCK_RATE(0x7), 0x540 },
	{ D11_SHM_CCK_RATE(0xe), 0x54e },
	{ D11_SHM_OFDM_RATE(0xb), 0x4d4 },	/* 6 Mbit/s */
	{ D11_SHM_OFDM_RATE(0xf), 0x4de },
	{ D11_SHM_OFDM_RATE(0xa), 0x4e8 },
	{ D11_SHM_OFDM_RATE(0xe), 0x4f2 },
	{ D11_SHM_OFDM_RATE(0x9), 0x4fc },
	{ D11_SHM_OFDM_RATE(0xd), 0x506 },
	{ D11_SHM_OFDM_RATE(0x8), 0x510 },
	{ D11_SHM_OFDM_RATE(0xc), 0x51a },
};

/* The same order as in struct bcm4360_txpower */
static_assert(ARRAY_SIZE(mac_rates) == BCM4360_TXRATE_MCS);

/* All conditions, and those that depend on the channel */
#define CONDITIONS_ALL			GENMASK(BCM4360_NUM_TX_CONDITIONS - 1, 0)
#define CONDITIONS_CHANNEL		(BIT(BCM4360_TX_CHANNEL) | \
					 BIT(BCM4360_TX_POWER) | \
					 BIT(BCM4360_TX_PHY) | \
					 BIT(BCM4360_TX_MAC) | \
					 BIT(BCM4360_TX_LOOP))

/**
 * bcm4360_tx_board_known() - check that the limits of a board are known
 * @board: board data
 *
 * Return: true if the board data are complete and the limits in the driver are
 * right for the board.
 */
bool bcm4360_tx_board_known(const struct bcm4360_board *board)
{
	return board->board_type == BOARD_TYPE_KNOWN &&
	       board->subband5g_version == SUBBAND5G_VERSION_KNOWN &&
	       board->pa_bw_version == PA_BW_VERSION_KNOWN &&
	       board->fem_2g.pdet_gain < BCM4360_NUM_PDET_GAINS &&
	       board->fem_5g.pdet_gain < BCM4360_NUM_PDET_GAINS &&
	       !(board->boardflags3 & (BCM4360_BFL3_PA_BW_WORDS |
				       BCM4360_BFL3_PDET_BOARD |
				       BCM4360_BFL3_TX_GAIN)) &&
	       bcm4360_board_has_fem_data(board);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_board_known);

/**
 * bcm4360_tx_channel_allowed() - check that a channel can be used to transmit
 * @chandef: the channel
 *
 * The driver can neither detect a radar nor tell that another station is
 * allowed to use the channel. Channel 14 may be for CCK only, which is not worth
 * a special case.
 *
 * Return: true if the card may transmit on the channel at any time.
 */
bool bcm4360_tx_channel_allowed(const struct cfg80211_chan_def *chandef)
{
	if (chandef->width != NL80211_CHAN_WIDTH_20_NOHT &&
	    chandef->width != NL80211_CHAN_WIDTH_20)
		return false;

	return !(chandef->chan->flags & (IEEE80211_CHAN_DISABLED |
					 IEEE80211_CHAN_NO_IR |
					 IEEE80211_CHAN_RADAR |
					 IEEE80211_CHAN_NO_OFDM));
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_channel_allowed);

/**
 * bcm4360_tx_supply_ok() - check that the computer allows full power
 * @gpio_in: value of the GPIO lines
 * @gpio_outen: lines that the chip drives
 *
 * Return: false if the computer asks for less power, if the line for that is
 * not an input, or if the chip does not respond.
 */
bool bcm4360_tx_supply_ok(u32 gpio_in, u32 gpio_outen)
{
	return gpio_in != U32_MAX && (gpio_in & GPIO_SUPPLY) &&
	       !(gpio_outen & GPIO_SUPPLY);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_supply_ok);

/**
 * bcm4360_temp_hysteresis() - how far the chip has to cool down
 * @board: board data
 *
 * Return: distance to the limit in degrees C.
 */
unsigned int bcm4360_temp_hysteresis(const struct bcm4360_board *board)
{
	return board->temps_hysteresis ?: TEMP_HYSTERESIS_DEFAULT;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_temp_hysteresis);

/**
 * bcm4360_temp_period() - time until the next temperature reading
 * @board: board data
 * @hot: the chip is too hot
 *
 * Return: the time in seconds.
 */
unsigned int bcm4360_temp_period(const struct bcm4360_board *board, bool hot)
{
	if (hot)
		return TEMP_PERIOD_HOT;

	return board->temps_period ?: TEMP_PERIOD_DEFAULT;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_temp_period);

/**
 * bcm4360_heat_update() - decide if the chip is too hot
 * @heat: state, which is changed
 * @temp: new temperature reading
 * @hysteresis: see bcm4360_temp_hysteresis()
 * @now: current time in jiffies
 *
 * A failed reading counts as hot, because nothing else protects the chip. It
 * says nothing about the temperature, so any reading below the limit ends this,
 * while a chip that was hot has to cool down by @hysteresis.
 */
void bcm4360_heat_update(struct bcm4360_heat *heat,
			 const struct bcm4360_temperature *temp,
			 unsigned int hysteresis, unsigned long now)
{
	if (!temp->valid) {
		heat->hot = true;
	} else if (temp->celsius >= TEMP_LIMIT) {
		heat->hot = true;
		heat->measured = true;
	} else if (!heat->measured ||
		   temp->celsius <= TEMP_LIMIT - (int)hysteresis) {
		heat->hot = false;
		heat->measured = false;
	}

	if (!heat->hot) {
		heat->timed = false;
	} else if (!heat->timed) {
		heat->timed = true;
		heat->since = now;
	}
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_heat_update);

/**
 * bcm4360_heat_is_lasting() - check if the chip does not cool down
 * @heat: state
 * @now: current time in jiffies
 *
 * Return: true if it does not help to stop transmission, so that the card has
 * to be turned off.
 */
bool bcm4360_heat_is_lasting(const struct bcm4360_heat *heat, unsigned long now)
{
	return heat->timed &&
	       time_after_eq(now, heat->since + OVERHEATED_TIME * HZ);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_heat_is_lasting);

/**
 * bcm4360_tx_limits() - find the limits that do not come from the board
 * @board: board data
 * @chan: the channel, with the limit of the regulatory domain
 * @user: limit from mac80211 in dBm
 * @limits: result
 */
void bcm4360_tx_limits(const struct bcm4360_board *board,
		       const struct ieee80211_channel *chan, int user,
		       struct bcm4360_txpower_limits *limits)
{
	int gain = bcm4360_antenna_gain(board,
					chan->band == NL80211_BAND_5GHZ);

	/* Without the gain, no power is known to be within the limit */
	if (gain < 0)
		limits->regulatory = BCM4360_TXPOWER(S8_MIN);
	else
		limits->regulatory = bcm4360_regulatory_limit(chan->max_power,
							      gain,
							      NUM_TX_CHAINS);
	/* 0 until mac80211 has set it, which is too low to transmit */
	limits->user = BCM4360_TXPOWER(clamp(user, S8_MIN, S8_MAX));
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_limits);

/**
 * bcm4360_tx_fifos_known() - check for bits with an unknown meaning
 * @pending: value of the register that shows which transmit FIFOs have work
 *
 * Return: false if there is a bit that belongs to none of the FIFOs. It would
 * not be possible to tell if the MAC has anything left to send.
 */
bool bcm4360_tx_fifos_known(u32 pending)
{
	return !(pending & ~D11_TX_FIFO_PENDING_FIFOS);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_fifos_known);

static void txguard_set(struct bcm4360 *bcm, enum bcm4360_tx_condition cond,
			bool met)
{
	if (met)
		__clear_bit(cond, &bcm->tx.unmet);
	else
		__set_bit(cond, &bcm->tx.unmet);
}

static bool txguard_is_met(const struct bcm4360 *bcm,
			   enum bcm4360_tx_condition cond)
{
	return !test_bit(cond, &bcm->tx.unmet);
}

/**
 * bcm4360_txguard_reset() - forget all checks
 * @bcm: the device, whose 802.11 core is being started
 *
 * That the chip was too hot is not forgotten, and neither is since when. Errors
 * that come again and again would hide it otherwise.
 */
void bcm4360_txguard_reset(struct bcm4360 *bcm)
{
	bcm->tx.unmet = CONDITIONS_ALL;
	bcm->tx.reported = 0;
	bcm->tx.temp.valid = false;

	txguard_set(bcm, BCM4360_TX_BOARD, bcm4360_tx_board_known(&bcm->board));
}

static int txguard_stop_loop(struct bcm4360 *bcm)
{
	txguard_set(bcm, BCM4360_TX_LOOP, false);
	bcm->tx.loop_tested = false;

	return bcm4360_phy_stop_loop(bcm);
}

/**
 * bcm4360_txguard_leave_channel() - forget the checks that are for one channel
 * @bcm: the device, before the channel is changed; the MAC must be suspended
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_txguard_leave_channel(struct bcm4360 *bcm)
{
	bcm->tx.unmet |= CONDITIONS_CHANNEL;
	bcm->tx.loop_failed = false;
	bcm->tx.idle = (struct bcm4360_idle) { };

	return txguard_stop_loop(bcm);
}

static void txguard_count(struct bcm4360 *bcm, bool right)
{
	bcm->tx.mac_checks++;
	if (!right)
		bcm->tx.mac_wrong++;
}

/* Write a word of the shared memory and check that it keeps the value */
static void txguard_write_word(struct bcm4360 *bcm, u16 offset, u16 value)
{
	bcm4360_shm_write(bcm, offset, value);
	txguard_count(bcm, bcm4360_shm_read(bcm, offset) == value);
}

/*
 * Check that the tables for the legacy rates have the addresses that the driver
 * expects. Otherwise nothing may be written there, and the initial values of
 * the MAC are missing.
 */
static bool txguard_check_rates(struct bcm4360 *bcm)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(mac_rates); i++)
		txguard_count(bcm, bcm4360_shm_read(bcm, mac_rates[i].entry) ==
				   mac_rates[i].block);

	return !bcm->tx.mac_wrong;
}

/* Set the power of the answers at a legacy rate */
static void txguard_write_rate(struct bcm4360 *bcm, unsigned int rate,
			       u8 offset)
{
	/* The address of a block is in units of 16 bit words */
	const u16 word = 2 * mac_rates[rate].block + D11_RATE_PHY_CTL1;
	u16 val = bcm4360_shm_read(bcm, word);

	val &= ~D11_PHY_CTL1_POWER_OFFSET;
	val |= FIELD_PREP(D11_PHY_CTL1_POWER_OFFSET, offset);
	txguard_write_word(bcm, word, val);
}

/* Tell the microcode how to send the frames that it makes itself */
static bool txguard_write_mac(struct bcm4360 *bcm,
			      const struct bcm4360_txpower *power)
{
	unsigned int i;
	u16 val;

	bcm->tx.mac_checks = 0;
	bcm->tx.mac_wrong = 0;

	if (!txguard_check_rates(bcm))
		return false;

	for (i = 0; i < ARRAY_SIZE(mac_tx_chains); i++)
		txguard_write_word(bcm, D11_SHM_TX_CHAINS(i), mac_tx_chains[i]);

	/* No pauses for a hot chip, because it does not transmit at all */
	txguard_write_word(bcm, D11_SHM_TX_PAUSE_CCK, 0);
	txguard_write_word(bcm, D11_SHM_TX_PAUSE_OFDM, 0);
	txguard_write_word(bcm, D11_SHM_TX_PAUSE_SELECT, 0);

	for (i = 0; i < ARRAY_SIZE(mac_rates); i++)
		txguard_write_rate(bcm, i, power->offset[i]);

	val = bcm4360_shm_read(bcm, D11_SHM_WORD_5DE);
	bcm4360_shm_write(bcm, D11_SHM_WORD_5DE, val & D11_SHM_WORD_5DE_KEEP);

	return !bcm->tx.mac_wrong;
}

/**
 * bcm4360_txguard_set_channel() - set the transmit power for a channel
 * @bcm: the device, after bcm4360_phy_set_channel()
 * @chandef: the channel
 *
 * Checks all conditions that depend on the channel. The MAC must be suspended.
 * The initial values of the band must have been written.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. It is not an error if a condition is not met.
 */
int bcm4360_txguard_set_channel(struct bcm4360 *bcm,
				const struct cfg80211_chan_def *chandef)
{
	struct bcm4360_txguard *tx = &bcm->tx;
	bool met;
	int err;

	err = bcm4360_txguard_leave_channel(bcm);
	if (err)
		return err;
	tx->chan_flags = chandef->chan->flags;
	txguard_set(bcm, BCM4360_TX_CHANNEL,
		    bcm4360_tx_channel_allowed(chandef));

	bcm4360_tx_limits(&bcm->board, chandef->chan, bcm->hw->conf.power_level,
			  &tx->limits);
	err = bcm4360_txpower_calc(&bcm->board, chandef->center_freq1,
				   chandef->chan->band == NL80211_BAND_5GHZ,
				   &tx->limits, &tx->power);
	txguard_set(bcm, BCM4360_TX_POWER, !err && tx->power.usable);

	err = bcm4360_phy_set_tx_power(bcm, &tx->power, &met);
	if (err)
		return bcm4360_error(bcm, err, "cannot set the transmit power");
	txguard_set(bcm, BCM4360_TX_PHY, met);
	/* Once is enough, a scan would repeat it for each channel */
	if (!met && !__test_and_set_bit(BCM4360_TX_PHY, &tx->reported))
		dev_warn(bcm->dev,
			 "the PHY does not keep the settings for the transmit power\n");

	met = txguard_write_mac(bcm, &tx->power);
	txguard_set(bcm, BCM4360_TX_MAC, met);
	if (!met && !__test_and_set_bit(BCM4360_TX_MAC, &tx->reported))
		dev_warn(bcm->dev,
			 "the MAC does not keep the settings for its own frames, %u of %u are wrong\n",
			 tx->mac_wrong, tx->mac_checks);

	return 0;
}

/**
 * bcm4360_txguard_limits_changed() - look for a change of the limits
 * @bcm: the device, after bcm4360_txguard_set_channel()
 * @chandef: the channel
 *
 * cfg80211 can change the limits of a channel while it is in use.
 *
 * Return: true if bcm4360_txguard_set_channel() has to be called again.
 */
bool bcm4360_txguard_limits_changed(struct bcm4360 *bcm,
				    const struct cfg80211_chan_def *chandef)
{
	struct bcm4360_txpower_limits limits;

	bcm4360_tx_limits(&bcm->board, chandef->chan, bcm->hw->conf.power_level,
			  &limits);

	return limits.regulatory != bcm->tx.limits.regulatory ||
	       limits.user != bcm->tx.limits.user ||
	       chandef->chan->flags != bcm->tx.chan_flags;
}

/* The readings show if it is the chip or the sensor */
static void txguard_warn_temperature(struct bcm4360 *bcm, const char *what)
{
	const struct bcm4360_temperature *temp = &bcm->tx.temp;
	const s16 *m0 = temp->reading[0], *m1 = temp->reading[1];

	dev_warn(bcm->dev,
		 "%s, %d degrees C from %d %d %d %d and %d %d %d %d\n",
		 what, temp->celsius, m0[0], m0[1], m0[2], m0[3], m1[0], m1[1],
		 m1[2], m1[3]);
}

/**
 * bcm4360_txguard_read_temperature() - check that the chip is not too hot
 * @bcm: the device, after bcm4360_phy_set_channel(); the MAC must be suspended
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. It is not an error if the chip is too hot or the reading is wrong.
 */
int bcm4360_txguard_read_temperature(struct bcm4360 *bcm)
{
	struct bcm4360_txguard *tx = &bcm->tx;
	bool was_hot = tx->heat.hot;
	int err;

	txguard_set(bcm, BCM4360_TX_TEMPERATURE, false);
	err = bcm4360_phy_read_temperature(bcm, &tx->temp);
	if (err)
		return bcm4360_error(bcm, err, "cannot read the temperature");

	tx->temp_time = jiffies;
	bcm4360_heat_update(&tx->heat, &tx->temp,
			    bcm4360_temp_hysteresis(&bcm->board), jiffies);
	txguard_set(bcm, BCM4360_TX_TEMPERATURE, !tx->heat.hot);

	if (tx->heat.hot && !was_hot && tx->temp.valid)
		txguard_warn_temperature(bcm, "the chip is too hot");
	else if (tx->heat.hot && !was_hot)
		txguard_warn_temperature(bcm, "the temperature reading is wrong");
	else if (!tx->heat.hot && was_hot)
		dev_info(bcm->dev, "the temperature is normal, %d degrees C\n",
			 tx->temp.celsius);

	return 0;
}

/**
 * bcm4360_txguard_temperature_due() - check if it is time for a reading
 * @bcm: the device
 *
 * Return: true if bcm4360_txguard_read_temperature() has to be called.
 */
bool bcm4360_txguard_temperature_due(const struct bcm4360 *bcm)
{
	const struct bcm4360_txguard *tx = &bcm->tx;

	return time_after_eq(jiffies,
			     tx->temp_time +
			     bcm4360_temp_period(&bcm->board, tx->heat.hot) *
			     HZ);
}

/**
 * bcm4360_txguard_check_supply() - see if the computer asks for less power
 * @bcm: the device. The MAC may run.
 *
 * Return: true if this has changed, so that the MAC has to be suspended and
 * enabled again.
 */
bool bcm4360_txguard_check_supply(struct bcm4360 *bcm)
{
	bool was_ok = txguard_is_met(bcm, BCM4360_TX_SUPPLY);
	bool ok;

	bcm->tx.supply = bcma_cc_read32(bcm->cc, BCMA_CC_GPIOIN);
	ok = bcm4360_tx_supply_ok(bcm->tx.supply,
				  bcma_cc_read32(bcm->cc, BCMA_CC_GPIOOUTEN));
	txguard_set(bcm, BCM4360_TX_SUPPLY, ok);

	if (!ok && !__test_and_set_bit(BCM4360_TX_SUPPLY, &bcm->tx.reported))
		dev_warn(bcm->dev, "the card must use less power, GPIO 0x%08x\n",
			 bcm->tx.supply);
	else if (ok && __test_and_clear_bit(BCM4360_TX_SUPPLY,
					    &bcm->tx.reported))
		dev_info(bcm->dev, "the card may use full power again\n");

	return ok != was_ok;
}

static u32 txguard_read_fifos(struct bcm4360 *bcm)
{
	bcm->tx.fifos = bcma_read32(bcm->core, D11_TX_FIFO_PENDING);

	return bcm->tx.fifos;
}

/**
 * bcm4360_txguard_stop() - stop everything that can transmit
 * @bcm: the device; the MAC must be awake and suspended
 *
 * This is for the FIFOs and the answers to received frames.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_txguard_stop(struct bcm4360 *bcm)
{
	unsigned int i;
	u32 val;
	int err;

	for (i = 0; i < ARRAY_SIZE(stop_fifos); i++)
		bcma_set32(bcm->core, D11_DMA_TX(stop_fifos[i]) + D11_DMA_CTL,
			   D11_DMA_CTL_TX_SUSPEND);

	err = read_poll_timeout(txguard_read_fifos, val,
				!(val & D11_TX_FIFO_PENDING_FIFOS) ||
				val == U32_MAX,
				STOP_POLL_US, STOP_TIMEOUT_US, false, bcm);
	/* The answers do not depend on the FIFOs, so stop them in any case */
	bcm4360_amt_clear_entry(bcm, AMT_ENTRY_ANSWER);
	if (val == U32_MAX)
		err = -EIO;
	if (err)
		return bcm4360_error(bcm, err,
				     "the transmit FIFOs 0x%x do not stop",
				     val);
	bcm->tx.num_stops++;

	return 0;
}

/**
 * bcm4360_txguard_rest() - stop transmission although it is allowed
 * @bcm: the device, after bcm4360_txguard_enforce(), which has turned the power
 *	loop on; the MAC is suspended
 *
 * The loop stays off until a condition has changed, so that the amplifiers are
 * not turned on for a test each time the MAC is enabled.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. The MAC must not be enabled after an error.
 */
int bcm4360_txguard_rest(struct bcm4360 *bcm)
{
	int err;

	err = txguard_stop_loop(bcm);
	if (err)
		return err;
	bcm->tx.loop_tested = true;

	return bcm4360_txguard_stop(bcm);
}

/* True if nothing but the power loop is missing */
static bool txguard_is_ready(const struct bcm4360 *bcm)
{
	return !(bcm->tx.unmet & ~BIT(BCM4360_TX_LOOP));
}

static void txguard_warn_loop(struct bcm4360 *bcm)
{
	const struct bcm4360_idle *idle = &bcm->tx.idle;
	const struct bcm4360_idle_detector *d = idle->detector;
	const char *reason;

	if (!idle->mute)
		reason = "the transmitter is not silent";
	else if (!d[0].num)
		reason = "the amplifiers cannot be turned on";
	else if (!idle->valid)
		reason = "the readings of the detectors are wrong";
	else
		reason = "it does not keep its settings";

	dev_warn(bcm->dev,
		 "the power loop stays off, %s; detectors without a signal: %d (%d to %d), %d (%d to %d); limits %d %d\n",
		 reason, d[0].value, d[0].min, d[0].max, d[1].value, d[1].min,
		 d[1].max, d[0].limit, d[1].limit);
}

/*
 * Turn the power loop on. For the measurement before that, the amplifiers are
 * on for a moment.
 */
static int txguard_start_loop(struct bcm4360 *bcm)
{
	struct bcm4360_txguard *tx = &bcm->tx;
	bool met = false;
	int err;

	err = bcm4360_phy_measure_idle(bcm, &tx->power, &tx->idle);
	if (err)
		return err;

	if (tx->idle.valid) {
		/* This may have changed because of the amplifiers */
		bcm4360_txguard_check_supply(bcm);
		err = bcm4360_txguard_read_temperature(bcm);
		if (err)
			return err;
		if (!txguard_is_ready(bcm))
			return 0;

		err = bcm4360_phy_start_loop(bcm, &tx->power, &tx->idle, &met);
		if (err)
			return err;
	}

	txguard_set(bcm, BCM4360_TX_LOOP, met);
	tx->loop_failed = !met;
	if (!met && !__test_and_set_bit(BCM4360_TX_LOOP, &tx->reported))
		txguard_warn_loop(bcm);

	return 0;
}

/**
 * bcm4360_txguard_enforce() - stop transmission unless it is allowed
 * @bcm: the device, before the MAC is enabled; the MAC is suspended
 *
 * This is the only place that decides if the card may transmit. To stop it
 * after a condition has changed, suspend the MAC and enable it again.
 *
 * Also turns the power loop on if nothing else is missing, and off if anything
 * is. It is not turned on again if it has failed on this channel, or after
 * bcm4360_txguard_rest().
 *
 * Return: 0, or a negative error code if transmission cannot be stopped. The
 * MAC must not be enabled then. Errors have been reported, except for -ENODEV.
 */
int bcm4360_txguard_enforce(struct bcm4360 *bcm)
{
	int err = 0;
	bool known = bcm4360_tx_fifos_known(txguard_read_fifos(bcm));

	txguard_set(bcm, BCM4360_TX_FIFOS, known);
	/* Does not matter for reception, unless the device is gone */
	if (!known && bcm->tx.fifos != U32_MAX &&
	    !__test_and_set_bit(BCM4360_TX_FIFOS, &bcm->tx.reported))
		dev_warn(bcm->dev, "unknown state of the transmit FIFOs 0x%x\n",
			 bcm->tx.fifos);

	if (!txguard_is_ready(bcm))
		err = txguard_stop_loop(bcm);
	else if (!txguard_is_met(bcm, BCM4360_TX_LOOP) &&
		 !bcm->tx.loop_failed && !bcm->tx.loop_tested)
		err = txguard_start_loop(bcm);
	if (err)
		return err;

	return bcm->tx.unmet ? bcm4360_txguard_stop(bcm) : 0;
}

/**
 * bcm4360_txguard_shutdown() - turn the amplifiers off before a reset
 * @bcm: the device; the 802.11 core must be up
 *
 * The reset would do that as well, but nothing is known about the state of the
 * front-end while it happens. Errors have been reported.
 */
void bcm4360_txguard_shutdown(struct bcm4360 *bcm)
{
	bcm->tx.unmet = CONDITIONS_ALL;
	if (bcm->phy.amplifiers && !bcm4360_phy_check_mac(bcm))
		bcm4360_phy_stop_loop(bcm);
}

static void txguard_show_conditions(const struct bcm4360_txguard *tx,
				    struct seq_file *file)
{
	static const char * const names[BCM4360_NUM_TX_CONDITIONS] = {
		[BCM4360_TX_BOARD] = "board",
		[BCM4360_TX_CHANNEL] = "channel",
		[BCM4360_TX_POWER] = "power",
		[BCM4360_TX_PHY] = "PHY",
		[BCM4360_TX_MAC] = "MAC",
		[BCM4360_TX_LOOP] = "loop",
		[BCM4360_TX_TEMPERATURE] = "temperature",
		[BCM4360_TX_SUPPLY] = "supply",
		[BCM4360_TX_FIFOS] = "FIFOs",
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(names); i++)
		seq_printf(file, "condition %s: %s\n", names[i],
			   test_bit(i, &tx->unmet) ? "not met" : "met");
	seq_printf(file, "power loop on this channel: %s\n",
		   !test_bit(BCM4360_TX_LOOP, &tx->unmet) ? "on" :
		   tx->loop_tested ? "works, turned off" :
		   tx->loop_failed ? "failed" : "not tested");
	seq_printf(file, "stops: %lu\n", tx->num_stops);
}

static void txguard_show_board(const struct bcm4360_board *board,
			       struct seq_file *file)
{
	unsigned int c;

	seq_printf(file,
		   "board: type 0x%04x, flags 3 0x%08x, PA bandwidth version %u, temperature offset 0x%02x (%d), period %u s, hysteresis %u\n",
		   board->board_type, board->boardflags3, board->pa_bw_version,
		   board->tempoffset, bcm4360_temp_offset(board->tempoffset),
		   board->temps_period, board->temps_hysteresis);
	for (c = 0; c < ARRAY_SIZE(board->chain); c++)
		seq_printf(file, "antenna %u: gain 0x%02x and 0x%02x\n", c,
			   board->chain[c].antenna_gain_2g,
			   board->chain[c].antenna_gain_5g);
	seq_printf(file, "antenna gain in 0.25 dB, negative if unknown: %d and %d\n",
		   bcm4360_antenna_gain(board, false),
		   bcm4360_antenna_gain(board, true));
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		seq_printf(file, "chain %u: maximum %u and %u %u %u %u\n", c,
			   board->chain[c].maxpwr_2g,
			   board->chain[c].maxpwr_5g[0],
			   board->chain[c].maxpwr_5g[1],
			   board->chain[c].maxpwr_5g[2],
			   board->chain[c].maxpwr_5g[3]);
}

static void txguard_show_power(const struct bcm4360_txguard *tx,
			       struct seq_file *file)
{
	static const char * const names[BCM4360_NUM_TXRATES] = {
		"CCK 1", "CCK 2", "CCK 5.5", "CCK 11",
		"OFDM 6", "OFDM 9", "OFDM 12", "OFDM 18",
		"OFDM 24", "OFDM 36", "OFDM 48", "OFDM 54",
		"MCS 0", "MCS 1", "MCS 2", "MCS 3", "MCS 4",
		"MCS 5", "MCS 6", "MCS 7", "MCS 8", "MCS 9",
	};
	const struct bcm4360_txpower *power = &tx->power;
	unsigned int i;

	seq_printf(file,
		   "limits in 0.25 dBm: regulatory %d, user %d; sub-band %u\n",
		   tx->limits.regulatory, tx->limits.user, power->subband);
	seq_printf(file, "targets in 0.25 dBm: %u %u%s\n", power->target[0],
		   power->target[1], power->usable ? "" : ", not usable");
	seq_printf(file, "groups of rates: 0x%x\n", power->groups);
	for (i = 0; i < ARRAY_SIZE(names); i++)
		seq_printf(file, "%s: power %d %d, offset %u%s\n", names[i],
			   power->rate[0][i], power->rate[1][i],
			   power->offset[i],
			   power->rates & BIT(i) ? "" : ", not used");
}

static void txguard_show_temperature(const struct bcm4360_txguard *tx,
				     struct seq_file *file)
{
	const struct bcm4360_temperature *temp = &tx->temp;
	const s16 *m;
	unsigned int c;

	seq_printf(file, "temperature: %d degrees C%s%s, %u s ago\n",
		   temp->celsius, temp->valid ? "" : ", wrong",
		   tx->heat.hot ? ", hot" : "",
		   jiffies_to_msecs(jiffies - tx->temp_time) / 1000);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		m = temp->reading[c];
		/* The differences should be negative and about equal */
		seq_printf(file,
			   "sensor %u: %d %d %d %d, differences %d %d, %d degrees C\n",
			   c, m[0], m[1], m[2], m[3], m[1] - m[0], m[3] - m[2],
			   temp->chain[c]);
	}
}

static void txguard_show_mac(struct bcm4360 *bcm, struct seq_file *file)
{
	unsigned int i;

	seq_puts(file, "chains for the frames of the MAC:");
	for (i = 0; i < D11_SHM_NUM_TX_CHAINS; i++)
		seq_printf(file, " %u",
			   bcm4360_shm_read(bcm, D11_SHM_TX_CHAINS(i)));
	seq_printf(file, "\nMAC settings: %u read back, %u wrong\n",
		   bcm->tx.mac_checks, bcm->tx.mac_wrong);
	seq_printf(file, "FIFOs with work: 0x%08x, now 0x%08x\n",
		   bcm->tx.fifos, bcma_read32(bcm->core, D11_TX_FIFO_PENDING));
}

static void txguard_show_idle(const struct bcm4360_idle *idle,
			      struct seq_file *file)
{
	const struct bcm4360_idle_detector *detector;
	unsigned int c;

	seq_printf(file,
		   "detectors without a signal: %s, amplifiers on for %u us\n",
		   idle->valid ? "valid" : "not valid", idle->time_us);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		detector = &idle->detector[c];
		seq_printf(file,
			   "detector %u: %d, %d to %d in %u readings, limit %d, tone %s\n",
			   c, detector->value, detector->min, detector->max,
			   detector->num, detector->limit,
			   detector->played ? "on" : "off");
	}
}

static void txguard_show_checks(const struct bcm4360_phy_checks *checks,
				const char *title, struct seq_file *file)
{
	const struct bcm4360_phy_check *check;
	unsigned int i;

	if (checks->num)
		seq_printf(file, "%s:\n", title);
	for (i = 0; i < min(checks->num, ARRAY_SIZE(checks->check)); i++) {
		check = &checks->check[i];
		if (check->reg)
			seq_printf(file, "%s 0x%03x, ",
				   check->is_radio ? "radio" : "PHY",
				   check->reg);
		else
			seq_puts(file, "table, ");
		seq_printf(file, "%s: 0x%04x, %s", check->name, check->got,
			   check->got == check->want ? "right\n" : "wrong");
		if (check->got != check->want)
			seq_printf(file, ", not 0x%04x\n", check->want);
	}
}

static void txguard_show_phy(const struct bcm4360_phy *phy,
			     struct seq_file *file)
{
	const struct bcm4360_phy_tx_report *report = &phy->tx_report;

	seq_printf(file, "power loop and amplifiers now: %s\n",
		   phy->amplifiers ? "on" : "off");
	seq_printf(file, "loop control after the last reset: 0x%04x\n",
		   report->old_power_ctl);
	if (report->has_limits)
		seq_printf(file, "old detector limits: 0x%04x 0x%04x\n",
			   report->old_limits[0], report->old_limits[1]);

	txguard_show_checks(&report->settings, "settings for the power", file);
	txguard_show_checks(&report->mute, "before the measurement", file);
	txguard_show_checks(&report->idle, "front-end, amplifiers off", file);
	txguard_show_checks(&report->transmit, "front-end, amplifiers on", file);
	txguard_show_checks(&report->loop, "power loop", file);
	if (report->has_index)
		seq_printf(file, "gains when the loop was turned off: %u %u\n",
			   report->index[0], report->index[1]);
}

/**
 * bcm4360_txguard_show() - show the state of everything in this file
 * @bcm: the device; the 802.11 core must be up
 * @file: output
 *
 * The caller must hold the mutex of the driver. The MAC may run.
 */
void bcm4360_txguard_show(struct bcm4360 *bcm, struct seq_file *file)
{
	txguard_show_conditions(&bcm->tx, file);
	txguard_show_temperature(&bcm->tx, file);
	seq_printf(file, "GPIO input: 0x%08x, now 0x%08x\n", bcm->tx.supply,
		   bcma_cc_read32(bcm->cc, BCMA_CC_GPIOIN));
	txguard_show_board(&bcm->board, file);
	txguard_show_power(&bcm->tx, file);
	txguard_show_mac(bcm, file);
	txguard_show_idle(&bcm->tx.idle, file);
	txguard_show_phy(&bcm->phy, file);
}
