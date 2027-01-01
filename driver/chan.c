// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Channels, rates and capabilities
 *
 * This file does not access the hardware.
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/export.h>
#include <linux/slab.h>
#include <kunit/visibility.h>
#include <net/mac80211.h>

#include "bcm4360.h"
#include "chan.h"
#include "phy.h"

/* Channel specification, a 16 bit word used by the microcode */
#define CHANSPEC_CENTER			GENMASK(7, 0)
#define CHANSPEC_PRIMARY		GENMASK(10, 8)	/* 0 is the lowest */
#define CHANSPEC_BW			GENMASK(13, 11)
#define  CHANSPEC_BW_20			2
#define  CHANSPEC_BW_40			3
#define  CHANSPEC_BW_80			4
#define CHANSPEC_BAND			GENMASK(15, 14)
#define  CHANSPEC_BAND_2G		0
#define  CHANSPEC_BAND_5G		3

/* Two 20 MHz channels side by side have numbers that differ by this */
#define CHAN_STEP_20MHZ			4
#define CHAN_WIDTH_MHZ			20

#define CHAN2G(_chan, _freq) {						\
	.band = NL80211_BAND_2GHZ,					\
	.center_freq = (_freq),						\
	.hw_value = (_chan),						\
}

#define CHAN5G(_chan, _freq) {						\
	.band = NL80211_BAND_5GHZ,					\
	.center_freq = (_freq),						\
	.hw_value = (_chan),						\
}

static const struct ieee80211_channel channels_2g[] = {
	CHAN2G(1, 2412), CHAN2G(2, 2417), CHAN2G(3, 2422),
	CHAN2G(4, 2427), CHAN2G(5, 2432), CHAN2G(6, 2437),
	CHAN2G(7, 2442), CHAN2G(8, 2447), CHAN2G(9, 2452),
	CHAN2G(10, 2457), CHAN2G(11, 2462), CHAN2G(12, 2467),
	CHAN2G(13, 2472), CHAN2G(14, 2484),
};

static const struct ieee80211_channel channels_5g[] = {
	CHAN5G(36, 5180), CHAN5G(40, 5200), CHAN5G(44, 5220),
	CHAN5G(48, 5240), CHAN5G(52, 5260), CHAN5G(56, 5280),
	CHAN5G(60, 5300), CHAN5G(64, 5320), CHAN5G(100, 5500),
	CHAN5G(104, 5520), CHAN5G(108, 5540), CHAN5G(112, 5560),
	CHAN5G(116, 5580), CHAN5G(120, 5600), CHAN5G(124, 5620),
	CHAN5G(128, 5640), CHAN5G(132, 5660), CHAN5G(136, 5680),
	CHAN5G(140, 5700), CHAN5G(144, 5720), CHAN5G(149, 5745),
	CHAN5G(153, 5765), CHAN5G(157, 5785), CHAN5G(161, 5805),
	CHAN5G(165, 5825),
};

static struct ieee80211_rate rates[] = {
	{ .bitrate = 10 },
	{ .bitrate = 20, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 55, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 110, .flags = IEEE80211_RATE_SHORT_PREAMBLE },
	{ .bitrate = 60 },
	{ .bitrate = 90 },
	{ .bitrate = 120 },
	{ .bitrate = 180 },
	{ .bitrate = 240 },
	{ .bitrate = 360 },
	{ .bitrate = 480 },
	{ .bitrate = 540 },
};

static_assert(ARRAY_SIZE(rates) ==
	      BCM4360_NUM_CCK_RATES + BCM4360_NUM_OFDM_RATES);

/**
 * bcm4360_rate_from_cck() - decode the rate of a CCK frame
 * @rate: rate in units of 100 kbit/s
 *
 * Return: index among the CCK rates, or -EINVAL.
 */
int bcm4360_rate_from_cck(u8 rate)
{
	unsigned int i;

	for (i = 0; i < BCM4360_NUM_CCK_RATES; i++)
		if (rates[i].bitrate == rate)
			return i;

	return -EINVAL;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rate_from_cck);

/**
 * bcm4360_rate_from_ofdm() - decode the rate of an OFDM frame
 * @code: first byte of the PLCP
 *
 * Return: index among the OFDM rates.
 */
int bcm4360_rate_from_ofdm(u8 code)
{
	/* 48, 24, 12, 6, 54, 36, 18 and 9 Mbit/s */
	static const u8 index[BCM4360_NUM_OFDM_RATES] = {
		6, 4, 2, 0, 7, 5, 3, 1,
	};

	return index[code % BCM4360_NUM_OFDM_RATES];
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rate_from_ofdm);

