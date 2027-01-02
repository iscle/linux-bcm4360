/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * PHY and radio, interface for the rest of the driver
 *
 * The functions that access the hardware may sleep. Their callers must hold
 * the mutex of the driver, and the 802.11 core must have a clock.
 */

#ifndef BCM4360_PHY_H
#define BCM4360_PHY_H

#include <linux/types.h>

struct bcm4360;
struct bcm4360_board;
struct bcm4360_radio_channel;
struct bcm4360_txpower;
struct cfg80211_chan_def;
struct seq_file;

/* Chains that the PHY code uses. Boards with another number are refused. */
#define BCM4360_PHY_CHAINS		2

/**
 * enum bcm4360_phy_width - width of a channel
 * @BCM4360_PHY_WIDTH_20: 20 MHz
 * @BCM4360_PHY_WIDTH_40: 40 MHz
 * @BCM4360_PHY_WIDTH_80: 80 MHz
 * @BCM4360_PHY_NUM_WIDTHS: number of widths
 */
enum bcm4360_phy_width {
	BCM4360_PHY_WIDTH_20,
	BCM4360_PHY_WIDTH_40,
	BCM4360_PHY_WIDTH_80,
	BCM4360_PHY_NUM_WIDTHS,
};

/**
 * struct bcm4360_phy_channel - a channel as the PHY needs it
 * @tune: settings of the radio
 * @freq: centre frequency in MHz
 * @width: channel width
 * @primary: position of the primary 20 MHz channel, 0 is the lowest
 * @is_5ghz: the channel is in the 5 GHz band
 */
struct bcm4360_phy_channel {
	const struct bcm4360_radio_channel *tune;
	u16 freq;
	enum bcm4360_phy_width width;
	u8 primary;
	bool is_5ghz;
};

#define BCM4360_NUM_BIQUADS		2
#define BCM4360_BIQUAD_STEPS		8

/**
 * struct bcm4360_biquad - a biquad stage of the receiver
 * @gain: gain of each step in dB
 */
struct bcm4360_biquad {
	s8 gain[BCM4360_BIQUAD_STEPS];
};

/**
 * struct bcm4360_phy_report - what the driver has found while starting the PHY
 * @has_version: @version and @chains have been read
 * @version: PHY register 0x000
 * @chains: PHY register 0x00b
 * @old_1b0: PHY register 0x1b0 after the last reset, before its first write
 * @has_regulator: @old_regulator and @regulator_code are known
 * @old_regulator: PMU regulator control 0 before the driver first changed it
 * @regulator_code: code that the driver has set there
 * @has_biquads: @biquad_gain and @biquad_code have been read
 * @biquad_gain: gain steps of the biquad stages, as read from the PHY
 * @biquad_code: codes of these steps, as read from the PHY
 *
 * For debugfs, also after a start that has failed.
 */
struct bcm4360_phy_report {
	bool has_version;
	u16 version;
	u16 chains;
	u16 old_1b0;
	bool has_regulator;
	u32 old_regulator;
	u8 regulator_code;
	bool has_biquads;
	u8 biquad_gain[BCM4360_PHY_CHAINS][BCM4360_NUM_BIQUADS]
		      [BCM4360_BIQUAD_STEPS];
	u8 biquad_code[BCM4360_PHY_CHAINS][BCM4360_NUM_BIQUADS]
		      [BCM4360_BIQUAD_STEPS];
};

#define BCM4360_NUM_TEMP_READINGS	4

/**
 * struct bcm4360_temperature - temperature of the chip
 * @valid: @celsius can be right
 * @celsius: the temperature of the hotter sensor in degrees C
 * @chain: the same from the sensor of each chain alone
 * @reading: readings of the sensor of each chain
 */
struct bcm4360_temperature {
	bool valid;
	int celsius;
	int chain[BCM4360_PHY_CHAINS];
	s16 reading[BCM4360_PHY_CHAINS][BCM4360_NUM_TEMP_READINGS];
};

/**
 * struct bcm4360_phy_check - result of reading back a setting of the PHY
 * @name: what the setting is for
 * @is_radio: @reg is a register of the radio and not of the PHY
 * @reg: the register, or 0 for a table
 * @want: the value that it must have, 0 for a table
 * @got: the value that it has, or the number of wrong entries of a table
 */
struct bcm4360_phy_check {
	const char *name;
	bool is_radio;
	u16 reg;
	u16 want;
	u16 got;
};

#define BCM4360_MAX_PHY_CHECKS		32

/**
 * struct bcm4360_phy_checks - list of such results
 * @num: number of results, even if there is no room for all of them
 * @check: the results
 */
struct bcm4360_phy_checks {
	unsigned int num;
	struct bcm4360_phy_check check[BCM4360_MAX_PHY_CHECKS];
};

/**
 * struct bcm4360_idle_detector - readings of a power detector without a signal
 * @valid: @value can be right
 * @value: the average, for the power loop
 * @min: lowest reading
 * @max: highest reading
 * @limit: the highest @value that the power loop can work with
 * @played: the tone was still there after the last reading
 * @num: number of readings
 * @sum: sum of the readings
 */
struct bcm4360_idle_detector {
	bool valid;
	s16 value;
	s16 min;
	s16 max;
	s16 limit;
	bool played;
	unsigned int num;
	s32 sum;
};

/**
 * struct bcm4360_idle - result of a measurement without a signal
 * @valid: the values of all chains can be right
 * @mute: everything that keeps the transmitter silent was in place, so that
 *	the power amplifiers were turned on
 * @time_us: for how long they could be on
 * @detector: the detector of each chain
 */
