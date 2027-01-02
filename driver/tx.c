// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Transmitted frames: header, status, and access to the channel
 *
 * Only single frames at an OFDM rate of 802.11a and 802.11g so far, without
 * encryption by the hardware.
 */

#include <linux/array_size.h>
#include <linux/bcma/bcma.h>
#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/errno.h>
#include <linux/ieee80211.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <kunit/visibility.h>
#include <net/mac80211.h>

#include "bcm4360.h"
#include "phy.h"
#include "tx.h"
#include "txpower.h"

/* Bit 1 has to be set, its meaning is unknown */
#define TX_PREFIX			0x00000002

/* mac_ctl_low */
#define TX_MAC_LOW_WANTS_ACK		BIT(7)
#define TX_MAC_LOW_SET_SEQUENCE		BIT(11)
#define TX_MAC_LOW_FIRST_FRAGMENT	BIT(14)

/* mac_ctl_high */
#define TX_MAC_HIGH_FIXED_RATE		BIT(1)

/* Channel specification */
#define TX_CHANNEL_POSITION		GENMASK(10, 8)

/* phy_ctl0. The bandwidth is 0 for 20 MHz. */
#define TX_PHY0_MODULATION		GENMASK(1, 0)
#define  TX_PHY0_MODULATION_OFDM	1
#define TX_PHY0_BIT2			BIT(2)	/* has to be set */
#define TX_PHY0_CHAINS			GENMASK(9, 6)

/* phy_ctl1 */
#define TX_PHY1_POSITION		GENMASK(2, 0)
#define TX_PHY1_POWER_OFFSET		GENMASK(8, 3)

/* PLCP header of an OFDM frame */
#define TX_PLCP_OFDM_RATE		GENMASK_U32(3, 0)
#define TX_PLCP_OFDM_LEN		GENMASK_U32(16, 5)

#define TX_ANTENNA_NONE			3
#define TX_PROTECTION_LAST_RATE		BIT(5)

/* Frame ID */
#define TX_ID_FIFO			GENMASK(2, 0)
#define TX_ID_COOKIE			GENMASK(14, 5)

/* Status, first word */
#define TX_STATUS0_VALID		BIT_U32(0)
#define TX_STATUS0_INTERMEDIATE		BIT_U32(2)
#define TX_STATUS0_SUPPRESSED		GENMASK_U32(7, 4)
#define TX_STATUS0_FRAMES		GENMASK_U32(14, 8)
#define TX_STATUS0_ACKED		BIT_U32(15)
#define TX_STATUS0_FRAME_ID		GENMASK_U32(31, 16)
/* Second word */
#define TX_STATUS1_PHY_ERROR		GENMASK_U32(23, 16)
/* Third word, if the rate was fixed */
#define TX_STATUS2_TRANSMISSIONS	GENMASK_U32(15, 0)
/* Fifth word */
#define TX_STATUS4_VALID		BIT_U32(0)

static const struct {
	u8 code;	/* in the PLCP header */
	u8 rate;	/* in units of 500 kbit/s */
} ofdm_rates[] = {
	{ 0xb, 12 }, { 0xf, 18 }, { 0xa, 24 }, { 0xe, 36 },
	{ 0x9, 48 }, { 0xd, 72 }, { 0x8, 96 }, { 0xc, 108 },
};

static void tx_build_rate(struct bcm4360_tx_rate *rate, unsigned int air_len,
			  const struct bcm4360_tx_info *info)
{
	rate->phy_ctl0 =
		cpu_to_le16(FIELD_PREP(TX_PHY0_MODULATION,
				       TX_PHY0_MODULATION_OFDM) |
			    TX_PHY0_BIT2 |
			    FIELD_PREP(TX_PHY0_CHAINS, info->chains));
	rate->phy_ctl1 =
		cpu_to_le16(FIELD_PREP(TX_PHY1_POSITION,
				       FIELD_GET(TX_CHANNEL_POSITION,
						 info->channel)) |
			    FIELD_PREP(TX_PHY1_POWER_OFFSET,
				       info->power_offset));
	rate->phy_ctl2 = cpu_to_le16(info->ofdm_rate);
	put_unaligned_le32(FIELD_PREP(TX_PLCP_OFDM_RATE,
				      ofdm_rates[info->ofdm_rate].code) |
			   FIELD_PREP(TX_PLCP_OFDM_LEN, air_len), rate->plcp);
	rate->antenna = cpu_to_le16(TX_ANTENNA_NONE);
	rate->rate = cpu_to_le16(ofdm_rates[info->ofdm_rate].rate);
	rate->protection = cpu_to_le16(TX_PROTECTION_LAST_RATE);
}

/**
 * bcm4360_tx_build_header() - make the header for a frame
 * @hdr: the result
 * @frame: the frame, which starts with its 802.11 header
 * @len: length of the frame without the FCS
 * @info: how to send it
 *
 * Return: 0, or -EINVAL if the frame is damaged or cannot be sent like this.
 * @hdr must not be used then.
 */
