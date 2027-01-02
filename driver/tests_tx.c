// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * KUnit tests for transmission: power, conditions and headers
 *
 * The expected values were calculated outside of the kernel, as in tests.c.
 */

#include <linux/ieee80211.h>
#include <linux/jiffies.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <kunit/test.h>
#include <net/mac80211.h>

#include "srom.h"
#include "tx.h"
#include "txguard.h"
#include "txpower.h"

/* No limit other than those of the board */
#define NO_LIMIT			1000

static const struct bcm4360_txpower_limits no_limits = { NO_LIMIT, NO_LIMIT };

/* A board with different values everywhere */
static struct bcm4360_board *tx_board_create(struct kunit *test)
{
	static const s16 pa[][BCM4360_NUM_PA_PARAMS] = {
		{ -100, 6500, -700 }, { 50, 5800, -650 },
	};
	static const u8 maxpwr_2g[] = { 78, 74 };
	static const u8 maxpwr_5g[][BCM4360_NUM_5G_SUBBANDS] = {
		{ 80, 70, 84, 40 }, { 76, 82, 72, 39 },
	};
	struct bcm4360_board *board = kunit_kzalloc(test, sizeof(*board),
						    GFP_KERNEL);
	struct bcm4360_board_chain *chain;
	unsigned int c, i;

	KUNIT_ASSERT_NOT_NULL(test, board);

	board->board_type = 0x0117;
	board->boardflags3 = 1;
	board->fem_ctrl = 2;
	board->fem_2g.pdet_gain = 16;
	board->fem_5g.pdet_gain = 16;
	board->subband5g_version = 4;
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		chain = &board->chain[c];
		chain->maxpwr_2g = maxpwr_2g[c];
		memcpy(chain->maxpwr_5g, maxpwr_5g[c],
		       sizeof(chain->maxpwr_5g));
		memcpy(chain->pa_2g, pa[c], sizeof(chain->pa_2g));
		for (i = 0; i < BCM4360_NUM_5G_SUBBANDS; i++)
			memcpy(chain->pa_5g[i], pa[c],
			       sizeof(chain->pa_5g[i]));
	}
	/* A third chain must not have any influence */
	memset(&board->chain[2], 0xff, sizeof(board->chain[2]));

	board->rates = (struct bcm4360_board_rates) {
		.cck_2g = 0x3210,
		.ofdm_low_2g = 0x0e42,
		.ofdm_high_2g = 0x8642,
		.mcs_2g = 0xa9876542,
		.mcs_5g = { 0x11111111, 0x76543210, 0x98765431 },
		.mcs_low_5g = { 0x000, 0x001, 0x00d },
		.mcs89 = { 0x3000, 0x0000, 0x0020 },
	};

	return board;
}

static struct bcm4360_txpower *txpower_create(struct kunit *test)
{
	struct bcm4360_txpower *power = kunit_kzalloc(test, sizeof(*power),
						      GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, power);

	return power;
}

static void txpower_subband_test(struct kunit *test)
{
	static const struct {
		u16 freq;
		u8 subband;
	} cases[] = {
		{ 4920, 3 }, { 5169, 3 }, { 5170, 0 }, { 5180, 0 }, { 5249, 0 },
		{ 5250, 1 }, { 5320, 1 }, { 5499, 1 }, { 5500, 2 }, { 5720, 2 },
		{ 5744, 2 }, { 5745, 3 }, { 5825, 3 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++)
		KUNIT_EXPECT_EQ_MSG(test,
				    bcm4360_txpower_subband(cases[i].freq),
				    cases[i].subband, "%u MHz", cases[i].freq);
}

static void txpower_antenna_gain_test(struct kunit *test)
{
	static const struct {
		u8 stored[BCM4360_MAX_CHAINS];
		int gain;
	} cases[] = {
		/* The known board, at 2.4 and 5 GHz */
		{ { 0x06, 0x06, 0x06 }, 24 },
		{ { 0x86, 0x86, 0x86 }, 26 },
		/* The largest one counts, no matter where it is */
		{ { 0x02, 0x42, 0x01 }, 9 },
		{ { 0xc4, 0x04, 0x44 }, 19 },
		{ { 0x00, 0x01, 0x85 }, 22 },
		{ { 0x00, 0x00, 0x00 }, 0 },
		{ { 0xdf, 0x00, 0x00 }, 127 },
		/* Not all of them are given */
		{ { 0xff, 0x03, 0xff }, 12 },
		{ { 0xff, 0xff, 0x00 }, 0 },
		/* None is given, or one cannot be right */
		{ { 0xff, 0xff, 0xff }, -EINVAL },
		{ { 0x20, 0x06, 0x06 }, -EINVAL },
		{ { 0x06, 0x06, 0x3f }, -EINVAL },
		{ { 0xff, 0xfe, 0x06 }, -EINVAL },
	};
	struct bcm4360_board *board = tx_board_create(test);
	unsigned int c, i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		for (c = 0; c < BCM4360_MAX_CHAINS; c++) {
			board->chain[c].antenna_gain_2g = cases[i].stored[c];
			board->chain[c].antenna_gain_5g = 0x07;
		}
		KUNIT_EXPECT_EQ_MSG(test, bcm4360_antenna_gain(board, false),
				    cases[i].gain, "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, bcm4360_antenna_gain(board, true),
				    28, "case %u", i);
	}
}

static void txpower_regulatory_test(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(20, 0, 1), 80);
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(20, 24, 1), 56);
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(20, 24, 2), 44);
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(0, 8, 1), -8);
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(INT_MAX, 0, 1), 508);
	KUNIT_EXPECT_EQ(test, bcm4360_regulatory_limit(INT_MIN, 0, 2), -524);
}

static void txpower_est_power_test(struct kunit *test)
{
	static const u8 index[] = { 0, 1, 10, 32, 64, 100, 127 };
	static const struct {
		s16 pa[BCM4360_NUM_PA_PARAMS];
		int highest;
		u16 table[ARRAY_SIZE(index)];
	} cases[] = {
		{ { -100, 6500, -700 }, 102, { 102, 101, 98, 88, 72, 48, 24 } },
		{ { 50, 5800, -650 }, 91, { 91, 90, 83, 67, 46, 24, 8 } },
		{ { -77, 6155, -673 }, 96, { 96, 96, 92, 81, 64, 40, 18 } },
		/* The last entries are negative, a byte as well */
		{ { -50, 5600, -730 }, 88, { 88, 87, 82, 68, 46, 19, 0xfd } },
		/* Both limits */
		{ { 0, 9000, -2500 }, 127,
		  { 127, 127, 116, 63, 0xf8, 0xf8, 0xf8 } },
		/* Long rows of equal values */
		{ { 0, 4096, -32 }, 64, { 64, 64, 64, 63, 62, 61, 60 } },
		{ { 0, 2112, 0 }, 33, { 33, 33, 33, 33, 33, 33, 33 } },
		/* Nothing programmed */
		{ { 0, 0, 0 }, 0, { } },
	};
	static const s16 invalid[][BCM4360_NUM_PA_PARAMS] = {
		/* The denominator is not positive, first for the last ones */
		{ -300, 9000, -100 }, { S16_MIN, 0, 0 },
		/* The power rises, in the last case only by 1 in the middle */
		{ 0, 4000, 300 }, { -200, 6000, 0 }, { 0, 4096, 8 },
	};
	u16 table[BCM4360_NUM_EST_POWER];
	unsigned int i, k;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		KUNIT_EXPECT_EQ(test, bcm4360_est_power(cases[i].pa, table),
				cases[i].highest);
		for (k = 0; k < ARRAY_SIZE(index); k++)
			KUNIT_EXPECT_EQ_MSG(test, table[index[k]],
					    cases[i].table[k],
					    "case %u, entry %u", i, index[k]);
	}

	for (i = 0; i < ARRAY_SIZE(invalid); i++)
		KUNIT_EXPECT_EQ(test, bcm4360_est_power(invalid[i], table),
				-EINVAL);
}

