// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Decoding of received frames
 *
 * This file does not access the hardware. Nothing that comes from the card is
 * trusted: a wrong length or rate must not do more harm than a lost frame.
 */

#include <linux/align.h>
#include <linux/bitfield.h>
#include <linux/export.h>
#include <linux/etherdevice.h>
#include <linux/ieee80211.h>
#include <linux/unaligned.h>
#include <kunit/visibility.h>

#include "chan.h"
#include "rx.h"

/* phy_status0 */
#define PHY_STATUS0_TYPE		GENMASK(1, 0)
#define  PHY_TYPE_CCK			0
#define  PHY_TYPE_OFDM			1
#define  PHY_TYPE_HT			2
#define  PHY_TYPE_VHT			3
#define PHY_STATUS0_BAD_RATE		BIT(4)
#define PHY_STATUS0_ANTENNA		BIT(5)
#define PHY_STATUS0_SHORT_PREAMBLE	BIT(7)
#define PHY_STATUS0_PLCP_ERRORS		GENMASK(9, 8)

/* rx_status1 */
#define RX_STATUS1_FCS_ERROR		BIT(0)
#define RX_STATUS1_ANSWERED		BIT(1)
#define RX_STATUS1_PADDED		BIT(2)

/* rx_status2 */
#define RX_STATUS2_SPLIT_AMSDU		BIT(0)
#define RX_STATUS2_PART			GENMASK(2, 1)
#define RX_STATUS2_PHY_VALID		BIT(8)

#define RX_PADDING			2
/* The PHY needs this long until the MAC takes the time */
#define RX_TIME_DELAY_US		4

/* Smallest 802.11 frames are ACK and CTS */
#define MIN_FRAME_LEN			10

/* PLCP of HT frames, by byte */
#define PLCP_HT0_MCS			GENMASK(6, 0)
#define PLCP_HT0_40MHZ			BIT(7)
#define PLCP_HT3_AGGREGATION		BIT(3)
#define PLCP_HT3_STBC			GENMASK(5, 4)
#define PLCP_HT3_LDPC			BIT(6)
#define PLCP_HT3_SHORT_GI		BIT(7)
/* The kernel does not know the bit rate of the others */
#define HT_MCS_MAX			31

/* PLCP of VHT frames, two words of 24 bits */
#define PLCP_VHT1_BW			GENMASK(1, 0)
#define PLCP_VHT1_STBC			BIT(3)
#define PLCP_VHT1_STREAMS		GENMASK(12, 10)	/* minus one */
#define PLCP_VHT2_SHORT_GI		BIT(0)
#define PLCP_VHT2_LDPC			BIT(2)
#define PLCP_VHT2_MCS			GENMASK(7, 4)
#define PLCP_VHT2_BEAMFORMED		BIT(8)
#define VHT_MCS_MAX			9

/* Largest A-MSDU, and with it the largest frame, in the 802.11 standard */
#define AMSDU_MAX_LEN			11454
#define AMSDU_SUBFRAME_HDR_LEN		(2 * ETH_ALEN + sizeof(__be16))
#define AMSDU_ALIGN			4

/**
 * bcm4360_rx_init() - set up the state for received frames
 * @rx: the state
 */
void bcm4360_rx_init(struct bcm4360_rx *rx)
{
	memset(rx, 0, sizeof(*rx));
	__skb_queue_head_init(&rx->amsdu);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_init);

/**
 * bcm4360_rx_drop_amsdu() - drop the parts of an unfinished split A-MSDU
 * @rx: the state
 */
void bcm4360_rx_drop_amsdu(struct bcm4360_rx *rx)
{
	__skb_queue_purge(&rx->amsdu);
	rx->amsdu_len = 0;
	rx->amsdu_answered = false;
}

/**
 * bcm4360_rx_reset() - forget everything about earlier buffers
 * @rx: the state
 */
void bcm4360_rx_reset(struct bcm4360_rx *rx)
{
	bcm4360_rx_drop_amsdu(rx);
	rx->in_ampdu = false;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_reset);