/**
 * bcm4360_chan_encode() - make the channel specification of a channel
 * @chandef: the channel
 *
 * Return: the channel specification, or -EINVAL if there is none.
 */
int bcm4360_chan_encode(const struct cfg80211_chan_def *chandef)
{
	int center = chandef->center_freq1;
	unsigned int band, bw;
	int parts, offset;

	switch (chandef->width) {
	case NL80211_CHAN_WIDTH_20_NOHT:
	case NL80211_CHAN_WIDTH_20:
		bw = CHANSPEC_BW_20;
		parts = 1;
		break;
	case NL80211_CHAN_WIDTH_40:
		bw = CHANSPEC_BW_40;
		parts = 2;
		break;
	case NL80211_CHAN_WIDTH_80:
		bw = CHANSPEC_BW_80;
		parts = 4;
		break;
	default:
		return -EINVAL;
	}

	switch (chandef->chan->band) {
	case NL80211_BAND_2GHZ:
		band = CHANSPEC_BAND_2G;
		break;
	case NL80211_BAND_5GHZ:
		band = CHANSPEC_BAND_5G;
		break;
	default:
		return -EINVAL;
	}

	/* From the centre of the lowest part to that of the primary one */
	offset = (int)chandef->chan->center_freq - center +
		 (parts - 1) * CHAN_WIDTH_MHZ / 2;
	if (offset < 0 || offset >= parts * CHAN_WIDTH_MHZ ||
	    offset % CHAN_WIDTH_MHZ)
		return -EINVAL;

	return FIELD_PREP(CHANSPEC_CENTER,
			  ieee80211_frequency_to_channel(center)) |
	       FIELD_PREP(CHANSPEC_PRIMARY, offset / CHAN_WIDTH_MHZ) |
	       FIELD_PREP(CHANSPEC_BW, bw) | FIELD_PREP(CHANSPEC_BAND, band);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_chan_encode);

/**
 * bcm4360_chan_decode() - decode a channel specification
 * @spec: the channel specification, which can be anything
 * @band: set to the band
 *
 * Return: frequency of the primary 20 MHz channel in MHz, or -EINVAL if the
 * device does not have such a channel.
 */
int bcm4360_chan_decode(u16 spec, enum nl80211_band *band)
{
	unsigned int primary = FIELD_GET(CHANSPEC_PRIMARY, spec);
	int chan = FIELD_GET(CHANSPEC_CENTER, spec);
	const struct ieee80211_channel *channels;
	unsigned int i, num, parts;

	switch (FIELD_GET(CHANSPEC_BAND, spec)) {
	case CHANSPEC_BAND_2G:
		*band = NL80211_BAND_2GHZ;
		channels = channels_2g;
		num = ARRAY_SIZE(channels_2g);
		break;
	case CHANSPEC_BAND_5G:
		*band = NL80211_BAND_5GHZ;
		channels = channels_5g;
		num = ARRAY_SIZE(channels_5g);
		break;
	default:
		return -EINVAL;
	}

	switch (FIELD_GET(CHANSPEC_BW, spec)) {
	case CHANSPEC_BW_20:
		parts = 1;
		break;
	case CHANSPEC_BW_40:
		parts = 2;
		break;
	case CHANSPEC_BW_80:
		parts = 4;
		break;
	default:
		return -EINVAL;
	}
	if (primary >= parts)
		return -EINVAL;

	chan -= (parts - 1) * CHAN_STEP_20MHZ / 2;
	chan += primary * CHAN_STEP_20MHZ;
	for (i = 0; i < num; i++)
		if (channels[i].hw_value == chan)
			return channels[i].center_freq;

	return -EINVAL;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_chan_decode);

/**
 * bcm4360_chan_subchannels() - select the parts of a channel for carrier sense
 * @chandef: the channel
 * @sub: set to the register values
 *
 * The low byte of a value is a mask of 20 MHz channels. The second byte is a
 * mask that the microcode turns off while it transmits; what it is for is
 * unknown.
 *
 * Return: 0, or -EINVAL if the bandwidth is not supported.
 */
int bcm4360_chan_subchannels(const struct cfg80211_chan_def *chandef,
			     struct bcm4360_subchannels *sub)
{
	bool upper = chandef->chan->center_freq > chandef->center_freq1;

