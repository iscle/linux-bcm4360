/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Channels, rates and capabilities
 */

#ifndef BCM4360_CHAN_H
#define BCM4360_CHAN_H

#include <linux/types.h>
#include <net/cfg80211.h>

struct bcm4360;

/* Position of the first OFDM rate in the rates of the 2.4 GHz band */
#define BCM4360_NUM_CCK_RATES		4
#define BCM4360_NUM_OFDM_RATES		8

/**
 * struct bcm4360_subchannels - 20 MHz parts of a channel for carrier sense
 * @mask: the value for the channel
 * @other: value for the half without the primary channel, or 0 if the channel
 *	is not divided
 */
struct bcm4360_subchannels {
	u16 mask;
	u16 other;
};

int bcm4360_chan_encode(const struct cfg80211_chan_def *chandef);
int bcm4360_chan_decode(u16 spec, enum nl80211_band *band);
int bcm4360_chan_subchannels(const struct cfg80211_chan_def *chandef,
			     struct bcm4360_subchannels *sub);
int bcm4360_rate_from_cck(u8 rate);
int bcm4360_rate_from_ofdm(u8 code);
int bcm4360_chan_init(struct bcm4360 *bcm);

#endif /* BCM4360_CHAN_H */