static void txpower_pdet_offsets_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);
	u32 table[BCM4360_NUM_PDET_OFFSETS];
	unsigned int i;
	u32 want;

	board->chain[0].pdet_offset_2g_40m = 0x2;
	board->chain[1].pdet_offset_2g_40m = 0xf;
	board->chain[0].pdet_offset_cck = 0x8;
	board->chain[1].pdet_offset_cck = 0x7;
	board->chain[0].pdet_offset_5g_40m = 0x4321;
	board->chain[1].pdet_offset_5g_40m = 0xa765;
	board->chain[0].pdet_offset_5g_80m = 0xcba9;
	board->chain[1].pdet_offset_5g_80m = 0x0fed;

	bcm4360_pdet_offsets(board, false, 0, table);
	for (i = 0; i < ARRAY_SIZE(table); i++) {
		want = i == 5 ? 0xff02 : i == 17 ? 0x07f8 : 0;
		KUNIT_EXPECT_EQ_MSG(test, table[i], want, "entry %u", i);
	}

	board->pdet_offset_2g_unused = true;
	bcm4360_pdet_offsets(board, false, 0, table);
	KUNIT_EXPECT_EQ(test, table[5], 0);
	KUNIT_EXPECT_EQ(test, table[17], 0x07f8);

	bcm4360_pdet_offsets(board, true, 3, table);
	for (i = 0; i < ARRAY_SIZE(table); i++) {
		switch (i) {
		case 1:
		case 5:
		case 6:
		case 14:
			want = 0xfa04;
			break;
		case 10:
			want = 0x00fc;
			break;
		default:
			want = 0;
			break;
		}
		KUNIT_EXPECT_EQ_MSG(test, table[i], want, "entry %u", i);
	}
}

/**
 * struct txpower_case - a calculation of the transmit power
 * @name: what it is about
 * @freq: centre frequency in MHz
 * @regulatory: limit in units of 0.25 dBm
 * @user: limit in units of 0.25 dBm
 * @flags3: board flags 3
 * @err: expected result
 * @groups: expected groups of rates
 * @rates: expected rates
 * @target: expected targets
 * @offset: expected offsets
 */
struct txpower_case {
	const char *name;
	u16 freq;
	s16 regulatory;
	s16 user;
	u32 flags3;
	int err;
	u8 groups;
	u32 rates;
	u8 target[BCM4360_PHY_CHAINS];
	u8 offset[BCM4360_NUM_TXRATES];
};

#define ALL_31								\
	{ 31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31,			\
	  31, 31, 31, 31, 31, 31, 31, 31, 31, 31, 31 }

static const struct txpower_case txpower_cases[] = {
	{
		"2.4 GHz, board limit", 2437, NO_LIMIT, NO_LIMIT, 1, 0,
		0x7, 0x0fffff, { 72, 68 },
		{ 0, 1, 2, 3, 2, 2, 4, 4, 2, 4, 6, 8,
		  2, 0, 0, 4, 5, 6, 7, 8, 31, 31 },
	}, {
		/* Differences that are not even are rounded up */
		"2.4 GHz, regulatory limit", 2437, 73, NO_LIMIT, 1, 0,
		0x7, 0x0fffff, { 67, 67 },
		{ 0, 1, 2, 3, 2, 2, 4, 4, 2, 4, 6, 8,
		  2, 0, 0, 4, 5, 6, 7, 8, 31, 31 },
	}, {
		"2.4 GHz, user limit", 2437, NO_LIMIT, 40, 1, 0,
		0x7, 0x0fffff, { 40, 40 },
		{ [20] = 31, [21] = 31 },
	}, {
		"2.4 GHz, lowest possible limit", 2437, 26, NO_LIMIT, 1, 0,
		0x7, 0x0fffff, { 20, 20 },
		{ [20] = 31, [21] = 31 },
	}, {
		"2.4 GHz, limit too low", 2437, 25, NO_LIMIT, 1, -ERANGE,
		0, 0, { 4, 4 }, ALL_31,
	}, {
		"no user limit known yet", 2437, NO_LIMIT, 0, 1, -ERANGE,
		0, 0, { 4, 4 }, ALL_31,
	}, {
		"negative limit", 5180, -500, NO_LIMIT, 1, -ERANGE,
		0, 0, { 4, 4 }, ALL_31,
	}, {
		"5 GHz, sub-band 0", 5180, NO_LIMIT, NO_LIMIT, 1, 0,
		0xe, 0x3ffff0, { 72, 68 },
		{ 31, 31, 31, 31 },
	}, {
		"5 GHz, sub-band 1", 5300, 60, NO_LIMIT, 1, 0,
		0xe, 0x3ffff0, { 54, 54 },
		{ 31, 31, 31, 31, [20] = 1, [21] = 2 },
	}, {
		"5 GHz, sub-band 2", 5600, NO_LIMIT, NO_LIMIT, 1, 0,
		0xe, 0x3ffff0, { 78, 66 },
		{ 31, 31, 31, 31, 1, 1, 0, 0, 3, 4, 5, 6,
		  1, 0, 0, 3, 4, 5, 6, 7, 8, 9 },
	}, {
		/* MCS 9 is too weak now, so that there is no VHT */
		"5 GHz, fifth bit", 5600, NO_LIMIT, NO_LIMIT, 0x801, 0,
		0x6, 0x0ffff0, { 78, 66 },
		{ 31, 31, 31, 31, 1, 1, 0, 0, 3, 4, 5, 6,
		  1, 0, 0, 3, 4, 5, 6, 7, 31, 31 },
	}, {
		/* Only OFDM is strong enough on both chains */
		"5 GHz, sub-band 3", 5785, NO_LIMIT, NO_LIMIT, 1, 0,
		0x2, 0x000ff0, { 34, 33 },
		{ 31, 31, 31, 31, 1, 1, 0, 0, 3, 4, 5, 6,
		  31, 31, 31, 31, 31, 31, 31, 31, 31, 31 },
	},
};

static void txpower_expect(struct kunit *test, const char *name,
			   const struct bcm4360_txpower *power,
			   const struct txpower_case *want)
{
	unsigned int i;

	KUNIT_EXPECT_EQ_MSG(test, power->usable, !want->err, "%s", name);
	KUNIT_EXPECT_EQ_MSG(test, power->groups, want->groups, "%s", name);
	KUNIT_EXPECT_EQ_MSG(test, power->rates, want->rates, "%s", name);
	for (i = 0; i < BCM4360_PHY_CHAINS; i++)
		KUNIT_EXPECT_EQ_MSG(test, power->target[i], want->target[i],
				    "%s, chain %u", name, i);
	for (i = 0; i < BCM4360_NUM_TXRATES; i++)
		KUNIT_EXPECT_EQ_MSG(test, power->offset[i], want->offset[i],
				    "%s, rate %u", name, i);
}