/**
 * bcm4360_rx_extend_time() - complete the time stamp of a frame
 * @now: TSF, read up to 65 ms after the frame was received
 * @low: low 16 bits of the TSF at reception
 *
 * Return: the full TSF at reception.
 */
u64 bcm4360_rx_extend_time(u64 now, u16 low)
{
	return now - (u16)((u16)now - low);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_extend_time);

static int rx_rate_legacy(u8 type, u16 phy_status0, const u8 *plcp,
			  enum nl80211_band band, struct bcm4360_rx_rate *rate)
{
	int index;

	*rate = (struct bcm4360_rx_rate){
		.encoding = RX_ENC_LEGACY,
		.bw = RATE_INFO_BW_20,
	};

	if (type == PHY_TYPE_CCK) {
		index = bcm4360_rate_from_cck(plcp[0]);
		if (index < 0 || band != NL80211_BAND_2GHZ)
			return -EINVAL;
		if (phy_status0 & PHY_STATUS0_SHORT_PREAMBLE)
			rate->enc_flags |= RX_ENC_FLAG_SHORTPRE;
	} else {
		index = bcm4360_rate_from_ofdm(plcp[0]);
		if (band == NL80211_BAND_2GHZ)
			index += BCM4360_NUM_CCK_RATES;
	}
	rate->rate_idx = index;

	return 0;
}

static int rx_rate_ht(const u8 *plcp, struct bcm4360_rx_rate *rate)
{
	*rate = (struct bcm4360_rx_rate){
		.encoding = RX_ENC_HT,
		.bw = plcp[0] & PLCP_HT0_40MHZ ? RATE_INFO_BW_40 :
						 RATE_INFO_BW_20,
		.rate_idx = FIELD_GET(PLCP_HT0_MCS, plcp[0]),
		.enc_flags = FIELD_GET(PLCP_HT3_STBC, plcp[3]) <<
			     RX_ENC_FLAG_STBC_SHIFT,
	};
	if (plcp[3] & PLCP_HT3_LDPC)
		rate->enc_flags |= RX_ENC_FLAG_LDPC;
	if (plcp[3] & PLCP_HT3_SHORT_GI)
		rate->enc_flags |= RX_ENC_FLAG_SHORT_GI;

	return rate->rate_idx > HT_MCS_MAX ? -EINVAL : 0;
}

/*
 * Some combinations would give a fraction of a bit per symbol, so that they do
 * not exist. MCS 9 with 20 MHz is mostly one of them, but there are devices
 * that use it.
 */
static bool rx_rate_vht_exists(const struct bcm4360_rx_rate *rate)
{
	switch (rate->bw) {
	case RATE_INFO_BW_80:
		return !(rate->rate_idx == 6 &&
			 (rate->nss == 3 || rate->nss == 7)) &&
		       !(rate->rate_idx == 9 && rate->nss == 6);
	case RATE_INFO_BW_160:
		return !(rate->rate_idx == 9 && rate->nss == 3);
	default:
		return true;
	}
}

static int rx_rate_vht(const u8 *plcp, struct bcm4360_rx_rate *rate)
{
	static const u8 bw[] = {
		RATE_INFO_BW_20, RATE_INFO_BW_40, RATE_INFO_BW_80,
		RATE_INFO_BW_160,
	};
	u32 sig1 = plcp[0] | plcp[1] << 8 | plcp[2] << 16;
	u32 sig2 = plcp[3] | plcp[4] << 8 | plcp[5] << 16;
	unsigned int streams = FIELD_GET(PLCP_VHT1_STREAMS, sig1) + 1;

	*rate = (struct bcm4360_rx_rate){
		.encoding = RX_ENC_VHT,
		.bw = bw[FIELD_GET(PLCP_VHT1_BW, sig1)],
		.rate_idx = FIELD_GET(PLCP_VHT2_MCS, sig2),
	};
	if (rate->rate_idx > VHT_MCS_MAX)
		return -EINVAL;

	if (sig1 & PLCP_VHT1_STBC) {
		/* Every spatial stream is sent as two */
		if (streams % 2)
			return -EINVAL;
		streams /= 2;
		rate->enc_flags |= 1 << RX_ENC_FLAG_STBC_SHIFT;
	}
	rate->nss = streams;
	if (!rx_rate_vht_exists(rate))
		return -EINVAL;

	if (sig2 & PLCP_VHT2_SHORT_GI)
		rate->enc_flags |= RX_ENC_FLAG_SHORT_GI;
	if (sig2 & PLCP_VHT2_LDPC)
		rate->enc_flags |= RX_ENC_FLAG_LDPC;
	if (sig2 & PLCP_VHT2_BEAMFORMED)
		rate->enc_flags |= RX_ENC_FLAG_BF;

	return 0;
}

