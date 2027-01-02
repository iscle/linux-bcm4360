// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Interface to mac80211
 *
 * The mutex of the wiphy protects the state of the device. mac80211 holds it
 * when it calls the driver, and work items of the wiphy have it as well.
 */

#include <linux/array_size.h>
#include <linux/etherdevice.h>
#include <linux/jiffies.h>
#include <linux/rtnetlink.h>
#include <linux/string.h>
#include <net/mac80211.h>

#include "bcm4360.h"
#include "chan.h"
#include "phy.h"

/*
 * Time between two looks at the DMA errors, the transmit counters and the
 * conditions for transmission
 */
#define WATCHDOG_INTERVAL		HZ

/* Give up if there are more restarts than this within a period */
static const unsigned int restart_limit[BCM4360_NUM_LIMITS] = {
	[BCM4360_LIMIT_FATAL] = 5,
	/* This can also happen because the host is slow for a moment */
	[BCM4360_LIMIT_OVERFLOW] = 30,
	[BCM4360_LIMIT_OVERSIZE] = 5,
};

#define RESTART_PERIOD			(60 * HZ)

#define FILTER_FLAGS			(FIF_OTHER_BSS | FIF_CONTROL | \
					 FIF_PSPOLL | FIF_FCSFAIL | \
					 FIF_BCN_PRBRESP_PROMISC)

static int core_start(struct bcm4360 *bcm)
{
	int err;

	err = bcm4360_power_up(bcm, bcm->chandef.chan->band);
	if (err)
		return err;

	err = bcm4360_start_rx(bcm, &bcm->chandef, bcm->filter);
	if (err) {
		bcm4360_power_down(bcm);
		return bcm4360_is_present(bcm) ? err : -ENODEV;
	}

	wiphy_delayed_work_queue(bcm->hw->wiphy, &bcm->watchdog_work,
				 WATCHDOG_INTERVAL);

	return 0;
}

static void core_stop(struct bcm4360 *bcm)
{
	bcm4360_power_down(bcm);
	wiphy_delayed_work_cancel(bcm->hw->wiphy, &bcm->watchdog_work);
	wiphy_work_cancel(bcm->hw->wiphy, &bcm->restart_work);
	wiphy_work_cancel(bcm->hw->wiphy, &bcm->rfkill_work);
}

static void core_set_radio_off(struct bcm4360 *bcm, bool off)
{
	bcm->radio_off = off;
	/* If the radio is off, cfg80211 closes the interfaces */
	wiphy_rfkill_set_hw_state(bcm->hw->wiphy, off);
}

/* The device cannot be used any more. Close its interfaces, so that it shows */
static void core_give_up(struct bcm4360 *bcm, int err)
{
	if (err == -ERFKILL) {
		core_set_radio_off(bcm, true);
		return;
	}

	if (err == -ENODEV)
		dev_err(bcm->dev, "the device does not respond\n");
	else
		dev_err(bcm->dev, "the device is stopped\n");
	/* Needs the RTNL, which must be taken before the mutex of the wiphy */
	schedule_work(&bcm->close_work);
}

static void core_close_work(struct work_struct *work)
{
	struct bcm4360 *bcm = container_of(work, struct bcm4360, close_work);

	rtnl_lock();
	cfg80211_shutdown_all_interfaces(bcm->hw->wiphy);
	rtnl_unlock();
}

static bool core_may_restart(struct bcm4360 *bcm, enum bcm4360_limit limit)
{
	struct bcm4360_restarts *restarts = &bcm->restarts[limit];

	if (READ_ONCE(bcm->has_transmitted))
		return false;

	if (!restarts->num ||
	    time_after(jiffies, restarts->period + RESTART_PERIOD)) {
		restarts->period = jiffies;
		restarts->num = 0;
	}

	return restarts->num++ < restart_limit[limit];
}