int bcm4360_tx_build_header(struct bcm4360_tx_header *hdr,
			    const struct ieee80211_hdr *frame, unsigned int len,
			    const struct bcm4360_tx_info *info)
{
	const unsigned int air_len = len + FCS_LEN;
	unsigned int hdr_len;
	u16 mac_low = 0;

	memset(hdr, 0, sizeof(*hdr));

	if (len < sizeof(frame->frame_control))
		return -EINVAL;
	hdr_len = ieee80211_hdrlen(frame->frame_control);
	/* Control frames have neither a fragment nor a sequence number */
	if (ieee80211_is_ctl(frame->frame_control) || len < hdr_len ||
	    !FIELD_FIT(TX_PLCP_OFDM_LEN, air_len))
		return -EINVAL;
	if (info->fifo >= BCM4360_NUM_AC_FIFOS ||
	    info->cookie > BCM4360_TX_COOKIE_MAX ||
	    info->ofdm_rate >= ARRAY_SIZE(ofdm_rates) ||
	    info->power_offset > BCM4360_TXOFFSET_MAX)
		return -EINVAL;
	/* Without a mask, it is not known which chains send the frame */
	if (!info->chains || info->chains >= BIT(BCM4360_PHY_CHAINS))
		return -EINVAL;

	if (info->wants_ack)
		mac_low |= TX_MAC_LOW_WANTS_ACK;
	if (!info->has_sequence)
		mac_low |= TX_MAC_LOW_SET_SEQUENCE;
	if (ieee80211_is_first_frag(frame->seq_ctrl))
		mac_low |= TX_MAC_LOW_FIRST_FRAGMENT;

	hdr->prefix = cpu_to_le32(TX_PREFIX);
	hdr->mac_ctl_low = cpu_to_le16(mac_low);
	hdr->mac_ctl_high = cpu_to_le16(TX_MAC_HIGH_FIXED_RATE);
	hdr->channel = cpu_to_le16(info->channel);
	hdr->iv_offset = hdr_len;
	hdr->len = cpu_to_le16(air_len);
	hdr->frame_id = cpu_to_le16(FIELD_PREP(TX_ID_FIFO, info->fifo) |
				    FIELD_PREP(TX_ID_COOKIE, info->cookie));
	hdr->seq_ctrl = frame->seq_ctrl;
	tx_build_rate(&hdr->rate[0], air_len, info);

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_build_header);

/**
 * bcm4360_tx_parse_status() - decode the status of a frame
 * @words: the status, %BCM4360_TX_STATUS_WORDS words
 * @status: the result
 *
 * Return: 0, or -EINVAL if this is no status.
 */
int bcm4360_tx_parse_status(const u32 *words, struct bcm4360_tx_status *status)
{
	u16 id = FIELD_GET(TX_STATUS0_FRAME_ID, words[0]);

	if (words[0] == U32_MAX || !(words[0] & TX_STATUS0_VALID) ||
	    words[4] == U32_MAX || !(words[4] & TX_STATUS4_VALID) ||
	    !FIELD_GET(TX_STATUS0_FRAMES, words[0]))
		return -EINVAL;

	*status = (struct bcm4360_tx_status) {
		.fifo = FIELD_GET(TX_ID_FIFO, id),
		.cookie = FIELD_GET(TX_ID_COOKIE, id),
		.frames = FIELD_GET(TX_STATUS0_FRAMES, words[0]),
		.suppressed = FIELD_GET(TX_STATUS0_SUPPRESSED, words[0]),
		.acked = words[0] & TX_STATUS0_ACKED,
		.intermediate = words[0] & TX_STATUS0_INTERMEDIATE,
		.phy_error = FIELD_GET(TX_STATUS1_PHY_ERROR, words[1]),
		.transmissions = FIELD_GET(TX_STATUS2_TRANSMISSIONS, words[2]),
	};

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_parse_status);

/**
 * bcm4360_tx_read_status() - read the next status of a transmitted frame
 * @bcm: the device; the 802.11 core must be up
 * @status: the result
 *
 * Return: 0, -ENODATA if there is none, -EINVAL if it is damaged, or -ENODEV if
 * the device is gone.
 */
int bcm4360_tx_read_status(struct bcm4360 *bcm,
			   struct bcm4360_tx_status *status)
{
	u32 words[BCM4360_TX_STATUS_WORDS];
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(words); i++) {
		words[i] = bcma_read32(bcm->core,
				       D11_TX_STATUS(i % D11_TX_STATUS_NUM_WORDS));
		if (i)
			continue;
		if (words[0] == U32_MAX)
			return -ENODEV;
		if (!(words[0] & TX_STATUS0_VALID))
			return -ENODATA;
	}

	return bcm4360_tx_parse_status(words, status);
}

/**
 * bcm4360_tx_encode_edcf() - make the block with the parameters of a FIFO
 * @params: parameters from mac80211
 * @random: random number
 * @status: status word of the FIFO now
 * @words: the result
 */
void bcm4360_tx_encode_edcf(const struct ieee80211_tx_queue_params *params,
			    u16 random, u16 status,
			    u16 words[D11_EDCF_NUM_WORDS])
{
	const u16 backoff = random & params->cw_min;

	memset(words, 0, D11_EDCF_NUM_WORDS * sizeof(*words));
	/* mac80211 has the unit of 802.11, which is 32 us */
	words[D11_EDCF_TXOP] = min(params->txop * 32, U16_MAX);
	words[D11_EDCF_CW_MIN] = params->cw_min;
	words[D11_EDCF_CW_MAX] = params->cw_max;
	words[D11_EDCF_CW] = params->cw_min;
	words[D11_EDCF_AIFS] = params->aifs;
	words[D11_EDCF_BACKOFF] = backoff;
	words[D11_EDCF_REGGAP] = backoff + params->aifs;
	words[D11_EDCF_STATUS] = status | D11_EDCF_STATUS_NEW;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tx_encode_edcf);
