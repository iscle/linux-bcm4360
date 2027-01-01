// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Receive gain and carrier sense
 *
 * The PHY controls the gain of the receiver on its own. It starts with an
 * initial gain and changes to one of four lower gains when a detector finds
 * that the signal clips. The driver calculates these gains and the levels of
 * the detectors from the gain of the stages in the radio and on the board.
 */

#include <linux/bitfield.h>
#include <linux/dev_printk.h>
#include <linux/limits.h>
#include <linux/math.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

/* Channels from 100 up use another set of front-end data */
#define FREQ_5G_HIGH			5500

/* Board flags 1 */
#define BFL_EXT_LNA_2G			BIT(12)
#define BFL_EXT_LNA_5G			BIT(28)

/* Front-end data of a board data image that has not been programmed */
#define FEM_RX_BLANK_LNA_GAIN		7
#define FEM_RX_BLANK_TR_ISOLATION	15

/* Stages of the receiver, in the order of the signal */
enum gain_stage_id {
	STAGE_EXT_LNA,
	STAGE_LNA1,
	STAGE_LNA2,
	STAGE_TIA,		/* mixer, with a fixed gain */
	STAGE_BIQUAD0,
	STAGE_BIQUAD1,
	NUM_STAGES,
};

enum gain_id {
	GAIN_INITIAL,
	GAIN_HIGH,
	GAIN_MIDDLE,
	GAIN_LOW,
	GAIN_SECOND,
};

#define EXT_LNA_STEPS			2
#define LNA1_STEPS			6
#define LNA2_STEPS			7
#define TIA_STEPS			10
#define MAX_STEPS			10

/* The gain of both biquad stages together is at most this */
#define BIQUADS_MAX_DB			30

/* Offsets in the gain tables */
#define GAIN_OFFSET_EXT_LNA		0x00
#define GAIN_OFFSET_LNA1		0x08
#define GAIN_OFFSET_LNA2		0x10
#define GAIN_OFFSET_TIA			0x20
#define GAIN_OFFSET_BIQUAD(n)		(0x60 + 0x10 * (n))
/* Entry of the RF sequencer with the initial gain of a chain */
#define RFSEQ_INITIAL_GAIN(c)		(0xf9 + (c))
#define  RFSEQ_GAIN_LNA1		GENMASK(2, 0)
#define  RFSEQ_GAIN_LNA2		GENMASK(5, 3)
#define  RFSEQ_GAIN_TIA			GENMASK(9, 6)
#define  RFSEQ_GAIN_BIQUAD0		GENMASK(12, 10)
#define  RFSEQ_GAIN_BIQUAD1		GENMASK(15, 13)

/* Values that go with the TIA gain, meaning unknown */
#define TIA_REG_73B_DEFAULT		0x2c
#define TIA_REG_73B_2G_EXT_LNA		0x18

/* Bits that belong to the attenuation of the switch, meaning unknown */
#define SWITCH_OVERRIDE_TR_BITS		(BIT(10) | GENMASK(7, 6))
#define TR_LOSS_MARGIN_DB		2

/* More than this over the highest level, and a biquad step has to move */
#define CLIP_NARROW_MAX_EXCESS		20

/* Carrier sense thresholds for a receiver with the usual noise, by width */
static const u8 crs_min_power[BCM4360_PHY_NUM_WIDTHS] = { 0x3a, 0x3c, 0x3d };

/**
 * struct gain_stage - gain steps of a stage of the receiver
 * @num: number of steps
 * @gain: gain of each step in dB
 * @code: code of each step for the radio
 */
struct gain_stage {
	u8 num;
	s8 gain[MAX_STEPS];
	u8 code[MAX_STEPS];
};

/**
 * struct gain_split - a gain, divided between the stages
 * @gain: gain of each stage in dB
 * @code: code of each stage
 * @total: gain that is reached, in dB
 */
struct gain_split {
	s8 gain[NUM_STAGES];
	u8 code[NUM_STAGES];
	int total;
};

