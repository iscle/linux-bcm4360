/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Board data
 */

#ifndef BCM4360_SROM_H
#define BCM4360_SROM_H

#include <linux/bits.h>
#include <linux/if_ether.h>
#include <linux/types.h>

/* Number of 16 bit words that bcm4360_srom_image_words() looks at */
#define BCM4360_SROM_HEAD_WORDS		0x41
/* Largest image that the driver reads */
#define BCM4360_SROM_MAX_WORDS		512
/* Revision of the only layout that is larger */
#define BCM4360_SROM_REVISION_LARGE	13

#define BCM4360_MAX_CHAINS		3
#define BCM4360_NUM_5G_SUBBANDS		4
/* Groups of sub-bands with their own power for each rate: low, mid and high */
#define BCM4360_NUM_5G_RATE_BANDS	3
#define BCM4360_NUM_PA_PARAMS		3

/* Board flags 1 */
#define BCM4360_BFL_PA_GPIO9		BIT(1)	/* PA control by GPIO 9 */
/* Board flags 3 */
#define BCM4360_BFL3_FEM_SUBTYPE	GENMASK(2, 0)
#define BCM4360_BFL3_TX_GAIN		GENMASK(6, 4)	/* other gain table */
#define BCM4360_BFL3_PA_BW_WORDS	BIT(7)	/* PA parameters per width */
#define BCM4360_BFL3_FEM_TABLE		BIT(8)	/* front-end control by table */
#define BCM4360_BFL3_MCS89		BIT(11)	/* 5th bit for MCS 8 and 9 */
#define BCM4360_BFL3_PDET_BOARD		BIT(30)	/* own detector gain */

/* Antenna switch types */
#define BCM4360_ANTSWITCH_GPIO		1	/* driven by two GPIO lines */
#define BCM4360_ANTSWITCH_2		2	/* difference to type 3 unknown */
#define BCM4360_ANTSWITCH_3		3

/* Index of the receive front-end data. MID and HIGH also cover upper bands. */
enum bcm4360_fem_rx_band {
	BCM4360_FEM_RX_2G,
	BCM4360_FEM_RX_5G,
	BCM4360_FEM_RX_5G_MID,
	BCM4360_FEM_RX_5G_HIGH,
	BCM4360_NUM_FEM_RX,
};

/**
 * struct bcm4360_board_fem - front-end description of one band
 * @extpa_gain: external PA type or gain class
 * @pdet_gain: power detector gain setting
 * @tssi_two_range: the power detector has two ranges
 */
struct bcm4360_board_fem {
	u8 extpa_gain;
	u8 pdet_gain;
	bool tssi_two_range;
};

/**
 * struct bcm4360_board_fem_rx - receive front-end of one chain and band
 * @lna_gain: gain code of the external LNA
 * @tr_isolation: isolation code of the transmit/receive switch
 * @lna_bypass: the external LNA can be bypassed
 */
struct bcm4360_board_fem_rx {
	u8 lna_gain;
	u8 tr_isolation;
	bool lna_bypass;
};

/**
 * struct bcm4360_board_chain - board data of one chain
 * @fem_rx: receive front-end, see &enum bcm4360_fem_rx_band
 * @rxgainerr2ga: receive gain error at 2.4 GHz, sign not extended
 * @rxgainerr5ga: receive gain error per 5 GHz sub-band, sign not extended
 * @antenna_gain_2g: antenna gain at 2.4 GHz, as stored
 * @antenna_gain_5g: antenna gain at 5 GHz, as stored
 * @maxpwr_2g: highest transmit power at 2.4 GHz in units of 0.25 dBm
 * @maxpwr_5g: the same per 5 GHz sub-band
 * @pa_2g: how the power at 2.4 GHz follows from the power detector
 * @pa_5g: the same per 5 GHz sub-band
 * @pdet_offset_2g_40m: detector offset at 2.4 GHz, sign not extended
 * @pdet_offset_cck: detector offset for CCK, sign not extended
 * @pdet_offset_5g_40m: detector offsets, 4 bits per 5 GHz sub-band
 * @pdet_offset_5g_80m: detector offsets, 4 bits per 5 GHz sub-band
 */
