// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * DMA engines
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/sizes.h>
#include <linux/skbuff.h>

#include "bcm4360.h"
#include "rx.h"

#define DMA_POLL_INTERVAL_US	10
#define DMA_TIMEOUT_US		10000

/*
 * A bus address gets its highest bit set for the engine, so that the card can
 * use all others.
 */
#define DMA_ADDR_BITS		63

/* Memory of this size is aligned well enough for every kind of engine */
#define RING_BYTES		SZ_8K
#define RX_RING_SIZE		256
#define RX_RING_FILL		64	/* buffers that the engine owns */

/* struct dma_desc, ctl0 */
#define DESC_FRAME_START	BIT_U32(31)
#define DESC_RING_END		BIT_U32(28)

/* struct dma_desc, ctl1 */
#define DESC_SIZE		GENMASK_U32(14, 0)

/*
 * Values for the receive engine. They are codes, the units are unknown. The
 * overflow bit stays clear: the engine must not continue a frame in the next
 * buffer.
 */
#define RX_BURST_LEN		3
#define RX_PREFETCH		3
#define RX_PREFETCH_THRESH	3
#define RX_CTL			(FIELD_PREP_CONST(D11_DMA_CTL_RX_OFFSET, \
				    sizeof(struct bcm4360_rx_header)) | \
				 FIELD_PREP_CONST(D11_DMA_CTL_BURST_LEN, \
						  RX_BURST_LEN) | \
				 FIELD_PREP_CONST(D11_DMA_CTL_PREFETCH, \
						  RX_PREFETCH) | \
				 FIELD_PREP_CONST(D11_DMA_CTL_PREFETCH_THRESH, \
						  RX_PREFETCH_THRESH) | \
				 D11_DMA_CTL_NO_PARITY | D11_DMA_CTL_ENABLE)
static_assert(RX_CTL == 0x036c0851);

/* Values that show how the engine handles the address of a ring */
#define PROBE_ALIGN		0xff0
#define PROBE_MASK_BITS		GENMASK_U32(11, 0)
#define PTR_MASK_DEFAULT	0x1fff
#define PTR_MASK_MIN		0xf

/* Limits for waiting until the length of a frame has arrived in memory */
#define RX_LEN_TRIES		5
#define RX_LEN_DELAY_US		2

/**
 * struct dma_desc - descriptor of a buffer
 * @ctl0: flags
 * @ctl1: size of the buffer in bytes
 * @addr_low: low half of the address for the engine
 * @addr_high: high half of the address for the engine
 */
struct dma_desc {
	__le32 ctl0;
	__le32 ctl1;
	__le32 addr_low;
	__le32 addr_high;
} __packed;
static_assert(sizeof(struct dma_desc) == 16);
static_assert(RX_RING_SIZE * sizeof(struct dma_desc) <= RING_BYTES);
static_assert(BCM4360_RX_BUF_SIZE <= DESC_SIZE);

/**
 * struct rx_slot - buffer that belongs to a descriptor
 * @skb: the buffer
 * @addr: its DMA address
 */
struct rx_slot {
	struct sk_buff *skb;
	dma_addr_t addr;
};

/**
 * struct bcm4360_rx_ring - receive ring
 * @dma_dev: device that @desc was allocated for
 * @desc: the descriptors
 * @addr: DMA address of @desc
 * @slot: the buffers
 * @read: next buffer that the engine will have filled
 * @write: next descriptor to give to the engine
 * @ptr_mask: valid bits of the position registers
 * @ptr_base: position register value of the first descriptor
 */
struct bcm4360_rx_ring {
	struct device *dma_dev;
	struct dma_desc *desc;
	dma_addr_t addr;
	struct rx_slot slot[RX_RING_SIZE];
	unsigned int read;
	unsigned int write;
	u32 ptr_mask;
	u32 ptr_base;
};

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

static struct device *dma_dev(struct bcm4360 *bcm)
{
	return bcm->core->dma_dev;
}

static u32 dma_addr_high(dma_addr_t addr)
{
	return upper_32_bits(addr) | D11_DMA_ADDR_HIGH_HOST;
}

