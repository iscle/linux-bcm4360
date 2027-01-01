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

/* Board flags 1 */
#define BCM4360_BFL_PA_GPIO9		BIT(1)	/* PA control by GPIO 9 */
/* Board flags 3 */
#define BCM4360_BFL3_FEM_TABLE		BIT(8)	/* front-end control by table */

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
 */
struct bcm4360_board_chain {
	struct bcm4360_board_fem_rx fem_rx[BCM4360_NUM_FEM_RX];
	u8 rxgainerr2ga;
	u8 rxgainerr5ga[BCM4360_NUM_5G_SUBBANDS];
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
 * @rawtempsense: factory raw temperature reading, as stored
 * @xtal_khz: crystal frequency; 0 if not given
 * @subband5g_version: how the 5 GHz band is split into sub-bands
 * @x14_usi: use lower clip thresholds for wide channels at 5 GHz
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
	u16 rawtempsense;
	u16 xtal_khz;
	u16 subband5g_version;
	bool x14_usi;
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
