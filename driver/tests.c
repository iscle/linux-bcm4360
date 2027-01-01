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

#include "bcm4360.h"
#include "fw.h"
#include "srom.h"

#define SROM11_WORDS		234
#define SROM_SIGNATURE		0x40
#define SROM11_SIGNATURE	0x0634

#define CORE_REV		42

/*
 * The last word of an image holds the revision and the CRC. The values in the
 * tests are constants that were calculated outside of the kernel, so that the
 * tests do not repeat a mistake of the driver.
 */

static __le16 *srom_create(struct kunit *test, size_t words)
{
	__le16 *image = kunit_kcalloc(test, BCM4360_SROM_MAX_WORDS,
				      sizeof(*image), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, image);
	if (words > SROM_SIGNATURE)
		image[SROM_SIGNATURE] = cpu_to_le16(SROM11_SIGNATURE);

	return image;
}

static struct bcm4360_board *board_create(struct kunit *test)
{
	struct bcm4360_board *board = kunit_kzalloc(test, sizeof(*board),
						    GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, board);

	return board;
}

static void srom_image_words_test(struct kunit *test)
{
	static const struct {
		u16 signature;
		int words;
	} cases[] = {
		{ 0x5372, 220 },
		{ 0x0634, 234 },
		{ 0x8888, 512 },
		{ 0x9999, 1024 },
		{ 0x0000, 64 },
		{ 0xffff, 64 },
	};
	__le16 *image = srom_create(test, SROM11_WORDS);
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		image[SROM_SIGNATURE] = cpu_to_le16(cases[i].signature);
		KUNIT_EXPECT_EQ(test, bcm4360_srom_image_words(image),
				cases[i].words);
	}

	image[SROM_SIGNATURE] = cpu_to_le16(SROM11_SIGNATURE);
	image[0] = cpu_to_le16(0xffff);
	KUNIT_EXPECT_EQ(test, bcm4360_srom_image_words(image), -ENODATA);
}

static void srom_decode_test(struct kunit *test)
{
	static const struct {
		u8 word;
		u16 value;
	} contents[] = {
		{ 0x02, 0x0117 },
		{ 0x40, 0x0634 },
		{ 0x42, 0x5678 },
		{ 0x43, 0x1234 },
		{ 0x44, 0x4321 },
		{ 0x45, 0x8765 },
		{ 0x46, 0x0100 },
		{ 0x48, 0x0211 },
		{ 0x49, 0x2233 },
		{ 0x4a, 0x4455 },
		{ 0x54, 0x0273 },
		{ 0x55, 0x1b95 },
		{ 0x56, 0x0096 },
		{ 0x58, 0xab23 },
		{ 0x5a, 0x9c40 },
		{ 0x6b, 0x0004 },
		{ 0x98, 0xae00 },
		{ 0x99, 0x00cb },
		{ 0xb6, 0x1111 },
		{ 0xb7, 0x2222 },
		{ 0xbe, 0x3333 },
		{ 0xbf, 0x4444 },
		{ 0xc6, 0x5555 },
		{ 0xc9, 0x8000 },
		{ 0xe3, 0xf0bf },
		{ 0xe4, 0xfc21 },
		{ 0xe7, 0x08c5 },
		{ 0xe9, 0x990b },
	};
	static const u8 mac[ETH_ALEN] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
	struct bcm4360_board *board = board_create(test);
	__le16 *image = srom_create(test, SROM11_WORDS);
	const struct bcm4360_board_chain *chain;
	const struct bcm4360_board_fem_rx *rx;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(contents); i++)
		image[contents[i].word] = cpu_to_le16(contents[i].value);

	KUNIT_ASSERT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			0);

	KUNIT_EXPECT_EQ(test, board->revision, 11);
	KUNIT_EXPECT_EQ(test, board->board_type, 0x0117);
	KUNIT_EXPECT_EQ(test, board->boardflags, 0x12345678);
	KUNIT_EXPECT_EQ(test, board->boardflags2, 0x87654321);
	KUNIT_EXPECT_EQ(test, board->boardflags3, 0x100);
	KUNIT_EXPECT_MEMEQ(test, board->il0mac, mac, sizeof(mac));
	KUNIT_EXPECT_EQ(test, board->txchain, 3);
	KUNIT_EXPECT_EQ(test, board->rxchain, 7);
	KUNIT_EXPECT_EQ(test, board->antswitch, 2);
	KUNIT_EXPECT_EQ(test, board->fem_2g.extpa_gain, 2);
	KUNIT_EXPECT_EQ(test, board->fem_2g.pdet_gain, 25);
	KUNIT_EXPECT_TRUE(test, board->fem_2g.tssi_two_range);
	KUNIT_EXPECT_EQ(test, board->fem_5g.extpa_gain, 3);
	KUNIT_EXPECT_EQ(test, board->fem_5g.pdet_gain, 9);
	KUNIT_EXPECT_FALSE(test, board->fem_5g.tssi_two_range);
	KUNIT_EXPECT_EQ(test, board->fem_ctrl, 3);
	KUNIT_EXPECT_EQ(test, board->rawtempsense, 0x123);
	KUNIT_EXPECT_EQ(test, board->xtal_khz, 40000);
	KUNIT_EXPECT_EQ(test, board->subband5g_version, 4);
	KUNIT_EXPECT_TRUE(test, board->x14_usi);

	KUNIT_EXPECT_EQ(test, board->chain[0].rxgainerr2ga, 0x3f);
	KUNIT_EXPECT_EQ(test, board->chain[1].rxgainerr2ga, 0x02);
	KUNIT_EXPECT_EQ(test, board->chain[0].rxgainerr5ga[0], 0x21);
	KUNIT_EXPECT_EQ(test, board->chain[1].rxgainerr5ga[0], 0x10);
	KUNIT_EXPECT_EQ(test, board->chain[1].rxgainerr5ga[3], 0x03);

	chain = &board->chain[2];
	KUNIT_EXPECT_EQ(test, chain->rxgainerr2ga, 0x1e);
	KUNIT_EXPECT_EQ(test, chain->rxgainerr5ga[0], 0x1f);

	rx = &chain->fem_rx[BCM4360_FEM_RX_2G];
	KUNIT_EXPECT_EQ(test, rx->lna_gain, 3);
	KUNIT_EXPECT_EQ(test, rx->tr_isolation, 9);
	KUNIT_EXPECT_TRUE(test, rx->lna_bypass);
	rx = &chain->fem_rx[BCM4360_FEM_RX_5G_HIGH];
	KUNIT_EXPECT_EQ(test, rx->lna_gain, 6);
	KUNIT_EXPECT_EQ(test, rx->tr_isolation, 5);
	KUNIT_EXPECT_TRUE(test, rx->lna_bypass);
}

