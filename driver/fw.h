/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Firmware file
 *
 * The file is written by tools/bcm4360-fwcut.py. All numbers are little
 * endian. It starts with &struct bcm4360_fw_header and an array of
 * &struct bcm4360_fw_section. The sections can follow in any order, each of
 * them aligned to four bytes. The file has exactly one section of each type.
 *
 * A change that an older driver would misread needs a new format version.
 */

#ifndef BCM4360_FW_H
#define BCM4360_FW_H

#include <linux/build_bug.h>
#include <linux/types.h>

struct device;
struct firmware;

#define BCM4360_FW_MAGIC		"BCM4360"	/* with the final NUL */
#define BCM4360_FW_VERSION		1
#define BCM4360_FW_MAX_UCODE_SIZE	0x10000

/**
 * struct bcm4360_fw_header - start of the firmware file
 * @magic: %BCM4360_FW_MAGIC
 * @crc: CRC-32 (IEEE 802.3) of everything that follows this field
 * @size: size of the file in bytes
 * @version: format version, %BCM4360_FW_VERSION
 * @core_rev: revision of the 802.11 core that the contents are for
 * @num_sections: number of entries in the section array
 */
struct bcm4360_fw_header {
	u8 magic[8];
	__le32 crc;
	__le32 size;
	__le16 version;
	__le16 core_rev;
	__le32 num_sections;
} __packed;
static_assert(sizeof(struct bcm4360_fw_header) == 24);

/**
 * enum bcm4360_fw_section_type - contents of a section
 * @BCM4360_FW_UCODE: microcode, an array of 32 bit words
 * @BCM4360_FW_INITVALS: initial values for all bands, an array of
 *	&struct bcm4360_initval
 * @BCM4360_FW_BAND_INITVALS: initial values to write after a change of band,
 *	an array of &struct bcm4360_initval
 * @BCM4360_FW_NUM_SECTIONS: number of section types
 */
enum bcm4360_fw_section_type {
	BCM4360_FW_UCODE,
	BCM4360_FW_INITVALS,
	BCM4360_FW_BAND_INITVALS,
	BCM4360_FW_NUM_SECTIONS,
};

/**
 * struct bcm4360_fw_section - entry of the section array
 * @type: see &enum bcm4360_fw_section_type
 * @offset: offset of the contents from the start of the file, in bytes
 * @size: size of the contents in bytes
 */
struct bcm4360_fw_section {
	__le32 type;
	__le32 offset;
	__le32 size;
} __packed;
static_assert(sizeof(struct bcm4360_fw_section) == 12);

#define BCM4360_INITVAL_END		0xffff

/**
 * struct bcm4360_initval - one register write
 * @reg: register of the 802.11 core; %BCM4360_INITVAL_END ends the table
 * @width: width of the register in bytes, 2 or 4
 * @value: value to write
 */
struct bcm4360_initval {
	__le16 reg;
	__le16 width;
	__le32 value;
} __packed;
static_assert(sizeof(struct bcm4360_initval) == 8);

/**
 * struct bcm4360_initvals - checked table of initial values
 * @entry: the register writes
 * @num: number of register writes, without the end marker
 */
struct bcm4360_initvals {
	const struct bcm4360_initval *entry;
	size_t num;
};

/**
 * struct bcm4360_fw - checked firmware
 * @file: the file that the other members point into
 * @ucode: microcode
 * @ucode_words: size of the microcode in 32 bit words
 * @common: initial values for all bands
 * @band: initial values to write after a change of band
 */
struct bcm4360_fw {
	const struct firmware *file;
	const __le32 *ucode;
	size_t ucode_words;
	struct bcm4360_initvals common;
	struct bcm4360_initvals band;
};

int bcm4360_fw_parse(const u8 *data, size_t size, unsigned int core_rev,
		     struct bcm4360_fw *fw);
int bcm4360_fw_request(struct device *dev, unsigned int core_rev,
		       struct bcm4360_fw *fw);
void bcm4360_fw_release(struct bcm4360_fw *fw);

#endif /* BCM4360_FW_H */
