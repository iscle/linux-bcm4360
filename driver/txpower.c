// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Calculation of the transmit power
 *
 * The PHY regulates each chain to one target. A frame that needs less power
 * says how much less. The target is the highest power of all rates, and the
 * frames of every other rate are sent with an offset.
 *
 * Only for channels of 20 MHz.
 *
 * This file does not access the hardware. A mistake in it can break the legal
 * limit or damage the power amplifiers.
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/errno.h>
#include <linux/export.h>
#include <linux/limits.h>
#include <linux/math.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "chan.h"
#include "srom.h"
#include "txpower.h"

static_assert(BCM4360_TXRATE_OFDM == BCM4360_NUM_CCK_RATES);
static_assert(BCM4360_TXRATE_MCS ==
	      BCM4360_TXRATE_OFDM + BCM4360_NUM_OFDM_RATES);

/* Distance to the limits of the board and the regulatory domain */
#define BACKOFF				6

/* The detector is not trusted below this power */
#define TRUSTED_MIN			20
#define TRUSTED_MIN_FEM_3_2		30
#define FEM_CTRL_3			3
#define FEM_SUBTYPE_2			2

/* The power loop compares signed bytes */
#define POWER_MAX			127

/* One step in the board data for a rate */
#define RATE_STEP			2
#define MCS89_EXTRA			32

/* The regulatory limit is for all chains together; two give 3 dB more */
#define TWO_CHAINS			12

/* Antenna gain in the board data: quarters in the upper bits */
#define ANTENNA_GAIN_DB			GENMASK(5, 0)
#define ANTENNA_GAIN_QUARTERS		GENMASK(7, 6)
#define ANTENNA_GAIN_NONE		0xff
#define ANTENNA_GAIN_MAX_DB		31

#define EST_POWER_MIN			(-8)

#define OFDM_LOW_2G_6_9			GENMASK(3, 0)
#define OFDM_LOW_2G_12_18		GENMASK(7, 4)
#define OFDM_LOW_2G_MCS_1_2		GENMASK(11, 8)
#define MCS_LOW_5G_MCS_1_2		GENMASK(3, 0)
#define MCS89_2G			GENMASK(13, 12)
#define MCS89_5G			GENMASK(5, 4)

/* Entries of the table with the detector offsets that are in use */
static const u8 pdet_entries_5g_40m[] = { 1, 5, 6, 14 };
#define PDET_ENTRY_5G_80M		10
#define PDET_ENTRY_2G_40M		5
#define PDET_ENTRY_2G_CCK		17

/* The sub-bands 2 and 3 have common values for the rates */
static const u8 rate_band[BCM4360_NUM_5G_SUBBANDS] = { 0, 1, 2, 2 };

static const struct {
	u8 first;
	u8 num;
} txgroups[BCM4360_NUM_TXGROUPS] = {
	[BCM4360_TXGROUP_CCK] = { BCM4360_TXRATE_CCK, 4 },
	[BCM4360_TXGROUP_OFDM] = { BCM4360_TXRATE_OFDM, 8 },
	[BCM4360_TXGROUP_HT] = { BCM4360_TXRATE_MCS, 8 },
	[BCM4360_TXGROUP_VHT] = { BCM4360_TXRATE_MCS, 10 },
};

static int nibble(u32 value, unsigned int n)
{
	return value >> (4 * n) & 0xf;
}

static int signed_nibble(u32 value, unsigned int n)
{
	return sign_extend32(nibble(value, n), 3);
}

/**
 * bcm4360_txpower_subband() - find the part of the 5 GHz band
 * @freq: centre frequency of the channel in MHz
 *
 * Return: index for the board data, for boards with sub-band version 4.
 */
unsigned int bcm4360_txpower_subband(u16 freq)
{
	if (freq < 5170 || freq >= 5745)
		return 3;
	if (freq < 5250)
		return 0;
	if (freq < 5500)
		return 1;

	return 2;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_txpower_subband);

/**
 * bcm4360_antenna_gain() - find the antenna gain for a band
 * @board: board data
 * @is_5ghz: for the 5 GHz band
 *
 * The board data have a value for each antenna, but do not tell which chain it
 * belongs to. So the largest one counts for all chains.
 *
 * Return: gain in units of 0.25 dB, or -EINVAL if it is not given or cannot be
 * right. It is not possible to keep the regulatory limit then.
 */