static void srom_absent_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);
	__le16 *image = srom_create(test, SROM11_WORDS);

	image[0x54] = cpu_to_le16(0xffff);
	image[0x5a] = cpu_to_le16(0xffff);
	image[SROM11_WORDS - 1] = cpu_to_le16(0x180b);

	KUNIT_ASSERT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			0);
	KUNIT_EXPECT_EQ(test, board->txchain, 0);
	KUNIT_EXPECT_EQ(test, board->rxchain, 0);
	KUNIT_EXPECT_EQ(test, board->antswitch, 0);
	KUNIT_EXPECT_EQ(test, board->xtal_khz, 0);
}

static void srom_malformed_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);
	__le16 *image = srom_create(test, SROM11_WORDS);
	unsigned int i;

	image[SROM11_WORDS - 1] = cpu_to_le16(0xdb0b);

	/* Wrong sizes */
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, 0, board), -EINVAL);
	KUNIT_EXPECT_EQ(test,
			bcm4360_srom_parse(image, BCM4360_SROM_MAX_WORDS + 1,
					   board), -EINVAL);
	KUNIT_EXPECT_EQ(test,
			bcm4360_srom_parse(image, SROM11_WORDS - 1, board),
			-EBADMSG);

	/* One wrong bit anywhere */
	for (i = 0; i < SROM11_WORDS * 16; i++) {
		image[i / 16] ^= cpu_to_le16(BIT(i % 16));
		KUNIT_EXPECT_EQ(test,
				bcm4360_srom_parse(image, SROM11_WORDS, board),
				-EBADMSG);
		image[i / 16] ^= cpu_to_le16(BIT(i % 16));
	}
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			0);

	/* A correct CRC, but the signature is that of another layout */
	image[SROM_SIGNATURE] = cpu_to_le16(0x5372);
	image[SROM11_WORDS - 1] = cpu_to_le16(0x8c0b);
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			-EINVAL);
}

static void srom_revision_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);
	__le16 *image = srom_create(test, SROM11_WORDS);

	image[SROM11_WORDS - 1] = cpu_to_le16(0xb00c);
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			-EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, board->revision, 12);

	image[63] = cpu_to_le16(0x1103);
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, 64, board),
			-EOPNOTSUPP);
	KUNIT_EXPECT_EQ(test, board->revision, 3);

	/* Too short for the revision that it claims to have */
	image[63] = cpu_to_le16(0x5b0b);
	KUNIT_EXPECT_EQ(test, bcm4360_srom_parse(image, 64, board), -EINVAL);
}

static void board_fem_data_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);

	KUNIT_EXPECT_TRUE(test, bcm4360_board_has_fem_data(board));
	board->boardflags3 = BIT(8);
	KUNIT_EXPECT_FALSE(test, bcm4360_board_has_fem_data(board));
}

static struct kunit_case srom_cases[] = {
	KUNIT_CASE(srom_image_words_test),
	KUNIT_CASE(srom_decode_test),
	KUNIT_CASE(srom_absent_test),
	KUNIT_CASE(srom_malformed_test),
	KUNIT_CASE(srom_revision_test),
	KUNIT_CASE(board_fem_data_test),
	{ }
};

static struct kunit_suite srom_suite = {
	.name = "bcm4360-srom",
	.test_cases = srom_cases,
};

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

static void tsf_clk_frac_test(struct kunit *test)
{
	/* 960.0098 MHz, the setting of the driver */
	KUNIT_EXPECT_EQ(test, bcm4360_tsf_clk_frac(0xc31, 0x100e), 0x66662);
	/* 960 MHz, without fraction and with the fraction turned off */
	KUNIT_EXPECT_EQ(test, bcm4360_tsf_clk_frac(0xc31, 0), 0x66666);
	KUNIT_EXPECT_EQ(test, bcm4360_tsf_clk_frac(0xc01, 0x100e), 0x66666);
	/* PLL stopped, device gone */
	KUNIT_EXPECT_EQ(test, bcm4360_tsf_clk_frac(0, 0), 0);
	KUNIT_EXPECT_EQ(test, bcm4360_tsf_clk_frac(0x31, 1), 0);
}

static struct kunit_case clock_cases[] = {
	KUNIT_CASE(tsf_clk_frac_test),
	{ }
};

static struct kunit_suite clock_suite = {
	.name = "bcm4360-clock",
	.test_cases = clock_cases,
};

kunit_test_suites(&srom_suite, &fw_suite, &clock_suite);

MODULE_DESCRIPTION("KUnit tests for the BCM4360 driver");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("EXPORTED_FOR_KUNIT_TESTING");
