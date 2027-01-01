// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Driver registration
 */

#include <linux/bcma/bcma.h>
#include <linux/debugfs.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/sprintf.h>

#include "bcm4360.h"

#define BCM4360_CHIP_REV	3
#define BCM4360_CORE_REV	42
#define BCM4360_PCIE2_REV	1

static struct dentry *bcm4360_debugfs_root;

static int bcm4360_check_chip(struct bcma_device *core)
{
	const struct bcma_bus *bus = core->bus;

	if (bus->hosttype != BCMA_HOSTTYPE_PCI || !bus->drv_cc.core ||
	    !bus->drv_cc.pmu.core || !bus->drv_pcie2.core) {
		dev_err(&core->dev, "not a PCIe card with a PMU\n");
		return -ENODEV;
	}

	if (bus->chipinfo.id != BCMA_CHIP_ID_BCM4360 ||
	    bus->chipinfo.rev != BCM4360_CHIP_REV ||
	    bus->drv_pcie2.core->id.rev != BCM4360_PCIE2_REV) {
		dev_err(&core->dev,
			"chip 0x%04x rev %u with PCIe core rev %u is not supported\n",
			bus->chipinfo.id, bus->chipinfo.rev,
			bus->drv_pcie2.core->id.rev);
		return -ENODEV;
	}

	return 0;
}

static void bcm4360_report(struct bcm4360 *bcm, bool radio_off)
{
	const struct bcma_chipinfo *chip = &bcm->core->bus->chipinfo;
	const struct bcm4360_board *board = &bcm->board;
	char ucode[sizeof("65535.65535")] = "not started";

	if (!radio_off)
		snprintf(ucode, sizeof(ucode), "%u.%u", bcm->ucode_rev,
			 bcm->ucode_patch);

	dev_info(bcm->dev,
		 "BCM%X rev %u, 802.11 core rev %u, microcode %s, board data rev %u in %s, board type 0x%04x, TX chains 0x%x, RX chains 0x%x, PHY type %u rev %u, radio 0x%04x rev %u\n",
		 chip->id, chip->rev, bcm->core->id.rev, ucode,
		 board->revision,
		 bcm->board_source == BCM4360_BOARD_SROM ? "SROM" : "OTP",
		 board->board_type, bcm->tx_chains, bcm->rx_chains,
		 bcm->phy_type, bcm->phy_rev, bcm->radio_id, bcm->radio_rev);

	if (radio_off)
		dev_info(bcm->dev, "the radio is disabled by a switch\n");
	if (!bcm4360_board_has_fem_data(board))
		dev_warn(bcm->dev,
			 "the board data do not describe the front-end, transmission is not possible\n");
}

static void bcm4360_debugfs_init(struct bcm4360 *bcm)
{
	bcm->debugfs = debugfs_create_dir(dev_name(bcm->dev),
					  bcm4360_debugfs_root);
	debugfs_create_blob("srom", 0400, bcm->debugfs, &bcm->srom_blob);
}

static int bcm4360_probe(struct bcma_device *core)
{
	struct device *dev = &core->dev;
	struct bcm4360 *bcm;
	bool radio_off;
	int err;

	err = bcm4360_check_chip(core);
	if (err)
		return err;

	bcm = bcm4360_alloc(dev);
	if (!bcm)
		return -ENOMEM;

	bcm->core = core;
	bcm->cc = &core->bus->drv_cc;
	bcm->pcie = &core->bus->drv_pcie2;
	bcm->pdev = core->bus->host_pci;
	bcma_set_drvdata(core, bcm);

	err = bcm4360_dma_alloc(bcm);
	if (err)
		goto err_free;

	err = bcm4360_fw_request(dev, core->id.rev, &bcm->fw);
	if (err)
		goto err_free;

	err = bcm4360_attach(bcm);
	if (err)
		goto err_release;
	bcm4360_rx_init(&bcm->rx);

	/*
	 * The switch can be changed at any time, so that it must not keep the
	 * device from being probed.
	 */
	err = bcm4360_power_up(bcm, NL80211_BAND_2GHZ);
	radio_off = err == -ERFKILL;
	if (err && !radio_off)
		goto err_release;

	/* Everything is known now; the core is not needed until it is used */
	err = bcm4360_power_down(bcm);
	if (err)
		goto err_release;

	bcm4360_report(bcm, radio_off);

	err = bcm4360_register(bcm);
	if (err)
		goto err_release;
	bcm4360_debugfs_init(bcm);

	return 0;

err_release:
	if (err == -ENODEV)
		dev_err(dev, "the device does not respond\n");
	bcm4360_fw_release(&bcm->fw);
err_free:
	bcm4360_free(bcm);

	return err;
}

static void bcm4360_remove(struct bcma_device *core)
{
	struct bcm4360 *bcm = bcma_get_drvdata(core);

	debugfs_remove_recursive(bcm->debugfs);
	bcm4360_unregister(bcm);
	bcm4360_fw_release(&bcm->fw);
	bcm4360_free(bcm);
}

/*
 * mac80211 stops the device before the bus is suspended, and starts it again
 * after the bus has been resumed.
 */
static int bcm4360_bus_resume(struct bcma_device *core)
{
	struct bcm4360 *bcm = bcma_get_drvdata(core);
	int err;

	err = bcm4360_resume(bcm);
	if (err == -ENODEV)
		dev_err(bcm->dev, "the device does not respond\n");

	return err;
}

static const struct bcma_device_id bcm4360_ids[] = {
	BCMA_CORE(BCMA_MANUF_BCM, BCMA_CORE_80211, BCM4360_CORE_REV,
		  BCMA_ANY_CLASS),
	{ }
};

static struct bcma_driver bcm4360_driver = {
	.name = KBUILD_MODNAME,
	.id_table = bcm4360_ids,
	.probe = bcm4360_probe,
	.remove = bcm4360_remove,
	.resume = pm_ptr(bcm4360_bus_resume),
	/* Loading the microcode and starting the clocks takes a while */
	.drv.probe_type = PROBE_PREFER_ASYNCHRONOUS,
};

static int __init bcm4360_init(void)
{
	int err;

	bcm4360_debugfs_root = debugfs_create_dir(KBUILD_MODNAME, NULL);

	err = bcma_driver_register(&bcm4360_driver);
	if (err)
		debugfs_remove_recursive(bcm4360_debugfs_root);

	return err;
}
module_init(bcm4360_init);

static void __exit bcm4360_exit(void)
{
	bcma_driver_unregister(&bcm4360_driver);
	debugfs_remove_recursive(bcm4360_debugfs_root);
}
module_exit(bcm4360_exit);

MODULE_DESCRIPTION("Broadcom BCM4360 802.11ac wireless driver");
MODULE_LICENSE("GPL");
