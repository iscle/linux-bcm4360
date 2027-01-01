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
struct bcm4360_radio_channel;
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
 * @celsius: the temperature in degrees C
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
 * struct bcm4360_phy - state of the PHY and the radio
 * @posted_writes: register writes since the last read
 * @ready: a channel can be set
 * @tuned: a channel has been set since bcm4360_phy_init()
 * @chan: current channel, if @tuned
 * @has_otp: @otp has been read
 * @otp: OTP word with the setting of a voltage regulator
 * @filter_cap: capacitor code of the analog filters, from a calibration, or 0
 * @dac_cap: capacitor code of the DAC buffers, from a calibration, or 0
 * @biquad: the biquad stages of each chain
 * @report: values for debugfs
 * @signal_offset: correction for the signal strength of each chain on the
 *	current channel, in dB. Read while frames are received.
 */
struct bcm4360_phy {
	unsigned int posted_writes;
	bool ready;
	bool tuned;
	struct bcm4360_phy_channel chan;
	bool has_otp;
	u16 otp;
	u8 filter_cap;
	u8 dac_cap;
	struct bcm4360_biquad biquad[BCM4360_PHY_CHAINS][BCM4360_NUM_BIQUADS];
	struct bcm4360_phy_report report;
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

/* phy_signal.c */
int bcm4360_phy_rx_signal(const struct bcm4360 *bcm, const s8 *power,
			  u16 status1, u16 status2,
			  struct bcm4360_rx_signal *signal);

#endif /* BCM4360_PHY_H */