/* Step 0 cannot be used and is a copy of step 1. All gains in dB. */
static const s8 lna1_gain[2][LNA1_STEPS] = {
	{ -1, -1, 6, 12, 18, 25 },	/* 2.4 GHz */
	{ -2, -2, 4, 10, 16, 23 },	/* 5 GHz */
};

static const s8 lna2_gain_2g[2][LNA2_STEPS] = {
	{ -6, -6, -2, 1, 4, 7, 11 },	/* no external LNA */
	{ -8, -8, -4, -1, 2, 5, 9 },	/* with an external LNA */
};

static const s8 lna2_gain_5g[LNA2_STEPS] = { -8, -8, -5, -2, 2, 5, 9 };

/* Highest gain in dB up to and including each stage */
static const u8 stage_limit[2][NUM_STAGES] = {
	{ 43, 43, 43, 52, 52, 100 },	/* 2.4 GHz */
	{ 47, 47, 47, 52, 52, 100 },	/* 5 GHz */
};

/* Limits for the gain steps, unit unknown */
static const u8 gain_limit_lna1[] = { 0x0b, 0x0c, 0x0e, 0x20, 0x24, 0x28 };
static const u8 gain_limit_lna2[] = {
	0x00, 0x00, 0x00, 0x03, 0x03, 0x03, 0x03,
};

static const struct bcm4360_phytab gain_limit_tables[] = {
	PHYTAB_DATA(PHYTAB_GAIN_LIMIT, 8, 0x08, gain_limit_lna1),
	PHYTAB_DATA(PHYTAB_GAIN_LIMIT, 8, 0x10, gain_limit_lna2),
	PHYTAB_DATA(PHYTAB_GAIN_LIMIT, 8, 0x48, gain_limit_lna1),
	PHYTAB_DATA(PHYTAB_GAIN_LIMIT, 8, 0x50, gain_limit_lna2),
};

/**
 * struct clip_narrow - level of the narrowband clip detector
 * @level: level in 0.1 dB
 * @tap: detector tap
 * @mask: field of RADIO_CLIP_NARROW for this tap
 * @value: value of the field
 */
struct clip_narrow {
	s16 level;
	u8 tap;
	u16 mask;
	u16 value;
};

static const struct clip_narrow clip_narrow[] = {
	{ -40, 0, 0x080, 0x080 },
	{ -5, 0, 0x080, 0x000 },
	{ 20, 1, 0x300, 0x100 },
	{ 40, 1, 0x300, 0x200 },
	{ 55, 1, 0x300, 0x000 },
	{ 80, 1, 0x300, 0x300 },
	{ 100, 2, 0x040, 0x040 },
	{ 116, 2, 0x040, 0x000 },
};

#define CLIP_WIDE_RANGES		3
#define CLIP_WIDE_LEVELS		12
#define CLIP_WIDE_CODE_OFFSET		4

/* Levels of the wideband clip detector in 0.1 dB */
static const s16 clip_wide[2][CLIP_WIDE_RANGES][CLIP_WIDE_LEVELS] = {
	{	/* 2.4 GHz */
		{ -340, -321, -305, -291, -280, -270,
		  -260, -252, -245, -238, -231, -225 },
		{ -280, -261, -245, -231, -220, -210,
		  -200, -192, -185, -178, -171, -165 },
		{ -220, -201, -185, -171, -160, -150,
		  -140, -128, -115, -100, -90, -80 },
	}, {	/* 5 GHz */
		{ -340, -321, -305, -291, -280, -270,
		  -260, -252, -245, -238, -231, -225 },
		{ -280, -261, -245, -231, -220, -210,
		  -200, -192, -185, -178, -171, -165 },
		{ -220, -201, -185, -171, -160, -150,
		  -140, -124, -107, -90, -65, -40 },
	},
};

static bool fem_rx_blank(const struct bcm4360_board_fem_rx *rx, bool has_lna)
{
	u8 lna_gain = has_lna ? rx->lna_gain : 0;
	bool lna_bypass = has_lna && rx->lna_bypass;

	if (!lna_gain && !rx->tr_isolation && !lna_bypass)
		return true;

	return lna_gain == FEM_RX_BLANK_LNA_GAIN &&
	       rx->tr_isolation == FEM_RX_BLANK_TR_ISOLATION && lna_bypass;
}

