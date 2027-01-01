// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * KUnit tests for the parts that do not access the hardware
 */

#include <linux/crc32.h>
#include <linux/module.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <kunit/test.h>

#include "fw.h"

#define CORE_REV		42

#define TEST_UCODE_WORDS	4
#define TEST_NUM_INITVALS	2

/* A complete firmware file */
struct fw_image {
	struct bcm4360_fw_header hdr;
	struct bcm4360_fw_section section[BCM4360_FW_NUM_SECTIONS];
	__le32 ucode[TEST_UCODE_WORDS];
	struct bcm4360_initval common[TEST_NUM_INITVALS + 1];
	struct bcm4360_initval band_end;
};

static void fw_finish(struct fw_image *image)
{
	const size_t start = offsetofend(struct bcm4360_fw_header, crc);

	image->hdr.crc = cpu_to_le32(~crc32_le(~0, (const u8 *)image + start,
					       sizeof(*image) - start));
}

static void fw_set_section(struct fw_image *image, unsigned int type,
			   size_t offset, size_t size)
{
	image->section[type].type = cpu_to_le32(type);
	image->section[type].offset = cpu_to_le32(offset);
	image->section[type].size = cpu_to_le32(size);
}

static void fw_fill(struct fw_image *image)
{
	unsigned int i;

	memset(image, 0, sizeof(*image));
	memcpy(image->hdr.magic, BCM4360_FW_MAGIC, sizeof(image->hdr.magic));
	image->hdr.size = cpu_to_le32(sizeof(*image));
	image->hdr.version = cpu_to_le16(BCM4360_FW_VERSION);
	image->hdr.core_rev = cpu_to_le16(CORE_REV);
	image->hdr.num_sections = cpu_to_le32(BCM4360_FW_NUM_SECTIONS);

	fw_set_section(image, BCM4360_FW_UCODE,
		       offsetof(struct fw_image, ucode), sizeof(image->ucode));
	fw_set_section(image, BCM4360_FW_INITVALS,
		       offsetof(struct fw_image, common),
		       sizeof(image->common));
	fw_set_section(image, BCM4360_FW_BAND_INITVALS,
		       offsetof(struct fw_image, band_end),
		       sizeof(image->band_end));

	for (i = 0; i < TEST_UCODE_WORDS; i++)
		image->ucode[i] = cpu_to_le32(i);
	image->common[0].reg = cpu_to_le16(0x160);
	image->common[0].width = cpu_to_le16(4);
	image->common[0].value = cpu_to_le32(0x12345678);
	image->common[1].reg = cpu_to_le16(0xffe);
	image->common[1].width = cpu_to_le16(2);
	image->common[2].reg = cpu_to_le16(BCM4360_INITVAL_END);
	image->band_end.reg = cpu_to_le16(BCM4360_INITVAL_END);
	fw_finish(image);
}

static struct fw_image *fw_create(struct kunit *test)
{
	struct fw_image *image = kunit_kzalloc(test, sizeof(*image),
					       GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, image);
	fw_fill(image);

	return image;
}

static int fw_try(const struct fw_image *image, size_t size)
{
	struct bcm4360_fw fw = {};

	return bcm4360_fw_parse((const u8 *)image, size, CORE_REV, &fw);
}

static void fw_valid_test(struct kunit *test)
{
	struct fw_image *image = fw_create(test);
	struct bcm4360_fw fw = {};

	KUNIT_ASSERT_EQ(test,
			bcm4360_fw_parse((const u8 *)image, sizeof(*image),
					 CORE_REV, &fw), 0);
	KUNIT_EXPECT_PTR_EQ(test, fw.ucode, (const __le32 *)image->ucode);
	KUNIT_EXPECT_EQ(test, fw.ucode_words, TEST_UCODE_WORDS);
	KUNIT_EXPECT_PTR_EQ(test, fw.common.entry,
			    (const struct bcm4360_initval *)image->common);
	KUNIT_EXPECT_EQ(test, fw.common.num, TEST_NUM_INITVALS);
	KUNIT_EXPECT_EQ(test, fw.band.num, 0);
}

static void fw_truncated_test(struct kunit *test)
{
	struct fw_image *image = fw_create(test);
	size_t size;

	for (size = 0; size < sizeof(*image); size++)
		KUNIT_EXPECT_EQ(test, fw_try(image, size), -EINVAL);

	/* Sizes that agree, but leave no room for the section array */
	image->hdr.size = cpu_to_le32(sizeof(image->hdr));
	image->hdr.crc = cpu_to_le32(~crc32_le(~0, (const u8 *)image + 12,
					       sizeof(image->hdr) - 12));
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(image->hdr)), -EINVAL);
}