static void rx_clear_header(struct sk_buff *skb)
{
	/*
	 * The card writes the length, so that it shows a frame has arrived. The
	 * rest must not be mistaken for the status of a frame if none has.
	 */
	memset(skb->data, 0, sizeof(struct bcm4360_rx_header));
}

static int rx_alloc(struct bcm4360 *bcm, struct rx_slot *slot, gfp_t gfp)
{
	struct sk_buff *skb;
	dma_addr_t addr;

	skb = __dev_alloc_skb(BCM4360_RX_BUF_SIZE, gfp);
	if (!skb)
		return -ENOMEM;
	rx_clear_header(skb);

	addr = dma_map_single(dma_dev(bcm), skb->data, BCM4360_RX_BUF_SIZE,
			      DMA_FROM_DEVICE);
	if (dma_mapping_error(dma_dev(bcm), addr)) {
		dev_kfree_skb_any(skb);
		return -ENOMEM;
	}

	slot->skb = skb;
	slot->addr = addr;

	return 0;
}

static void rx_unmap(struct bcm4360 *bcm, const struct rx_slot *slot)
{
	dma_unmap_single(dma_dev(bcm), slot->addr, BCM4360_RX_BUF_SIZE,
			 DMA_FROM_DEVICE);
}

/* Put a buffer into the ring. The engine gets it with rx_update_ptr(). */
static void rx_post(struct bcm4360_rx_ring *ring, const struct rx_slot *slot)
{
	struct dma_desc *desc = &ring->desc[ring->write];
	u32 ctl0 = DESC_FRAME_START;

	if (ring->write == RX_RING_SIZE - 1)
		ctl0 |= DESC_RING_END;

	desc->ctl0 = cpu_to_le32(ctl0);
	desc->ctl1 = cpu_to_le32(BCM4360_RX_BUF_SIZE);
	desc->addr_low = cpu_to_le32(lower_32_bits(slot->addr));
	desc->addr_high = cpu_to_le32(dma_addr_high(slot->addr));

	ring->slot[ring->write] = *slot;
	ring->write = (ring->write + 1) % RX_RING_SIZE;
}

static void rx_update_ptr(struct bcm4360 *bcm)
{
	struct bcm4360_rx_ring *ring = bcm->rx_ring;

	/* The descriptors must be in memory before the engine looks at them */
	dma_wmb();
	bcma_write32(bcm->core, D11_DMA_RX0 + D11_DMA_PTR,
		     ring->ptr_base + ring->write * sizeof(struct dma_desc));
}

static void rx_free_buffers(struct bcm4360 *bcm)
{
	struct bcm4360_rx_ring *ring = bcm->rx_ring;
	struct rx_slot *slot;

	while (ring->read != ring->write) {
		slot = &ring->slot[ring->read];
		rx_unmap(bcm, slot);
		dev_kfree_skb_any(slot->skb);
		slot->skb = NULL;
		ring->read = (ring->read + 1) % RX_RING_SIZE;
	}
}

static void rx_ring_free(void *data)
{
	struct bcm4360_rx_ring *ring = data;

	dma_free_coherent(ring->dma_dev, RING_BYTES, ring->desc, ring->addr);
}

/**
 * bcm4360_dma_alloc() - allocate the memory of the receive ring
 * @bcm: the device
 *
 * The memory is freed when the driver is unbound from the 802.11 core. The PCI
 * device, which does the DMA, stays bound to the bus driver.
 *
 * Return: 0 or a negative error code, which has been reported.
 */
int bcm4360_dma_alloc(struct bcm4360 *bcm)
{
	struct bcm4360_rx_ring *ring;
	int err;

	err = dma_set_mask_and_coherent(dma_dev(bcm),
					DMA_BIT_MASK(DMA_ADDR_BITS));
	if (err) {
		dev_err(bcm->dev, "no usable DMA configuration: %d\n", err);
		return err;
	}

	ring = devm_kzalloc(bcm->dev, sizeof(*ring), GFP_KERNEL);
	if (!ring)
		return -ENOMEM;
	ring->dma_dev = dma_dev(bcm);
	ring->desc = dma_alloc_coherent(ring->dma_dev, RING_BYTES, &ring->addr,
					GFP_KERNEL);
	if (!ring->desc)
		return -ENOMEM;
	err = devm_add_action_or_reset(bcm->dev, rx_ring_free, ring);
	if (err)
		return err;
	bcm->rx_ring = ring;

	return 0;
}

