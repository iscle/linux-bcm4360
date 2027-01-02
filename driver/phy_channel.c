// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Channel change
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/math64.h>
#include <net/cfg80211.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

#define BW_SETTLE_US			2

#define FREQ_CHANNEL_14			2484

/*
 * Levels for the detection of energy in the channel, about -70 dBm for busy
 * and 6 dB less for idle. One unit is 3.01 / 64 dB.
 */
#define ED_BUSY_DEFAULT			0x3ac
#define ED_IDLE_DEFAULT			0x32c

/* Power detector settings that need an entry in the RF sequencer table */
#define PDET_GAIN_9			9
#define PDET_GAIN_16			16
#define RFSEQ_ENTRY_18E			0x18e	/* meaning unknown */
#define  RFSEQ_ENTRY_18E_5GHZ		0x49

/* Filter bandwidth codes in the last stage of the filter table */
#define LPF_BW_LOW(c)			(0x14a + 0x10 * (c))
#define  LPF_BW_CODES			GENMASK(8, 3)
#define  LPF_BW_CODE_A			GENMASK(5, 3)
#define  LPF_BW_CODE_B			GENMASK(8, 6)

/* Width of each setting in MHz */
static const u8 width_mhz[BCM4360_PHY_NUM_WIDTHS] = { 20, 40, 80 };

/**
 * struct width_reg - a register field that depends on the width and the band
 * @reg: the register
 * @mask: bits of the field
 * @only_5ghz: leave the register alone in the 2.4 GHz band, where the value for
 *	5 GHz may stay: it is likely that only the radar detection uses it
 * @value: value for each channel width
 */
struct width_reg {
	u16 reg;
	u16 mask;
	bool only_5ghz;
	u16 value[BCM4360_PHY_NUM_WIDTHS];
};

/* 0x181 to 0x194 look like coefficients of a filter */
static const struct width_reg width_regs[] = {
	{ 0x076, 0x0007, false, { 0x0001, 0x0002, 0x0003 } },
	{ 0x140, 0x0800, false, { 0x0800, 0x0000, 0x0000 } },
	{ 0x164, 0x0010, false, { 0x0010, 0x0000, 0x0000 } },
	{ 0x180, 0x001f, false, { 0x0015, 0x000b, 0x0005 } },
	{ 0x181, 0x07ff, false, { 0x0146, 0x0181, 0x017a } },
	{ 0x182, 0x07ff, false, { 0x0088, 0x005a, 0x009e } },
	{ 0x183, 0x07ff, false, { 0x0146, 0x0181, 0x017a } },
	{ 0x184, 0x07ff, false, { 0x076e, 0x0793, 0x07ca } },
	{ 0x185, 0x07ff, false, { 0x01a8, 0x01b7, 0x01b2 } },
	{ 0x186, 0x07ff, false, { 0x00a3, 0x00c1, 0x00bd } },
	{ 0x187, 0x07ff, false, { 0x00f4, 0x0102, 0x0114 } },
	{ 0x188, 0x07ff, false, { 0x00a3, 0x00c1, 0x00bd } },
	{ 0x189, 0x07ff, false, { 0x0684, 0x06c0, 0x06d6 } },
	{ 0x18a, 0x07ff, false, { 0x00ad, 0x00a9, 0x00a2 } },
	{ 0x18b, 0x07ff, false, { 0x00e5, 0x0162, 0x016c } },
	{ 0x18c, 0x07ff, false, { 0x0068, 0x0042, 0x006f } },
	{ 0x18d, 0x07ff, false, { 0x00e5, 0x0162, 0x016c } },
	{ 0x18e, 0x07ff, false, { 0x06be, 0x075c, 0x0793 } },
	{ 0x18f, 0x07ff, false, { 0x019e, 0x01b3, 0x01b2 } },
	{ 0x190, 0x07ff, false, { 0x0073, 0x00b1, 0x00b6 } },
	{ 0x191, 0x07ff, false, { 0x00b2, 0x00ed, 0x00ff } },
	{ 0x192, 0x07ff, false, { 0x0073, 0x00b1, 0x00b6 } },
	{ 0x193, 0x07ff, false, { 0x05fe, 0x0692, 0x06b4 } },
	{ 0x194, 0x07ff, false, { 0x00cc, 0x00af, 0x00a8 } },
	{ 0x1b5, 0x00ff, false, { 0x0097, 0x008b, 0x0097 } },
	{ 0x312, 0x00ff, false, { 0x0013, 0x0013, 0x0009 } },
	{ 0x313, 0xff00, false, { 0x1300, 0x1300, 0x0900 } },
	{ PHY_CHAIN(0x6ed, 0), 0x00ff, false, { 0x000a, 0x0014, 0x0014 } },
	{ PHY_CHAIN(0x6ef, 0), 0xffff, false, { 0x0e0f, 0x161e, 0x2c3c } },
	{ PHY_CHAIN(0x6ed, 1), 0x00ff, false, { 0x000a, 0x0014, 0x0014 } },
	{ PHY_CHAIN(0x6ef, 1), 0xffff, false, { 0x0e0f, 0x161e, 0x2c3c } },
	{ 0x250, 0x00ff, true, { 0x0019, 0x0032, 0x0032 } },
	{ 0x261, 0x0fff, true, { 0x0014, 0x0028, 0x0028 } },
	{ 0x262, 0x0fff, true, { 0x00c8, 0x0190, 0x0190 } },
	{ 0x263, 0x0fff, true, { 0x0019, 0x0032, 0x0032 } },
	{ 0x197, 0xffff, false, { 0x0014, 0x001e, 0x001e } },
	{ 0x198, 0xffff, false, { 0x0010, 0x0014, 0x0014 } },
};