struct bcm4360_idle {
	bool valid;
	bool mute;
	unsigned int time_us;
	struct bcm4360_idle_detector detector[BCM4360_PHY_CHAINS];
};

/**
 * struct bcm4360_phy_tx_report - what the driver has found in the transmitter
 * @old_power_ctl: control register of the power loop after the last reset of
 *	the PHY
 * @has_limits: @old_limits has been read
 * @old_limits: limits of the detector before the driver first changed them
 * @wrong_gains: entries of the gain table that were wrong when it was last
 *	loaded
 * @has_index: @index has been read
 * @index: gain of each chain when the power loop was last turned off, 0 is the
 *	highest and 127 the lowest
 * @settings: settings for the transmit power, read back after the last change
 * @mute: what has to be in place before the power amplifiers may be turned on
 *	without a signal
 * @idle: entries of the front-end table that keep the amplifiers off
 * @transmit: the same entries when they were last set to turn them on
 * @loop: state of the power loop after it was last turned on
 *
 * For debugfs.
 */
struct bcm4360_phy_tx_report {
	u16 old_power_ctl;
	bool has_limits;
	u16 old_limits[BCM4360_PHY_CHAINS];
	unsigned int wrong_gains;
	bool has_index;
	u8 index[BCM4360_PHY_CHAINS];
	struct bcm4360_phy_checks settings;
	struct bcm4360_phy_checks mute;
	struct bcm4360_phy_checks idle;
	struct bcm4360_phy_checks transmit;
	struct bcm4360_phy_checks loop;
};

/**
 * struct bcm4360_phy - state of the PHY and the radio
 * @posted_writes: register writes since the last read
 * @ready: a channel can be set
 * @tuned: a channel has been set since bcm4360_phy_init()
 * @amplifiers: the front-end may turn its power amplifiers on
 * @chan: current channel, if @tuned
 * @has_otp: @otp has been read
 * @otp: OTP word with the setting of a voltage regulator
 * @filter_cap: capacitor code of the analog filters, from a calibration, or 0
 * @dac_cap: capacitor code of the DAC buffers, from a calibration, or 0
 * @biquad: the biquad stages of each chain
 * @report: values for debugfs
 * @tx_report: the same about the transmitter
 * @signal_offset: correction for the signal strength of each chain on the
 *	current channel, in dB. Read while frames are received.
 */
struct bcm4360_phy {
	unsigned int posted_writes;
	bool ready;
	bool tuned;
	bool amplifiers;
	struct bcm4360_phy_channel chan;
	bool has_otp;
	u16 otp;
	u8 filter_cap;
	u8 dac_cap;
	struct bcm4360_biquad biquad[BCM4360_PHY_CHAINS][BCM4360_NUM_BIQUADS];
	struct bcm4360_phy_report report;
	struct bcm4360_phy_tx_report tx_report;
	s8 signal_offset[BCM4360_PHY_CHAINS];
};

/**
 * struct bcm4360_rx_signal - signal strength of a received frame
 * @chains: chains with a value, one bit each
 * @chain: signal strength per chain in dBm, 0 for a chain without a value
 * @combined: signal strength of the frame in dBm
 */
struct bcm4360_rx_signal {
	u8 chains;
	s8 chain[BCM4360_PHY_CHAINS];
	s8 combined;
};

/* phy.c */
int bcm4360_phy_identify(struct bcm4360 *bcm);
int bcm4360_radio_identify(struct bcm4360 *bcm);
void bcm4360_phy_forget(struct bcm4360 *bcm);
int bcm4360_phy_init(struct bcm4360 *bcm);
void bcm4360_phy_exit(struct bcm4360 *bcm);

/* phy_channel.c */
bool bcm4360_phy_channel_supported(const struct cfg80211_chan_def *def);
int bcm4360_phy_set_channel(struct bcm4360 *bcm,
			    const struct cfg80211_chan_def *def);

/* phy_debugfs.c */
void bcm4360_phy_show_report(const struct bcm4360 *bcm, struct seq_file *file);
int bcm4360_phy_show_registers(struct bcm4360 *bcm, struct seq_file *file);

/* phy_temp.c */
int bcm4360_temp_offset(u8 stored);
void bcm4360_temperature_calc(struct bcm4360_temperature *temp, int offset);
int bcm4360_phy_read_temperature(struct bcm4360 *bcm,
				 struct bcm4360_temperature *temp);

/* phy_tssi.c */
void bcm4360_idle_add(struct bcm4360_idle_detector *detector, u16 reg);
int bcm4360_idle_limit(const u16 *est_power, u8 target);
void bcm4360_idle_finish(struct bcm4360_idle_detector *detector,
			 const struct bcm4360_board *board, int limit);
int bcm4360_phy_measure_idle(struct bcm4360 *bcm,
			     const struct bcm4360_txpower *power,
			     struct bcm4360_idle *idle);

/* phy_txpower.c */
int bcm4360_phy_set_tx_power(struct bcm4360 *bcm,
			     const struct bcm4360_txpower *power,
			     bool *verified);
int bcm4360_phy_start_loop(struct bcm4360 *bcm,
			   const struct bcm4360_txpower *power,
			   const struct bcm4360_idle *idle, bool *verified);
int bcm4360_phy_stop_loop(struct bcm4360 *bcm);

/* phy_signal.c */
int bcm4360_phy_rx_signal(const struct bcm4360 *bcm, const s8 *power,
			  u16 status1, u16 status2,
			  struct bcm4360_rx_signal *signal);

#endif /* BCM4360_PHY_H */