static void txpower_calc_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_txpower *power = txpower_create(test);
	const struct txpower_case *tc;
	unsigned int i;
	int err;

	for (i = 0; i < ARRAY_SIZE(txpower_cases); i++) {
		tc = &txpower_cases[i];
		board->boardflags3 = tc->flags3;
		err = bcm4360_txpower_calc(board, tc->freq, tc->freq > 5000,
					   &(struct bcm4360_txpower_limits) {
						tc->regulatory, tc->user },
					   power);
		KUNIT_EXPECT_EQ_MSG(test, err, tc->err, "%s", tc->name);
		txpower_expect(test, tc->name, power, tc);
	}
}

/* No rate of any chain may be sent with more than its limit */
static void txpower_limit_test(struct kunit *test)
{
	/* What the rates of the test board are below the limit of a chain */
	static const u8 reduction[] = {
		0, 2, 4, 6, 4, 4, 8, 8, 4, 8, 12, 16,
		4, 0, 0, 8, 10, 12, 14, 16,
	};
	static const u8 maxpwr[BCM4360_PHY_CHAINS] = { 78, 74 };
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_txpower *power = txpower_create(test);
	struct bcm4360_txpower_limits limits = { .user = NO_LIMIT };
	int real, highest, limit;
	unsigned int c, r;

	for (limit = -20; limit <= 127; limit++) {
		limits.regulatory = limit;
		KUNIT_ASSERT_EQ_MSG(test,
				    bcm4360_txpower_calc(board, 2437, false,
							 &limits, power),
				    limit < 26 ? -ERANGE : 0, "limit %d",
				    limit);
		if (limit < 26)
			continue;
		KUNIT_EXPECT_EQ_MSG(test, power->rates, 0x0fffff, "limit %d",
				    limit);
		for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
			KUNIT_EXPECT_EQ_MSG(test, power->target[c],
					    min(limit, maxpwr[c]) - 6,
					    "limit %d, chain %u", limit, c);
			for (r = 0; r < ARRAY_SIZE(reduction); r++) {
				highest = min(limit, maxpwr[c] - reduction[r]);
				real = power->target[c] - 2 * power->offset[r];
				KUNIT_EXPECT_LE_MSG(test, real, highest - 6,
						    "limit %d, chain %u, rate %u",
						    limit, c, r);
			}
		}
	}
}

/* The limits of the known board, if all rates may have the same power */
static void txpower_known_board_test(struct kunit *test)
{
	static const struct {
		u16 freq;
		u8 target;
	} cases[] = {
		{ 2412, 74 }, { 2472, 74 }, { 5180, 66 }, { 5300, 70 },
		{ 5600, 70 }, { 5785, 70 },
	};
	static const u8 maxpwr_5g[] = { 72, 76, 76, 76 };
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_txpower *power = txpower_create(test);
	unsigned int c, i;

	memset(&board->rates, 0, sizeof(board->rates));
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		board->chain[c].maxpwr_2g = 80;
		memcpy(board->chain[c].maxpwr_5g, maxpwr_5g, sizeof(maxpwr_5g));
	}

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		KUNIT_EXPECT_EQ(test,
				bcm4360_txpower_calc(board, cases[i].freq,
						     cases[i].freq > 5000,
						     &no_limits, power), 0);
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			KUNIT_EXPECT_EQ_MSG(test, power->target[c],
					    cases[i].target,
					    "%u MHz, chain %u", cases[i].freq,
					    c);
	}
}

static void txpower_expect_refused(struct kunit *test,
				   const struct bcm4360_board *board, int err)
{
	static const struct txpower_case refused = {
		.err = -EINVAL, .target = { 4, 4 }, .offset = ALL_31,
	};
	struct bcm4360_txpower *power = txpower_create(test);

	KUNIT_EXPECT_EQ(test,
			bcm4360_txpower_calc(board, 5785, true, &no_limits,
					     power), err);
	txpower_expect(test, "refused", power, &refused);
}

static void txpower_invalid_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_board_chain *chain = &board->chain[1];

	/* This front-end needs more power, but OFDM 54 has less */
	board->fem_ctrl = 3;
	board->boardflags3 = 2;
	txpower_expect_refused(test, board, -ERANGE);
	board->boardflags3 = 1;

	chain->maxpwr_5g[3] = 0;
	txpower_expect_refused(test, board, -EINVAL);
	chain->maxpwr_5g[3] = 0xff;
	txpower_expect_refused(test, board, -EINVAL);
	chain->maxpwr_5g[3] = 128;
	txpower_expect_refused(test, board, -EINVAL);
	chain->maxpwr_5g[3] = 39;

	/* No PA parameters, which would mean 0 dBm for all readings */
	memset(chain->pa_5g[3], 0, sizeof(chain->pa_5g[3]));
	txpower_expect_refused(test, board, -EINVAL);
	memset(chain->pa_5g[3], 0xff, sizeof(chain->pa_5g[3]));
	txpower_expect_refused(test, board, -EINVAL);
	chain->pa_5g[3][0] = S16_MIN;
	txpower_expect_refused(test, board, -EINVAL);

	/* The power rises with the index */
	chain->pa_5g[3][0] = 0;
	chain->pa_5g[3][1] = 5000;
	chain->pa_5g[3][2] = 100;
	txpower_expect_refused(test, board, -EINVAL);

	/* The detector cannot show more than the target of 33 */
	chain->pa_5g[3][0] = 0;
	chain->pa_5g[3][1] = 33 * 64;
	chain->pa_5g[3][2] = 0;
	txpower_expect_refused(test, board, -EINVAL);
}

static struct kunit_case txpower_cases_list[] = {
	KUNIT_CASE(txpower_subband_test),
	KUNIT_CASE(txpower_antenna_gain_test),
	KUNIT_CASE(txpower_regulatory_test),
	KUNIT_CASE(txpower_est_power_test),
	KUNIT_CASE(txpower_pdet_offsets_test),
	KUNIT_CASE(txpower_calc_test),
	KUNIT_CASE(txpower_limit_test),
	KUNIT_CASE(txpower_known_board_test),
	KUNIT_CASE(txpower_invalid_test),
	{ }
};

static struct kunit_suite txpower_suite = {
	.name = "bcm4360-txpower",
	.test_cases = txpower_cases_list,
};