struct bcm4360_board_chain {
	struct bcm4360_board_fem_rx fem_rx[BCM4360_NUM_FEM_RX];
	u8 rxgainerr2ga;
	u8 rxgainerr5ga[BCM4360_NUM_5G_SUBBANDS];
	u8 antenna_gain_2g;
	u8 antenna_gain_5g;
	u8 maxpwr_2g;
	u8 maxpwr_5g[BCM4360_NUM_5G_SUBBANDS];
	s16 pa_2g[BCM4360_NUM_PA_PARAMS];
	s16 pa_5g[BCM4360_NUM_5G_SUBBANDS][BCM4360_NUM_PA_PARAMS];
	u8 pdet_offset_2g_40m;
	u8 pdet_offset_cck;
	u16 pdet_offset_5g_40m;
	u16 pdet_offset_5g_80m;
};

/**
 * struct bcm4360_board_rates - how much less power the rates get, 20 MHz
 * @cck_2g: CCK at 2.4 GHz
 * @ofdm_low_2g: OFDM up to 18 Mbit/s, and MCS 1 and 2, at 2.4 GHz
 * @ofdm_high_2g: OFDM from 24 Mbit/s at 2.4 GHz
 * @mcs_2g: MCS at 2.4 GHz
 * @mcs_5g: MCS at 5 GHz
 * @mcs_low_5g: MCS 1 and 2 at 5 GHz
 * @mcs89: words with the fifth bit for MCS 8 and 9, the first one also for
 *	2.4 GHz
 *
 * 4 bits per rate. See txpower.c for how they are used.
 */
struct bcm4360_board_rates {
	u16 cck_2g;
	u16 ofdm_low_2g;
	u16 ofdm_high_2g;
	u32 mcs_2g;
	u32 mcs_5g[BCM4360_NUM_5G_RATE_BANDS];
	u16 mcs_low_5g[BCM4360_NUM_5G_RATE_BANDS];
	u16 mcs89[BCM4360_NUM_5G_RATE_BANDS];
};

/**
 * struct bcm4360_board - decoded board data
 * @revision: revision of the board data layout
 * @board_type: PCI subsystem device ID
 * @boardflags: board flags 1
 * @boardflags2: board flags 2
 * @boardflags3: board flags 3
 * @il0mac: MAC address
 * @txchain: usable transmit chains, one bit each; 0 if not given
 * @rxchain: usable receive chains, one bit each; 0 if not given
 * @antswitch: antenna switch type; 0 if there is none
 * @fem_2g: front-end at 2.4 GHz
 * @fem_5g: front-end at 5 GHz
 * @fem_ctrl: scheme of the front-end control lines
 * @tempoffset: correction for the temperature, as stored
 * @rawtempsense: factory raw temperature reading, as stored
 * @temps_period: time between two temperature readings in s; 0 if not given
 * @temps_hysteresis: how far the chip has to cool down after it was too hot,
 *	in degrees C; 0 if not given
 * @xtal_khz: crystal frequency; 0 if not given
 * @subband5g_version: how the 5 GHz band is split into sub-bands
 * @pa_bw_version: which words hold the PA parameters; meaning of the values
 *	unknown
 * @pdet_offset_2g_unused: do not use the detector offsets for 2.4 GHz
 * @x14_usi: use lower clip thresholds for wide channels at 5 GHz
 * @rates: how much less power the rates get
 * @chain: data of each chain
 */
struct bcm4360_board {
	u8 revision;
	u16 board_type;
	u32 boardflags;
	u32 boardflags2;
	u32 boardflags3;
	u8 il0mac[ETH_ALEN];
	u8 txchain;
	u8 rxchain;
	u8 antswitch;
	struct bcm4360_board_fem fem_2g;
	struct bcm4360_board_fem fem_5g;
	u8 fem_ctrl;
	u8 tempoffset;
	u16 rawtempsense;
	u8 temps_period;
	u8 temps_hysteresis;
	u16 xtal_khz;
	u16 subband5g_version;
	u8 pa_bw_version;
	bool pdet_offset_2g_unused;
	bool x14_usi;
	struct bcm4360_board_rates rates;
	struct bcm4360_board_chain chain[BCM4360_MAX_CHAINS];
};

/**
 * bcm4360_board_has_fem_data() - check for data to drive the front-end
 * @board: decoded board data
 *
 * Boards can ask for front-end control by a table that this layout of the
 * board data has no room for. The driver must not transmit on such a board,
 * because it cannot set the front-end switches.
 *
 * Return: true if the board data describe the front-end completely.
 */
static inline bool
bcm4360_board_has_fem_data(const struct bcm4360_board *board)
{
	return !(board->boardflags3 & BCM4360_BFL3_FEM_TABLE);
}

int bcm4360_srom_image_words(const __le16 *head);
int bcm4360_srom_parse(const __le16 *image, size_t words,
		       struct bcm4360_board *board);

#endif /* BCM4360_SROM_H */
