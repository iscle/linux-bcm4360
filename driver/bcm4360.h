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
#include <linux/types.h>

#include "regs.h"
#include "srom.h"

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
 * @dev: device for messages and resources
 * @core: 802.11 core
 * @cc: ChipCommon core, which includes the PMU
 * @pcie: PCIe Gen2 core
 * @pdev: PCI device of the chip
 * @srom: board data image, as stored
 * @srom_blob: the same for debugfs
 * @board_source: where @srom was read from
 * @board: decoded board data
 * @tsf_clk_frac: TSF clock divider that matches the PLL frequency
 */
struct bcm4360 {
	struct device *dev;
	struct bcma_device *core;
	struct bcma_drv_cc *cc;
	struct bcma_drv_pcie2 *pcie;
	struct pci_dev *pdev;

	__le16 srom[BCM4360_SROM_MAX_WORDS];
	struct debugfs_blob_wrapper srom_blob;
	enum bcm4360_board_source board_source;
	struct bcm4360_board board;

	u32 tsf_clk_frac;
};

/* board.c */
int bcm4360_board_read(struct bcm4360 *bcm);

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

#endif /* BCM4360_H */