static void txguard_temp_offset_test(struct kunit *test)
{
	static const struct {
		u8 stored;
		int offset;
	} cases[] = {
		{ 0x00, 0 }, { 0xff, 0 },
		{ 0x01, -16 }, { 0x0f, -16 }, { 0x10, -16 },
		{ 0x11, -15 }, { 0x1f, -1 }, { 0x20, 0 }, { 0x21, 1 },
		{ 0x2f, 15 }, { 0x30, 16 }, { 0x31, 16 }, { 0x7f, 16 },
		{ 0x80, -16 }, { 0xfe, -16 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++)
		KUNIT_EXPECT_EQ_MSG(test, bcm4360_temp_offset(cases[i].stored),
				    cases[i].offset, "0x%02x", cases[i].stored);
}

static void txguard_temperature_test(struct kunit *test)
{
	static const struct {
		s16 reading[BCM4360_PHY_CHAINS][BCM4360_NUM_TEMP_READINGS];
		int offset;
		int celsius;
		int chain[BCM4360_PHY_CHAINS];
		bool valid;
	} cases[] = {
		{ { { 292, 0, 0, -293 }, { 292, 0, 0, -293 } },
		  0, 40, { 40, 39 }, true },
		{ { { 292, 0, 0, -293 }, { 292, 0, 0, -293 } },
		  3, 43, { 43, 42 }, true },
		{ { { 292, 0, 0, -293 }, { 292, 0, 0, -293 } },
		  -16, 24, { 24, 23 }, true },
		{ { { 160, -170, 165, -140 }, { 150, -160, 170, -145 } },
		  0, 33, { 33, 33 }, true },
		{ { { 40, -30, 30, -40 }, { 40, -30, 30, -40 } },
		  0, 97, { 97, 97 }, true },
		/* The examples in the description of the sensor */
		{ { { 0, -351, 0, -350 }, { 0, -351, 0, -350 } },
		  0, 24, { 24, 23 }, true },
		{ { { 0, 15, 0, 15 }, { 0, 15, 0, 15 } },
		  0, 120, { 119, 120 }, false },
		/* On both sides of the limit */
		{ { { 70, 0, 0, -69 }, { 70, 0, 0, -69 } },
		  0, 98, { 98, 97 }, true },
		{ { { 71, 0, 0, -69 }, { 71, 0, 0, -69 } },
		  0, 97, { 97, 97 }, true },
		/* A converter that does not work, on one or both chains */
		{ { { 0, 0, 0, 0 }, { 0, 0, 0, 0 } },
		  0, 116, { 116, 116 }, false },
		{ { { -1, -1, -1, -1 }, { -1, -1, -1, -1 } },
		  0, 116, { 116, 116 }, false },
		{ { { 20, 20, 20, 20 }, { 292, 0, 0, -293 } },
		  0, 116, { 116, 39 }, false },
		{ { { 511, 0, 0, -74 }, { 292, 0, 0, -293 } },
		  0, 40, { 40, 39 }, false },
		{ { { 292, 0, 0, -293 }, { 73, 0, 0, -512 } },
		  0, 40, { 40, 39 }, false },
		/* As on a card from a chain that does not receive */
		{ { { 4, 4, 4, 3 }, { 9, -245, 9, -245 } },
		  0, 115, { 115, 49 }, false },
		{ { { 4, 3, 4, 3 }, { 4, 3, 4, 3 } },
		  0, 115, { 115, 115 }, false },
		/* The readings of chain 0 differ by 8 and by 9 */
		{ { { 0, -4, 4, -4 }, { 0, -5, 4, -5 } },
		  0, 114, { 114, 114 }, false },
		{ { { 0, -5, 4, -5 }, { 0, -5, 4, -5 } },
		  0, 114, { 114, 114 }, true },
		/* The halves of the readings of a chain differ too much */
		{ { { 273, 0, 0, -313 }, { 292, 0, 0, -293 } },
		  0, 39, { 39, 39 }, true },
		{ { { 272, 0, 0, -313 }, { 292, 0, 0, -293 } },
		  0, 40, { 40, 39 }, false },
		{ { { 292, 0, 0, -293 }, { 313, 0, 0, -272 } },
		  0, 40, { 40, 39 }, false },
		/* Only one half has a signal, or it has the wrong sign */
		{ { { 139, 0, 0, 0 }, { 139, 0, 0, 0 } },
		  0, 98, { 98, 97 }, false },
		{ { { 0, 0, 10, -5 }, { 10, 0, 5, 0 } },
		  0, 114, { 114, 114 }, false },
		{ { { -10, 10, -10, 10 }, { 292, 0, 0, -293 } },
		  0, 121, { 121, 39 }, false },
		/* The chains differ by 10 and by 11 degrees */
		{ { { 292, 0, 0, -293 }, { 250, 0, 0, -251 } },
		  0, 50, { 40, 50 }, true },
		{ { { 292, 0, 0, -293 }, { 247, 0, 0, -248 } },
		  0, 51, { 40, 51 }, false },
		/* Impossible temperatures, which do not fit into 32 bits */
		{ { { -511, 510, -511, 510 }, { -511, 510, -511, 510 } },
		  0, 384, { 381, 384 }, false },
		{ { { 510, -511, 510, -511 }, { 510, -511, 510, -511 } },
		  0, -149, { -149, -152 }, false },
	};
	struct bcm4360_temperature temp;
	unsigned int c, i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		memcpy(temp.reading, cases[i].reading, sizeof(temp.reading));
		bcm4360_temperature_calc(&temp, cases[i].offset);
		KUNIT_EXPECT_EQ_MSG(test, temp.celsius, cases[i].celsius,
				    "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, temp.valid, cases[i].valid,
				    "case %u", i);
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			KUNIT_EXPECT_EQ_MSG(test, temp.chain[c],
					    cases[i].chain[c],
					    "case %u, chain %u", i, c);
	}
}

/* Without a signal, there is only noise. It must be hot and not valid. */
static void txguard_dead_sensor_test(struct kunit *test)
{
	struct bcm4360_temperature temp = { };
	struct bcm4360_heat heat;
	unsigned int bits, c, i;

	/* Each reading is 0 or 1 */
	for (bits = 0; bits < 256; bits++) {
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			for (i = 0; i < BCM4360_NUM_TEMP_READINGS; i++)
				temp.reading[c][i] = bits >> (4 * c + i) & 1;
		bcm4360_temperature_calc(&temp, 0);
		KUNIT_EXPECT_GE_MSG(test, temp.celsius, 115, "0x%02x", bits);
		KUNIT_EXPECT_LE_MSG(test, temp.celsius, 117, "0x%02x", bits);
		KUNIT_EXPECT_FALSE_MSG(test, temp.valid, "0x%02x", bits);

		heat = (struct bcm4360_heat) { };
		bcm4360_heat_update(&heat, &temp, 5, 1000);
		KUNIT_EXPECT_TRUE_MSG(test, heat.hot, "0x%02x", bits);
	}
}

static void txguard_heat_test(struct kunit *test)
{
	/* One after the other, one second apart */
	static const struct {
		bool valid;
		int celsius;
		bool hot;
		u8 since;
	} steps[] = {
		{ true, 40, false },
		{ true, 97, false },
		{ true, 98, true, 2 },
		{ true, 97, true, 2 },		/* not yet cool enough */
		{ true, 94, true, 2 },
		{ true, 93, false },
		{ true, 97, false },
		{ false, 40, true, 7 },		/* failed */
		{ false, 200, true, 7 },
		{ true, 97, false },		/* was never hot */
		{ false, 40, true, 10 },
		{ true, 98, true, 10 },		/* hot as well */
		{ true, 94, true, 10 },
		{ false, 40, true, 10 },
		{ true, 94, true, 10 },		/* still not cool enough */
		{ true, 90, false },
		{ true, 130, true, 16 },
	};
	struct bcm4360_heat heat = { };
	struct bcm4360_temperature temp = { };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(steps); i++) {
		temp.valid = steps[i].valid;
		temp.celsius = steps[i].celsius;
		bcm4360_heat_update(&heat, &temp, 5, 1000 + i);
		KUNIT_EXPECT_EQ_MSG(test, heat.hot, steps[i].hot, "step %u", i);
		KUNIT_EXPECT_EQ_MSG(test, heat.timed, steps[i].hot, "step %u",
				    i);
		if (steps[i].hot)
			KUNIT_EXPECT_EQ_MSG(test, heat.since,
					    1000 + steps[i].since, "step %u",
					    i);
	}

	/* The time starts again after a stop, but the chip is still hot */
	heat.timed = false;
	temp = (struct bcm4360_temperature) { .valid = true, .celsius = 95 };
	bcm4360_heat_update(&heat, &temp, 5, 2000);
	KUNIT_EXPECT_TRUE(test, heat.hot);
	KUNIT_EXPECT_TRUE(test, heat.timed);
	KUNIT_EXPECT_EQ(test, heat.since, 2000);
}

