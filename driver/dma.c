// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * DMA engines
 */

#include <linux/bitfield.h>
#include <linux/iopoll.h>

#include "bcm4360.h"

#define DMA_POLL_INTERVAL_US	10
#define DMA_TIMEOUT_US		10000

static bool dma_tx_is_quiet(u32 status)
{
	switch (FIELD_GET(D11_DMA_STATUS0_STATE, status)) {
	case D11_DMA_STATE_DISABLED:
	case D11_DMA_STATE_IDLE:
	case D11_DMA_STATE_STOPPED:
		return true;
	default:
		return false;
	}
}

static int dma_wait_disabled(struct bcm4360 *bcm, u16 engine)
{
	return bcm4360_poll32(bcm->core, engine + D11_DMA_STATUS0,
			      D11_DMA_STATUS0_STATE,
			      FIELD_PREP(D11_DMA_STATUS0_STATE,
					 D11_DMA_STATE_DISABLED),
			      DMA_TIMEOUT_US);
}

static int dma_tx_stop(struct bcm4360 *bcm, u16 engine)
{
	u32 val;
	int err;

	/* Let the engine finish the burst it is working on */
	bcma_write32(bcm->core, engine + D11_DMA_CTL, D11_DMA_CTL_TX_SUSPEND);
	err = read_poll_timeout(bcma_read32, val,
				val == U32_MAX || dma_tx_is_quiet(val),
				DMA_POLL_INTERVAL_US, DMA_TIMEOUT_US, false,
				bcm->core, engine + D11_DMA_STATUS0);
	if (val == U32_MAX)
		return -ENODEV;

	bcma_write32(bcm->core, engine + D11_DMA_CTL, 0);

	return dma_wait_disabled(bcm, engine) ?: err;
}

static int dma_rx_stop(struct bcm4360 *bcm, u16 engine)
{
	bcma_write32(bcm->core, engine + D11_DMA_CTL, 0);

	return dma_wait_disabled(bcm, engine);
}

/**
 * bcm4360_dma_stop() - stop all DMA engines of the 802.11 core
 * @bcm: the device; the core must have a clock
 *
 * Return: 0, -ETIMEDOUT if an engine did not stop, or -ENODEV if the device
 * is gone.
 */
int bcm4360_dma_stop(struct bcm4360 *bcm)
{
	unsigned int i;
	int ret = 0;
	int err;

	for (i = 0; i < D11_NUM_TX_FIFOS; i++) {
		err = dma_tx_stop(bcm, D11_DMA_TX(i));
		if (err == -ENODEV)
			return err;
		ret = ret ?: err;
	}

	err = dma_rx_stop(bcm, D11_DMA_RX0);
	if (err == -ENODEV)
		return err;

	return ret ?: err;
}