/* Stop the device and start it again, after something has failed */
static void core_recover(struct bcm4360 *bcm)
{
	enum bcm4360_limit limit = bcm->fail_limit;
	int err;

	if (bcm->mac_up && bcm->fail_reason && bcm4360_is_present(bcm))
		dev_err(bcm->dev,
			"%s: microcode state 0x%08x, error 0x%04x, position 0x%04x\n",
			bcm->fail_reason,
			bcma_read32(bcm->core, D11_UCODE_DEBUG),
			bcm4360_shm_read(bcm, D11_SHM_UCODE_ERROR),
			bcma_read16(bcm->core, D11_UCODE_PC));
	bcm->fail_reason = NULL;
	bcm->fail_limit = BCM4360_LIMIT_FATAL;

	core_stop(bcm);
	do {
		if (!bcm4360_is_present(bcm))
			err = -ENODEV;
		else if (!core_may_restart(bcm, limit))
			err = -ECANCELED;
		else
			err = core_start(bcm);
		if (!err)
			return;
		/* Another attempt is because of the start that failed */
		limit = BCM4360_LIMIT_FATAL;
	} while (err != -ENODEV && err != -ERFKILL && err != -ECANCELED);

	core_give_up(bcm, err);
}

static void core_restart_work(struct wiphy *wiphy, struct wiphy_work *work)
{
	struct bcm4360 *bcm = container_of(work, struct bcm4360, restart_work);

	if (bcm->mac_up)
		core_recover(bcm);
}

/* Not transmitting did not help. Turn the card off. */
static void core_overheated(struct bcm4360 *bcm)
{
	dev_crit(bcm->dev,
		 "the chip stays too hot, or its temperature is not known, %d degrees C\n",
		 bcm->tx.temp.celsius);
	core_stop(bcm);
	core_give_up(bcm, -EIO);
}

static void core_watchdog_work(struct wiphy *wiphy, struct wiphy_work *work)
{
	struct bcm4360 *bcm = container_of(work, struct bcm4360,
					   watchdog_work.work);
	u32 errors;

	if (!bcm->mac_up)
		return;

	/* First, because errors must not keep the card running */
	if (bcm4360_heat_is_lasting(&bcm->tx.heat, jiffies)) {
		core_overheated(bcm);
		return;
	}

	errors = bcm4360_dma_errors(bcm);
	if (errors == U32_MAX)
		bcm4360_fail(bcm, NULL);
	else if (errors == D11_DMA_IRQ_RX_OVERFLOW)
		bcm4360_fail_limited(bcm, BCM4360_LIMIT_OVERFLOW,
				     "overflow of the receive FIFO");
	else if (errors)
		bcm4360_fail(bcm, "DMA error");
	else if (bcm4360_rxonly_check_counters(bcm))
		bcm4360_fail(bcm, NULL);
	else if (bcm4360_mac_check_tx(bcm, &bcm->chandef))
		core_recover(bcm);
	else
		wiphy_delayed_work_queue(wiphy, &bcm->watchdog_work,
					 WATCHDOG_INTERVAL);
}

static void core_rfkill_work(struct wiphy *wiphy, struct wiphy_work *work)
{
	struct bcm4360 *bcm = container_of(work, struct bcm4360, rfkill_work);
	u32 val;

	if (!bcm->mac_up)
		return;

	val = bcma_read32(bcm->core, D11_PHY_DEBUG);
	if (val != U32_MAX)
		core_set_radio_off(bcm, val & D11_PHY_DEBUG_RADIO_OFF);
}

/* The rules for a network without WMM, until mac80211 sets others */
static void core_reset_edcf(struct bcm4360 *bcm)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(bcm->edcf); i++)
		bcm->edcf[i] = (struct ieee80211_tx_queue_params) {
			.aifs = 2,
			.cw_min = 15,
			.cw_max = 1023,
		};
}

static int bcm4360_op_start(struct ieee80211_hw *hw)
{
	struct bcm4360 *bcm = hw->priv;
	int err;

	if (READ_ONCE(bcm->has_transmitted)) {
		dev_err(bcm->dev,
			"not started, because the MAC has sent something before; it can be used again after the driver was unbound and bound\n");
		return -EIO;
	}

	memset(bcm->restarts, 0, sizeof(bcm->restarts));
	bcm->chandef = hw->conf.chandef;
	core_reset_edcf(bcm);
	err = core_start(bcm);
	if (err == -ERFKILL)
		core_set_radio_off(bcm, true);
	else if (err == -ENODEV)
		dev_err(bcm->dev, "the device does not respond\n");
	/* The interface stays closed, and bcm4360_op_stop() is not called */
	if (err)
		bcm->tx.heat.timed = false;

	return err;
}

