/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * PHY and radio, definitions shared by the files that deal with them
 */

#ifndef BCM4360_PHY_INTERNAL_H
#define BCM4360_PHY_INTERNAL_H

#include <linux/array_size.h>
#include <linux/types.h>

#include "phy.h"
#include "phy_regs.h"

struct bcm4360_board;

/**
 * struct bcm4360_reg_op - change of a 16 bit register
 * @reg: the register
 * @mask: bits to replace; the register is not read if these are all bits
 * @value: new value of these bits, other bits are ignored
 */
struct bcm4360_reg_op {
	u16 reg;
	u16 mask;
	u16 value;
};

#define REG_WRITE(_reg, _value)		{ (_reg), 0xffff, (_value) }
#define REG_UPDATE(_reg, _mask, _value)	{ (_reg), (_mask), (_value) }
#define REG_SET(_reg, _bits)		{ (_reg), (_bits), 0xffff }
#define REG_CLEAR(_reg, _bits)		{ (_reg), (_bits), 0 }

/**
 * struct bcm4360_phytab - a block of entries of a PHY table
 * @id: the table
 * @width: width of an entry in bits
 * @offset: number of the first entry
 * @count: number of entries
 * @data: array of u8, u16, u32 or, for 48 bits, u64; NULL if all are zero
 */
struct bcm4360_phytab {
	u8 id;
	u8 width;
	u16 offset;
	u16 count;
	const void *data;
};

#define PHYTAB_ZERO(_id, _width, _count)				\
	{ .id = (_id), .width = (_width), .count = (_count) }
#define PHYTAB_DATA(_id, _width, _offset, _data)			\
	{ .id = (_id), .width = (_width), .offset = (_offset),		\
	  .count = ARRAY_SIZE(_data), .data = (_data) }

/* phy_access.c */
u16 bcm4360_phy_read(struct bcm4360 *bcm, u16 reg);
void bcm4360_phy_write(struct bcm4360 *bcm, u16 reg, u16 value);
void bcm4360_phy_update(struct bcm4360 *bcm, u16 reg, u16 mask, u16 value);
void bcm4360_phy_set(struct bcm4360 *bcm, u16 reg, u16 bits);
void bcm4360_phy_clear(struct bcm4360 *bcm, u16 reg, u16 bits);
u16 bcm4360_phy_set_saved(struct bcm4360 *bcm, u16 reg, u16 bits);
void bcm4360_phy_apply(struct bcm4360 *bcm, const struct bcm4360_reg_op *ops,
		       size_t num, u16 offset);
int bcm4360_phy_poll(struct bcm4360 *bcm, u16 reg, u16 mask, u16 want,
		     u32 timeout_us);
void bcm4360_phytab_write(struct bcm4360 *bcm,
			  const struct bcm4360_phytab *tab);
void bcm4360_phytab_write16(struct bcm4360 *bcm, u8 id, u16 offset, u16 value);
u16 bcm4360_phytab_read16(struct bcm4360 *bcm, u8 id, u16 offset);
unsigned int bcm4360_phytab_compare(struct bcm4360 *bcm,
				    const struct bcm4360_phytab *tab);
u16 bcm4360_radio_read(struct bcm4360 *bcm, u16 reg);
void bcm4360_radio_write(struct bcm4360 *bcm, u16 reg, u16 value);
void bcm4360_radio_update(struct bcm4360 *bcm, u16 reg, u16 mask, u16 value);
void bcm4360_radio_set(struct bcm4360 *bcm, u16 reg, u16 bits);
void bcm4360_radio_clear(struct bcm4360 *bcm, u16 reg, u16 bits);
void bcm4360_radio_apply(struct bcm4360 *bcm, const struct bcm4360_reg_op *ops,
			 size_t num, u16 offset);
int bcm4360_radio_poll(struct bcm4360 *bcm, u16 reg, u16 mask, u16 want,
		       u32 timeout_us);