/* Sets that are missing in the board data are copies of the next lower one */
static const struct bcm4360_board_fem_rx *
fem_rx_find(const struct bcm4360_board_chain *chain, u16 freq, bool is_5ghz,
	    bool has_lna)
{
	const struct bcm4360_board_fem_rx *rx = chain->fem_rx;

	if (!is_5ghz)
		return &rx[BCM4360_FEM_RX_2G];
	if (freq < FREQ_5G_HIGH)
		return &rx[BCM4360_FEM_RX_5G];
	if (!fem_rx_blank(&rx[BCM4360_FEM_RX_5G_HIGH], has_lna))
		return &rx[BCM4360_FEM_RX_5G_HIGH];
	if (!fem_rx_blank(&rx[BCM4360_FEM_RX_5G_MID], has_lna))
		return &rx[BCM4360_FEM_RX_5G_MID];

	return &rx[BCM4360_FEM_RX_5G];
}

/**
 * bcm4360_rx_frontend_get() - decode the receive front-end data of a channel
 * @board: the board data
 * @chain: the chain
 * @freq: centre frequency in MHz
 * @is_5ghz: the channel is in the 5 GHz band
 * @fe: result
 */
void bcm4360_rx_frontend_get(const struct bcm4360_board *board,
			     unsigned int chain, u16 freq, bool is_5ghz,
			     struct bcm4360_rx_frontend *fe)
{
	const bool has_lna = board->boardflags &
			     (is_5ghz ? BFL_EXT_LNA_5G : BFL_EXT_LNA_2G);
	const struct bcm4360_board_fem_rx *rx;
	s8 first_lna_gain;

	rx = fem_rx_find(&board->chain[chain], freq, is_5ghz, has_lna);
	fe->is_5ghz = is_5ghz;
	fe->has_lna = has_lna;
	fe->lna_bypass = has_lna && rx->lna_bypass;
	fe->lna_gain = has_lna ? 2 * (rx->lna_gain + 3) : 0;
	fe->tr_loss = 2 * (rx->tr_isolation + 4);

	fe->lna2_max_step = LNA2_STEPS - 1;
	if (is_5ghz || !has_lna)
		return;

	/* The external LNA of the first chain decides for all of them */
	rx = fem_rx_find(&board->chain[0], freq, is_5ghz, has_lna);
	first_lna_gain = 2 * (rx->lna_gain + 3);
	if (first_lna_gain > 10)
		fe->lna2_max_step = 4;
	else if (first_lna_gain > 8)
		fe->lna2_max_step = 5;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_frontend_get);

/* Steps above @max_step are copies of it */
static void gain_stage_init_lna(struct gain_stage *stage, const s8 *gain,
				unsigned int num, unsigned int max_step)
{
	unsigned int i, step;

	stage->num = num;
	for (i = 0; i < num; i++) {
		step = clamp(i, 1, max_step);
		stage->gain[i] = gain[step];
		stage->code[i] = step;
	}
}

static void gain_stage_init_fixed(struct gain_stage *stage, s8 gain,
				  unsigned int num, u8 code)
{
	unsigned int i;

	stage->num = num;
	for (i = 0; i < num; i++) {
		stage->gain[i] = gain;
		stage->code[i] = code;
	}
}

static void gain_stage_init_biquad(struct gain_stage *stage,
				   const struct bcm4360_biquad *biquad)
{
	unsigned int i;

	stage->num = BCM4360_BIQUAD_STEPS;
	for (i = 0; i < BCM4360_BIQUAD_STEPS; i++) {
		stage->gain[i] = biquad->gain[i];
		stage->code[i] = i;
	}
}