static const u8 width_table_low_20[] = { 8, 6, 4 };
static const u8 width_table_high_20[] = { 4, 6, 8 };

static const struct bcm4360_phytab width_tables_20[] = {
	PHYTAB_DATA(PHYTAB_WIDTH, 8, 0x01, width_table_low_20),
	PHYTAB_DATA(PHYTAB_WIDTH, 8, 0x3d, width_table_high_20),
};

static const struct bcm4360_phytab width_tables_wide[] = {
	{ .id = PHYTAB_WIDTH, .width = 8, .offset = 0x01, .count = 3 },
	{ .id = PHYTAB_WIDTH, .width = 8, .offset = 0x3d, .count = 3 },
};

/* Turn off a clock that avoids spurious signals, and its overrides */
static const struct bcm4360_reg_op resampler_reset[] = {
	REG_CLEAR(0x410, 0x0008),
	REG_CLEAR(0x410, 0x0380),
};

static const struct bcm4360_reg_op resampler_reset_chain[] = {
	REG_CLEAR(PHY_OVERRIDE_73A, 0x0008),
	REG_CLEAR(PHY_OVERRIDE_ENABLE_725, 0x0040),
	REG_CLEAR(PHY_OVERRIDE_73A, 0x0010),
	REG_CLEAR(PHY_OVERRIDE_ENABLE_725, 0x0080),
	REG_CLEAR(PHY_OVERRIDE_73A, 0x0007),
	REG_CLEAR(PHY_OVERRIDE_ENABLE_725, 0x0020),
	REG_CLEAR(PHY_OVERRIDE_73A, 0x0060),
	REG_CLEAR(PHY_OVERRIDE_ENABLE_725, 0x0100),
};

static const struct bcm4360_reg_op channel_setup_chain[] = {
	REG_SET(PHY_OVERRIDE_73A, 0x0080),
	REG_SET(PHY_OVERRIDE_ENABLE_725, 0x0200),
};

/*
 * Sequences of the RF sequencer for three kinds of gain change: a list of
 * events that ends with 0x1f, and a list with the delay after each event.
 */
static const u16 rfseq_gain_high[] = {
	0x2a, 0x07, 0x0a, 0x00, 0x08, 0x2b, 0x1f, 0x1f,
};

static const u16 rfseq_gain_high_delay[] = { 1, 2, 2, 2, 16, 1, 1, 1 };

static const u16 rfseq_gain_low[] = {
	0x2a, 0x07, 0x08, 0x0c, 0x0e, 0x2b, 0x1f, 0x1f,
};

static const u16 rfseq_gain_low_delay[] = { 1, 6, 18, 8, 16, 1, 1, 1 };

static const u16 rfseq_gain_ultralow[] = {
	0x2a, 0x07, 0x08, 0x0e, 0x2b, 0x1f, 0x1f, 0x1f,
};

