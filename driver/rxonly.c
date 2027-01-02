// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Limitation to reception
 *
 * The driver does not control the transmit power yet, so the card must not
 * send anything, not even an answer that the MAC makes without the driver.
 * Everything that makes sure of this is in this file. It is not needed any more
 * once the driver can transmit.
 *
 * The MAC sends frames from these sources:
 * - The transmit FIFOs. Their DMA engines are suspended, and nothing is ever put
 *   into their rings.
 * - ACK, CTS and block ACK. They answer frames to an address in the address
 *   match table, which stays empty, or to a group if a host flag allows that.
 * - Beacons and probe responses. They need access point or IBSS mode, or a host
 *   flag.
 * - Frames for Bluetooth coexistence, which a host flag enables, and a CTS or
 *   test frames that a word in the shared memory asks for.
 * The microcode can also start a sequence of the PHY to measure a distance, but
 * only after a command in the shared memory, which the driver never gives.
 * All of this is checked each time before the MAC is enabled. The power loop
 * and the front-end, which a transmission would need, are off then. If all
 * conditions of txguard.c are met, they are turned on for a moment to see if
 * they work.
 *
 * The microcode counts what it sends. If a counter changes, or if anything else
 * shows that a frame has been sent, the device is stopped for good.
 */

#include <net/mac80211.h>

#include "bcm4360.h"
#include "tx.h"

/* More than one only tells more about what has gone wrong */
#define MAX_TX_STATUS		8

/**
 * bcm4360_rxonly_init_hw() - tell cfg80211 and mac80211 not to transmit
 * @hw: the device, with its bands
 *
 * With this flag on a channel, scans are passive there. Neither a beacon that
 * is received nor a change of the regulatory domain removes it.
 */
void bcm4360_rxonly_init_hw(struct ieee80211_hw *hw)
{
	struct ieee80211_supported_band *sband;
	enum nl80211_band band;
	unsigned int i;

	hw->wiphy->regulatory_flags |= REGULATORY_DISABLE_BEACON_HINTS;

	for (band = 0; band < NUM_NL80211_BANDS; band++) {
		sband = hw->wiphy->bands[band];
		if (!sband)
			continue;
		for (i = 0; i < sband->n_channels; i++)
			sband->channels[i].flags |= IEEE80211_CHAN_NO_IR;
	}
}

/**
 * bcm4360_rxonly_tx() - drop a frame that mac80211 wants to send
 * @hw: the device
 * @control: not used
 * @skb: the frame
 */
void bcm4360_rxonly_tx(struct ieee80211_hw *hw,
		       struct ieee80211_tx_control *control,
		       struct sk_buff *skb)
{
	ieee80211_free_txskb(hw, skb);
}

/**
 * struct rxonly_counters - counters of the microcode for transmissions
 * @frames: everything except A-MPDUs
 * @ampdus: A-MPDUs
 * @errors: errors of the PHY or while a frame was read from the memory
 * @phy_errors: errors of the PHY
 *
 * All of them are 0 after the start of the microcode.
 */
struct rxonly_counters {
	u16 frames;
	u16 ampdus;
	u16 errors;
	u16 phy_errors;
};

/* Returns the number of transmissions, or -ENODEV */
static int rxonly_count(struct bcm4360 *bcm, struct rxonly_counters *val)
{
	val->frames = bcm4360_shm_read(bcm, D11_SHM_TX_FRAMES);
	val->ampdus = bcm4360_shm_read(bcm, D11_SHM_TX_AMPDUS);
	val->errors = bcm4360_shm_read(bcm, D11_SHM_TX_ERROR);
	val->phy_errors = bcm4360_shm_read(bcm, D11_SHM_TX_PHY_ERROR);
	/* The counters of a device that is gone are not evidence */
	if (bcma_read32(bcm->core, D11_MACCTL) == U32_MAX)
		return -ENODEV;

	return val->frames + val->ampdus;
}

/**
 * bcm4360_rxonly_init_counters() - start to watch the transmit counters
 * @bcm: the device; the microcode has been started and the MAC set up, but
 *	neither the PHY nor the MAC has been enabled
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. It is an error if a counter is not 0. If it is one of transmissions,
 * the MAC may have sent something already, so that the device cannot be started
 * again until the driver is bound anew.
 */