	switch (chandef->width) {
	case NL80211_CHAN_WIDTH_20_NOHT:
	case NL80211_CHAN_WIDTH_20:
		sub->mask = 0xf0f;
		sub->other = 0;
		return 0;
	case NL80211_CHAN_WIDTH_40:
		sub->mask = 0x303;
		sub->other = upper ? 0x1 : 0x2;
		return 0;
	case NL80211_CHAN_WIDTH_80:
		sub->mask = 0xf0f;
		sub->other = upper ? 0x3 : 0xc;
		return 0;
	default:
		return -EINVAL;
	}
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_chan_subchannels);

/*
 * LDPC is not advertised, because reception of it has to be enabled in the PHY
 * first.
 */
static void chan_init_ht(struct ieee80211_sta_ht_cap *ht, unsigned int nss)
{
	ht->ht_supported = true;
	ht->cap = IEEE80211_HT_CAP_SUP_WIDTH_20_40 | IEEE80211_HT_CAP_SGI_20 |
		  IEEE80211_HT_CAP_SGI_40 | IEEE80211_HT_CAP_MAX_AMSDU |
		  (WLAN_HT_CAP_SM_PS_DISABLED << IEEE80211_HT_CAP_SM_PS_SHIFT);
	ht->ampdu_factor = IEEE80211_HT_MAX_AMPDU_64K;
	ht->ampdu_density = IEEE80211_HT_MPDU_DENSITY_4;
	memset(ht->mcs.rx_mask, 0xff, nss);
	ht->mcs.tx_params = IEEE80211_HT_MCS_TX_DEFINED;
}

static void chan_init_vht(struct ieee80211_sta_vht_cap *vht, unsigned int nss)
{
	u16 map = 0;
	unsigned int i;

	for (i = 0; i < NL80211_VHT_NSS_MAX; i++)
		map |= (i < nss ? IEEE80211_VHT_MCS_SUPPORT_0_9 :
				  IEEE80211_VHT_MCS_NOT_SUPPORTED) << (2 * i);

	vht->vht_supported = true;
	vht->cap = IEEE80211_VHT_CAP_MAX_MPDU_LENGTH_3895 |
		   IEEE80211_VHT_CAP_SHORT_GI_80 |
		   IEEE80211_VHT_CAP_MAX_A_MPDU_LENGTH_EXPONENT_MASK;
	vht->vht_mcs.rx_mcs_map = cpu_to_le16(map);
	vht->vht_mcs.tx_mcs_map = cpu_to_le16(map);
}

/* Channels that the PHY cannot tune to are listed, but disabled */
static void chan_check(struct ieee80211_channel *chan)
{
	struct cfg80211_chan_def chandef;

	cfg80211_chandef_create(&chandef, chan, NL80211_CHAN_NO_HT);
	if (!bcm4360_phy_channel_supported(&chandef))
		chan->flags |= IEEE80211_CHAN_DISABLED;
}

static int chan_init_band(struct bcm4360 *bcm, enum nl80211_band band,
			  const struct ieee80211_channel *channels,
			  unsigned int num)
{
	struct ieee80211_supported_band *sband = &bcm->sbands[band];
	unsigned int nss = hweight8(bcm->rx_chains);
	unsigned int i;

	/* cfg80211 changes the flags, so that each device needs a copy */
	sband->channels = devm_kmemdup_array(bcm->dev, channels, num,
					     sizeof(*channels), GFP_KERNEL);
	if (!sband->channels)
		return -ENOMEM;
	sband->n_channels = num;
	for (i = 0; i < num; i++)
		chan_check(&sband->channels[i]);

	sband->band = band;
	sband->bitrates = rates;
	sband->n_bitrates = ARRAY_SIZE(rates);
	if (band == NL80211_BAND_5GHZ) {
		sband->bitrates += BCM4360_NUM_CCK_RATES;
		sband->n_bitrates -= BCM4360_NUM_CCK_RATES;
		chan_init_vht(&sband->vht_cap, nss);
	}
	chan_init_ht(&sband->ht_cap, nss);

	bcm->hw->wiphy->bands[band] = sband;

	return 0;
}

/**
 * bcm4360_chan_init() - describe the bands of the device to mac80211
 * @bcm: the device, after bcm4360_attach()
 *
 * Return: 0 or a negative error code.
 */
int bcm4360_chan_init(struct bcm4360 *bcm)
{
	int err;

	err = chan_init_band(bcm, NL80211_BAND_2GHZ, channels_2g,
			     ARRAY_SIZE(channels_2g));
	if (err)
		return err;

	return chan_init_band(bcm, NL80211_BAND_5GHZ, channels_5g,
			      ARRAY_SIZE(channels_5g));
}