static void txguard_heat_lasting_test(struct kunit *test)
{
	static const struct bcm4360_temperature readings[] = {
		{ .valid = true, .celsius = 98 },
		{ .valid = true, .celsius = 95 },	/* does not end it */
		{ .valid = false },
	};
	static const struct bcm4360_temperature normal = {
		.valid = true, .celsius = 93,
	};
	/* The time wraps in between */
	const unsigned long start = -5UL * HZ;
	struct bcm4360_heat heat = { };
	unsigned long now;
	unsigned int i;

	KUNIT_EXPECT_FALSE(test, bcm4360_heat_is_lasting(&heat, start));

	for (i = 0; i < 20; i++) {
		now = start + i * HZ;
		bcm4360_heat_update(&heat, &readings[i % ARRAY_SIZE(readings)],
				    5, now);
		KUNIT_EXPECT_EQ_MSG(test, bcm4360_heat_is_lasting(&heat, now),
				    i >= 13, "%u s", i);
	}

	now = start + 20 * HZ;
	bcm4360_heat_update(&heat, &normal, 5, now);
	KUNIT_EXPECT_FALSE(test, bcm4360_heat_is_lasting(&heat, now));
}

/* Add @num readings of @value, in the form of the register */
static void idle_add_readings(struct bcm4360_idle_detector *detector, int value,
			      unsigned int num)
{
	while (num--)
		bcm4360_idle_add(detector, value << 2 & GENMASK(11, 2));
}

static void txguard_idle_test(struct kunit *test)
{
	static const struct {
		int first;
		unsigned int num_first;
		int other;
		unsigned int num_other;
		int value;
		bool valid;
	} cases[] = {
		{ -300, 64, 0, 0, -300, true },
		{ -100, 32, -103, 32, -102, true },
		{ -511, 64, 0, 0, -511, true },
		/* The limit is for the average */
		{ -74, 64, 0, 0, -74, true },
		{ -73, 64, 0, 0, -73, false },
		{ -73, 63, -74, 1, -74, true },
		{ 510, 1, -300, 63, -288, true },
		{ 0, 64, 0, 0, 0, false },
		{ 100, 32, 103, 32, 101, false },
		/* Each reading counts, whatever its position */
		{ -512, 1, -300, 63, -304, false },
		{ -300, 63, 511, 1, -288, false },
		{ -512, 64, 0, 0, -512, false },
		{ 511, 64, 0, 0, 511, false },
		/* Not complete, or too many */
		{ 0, 0, 0, 0, 0, false },
		{ -300, 63, 0, 0, -296, false },
		{ -300, 65, 0, 0, -305, false },
	};
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_idle_detector detector;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		detector = (struct bcm4360_idle_detector) { };
		idle_add_readings(&detector, cases[i].first,
				  cases[i].num_first);
		idle_add_readings(&detector, cases[i].other,
				  cases[i].num_other);
		detector.played = true;
		bcm4360_idle_finish(&detector, board, -74);
		KUNIT_EXPECT_EQ_MSG(test, detector.value, cases[i].value,
				    "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, detector.valid, cases[i].valid,
				    "case %u", i);
	}

	/* The tone has ended too early */
	detector = (struct bcm4360_idle_detector) { };
	idle_add_readings(&detector, -300, 64);
	bcm4360_idle_finish(&detector, board, -74);
	KUNIT_EXPECT_EQ(test, detector.value, -300);
	KUNIT_EXPECT_FALSE(test, detector.valid);

	/* The other bits of the register have no meaning */
	detector = (struct bcm4360_idle_detector) { };
	bcm4360_idle_add(&detector, 0xf003);
	bcm4360_idle_add(&detector, 0x0ffc);
	KUNIT_EXPECT_EQ(test, detector.sum, -1);
	KUNIT_EXPECT_EQ(test, detector.min, -1);
	KUNIT_EXPECT_EQ(test, detector.max, 0);
}

static void txguard_idle_limit_test(struct kunit *test)
{
	static const struct {
		/* Entry @index has this power, and each step means 1 unit */
		int power;
		unsigned int index;
		u8 target;
		int limit;
	} cases[] = {
		{ 64, 63, 64, -74 },
		{ 64, 64, 64, -66 },
		{ 64, 62, 64, -82 },
		{ 64, 63, 65, -82 },
		/* A reading of -512 cannot be used, so neither can -514 */
		{ 64, 8, 64, -514 },
		{ 64, 9, 64, -506 },
		/* Always negative */
		{ 64, 72, 64, -2 },
		{ 64, 73, 64, -1 },
		{ 64, 127, 64, -1 },
		/* All entries are lower than the target */
		{ 64, 0, 65, -586 },
	};
	static const s16 pa[][BCM4360_NUM_PA_PARAMS] = {
		{ -77, 6155, -673 }, { -50, 5600, -730 },
	};
	struct bcm4360_idle_detector detector;
	struct bcm4360_board *board = tx_board_create(test);
	u16 table[BCM4360_NUM_EST_POWER];
	unsigned int i, k;
	int limit, power;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		for (k = 0; k < ARRAY_SIZE(table); k++) {
			power = cases[i].power + cases[i].index - k;
			/* Negative entries are bytes as well */
			table[k] = clamp(power, -8, 127) & 0xff;
		}
		limit = bcm4360_idle_limit(table, cases[i].target);
		KUNIT_EXPECT_EQ_MSG(test, limit, cases[i].limit, "case %u", i);

		for (k = 0; k < 2; k++) {
			if (limit + (int)k <= -512)
				continue;
			detector = (struct bcm4360_idle_detector) {
				.played = true,
			};
			idle_add_readings(&detector, limit + k, 64);
			bcm4360_idle_finish(&detector, board, limit);
			KUNIT_EXPECT_EQ_MSG(test, detector.valid, !k,
					    "case %u, %u above", i, k);
		}
	}

	/* Entry 64 is the last one with 16 dBm */
	KUNIT_ASSERT_EQ(test, bcm4360_est_power(pa[0], table), 96);
	KUNIT_ASSERT_EQ(test, table[64], 64);
	KUNIT_ASSERT_LT(test, table[65], 64);
	KUNIT_EXPECT_EQ(test, bcm4360_idle_limit(table, 64), -66);

	/* The last entries are negative, and not more than the target */
	KUNIT_ASSERT_EQ(test, bcm4360_est_power(pa[1], table), 88);
	KUNIT_ASSERT_EQ(test, table[127], 0xfd);
	KUNIT_EXPECT_EQ(test, bcm4360_idle_limit(table, 60), -218);
}