static void fw_header_test(struct kunit *test)
{
	struct fw_image *image = fw_create(test);

	image->hdr.magic[0] ^= 1;
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);

	fw_fill(image);
	image->hdr.version = cpu_to_le16(BCM4360_FW_VERSION + 1);
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EOPNOTSUPP);

	fw_fill(image);
	image->hdr.core_rev = cpu_to_le16(CORE_REV + 1);
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EOPNOTSUPP);

	fw_fill(image);
	image->ucode[0] ^= cpu_to_le32(1);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EBADMSG);

	fw_fill(image);
	image->hdr.num_sections = cpu_to_le32(BCM4360_FW_NUM_SECTIONS + 1);
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);

	fw_fill(image);
	image->hdr.num_sections = cpu_to_le32(U32_MAX);
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);
}

static void fw_section_test(struct kunit *test)
{
	static const struct {
		u32 type;
		u32 offset;
		u32 size;
	} cases[] = {
		/* unknown and repeated types */
		{ BCM4360_FW_NUM_SECTIONS, 0, 16 },
		{ U32_MAX, 0, 16 },
		{ BCM4360_FW_INITVALS, offsetof(struct fw_image, common), 24 },
		/* outside of the file */
		{ BCM4360_FW_UCODE, sizeof(struct fw_image), 4 },
		{ BCM4360_FW_UCODE, sizeof(struct fw_image) - 4, 8 },
		{ BCM4360_FW_UCODE, U32_MAX - 3, 8 },
		{ BCM4360_FW_UCODE, 4, U32_MAX - 3 },
		/* alignment and size */
		{ BCM4360_FW_UCODE, 2, 16 },
		{ BCM4360_FW_UCODE, 0, 15 },
		{ BCM4360_FW_UCODE, 0, 0 },
	};
	struct fw_image *image = fw_create(test);
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		fw_fill(image);
		image->section[0].type = cpu_to_le32(cases[i].type);
		image->section[0].offset = cpu_to_le32(cases[i].offset);
		image->section[0].size = cpu_to_le32(cases[i].size);
		fw_finish(image);
		KUNIT_EXPECT_EQ_MSG(test, fw_try(image, sizeof(*image)),
				    -EINVAL, "case %u", i);
	}
}

static void fw_initvals_test(struct kunit *test)
{
	static const struct {
		u16 reg;
		u16 width;
	} cases[] = {
		{ 0x160, 0 },
		{ 0x160, 1 },
		{ 0x160, 8 },
		{ 0x162, 4 },
		{ 0x161, 2 },
		{ 0x0fe, 2 },
		{ 0x1000, 2 },
		{ 0xfffe, 2 },
		/* the table ends too early */
		{ BCM4360_INITVAL_END, 2 },
	};
	struct fw_image *image = fw_create(test);
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		fw_fill(image);
		image->common[0].reg = cpu_to_le16(cases[i].reg);
		image->common[0].width = cpu_to_le16(cases[i].width);
		fw_finish(image);
		KUNIT_EXPECT_EQ_MSG(test, fw_try(image, sizeof(*image)),
				    -EINVAL, "case %u", i);
	}

	/* No end marker */
	fw_fill(image);
	image->common[2] = image->common[0];
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);

	/* Not a multiple of the record size, and empty */
	fw_fill(image);
	image->section[BCM4360_FW_INITVALS].size =
		cpu_to_le32(sizeof(image->common) - 4);
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);
	image->section[BCM4360_FW_INITVALS].size = 0;
	fw_finish(image);
	KUNIT_EXPECT_EQ(test, fw_try(image, sizeof(*image)), -EINVAL);
}

static void fw_ucode_size_test(struct kunit *test)
{
	const size_t start = offsetofend(struct bcm4360_fw_header, crc);
	const size_t size = sizeof(struct fw_image) + SZ_64K + sizeof(u32);
	struct bcm4360_fw fw = {};
	struct fw_image *image;
	unsigned int i;

	image = kunit_kzalloc(test, size, GFP_KERNEL);
	KUNIT_ASSERT_NOT_NULL(test, image);

	/* The largest microcode that fits, then one word more */
	for (i = 0; i < 2; i++) {
		fw_fill(image);
		image->hdr.size = cpu_to_le32(size);
		fw_set_section(image, BCM4360_FW_UCODE, sizeof(*image),
			       SZ_64K + i * sizeof(u32));
		image->hdr.crc =
			cpu_to_le32(~crc32_le(~0, (const u8 *)image + start,
					      size - start));
		KUNIT_EXPECT_EQ(test,
				bcm4360_fw_parse((const u8 *)image, size,
						 CORE_REV, &fw),
				i ? -EINVAL : 0);
	}
}

static struct kunit_case fw_cases[] = {
	KUNIT_CASE(fw_valid_test),
	KUNIT_CASE(fw_truncated_test),
	KUNIT_CASE(fw_header_test),
	KUNIT_CASE(fw_section_test),
	KUNIT_CASE(fw_initvals_test),
	KUNIT_CASE(fw_ucode_size_test),
	{ }
};

static struct kunit_suite fw_suite = {
	.name = "bcm4360-fw",
	.test_cases = fw_cases,
};

kunit_test_suites(&fw_suite);

MODULE_DESCRIPTION("KUnit tests for the BCM4360 driver");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("EXPORTED_FOR_KUNIT_TESTING");