static void gain_stages_init(struct gain_stage *stage,
			     const struct bcm4360_rx_frontend *fe,
			     const struct bcm4360_biquad *biquad)
{
	const s8 *lna2 = fe->is_5ghz ? lna2_gain_5g : lna2_gain_2g[fe->has_lna];
	s8 tia_gain;
	u8 tia_code;

	if (fe->is_5ghz) {
		tia_gain = fe->has_lna ? 7 : 16;
		tia_code = fe->has_lna ? 2 : 5;
	} else {
		tia_gain = fe->has_lna ? 3 : 9;
		tia_code = 2;
	}

	gain_stage_init_fixed(&stage[STAGE_EXT_LNA], fe->lna_gain,
			      EXT_LNA_STEPS, 0);
	gain_stage_init_lna(&stage[STAGE_LNA1], lna1_gain[fe->is_5ghz],
			    LNA1_STEPS, LNA1_STEPS - 1);
	gain_stage_init_lna(&stage[STAGE_LNA2], lna2, LNA2_STEPS,
			    fe->lna2_max_step);
	gain_stage_init_fixed(&stage[STAGE_TIA], tia_gain, TIA_STEPS, tia_code);
	gain_stage_init_biquad(&stage[STAGE_BIQUAD0], &biquad[0]);
	gain_stage_init_biquad(&stage[STAGE_BIQUAD1], &biquad[1]);
}

/*
 * Divide the gain @target between the stages. Each one gets the highest step
 * that leaves room for the lowest step of all later stages and that keeps the
 * sum within its limit. @loss is the loss of the switch in front.
 */
static void gain_divide(const struct gain_stage *stage, const u8 *limit,
			int target, int loss, struct gain_split *split)
{
	int missing = target + loss;
	int reserved = 0;
	int sum = 0;
	int i, step;

	/* The lowest step of each stage is its first one */
	for (i = 0; i < NUM_STAGES; i++)
		reserved += stage[i].gain[0];

	for (i = 0; i < NUM_STAGES; i++) {
		const struct gain_stage *s = &stage[i];

		reserved -= s->gain[0];

		if (i == STAGE_BIQUAD0) {
			/* Round to the steps of the last two stages */
			if (missing % BCM4360_BIQUAD_STEP_DB == BCM4360_BIQUAD_STEP_DB - 1)
				missing++;
			missing = min(missing, BIQUADS_MAX_DB);
		}

		/* A step with the code of the first one is always allowed */
		for (step = s->num - 1; step > 0; step--)
			if (s->code[step] == s->code[0] ||
			    (s->gain[step] <= missing - reserved &&
			     sum + s->gain[step] <= limit[i] + loss))
				break;

		split->gain[i] = s->gain[step];
		split->code[i] = s->code[step];
		sum += s->gain[step];
		missing -= s->gain[step];
	}

	split->total = sum - loss;
}

static void gain_words(const struct gain_split *split, bool attenuated,
		       u16 *words)
{
	const u8 *code = split->code;

	words[0] = FIELD_PREP(PHY_GAIN_WORD1_LNA1, code[STAGE_LNA1]) |
		   FIELD_PREP(PHY_GAIN_WORD1_LNA2, code[STAGE_LNA2]) |
		   FIELD_PREP(PHY_GAIN_WORD1_TIA, code[STAGE_TIA]);
	words[1] = FIELD_PREP(PHY_GAIN_WORD2_BIQUAD0, code[STAGE_BIQUAD0]) |
		   FIELD_PREP(PHY_GAIN_WORD2_BIQUAD1, code[STAGE_BIQUAD1]) |
		   (attenuated ? PHY_GAIN_WORD2_TR_ATTEN :
				 PHY_GAIN_WORD2_TR_NORMAL);
}

static u16 gain_rfseq_word(const struct gain_split *split)
{
	const u8 *code = split->code;

	return FIELD_PREP(RFSEQ_GAIN_LNA1, code[STAGE_LNA1]) |
	       FIELD_PREP(RFSEQ_GAIN_LNA2, code[STAGE_LNA2]) |
	       FIELD_PREP(RFSEQ_GAIN_TIA, code[STAGE_TIA]) |
	       FIELD_PREP(RFSEQ_GAIN_BIQUAD0, code[STAGE_BIQUAD0]) |
	       FIELD_PREP(RFSEQ_GAIN_BIQUAD1, code[STAGE_BIQUAD1]);
}