static void rx_start_ampdu(struct bcm4360_rx *rx,
			   const struct bcm4360_rx_rate *rate)
{
	rx->in_ampdu = true;
	rx->ampdu_reference++;
	rx->rate = *rate;
}

/*
 * Find the rate of an HT or VHT frame, and where it is in an A-MPDU. Only the
 * first frame of an A-MPDU comes with a rate. If it is missing, for example
 * because its FCS was wrong, the others get the lowest rate: they are good, and
 * nothing depends on the rate but statistics.
 */
static int rx_rate_aggregate(struct bcm4360_rx *rx, u8 type, const u8 *plcp,
			     bool last, struct ieee80211_rx_status *status,
			     struct bcm4360_rx_rate *rate)
{
	const struct bcm4360_rx_rate lowest = {
		.encoding = type == PHY_TYPE_HT ? RX_ENC_HT : RX_ENC_VHT,
		.bw = RATE_INFO_BW_20,
		.nss = type == PHY_TYPE_HT ? 0 : 1,
	};
	bool first = plcp[0] || plcp[1] || plcp[2];
	bool aggregated;
	int err;

	if (type == PHY_TYPE_HT) {
		aggregated = plcp[3] & PLCP_HT3_AGGREGATION;
		first |= aggregated;
	} else {
		aggregated = !last;
	}

	if (first) {
		rx->in_ampdu = false;
		err = type == PHY_TYPE_HT ? rx_rate_ht(plcp, rate) :
					    rx_rate_vht(plcp, rate);
		if (err)
			return err;
		if (!aggregated)
			return 0;
		rx_start_ampdu(rx, rate);
	} else {
		if (!rx->in_ampdu || rx->rate.encoding != lowest.encoding)
			rx_start_ampdu(rx, &lowest);
		*rate = rx->rate;
	}

	status->flag |= RX_FLAG_AMPDU_DETAILS | RX_FLAG_AMPDU_LAST_KNOWN;
	status->ampdu_reference = rx->ampdu_reference;
	if (last)
		status->flag |= RX_FLAG_AMPDU_IS_LAST;

	return 0;
}

static void rx_get_power(const struct bcm4360_rx_header *hdr,
			 struct bcm4360_rx_power *power)
{
	power->status1 = le16_to_cpu(hdr->rx_status1);
	power->status2 = le16_to_cpu(hdr->rx_status2);
	memcpy(power->chain, hdr->power, sizeof(power->chain));
}

/*
 * The PHY reports its status at the end of a transmission. Until then, all but
 * the type can be left over from an earlier frame.
 */
static bool rx_phy_status_valid(const struct bcm4360_rx_header *hdr)
{
	u8 type = FIELD_GET(PHY_STATUS0_TYPE, le16_to_cpu(hdr->phy_status0));

	return type == PHY_TYPE_CCK ||
	       (le16_to_cpu(hdr->rx_status2) & RX_STATUS2_PHY_VALID);
}

static enum bcm4360_rx_result
rx_parse_channel(const struct bcm4360_rx_header *hdr,
		 struct ieee80211_rx_status *status)
{
	enum nl80211_band band;
	int freq;

	freq = bcm4360_chan_decode(le16_to_cpu(hdr->channel), &band);
	if (freq < 0)
		return BCM4360_RX_CHANNEL;

	status->band = band;
	status->freq = freq;

	return BCM4360_RX_OK;
}

