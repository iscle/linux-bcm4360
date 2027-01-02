/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Shared definitions
 */

#ifndef BCM4360_H
#define BCM4360_H

#include <linux/bcma/bcma.h>
#include <linux/compiler_attributes.h>
#include <linux/debugfs.h>
#include <linux/netdevice.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include <net/mac80211.h>

#include "fw.h"
#include "phy.h"
#include "regs.h"
#include "rx.h"
#include "srom.h"
#include "txguard.h"

struct bcm4360_rx_ring;
struct bcm4360_tx_ring;

/**
 * enum bcm4360_hostf - words with host flags for the microcode
 * @BCM4360_HOSTF1: first word
 * @BCM4360_HOSTF2: second word
 * @BCM4360_HOSTF3: third word
 * @BCM4360_HOSTF4: fourth word
 * @BCM4360_HOSTF5: fifth word
 * @BCM4360_NUM_HOSTF: number of words
 */
enum bcm4360_hostf {
	BCM4360_HOSTF1,
	BCM4360_HOSTF2,
	BCM4360_HOSTF3,
	BCM4360_HOSTF4,
	BCM4360_HOSTF5,
	BCM4360_NUM_HOSTF,
};

/**
 * enum bcm4360_limit - limits for how often the device is started again
 * @BCM4360_LIMIT_FATAL: for errors that should never happen
 * @BCM4360_LIMIT_OVERFLOW: for an overflow of the receive FIFO
 * @BCM4360_LIMIT_OVERSIZE: for an impossible length of a received frame
 * @BCM4360_NUM_LIMITS: number of limits
 */
enum bcm4360_limit {
	BCM4360_LIMIT_FATAL,
	BCM4360_LIMIT_OVERFLOW,
	BCM4360_LIMIT_OVERSIZE,
	BCM4360_NUM_LIMITS,
};

/**
 * struct bcm4360_restarts - restarts that count for one limit
 * @num: number of restarts since @period
 * @period: start of the current period, in jiffies
 */
struct bcm4360_restarts {
	unsigned int num;
	unsigned long period;
};

/**
 * enum bcm4360_poll_request - what the receive function has to do first
 * @BCM4360_POLL_PHY_ERROR: look at a transmit error that the PHY has reported
 * @BCM4360_POLL_RX_RESET: forget the state from earlier frames
 * @BCM4360_POLL_TX_STATUS: read the status of transmitted frames
 */
enum bcm4360_poll_request {
	BCM4360_POLL_PHY_ERROR,
	BCM4360_POLL_RX_RESET,
	BCM4360_POLL_TX_STATUS,
};

/**
 * enum bcm4360_board_source - where the board data come from
 * @BCM4360_BOARD_SROM: serial EEPROM next to the chip
 * @BCM4360_BOARD_OTP: one-time programmable memory in the chip
 */
enum bcm4360_board_source {
	BCM4360_BOARD_SROM,
	BCM4360_BOARD_OTP,
};

/**
 * struct bcm4360 - one device
 * @hw: device of mac80211
 * @dev: device for messages and resources
 * @core: 802.11 core
 * @cc: ChipCommon core, which includes the PMU
 * @pcie: PCIe Gen2 core
 * @pdev: PCI device of the chip
 * @fw: firmware file
 * @srom: board data image, as stored
 * @srom_blob: the same for debugfs
 * @board_source: where @srom was read from
 * @board: decoded board data
 * @sbands: bands, channels and rates
 * @chandef: channel in use, or to use after the next start
 * @filter: frames to receive, bits of %D11_MACCTL_RX_FILTER
 * @edcf: how each access category gets the channel
 * @objmem_lock: protects the object memory port of the 802.11 core, which has
 *	one address register for all users
 * @tsf_clk_frac: TSF clock divider that matches the PLL frequency
 * @mac_up: the 802.11 core has a clock and its registers can be accessed
 * @phy_up: the PHY has been initialized since the last reset
 * @band: band that the 802.11 core was last set up for
 * @mac_caps: capabilities register of the 802.11 core
 * @hostf: host flags for the microcode. All words are written again when the
 *	band changes, so a change must go through bcm4360_hostf_update().
 * @phy_type: type of the PHY
 * @phy_rev: revision of the PHY
 * @radio_id: type of the radio
 * @radio_rev: revision of the radio
 * @tx_chains: transmit chains in use, one bit each
 * @rx_chains: receive chains in use, one bit each
 * @phy: state of the PHY and the radio
 * @tx: conditions for transmission
 * @ucode_rev: revision of the running microcode
 * @ucode_patch: patch level of the running microcode
 * @irq_lock: protects @irq_mask, @fail_reason and @fail_limit, and makes sure
 *	that the interrupt handler uses the registers only while @irq_mask is
 *	not 0
 * @irq_mask: interrupts that the driver wants; 0 if they are disabled or after
 *	a fatal error
 * @irq_enabled: bcm4360_irq_enable() has been called
 * @fail_reason: reason of the last fatal error, or NULL if it has been
 *	reported or the device is gone
 * @fail_limit: limit for the restart because of this error
 * @num_irqs: number of interrupts that the driver has handled
 * @num_rx_irqs: number of these that were for received frames
 * @poll_requests: requests for @napi, a bit for each &enum bcm4360_poll_request
 * @tx_counters_valid: the microcode runs and its transmit counters were 0
 * @has_transmitted: the MAC has sent something, which it must not do
 * @napi_dev: dummy network device, needed for @napi
 * @napi: reception
 * @rx_ring: receive ring
 * @tx_rings: transmit rings, %BCM4360_NUM_AC_FIFOS of them
 * @rx: state that connects received frames
 * @rx_results: number of receive buffers by result
 * @rx_oversize_reported: an impossible length has been reported
 * @restart_work: starts the device again after a fatal error
 * @rfkill_work: reads the radio switch after a change
 * @watchdog_work: looks for DMA errors and at the conditions for transmission
 * @close_work: closes all interfaces after the device has failed
 * @radio_off: the radio is disabled by the switch
 * @restarts: recent restarts for each limit
 * @debugfs: debugfs directory of the device
 *
 * After registration, the mutex of the wiphy protects everything that has no
 * other lock. Reception runs without it, while @irq_enabled is true; it is the
 * only user of @rx, @rx_ring and @rx_results then.
 *
 * bcm4360_attach(), bcm4360_resume(), bcm4360_radio_is_off(),
 * bcm4360_power_up() and bcm4360_power_down() may sleep, and only one of them
 * may run at a time. Together they are the only code that moves the register
 * window of the PCI host to another core, which they do only while @mac_up is
 * false.
 */