/* Lowest signal in dBm that a gain setting can receive */
static int gain_lower_bound(const struct bcm4360_rx_frontend *fe,
			    enum bcm4360_phy_width width, int gain,
			    bool attenuated)
{
	static const s8 noise[BCM4360_PHY_NUM_WIDTHS] = { 25, 22, 19 };
	static const s8 floor[BCM4360_PHY_NUM_WIDTHS] = { -66, -63, -60 };
	int bound = floor[width];

	if (attenuated) {
		bound += fe->tr_loss;
		if (fe->lna_bypass)
			bound -= fe->lna_gain;
	}

	return max(-(noise[width] + gain), bound);
}

/* Highest signal in dBm that a gain setting can receive */
static int gain_upper_bound(const struct bcm4360_rx_frontend *fe, int gain,
			    bool attenuated)
{
	int bound = -16 - fe->lna_gain;

	if (attenuated)
		bound += fe->tr_loss;

	return min(23 - gain, bound);
}

/* Choose a threshold between the bounds of two neighbouring settings */
static int clip_threshold(enum bcm4360_phy_width width, int lower, int upper)
{
	if (width == BCM4360_PHY_WIDTH_20)
		return (lower + upper) >> 1;

	return -((-26 * lower - 39 * upper) >> 6);
}

static void clip_narrow_find(int level, struct bcm4360_rx_gain *result)
{
	const struct clip_narrow *best = &clip_narrow[0];
	unsigned int i;

	/* The levels are sorted. A tie goes to the higher one. */
	for (i = 1; i < ARRAY_SIZE(clip_narrow); i++)
		if (abs(clip_narrow[i].level - level) <=
		    abs(best->level - level))
			best = &clip_narrow[i];

	result->narrow_tap = best->tap;
	result->narrow_mask = best->mask;
	result->narrow_value = best->value;
}

static void clip_wide_find(int level, bool is_5ghz,
			   struct bcm4360_rx_gain *result)
{
	const s16 (*ranges)[CLIP_WIDE_LEVELS] = clip_wide[is_5ghz];
	unsigned int i, best = 0, range = 1;

	if (level > ranges[1][CLIP_WIDE_LEVELS - 1])
		range = 2;
	else if (level < ranges[1][0])
		range = 0;

	for (i = 1; i < CLIP_WIDE_LEVELS; i++)
		if (abs(ranges[range][i] - level) <=
		    abs(ranges[range][best] - level))
			best = i;

	result->wide_range = range;
	result->wide_level = best + CLIP_WIDE_CODE_OFFSET;
}

/**
 * bcm4360_rx_gain_calc() - calculate the receive gain settings of a chain
 * @fe: the receive front-end of the chain
 * @biquad: its two biquad stages
 * @width: channel width
 * @x14_usi: the board needs lower clip thresholds for wide 5 GHz channels
 * @result: the settings
 */
void bcm4360_rx_gain_calc(const struct bcm4360_rx_frontend *fe,
			  const struct bcm4360_biquad *biquad,
			  enum bcm4360_phy_width width, bool x14_usi,
			  struct bcm4360_rx_gain *result)
{
	const struct {
		u8 target;
		bool attenuated;
	} goals[BCM4360_NUM_GAINS] = {
		[GAIN_INITIAL] = { 69, false },
		[GAIN_HIGH] = { 48, false },
		[GAIN_MIDDLE] = { 35, fe->has_lna },
		[GAIN_LOW] = { 20, true },
		[GAIN_SECOND] = { fe->has_lna ? 20 : 27, fe->has_lna },
	};
	struct gain_stage stage[NUM_STAGES];
	struct gain_split initial, split;
	int narrow, wide, level;
	unsigned int i;

	gain_stages_init(stage, fe, biquad);
	for (i = 0; i < BCM4360_NUM_GAINS; i++) {
		gain_divide(stage, stage_limit[fe->is_5ghz], goals[i].target,
			    goals[i].attenuated ? fe->tr_loss : 0, &split);
		gain_words(&split, goals[i].attenuated, result->words[i]);
		result->gain[i] = split.total;
		if (i == GAIN_INITIAL)
			initial = split;
	}
	result->rfseq_word = gain_rfseq_word(&initial);

