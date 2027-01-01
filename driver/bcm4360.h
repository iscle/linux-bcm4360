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
#include <linux/spinlock.h>
#include <linux/types.h>
#include <net/mac80211.h>

#include "fw.h"
#include "phy.h"
#include "regs.h"
#include "srom.h"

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
 * @objmem_lock: protects the object memory port of the 802.11 core, which has
 *	one address register for all users
 * @tsf_clk_frac: TSF clock divider that matches the PLL frequency
 * @mac_up: the 802.11 core has a clock and its registers can be accessed
 * @mac_caps: capabilities register of the 802.11 core
 * @hostf: host flags for the microcode
 * @phy_type: type of the PHY
 * @phy_rev: revision of the PHY
 * @radio_id: type of the radio
 * @radio_rev: revision of the radio
 * @tx_chains: transmit chains in use, one bit each
 * @rx_chains: receive chains in use, one bit each
 * @phy: state of the PHY and the radio
 * @ucode_rev: revision of the running microcode
 * @ucode_patch: patch level of the running microcode
 * @debugfs: debugfs directory of the device
 *
 * bcm4360_attach(), bcm4360_power_up() and bcm4360_power_down() may sleep, and
 * their callers must make sure that only one of them runs at a time. Together
 * they are the only code that moves the register window of the PCI host to
 * another core, which they do only while @mac_up is false.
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

	spinlock_t objmem_lock;	/* D11_OBJ_ADDR and D11_OBJ_DATA */

	u32 tsf_clk_frac;
	bool mac_up;
	u32 mac_caps;
	u16 hostf[BCM4360_NUM_HOSTF];

	u8 phy_type;
	u8 phy_rev;
	u16 radio_id;
	u8 radio_rev;
	u8 tx_chains;
	u8 rx_chains;
	struct bcm4360_phy phy;

	u16 ucode_rev;
	u16 ucode_patch;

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

/* dma.c */
int bcm4360_dma_stop(struct bcm4360 *bcm);

/* mac.c */
int bcm4360_attach(struct bcm4360 *bcm);
int bcm4360_power_up(struct bcm4360 *bcm);
int bcm4360_power_down(struct bcm4360 *bcm);

/* objmem.c */
u16 bcm4360_shm_read(struct bcm4360 *bcm, u16 offset);
void bcm4360_shm_write(struct bcm4360 *bcm, u16 offset, u16 value);
void bcm4360_hostf_write(struct bcm4360 *bcm);
void bcm4360_hostf_update(struct bcm4360 *bcm, enum bcm4360_hostf word,
			  u16 clear, u16 set);
u32 bcm4360_scr_read(struct bcm4360 *bcm, u16 index);
void bcm4360_scr_write(struct bcm4360 *bcm, u16 index, u32 value);
void bcm4360_amt_clear(struct bcm4360 *bcm);
void bcm4360_ucode_write(struct bcm4360 *bcm);
void bcm4360_initvals_write(struct bcm4360 *bcm,
			    const struct bcm4360_initvals *table);

#endif /* BCM4360_H */
