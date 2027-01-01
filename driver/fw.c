// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Loading and checking of the firmware file
 *
 * This file does not access the hardware.
 */

#include <linux/align.h>
#include <linux/crc32.h>
#include <linux/dev_printk.h>
#include <linux/errno.h>
#include <linux/export.h>
#include <linux/firmware.h>
#include <linux/module.h>
#include <linux/overflow.h>
#include <linux/string.h>
#include <kunit/visibility.h>

#include "fw.h"
#include "regs.h"

#define BCM4360_FW_NAME		"bcm4360/core42.fw"
MODULE_FIRMWARE(BCM4360_FW_NAME);

/* Registers below this one belong to the interrupt and timer setup */
#define INITVAL_FIRST_REG	0x100

static int fw_parse_initvals(const u8 *data, size_t size,
			     struct bcm4360_initvals *table)
{
	const struct bcm4360_initval *entry = (const void *)data;
	size_t num = size / sizeof(*entry);
	unsigned int reg, width;
	size_t i;

	if (!num || size % sizeof(*entry))
		return -EINVAL;

	num--;
	if (le16_to_cpu(entry[num].reg) != BCM4360_INITVAL_END)
		return -EINVAL;

	for (i = 0; i < num; i++) {
		reg = le16_to_cpu(entry[i].reg);
		width = le16_to_cpu(entry[i].width);

		if (width != sizeof(u16) && width != sizeof(u32))
			return -EINVAL;
		if (reg < INITVAL_FIRST_REG || reg > D11_REG_SPACE - width ||
		    !IS_ALIGNED(reg, width))
			return -EINVAL;
	}

	table->entry = entry;
	table->num = num;

	return 0;
}

static int fw_parse_ucode(const u8 *data, size_t size, struct bcm4360_fw *fw)
{
	if (!size || size > BCM4360_FW_MAX_UCODE_SIZE ||
	    size % sizeof(*fw->ucode))
		return -EINVAL;

	fw->ucode = (const __le32 *)data;
	fw->ucode_words = size / sizeof(*fw->ucode);

	return 0;
}

static int fw_parse_section(const u8 *data, size_t size, u32 type,
			    struct bcm4360_fw *fw)
{
	switch (type) {
	case BCM4360_FW_UCODE:
		return fw_parse_ucode(data, size, fw);
	case BCM4360_FW_INITVALS:
		return fw_parse_initvals(data, size, &fw->common);
	case BCM4360_FW_BAND_INITVALS:
		return fw_parse_initvals(data, size, &fw->band);
	default:
		return -EINVAL;
	}
}

/**
 * bcm4360_fw_parse() - check a firmware file and find its parts
 * @data: contents of the file, aligned to at least four bytes
 * @size: size of the file in bytes
 * @core_rev: revision of the 802.11 core that the firmware has to match
 * @fw: result, points into @data. Not valid if the function fails.
 *
 * Return: 0, -EINVAL if the file is malformed, -EBADMSG if its checksum is
 * wrong, or -EOPNOTSUPP if it has another format version or is for another
 * core.
 */
int bcm4360_fw_parse(const u8 *data, size_t size, unsigned int core_rev,
		     struct bcm4360_fw *fw)
{
	const struct bcm4360_fw_header *hdr = (const void *)data;
	const size_t crc_start = offsetofend(struct bcm4360_fw_header, crc);
	const struct bcm4360_fw_section *section;
	u32 type, offset, len, seen = 0;
	unsigned int i;
	int err;

	if (size < sizeof(*hdr))
		return -EINVAL;
	if (memcmp(hdr->magic, BCM4360_FW_MAGIC, sizeof(hdr->magic)))
		return -EINVAL;
	if (le16_to_cpu(hdr->version) != BCM4360_FW_VERSION)
		return -EOPNOTSUPP;
	if (le32_to_cpu(hdr->size) != size)
		return -EINVAL;
	if ((crc32_le(~0, data + crc_start, size - crc_start) ^ ~0) !=
	    le32_to_cpu(hdr->crc))
		return -EBADMSG;
	if (le16_to_cpu(hdr->core_rev) != core_rev)
		return -EOPNOTSUPP;

	if (le32_to_cpu(hdr->num_sections) != BCM4360_FW_NUM_SECTIONS ||
	    size - sizeof(*hdr) < BCM4360_FW_NUM_SECTIONS * sizeof(*section))
		return -EINVAL;

	section = (const void *)(hdr + 1);
	for (i = 0; i < BCM4360_FW_NUM_SECTIONS; i++) {
		type = le32_to_cpu(section[i].type);
		offset = le32_to_cpu(section[i].offset);
		len = le32_to_cpu(section[i].size);

		if (type >= BCM4360_FW_NUM_SECTIONS || seen & BIT(type))
			return -EINVAL;
		seen |= BIT(type);

		if (!IS_ALIGNED(offset, sizeof(u32)) ||
		    range_overflows_t(size_t, offset, len, size))
			return -EINVAL;

		err = fw_parse_section(data + offset, len, type, fw);
		if (err)
			return err;
	}

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_fw_parse);

/**
 * bcm4360_fw_request() - load the firmware file
 * @dev: device that needs the firmware
 * @core_rev: revision of the 802.11 core
 * @fw: result, to be freed with bcm4360_fw_release()
 *
 * Return: 0 or a negative error code, which has been reported.
 */
int bcm4360_fw_request(struct device *dev, unsigned int core_rev,
		       struct bcm4360_fw *fw)
{
	int err;

	err = request_firmware(&fw->file, BCM4360_FW_NAME, dev);
	if (err)
		return dev_err_probe(dev, err,
				     "cannot load firmware %s, create it with bcm4360-fwcut\n",
				     BCM4360_FW_NAME);

	err = bcm4360_fw_parse(fw->file->data, fw->file->size, core_rev, fw);
	if (err) {
		bcm4360_fw_release(fw);
		return dev_err_probe(dev, err, "firmware %s is not usable\n",
				     BCM4360_FW_NAME);
	}

	return 0;
}

/**
 * bcm4360_fw_release() - free the firmware file
 * @fw: firmware loaded by bcm4360_fw_request()
 */
void bcm4360_fw_release(struct bcm4360_fw *fw)
{
	release_firmware(fw->file);
	memset(fw, 0, sizeof(*fw));
}