struct bcm4360 {
	struct ieee80211_hw *hw;
	struct device *dev;
	struct bcma_device *core;
	struct bcma_drv_cc *cc;
	struct bcma_drv_pcie2 *pcie;
	struct pci_dev *pdev;
	struct bcm4360_fw fw;

	__le16 srom[BCM4360_SROM_MAX_WORDS];
	struct debugfs_blob_wrapper srom_blob;
	enum bcm4360_board_source board_source;
	struct bcm4360_board board;

	struct ieee80211_supported_band sbands[NUM_NL80211_BANDS];
	struct cfg80211_chan_def chandef;
	u32 filter;
	struct ieee80211_tx_queue_params edcf[IEEE80211_NUM_ACS];

	spinlock_t objmem_lock;	/* D11_OBJ_ADDR and D11_OBJ_DATA */

	u32 tsf_clk_frac;
	bool mac_up;
	bool phy_up;
	enum nl80211_band band;
	u32 mac_caps;
	u16 hostf[BCM4360_NUM_HOSTF];

	u8 phy_type;
	u8 phy_rev;
	u16 radio_id;
	u8 radio_rev;
	u8 tx_chains;
	u8 rx_chains;
	struct bcm4360_phy phy;
	struct bcm4360_txguard tx;

	u16 ucode_rev;
	u16 ucode_patch;

	spinlock_t irq_lock;	/* irq_mask and fail_* */
	u32 irq_mask;
	bool irq_enabled;
	const char *fail_reason;
	enum bcm4360_limit fail_limit;
	unsigned long num_irqs;
	unsigned long num_rx_irqs;
	unsigned long poll_requests;
	bool tx_counters_valid;
	bool has_transmitted;

	struct net_device *napi_dev;
	struct napi_struct napi;
	struct bcm4360_rx_ring *rx_ring;
	struct bcm4360_tx_ring *tx_rings;
	struct bcm4360_rx rx;
	unsigned long rx_results[BCM4360_NUM_RX_RESULTS];
	bool rx_oversize_reported;

	struct wiphy_work restart_work;
	struct wiphy_work rfkill_work;
	struct wiphy_delayed_work watchdog_work;
	struct work_struct close_work;
	bool radio_off;
	struct bcm4360_restarts restarts[BCM4360_NUM_LIMITS];

	struct dentry *debugfs;
};

/* board.c */
int bcm4360_board_read(struct bcm4360 *bcm);
int bcm4360_otp_read_word(struct bcm4360 *bcm, unsigned int word, u16 *value);

/* bus.c */
bool bcm4360_is_present(struct bcm4360 *bcm);
__printf(3, 4)
int bcm4360_error(struct bcm4360 *bcm, int err, const char *fmt, ...);
int bcm4360_map_core(struct bcm4360 *bcm, struct bcma_device *core);
int bcm4360_poll32(struct bcma_device *core, u16 reg, u32 mask, u32 want,
		   u32 timeout_us);
int bcm4360_poll16(struct bcma_device *core, u16 reg, u16 mask, u16 want,
		   u32 timeout_us, u16 *last);
void bcm4360_ioctl_update(struct bcm4360 *bcm, u32 clear, u32 set);
int bcm4360_core_reset(struct bcm4360 *bcm, u32 flags);
int bcm4360_core_disable(struct bcm4360 *bcm);

