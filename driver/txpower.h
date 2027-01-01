/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Calculation of the transmit power
 *
 * All powers are in units of 0.25 dBm, for one chain and at the connector of
 * the antenna.
 */

#ifndef BCM4360_TXPOWER_H
#define BCM4360_TXPOWER_H

#include <linux/types.h>

#include "phy.h"

struct bcm4360_board;

#define BCM4360_TXPOWER(dbm)		((dbm) * 4)

/* Entries of a table with the power that belongs to a detector reading */
#define BCM4360_NUM_EST_POWER		128
/* Entries of the table with the detector offsets */
#define BCM4360_NUM_PDET_OFFSETS	24

/* Rates: 4 for CCK, 8 for OFDM, then the MCS, for HT and VHT together */
#define BCM4360_TXRATE_CCK		0
#define BCM4360_TXRATE_OFDM		4
#define BCM4360_TXRATE_MCS		12
#define BCM4360_NUM_TXRATES		22

/* How much less power a frame gets, in units of 0.5 dB */
#define BCM4360_TXOFFSET_MAX		31

/* The power loop cannot be set to less */
#define BCM4360_TXTARGET_MIN		4

/**
 * enum bcm4360_txgroup - rates that can only be used together
 * @BCM4360_TXGROUP_CCK: CCK
 * @BCM4360_TXGROUP_OFDM: OFDM
 * @BCM4360_TXGROUP_HT: MCS 0 to 7 for HT
 * @BCM4360_TXGROUP_VHT: MCS 0 to 9 for VHT
 * @BCM4360_NUM_TXGROUPS: number of groups
 */
enum bcm4360_txgroup {
	BCM4360_TXGROUP_CCK,
	BCM4360_TXGROUP_OFDM,
	BCM4360_TXGROUP_HT,
	BCM4360_TXGROUP_VHT,
	BCM4360_NUM_TXGROUPS,
};

/**
 * struct bcm4360_txpower - settings for the transmit power on a channel
 * @usable: the other values are right. If not, @target and @offset are as low
 *	as possible and no rate may be used.
 * @subband: part of the 5 GHz band that the board data are from
 * @rate: highest power for each chain and rate
 * @groups: groups of rates that may be used, one bit each
 * @rates: rates that may be used, one bit each. An MCS can be in two groups,
 *	which may have another state.
 * @target: power for the power loop of each chain
 * @offset: how much less power than @target each rate needs, in units of
 *	0.5 dB
 * @est_power: table for the power loop: the power for each detector reading
 * @pdet_offset: table for the power loop: detector offsets, a byte per chain
 */
struct bcm4360_txpower {
	bool usable;
	u8 subband;
	s16 rate[BCM4360_PHY_CHAINS][BCM4360_NUM_TXRATES];
	u8 groups;
	u32 rates;
	u8 target[BCM4360_PHY_CHAINS];
	u8 offset[BCM4360_NUM_TXRATES];
	u16 est_power[BCM4360_PHY_CHAINS][BCM4360_NUM_EST_POWER];
	u32 pdet_offset[BCM4360_NUM_PDET_OFFSETS];
};

/**
 * struct bcm4360_txpower_limits - limits that do not come from the board
 * @regulatory: limit of the regulatory domain
 * @user: limit that the user has set
 */
struct bcm4360_txpower_limits {
	int regulatory;
	int user;
};

unsigned int bcm4360_txpower_subband(u16 freq);
int bcm4360_antenna_gain(const struct bcm4360_board *board, bool is_5ghz);
int bcm4360_regulatory_limit(int max_power, int antenna_gain,
			     unsigned int chains);
int bcm4360_est_power(const s16 *pa, u16 *table);
void bcm4360_pdet_offsets(const struct bcm4360_board *board, bool is_5ghz,
			  unsigned int subband, u32 *table);
int bcm4360_txpower_calc(const struct bcm4360_board *board, u16 freq,
			 bool is_5ghz,
			 const struct bcm4360_txpower_limits *limits,
			 struct bcm4360_txpower *power);

#endif /* BCM4360_TXPOWER_H */
