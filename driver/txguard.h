/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Conditions for transmission
 */

#ifndef BCM4360_TXGUARD_H
#define BCM4360_TXGUARD_H

#include <linux/types.h>

#include "phy.h"
#include "txpower.h"

struct bcm4360;
struct bcm4360_board;
struct cfg80211_chan_def;
struct ieee80211_channel;
struct seq_file;

/**
 * enum bcm4360_tx_condition - what has to be true before anything is sent
 * @BCM4360_TX_BOARD: the driver knows the limits of this board
 * @BCM4360_TX_CHANNEL: the channel may be used without listening for a radar
 *	or another station, and has a width that the driver supports
 * @BCM4360_TX_POWER: the limits leave enough power for the power loop
 * @BCM4360_TX_PHY: the PHY has all settings for the power loop
 * @BCM4360_TX_MAC: the MAC has the chains and the power for its own frames
 * @BCM4360_TX_LOOP: the power loop is on, with the right settings, after the
 *	power detectors have been calibrated, and the front-end can turn its
 *	amplifiers on. Without it, the settings for the power have no effect.
 * @BCM4360_TX_TEMPERATURE: the chip is not too hot
 * @BCM4360_TX_SUPPLY: the computer does not ask the card to use less power
 * @BCM4360_TX_FIFOS: the driver knows how to tell that the FIFOs have stopped
 * @BCM4360_NUM_TX_CONDITIONS: number of conditions
 */
enum bcm4360_tx_condition {
	BCM4360_TX_BOARD,
	BCM4360_TX_CHANNEL,
	BCM4360_TX_POWER,
	BCM4360_TX_PHY,
	BCM4360_TX_MAC,
	BCM4360_TX_LOOP,
	BCM4360_TX_TEMPERATURE,
	BCM4360_TX_SUPPLY,
	BCM4360_TX_FIFOS,
	BCM4360_NUM_TX_CONDITIONS,
};

/**
 * struct bcm4360_heat - what the driver concludes from the temperature
 * @hot: the card must not transmit. Stays set until a reading shows that the
 *	chip is not too hot any more.
 * @measured: a valid reading has reached the limit, so that the chip has to
 *	cool down. Not set if the readings have only failed.
 * @timed: @since is valid
 * @since: start of the time in which the chip has been hot, in jiffies
 */
struct bcm4360_heat {
	bool hot;
	bool measured;
	bool timed;
	unsigned long since;
};

/**
 * struct bcm4360_txguard - state of the conditions for transmission
 * @unmet: conditions that are not true or have not been checked, one bit for
 *	each &enum bcm4360_tx_condition
 * @reported: conditions whose failure has been logged since the last start and
 *	must not be logged again
 * @chan_flags: flags of the channel when it was checked last
 * @limits: limits when the power was calculated last
 * @power: settings for the transmit power on the current channel
 * @mac_checks: words of the shared memory that were read back
 * @mac_wrong: number of these that had another value
 * @temp: last temperature reading
 * @temp_time: time of that reading in jiffies
 * @heat: what follows from the readings; kept when the device is restarted
 * @idle: last reading of the power detectors without a signal
 * @loop_failed: the power loop could not be turned on, which is not tried again
 *	on this channel
 * @loop_tested: the power loop has worked with the present settings, but has
 *	been turned off because nobody needs it
 * @supply: last value of the GPIO lines
 * @fifos: last value of the register that shows if the FIFOs have work
 * @num_stops: how often transmission has been stopped
 */
struct bcm4360_txguard {
	unsigned long unmet;
	unsigned long reported;
	u32 chan_flags;
	struct bcm4360_txpower_limits limits;
	struct bcm4360_txpower power;
	unsigned int mac_checks;
	unsigned int mac_wrong;
	struct bcm4360_temperature temp;
	unsigned long temp_time;
	struct bcm4360_heat heat;
	struct bcm4360_idle idle;
	bool loop_failed;
	bool loop_tested;
	u32 supply;
	u32 fifos;
	unsigned long num_stops;
};

/* txguard.c */
bool bcm4360_tx_board_known(const struct bcm4360_board *board);
bool bcm4360_tx_channel_allowed(const struct cfg80211_chan_def *chandef);
bool bcm4360_tx_supply_ok(u32 gpio_in, u32 gpio_outen);
unsigned int bcm4360_temp_hysteresis(const struct bcm4360_board *board);
unsigned int bcm4360_temp_period(const struct bcm4360_board *board, bool hot);
void bcm4360_heat_update(struct bcm4360_heat *heat,
			 const struct bcm4360_temperature *temp,
			 unsigned int hysteresis, unsigned long now);
bool bcm4360_heat_is_lasting(const struct bcm4360_heat *heat,
			     unsigned long now);
void bcm4360_tx_limits(const struct bcm4360_board *board,
		       const struct ieee80211_channel *chan, int user,
		       struct bcm4360_txpower_limits *limits);
bool bcm4360_tx_fifos_known(u32 pending);

void bcm4360_txguard_reset(struct bcm4360 *bcm);
int bcm4360_txguard_leave_channel(struct bcm4360 *bcm);
int bcm4360_txguard_set_channel(struct bcm4360 *bcm,
				const struct cfg80211_chan_def *chandef);
bool bcm4360_txguard_limits_changed(struct bcm4360 *bcm,
				    const struct cfg80211_chan_def *chandef);
int bcm4360_txguard_read_temperature(struct bcm4360 *bcm);
bool bcm4360_txguard_temperature_due(const struct bcm4360 *bcm);
bool bcm4360_txguard_check_supply(struct bcm4360 *bcm);
int bcm4360_txguard_stop(struct bcm4360 *bcm);
int bcm4360_txguard_rest(struct bcm4360 *bcm);
int bcm4360_txguard_enforce(struct bcm4360 *bcm);
void bcm4360_txguard_shutdown(struct bcm4360 *bcm);
void bcm4360_txguard_show(struct bcm4360 *bcm, struct seq_file *file);

#endif /* BCM4360_TXGUARD_H */