static void txguard_idle_board_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);
	static const struct {
		u8 pdet_gain;
		u32 boardflags3;
		int first;
		int value;
		bool valid;
	} cases[] = {
		{ 25, 5, -300, -285, true },
		{ 25, 1, -300, -300, true },
		{ 16, 5, -300, -300, true },
		/* The limit is for the corrected value */
		{ 25, 5, -89, -74, true },
		{ 25, 5, -88, -73, false },
	};
	struct bcm4360_idle_detector detector;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		board->fem_2g.pdet_gain = cases[i].pdet_gain;
		board->boardflags3 = cases[i].boardflags3;
		detector = (struct bcm4360_idle_detector) { };
		idle_add_readings(&detector, cases[i].first, 64);
		detector.played = true;
		bcm4360_idle_finish(&detector, board, -74);
		KUNIT_EXPECT_EQ_MSG(test, detector.value, cases[i].value,
				    "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, detector.valid, cases[i].valid,
				    "case %u", i);
	}
}

static void txguard_board_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);

	KUNIT_EXPECT_EQ(test, bcm4360_temp_hysteresis(board), 5);
	KUNIT_EXPECT_EQ(test, bcm4360_temp_period(board, false), 10);
	KUNIT_EXPECT_EQ(test, bcm4360_temp_period(board, true), 1);
	board->temps_hysteresis = 3;
	board->temps_period = 4;
	KUNIT_EXPECT_EQ(test, bcm4360_temp_hysteresis(board), 3);
	KUNIT_EXPECT_EQ(test, bcm4360_temp_period(board, false), 4);
	board->temps_hysteresis = 12;
	board->temps_period = 14;
	KUNIT_EXPECT_EQ(test, bcm4360_temp_hysteresis(board), 12);
	KUNIT_EXPECT_EQ(test, bcm4360_temp_period(board, false), 14);
	KUNIT_EXPECT_EQ(test, bcm4360_temp_period(board, true), 1);

	KUNIT_EXPECT_TRUE(test, bcm4360_tx_board_known(board));
	board->board_type = 0x0137;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->board_type = 0x0117;
	board->subband5g_version = 3;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->subband5g_version = 4;
	board->pa_bw_version = 1;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->pa_bw_version = 0;
	board->fem_2g.pdet_gain = 29;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->fem_2g.pdet_gain = 28;
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_board_known(board));
	board->fem_5g.pdet_gain = 31;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->fem_5g.pdet_gain = 16;
	board->boardflags3 = BIT(7) | 1;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->boardflags3 = BIT(4) | 1;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->boardflags3 = BIT(30) | 1;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
	board->boardflags3 = BIT(8) | 1;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_board_known(board));
}

static void txguard_channel_test(struct kunit *test)
{
	static const u32 forbidden[] = {
		IEEE80211_CHAN_DISABLED, IEEE80211_CHAN_NO_IR,
		IEEE80211_CHAN_RADAR, IEEE80211_CHAN_NO_OFDM,
	};
	struct ieee80211_channel chan = {
		.band = NL80211_BAND_5GHZ,
		.center_freq = 5180,
	};
	struct cfg80211_chan_def def = {
		.chan = &chan,
		.width = NL80211_CHAN_WIDTH_20,
		.center_freq1 = 5180,
	};
	unsigned int i;

	KUNIT_EXPECT_TRUE(test, bcm4360_tx_channel_allowed(&def));
	def.width = NL80211_CHAN_WIDTH_20_NOHT;
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_channel_allowed(&def));
	chan.flags = IEEE80211_CHAN_NO_80MHZ;
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_channel_allowed(&def));

	for (i = 0; i < ARRAY_SIZE(forbidden); i++) {
		chan.flags = forbidden[i] | IEEE80211_CHAN_NO_80MHZ;
		KUNIT_EXPECT_FALSE_MSG(test, bcm4360_tx_channel_allowed(&def),
				       "flag %u", i);
	}

	chan.flags = 0;
	def.width = NL80211_CHAN_WIDTH_40;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_channel_allowed(&def));
	def.width = NL80211_CHAN_WIDTH_80;
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_channel_allowed(&def));
}

static void txguard_limits_test(struct kunit *test)
{
	struct bcm4360_board *board = tx_board_create(test);
	struct bcm4360_txpower *power = txpower_create(test);
	struct ieee80211_channel chan_2g = {
		.band = NL80211_BAND_2GHZ,
		.center_freq = 2437,
		.max_power = 20,
		/* Not used, the board data are the only source of the gain */
		.max_antenna_gain = 3,
	};
	struct ieee80211_channel chan_5g = {
		.band = NL80211_BAND_5GHZ,
		.center_freq = 5180,
		.max_power = 23,
	};
	struct bcm4360_txpower_limits limits;
	unsigned int c;

	for (c = 0; c < BCM4360_MAX_CHAINS; c++) {
		board->chain[c].antenna_gain_2g = 0x06;
		board->chain[c].antenna_gain_5g = 0x86;
	}

	/* Only the regulatory limit depends on the gain, and only once */
	bcm4360_tx_limits(board, &chan_2g, 30, &limits);
	KUNIT_EXPECT_EQ(test, limits.regulatory, 56);
	KUNIT_EXPECT_EQ(test, limits.user, 120);
	KUNIT_EXPECT_EQ(test, bcm4360_txpower_calc(board, 2437, false, &limits,
						   power), 0);
	KUNIT_EXPECT_EQ(test, power->target[0], 50);
	KUNIT_EXPECT_EQ(test, power->target[1], 50);

	bcm4360_tx_limits(board, &chan_5g, 0, &limits);
	KUNIT_EXPECT_EQ(test, limits.regulatory, 66);
	KUNIT_EXPECT_EQ(test, limits.user, 0);
	bcm4360_tx_limits(board, &chan_5g, INT_MIN, &limits);
	KUNIT_EXPECT_EQ(test, limits.user, -512);
	bcm4360_tx_limits(board, &chan_5g, INT_MAX, &limits);
	KUNIT_EXPECT_EQ(test, limits.user, 508);

	/* The gain of an antenna that no chain may have counts as well */
	board->chain[2].antenna_gain_2g = 0x0a;
	bcm4360_tx_limits(board, &chan_2g, 30, &limits);
	KUNIT_EXPECT_EQ(test, limits.regulatory, 40);

	/* An unknown gain forbids one band and not the other one */
	board->chain[2].antenna_gain_2g = 0x20;
	bcm4360_tx_limits(board, &chan_2g, 30, &limits);
	KUNIT_EXPECT_EQ(test, limits.regulatory, -512);
	KUNIT_EXPECT_EQ(test, bcm4360_txpower_calc(board, 2437, false, &limits,
						   power), -ERANGE);
	KUNIT_EXPECT_FALSE(test, power->usable);
	bcm4360_tx_limits(board, &chan_5g, 30, &limits);
	KUNIT_EXPECT_EQ(test, limits.regulatory, 66);
}

static void txguard_supply_test(struct kunit *test)
{
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_supply_ok(0x0004, 0x00a0));
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_supply_ok(0xffff, 0));
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_supply_ok(0xfffb, 0));
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_supply_ok(0, 0));
	/* Driven by the chip itself */
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_supply_ok(0x0004, 0x0004));
	/* The device is gone */
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_supply_ok(U32_MAX, 0));
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_supply_ok(0x0004, U32_MAX));
}