static void bcm4360_op_stop(struct ieee80211_hw *hw, bool suspend)
{
	struct bcm4360 *bcm = hw->priv;

	core_stop(bcm);
	/* A suspended system has not stopped the interface */
	if (!suspend)
		bcm->tx.heat.timed = false;
}

static int bcm4360_op_add_interface(struct ieee80211_hw *hw,
				    struct ieee80211_vif *vif)
{
	return vif->type == NL80211_IFTYPE_STATION ? 0 : -EOPNOTSUPP;
}

static void bcm4360_op_remove_interface(struct ieee80211_hw *hw,
					struct ieee80211_vif *vif)
{
}

static int bcm4360_op_config(struct ieee80211_hw *hw, int radio_idx,
			     u32 changed)
{
	const struct cfg80211_chan_def *chandef = &hw->conf.chandef;
	struct bcm4360 *bcm = hw->priv;

	/*
	 * An error must not be returned for this, because mac80211 does not
	 * expect one. So leave it to the work.
	 */
	if ((changed & IEEE80211_CONF_CHANGE_POWER) && bcm->mac_up)
		wiphy_delayed_work_queue(hw->wiphy, &bcm->watchdog_work, 0);

	if (!(changed & IEEE80211_CONF_CHANGE_CHANNEL) ||
	    cfg80211_chandef_identical(&bcm->chandef, chandef))
		return 0;
	if (!bcm4360_phy_channel_supported(chandef))
		return -EINVAL;
	if (!bcm->mac_up)
		return -EIO;

	bcm->chandef = *chandef;
	if (!bcm4360_mac_set_channel(bcm, chandef))
		return 0;

	/* The error has been reported. A restart sets the new channel. */
	core_recover(bcm);

	return bcm->mac_up ? 0 : -EIO;
}

static void bcm4360_op_configure_filter(struct ieee80211_hw *hw,
					unsigned int changed_flags,
					unsigned int *total_flags,
					u64 multicast)
{
	struct bcm4360 *bcm = hw->priv;
	u32 filter = 0;

	*total_flags &= FILTER_FLAGS;
	if (*total_flags & FIF_OTHER_BSS)
		filter |= D11_MACCTL_PROMISC;
	if (*total_flags & (FIF_CONTROL | FIF_PSPOLL))
		filter |= D11_MACCTL_KEEP_CTL;
	if (*total_flags & FIF_FCSFAIL)
		filter |= D11_MACCTL_KEEP_BAD;
	if (*total_flags & FIF_BCN_PRBRESP_PROMISC)
		filter |= D11_MACCTL_BEACPROMISC;

	if (filter == bcm->filter)
		return;
	bcm->filter = filter;
	if (bcm->mac_up && bcm4360_mac_set_filter(bcm, filter))
		core_recover(bcm);
}

static int bcm4360_op_conf_tx(struct ieee80211_hw *hw,
			      struct ieee80211_vif *vif, unsigned int link_id,
			      u16 ac,
			      const struct ieee80211_tx_queue_params *params)
{
	struct bcm4360 *bcm = hw->priv;
	struct ieee80211_tx_queue_params *edcf = &bcm->edcf[ac];
	bool same = params->txop == edcf->txop && params->aifs == edcf->aifs &&
		    params->cw_min == edcf->cw_min &&
		    params->cw_max == edcf->cw_max;

	*edcf = *params;
	if (same || !bcm->mac_up || !bcm4360_mac_set_edcf(bcm, ac))
		return 0;

	/* The error has been reported. A restart sets the new parameters. */
	core_recover(bcm);

	return bcm->mac_up ? 0 : -EIO;
}

