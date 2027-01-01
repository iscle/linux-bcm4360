// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Memories inside the 802.11 core
 *
 * The microcode, shared, scratch and address match memories are behind one
 * pair of address and data registers. The functions in this file can be
 * called from process and softirq context while the core has a clock.
 */

#include <linux/bitfield.h>
#include <linux/lockdep.h>
#include <linux/minmax.h>

#include "bcm4360.h"

/* Words of microcode to write in one go, to keep softirqs running */
#define UCODE_CHUNK_WORDS	128

/* @index counts 32 bit words, or registers for the scratch registers */
static void objmem_select(struct bcm4360 *bcm, u32 sel, u32 index, u32 flags)
{
	lockdep_assert_held(&bcm->objmem_lock);

	bcma_write32(bcm->core, D11_OBJ_ADDR,
		     FIELD_PREP(D11_OBJ_ADDR_SEL, sel) |
		     FIELD_PREP(D11_OBJ_ADDR_INDEX, index) | flags);
	bcma_read32(bcm->core, D11_OBJ_ADDR);
}

static u16 shm_select(struct bcm4360 *bcm, u16 offset)
{
	objmem_select(bcm, D11_OBJ_SHM, offset / sizeof(u32), 0);

	return offset & sizeof(u16) ? D11_OBJ_DATA_HIGH : D11_OBJ_DATA;
}

/**
 * bcm4360_shm_read() - read from the shared memory
 * @bcm: the device
 * @offset: offset in bytes, a multiple of 2
 *
 * Return: the 16 bit word at @offset.
 */
u16 bcm4360_shm_read(struct bcm4360 *bcm, u16 offset)
{
	u16 value;

	spin_lock_bh(&bcm->objmem_lock);
	value = bcma_read16(bcm->core, shm_select(bcm, offset));
	spin_unlock_bh(&bcm->objmem_lock);

	return value;
}

/**
 * bcm4360_shm_write() - write to the shared memory
 * @bcm: the device
 * @offset: offset in bytes, a multiple of 2
 * @value: value for the 16 bit word at @offset
 */
void bcm4360_shm_write(struct bcm4360 *bcm, u16 offset, u16 value)
{
	spin_lock_bh(&bcm->objmem_lock);
	bcma_write16(bcm->core, shm_select(bcm, offset), value);
	spin_unlock_bh(&bcm->objmem_lock);
}

/**
 * bcm4360_scr_read() - read a scratch register
 * @bcm: the device
 * @index: number of the register
 *
 * Return: value of the register.
 */
u32 bcm4360_scr_read(struct bcm4360 *bcm, u16 index)
{
	u32 value;

	spin_lock_bh(&bcm->objmem_lock);
	objmem_select(bcm, D11_OBJ_SCR, index, 0);
	value = bcma_read32(bcm->core, D11_OBJ_DATA);
	spin_unlock_bh(&bcm->objmem_lock);

	return value;
}

/**
 * bcm4360_scr_write() - write a scratch register
 * @bcm: the device
 * @index: number of the register
 * @value: new value
 */
void bcm4360_scr_write(struct bcm4360 *bcm, u16 index, u32 value)
{
	spin_lock_bh(&bcm->objmem_lock);
	objmem_select(bcm, D11_OBJ_SCR, index, 0);
	bcma_write32(bcm->core, D11_OBJ_DATA, value);
	spin_unlock_bh(&bcm->objmem_lock);
}

/**
 * bcm4360_amt_clear() - remove all entries from the address match table
 * @bcm: the device
 *
 * Both words of an entry have to be read before they are written.
 */
void bcm4360_amt_clear(struct bcm4360 *bcm)
{
	unsigned int i;

	for (i = 0; i < D11_AMT_WORDS; i += 2) {
		spin_lock_bh(&bcm->objmem_lock);
		objmem_select(bcm, D11_OBJ_AMT, i, 0);
		bcma_read32(bcm->core, D11_OBJ_DATA);
		objmem_select(bcm, D11_OBJ_AMT, i + 1, 0);
		bcma_read32(bcm->core, D11_OBJ_DATA);

		objmem_select(bcm, D11_OBJ_AMT, i, 0);
		bcma_write32(bcm->core, D11_OBJ_DATA, 0);
		objmem_select(bcm, D11_OBJ_AMT, i + 1, 0);
		bcma_write32(bcm->core, D11_OBJ_DATA, 0);
		spin_unlock_bh(&bcm->objmem_lock);
	}
}

/**
 * bcm4360_ucode_write() - write the microcode
 * @bcm: the device; its microcode processor must be stopped
 */
void bcm4360_ucode_write(struct bcm4360 *bcm)
{
	const __le32 *ucode = bcm->fw.ucode;
	size_t words = bcm->fw.ucode_words;
	size_t i, end;

	for (i = 0; i < words; ) {
		end = min(i + UCODE_CHUNK_WORDS, words);

		spin_lock_bh(&bcm->objmem_lock);
		objmem_select(bcm, D11_OBJ_UCODE, i, D11_OBJ_ADDR_AUTOINC);
		for (; i < end; i++)
			bcma_write32(bcm->core, D11_OBJ_DATA,
				     le32_to_cpu(ucode[i]));
		spin_unlock_bh(&bcm->objmem_lock);
	}
}

/**
 * bcm4360_initvals_write() - write a table of initial values
 * @bcm: the device
 * @table: the table
 *
 * The tables use the object memory registers, hence the lock.
 */
void bcm4360_initvals_write(struct bcm4360 *bcm,
			    const struct bcm4360_initvals *table)
{
	const struct bcm4360_initval *iv;
	size_t i;
	u16 reg;
	u32 val;

	spin_lock_bh(&bcm->objmem_lock);
	for (i = 0; i < table->num; i++) {
		iv = &table->entry[i];
		reg = le16_to_cpu(iv->reg);
		val = le32_to_cpu(iv->value);

		if (le16_to_cpu(iv->width) == sizeof(u32))
			bcma_write32(bcm->core, reg, val);
		else
			bcma_write16(bcm->core, reg, val);
	}
	spin_unlock_bh(&bcm->objmem_lock);
}