int bcm4360_rxonly_init_counters(struct bcm4360 *bcm)
{
	struct rxonly_counters val;
	int num = rxonly_count(bcm, &val);

	if (num < 0)
		return num;
	if (num)
		WRITE_ONCE(bcm->has_transmitted, true);
	if (num || val.errors || val.phy_errors)
		return bcm4360_error(bcm, -EIO,
				     "the transmit counters do not start at 0 but at %u, %u, %u and %u",
				     val.frames, val.ampdus, val.errors,
				     val.phy_errors);
	bcm->tx_counters_valid = true;

	return 0;
}

/**
 * bcm4360_rxonly_check_counters() - check that the MAC has not sent anything
 * @bcm: the device; the 802.11 core must be up
 *
 * After a transmission, the device cannot be started again until the driver is
 * bound anew. The caller has to stop it.
 *
 * Return: 0, -EIO if the MAC has sent something, which has been reported, or
 * -ENODEV.
 */
int bcm4360_rxonly_check_counters(struct bcm4360 *bcm)
{
	struct rxonly_counters val;
	int num;

	if (!bcm->tx_counters_valid)
		return 0;

	num = rxonly_count(bcm, &val);
	if (num <= 0)
		return num;

	WRITE_ONCE(bcm->has_transmitted, true);
	/* Report it only once. Nothing can use the device any more. */
	bcm->tx_counters_valid = false;
	dev_err(bcm->dev,
		"the MAC has sent %u frames and %u A-MPDUs; total: RTS %u, CTS %u, ACK %u, block ACK %u, null %u, beacon %u\n",
		val.frames, val.ampdus,
		bcm4360_shm_read(bcm, D11_SHM_TX_RTS),
		bcm4360_shm_read(bcm, D11_SHM_TX_CTS),
		bcm4360_shm_read(bcm, D11_SHM_TX_ACK),
		bcm4360_shm_read(bcm, D11_SHM_TX_BLOCK_ACK),
		bcm4360_shm_read(bcm, D11_SHM_TX_NULL),
		bcm4360_shm_read(bcm, D11_SHM_TX_BEACON));

	return -EIO;
}

/**
 * bcm4360_rxonly_phy_error() - handle a transmit error of the PHY
 * @bcm: the device
 *
 * The error alone does not prove a transmission: a calibration might cause it
 * as well. Called from softirq context.
 */
void bcm4360_rxonly_phy_error(struct bcm4360 *bcm)
{
	struct rxonly_counters val;
	int num = rxonly_count(bcm, &val);

	if (num > 0)
		bcm4360_rxonly_violated(bcm, "PHY error while transmitting");
	else if (!num)
		dev_warn_ratelimited(bcm->dev,
				     "PHY error without a transmission, error counters %u and %u\n",
				     val.errors, val.phy_errors);
}

/**
 * bcm4360_rxonly_tx_status() - handle the interrupt for transmitted frames
 * @bcm: the device
 *
 * The driver has not sent a frame, so the interrupt alone is wrong, also if
 * there is no status. Called from softirq context.
 */
void bcm4360_rxonly_tx_status(struct bcm4360 *bcm)
{
	struct bcm4360_tx_status status;
	unsigned int i;
	int err;

	for (i = 0; i < MAX_TX_STATUS; i++) {
		err = bcm4360_tx_read_status(bcm, &status);
		if (err == -ENODEV) {
			bcm4360_fail(bcm, NULL);
			return;
		}
		if (err)
			break;
		dev_err(bcm->dev,
			"status of frame 0x%03x in FIFO %u: %u frames, %u transmissions, suppressed %u, PHY error 0x%02x%s%s\n",
			status.cookie, status.fifo, status.frames,
			status.transmissions, status.suppressed,
			status.phy_error, status.acked ? ", acknowledged" : "",
			status.intermediate ? ", intermediate" : "");
	}

	bcm4360_rxonly_violated(bcm, err == -EINVAL ?
				"damaged status of a transmitted frame" :
				"status of a transmitted frame");
}

/**
 * bcm4360_rxonly_answered() - handle a frame that is marked as answered
 * @bcm: the device
 *
 * The mark is in the header of a frame that is valid otherwise, but the card
 * may still have written something wrong. The counters decide if the MAC has
 * sent anything. If not, the device is only started again. Called from softirq
 * context.
 */