	narrow = clip_threshold(width,
				gain_lower_bound(fe, width,
						 result->gain[GAIN_MIDDLE],
						 goals[GAIN_MIDDLE].attenuated),
				gain_upper_bound(fe, result->gain[GAIN_HIGH],
						 false));
	wide = clip_threshold(width,
			      gain_lower_bound(fe, width,
					       result->gain[GAIN_LOW], true),
			      gain_upper_bound(fe, result->gain[GAIN_MIDDLE],
					       goals[GAIN_MIDDLE].attenuated));
	if (x14_usi && fe->is_5ghz) {
		if (width != BCM4360_PHY_WIDTH_20)
			narrow -= 2;
		if (width == BCM4360_PHY_WIDTH_40)
			wide -= 2;
		else if (width == BCM4360_PHY_WIDTH_80)
			wide -= 4;
	}
	result->narrow_threshold = narrow;
	result->wide_threshold = wide;

	/* The narrowband detector is behind the first biquad stage */
	level = narrow;
	for (i = STAGE_EXT_LNA; i <= STAGE_BIQUAD0; i++)
		level += initial.gain[i];
	level *= 10;
	clip_narrow_find(level, result);
	if (level > clip_narrow[ARRAY_SIZE(clip_narrow) - 1].level +
		    CLIP_NARROW_MAX_EXCESS &&
	    initial.code[STAGE_BIQUAD0] > 0 &&
	    initial.code[STAGE_BIQUAD1] < BCM4360_BIQUAD_STEPS - 1) {
		initial.code[STAGE_BIQUAD0]--;
		initial.code[STAGE_BIQUAD1]++;
		gain_words(&initial, false, result->words[GAIN_INITIAL]);
	}

	/* The levels of the wideband detector are for the highest LNA1 gain */
	level = 10 * (wide + initial.gain[STAGE_EXT_LNA] +
		      initial.gain[STAGE_LNA1] -
		      stage[STAGE_LNA1].gain[LNA1_STEPS - 1]);
	clip_wide_find(level, fe->is_5ghz, result);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_rx_gain_calc);

/**
 * bcm4360_biquad_is_plausible() - check what the PHY says about a biquad stage
 * @gain: gain of each step in dB
 * @code: code of each step
 *
 * Return: true if the gain rises with each step, and the code is the number of
 * the step.
 */
bool bcm4360_biquad_is_plausible(const u8 *gain, const u8 *code)
{
	unsigned int i;

	for (i = 0; i < BCM4360_BIQUAD_STEPS; i++)
		if (code[i] != i || gain[i] > S8_MAX ||
		    (i && gain[i] <= gain[i - 1]))
			return false;

	return true;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_biquad_is_plausible);

/*
 * The gain steps of the biquad stages are the only ones that the driver does
 * not set itself. The values that are used if the PHY does not have good ones
 * are those of other revisions of the PHY.
 */
static void gain_read_biquad(struct bcm4360 *bcm, unsigned int chain,
			     unsigned int stage)
{
	struct bcm4360_phy_report *report = &bcm->phy.report;
	struct bcm4360_biquad *biquad = &bcm->phy.biquad[chain][stage];
	const u16 offset = GAIN_OFFSET_BIQUAD(stage);
	u8 gain[BCM4360_BIQUAD_STEPS];
	u8 code[BCM4360_BIQUAD_STEPS];
	unsigned int i;
	bool plausible;

	/* The entries have 8 bits, u8 drops the undefined upper byte */
	for (i = 0; i < BCM4360_BIQUAD_STEPS; i++) {
		gain[i] = bcm4360_phytab_read16(bcm, PHYTAB_GAIN_DB(chain),
						offset + i);
		code[i] = bcm4360_phytab_read16(bcm, PHYTAB_GAIN_CODE(chain),
						offset + i);
	}

	plausible = bcm4360_biquad_is_plausible(gain, code);
	for (i = 0; i < BCM4360_BIQUAD_STEPS; i++)
		biquad->gain[i] = plausible ? gain[i] :
					      i * BCM4360_BIQUAD_STEP_DB;
	if (!plausible && bcm4360_is_present(bcm))
		dev_warn_once(bcm->dev,
			      "the PHY has no valid gain steps, using defaults\n");

	memcpy(report->biquad_gain[chain][stage], gain, sizeof(gain));
	memcpy(report->biquad_code[chain][stage], code, sizeof(code));
}

