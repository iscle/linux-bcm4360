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
#include <linux/seq_file.h>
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

static int rx_results_show(struct seq_file *file, void *data)
{
	static const char * const names[BCM4360_NUM_RX_RESULTS] = {
		[BCM4360_RX_OK] = "accepted",
		[BCM4360_RX_LENGTH] = "wrong length",
		[BCM4360_RX_OVERSIZE] = "too large",
		[BCM4360_RX_PHY] = "PHY error",
		[BCM4360_RX_RATE] = "wrong rate",
		[BCM4360_RX_CHANNEL] = "wrong channel",
		[BCM4360_RX_AMSDU] = "incomplete A-MSDU",
		[BCM4360_RX_NO_MEMORY] = "no memory",
	};
	const struct bcm4360 *bcm = file->private;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(names); i++)
		seq_printf(file, "%s: %lu\n", names[i],
			   READ_ONCE(bcm->rx_results[i]));

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rx_results);

static int mac_counters_show(struct seq_file *file, void *data)
{
	static const struct {
		u16 offset;
		const char *name;
	} counters[] = {
		{ D11_SHM_RX_START, "receptions started" },
		{ D11_SHM_RX_NO_FRAME, "carrier sense without a frame" },
		{ D11_SHM_RX_NOT_PRIMARY, "receptions outside of the primary channel" },
		{ D11_SHM_RX_BAD_PLCP, "received with a bad PLCP" },
		{ D11_SHM_RX_BAD_HEADER, "received with a bad MAC header" },
		{ D11_SHM_RX_BAD_FCS, "received with a bad FCS" },
		{ D11_SHM_RX_TOO_SHORT, "received, too short" },
		{ D11_SHM_RX_TOO_LONG, "received, too long" },
		{ D11_SHM_RX_BEACON_OTHER, "beacons of other BSSs" },
		{ D11_SHM_RX_BEACON_OWN, "beacons of the own BSS" },
		{ D11_SHM_RX_DATA, "data for this station" },
		{ D11_SHM_RX_DATA_OTHER, "good data for other stations" },
		{ D11_SHM_RX_MGMT_OTHER, "management for other stations" },
		{ D11_SHM_RX_MGMT_GROUP, "management for groups" },
		{ D11_SHM_TX_FRAMES, "sent, all except A-MPDUs" },
		{ D11_SHM_TX_AMPDUS, "sent A-MPDUs" },
		{ D11_SHM_TX_RTS, "sent RTS" },
		{ D11_SHM_TX_CTS, "sent CTS" },
		{ D11_SHM_TX_ACK, "sent ACK" },
		{ D11_SHM_TX_BLOCK_ACK, "sent block ACK" },
		{ D11_SHM_TX_NULL, "sent null frames" },
		{ D11_SHM_TX_BEACON, "sent beacons" },
		{ D11_SHM_TX_ERROR, "transmit errors" },
		{ D11_SHM_TX_PHY_ERROR, "transmit errors of the PHY" },
	};
	struct bcm4360 *bcm = file->private;
	unsigned int i;
	u16 mark;

	guard(wiphy)(bcm->hw->wiphy);
	if (!bcm->mac_up)
		return -ENETDOWN;

	for (i = 0; i < ARRAY_SIZE(counters); i++)
		seq_printf(file, "%s: %u\n", counters[i].name,
			   bcm4360_shm_read(bcm, counters[i].offset));
	mark = bcm4360_shm_read(bcm, D11_SHM_PHY_PARAM_184);
	seq_printf(file, "input attenuated after a high level: %s (0x%04x)\n",
		   mark == D11_PHY_PARAM_184_LIMITED ? "yes" : "no", mark);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mac_counters);