static const u16 rfseq_gain_ultralow_delay[] = { 1, 6, 30, 28, 1, 1, 1, 1 };

/* Used by the events 0xb0 to 0xb2 */
static const u64 rfseq_ext_80[] = { 0x960fd2, 0x860fc2, 0x860fd2 };

static const u16 rfseq_gain_high_80[] = {
	0x07, 0x0a, 0x00, 0x08, 0xb0, 0xb1, 0x1f, 0x1f,
};

static const u16 rfseq_gain_high_delay_80[] = { 2, 2, 2, 1, 10, 1, 1, 1 };

static const u16 rfseq_gain_low_80[] = {
	0x07, 0x08, 0x0c, 0x0e, 0xb0, 0xb2, 0x1f, 0x1f,
};

static const u16 rfseq_gain_low_delay_80[] = { 6, 18, 8, 1, 10, 1, 1, 1 };

static const u16 rfseq_gain_ultralow_80[] = {
	0x07, 0x08, 0x0e, 0xb0, 0xb1, 0x1f, 0x1f, 0x1f,
};

static const u16 rfseq_gain_ultralow_delay_80[] = { 6, 30, 28, 10, 1, 1, 1, 1 };

static const struct bcm4360_phytab channel_tables[] = {
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x30, rfseq_gain_high),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xa0, rfseq_gain_high_delay),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x40, rfseq_gain_low),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xb0, rfseq_gain_low_delay),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x50, rfseq_gain_ultralow),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xc0, rfseq_gain_ultralow_delay),
};

static const struct bcm4360_phytab channel_tables_80[] = {
	PHYTAB_DATA(PHYTAB_RFSEQ_EXT, 48, 0x30, rfseq_ext_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x30, rfseq_gain_high_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xa0, rfseq_gain_high_delay_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x40, rfseq_gain_low_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xb0, rfseq_gain_low_delay_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0x50, rfseq_gain_ultralow_80),
	PHYTAB_DATA(PHYTAB_RFSEQ, 16, 0xc0, rfseq_gain_ultralow_delay_80),
};

/* Two sets of coefficients for the CCK filter of the transmit path */
#define CCK_TX_COEFFS			10

static const u16 cck_tx_filter_default[CCK_TX_COEFFS] = {
	0xb54, 0x290, 0x004, 0xa40, 0x290, 0x005, 0xa06, 0x240, 0x005, 0x080,
};

static const u16 cck_tx_filter_channel_14[CCK_TX_COEFFS] = {
	0xa94, 0x373, 0x005, 0xa93, 0x298, 0x004, 0xa52, 0x21d, 0x004, 0x080,
};

/**
 * bcm4360_phy_channel_get() - find the PHY settings of a channel
 * @def: the channel
 * @chan: result
 *
 * Return: 0, or -EINVAL if the channel is not possible or not in the tables.
 */
int bcm4360_phy_channel_get(const struct cfg80211_chan_def *def,
			    struct bcm4360_phy_channel *chan)
{
	int lowest, offset;

	if (!def->chan || def->punctured || def->freq1_offset)
		return -EINVAL;

	switch (def->width) {
	case NL80211_CHAN_WIDTH_20_NOHT:
	case NL80211_CHAN_WIDTH_20:
		chan->width = BCM4360_PHY_WIDTH_20;
		break;
	case NL80211_CHAN_WIDTH_40:
		chan->width = BCM4360_PHY_WIDTH_40;
		break;
	case NL80211_CHAN_WIDTH_80:
		chan->width = BCM4360_PHY_WIDTH_80;
		break;
	default:
		return -EINVAL;
	}

	switch (def->chan->band) {
	case NL80211_BAND_2GHZ:
		if (chan->width == BCM4360_PHY_WIDTH_80)
			return -EINVAL;
		chan->is_5ghz = false;
		break;
	case NL80211_BAND_5GHZ:
		chan->is_5ghz = true;
		break;
	default:
		return -EINVAL;
	}

	/* Centre of the lowest 20 MHz within the channel */
	lowest = (int)def->center_freq1 - width_mhz[chan->width] / 2 + 10;
	offset = (int)def->chan->center_freq - lowest;
	if (offset < 0 || offset % 20 || offset >= width_mhz[chan->width])
		return -EINVAL;
	chan->primary = offset / 20;