int bcm4360_antenna_gain(const struct bcm4360_board *board, bool is_5ghz)
{
	int highest = -EINVAL;
	unsigned int i, db;
	u8 stored;

	for (i = 0; i < ARRAY_SIZE(board->chain); i++) {
		stored = is_5ghz ? board->chain[i].antenna_gain_5g :
				   board->chain[i].antenna_gain_2g;
		if (stored == ANTENNA_GAIN_NONE)
			continue;
		db = FIELD_GET(ANTENNA_GAIN_DB, stored);
		if (db > ANTENNA_GAIN_MAX_DB)
			return -EINVAL;
		highest = max_t(int, highest,
				BCM4360_TXPOWER(db) +
				FIELD_GET(ANTENNA_GAIN_QUARTERS, stored));
	}

	return highest;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_antenna_gain);

/**
 * bcm4360_regulatory_limit() - find the regulatory limit for a chain
 * @max_power: limit for the radiated power of all chains (EIRP) in dBm
 * @antenna_gain: antenna gain in units of 0.25 dB, not negative
 * @chains: number of chains that transmit
 *
 * Return: limit for one chain at the connector of its antenna.
 */
int bcm4360_regulatory_limit(int max_power, int antenna_gain,
			     unsigned int chains)
{
	/* Nonsense must not overflow */
	int limit = BCM4360_TXPOWER(clamp(max_power, S8_MIN, S8_MAX));

	limit -= antenna_gain;
	if (chains > 1)
		limit -= TWO_CHAINS;

	return limit;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_regulatory_limit);

/**
 * bcm4360_est_power() - calculate what power a detector reading means
 * @pa: parameters of the power amplifier from the board data
 * @table: result for each of %BCM4360_NUM_EST_POWER readings, a signed byte
 *
 * The index falls when the detector sees more power, so the power must not rise
 * with the index. The power loop would go the wrong way, and
 * bcm4360_idle_limit() relies on it too. Neighbours can be equal, because the
 * values are rounded and limited.
 *
 * Return: the highest power in the table, or -EINVAL if the parameters cannot
 * be right.
 */
int bcm4360_est_power(const s16 *pa, u16 *table)
{
	int last = POWER_MAX;
	unsigned int i;
	s32 num, den;
	int power;

	for (i = 0; i < BCM4360_NUM_EST_POWER; i++) {
		den = 0x8000 + pa[0] * (s32)i;
		if (den <= 0)
			return -EINVAL;
		num = pa[1] * 512 + pa[2] * 32 * (s32)i;
		power = clamp((num + den / 2) / den, EST_POWER_MIN, POWER_MAX);
		if (power > last)
			return -EINVAL;
		table[i] = power & 0xff;
		last = power;
	}

	return (s8)table[0];
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_est_power);

static u32 pdet_offset_byte(u32 value, unsigned int n, unsigned int chain)
{
	return (u32)(signed_nibble(value, n) & 0xff) << (8 * chain);
}

/**
 * bcm4360_pdet_offsets() - make the table with the detector offsets
 * @board: board data
 * @is_5ghz: for the 5 GHz band
 * @subband: part of the 5 GHz band
 * @table: result, %BCM4360_NUM_PDET_OFFSETS entries with a byte per chain
 */
void bcm4360_pdet_offsets(const struct bcm4360_board *board, bool is_5ghz,
			  unsigned int subband, u32 *table)
{
	const struct bcm4360_board_chain *chain;
	unsigned int c, i;
	u32 val;
	u8 cck;

	memset(table, 0, BCM4360_NUM_PDET_OFFSETS * sizeof(*table));

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		chain = &board->chain[c];
		if (is_5ghz) {
			val = pdet_offset_byte(chain->pdet_offset_5g_40m,
					       subband, c);
			for (i = 0; i < ARRAY_SIZE(pdet_entries_5g_40m); i++)
				table[pdet_entries_5g_40m[i]] |= val;
			table[PDET_ENTRY_5G_80M] |=
				pdet_offset_byte(chain->pdet_offset_5g_80m,
						 subband, c);
		} else {
			val = board->pdet_offset_2g_unused ?
			      0 : chain->pdet_offset_2g_40m;
			cck = chain->pdet_offset_cck;
			table[PDET_ENTRY_2G_40M] |= pdet_offset_byte(val, 0, c);
			table[PDET_ENTRY_2G_CCK] |= pdet_offset_byte(cck, 0, c);
		}
	}
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_pdet_offsets);

