// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Interrupts and reception
 */

#include <linux/array_size.h>
#include <linux/interrupt.h>
#include <linux/minmax.h>
#include <linux/netdevice.h>
#include <linux/skbuff.h>
#include <net/mac80211.h>

#include "bcm4360.h"
#include "phy.h"
#include "rx.h"

#define IRQ_FATAL			(D11_IRQ_UCODE_WATCHDOG | \
					 D11_IRQ_UCODE_ERROR | \
					 D11_IRQ_MAC_ERROR)
#define IRQ_ALL				(D11_IRQ_DMA | D11_IRQ_RFKILL | \
					 D11_IRQ_TX_STATUS | \
					 D11_IRQ_PHY_TX_ERROR | IRQ_FATAL)

static void irq_mask(struct bcm4360 *bcm)
{
	bcma_write32(bcm->core, D11_IRQ_MASK, 0);
	bcma_read32(bcm->core, D11_IRQ_MASK);
}

static void irq_unmask(struct bcm4360 *bcm)
{
	guard(spinlock_irqsave)(&bcm->irq_lock);

	/* The mask is 0 if the interrupts have been disabled meanwhile */
	if (bcm->irq_mask)
		bcma_write32(bcm->core, D11_IRQ_MASK, bcm->irq_mask);
}

/**
 * bcm4360_fail_limited() - stop using the device after a fatal error
 * @bcm: the device
 * @limit: limit for the restarts because of such an error
 * @reason: description of the error for the log, or NULL if there is nothing to
 *	add to it
 *
 * The device is started again later by a work item. Can be called from any
 * context, but not with the interrupt lock held.
 */
void bcm4360_fail_limited(struct bcm4360 *bcm, enum bcm4360_limit limit,
			  const char *reason)
{
	scoped_guard(spinlock_irqsave, &bcm->irq_lock) {
		/* Later errors are consequences of the first one */
		if (!bcm->irq_mask)
			return;
		bcm->irq_mask = 0;
		irq_mask(bcm);
		bcm->fail_reason = reason;
		bcm->fail_limit = limit;
	}

	wiphy_work_queue(bcm->hw->wiphy, &bcm->restart_work);
}

/**
 * bcm4360_fail() - stop using the device after an unexpected error
 * @bcm: the device
 * @reason: see bcm4360_fail_limited()
 */
void bcm4360_fail(struct bcm4360 *bcm, const char *reason)
{
	bcm4360_fail_limited(bcm, BCM4360_LIMIT_FATAL, reason);
}

/**
 * bcm4360_has_failed() - check if the device waits for a restart
 * @bcm: the device
 *
 * Return: true after a fatal error that nobody has handled yet.
 */
bool bcm4360_has_failed(struct bcm4360 *bcm)
{
	guard(spinlock_irqsave)(&bcm->irq_lock);

	return bcm->irq_enabled && !bcm->irq_mask;
}