	chan->freq = def->center_freq1;
	chan->tune = bcm4360_radio_channel_find(chan->freq);
	if (!chan->tune)
		return -EINVAL;

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_phy_channel_get);

/**
 * bcm4360_phy_channel_supported() - check if the PHY can use a channel
 * @def: the channel
 *
 * Does not access the hardware and can be called in any context. Does not know
 * about regulatory limits.
 *
 * Return: true if bcm4360_phy_set_channel() accepts the channel.
 */
bool bcm4360_phy_channel_supported(const struct cfg80211_chan_def *def)
{
	struct bcm4360_phy_channel chan;

	return !bcm4360_phy_channel_get(def, &chan);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_phy_channel_supported);

/**
 * bcm4360_resampler_calc() - calculate the settings of the resampler
 * @freq: centre frequency in MHz
 * @is_5ghz: the channel is in the 5 GHz band
 * @width: channel width
 * @rs: result
 *
 * The PHY converts between two sample rates. Their ratio depends on the
 * frequency of the channel and is needed in both directions.
 */
void bcm4360_resampler_calc(u16 freq, bool is_5ghz,
			    enum bcm4360_phy_width width,
			    struct bcm4360_resampler *rs)
{
	u32 a_num, a_den, b_num, b_den;

	if (width == BCM4360_PHY_WIDTH_80) {
		a_num = 1;
		a_den = is_5ghz ? 180 : 80;
		b_num = is_5ghz ? 45 : 20;
		b_den = 1;
		rs->a_19c = is_5ghz ? 0x0b40 : 0x0500;
		rs->a_low = 0x04;
	} else {
		a_num = is_5ghz ? 1 : 9;
		a_den = is_5ghz ? 240 : 960;
		b_num = is_5ghz ? 30 : 40;
		b_den = is_5ghz ? 1 : 3;
		rs->a_19c = is_5ghz ? 0x0f00 : 0x1400;
		rs->a_low = 0x27;
	}

	rs->a = DIV_U64_ROUND_CLOSEST((u64)freq * a_num << 20, a_den);
	rs->b = DIV_U64_ROUND_CLOSEST((u64)b_num << 30, freq * b_den);
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_resampler_calc);

static void channel_apply_chains(struct bcm4360 *bcm,
				 const struct bcm4360_reg_op *ops, size_t num)
{
	unsigned int c;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_apply(bcm, ops, num, PHY_CHAIN(0, c));
}

static void channel_write_tables(struct bcm4360 *bcm,
				 const struct bcm4360_phytab *tabs, size_t num)
{
	size_t i;

	for (i = 0; i < num; i++)
		bcm4360_phytab_write(bcm, &tabs[i]);
}

static void channel_set_energy_detect(struct bcm4360 *bcm)
{
	unsigned int i;

	/* Two registers for each level, four times */
	for (i = 0; i < 8; i += 2) {
		bcm4360_phy_write(bcm, PHY_ED_BUSY(i), ED_BUSY_DEFAULT);
		bcm4360_phy_write(bcm, PHY_ED_BUSY(i) + 1, ED_BUSY_DEFAULT);
		bcm4360_phy_write(bcm, PHY_ED_IDLE(i), ED_IDLE_DEFAULT);
		bcm4360_phy_write(bcm, PHY_ED_IDLE(i) + 1, ED_IDLE_DEFAULT);
	}
}

/**
 * bcm4360_phy_hold_receiver() - keep the receiver from finding anything
 * @bcm: the device; the MAC must be suspended
 *
 * For the time in which the PHY is changed, or a measurement is made.
 *
 * Return: 0 or a negative error code, see bcm4360_phy_cca_reset().
 */
int bcm4360_phy_hold_receiver(struct bcm4360 *bcm)
{
	unsigned int i;

	bcm4360_phy_update(bcm, PHY_CLASSIFIER, PHY_CLASSIFIER_TYPES,
			   PHY_CLASSIFIER_NONE);
	for (i = 0; i < 4; i++)
		bcm4360_phy_clear(bcm, PHY_CRS_SUBCHANNEL(i),
				  PHY_CRS_SUBCHANNEL_ENABLE);
	for (i = 0; i < BCM4360_PHY_CHAINS; i++)
		bcm4360_phy_set(bcm, PHY_CHAIN(PHY_CRS_CHAIN, i),
				PHY_CRS_CHAIN_OFF);
	bcm4360_phy_write(bcm, PHY_CRS_ENABLE, 0);

	return bcm4360_phy_cca_reset(bcm);
}