static enum bcm4360_rx_result
rx_parse_rate(struct bcm4360_rx *rx, const struct bcm4360_rx_header *hdr,
	      const u8 *plcp, struct bcm4360_rx_info *info)
{
	bool last = le16_to_cpu(hdr->rx_status2) & RX_STATUS2_PHY_VALID;
	struct ieee80211_rx_status *status = &info->status;
	u16 phy_status0 = le16_to_cpu(hdr->phy_status0);
	u8 type = FIELD_GET(PHY_STATUS0_TYPE, phy_status0);
	struct bcm4360_rx_rate rate;
	int err;

	/* Frames from before a channel change can still be in the ring */
	if (hdr->channel != rx->channel) {
		rx->in_ampdu = false;
		rx->channel = hdr->channel;
	}

	if (type == PHY_TYPE_CCK || type == PHY_TYPE_OFDM) {
		rx->in_ampdu = false;
		err = rx_rate_legacy(type, phy_status0, plcp, status->band,
				     &rate);
	} else {
		err = rx_rate_aggregate(rx, type, plcp, last, status, &rate);
	}
	if (err)
		return BCM4360_RX_RATE;

	status->encoding = rate.encoding;
	status->bw = rate.bw;
	status->rate_idx = rate.rate_idx;
	status->nss = rate.nss;
	status->enc_flags = rate.enc_flags;
	if (rx_phy_status_valid(hdr))
		status->antenna = !!(phy_status0 & PHY_STATUS0_ANTENNA);

	return BCM4360_RX_OK;
}

static enum bcm4360_rx_result
rx_parse(struct bcm4360_rx *rx, const struct bcm4360_rx_header *hdr,
	 size_t size, struct bcm4360_rx_info *info)
{
	struct ieee80211_rx_status *status = &info->status;
	const u8 *data = (const u8 *)hdr + sizeof(*hdr);
	u16 status1 = le16_to_cpu(hdr->rx_status1);
	u16 status2 = le16_to_cpu(hdr->rx_status2);
	unsigned int len = le16_to_cpu(hdr->len);
	enum bcm4360_rx_result res;
	bool fcs_ok;
	__le16 fc;

	memset(info, 0, sizeof(*info));
	info->part = BCM4360_RX_PART_NONE;
	if (status2 & RX_STATUS2_SPLIT_AMSDU)
		info->part = FIELD_GET(RX_STATUS2_PART, status2);

	if (len > size - sizeof(*hdr))
		return BCM4360_RX_OVERSIZE;
	if (status1 & RX_STATUS1_PADDED) {
		if (len < RX_PADDING)
			return BCM4360_RX_LENGTH;
		data += RX_PADDING;
		len -= RX_PADDING;
	}

	/* All but the first and the middle part of an A-MSDU end with an FCS */
	if (info->part != BCM4360_RX_PART_FIRST &&
	    info->part != BCM4360_RX_PART_MIDDLE) {
		if (len < FCS_LEN)
			return BCM4360_RX_LENGTH;
		len -= FCS_LEN;
	}

	if (rx_phy_status_valid(hdr) &&
	    (le16_to_cpu(hdr->phy_status0) &
	     (PHY_STATUS0_BAD_RATE | PHY_STATUS0_PLCP_ERRORS)))
		return BCM4360_RX_PHY;

	/*
	 * With a bad FCS nothing is known about the contents. In a split A-MSDU
	 * only the last part has the result.
	 */
	fcs_ok = !(status1 & RX_STATUS1_FCS_ERROR);
	if (!fcs_ok)
		status->flag |= RX_FLAG_FAILED_FCS_CRC;

	if (info->part != BCM4360_RX_PART_MIDDLE &&
	    info->part != BCM4360_RX_PART_LAST) {
		if (len < BCM4360_RX_PLCP_LEN + MIN_FRAME_LEN)
			return BCM4360_RX_LENGTH;

		res = rx_parse_channel(hdr, status);
		if (res)
			return res;
		res = rx_parse_rate(rx, hdr, data, info);
		if (res)
			return res;

		data += BCM4360_RX_PLCP_LEN;
		len -= BCM4360_RX_PLCP_LEN;

		/* The header of a frame with a bad FCS can be anything */
		memcpy(&fc, data, sizeof(fc));
		if (fcs_ok && len < ieee80211_hdrlen(fc))
			return BCM4360_RX_LENGTH;
	}

	rx_get_power(hdr, &info->power);

	status->mactime = (u16)(le16_to_cpu(hdr->tsf_low) - RX_TIME_DELAY_US);
	status->flag |= RX_FLAG_MACTIME_START;
	info->answered = fcs_ok && (status1 & RX_STATUS1_ANSWERED);
	info->offset = data - (const u8 *)hdr;
	info->len = len;

	return BCM4360_RX_OK;
}

