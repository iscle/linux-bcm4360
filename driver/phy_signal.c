// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Signal strength of received frames
 */

#include <linux/bitops.h>
#include <linux/math.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

/* Values of the receive header */
#define RX_STATUS1_CHAIN_INVALID	BIT(13)	/* one chain has no value */
#define RX_STATUS2_PHY_VALID		BIT(8)	/* there are values at all */
#define RX_POWER_NONE			S8_MIN	/* so does 0 */

/* On boards with both flags, the first chain is the one without a value */
#define BFL_RX_CHAIN_INVALID		BIT(22)
#define BFL2_RX_CHAIN_INVALID		BIT(23)

/* The initial gain of the receiver that the PHY assumes, in dB */
#define INITIAL_GAIN_NOMINAL		69

/* Gain errors in the board data, in units of 0.5 dB */
#define RXGAINERR_BITS_FIRST		6	/* of the first chain */
#define RXGAINERR_BITS_OTHER		5	/* difference to the first */
#define RXGAINERR_PER_DB		2

#define RAWTEMPSENSE_NONE		0x1ff

/* Last centre frequencies of the first three groups of 5 GHz channels */
static const u16 rxgainerr_5g_last[BCM4360_NUM_5G_SUBBANDS - 1] = {
	5240, 5320, 5640,
};

static bool rxgainerr_blank(const struct bcm4360_board *board)
{
	const struct bcm4360_board_chain *chain;
	unsigned int c, i;
	u8 blank;

	if (board->rawtempsense != RAWTEMPSENSE_NONE)
		return false;

	for (c = 0; c < BCM4360_MAX_CHAINS; c++) {
		chain = &board->chain[c];
		blank = GENMASK(c ? RXGAINERR_BITS_OTHER - 1 :
				    RXGAINERR_BITS_FIRST - 1, 0);
		if (chain->rxgainerr2ga != blank)
			return false;
		for (i = 0; i < BCM4360_NUM_5G_SUBBANDS; i++)
			if (chain->rxgainerr5ga[i] != blank)
				return false;
	}

	return true;
}

static u8 rxgainerr_raw(const struct bcm4360_board_chain *chain, u16 freq,
			bool is_5ghz)
{
	unsigned int i;

	if (!is_5ghz)
		return chain->rxgainerr2ga;

	for (i = 0; i < ARRAY_SIZE(rxgainerr_5g_last); i++)
		if (freq <= rxgainerr_5g_last[i])
			break;

	return chain->rxgainerr5ga[i];
}

/**
 * bcm4360_signal_offset() - calculate the correction of the signal strength
 * @board: the board data
 * @chain: the chain
 * @freq: centre frequency in MHz
 * @is_5ghz: the channel is in the 5 GHz band
 * @initial_gain: initial gain of the receiver in dB
 *
 * The gain also depends on the temperature of the chip. The driver does not
 * measure it, and assumes that it is the one during the factory calibration.
 *
 * Return: number to add to the values that the PHY reports, in dB.
 */
s8 bcm4360_signal_offset(const struct bcm4360_board *board, unsigned int chain,
			 u16 freq, bool is_5ghz, int initial_gain)
{
	int error;

	if (rxgainerr_blank(board))
		return 0;

	error = sign_extend32(rxgainerr_raw(&board->chain[0], freq, is_5ghz),
			      RXGAINERR_BITS_FIRST - 1);
	if (chain)
		error += sign_extend32(rxgainerr_raw(&board->chain[chain],
						     freq, is_5ghz),
				       RXGAINERR_BITS_OTHER - 1);
	error -= RXGAINERR_PER_DB * (initial_gain - INITIAL_GAIN_NOMINAL);

	return -DIV_ROUND_CLOSEST(error, RXGAINERR_PER_DB);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_signal_offset);

/**
 * bcm4360_phy_rx_signal() - find the signal strength of a received frame
 * @bcm: the device
 * @power: the power of each chain from the receive header, offset 0x09 on
 * @status1: receive status 1 of the frame
 * @status2: receive status 2 of the frame
 * @signal: result
 *
 * Uses the corrections for the current channel. Does not access the hardware
 * and can be called in any context, without a lock.
 *
 * Return: 0, or -ENODATA if the frame has no value for the signal strength.
 */
int bcm4360_phy_rx_signal(const struct bcm4360 *bcm, const s8 *power,
			  u16 status1, u16 status2,
			  struct bcm4360_rx_signal *signal)
{
	u8 valid = bcm->rx_chains & GENMASK(BCM4360_PHY_CHAINS - 1, 0);
	int combined = S8_MIN;
	unsigned int c;
	int value;

	memset(signal, 0, sizeof(*signal));
	if (!(status2 & RX_STATUS2_PHY_VALID))
		return -ENODATA;

	if (status1 & RX_STATUS1_CHAIN_INVALID) {
		if (hweight8(valid) == 1 ||
		    ((bcm->board.boardflags & BFL_RX_CHAIN_INVALID) &&
		     (bcm->board.boardflags2 & BFL2_RX_CHAIN_INVALID)))
			valid &= ~BIT(0);
		else
			valid &= ~BIT(1);
	}

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		if (!(valid & BIT(c)) || !power[c] ||
		    power[c] == RX_POWER_NONE)
			continue;

		value = power[c] + READ_ONCE(bcm->phy.signal_offset[c]);
		value = clamp(value, S8_MIN, 0);
		signal->chains |= BIT(c);
		signal->chain[c] = value;
		combined = max(combined, value);
	}
	if (!signal->chains)
		return -ENODATA;
	signal->combined = combined;

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_phy_rx_signal);