/**
 * bcm4360_phy_release_receiver() - let the receiver work again
 * @bcm: the device, after bcm4360_phy_hold_receiver()
 * @is_5ghz: the current channel is in the 5 GHz band
 */
void bcm4360_phy_release_receiver(struct bcm4360 *bcm, bool is_5ghz)
{
	unsigned int i;

	bcm4360_phy_update(bcm, PHY_CLASSIFIER, PHY_CLASSIFIER_TYPES,
			   is_5ghz ? PHY_CLASSIFIER_5GHZ : PHY_CLASSIFIER_2GHZ);
	for (i = 0; i < 4; i++)
		bcm4360_phy_set(bcm, PHY_CRS_SUBCHANNEL(i),
				PHY_CRS_SUBCHANNEL_ENABLE);
	for (i = 0; i < BCM4360_PHY_CHAINS; i++)
		bcm4360_phy_clear(bcm, PHY_CHAIN(PHY_CRS_CHAIN, i),
				  PHY_CRS_CHAIN_OFF);
	bcm4360_phy_write(bcm, PHY_CRS_ENABLE, PHY_CRS_ENABLE_ALL);
}

static void channel_setup_band(struct bcm4360 *bcm, bool is_5ghz)
{
	const u8 pdet_gain = bcm->board.fem_5g.pdet_gain;
	u16 access;

	if (pdet_gain == PDET_GAIN_9 || pdet_gain == PDET_GAIN_16) {
		access = bcm4360_phy_set_saved(bcm, PHY_ACCESS,
					       PHY_ACCESS_TABLES);
		bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, RFSEQ_ENTRY_18E,
				       is_5ghz ? RFSEQ_ENTRY_18E_5GHZ : 0);
		bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
	}

	bcm4360_phy_interference_off(bcm);
}

static void channel_setup_width(struct bcm4360 *bcm,
				const struct bcm4360_phy_channel *chan)
{
	/* 3, 4 and 5 for 20, 40 and 80 MHz */
	const u16 filter_bw = 3 + chan->width;
	unsigned int i, c;
	u16 access, val;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);

	for (i = 0; i < ARRAY_SIZE(width_regs); i++) {
		const struct width_reg *wr = &width_regs[i];

		if (chan->is_5ghz || !wr->only_5ghz)
			bcm4360_phy_update(bcm, wr->reg, wr->mask,
					   wr->value[chan->width]);
	}

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		val = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ, LPF_BW_LOW(c));
		val &= ~LPF_BW_CODES;
		val |= FIELD_PREP(LPF_BW_CODE_A, filter_bw) |
		       FIELD_PREP(LPF_BW_CODE_B, filter_bw);
		bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, LPF_BW_LOW(c), val);
	}

	if (chan->width == BCM4360_PHY_WIDTH_20)
		channel_write_tables(bcm, width_tables_20,
				     ARRAY_SIZE(width_tables_20));
	else
		channel_write_tables(bcm, width_tables_wide,
				     ARRAY_SIZE(width_tables_wide));

	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
}

static void channel_write_resampler_a(struct bcm4360 *bcm, u16 reg, u16 value)
{
	bcm4360_phy_write(bcm, reg, value);
	bcm4360_phy_write(bcm, reg + PHY_RESAMPLER_A_COPY, value);
}

static void channel_setup_resampler(struct bcm4360 *bcm,
				    const struct bcm4360_phy_channel *chan)
{
	struct bcm4360_resampler rs;

	bcm4360_phy_apply(bcm, resampler_reset, ARRAY_SIZE(resampler_reset), 0);
	channel_apply_chains(bcm, resampler_reset_chain,
			     ARRAY_SIZE(resampler_reset_chain));

	bcm4360_resampler_calc(chan->freq, chan->is_5ghz, chan->width, &rs);
	channel_write_resampler_a(bcm, PHY_RESAMPLER_A_LOW,
				  lower_16_bits(rs.a));
	channel_write_resampler_a(bcm, PHY_RESAMPLER_A_MID,
				  upper_16_bits(rs.a) & 0xff);
	channel_write_resampler_a(bcm, PHY_RESAMPLER_A_19C, rs.a_19c);
	channel_write_resampler_a(bcm, PHY_RESAMPLER_A_HIGH,
				  (rs.a >> 24) << 7 | rs.a_low);
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_RESAMPLER_B_LOW),
			  lower_16_bits(rs.b));
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_RESAMPLER_B_HIGH),
			  upper_16_bits(rs.b));
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_RESAMPLER_B2_LOW),
			  lower_16_bits(rs.b));
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_RESAMPLER_B2_HIGH),
			  upper_16_bits(rs.b));

	/* Let all chains have the value of the first one */
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_CHAIN_REG_601),
			  bcm4360_phy_read(bcm, PHY_CHAIN_REG_601));
}