/**
 * bcm4360_rx_parse() - decode the header of a receive buffer
 * @rx: the state; buffers must be passed in the order of reception
 * @buf: the buffer
 * @size: size of the buffer, at least that of the header
 * @info: set to the decoded header if the result is %BCM4360_RX_OK
 *
 * On success, @info->offset and @info->len describe a range inside of the
 * buffer. Unless the buffer is a later part of a split A-MSDU, the range has a
 * complete 802.11 header.
 *
 * The result of the decryption in the hardware is ignored, because the driver
 * does not give any keys to it.
 *
 * Return: %BCM4360_RX_OK or the reason to drop the buffer.
 */
enum bcm4360_rx_result
bcm4360_rx_parse(struct bcm4360_rx *rx, const void *buf, size_t size,
		 struct bcm4360_rx_info *info)
{
	const struct bcm4360_rx_header *hdr = buf;
	enum bcm4360_rx_result res;

	res = rx_parse(rx, hdr, size, info);
	/* This is the end of a transmission, whatever became of the frame */
	if (le16_to_cpu(hdr->rx_status2) & RX_STATUS2_PHY_VALID)
		rx->in_ampdu = false;

	return res;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_parse);

/*
 * Check a subframe and return its length without padding, or 0 if it is not
 * valid. @data has the subframe and nothing else.
 */
static unsigned int amsdu_subframe_len(const u8 *data, unsigned int len,
				       bool last)
{
	const struct ethhdr *eth = (const void *)data;
	unsigned int exact;

	if (len <= AMSDU_SUBFRAME_HDR_LEN)
		return 0;

	exact = AMSDU_SUBFRAME_HDR_LEN + get_unaligned_be16(&eth->h_proto);
	if (exact == AMSDU_SUBFRAME_HDR_LEN)
		return 0;
	if (len == exact || (!last && len == ALIGN(exact, AMSDU_ALIGN)))
		return exact;

	return 0;
}

/* Check the 802.11 header in front of the first subframe */
static bool amsdu_header_ok(const struct sk_buff *skb)
{
	const struct ieee80211_hdr *hdr = (const void *)skb->data;
	__le16 fc = hdr->frame_control;
	u8 *qos;

	/*
	 * The hardware can only split what it has decrypted, and there are no
	 * keys in the hardware. A protected frame is therefore not genuine.
	 */
	if (!ieee80211_is_data_qos(fc) || ieee80211_has_protected(fc) ||
	    !ieee80211_is_data_present(fc))
		return false;

	qos = ieee80211_get_qos_ctl((struct ieee80211_hdr *)hdr);

	return (*qos & IEEE80211_QOS_CTL_A_MSDU_PRESENT) &&
	       is_valid_ether_addr(hdr->addr2);
}

/* Take a part into the list. The frame data of @skb is the subframe. */
static bool amsdu_add(struct bcm4360_rx *rx, struct sk_buff *skb, bool last)
{
	unsigned int len;

	len = amsdu_subframe_len(skb->data, skb->len, last);
	if (!len || rx->amsdu_len + len > AMSDU_MAX_LEN)
		return false;

	skb_trim(skb, len);
	rx->amsdu_len += len;

	return true;
}

static bool amsdu_start(struct bcm4360_rx *rx, struct sk_buff *skb, bool last)
{
	struct ieee80211_hdr *hdr = (void *)skb->data;
	unsigned int hdrlen = ieee80211_hdrlen(hdr->frame_control);

	bcm4360_rx_drop_amsdu(rx);
	if (!amsdu_header_ok(skb))
		return false;

	__skb_pull(skb, hdrlen);
	if (!amsdu_add(rx, skb, last))
		return false;
	__skb_push(skb, hdrlen);

	return true;
}