static void gain_write_stage(struct bcm4360 *bcm, unsigned int chain,
			     u16 offset, const struct gain_stage *stage)
{
	const struct bcm4360_phytab gain = {
		.id = PHYTAB_GAIN_DB(chain),
		.width = 8,
		.offset = offset,
		.count = stage->num,
		.data = stage->gain,
	};
	const struct bcm4360_phytab code = {
		.id = PHYTAB_GAIN_CODE(chain),
		.width = 8,
		.offset = offset,
		.count = stage->num,
		.data = stage->code,
	};

	bcm4360_phytab_write(bcm, &gain);
	bcm4360_phytab_write(bcm, &code);
}

/*
 * Tell the PHY about the gain of all stages, and during the first channel
 * change ask it about the biquad stages. The gain settings are calculated only
 * after that.
 */
static void gain_load_tables(struct bcm4360 *bcm,
			     const struct bcm4360_rx_frontend *fe,
			     bool band_changed)
{
	struct gain_stage stage[BCM4360_PHY_CHAINS][NUM_STAGES];
	u16 gain_access, access, tia_73b;
	unsigned int c, i;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		gain_stages_init(stage[c], &fe[c], bcm->phy.biquad[c]);

	gain_access = bcm4360_phy_set_saved(bcm, PHY_GAIN_ACCESS,
					    PHY_GAIN_ACCESS_ENABLE);
	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		gain_write_stage(bcm, c, GAIN_OFFSET_LNA1,
				 &stage[c][STAGE_LNA1]);
		gain_write_stage(bcm, c, GAIN_OFFSET_LNA2,
				 &stage[c][STAGE_LNA2]);
	}
	for (i = 0; i < ARRAY_SIZE(gain_limit_tables); i++)
		bcm4360_phytab_write(bcm, &gain_limit_tables[i]);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_clear(bcm, PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				  SWITCH_OVERRIDE_TR_BITS);
		bcm4360_phy_update(bcm, PHY_CHAIN(PHY_TR_LOSS, c),
				   PHY_TR_LOSS_VALUE | PHY_TR_LOSS_LOW,
				   FIELD_PREP(PHY_TR_LOSS_VALUE,
					      fe[c].tr_loss +
					      TR_LOSS_MARGIN_DB) |
				   FIELD_PREP(PHY_TR_LOSS_LOW,
					      TR_LOSS_MARGIN_DB));
	}

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		for (i = 0; i < EXT_LNA_STEPS; i++)
			bcm4360_phytab_write16(bcm, PHYTAB_GAIN_DB(c),
					       GAIN_OFFSET_EXT_LNA + i,
					       fe[c].lna_gain);

	if (band_changed) {
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			gain_write_stage(bcm, c, GAIN_OFFSET_TIA,
					 &stage[c][STAGE_TIA]);

		tia_73b = TIA_REG_73B_DEFAULT;
		if (!fe[0].is_5ghz && fe[0].has_lna)
			tia_73b = TIA_REG_73B_2G_EXT_LNA;
		bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_TIA_REG_73B),
				  tia_73b);
		bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_TIA_REG_726),
				  PHY_TIA_REG_726_VALUE);
	}

	if (!bcm->phy.tuned) {
		for (c = 0; c < BCM4360_PHY_CHAINS; c++)
			for (i = 0; i < BCM4360_NUM_BIQUADS; i++)
				gain_read_biquad(bcm, c, i);
		bcm->phy.report.has_biquads = true;
	}

	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
	bcm4360_phy_update(bcm, PHY_GAIN_ACCESS, PHY_GAIN_ACCESS_ENABLE,
			   gain_access);
}