/* All reductions are in units of RATE_STEP, and can be negative */
static int mcs_reduction(const struct bcm4360_board *board, bool is_5ghz,
			 unsigned int subband, unsigned int mcs)
{
	const struct bcm4360_board_rates *rates = &board->rates;
	const unsigned int band = rate_band[subband];
	const u32 field = is_5ghz ? rates->mcs_5g[band] : rates->mcs_2g;
	u16 mcs_1_2, mcs_8_9;
	int reduction;

	if (is_5ghz) {
		mcs_1_2 = FIELD_GET(MCS_LOW_5G_MCS_1_2, rates->mcs_low_5g[band]);
		mcs_8_9 = FIELD_GET(MCS89_5G, rates->mcs89[band]);
	} else {
		mcs_1_2 = FIELD_GET(OFDM_LOW_2G_MCS_1_2, rates->ofdm_low_2g);
		mcs_8_9 = FIELD_GET(MCS89_2G, rates->mcs89[0]);
	}

	if (!mcs)
		return nibble(field, 0);
	if (mcs <= 2)
		return nibble(field, 0) + signed_nibble(mcs_1_2, 0);

	reduction = nibble(field, mcs - 2);
	if (mcs >= 8 && (board->boardflags3 & BCM4360_BFL3_MCS89) &&
	    (mcs_8_9 & BIT(mcs - 8)))
		reduction += MCS89_EXTRA / RATE_STEP;

	return reduction;
}

static int ofdm_reduction(const struct bcm4360_board *board, bool is_5ghz,
			  unsigned int subband, unsigned int i)
{
	const struct bcm4360_board_rates *rates = &board->rates;

	if (is_5ghz) {
		/* 6 and 9 are like MCS 0, 12 and 18 like MCS 1 */
		if (i < 4)
			return mcs_reduction(board, true, subband, i / 2);

		return nibble(rates->mcs_5g[rate_band[subband]], i - 3);
	}

	if (i < 2)
		return FIELD_GET(OFDM_LOW_2G_6_9, rates->ofdm_low_2g);
	if (i < 4)
		return FIELD_GET(OFDM_LOW_2G_12_18, rates->ofdm_low_2g);

	return nibble(rates->ofdm_high_2g, i - 4);
}

static int rate_reduction(const struct bcm4360_board *board, bool is_5ghz,
			  unsigned int subband, unsigned int rate)
{
	int steps;

	if (rate >= BCM4360_TXRATE_MCS)
		steps = mcs_reduction(board, is_5ghz, subband,
				      rate - BCM4360_TXRATE_MCS);
	else if (rate >= BCM4360_TXRATE_OFDM)
		steps = ofdm_reduction(board, is_5ghz, subband,
				       rate - BCM4360_TXRATE_OFDM);
	else
		steps = nibble(board->rates.cck_2g, rate);

	return steps * RATE_STEP;
}

static int trusted_min(const struct bcm4360_board *board)
{
	if (board->fem_ctrl == FEM_CTRL_3 &&
	    FIELD_GET(BCM4360_BFL3_FEM_SUBTYPE, board->boardflags3) ==
	    FEM_SUBTYPE_2)
		return TRUSTED_MIN_FEM_3_2;

	return TRUSTED_MIN;
}

static bool group_exists(enum bcm4360_txgroup group, bool is_5ghz)
{
	return is_5ghz ? group != BCM4360_TXGROUP_CCK :
			 group != BCM4360_TXGROUP_VHT;
}

/* Choose the groups of rates that are strong enough on all chains */
static void select_rates(struct bcm4360_txpower *power, bool is_5ghz,
			 int lowest)
{
	unsigned int c, g, i;

	for (g = 0; g < ARRAY_SIZE(txgroups); g++) {
		bool strong = group_exists(g, is_5ghz);

		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			for (i = 0; i < txgroups[g].num; i++)
				if (power->rate[c][txgroups[g].first + i] <
				    lowest)
					strong = false;
		if (!strong)
			continue;
		power->groups |= BIT(g);
		power->rates |= GENMASK(txgroups[g].first + txgroups[g].num - 1,
					txgroups[g].first);
	}
}

/* Returns the highest power of the rates in @rates */
static int highest_rate(const s16 *rate, u32 rates)
{
	int highest = S16_MIN;
	unsigned int r;

	for (r = 0; r < BCM4360_NUM_TXRATES; r++)
		if (rates & BIT(r))
			highest = max_t(int, highest, rate[r]);

	return highest;
}

static void calc_offsets(struct bcm4360_txpower *power)
{
	unsigned int c, r;
	int offset;

	for (r = 0; r < BCM4360_NUM_TXRATES; r++) {
		if (!(power->rates & BIT(r)))
			continue;
		offset = 0;
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			offset = max(offset,
				     power->target[c] - power->rate[c][r]);
		/* Towards less power */
		offset = DIV_ROUND_UP(offset, 2);
		if (offset > BCM4360_TXOFFSET_MAX)
			power->rates &= ~BIT(r);
		else
			power->offset[r] = offset;
	}
}

