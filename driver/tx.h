/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Transmitted frames
 */

#ifndef BCM4360_TX_H
#define BCM4360_TX_H

#include <linux/build_bug.h>
#include <linux/ieee80211.h>
#include <linux/types.h>

#include "regs.h"

struct bcm4360;
struct ieee80211_tx_queue_params;

/* The transmit FIFOs for the access categories, in rising order of priority */
#define BCM4360_NUM_AC_FIFOS		4

/* FIFO for an access category of mac80211, which counts down in priority */
#define BCM4360_AC_FIFO(ac)		(BCM4360_NUM_AC_FIFOS - 1 - (ac))

/* How often the card may try another rate for a frame */
#define BCM4360_NUM_TX_RATES		4

/* Largest value of @cookie in struct bcm4360_tx_info */
#define BCM4360_TX_COOKIE_MAX		0x3ff

/**
 * struct bcm4360_tx_rate - how to send a frame
 * @phy_ctl0: modulation, chains and bandwidth
 * @phy_ctl1: position in the channel, and how much to lower the power
 * @phy_ctl2: index of the rate
 * @plcp: start of the PLCP header; the hardware adds the parity
 * @antenna: antenna selection, which this chip does not have
 * @rate: rate in units of 500 kbit/s
 * @protection: protection of the frame, and a mark for the last rate
 * @beamforming: 0 without beamforming
 */
struct bcm4360_tx_rate {
	__le16 phy_ctl0;
	__le16 phy_ctl1;
	__le16 phy_ctl2;
	u8 plcp[6];
	__le16 antenna;
	__le16 rate;
	__le16 protection;
	__le16 beamforming;
} __packed;
static_assert(sizeof(struct bcm4360_tx_rate) == 20);

/**
 * struct bcm4360_tx_header - what the card expects in front of a frame
 * @prefix: for aggregation
 * @iv_len: length of the IV if the hardware encrypts the frame
 * @mac_ctl_low: what the MAC has to do with the frame
 * @mac_ctl_high: the same
 * @channel: channel specification of the current channel
 * @iv_offset: position of the IV, which is the length of the 802.11 header
 * @reserved1: 0, meaning unknown
 * @len: length on the air, with the FCS
 * @frame_id: comes back in the status
 * @seq_ctrl: sequence control field of the frame
 * @expiry: time after which the frame is useless, if enabled in @mac_ctl_low
 * @status: 0
 * @rate: rates to try, in this order
 * @cipher: encryption by the hardware
 * @key: its key
 * @ampdu_frames: largest number of frames in an A-MPDU
 * @ampdu_frames_fallback: the same for all rates but the first one
 * @ampdu_duration: longest duration of an A-MPDU, and the spacing in it
 * @ba_window: size of the block ACK window, minus 1
 * @ampdu_len: longest A-MPDU that a VHT station accepts
 * @tkip_key: key for TKIP
 * @tkip_iv: start of the IV for TKIP
 * @reserved2: 0
 */
struct bcm4360_tx_header {
	__le32 prefix;
	__le16 iv_len;
	__le16 mac_ctl_low;
	__le16 mac_ctl_high;
	__le16 channel;
	u8 iv_offset;
	u8 reserved1;
	__le16 len;
	__le16 frame_id;
	__le16 seq_ctrl;
	__le16 expiry;
	__le16 status;
	struct bcm4360_tx_rate rate[BCM4360_NUM_TX_RATES];
	u8 cipher;
	u8 key;
	u8 ampdu_frames;
	u8 ampdu_frames_fallback;
	__le16 ampdu_duration;
	u8 ba_window;
	u8 ampdu_len;
	u8 tkip_key[10];
	u8 tkip_iv[3];
	u8 reserved2[3];
} __packed;
static_assert(sizeof(struct bcm4360_tx_header) == 128);

/**
 * struct bcm4360_tx_info - how the driver wants to send a frame
 * @channel: channel specification of the current channel
 * @fifo: transmit FIFO
 * @cookie: number that identifies the frame in its FIFO, at most
 *	%BCM4360_TX_COOKIE_MAX
 * @chains: chains that send the frame, one bit each
 * @ofdm_rate: index among the OFDM rates
 * @power_offset: how much less power than the target, in units of 0.5 dB
 * @wants_ack: the receiver answers with an ACK
 * @has_sequence: the frame has its sequence number already
 */
struct bcm4360_tx_info {
	u16 channel;
	u8 fifo;
	u16 cookie;
	u8 chains;
	u8 ofdm_rate;
	u8 power_offset;
	bool wants_ack;
	bool has_sequence;
};

/* Number of 32 bit words in the status of a transmitted frame */
#define BCM4360_TX_STATUS_WORDS		(2 * D11_TX_STATUS_NUM_WORDS)

/**
 * struct bcm4360_tx_status - what has happened to a frame
 * @fifo: transmit FIFO of the frame
 * @cookie: number from struct bcm4360_tx_info
 * @frames: number of frames that this status is for
 * @suppressed: why the frame was not sent, or 0
 * @acked: the frame was acknowledged. Only right if @frames is 1.
 * @intermediate: another status for the frame follows
 * @phy_error: error of the PHY, or 0
 * @transmissions: how often the frame was sent, if it had a fixed rate
 */
struct bcm4360_tx_status {
	u8 fifo;
	u16 cookie;
	u8 frames;
	u8 suppressed;
	bool acked;
	bool intermediate;
	u8 phy_error;
	u16 transmissions;
};

int bcm4360_tx_build_header(struct bcm4360_tx_header *hdr,
			    const struct ieee80211_hdr *frame, unsigned int len,
			    const struct bcm4360_tx_info *info);
int bcm4360_tx_parse_status(const u32 *words,
			    struct bcm4360_tx_status *status);
int bcm4360_tx_read_status(struct bcm4360 *bcm,
			   struct bcm4360_tx_status *status);
void bcm4360_tx_encode_edcf(const struct ieee80211_tx_queue_params *params,
			    u16 random, u16 status,
			    u16 words[D11_EDCF_NUM_WORDS]);

#endif /* BCM4360_TX_H */