static void channel_set_primary(struct bcm4360 *bcm,
				const struct bcm4360_phy_channel *chan)
{
	bool upper = chan->width == BCM4360_PHY_WIDTH_40 && chan->primary;

	if (chan->width != BCM4360_PHY_WIDTH_80)
		bcm4360_phy_update(bcm, PHY_PRIMARY_40, PHY_PRIMARY_40_UPPER,
				   upper ? PHY_PRIMARY_40_UPPER : 0);
	bcm4360_phy_update(bcm, PHY_PRIMARY_20, PHY_PRIMARY_20_POS,
			   FIELD_PREP(PHY_PRIMARY_20_POS, chan->primary));
}

/* Only the transmitter uses this filter */
static void channel_set_cck_filter(struct bcm4360 *bcm, u16 freq)
{
	const bool is_channel_14 = freq == FREQ_CHANNEL_14;
	const u16 *coeff = is_channel_14 ? cck_tx_filter_channel_14 :
					   cck_tx_filter_default;
	unsigned int i;

	bcm4360_phy_update(bcm, PHY_CCK_TX_CTL,
			   PHY_CCK_TX_CTL_BIT6 | PHY_CCK_TX_CTL_BIT11,
			   is_channel_14 ? PHY_CCK_TX_CTL_BIT11 : 0);
	for (i = 0; i < CCK_TX_COEFFS; i++)
		bcm4360_phy_write(bcm, PHY_CCK_TX_COEFF + i, coeff[i]);
}

static void channel_setup(struct bcm4360 *bcm,
			  const struct bcm4360_phy_channel *chan)
{
	unsigned int i;
	u16 access, val;

	channel_setup_resampler(bcm, chan);
	channel_apply_chains(bcm, channel_setup_chain,
			     ARRAY_SIZE(channel_setup_chain));

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS,
				       PHY_ACCESS_TABLES | PHY_ACCESS_HOLD);
	if (chan->width == BCM4360_PHY_WIDTH_80)
		channel_write_tables(bcm, channel_tables_80,
				     ARRAY_SIZE(channel_tables_80));
	else
		channel_write_tables(bcm, channel_tables,
				     ARRAY_SIZE(channel_tables));
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES | PHY_ACCESS_HOLD,
			   access);

	for (i = 0; i < ARRAY_SIZE(chan->tune->phy); i++)
		bcm4360_phy_write(bcm, PHY_TUNE_VALUE(i), chan->tune->phy[i]);

	channel_set_primary(bcm, chan);

	if (chan->width == BCM4360_PHY_WIDTH_80)
		val = PHY_REG_31C_80MHZ;
	else
		val = chan->is_5ghz ? PHY_REG_31C_5GHZ : PHY_REG_31C_2GHZ;
	for (i = 0; i < 4; i++)
		bcm4360_phy_write(bcm, PHY_REG_31C(i), val);

	if (!chan->is_5ghz)
		channel_set_cck_filter(bcm, chan->freq);
}