void bcm4360_rxonly_answered(struct bcm4360 *bcm)
{
	struct rxonly_counters val;
	int num;

	/* Nothing new if the device is about to be stopped */
	if (!READ_ONCE(bcm->irq_mask))
		return;

	num = rxonly_count(bcm, &val);
	if (num < 0) {
		bcm4360_fail(bcm, NULL);
		return;
	}

	dev_err(bcm->dev,
		"a received frame is marked as answered; sent: %u frames, %u A-MPDUs\n",
		val.frames, val.ampdus);
	if (num)
		bcm4360_rxonly_violated(bcm, "the MAC has answered a frame");
	else
		bcm4360_fail(bcm, "wrong status of a received frame");
}

/**
 * bcm4360_rxonly_check_mac() - check that the MAC has nothing to send
 * @bcm: the device; the MAC must be set up, but not enabled yet
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_rxonly_check_mac(struct bcm4360 *bcm)
{
	u32 macctl = bcma_read32(bcm->core, D11_MACCTL);
	u16 hostf1 = bcm4360_shm_read(bcm, D11_SHM_HOSTF1);
	u16 command = bcm4360_shm_read(bcm, D11_SHM_PHY_COMMAND);
	u16 requests = bcm4360_shm_read(bcm, D11_SHM_PHY_REQUESTS);
	int err;

	if ((macctl & (D11_MACCTL_AP | D11_MACCTL_INFRA)) != D11_MACCTL_INFRA)
		return bcm4360_error(bcm, -EIO, "the MAC is not in station mode");
	if (!bcm4360_amt_is_clear(bcm))
		return bcm4360_error(bcm, -EIO,
				     "the address match table is not empty");
	if (bcma_read32(bcm->core, D11_MACCMD) & D11_MACCMD_BEACONS)
		return bcm4360_error(bcm, -EIO, "the MAC has a beacon to send");
	if (hostf1 & (D11_HOSTF1_RX_DIVERSITY | D11_HOSTF1_BEACONS |
		      D11_HOSTF1_BT_COEX | D11_HOSTF1_ACK_GROUP))
		return bcm4360_error(bcm, -EIO,
				     "host flags 0x%04x allow transmissions",
				     hostf1);
	if (bcm4360_shm_read(bcm, D11_SHM_CTS_TO_SELF) ||
	    bcm4360_shm_read(bcm, D11_SHM_TEST_TX))
		return bcm4360_error(bcm, -EIO,
				     "the MAC has been asked to send a frame");
	if (command || requests)
		return bcm4360_error(bcm, -EIO,
				     "the microcode has been asked to use the PHY, 0x%04x and 0x%04x",
				     command, requests);
	err = bcm4360_dma_check_tx_idle(bcm);
	if (err)
		return err;

	return bcm4360_rxonly_check_counters(bcm);
}

/**
 * bcm4360_rxonly_enforce() - turn the transmitter off although it could be used
 * @bcm: the device, after bcm4360_txguard_enforce(); the MAC is suspended
 *
 * If all conditions for transmission are met, the power loop is on, its
 * settings have been read back, and the FIFOs may run. Reception needs none of
 * this.
 *
 * %BCM4360_TX_LOOP stays as it is, so that the loop is not tried each time the
 * MAC is enabled, but only after a condition has changed.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. The MAC must not be enabled after an error.
 */
int bcm4360_rxonly_enforce(struct bcm4360 *bcm)
{
	int err;

	/* If a condition is not met, all of this has just been done */
	if (bcm->tx.unmet)
		return 0;

	err = bcm4360_phy_stop_loop(bcm);
	if (err)
		return err;

	return bcm4360_txguard_stop(bcm);
}

/**
 * bcm4360_rxonly_violated() - stop the device because it has sent something
 * @bcm: the device
 * @reason: what shows it. It is logged at once.
 *
 * The device cannot be started again until the driver is bound anew. Can be
 * called from any context.
 */
void bcm4360_rxonly_violated(struct bcm4360 *bcm, const char *reason)
{
	WRITE_ONCE(bcm->has_transmitted, true);
	dev_err(bcm->dev, "stopped for good, the MAC must not send: %s\n",
		reason);
	bcm4360_fail(bcm, NULL);
}