/**
 * bcm4360_dma_rx_start() - start the receive engine
 * @bcm: the device; the core has been reset since the engine was used last
 *
 * Return: 0, or -ENOMEM, which has been reported.
 */
int bcm4360_dma_rx_start(struct bcm4360 *bcm)
{
	struct bcm4360_rx_ring *ring = bcm->rx_ring;
	struct bcma_device *core = bcm->core;
	const u16 engine = D11_DMA_RX0;
	u32 low = lower_32_bits(ring->addr);
	struct rx_slot slot;
	bool addr_first;
	unsigned int i;
	int err;

	ring->read = 0;
	ring->write = 0;
	for (i = 0; i < RX_RING_FILL; i++) {
		err = rx_alloc(bcm, &slot, GFP_KERNEL);
		if (err) {
			rx_free_buffers(bcm);
			return bcm4360_error(bcm, err,
					     "no memory for receive buffers");
		}
		rx_post(ring, &slot);
	}

	/*
	 * An engine that keeps the low bits of the address uses them in its
	 * position registers, and wants the address before it is enabled. The
	 * other kind wants it afterwards.
	 */
	bcma_write32(core, engine + D11_DMA_ADDR_LOW, PROBE_ALIGN);
	addr_first = bcma_read32(core, engine + D11_DMA_ADDR_LOW);
	bcma_write32(core, engine + D11_DMA_ADDR_LOW, U32_MAX);
	ring->ptr_mask = PTR_MASK_DEFAULT;
	if (bcma_read32(core, engine + D11_DMA_ADDR_LOW) & PROBE_MASK_BITS)
		ring->ptr_mask = bcma_read32(core, engine + D11_DMA_PTR) |
				 PTR_MASK_MIN;
	ring->ptr_base = addr_first ? low & ring->ptr_mask : 0;

	if (!addr_first)
		bcma_write32(core, engine + D11_DMA_CTL, RX_CTL);
	bcma_write32(core, engine + D11_DMA_ADDR_LOW, low);
	bcma_write32(core, engine + D11_DMA_ADDR_HIGH,
		     dma_addr_high(ring->addr));
	if (addr_first)
		bcma_write32(core, engine + D11_DMA_CTL, RX_CTL);

	rx_update_ptr(bcm);

	return 0;
}

/**
 * bcm4360_dma_rx_free() - free the receive buffers
 * @bcm: the device; the receive engine must have been stopped
 */
void bcm4360_dma_rx_free(struct bcm4360 *bcm)
{
	rx_free_buffers(bcm);
}

/*
 * Wait until the length of the oldest buffer is there. It can arrive in memory
 * after the position of the engine.
 */
static void rx_wait_len(struct bcm4360 *bcm, const struct rx_slot *slot)
{
	const struct bcm4360_rx_header *hdr = (const void *)slot->skb->data;
	unsigned int i;
	__le16 len;

	for (i = 0; i < RX_LEN_TRIES; i++) {
		dma_sync_single_for_cpu(dma_dev(bcm), slot->addr, sizeof(*hdr),
					DMA_FROM_DEVICE);
		len = READ_ONCE(hdr->len);
		dma_sync_single_for_device(dma_dev(bcm), slot->addr,
					   sizeof(*hdr), DMA_FROM_DEVICE);
		if (len)
			break;
		udelay(RX_LEN_DELAY_US);
	}
}

/*
 * Take the oldest buffer out of the ring and put an empty one in. Returns NULL
 * if the buffer had to be used again, because there is no memory.
 */
static struct sk_buff *rx_take(struct bcm4360 *bcm)
{
	struct bcm4360_rx_ring *ring = bcm->rx_ring;
	struct rx_slot slot = ring->slot[ring->read];
	struct rx_slot fresh;

	ring->read = (ring->read + 1) % RX_RING_SIZE;