/* phy.c */
int bcm4360_phy_regulator_code(u16 reg0, u16 otp);
void bcm4360_phy_force_clocks(struct bcm4360 *bcm, bool force);
int bcm4360_phy_check_mac(struct bcm4360 *bcm);
int bcm4360_phy_check_tuned(struct bcm4360 *bcm);
int bcm4360_phy_cca_reset(struct bcm4360 *bcm);
int bcm4360_phy_init_first_channel(struct bcm4360 *bcm, bool is_5ghz);
void bcm4360_phy_finish_first_channel(struct bcm4360 *bcm);
void bcm4360_phy_interference_off(struct bcm4360 *bcm);
void bcm4360_phy_set_mac_params(struct bcm4360 *bcm);

int bcm4360_phy_hold_amplifiers(struct bcm4360 *bcm);
bool bcm4360_phy_release_amplifiers(struct bcm4360 *bcm);

/* phy_check.c */
void bcm4360_phy_checks_add(struct bcm4360_phy_checks *checks,
			    const struct bcm4360_phy_check *check);
void bcm4360_phy_check_reg(struct bcm4360 *bcm,
			   struct bcm4360_phy_checks *checks, const char *name,
			   u16 reg, u16 mask, u16 want);
void bcm4360_radio_check_reg(struct bcm4360 *bcm,
			     struct bcm4360_phy_checks *checks,
			     const char *name, u16 reg, u16 mask, u16 want);
void bcm4360_phytab_check(struct bcm4360 *bcm,
			  struct bcm4360_phy_checks *checks, const char *name,
			  const struct bcm4360_phytab *tab);
bool bcm4360_phy_checks_pass(const struct bcm4360_phy_checks *checks);

/* phy_gain.c */
#define BCM4360_NUM_GAINS		5
#define BCM4360_BIQUAD_STEP_DB		3

/**
 * struct bcm4360_rx_frontend - receive path in front of the radio
 * @is_5ghz: the data are for the 5 GHz band
 * @has_lna: there is an external LNA
 * @lna_bypass: the external LNA is bypassed while the switch attenuates
 * @lna_gain: gain of the external LNA in dB
 * @lna2_max_step: highest step of the second LNA in the radio
 * @tr_loss: loss in the transmit/receive switch while it attenuates, in dB
 */
struct bcm4360_rx_frontend {
	bool is_5ghz;
	bool has_lna;
	bool lna_bypass;
	s8 lna_gain;
	u8 lna2_max_step;
	u8 tr_loss;
};

/**
 * struct bcm4360_rx_gain - receive gain settings of one chain
 * @words: register values for the initial, high, middle, low and second clip
 *	gain
 * @rfseq_word: the initial gain as the RF sequencer needs it
 * @gain: gain that these settings reach, in dB
 * @narrow_threshold: narrowband clip threshold in dBm
 * @narrow_tap: detector tap for the narrowband clip level
 * @narrow_mask: radio register field that goes with this tap
 * @narrow_value: value for this field
 * @wide_threshold: wideband clip threshold in dBm
 * @wide_range: range of the wideband clip detector
 * @wide_level: level within this range, as the radio needs it
 */
struct bcm4360_rx_gain {
	u16 words[BCM4360_NUM_GAINS][2];
	u16 rfseq_word;
	s8 gain[BCM4360_NUM_GAINS];
	s8 narrow_threshold;
	u8 narrow_tap;
	u16 narrow_mask;
	u16 narrow_value;
	s8 wide_threshold;
	u8 wide_range;
	u8 wide_level;
};

void bcm4360_rx_frontend_get(const struct bcm4360_board *board,
			     unsigned int chain, u16 freq, bool is_5ghz,
			     struct bcm4360_rx_frontend *fe);
bool bcm4360_biquad_is_plausible(const u8 *gain, const u8 *code);
void bcm4360_rx_gain_calc(const struct bcm4360_rx_frontend *fe,
			  const struct bcm4360_biquad *biquad,
			  enum bcm4360_phy_width width, bool x14_usi,
			  struct bcm4360_rx_gain *result);
