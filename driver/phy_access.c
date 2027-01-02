// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Access to the registers of the PHY and the radio, and to the PHY tables
 *
 * Both sets of registers are behind a pair of address and data registers, so
 * that the caller must hold the mutex of the driver. The PHY must be out of
 * reset and have a clock. While the microcode runs, the MAC must be suspended.
 */

#include <linux/iopoll.h>

#include "bcm4360.h"
#include "phy_internal.h"

#define POLL_INTERVAL_US	10

/*
 * The chip can take only a limited number of writes to the PHY and the radio
 * without a read in between.
 */
#define MAX_POSTED_WRITES	23

static u16 phy_read_data(struct bcm4360 *bcm)
{
	bcm->phy.posted_writes = 0;

	return bcma_read16(bcm->core, D11_PHY_DATA);
}

static void phy_count_write(struct bcm4360 *bcm)
{
	if (bcm->phy.posted_writes == MAX_POSTED_WRITES) {
		bcma_read16(bcm->core, D11_PHY_VERSION);
		bcm->phy.posted_writes = 0;
	}
	bcm->phy.posted_writes++;
}

static void radio_count_write(struct bcm4360 *bcm)
{
	if (bcm->phy.posted_writes == MAX_POSTED_WRITES) {
		bcma_read32(bcm->core, D11_MACCTL);
		bcm->phy.posted_writes = 0;
	}
	bcm->phy.posted_writes++;
}

/**
 * bcm4360_phy_read() - read a PHY register
 * @bcm: the device
 * @reg: the register
 *
 * Return: value of the register.
 */
u16 bcm4360_phy_read(struct bcm4360 *bcm, u16 reg)
{
	bcma_write16(bcm->core, D11_PHY_ADDR, reg);

	return phy_read_data(bcm);
}

/**
 * bcm4360_phy_write() - write a PHY register
 * @bcm: the device
 * @reg: the register
 * @value: new value
 */
void bcm4360_phy_write(struct bcm4360 *bcm, u16 reg, u16 value)
{
	phy_count_write(bcm);
	/* Address and data in one access */
	bcma_write32(bcm->core, D11_PHY_ADDR, (u32)value << 16 | reg);
}

/**
 * bcm4360_phy_update() - change some bits of a PHY register
 * @bcm: the device
 * @reg: the register
 * @mask: bits to change
 * @value: new value of these bits
 */
void bcm4360_phy_update(struct bcm4360 *bcm, u16 reg, u16 mask, u16 value)
{
	u16 old = bcm4360_phy_read(bcm, reg);

	/* The address is still in place */
	phy_count_write(bcm);
	bcma_write16(bcm->core, D11_PHY_DATA, (old & ~mask) | (value & mask));
}

/**
 * bcm4360_phy_set() - set bits of a PHY register
 * @bcm: the device
 * @reg: the register
 * @bits: bits to set
 */
void bcm4360_phy_set(struct bcm4360 *bcm, u16 reg, u16 bits)
{
	bcm4360_phy_update(bcm, reg, bits, bits);
}

/**
 * bcm4360_phy_clear() - clear bits of a PHY register
 * @bcm: the device
 * @reg: the register
 * @bits: bits to clear
 */
void bcm4360_phy_clear(struct bcm4360 *bcm, u16 reg, u16 bits)
{
	bcm4360_phy_update(bcm, reg, bits, 0);
}

/**
 * bcm4360_phy_set_saved() - set bits of a PHY register for a limited time
 * @bcm: the device
 * @reg: the register
 * @bits: bits to set
 *
 * To restore the old state, call bcm4360_phy_update() with the same @bits and
 * the value that this function has returned.
 *
 * Return: value of the register before the change.
 */
u16 bcm4360_phy_set_saved(struct bcm4360 *bcm, u16 reg, u16 bits)
{
	u16 old = bcm4360_phy_read(bcm, reg);

	phy_count_write(bcm);
	bcma_write16(bcm->core, D11_PHY_DATA, old | bits);

	return old;
}

/**
 * bcm4360_phy_apply() - make a list of changes to PHY registers
 * @bcm: the device
 * @ops: the changes
 * @num: number of changes
 * @offset: number to add to the address of each register
 */
void bcm4360_phy_apply(struct bcm4360 *bcm, const struct bcm4360_reg_op *ops,
		       size_t num, u16 offset)
{
	size_t i;

	for (i = 0; i < num; i++) {
		if (ops[i].mask == U16_MAX)
			bcm4360_phy_write(bcm, ops[i].reg + offset,
					  ops[i].value);
		else
			bcm4360_phy_update(bcm, ops[i].reg + offset,
					   ops[i].mask, ops[i].value);
	}
}