static void bcm4360_op_rfkill_poll(struct ieee80211_hw *hw)
{
	struct bcm4360 *bcm = hw->priv;

	/* A running device has an interrupt for this */
	if (!bcm->mac_up && bcm->radio_off)
		core_set_radio_off(bcm, bcm4360_radio_is_off(bcm));
}

static const struct ieee80211_ops bcm4360_ops = {
	.tx = bcm4360_rxonly_tx,
	.wake_tx_queue = ieee80211_handle_wake_tx_queue,
	.start = bcm4360_op_start,
	.stop = bcm4360_op_stop,
	.add_interface = bcm4360_op_add_interface,
	.remove_interface = bcm4360_op_remove_interface,
	.config = bcm4360_op_config,
	.configure_filter = bcm4360_op_configure_filter,
	.conf_tx = bcm4360_op_conf_tx,
	.rfkill_poll = bcm4360_op_rfkill_poll,
	.add_chanctx = ieee80211_emulate_add_chanctx,
	.remove_chanctx = ieee80211_emulate_remove_chanctx,
	.change_chanctx = ieee80211_emulate_change_chanctx,
	.switch_vif_chanctx = ieee80211_emulate_switch_vif_chanctx,
};

/**
 * bcm4360_alloc() - allocate a device
 * @dev: the device of the 802.11 core
 *
 * Return: the device, or NULL if there is no memory.
 */
struct bcm4360 *bcm4360_alloc(struct device *dev)
{
	struct ieee80211_hw *hw;
	struct bcm4360 *bcm;

	hw = ieee80211_alloc_hw(sizeof(*bcm), &bcm4360_ops);
	if (!hw)
		return NULL;
	SET_IEEE80211_DEV(hw, dev);

	bcm = hw->priv;
	bcm->hw = hw;
	bcm->dev = dev;
	spin_lock_init(&bcm->objmem_lock);
	spin_lock_init(&bcm->irq_lock);
	wiphy_work_init(&bcm->restart_work, core_restart_work);
	wiphy_work_init(&bcm->rfkill_work, core_rfkill_work);
	wiphy_delayed_work_init(&bcm->watchdog_work, core_watchdog_work);
	INIT_WORK(&bcm->close_work, core_close_work);

	return bcm;
}

/**
 * bcm4360_free() - free a device
 * @bcm: the device
 */
void bcm4360_free(struct bcm4360 *bcm)
{
	ieee80211_free_hw(bcm->hw);
}

/**
 * bcm4360_register() - register a device with mac80211
 * @bcm: the device, after bcm4360_attach()
 *
 * Return: 0 or a negative error code, which has been reported.
 */
int bcm4360_register(struct bcm4360 *bcm)
{
	struct ieee80211_hw *hw = bcm->hw;
	int err;

	if (!is_valid_ether_addr(bcm->board.il0mac)) {
		dev_err(bcm->dev, "no valid MAC address in the board data\n");
		return -EINVAL;
	}
	SET_IEEE80211_PERM_ADDR(hw, bcm->board.il0mac);

	err = bcm4360_chan_init(bcm);
	if (err)
		return err;
	bcm4360_rxonly_init_hw(hw);

	hw->wiphy->interface_modes = BIT(NL80211_IFTYPE_STATION);
	hw->queues = IEEE80211_NUM_ACS;
	ieee80211_hw_set(hw, SIGNAL_DBM);

	err = bcm4360_irq_init(bcm);
	if (err)
		return err;

	err = ieee80211_register_hw(hw);
	if (err) {
		dev_err(bcm->dev, "cannot register with mac80211: %d\n", err);
		bcm4360_irq_exit(bcm);
		return err;
	}
	wiphy_rfkill_start_polling(hw->wiphy);

	return 0;
}

/**
 * bcm4360_unregister() - remove a device from mac80211
 * @bcm: the device, after bcm4360_register()
 */
void bcm4360_unregister(struct bcm4360 *bcm)
{
	/* Closes the interfaces, which stops the device */
	ieee80211_unregister_hw(bcm->hw);
	cancel_work_sync(&bcm->close_work);
	bcm4360_irq_exit(bcm);
}