static void txguard_fifos_test(struct kunit *test)
{
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_fifos_known(0));
	KUNIT_EXPECT_TRUE(test, bcm4360_tx_fifos_known(0x1f));
	/* FIFO 5 is not used, and the meaning of the other bits is not known */
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_fifos_known(0x20));
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_fifos_known(0x80000001));
	KUNIT_EXPECT_FALSE(test, bcm4360_tx_fifos_known(U32_MAX));
}

static struct kunit_case txguard_cases[] = {
	KUNIT_CASE(txguard_temp_offset_test),
	KUNIT_CASE(txguard_temperature_test),
	KUNIT_CASE(txguard_dead_sensor_test),
	KUNIT_CASE(txguard_heat_test),
	KUNIT_CASE(txguard_heat_lasting_test),
	KUNIT_CASE(txguard_idle_test),
	KUNIT_CASE(txguard_idle_limit_test),
	KUNIT_CASE(txguard_idle_board_test),
	KUNIT_CASE(txguard_board_test),
	KUNIT_CASE(txguard_channel_test),
	KUNIT_CASE(txguard_limits_test),
	KUNIT_CASE(txguard_supply_test),
	KUNIT_CASE(txguard_fifos_test),
	{ }
};

static struct kunit_suite txguard_suite = {
	.name = "bcm4360-txguard",
	.test_cases = txguard_cases,
};

/* A probe request for all networks, with the rates of 802.11a */
static const u8 tx_probe_request[] = {
	0x40, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0x02, 0x00, 0x00, 0x00, 0x00, 0x01, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0x00, 0x00, 0x00, 0x00, 0x01, 0x08, 0x8c, 0x12,
	0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c,
};

/* 6 Mbit/s on channel 36 */
static const struct bcm4360_tx_info tx_probe_info = {
	.channel = 0xd024,
	.fifo = 3,
	.chains = 0x1,
};

/* Compare with the header for the frame above, except for some bytes */
static void tx_expect_header(struct kunit *test,
			     const struct bcm4360_tx_header *hdr,
			     const u8 (*changes)[2], unsigned int num)
{
	u8 want[sizeof(*hdr)] = {
		0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48,
		0x02, 0x00, 0x24, 0xd0, 0x18, 0x00, 0x28, 0x00,
		0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x45, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0x05,
		0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x0c, 0x00,
		0x20,
	};
	unsigned int i;

	for (i = 0; i < num; i++)
		want[changes[i][0]] = changes[i][1];
	KUNIT_EXPECT_MEMEQ(test, (const u8 *)hdr, want, sizeof(want));
}

static void tx_header_test(struct kunit *test)
{
	static const u8 changes[][2] = {
		/* ACK, sequence number from the host */
		{ 0x06, 0x80 }, { 0x07, 0x40 },
		/* Channel 157 as the upper half of a 40 MHz channel */
		{ 0x0a, 0x9f }, { 0x0b, 0xd9 },
		/* FIFO 1, number 0x3ff */
		{ 0x10, 0xe1 }, { 0x11, 0x7f },
		/* Sequence number 0x123 */
		{ 0x12, 0x30 }, { 0x13, 0x12 },
		/* Second chain, position 1, 15.5 dB less, 54 Mbit/s */
		{ 0x18, 0x85 }, { 0x1a, 0xf9 }, { 0x1c, 0x07 }, { 0x1e, 0x0c },
		{ 0x26, 0x6c },
	};
	/* The second fragment; only the first one is marked */
	static const u8 fragment[][2] = { { 0x07, 0x08 }, { 0x12, 0x01 } };
	struct bcm4360_tx_info info = tx_probe_info;
	struct bcm4360_tx_header hdr;
	struct ieee80211_hdr *frame;

	frame = kunit_kzalloc(test, sizeof(tx_probe_request), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, frame);
	memcpy(frame, tx_probe_request, sizeof(tx_probe_request));

	/* Nothing may be left from an earlier frame */
	memset(&hdr, 0xff, sizeof(hdr));
	KUNIT_ASSERT_EQ(test, bcm4360_tx_build_header(&hdr, frame,
						      sizeof(tx_probe_request),
						      &info), 0);
	tx_expect_header(test, &hdr, NULL, 0);

	frame->seq_ctrl = cpu_to_le16(0x0001);
	KUNIT_ASSERT_EQ(test, bcm4360_tx_build_header(&hdr, frame,
						      sizeof(tx_probe_request),
						      &info), 0);
	tx_expect_header(test, &hdr, fragment, ARRAY_SIZE(fragment));

	info = (struct bcm4360_tx_info) {
		.channel = 0xd99f,
		.fifo = 1,
		.cookie = BCM4360_TX_COOKIE_MAX,
		.chains = 0x2,
		.ofdm_rate = 7,
		.power_offset = 31,
		.wants_ack = true,
		.has_sequence = true,
	};
	frame->seq_ctrl = cpu_to_le16(0x1230);
	KUNIT_ASSERT_EQ(test, bcm4360_tx_build_header(&hdr, frame,
						      sizeof(tx_probe_request),
						      &info), 0);
	tx_expect_header(test, &hdr, changes, ARRAY_SIZE(changes));
}

static void tx_header_rates_test(struct kunit *test)
{
	static const struct {
		u8 code;
		u8 rate;
	} rates[] = {
		{ 0xb, 12 }, { 0xf, 18 }, { 0xa, 24 }, { 0xe, 36 },
		{ 0x9, 48 }, { 0xd, 72 }, { 0x8, 96 }, { 0xc, 108 },
	};
	/* The card only looks at the 802.11 header */
	const unsigned int len = 4091;
	struct bcm4360_tx_info info = tx_probe_info;
	struct bcm4360_tx_header hdr;
	unsigned int i;
	u8 *frame;

	frame = kunit_kzalloc(test, len, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, frame);
	memcpy(frame, tx_probe_request, sizeof(tx_probe_request));

	for (i = 0; i < ARRAY_SIZE(rates); i++) {
		/* The longest frame, 4095 bytes with the FCS */
		const u8 changes[][2] = {
			{ 0x0e, 0xff }, { 0x0f, 0x0f }, { 0x1c, i },
			{ 0x1e, 0xe0 | rates[i].code }, { 0x1f, 0xff },
			{ 0x20, 0x01 }, { 0x26, rates[i].rate },
		};

		info.ofdm_rate = i;
		KUNIT_ASSERT_EQ(test,
				bcm4360_tx_build_header(&hdr, (void *)frame,
							len, &info), 0);
		tx_expect_header(test, &hdr, changes, ARRAY_SIZE(changes));
	}
}

