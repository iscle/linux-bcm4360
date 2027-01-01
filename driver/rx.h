/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Received frames
 */

#ifndef BCM4360_RX_H
#define BCM4360_RX_H

#include <linux/build_bug.h>
#include <linux/skbuff.h>
#include <linux/types.h>
#include <net/mac80211.h>

#include "srom.h"

/**
 * struct bcm4360_rx_header - what the card writes in front of a frame
 * @len: number of bytes that follow the header
 * @pad: not used
 * @phy_status0: modulation and errors found by the PHY
 * @phy_status1_low: not needed
 * @quality: signal quality
 * @phy_status2_low: not needed
 * @power: receive power of each chain in dBm
 * @phy_status4: meaning unknown
 * @phy_status5: bandwidth of duplicated legacy frames
 * @rx_status1: result of the FCS check, and if the MAC has answered
 * @rx_status2: position in a split A-MSDU, and which fields are valid
 * @tsf_low: low bits of the TSF at reception
 * @channel: channel that the frame was received on
 * @reserved: not needed
 */
struct bcm4360_rx_header {
	__le16 len;
	__le16 pad;
	__le16 phy_status0;
	u8 phy_status1_low;
	u8 quality;
	u8 phy_status2_low;
	s8 power[BCM4360_MAX_CHAINS];
	__le16 phy_status4;
	__le16 phy_status5;
	__le16 rx_status1;
	__le16 rx_status2;
	__le16 tsf_low;
	__le16 channel;
	u8 reserved[16];
} __packed;
static_assert(sizeof(struct bcm4360_rx_header) == 40);

/*
 * Largest value of @len in the header. The microcode drops longer frames, so
 * that every frame fits into one buffer.
 */
#define BCM4360_RX_MAX_LEN		1920
#define BCM4360_RX_BUF_SIZE		(sizeof(struct bcm4360_rx_header) + \
					 BCM4360_RX_MAX_LEN)

#define BCM4360_RX_PLCP_LEN		6

/**
 * enum bcm4360_rx_result - what became of a receive buffer
 * @BCM4360_RX_OK: the frame was accepted
 * @BCM4360_RX_LENGTH: the length is impossible
 * @BCM4360_RX_OVERSIZE: the length is larger than any the card may use. Either
 *	the header is damaged, or this is not a header at all.
 * @BCM4360_RX_PHY: the PHY has found an error
 * @BCM4360_RX_RATE: the rate is invalid
 * @BCM4360_RX_CHANNEL: the channel is invalid
 * @BCM4360_RX_AMSDU: a part of a split A-MSDU is missing or invalid
 * @BCM4360_RX_NO_MEMORY: there was no memory for a new buffer
 * @BCM4360_NUM_RX_RESULTS: number of results
 */
enum bcm4360_rx_result {
	BCM4360_RX_OK,
	BCM4360_RX_LENGTH,
	BCM4360_RX_OVERSIZE,
	BCM4360_RX_PHY,
	BCM4360_RX_RATE,
	BCM4360_RX_CHANNEL,
	BCM4360_RX_AMSDU,
	BCM4360_RX_NO_MEMORY,
	BCM4360_NUM_RX_RESULTS,
};

/**
 * enum bcm4360_rx_part - position of a buffer in a split A-MSDU
 * @BCM4360_RX_PART_MIDDLE: neither the first nor the last part
 * @BCM4360_RX_PART_FIRST: first part
 * @BCM4360_RX_PART_LAST: last part
 * @BCM4360_RX_PART_ONLY: complete A-MSDU with one subframe
 * @BCM4360_RX_PART_NONE: not a split A-MSDU
 *
 * All but the last have the values that the hardware uses.
 */
enum bcm4360_rx_part {
	BCM4360_RX_PART_MIDDLE,
	BCM4360_RX_PART_FIRST,
	BCM4360_RX_PART_LAST,
	BCM4360_RX_PART_ONLY,
	BCM4360_RX_PART_NONE,
};

/**
 * struct bcm4360_rx_rate - how a frame was modulated
 * @encoding: see &enum mac80211_rx_encoding
 * @bw: bandwidth, see &enum rate_info_bw
 * @rate_idx: MCS, or index of a legacy rate in the list of the band
 * @nss: number of spatial streams, for VHT
 * @enc_flags: see &enum mac80211_rx_encoding_flags
 */
struct bcm4360_rx_rate {
	u8 encoding;
	u8 bw;
	u8 rate_idx;
	u8 nss;
	u8 enc_flags;
};

/**
 * struct bcm4360_rx_power - what the PHY code needs for the signal strength
 * @chain: receive power of each chain in dBm
 * @status1: receive status 1 of the same frame
 * @status2: receive status 2 of the same frame, which tells if @chain is valid
 */
struct bcm4360_rx_power {
	s8 chain[BCM4360_MAX_CHAINS];
	u16 status1;
	u16 status2;
};

/**
 * struct bcm4360_rx_info - decoded receive header
 * @status: for mac80211, without the signal and with only the low 16 bits of
 *	the time
 * @power: receive power, without corrections
 * @part: position in a split A-MSDU
 * @offset: offset of the 802.11 frame, or of the subframe if there is no
 *	802.11 header, from the start of the buffer
 * @len: length of the contents at @offset, without the FCS
 * @answered: the MAC reports that it has answered the frame. Only set if the
 *	result is %BCM4360_RX_OK and the FCS is not known to be wrong.
 */
struct bcm4360_rx_info {
	struct ieee80211_rx_status status;
	struct bcm4360_rx_power power;
	enum bcm4360_rx_part part;
	unsigned int offset;
	unsigned int len;
	bool answered;
};

/**
 * struct bcm4360_rx - state that connects receive buffers
 * @in_ampdu: the next buffer can belong to the same A-MPDU, @rate is valid
 * @channel: channel of the last frame, as in its header
 * @ampdu_reference: number of the current A-MPDU
 * @rate: rate of the current A-MPDU
 * @amsdu: parts of the current split A-MSDU, as complete 802.11 frames
 * @amsdu_len: number of bytes in @amsdu
 * @amsdu_answered: a part in @amsdu is marked as answered
 */
struct bcm4360_rx {
	bool in_ampdu;
	__le16 channel;
	u32 ampdu_reference;
	struct bcm4360_rx_rate rate;

	struct sk_buff_head amsdu;
	unsigned int amsdu_len;
	bool amsdu_answered;
};

void bcm4360_rx_init(struct bcm4360_rx *rx);
void bcm4360_rx_drop_amsdu(struct bcm4360_rx *rx);
void bcm4360_rx_reset(struct bcm4360_rx *rx);
enum bcm4360_rx_result
bcm4360_rx_parse(struct bcm4360_rx *rx, const void *buf, size_t size,
		 struct bcm4360_rx_info *info);
enum bcm4360_rx_result
bcm4360_rx_assemble(struct bcm4360_rx *rx, struct sk_buff *skb,
		    struct bcm4360_rx_info *info,
		    struct sk_buff_head *frames);
u64 bcm4360_rx_extend_time(u64 now, u16 low);

#endif /* BCM4360_RX_H */