static int channel_change(struct bcm4360 *bcm,
			  const struct bcm4360_phy_channel *chan)
{
	const bool init = !bcm->phy.tuned;
	const bool band = init || bcm->phy.chan.is_5ghz != chan->is_5ghz;
	const bool width = init || bcm->phy.chan.width != chan->width;
	u16 access;
	int err;

	bcm4360_hostf_update(bcm, BCM4360_HOSTF5, D11_HOSTF5_PHY_BIT9, 0);
	bcm4360_shm_write(bcm, D11_SHM_PAPD, D11_PAPD_NONE);
	if (band)
		channel_set_energy_detect(bcm);

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_HOLD);
	if (width) {
		bcm4360_ioctl_update(bcm, D11_IOCTL_PHY_BW,
				     FIELD_PREP(D11_IOCTL_PHY_BW,
						D11_IOCTL_PHY_BW_20 +
						chan->width));
		udelay(BW_SETTLE_US);
	}
	bcm4360_phy_update(bcm, PHY_BANDCTL, PHY_BANDCTL_5GHZ,
			   chan->is_5ghz ? PHY_BANDCTL_5GHZ : 0);

	err = bcm4360_phy_hold_receiver(bcm);
	if (err)
		return err;
	bcm4360_radio_tune(bcm, chan, band || width);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_HOLD, access);

	if (init) {
		err = bcm4360_phy_init_first_channel(bcm, chan->is_5ghz);
		if (err)
			return err;
	} else if (band && !chan->is_5ghz) {
		/* The first channel may have been in the other band */
		bcm4360_phy_write(bcm, PHY_REG_3C4, PHY_REG_3C4_2GHZ);
	}

	if (band) {
		channel_setup_band(bcm, chan->is_5ghz);
		bcm4360_phy_route_detector(bcm);
		bcm4360_phy_load_tx_gain(bcm, chan->is_5ghz);
	}
	/* Some of these registers are only for one band */
	if (band || width)
		channel_setup_width(bcm, chan);
	channel_setup(bcm, chan);
	if (band || width)
		bcm4360_phy_set_mac_params(bcm);

	bcm4360_rx_gain_setup(bcm, chan, band);

	if (width) {
		err = bcm4360_phy_cca_reset(bcm);
		if (err)
			return err;
		udelay(1);
		err = bcm4360_radio_calibrate_afe(bcm);
		if (err)
			return err;
	}

	err = bcm4360_radio_wait_vco(bcm);
	if (err)
		return err;
	err = bcm4360_phy_cca_reset(bcm);
	if (err)
		return err;
	bcm4360_phy_release_receiver(bcm, chan->is_5ghz);

	/* There is no radar detection */
	if (band && chan->is_5ghz)
		bcm4360_hostf_update(bcm, BCM4360_HOSTF1, D11_HOSTF1_RADAR, 0);
	if (init)
		bcm4360_phy_finish_first_channel(bcm);

	return bcm4360_is_present(bcm) ? 0 : -ENODEV;
}

/**
 * bcm4360_phy_set_channel() - set up the PHY and the radio for a channel
 * @bcm: the device, after bcm4360_phy_init()
 * @def: the channel
 *
 * On success, frames can be received on the channel as soon as the MAC runs.
 * Includes the calibrations that the receiver needs on a new channel, but does
 * not emit a signal.
 *
 * The channel can be in the other band than the last one. bcm4360_phy_init() is
 * not needed for that. Before, the caller has to change the settings of the MAC
 * that depend on the band, such as %D11_IOCTL_GMODE, and to write the new
 * channel to word 0x0a0 of the shared memory. Afterwards it has to select the
 * sub-channels for carrier sense. Changes single bits of the host
 * flags in the shared memory.
 *
 * The caller must hold the mutex of the driver. The 802.11 core must be up with
 * its fast clock on, and the MAC must be suspended. May sleep, and takes a few
 * milliseconds.
 *
 * Return: 0, -EINVAL if the PHY does not support the channel, -EBUSY if the MAC
 * is not suspended, -ESHUTDOWN if the PHY has not been started, -ENODEV if the
 * device is gone, or another negative error code. After -EINVAL and -EBUSY, the
 * old channel is still set. After other errors, which have been reported except
 * for -ENODEV, the PHY has to be started again after a power-down.
 */
int bcm4360_phy_set_channel(struct bcm4360 *bcm,
			    const struct cfg80211_chan_def *def)
{
	struct bcm4360_phy_channel chan;
	int err;

	err = bcm4360_phy_channel_get(def, &chan);
	if (err)
		return err;
	if (!bcm->phy.ready)
		return -ESHUTDOWN;

	err = bcm4360_phy_check_mac(bcm);
	if (err)
		return err;

	bcm->phy.ready = false;
	err = channel_change(bcm, &chan);
	if (err)
		return err;

	bcm->phy.chan = chan;
	bcm->phy.tuned = true;
	bcm->phy.ready = true;

	return 0;
}