static int calc_target(const struct bcm4360_board *board, bool is_5ghz,
		       struct bcm4360_txpower *power)
{
	const int lowest = trusted_min(board);
	const u32 all = is_5ghz ? GENMASK(BCM4360_NUM_TXRATES - 1,
					  BCM4360_TXRATE_OFDM) :
				  GENMASK(BCM4360_TXRATE_MCS + 7,
					  BCM4360_TXRATE_CCK);
	unsigned int c;
	int target;

	/*
	 * Without this, all rates would stay enabled if none of them is strong
	 * enough, and the detector could not control their power.
	 */
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		if (highest_rate(power->rate[c], all) < lowest)
			return -ERANGE;

	select_rates(power, is_5ghz, lowest);
	if (!power->groups)
		return -ERANGE;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		target = highest_rate(power->rate[c], power->rates);
		if (target > POWER_MAX)
			return -EINVAL;
		power->target[c] = target;
	}
	calc_offsets(power);

	return 0;
}

static void calc_rates(const struct bcm4360_board *board, bool is_5ghz,
		       const int *ceiling,
		       const struct bcm4360_txpower_limits *limits,
		       struct bcm4360_txpower *power)
{
	const int regulatory = clamp(limits->regulatory, S8_MIN, S8_MAX);
	const int user = clamp(limits->user, S8_MIN, S8_MAX);
	unsigned int c, r;
	int val;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		for (r = 0; r < BCM4360_NUM_TXRATES; r++) {
			val = ceiling[c] - rate_reduction(board, is_5ghz,
							  power->subband, r);
			val = min3(val, ceiling[c], regulatory) - BACKOFF;
			power->rate[c][r] = min(val, user);
		}
	}
}

/* Returns the ceiling of a chain, or -EINVAL if it cannot be right */
static int chain_ceiling(const struct bcm4360_board_chain *chain, bool is_5ghz,
			 unsigned int subband)
{
	int ceiling = is_5ghz ? chain->maxpwr_5g[subband] : chain->maxpwr_2g;

	return ceiling && ceiling <= POWER_MAX ? ceiling : -EINVAL;
}

static void set_lowest_power(struct bcm4360_txpower *power)
{
	power->usable = false;
	power->groups = 0;
	power->rates = 0;
	memset(power->target, BCM4360_TXTARGET_MIN, sizeof(power->target));
	memset(power->offset, BCM4360_TXOFFSET_MAX, sizeof(power->offset));
}

/**
 * bcm4360_txpower_calc() - calculate the settings for the transmit power
 * @board: board data
 * @freq: centre frequency of a channel of 20 MHz, in MHz
 * @is_5ghz: the channel is in the 5 GHz band
 * @limits: limits that do not come from the board
 * @power: result, with the lowest possible power after an error
 *
 * Return: 0, -ERANGE if the limits are too low for the power loop, so that it
 * is not possible to transmit on the channel, or -EINVAL if the board data
 * cannot be right.
 */
int bcm4360_txpower_calc(const struct bcm4360_board *board, u16 freq,
			 bool is_5ghz,
			 const struct bcm4360_txpower_limits *limits,
			 struct bcm4360_txpower *power)
{
	int ceiling[BCM4360_PHY_CHAINS], highest[BCM4360_PHY_CHAINS];
	const struct bcm4360_board_chain *chain;
	unsigned int c;
	int err;

	memset(power, 0, sizeof(*power));
	set_lowest_power(power);
	power->subband = is_5ghz ? bcm4360_txpower_subband(freq) : 0;
	bcm4360_pdet_offsets(board, is_5ghz, power->subband,
			     power->pdet_offset);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		chain = &board->chain[c];
		ceiling[c] = chain_ceiling(chain, is_5ghz, power->subband);
		if (ceiling[c] < 0)
			return ceiling[c];
		highest[c] = bcm4360_est_power(is_5ghz ?
					       chain->pa_5g[power->subband] :
					       chain->pa_2g,
					       power->est_power[c]);
		if (highest[c] < 0)
			return -EINVAL;
	}

	calc_rates(board, is_5ghz, ceiling, limits, power);
	err = calc_target(board, is_5ghz, power);

	/*
	 * The loop can only lower the power if it can see one above the target.
	 * Otherwise it would end at its highest gain.
	 */
	for (c = 0; !err && c < BCM4360_PHY_CHAINS; c++)
		if (highest[c] <= power->target[c])
			err = -EINVAL;

	if (err)
		set_lowest_power(power);
	else
		power->usable = true;

	return err;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_txpower_calc);