void bcm4360_rx_gain_setup(struct bcm4360 *bcm,
			   const struct bcm4360_phy_channel *chan,
			   bool band_changed);

/* phy_channel.c */

/**
 * struct bcm4360_resampler - ratios between sample rates and frequency
 * @a: first ratio, 2^20 is one
 * @a_19c: value that goes with it, meaning unknown
 * @a_low: low bits for the register that holds the top of @a, meaning unknown
 * @b: second ratio, an unsigned number with 30 fractional bits
 */
struct bcm4360_resampler {
	u32 a;
	u16 a_19c;
	u8 a_low;
	u32 b;
};

int bcm4360_phy_hold_receiver(struct bcm4360 *bcm);
void bcm4360_phy_release_receiver(struct bcm4360 *bcm, bool is_5ghz);
int bcm4360_phy_channel_get(const struct cfg80211_chan_def *def,
			    struct bcm4360_phy_channel *chan);
void bcm4360_resampler_calc(u16 freq, bool is_5ghz,
			    enum bcm4360_phy_width width,
			    struct bcm4360_resampler *rs);

/* phy_signal.c */
s8 bcm4360_signal_offset(const struct bcm4360_board *board, unsigned int chain,
			 u16 freq, bool is_5ghz, int initial_gain);

/* phy_temp.c */
void bcm4360_phy_hold_converters(struct bcm4360 *bcm);

/* phy_txpower.c */
void bcm4360_phy_route_detector(struct bcm4360 *bcm);
void bcm4360_phy_load_tx_gain(struct bcm4360 *bcm, bool is_5ghz);

/* radio.c */
int bcm4360_radio_on(struct bcm4360 *bcm);
void bcm4360_radio_off(struct bcm4360 *bcm);
void bcm4360_radio_tune(struct bcm4360 *bcm,
			const struct bcm4360_phy_channel *chan, bool reset);
int bcm4360_radio_wait_vco(struct bcm4360 *bcm);
int bcm4360_radio_calibrate_afe(struct bcm4360 *bcm);

/* tables_phy.c */
extern const struct bcm4360_phytab bcm4360_phy_static_tables[];
extern const size_t bcm4360_phy_num_static_tables;
extern const struct bcm4360_phytab bcm4360_phy_fem_table;
extern const struct bcm4360_phytab bcm4360_phy_init_tables[];
extern const size_t bcm4360_phy_num_init_tables;

/* By band, 5 GHz is the second one */
extern const struct bcm4360_phytab bcm4360_phy_tx_gain_tables[2];

#define BCM4360_NUM_PDET_GAINS		29
#define BCM4360_NUM_PDET_SUBBANDS	5	/* 2.4 GHz, then 5 GHz */

extern const u16 bcm4360_pdet_gain_table[BCM4360_NUM_PDET_GAINS]
					[BCM4360_NUM_PDET_SUBBANDS]
					[BCM4360_PHY_CHAINS];

/* tables_radio.c */
#define BCM4360_RADIO_TUNE_REGS		50
#define BCM4360_PHY_TUNE_REGS		6

/**
 * struct bcm4360_radio_channel - settings for a centre frequency
 * @freq: centre frequency in MHz
 * @radio: values for the registers in bcm4360_radio_tune_regs
 * @phy: values for PHY_TUNE_VALUE()
 */
struct bcm4360_radio_channel {
	u16 freq;
	u16 radio[BCM4360_RADIO_TUNE_REGS];
	u16 phy[BCM4360_PHY_TUNE_REGS];
};

extern const u16 bcm4360_radio_tune_regs[BCM4360_RADIO_TUNE_REGS];
const struct bcm4360_radio_channel *bcm4360_radio_channel_find(u16 freq);

#endif /* BCM4360_PHY_INTERNAL_H */