/* Shows how far reception gets: to the engine, to the MAC or to the host */
static int rx_engine_show(struct seq_file *file, void *data)
{
	static const struct {
		u16 reg;
		const char *name;
	} regs[] = {
		{ D11_DMA_RX0 + D11_DMA_CTL, "receive engine control" },
		{ D11_DMA_RX0 + D11_DMA_PTR, "receive engine pointer" },
		{ D11_DMA_RX0 + D11_DMA_STATUS0, "receive engine status" },
		{ D11_IRQ_STATUS, "interrupt status" },
		{ D11_IRQ_MASK, "interrupt mask" },
	};
	struct bcm4360 *bcm = file->private;
	unsigned int i;

	guard(wiphy)(bcm->hw->wiphy);
	if (!bcm->mac_up)
		return -ENETDOWN;

	for (i = 0; i < ARRAY_SIZE(regs); i++)
		seq_printf(file, "%s: 0x%08x\n", regs[i].name,
			   bcma_read32(bcm->core, regs[i].reg));
	seq_printf(file, "interrupts handled: %lu\n",
		   READ_ONCE(bcm->num_irqs));
	seq_printf(file, "interrupts for reception: %lu\n",
		   READ_ONCE(bcm->num_rx_irqs));

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(rx_engine);

static int tx_engines_show(struct seq_file *file, void *data)
{
	struct bcm4360 *bcm = file->private;
	unsigned int i;
	u16 engine;

	guard(wiphy)(bcm->hw->wiphy);
	if (!bcm->mac_up)
		return -ENETDOWN;

	for (i = 0; i < D11_NUM_TX_FIFOS; i++) {
		engine = D11_DMA_TX(i);
		seq_printf(file,
			   "transmit engine %u: control 0x%08x, pointer 0x%08x, status 0x%08x 0x%08x, address 0x%08x%08x\n",
			   i, bcma_read32(bcm->core, engine + D11_DMA_CTL),
			   bcma_read32(bcm->core, engine + D11_DMA_PTR),
			   bcma_read32(bcm->core, engine + D11_DMA_STATUS0),
			   bcma_read32(bcm->core, engine + D11_DMA_STATUS1),
			   bcma_read32(bcm->core, engine + D11_DMA_ADDR_HIGH),
			   bcma_read32(bcm->core, engine + D11_DMA_ADDR_LOW));
	}

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(tx_engines);

static int phy_show(struct seq_file *file, void *data)
{
	struct bcm4360 *bcm = file->private;

	guard(wiphy)(bcm->hw->wiphy);
	bcm4360_phy_show_report(bcm, file);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(phy);

static int phy_registers_show(struct seq_file *file, void *data)
{
	struct bcm4360 *bcm = file->private;

	guard(wiphy)(bcm->hw->wiphy);
	if (!bcm->mac_up)
		return -ENETDOWN;

	return bcm4360_phy_show_registers(bcm, file);
}
DEFINE_SHOW_ATTRIBUTE(phy_registers);

static int transmit_show(struct seq_file *file, void *data)
{
	struct bcm4360 *bcm = file->private;

	guard(wiphy)(bcm->hw->wiphy);
	if (!bcm->mac_up)
		return -ENETDOWN;
	bcm4360_txguard_show(bcm, file);

	return 0;
}
DEFINE_SHOW_ATTRIBUTE(transmit);

static void bcm4360_debugfs_init(struct bcm4360 *bcm)
{
	bcm->debugfs = debugfs_create_dir(dev_name(bcm->dev),
					  bcm4360_debugfs_root);
	debugfs_create_blob("srom", 0400, bcm->debugfs, &bcm->srom_blob);
	debugfs_create_file("rx_results", 0400, bcm->debugfs, bcm,
			    &rx_results_fops);
	debugfs_create_file("mac_counters", 0400, bcm->debugfs, bcm,
			    &mac_counters_fops);
	debugfs_create_file("rx_engine", 0400, bcm->debugfs, bcm,
			    &rx_engine_fops);
	debugfs_create_file("tx_engines", 0400, bcm->debugfs, bcm,
			    &tx_engines_fops);
	debugfs_create_file("phy", 0400, bcm->debugfs, bcm, &phy_fops);
	debugfs_create_file("phy_registers", 0400, bcm->debugfs, bcm,
			    &phy_registers_fops);
	debugfs_create_file("transmit", 0400, bcm->debugfs, bcm,
			    &transmit_fops);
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