static void tx_header_invalid_test(struct kunit *test)
{
	static const struct {
		const char *name;
		struct bcm4360_tx_info info;
	} cases[] = {
		{ "no chain", { 0xd024, 3, 0, 0x0, 0, 0 } },
		{ "third chain", { 0xd024, 3, 0, 0x4, 0, 0 } },
		{ "all chains", { 0xd024, 3, 0, 0x7, 0, 0 } },
		{ "FIFO", { 0xd024, 4, 0, 0x1, 0, 0 } },
		{ "number", { 0xd024, 3, 0x400, 0x1, 0, 0 } },
		{ "rate", { 0xd024, 3, 0, 0x1, 8, 0 } },
		{ "power", { 0xd024, 3, 0, 0x1, 0, 32 } },
	};
	struct bcm4360_tx_header hdr;
	struct ieee80211_hdr *frame;
	unsigned int i;

	frame = kunit_kzalloc(test, sizeof(tx_probe_request), GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, frame);
	memcpy(frame, tx_probe_request, sizeof(tx_probe_request));

	for (i = 0; i < ARRAY_SIZE(cases); i++)
		KUNIT_EXPECT_EQ_MSG(test,
				    bcm4360_tx_build_header(&hdr, frame,
							    sizeof(tx_probe_request),
							    &cases[i].info),
				    -EINVAL, "%s", cases[i].name);

	/* Too short for the frame control field, or for the header */
	KUNIT_EXPECT_EQ(test, bcm4360_tx_build_header(&hdr, frame, 1,
						      &tx_probe_info), -EINVAL);
	KUNIT_EXPECT_EQ(test, bcm4360_tx_build_header(&hdr, frame, 23,
						      &tx_probe_info), -EINVAL);
	KUNIT_EXPECT_EQ(test, bcm4360_tx_build_header(&hdr, frame, 24,
						      &tx_probe_info), 0);
	/* Too long, checked before anything after the header is read */
	KUNIT_EXPECT_EQ(test, bcm4360_tx_build_header(&hdr, frame, 4092,
						      &tx_probe_info), -EINVAL);

	frame->frame_control = cpu_to_le16(IEEE80211_FTYPE_CTL |
					   IEEE80211_STYPE_BACK_REQ);
	KUNIT_EXPECT_EQ(test, bcm4360_tx_build_header(&hdr, frame, 24,
						      &tx_probe_info), -EINVAL);
}

static void tx_status_test(struct kunit *test)
{
	static const u32 good[BCM4360_TX_STATUS_WORDS] = {
		/* FIFO 3, number 0x2a5, one frame, not acknowledged */
		0x54a30101, 0x00001230, 0x00000001, 0, 0x00000001, 0, 0, 0,
	};
	u32 words[BCM4360_TX_STATUS_WORDS];
	struct bcm4360_tx_status status;

	memset(&status, 0xff, sizeof(status));
	KUNIT_ASSERT_EQ(test, bcm4360_tx_parse_status(good, &status), 0);
	KUNIT_EXPECT_EQ(test, status.fifo, 3);
	KUNIT_EXPECT_EQ(test, status.cookie, 0x2a5);
	KUNIT_EXPECT_EQ(test, status.frames, 1);
	KUNIT_EXPECT_EQ(test, status.suppressed, 0);
	KUNIT_EXPECT_FALSE(test, status.acked);
	KUNIT_EXPECT_FALSE(test, status.intermediate);
	KUNIT_EXPECT_EQ(test, status.phy_error, 0);
	KUNIT_EXPECT_EQ(test, status.transmissions, 1);

	/* Everything else, with an error */
	memcpy(words, good, sizeof(words));
	words[0] = 0x0021ff45;
	words[1] = 0xff42ffff;
	words[2] = 0x00010007;
	KUNIT_ASSERT_EQ(test, bcm4360_tx_parse_status(words, &status), 0);
	KUNIT_EXPECT_EQ(test, status.fifo, 1);
	KUNIT_EXPECT_EQ(test, status.cookie, 1);
	KUNIT_EXPECT_EQ(test, status.frames, 127);
	KUNIT_EXPECT_EQ(test, status.suppressed, 4);
	KUNIT_EXPECT_TRUE(test, status.acked);
	KUNIT_EXPECT_TRUE(test, status.intermediate);
	KUNIT_EXPECT_EQ(test, status.phy_error, 0x42);
	KUNIT_EXPECT_EQ(test, status.transmissions, 7);

	/* Bit 3 is about power save, and does not announce another status */
	memcpy(words, good, sizeof(words));
	words[0] |= BIT(3);
	KUNIT_ASSERT_EQ(test, bcm4360_tx_parse_status(words, &status), 0);
	KUNIT_EXPECT_FALSE(test, status.intermediate);

	/* No status, half a status, no frame, and a device that is gone */
	memcpy(words, good, sizeof(words));
	words[0] &= ~BIT(0);
	KUNIT_EXPECT_EQ(test, bcm4360_tx_parse_status(words, &status), -EINVAL);
	memcpy(words, good, sizeof(words));
	words[4] = 0;
	KUNIT_EXPECT_EQ(test, bcm4360_tx_parse_status(words, &status), -EINVAL);
	words[4] = U32_MAX;
	KUNIT_EXPECT_EQ(test, bcm4360_tx_parse_status(words, &status), -EINVAL);
	memcpy(words, good, sizeof(words));
	words[0] &= ~GENMASK(14, 8);
	KUNIT_EXPECT_EQ(test, bcm4360_tx_parse_status(words, &status), -EINVAL);
	memset(words, 0xff, sizeof(words));
	KUNIT_EXPECT_EQ(test, bcm4360_tx_parse_status(words, &status), -EINVAL);
}

static void tx_edcf_test(struct kunit *test)
{
	static const struct {
		struct ieee80211_tx_queue_params params;
		u16 random;
		u16 status;
		u16 want[D11_EDCF_NUM_WORDS];
	} cases[] = {
		/* Without WMM */
		{ { .aifs = 2, .cw_min = 15, .cw_max = 1023 }, 0xabcd, 0,
		  { 0, 15, 1023, 15, 2, 13, 15, 0x100 } },
		/* Voice: TXOP of 1.504 ms */
		{ { .txop = 47, .aifs = 2, .cw_min = 3, .cw_max = 7 }, 0xffff,
		  0x8102, { 1504, 3, 7, 3, 2, 3, 5, 0x8102 } },
		/* No backoff, and a TXOP that does not fit */
		{ { .txop = 2048, .aifs = 15, .cw_min = 0, .cw_max = 32767 },
		  0xffff, 0x1, { 65535, 0, 32767, 0, 15, 0, 15, 0x101 } },
	};
	u16 words[D11_EDCF_NUM_WORDS];
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		memset(words, 0xff, sizeof(words));
		bcm4360_tx_encode_edcf(&cases[i].params, cases[i].random,
				       cases[i].status, words);
		KUNIT_EXPECT_MEMEQ(test, words, cases[i].want, sizeof(words));
	}

	KUNIT_EXPECT_EQ(test, BCM4360_AC_FIFO(IEEE80211_AC_VO), 3);
	KUNIT_EXPECT_EQ(test, BCM4360_AC_FIFO(IEEE80211_AC_BK), 0);
}

static struct kunit_case tx_cases[] = {
	KUNIT_CASE(tx_header_test),
	KUNIT_CASE(tx_header_rates_test),
	KUNIT_CASE(tx_header_invalid_test),
	KUNIT_CASE(tx_status_test),
	KUNIT_CASE(tx_edcf_test),
	{ }
};

static struct kunit_suite tx_suite = {
	.name = "bcm4360-tx",
	.test_cases = tx_cases,
};

kunit_test_suites(&txpower_suite, &txguard_suite, &tx_suite);