static void gain_write_settings(struct bcm4360 *bcm, unsigned int chain,
				bool is_5ghz,
				const struct bcm4360_rx_gain *gain)
{
	const u16 clip_wide_reg = is_5ghz ? RADIO_CLIP_WIDE_5G :
					    RADIO_CLIP_WIDE_2G;
	unsigned int i;
	u16 access;

	for (i = 0; i < BCM4360_NUM_GAINS; i++) {
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_GAIN_WORDS(i), chain),
				  gain->words[i][0]);
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_GAIN_WORDS(i) + 1, chain),
				  gain->words[i][1]);
	}

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, RFSEQ_INITIAL_GAIN(chain),
			       gain->rfseq_word);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	bcm4360_phy_update(bcm, PHY_CHAIN(PHY_CLIP_SELECT, chain),
			   PHY_CLIP_SELECT_NARROW_TAP,
			   FIELD_PREP(PHY_CLIP_SELECT_NARROW_TAP,
				      gain->narrow_tap));
	bcm4360_radio_update(bcm, RADIO_CHAIN(RADIO_CLIP_NARROW, chain),
			     gain->narrow_mask, gain->narrow_value);

	bcm4360_phy_update(bcm, PHY_CHAIN(PHY_CLIP_SELECT, chain),
			   PHY_CLIP_SELECT_WIDE_RANGE,
			   FIELD_PREP(PHY_CLIP_SELECT_WIDE_RANGE,
				      gain->wide_range));
	bcm4360_radio_update(bcm, RADIO_CHAIN(clip_wide_reg, chain),
			     RADIO_CLIP_WIDE_LEVEL,
			     FIELD_PREP(RADIO_CLIP_WIDE_LEVEL,
					gain->wide_level));
}

static void gain_set_carrier_sense(struct bcm4360 *bcm,
				   const struct bcm4360_phy_channel *chan)
{
	u16 min_power;
	unsigned int i;

	/* Eight thresholds for the first chain, all with the same value */
	min_power = FIELD_PREP(PHY_CRS_MIN_POWER_LOW,
			       crs_min_power[chan->width]) |
		    FIELD_PREP(PHY_CRS_MIN_POWER_HIGH,
			       PHY_CRS_MIN_POWER_HIGH_VALUE);
	for (i = 0; i < 8; i++)
		bcm4360_phy_write(bcm, PHY_CRS_MIN_POWER(i), min_power);
	/* The second chain has the same threshold */
	for (i = 0; i < 4; i++)
		bcm4360_phy_write(bcm, PHY_CRS_CHAIN1_OFFSET(i), 0);
	for (i = 0; i < 4; i++)
		bcm4360_phy_write(bcm, PHY_REG_304(i), PHY_REG_304_VALUE);

	if (!chan->is_5ghz) {
		bcm4360_phy_write(bcm, PHY_CCK_REG_299, PHY_CCK_REG_299_VALUE);
		bcm4360_phy_write(bcm, PHY_CCK_REG_3C1, PHY_CCK_REG_3C1_VALUE);
	}
}

/**
 * bcm4360_rx_gain_setup() - set up the receive gain for a channel
 * @bcm: the device; the MAC must be suspended
 * @chan: the channel
 * @band_changed: the last channel was in the other band, or there was none
 */
void bcm4360_rx_gain_setup(struct bcm4360 *bcm,
			   const struct bcm4360_phy_channel *chan,
			   bool band_changed)
{
	struct bcm4360_rx_frontend fe[BCM4360_PHY_CHAINS];
	struct bcm4360_rx_gain gain;
	unsigned int c;
	s8 offset;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_rx_frontend_get(&bcm->board, c, chan->freq,
					chan->is_5ghz, &fe[c]);
	gain_load_tables(bcm, fe, band_changed);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_rx_gain_calc(&fe[c], bcm->phy.biquad[c],
				     chan->width, bcm->board.x14_usi, &gain);
		gain_write_settings(bcm, c, chan->is_5ghz, &gain);

		offset = bcm4360_signal_offset(&bcm->board, c, chan->freq,
					       chan->is_5ghz,
					       gain.gain[GAIN_INITIAL]);
		WRITE_ONCE(bcm->phy.signal_offset[c], offset);
	}

	gain_set_carrier_sense(bcm, chan);
}