static bool amsdu_continue(struct bcm4360_rx *rx, struct sk_buff *skb,
			   bool last)
{
	struct sk_buff *first = skb_peek(&rx->amsdu);
	const struct ieee80211_hdr *hdr;
	unsigned int hdrlen;

	if (!first || !amsdu_add(rx, skb, last))
		return false;

	/* There is room for a copy, in place of the receive header */
	hdr = (const void *)first->data;
	hdrlen = ieee80211_hdrlen(hdr->frame_control);
	if (skb_headroom(skb) < hdrlen)
		return false;
	memcpy(__skb_push(skb, hdrlen), hdr, hdrlen);
	*IEEE80211_SKB_RXCB(skb) = *IEEE80211_SKB_RXCB(first);

	return true;
}

/* Only the last part can have a signal strength */
static void amsdu_copy_signal(struct ieee80211_rx_status *to,
			      const struct ieee80211_rx_status *last)
{
	to->flag &= ~RX_FLAG_NO_SIGNAL_VAL;
	to->flag |= last->flag & RX_FLAG_NO_SIGNAL_VAL;
	to->signal = last->signal;
	to->chains = last->chains;
	memcpy(to->chain_signal, last->chain_signal, sizeof(to->chain_signal));
}

/**
 * bcm4360_rx_assemble() - put the parts of a split A-MSDU together
 * @rx: the state
 * @skb: the buffer. Its data is the range that bcm4360_rx_parse() has found,
 *	its control block has the status for mac80211. The function takes it
 *	over, also in case of an error.
 * @info: the decoded header. @info->answered is changed: it is only set with the
 *	last part, if any part was marked. Before, it is not known if the FCS is
 *	good.
 * @frames: list that complete frames are added to
 *
 * mac80211 gets every subframe as an A-MSDU of its own. Nothing is passed on
 * before the last part has arrived, because a wrong part means that the others
 * cannot be trusted either.
 *
 * Return: %BCM4360_RX_OK or %BCM4360_RX_AMSDU.
 */
enum bcm4360_rx_result
bcm4360_rx_assemble(struct bcm4360_rx *rx, struct sk_buff *skb,
		    struct bcm4360_rx_info *info,
		    struct sk_buff_head *frames)
{
	bool last = info->part == BCM4360_RX_PART_LAST ||
		    info->part == BCM4360_RX_PART_ONLY;
	struct sk_buff *pos;
	bool ok;

	if (info->part == BCM4360_RX_PART_NONE) {
		bcm4360_rx_drop_amsdu(rx);
		__skb_queue_tail(frames, skb);
		return BCM4360_RX_OK;
	}

	if (info->status.flag & RX_FLAG_FAILED_FCS_CRC)
		ok = false;
	else if (info->part == BCM4360_RX_PART_FIRST ||
		 info->part == BCM4360_RX_PART_ONLY)
		ok = amsdu_start(rx, skb, last);
	else
		ok = amsdu_continue(rx, skb, last);
	if (!ok) {
		bcm4360_rx_drop_amsdu(rx);
		info->answered = false;
		kfree_skb(skb);
		return BCM4360_RX_AMSDU;
	}

	__skb_queue_tail(&rx->amsdu, skb);
	rx->amsdu_answered |= info->answered;
	info->answered = last && rx->amsdu_answered;
	if (!last)
		return BCM4360_RX_OK;

	skb_queue_walk(&rx->amsdu, pos) {
		amsdu_copy_signal(IEEE80211_SKB_RXCB(pos), &info->status);
		if (!skb_queue_is_last(&rx->amsdu, pos))
			IEEE80211_SKB_RXCB(pos)->flag |= RX_FLAG_AMSDU_MORE;
	}
	skb_queue_splice_tail_init(&rx->amsdu, frames);
	bcm4360_rx_drop_amsdu(rx);

	return BCM4360_RX_OK;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_assemble);