static irqreturn_t bcm4360_interrupt(int irq, void *data)
{
	struct bcm4360 *bcm = data;
	const char *reason;
	u32 status;

	scoped_guard(spinlock, &bcm->irq_lock) {
		/* The core may be in reset, its registers must not be used */
		if (!bcm->irq_mask)
			return IRQ_NONE;

		status = bcma_read32(bcm->core, D11_IRQ_STATUS);
		if (status != U32_MAX) {
			status &= bcm->irq_mask;
			if (!status)
				return IRQ_NONE;

			irq_mask(bcm);
			bcma_write32(bcm->core, D11_IRQ_STATUS, status);
			bcm->num_irqs++;
			if (status & D11_IRQ_DMA) {
				bcma_write32(bcm->core, D11_DMA_IRQ_STATUS(0),
					     D11_DMA_IRQ_RX_DONE);
				bcm->num_rx_irqs++;
			}
		}
	}

	if (status == U32_MAX) {
		bcm4360_fail(bcm, NULL);
		return IRQ_NONE;
	}

	/* Also after a fatal error, which must not hide a transmission */
	if (status & D11_IRQ_TX_STATUS) {
		set_bit(BCM4360_POLL_TX_STATUS, &bcm->poll_requests);
		napi_schedule(&bcm->napi);
	}

	if (status & IRQ_FATAL) {
		if (status & D11_IRQ_UCODE_ERROR)
			reason = "microcode error";
		else if (status & D11_IRQ_UCODE_WATCHDOG)
			reason = "microcode watchdog";
		else
			reason = "MAC error";
		bcm4360_fail(bcm, reason);
		return IRQ_HANDLED;
	}

	if (status & D11_IRQ_RFKILL)
		wiphy_work_queue(bcm->hw->wiphy, &bcm->rfkill_work);

	if (status & D11_IRQ_PHY_TX_ERROR)
		set_bit(BCM4360_POLL_PHY_ERROR, &bcm->poll_requests);

	/* The poll function enables the interrupts again when it is done */
	if (status & (D11_IRQ_DMA | D11_IRQ_TX_STATUS | D11_IRQ_PHY_TX_ERROR))
		napi_schedule(&bcm->napi);
	else
		irq_unmask(bcm);

	return IRQ_HANDLED;
}

static void rx_set_signal(struct bcm4360 *bcm, struct bcm4360_rx_info *info)
{
	struct ieee80211_rx_status *status = &info->status;
	struct bcm4360_rx_signal signal;
	unsigned int i;

	if (bcm4360_phy_rx_signal(bcm, info->power.chain, info->power.status1,
				  info->power.status2, &signal)) {
		status->flag |= RX_FLAG_NO_SIGNAL_VAL;
		return;
	}

	status->signal = signal.combined;
	status->chains = signal.chains;
	for (i = 0; i < ARRAY_SIZE(signal.chain); i++)
		status->chain_signal[i] = signal.chain[i];
}

/**
 * bcm4360_rx_buffer() - process a receive buffer
 * @bcm: the device
 * @skb: the buffer with its receive header. The function takes it over.
 * @now: current TSF
 * @frames: list that complete frames are added to
 *
 * Return: false if the length is impossible, so that the following buffers
 * cannot be trusted.
 */
bool bcm4360_rx_buffer(struct bcm4360 *bcm, struct sk_buff *skb, u64 now,
		       struct sk_buff_head *frames)
{
	struct bcm4360_rx_info info;
	enum bcm4360_rx_result res;

	res = bcm4360_rx_parse(&bcm->rx, skb->data, BCM4360_RX_BUF_SIZE, &info);
	if (res) {
		/* The parts before this one are of no use without it */
		if (info.part != BCM4360_RX_PART_NONE)
			bcm4360_rx_drop_amsdu(&bcm->rx);
		dev_kfree_skb_any(skb);
		goto out;
	}

	rx_set_signal(bcm, &info);
	info.status.mactime = bcm4360_rx_extend_time(now, info.status.mactime);
	skb_reserve(skb, info.offset);
	skb_put(skb, info.len);
	*IEEE80211_SKB_RXCB(skb) = info.status;

	res = bcm4360_rx_assemble(&bcm->rx, skb, &info, frames);
	if (info.answered)
		bcm4360_rxonly_answered(bcm);
out:
	bcm->rx_results[res]++;

	return res != BCM4360_RX_OVERSIZE;
}