/* chip.c */
u32 bcm4360_tsf_clk_frac(u32 pll2, u32 pll3);
int bcm4360_chip_init(struct bcm4360 *bcm);
int bcm4360_pmu_init_resources(struct bcm4360 *bcm);
int bcm4360_pcie_init(struct bcm4360 *bcm);
void bcm4360_pcie_init_once(struct bcm4360 *bcm);

/* core.c */
struct bcm4360 *bcm4360_alloc(struct device *dev);
void bcm4360_free(struct bcm4360 *bcm);
int bcm4360_register(struct bcm4360 *bcm);
void bcm4360_unregister(struct bcm4360 *bcm);

/* dma.c */
int bcm4360_dma_alloc(struct bcm4360 *bcm);
void bcm4360_dma_tx_start(struct bcm4360 *bcm);
int bcm4360_dma_rx_start(struct bcm4360 *bcm);
void bcm4360_dma_rx_free(struct bcm4360 *bcm);
int bcm4360_dma_rx(struct bcm4360 *bcm, int budget,
		   struct sk_buff_head *frames);
u32 bcm4360_dma_errors(struct bcm4360 *bcm);
int bcm4360_dma_check_tx_idle(struct bcm4360 *bcm);
int bcm4360_dma_stop(struct bcm4360 *bcm);

/* irq.c */
int bcm4360_irq_init(struct bcm4360 *bcm);
void bcm4360_irq_exit(struct bcm4360 *bcm);
void bcm4360_irq_enable(struct bcm4360 *bcm);
bool bcm4360_irq_disable(struct bcm4360 *bcm);
bool bcm4360_has_failed(struct bcm4360 *bcm);
void bcm4360_fail_limited(struct bcm4360 *bcm, enum bcm4360_limit limit,
			  const char *reason);
void bcm4360_fail(struct bcm4360 *bcm, const char *reason);
bool bcm4360_rx_buffer(struct bcm4360 *bcm, struct sk_buff *skb, u64 now,
		       struct sk_buff_head *frames);

/* mac.c */
int bcm4360_attach(struct bcm4360 *bcm);
int bcm4360_resume(struct bcm4360 *bcm);
bool bcm4360_radio_is_off(struct bcm4360 *bcm);
int bcm4360_power_up(struct bcm4360 *bcm, enum nl80211_band band);
int bcm4360_power_down(struct bcm4360 *bcm);
int bcm4360_start_rx(struct bcm4360 *bcm,
		     const struct cfg80211_chan_def *chandef, u32 filter);
int bcm4360_mac_set_channel(struct bcm4360 *bcm,
			    const struct cfg80211_chan_def *chandef);
int bcm4360_mac_set_filter(struct bcm4360 *bcm, u32 macctl);
int bcm4360_mac_set_edcf(struct bcm4360 *bcm, unsigned int ac);
int bcm4360_mac_check_tx(struct bcm4360 *bcm,
			 const struct cfg80211_chan_def *chandef);
u64 bcm4360_mac_tsf(struct bcm4360 *bcm);

/* objmem.c */
u16 bcm4360_shm_read(struct bcm4360 *bcm, u16 offset);
void bcm4360_shm_write(struct bcm4360 *bcm, u16 offset, u16 value);
void bcm4360_hostf_write(struct bcm4360 *bcm);
void bcm4360_hostf_update(struct bcm4360 *bcm, enum bcm4360_hostf word,
			  u16 clear, u16 set);
u32 bcm4360_scr_read(struct bcm4360 *bcm, u16 index);
void bcm4360_scr_write(struct bcm4360 *bcm, u16 index, u32 value);
void bcm4360_amt_clear_entry(struct bcm4360 *bcm, unsigned int entry);
void bcm4360_amt_clear(struct bcm4360 *bcm);
bool bcm4360_amt_is_clear(struct bcm4360 *bcm);
void bcm4360_ucode_write(struct bcm4360 *bcm);
void bcm4360_initvals_write(struct bcm4360 *bcm,
			    const struct bcm4360_initvals *table);

/* rxonly.c */
void bcm4360_rxonly_init_hw(struct ieee80211_hw *hw);
void bcm4360_rxonly_tx(struct ieee80211_hw *hw,
		       struct ieee80211_tx_control *control,
		       struct sk_buff *skb);
int bcm4360_rxonly_init_counters(struct bcm4360 *bcm);
int bcm4360_rxonly_check_counters(struct bcm4360 *bcm);
void bcm4360_rxonly_phy_error(struct bcm4360 *bcm);
void bcm4360_rxonly_tx_status(struct bcm4360 *bcm);
void bcm4360_rxonly_answered(struct bcm4360 *bcm);
int bcm4360_rxonly_check_mac(struct bcm4360 *bcm);
int bcm4360_rxonly_enforce(struct bcm4360 *bcm);
void bcm4360_rxonly_violated(struct bcm4360 *bcm, const char *reason);

#endif /* BCM4360_H */