/**
 * bcm4360_phy_poll() - wait for a value in a PHY register
 * @bcm: the device
 * @reg: the register
 * @mask: bits to compare
 * @want: value to wait for
 * @timeout_us: time limit
 *
 * Return: 0, -ETIMEDOUT, or -EIO if all bits of the register are set, which
 * bcm4360_error() tells from a lost device.
 */
int bcm4360_phy_poll(struct bcm4360 *bcm, u16 reg, u16 mask, u16 want,
		     u32 timeout_us)
{
	u16 val;
	int err;

	err = read_poll_timeout(bcm4360_phy_read, val,
				val == U16_MAX || (val & mask) == want,
				POLL_INTERVAL_US, timeout_us, false, bcm, reg);

	return val == U16_MAX ? -EIO : err;
}

static void phytab_select(struct bcm4360 *bcm, u8 id, u16 offset)
{
	bcm4360_phy_write(bcm, PHY_TABLE_ID, id);
	bcm4360_phy_write(bcm, PHY_TABLE_OFFSET, offset);
}

static void phytab_write_entry32(struct bcm4360 *bcm, u32 value)
{
	bcm4360_phy_write(bcm, PHY_TABLE_DATA_HIGH, upper_16_bits(value));
	bcm4360_phy_write(bcm, PHY_TABLE_DATA_LOW, lower_16_bits(value));
}

static void phytab_write_entry48(struct bcm4360 *bcm, u64 value)
{
	unsigned int shift;

	/* Only the first word needs the address of the register */
	bcm4360_phy_write(bcm, PHY_TABLE_DATA_WIDE, value);
	for (shift = 16; shift < 48; shift += 16) {
		phy_count_write(bcm);
		bcma_write16(bcm->core, D11_PHY_DATA, value >> shift);
	}
}

/**
 * bcm4360_phytab_write() - write a block of a PHY table
 * @bcm: the device; PHY_ACCESS_TABLES must be set
 * @tab: the block
 */
void bcm4360_phytab_write(struct bcm4360 *bcm,
			  const struct bcm4360_phytab *tab)
{
	const void *data = tab->data;
	unsigned int i;

	phytab_select(bcm, tab->id, tab->offset);

	for (i = 0; i < tab->count; i++) {
		switch (tab->width) {
		case 8:
			bcm4360_phy_write(bcm, PHY_TABLE_DATA_LOW,
					  data ? ((const u8 *)data)[i] : 0);
			break;
		case 16:
			bcm4360_phy_write(bcm, PHY_TABLE_DATA_LOW,
					  data ? ((const u16 *)data)[i] : 0);
			break;
		case 32:
			phytab_write_entry32(bcm,
					     data ? ((const u32 *)data)[i] : 0);
			break;
		case 48:
			phytab_write_entry48(bcm,
					     data ? ((const u64 *)data)[i] : 0);
			break;
		}
	}
}

/**
 * bcm4360_phytab_write16() - write one entry of a PHY table
 * @bcm: the device; PHY_ACCESS_TABLES must be set
 * @id: a table with entries of up to 16 bits
 * @offset: number of the entry
 * @value: new value
 */
void bcm4360_phytab_write16(struct bcm4360 *bcm, u8 id, u16 offset, u16 value)
{
	phytab_select(bcm, id, offset);
	bcm4360_phy_write(bcm, PHY_TABLE_DATA_LOW, value);
}

/**
 * bcm4360_phytab_read16() - read one entry of a PHY table
 * @bcm: the device; PHY_ACCESS_TABLES must be set
 * @id: a table with entries of up to 16 bits
 * @offset: number of the entry
 *
 * Return: value of the entry. If the entries have 8 bits, the upper byte is not
 * defined and must be ignored.
 */
u16 bcm4360_phytab_read16(struct bcm4360 *bcm, u8 id, u16 offset)
{
	phytab_select(bcm, id, offset);

	return bcm4360_phy_read(bcm, PHY_TABLE_DATA_LOW);
}

/* The high half goes on to the next entry */
static u32 phytab_read_entry32(struct bcm4360 *bcm)
{
	u32 val = bcm4360_phy_read(bcm, PHY_TABLE_DATA_LOW);

	return val | (u32)bcm4360_phy_read(bcm, PHY_TABLE_DATA_HIGH) << 16;
}

static u64 phytab_read_entry48(struct bcm4360 *bcm)
{
	/* Only the first word needs the address of the register */
	u64 val = bcm4360_phy_read(bcm, PHY_TABLE_DATA_WIDE);
	unsigned int shift;

	for (shift = 16; shift < 48; shift += 16)
		val |= (u64)phy_read_data(bcm) << shift;

	return val;
}