static int bcm4360_napi_poll(struct napi_struct *napi, int budget)
{
	struct bcm4360 *bcm = container_of(napi, struct bcm4360, napi);
	struct sk_buff_head frames;
	struct sk_buff *skb;
	int done;

	if (test_and_clear_bit(BCM4360_POLL_TX_STATUS, &bcm->poll_requests))
		bcm4360_rxonly_tx_status(bcm);
	if (test_and_clear_bit(BCM4360_POLL_PHY_ERROR, &bcm->poll_requests))
		bcm4360_rxonly_phy_error(bcm);
	if (test_and_clear_bit(BCM4360_POLL_RX_RESET, &bcm->poll_requests))
		bcm4360_rx_reset(&bcm->rx);

	__skb_queue_head_init(&frames);
	done = bcm4360_dma_rx(bcm, budget, &frames);
	while ((skb = __skb_dequeue(&frames)))
		ieee80211_rx_napi(bcm->hw, NULL, skb, napi);

	if (done == -EMSGSIZE)
		bcm4360_fail_limited(bcm, BCM4360_LIMIT_OVERSIZE,
				     "impossible length of a received frame");
	else if (done == -ENODEV)
		bcm4360_fail(bcm, NULL);
	else if (done < 0)
		bcm4360_fail(bcm, "invalid position of the receive engine");
	done = max(done, 0);

	if (done < budget && napi_complete_done(napi, done))
		irq_unmask(bcm);

	return done;
}

/**
 * bcm4360_irq_enable() - enable the interrupts and reception
 * @bcm: the device; the 802.11 core must be up
 */
void bcm4360_irq_enable(struct bcm4360 *bcm)
{
	napi_enable(&bcm->napi);

	scoped_guard(spinlock_irq, &bcm->irq_lock) {
		bcm->fail_reason = NULL;
		bcm->fail_limit = BCM4360_LIMIT_FATAL;
		bcm->irq_mask = IRQ_ALL;
	}
	bcm->irq_enabled = true;

	/*
	 * Frames may be left from before the interrupts were disabled, without
	 * an interrupt for them. Afterwards the interrupts are unmasked.
	 */
	local_bh_disable();
	napi_schedule(&bcm->napi);
	local_bh_enable();
}

/**
 * bcm4360_irq_disable() - disable the interrupts and reception
 * @bcm: the device
 *
 * Afterwards neither the interrupt handler nor the receive function uses the
 * registers of the 802.11 core. Does nothing if they are disabled already.
 *
 * Return: false if a fatal error has happened that nobody has handled yet.
 */
bool bcm4360_irq_disable(struct bcm4360 *bcm)
{
	bool ok;

	if (!bcm->irq_enabled)
		return true;
	bcm->irq_enabled = false;

	scoped_guard(spinlock_irq, &bcm->irq_lock) {
		ok = bcm->irq_mask;
		bcm->irq_mask = 0;
		irq_mask(bcm);
	}
	synchronize_irq(bcm->core->irq);
	napi_disable(&bcm->napi);

	/* Reception may have found an error until now */
	return ok && !READ_ONCE(bcm->has_transmitted);
}

/**
 * bcm4360_irq_init() - request the interrupt
 * @bcm: the device
 *
 * Return: 0 or a negative error code, which has been reported.
 */
int bcm4360_irq_init(struct bcm4360 *bcm)
{
	int err;

	/* Reception belongs to the radio and not to one of its interfaces */
	bcm->napi_dev = alloc_netdev_dummy(0);
	if (!bcm->napi_dev)
		return -ENOMEM;
	netif_napi_add(bcm->napi_dev, &bcm->napi, bcm4360_napi_poll);

	err = request_irq(bcm->core->irq, bcm4360_interrupt, IRQF_SHARED,
			  KBUILD_MODNAME, bcm);
	if (err) {
		dev_err(bcm->dev, "cannot request interrupt %u: %d\n",
			bcm->core->irq, err);
		netif_napi_del(&bcm->napi);
		free_netdev(bcm->napi_dev);
	}

	return err;
}

/**
 * bcm4360_irq_exit() - free the interrupt
 * @bcm: the device; its interrupts must be disabled
 */
void bcm4360_irq_exit(struct bcm4360 *bcm)
{
	free_irq(bcm->core->irq, bcm);
	netif_napi_del(&bcm->napi);
	free_netdev(bcm->napi_dev);
}