	rx_wait_len(bcm, &slot);
	if (!rx_alloc(bcm, &fresh, GFP_ATOMIC)) {
		rx_unmap(bcm, &slot);
		rx_post(ring, &fresh);
		return slot.skb;
	}
	bcm->rx_results[BCM4360_RX_NO_MEMORY]++;
	/* Later frames can need what was in this one */
	bcm4360_rx_reset(&bcm->rx);

	dma_sync_single_for_cpu(dma_dev(bcm), slot.addr, BCM4360_RX_BUF_SIZE,
				DMA_FROM_DEVICE);
	rx_clear_header(slot.skb);
	dma_sync_single_for_device(dma_dev(bcm), slot.addr,
				   BCM4360_RX_BUF_SIZE, DMA_FROM_DEVICE);
	rx_post(ring, &slot);

	return NULL;
}

/**
 * bcm4360_dma_rx() - take received buffers out of the ring
 * @bcm: the device
 * @budget: largest number of buffers to take
 * @frames: list that the received frames are added to
 *
 * Return: number of buffers, -ENODEV if the device is gone, -EIO if the
 * position of the engine is impossible, or -EMSGSIZE if the length of a frame
 * is. After an error, the ring cannot be used any more.
 */
int bcm4360_dma_rx(struct bcm4360 *bcm, int budget, struct sk_buff_head *frames)
{
	struct bcm4360_rx_ring *ring = bcm->rx_ring;
	unsigned int pos, done, owned, slot;
	struct sk_buff *skb;
	u32 status;
	u64 now;
	int i;

	status = bcma_read32(bcm->core, D11_DMA_RX0 + D11_DMA_STATUS0);
	if (status == U32_MAX)
		return -ENODEV;

	pos = (((status & ring->ptr_mask) - ring->ptr_base) & ring->ptr_mask) /
	      sizeof(struct dma_desc);
	done = (pos - ring->read) % RX_RING_SIZE;
	owned = (ring->write - ring->read) % RX_RING_SIZE;
	if (pos >= RX_RING_SIZE || done > owned)
		return -EIO;
	if (!done)
		return 0;

	/* Later than the time stamps of all frames up to the position */
	now = bcm4360_mac_tsf(bcm);

	/* The engine must have finished a buffer before the CPU reads it */
	dma_rmb();
	for (i = 0; i < done && i < budget; i++) {
		slot = ring->read;
		skb = rx_take(bcm);
		if (!skb || bcm4360_rx_buffer(bcm, skb, now, frames))
			continue;

		/* There is no telling where the next frame starts */
		if (!bcm->rx_oversize_reported)
			dev_err(bcm->dev,
				"impossible length in receive buffer %u, the engine is at %u\n",
				slot, pos);
		bcm->rx_oversize_reported = true;
		return -EMSGSIZE;
	}
	rx_update_ptr(bcm);

	return i;
}

/**
 * bcm4360_dma_errors() - check the DMA engines for errors
 * @bcm: the device; the core must have a clock
 *
 * Return: error bits of all engines together, or %U32_MAX if the device is
 * gone.
 */
u32 bcm4360_dma_errors(struct bcm4360 *bcm)
{
	u32 val, errors = 0;
	unsigned int i;

	for (i = 0; i < D11_NUM_TX_FIFOS; i++) {
		val = bcma_read32(bcm->core, D11_DMA_IRQ_STATUS(i));
		if (val == U32_MAX)
			return val;
		errors |= val;
	}

	return errors & D11_DMA_IRQ_ERRORS & ~D11_DMA_IRQ_RX_UNDERFLOW;
}

/**
 * bcm4360_dma_tx_is_off() - check that no transmit engine is enabled
 * @bcm: the device; the core must have a clock
 *
 * Return: true if all transmit engines are off.
 */
bool bcm4360_dma_tx_is_off(struct bcm4360 *bcm)
{
	unsigned int i;

	for (i = 0; i < D11_NUM_TX_FIFOS; i++)
		if (bcma_read32(bcm->core, D11_DMA_TX(i) + D11_DMA_CTL) &
		    D11_DMA_CTL_ENABLE)
			return false;

	return true;
}