/**
 * bcm4360_phytab_compare() - compare a block of a PHY table with its contents
 * @bcm: the device; PHY_ACCESS_TABLES must be set
 * @tab: the block, with data and with entries of 16, 32 or 48 bits
 *
 * Return: number of entries that differ.
 */
unsigned int bcm4360_phytab_compare(struct bcm4360 *bcm,
				    const struct bcm4360_phytab *tab)
{
	unsigned int i, wrong = 0;
	u64 val, want;

	phytab_select(bcm, tab->id, tab->offset);

	for (i = 0; i < tab->count; i++) {
		switch (tab->width) {
		case 32:
			val = phytab_read_entry32(bcm);
			want = ((const u32 *)tab->data)[i];
			break;
		case 48:
			val = phytab_read_entry48(bcm);
			want = ((const u64 *)tab->data)[i];
			break;
		default:
			val = bcm4360_phy_read(bcm, PHY_TABLE_DATA_LOW);
			want = ((const u16 *)tab->data)[i];
			break;
		}
		if (val != want)
			wrong++;
	}

	return wrong;
}

/**
 * bcm4360_radio_read() - read a radio register
 * @bcm: the device
 * @reg: the register
 *
 * Return: value of the register.
 */
u16 bcm4360_radio_read(struct bcm4360 *bcm, u16 reg)
{
	bcma_write16(bcm->core, D11_RADIO_ADDR, reg);
	bcm->phy.posted_writes = 0;

	return bcma_read16(bcm->core, D11_RADIO_DATA);
}

/**
 * bcm4360_radio_write() - write a radio register
 * @bcm: the device
 * @reg: the register
 * @value: new value
 */
void bcm4360_radio_write(struct bcm4360 *bcm, u16 reg, u16 value)
{
	radio_count_write(bcm);
	bcma_write16(bcm->core, D11_RADIO_ADDR, reg);
	bcma_write16(bcm->core, D11_RADIO_DATA, value);
}

/**
 * bcm4360_radio_update() - change some bits of a radio register
 * @bcm: the device
 * @reg: the register
 * @mask: bits to change
 * @value: new value of these bits
 */
void bcm4360_radio_update(struct bcm4360 *bcm, u16 reg, u16 mask, u16 value)
{
	u16 old = bcm4360_radio_read(bcm, reg);

	bcm4360_radio_write(bcm, reg, (old & ~mask) | (value & mask));
}

/**
 * bcm4360_radio_set() - set bits of a radio register
 * @bcm: the device
 * @reg: the register
 * @bits: bits to set
 */
void bcm4360_radio_set(struct bcm4360 *bcm, u16 reg, u16 bits)
{
	bcm4360_radio_update(bcm, reg, bits, bits);
}

/**
 * bcm4360_radio_clear() - clear bits of a radio register
 * @bcm: the device
 * @reg: the register
 * @bits: bits to clear
 */
void bcm4360_radio_clear(struct bcm4360 *bcm, u16 reg, u16 bits)
{
	bcm4360_radio_update(bcm, reg, bits, 0);
}

/**
 * bcm4360_radio_apply() - make a list of changes to radio registers
 * @bcm: the device
 * @ops: the changes
 * @num: number of changes
 * @offset: number to add to the address of each register
 */
void bcm4360_radio_apply(struct bcm4360 *bcm, const struct bcm4360_reg_op *ops,
			 size_t num, u16 offset)
{
	size_t i;

	for (i = 0; i < num; i++) {
		if (ops[i].mask == U16_MAX)
			bcm4360_radio_write(bcm, ops[i].reg + offset,
					    ops[i].value);
		else
			bcm4360_radio_update(bcm, ops[i].reg + offset,
					     ops[i].mask, ops[i].value);
	}
}

/**
 * bcm4360_radio_poll() - wait for a value in a radio register
 * @bcm: the device
 * @reg: the register
 * @mask: bits to compare
 * @want: value to wait for
 * @timeout_us: time limit
 *
 * Return: 0, -ETIMEDOUT, or -EIO if all bits of the register are set, which
 * bcm4360_error() tells from a lost device.
 */
int bcm4360_radio_poll(struct bcm4360 *bcm, u16 reg, u16 mask, u16 want,
		       u32 timeout_us)
{
	u16 val;
	int err;

	err = read_poll_timeout(bcm4360_radio_read, val,
				val == U16_MAX || (val & mask) == want,
				POLL_INTERVAL_US, timeout_us, false, bcm, reg);

	return val == U16_MAX ? -EIO : err;
}
