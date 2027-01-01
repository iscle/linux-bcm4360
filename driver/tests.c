// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * KUnit tests for the parts that do not access the hardware
 */

#include <linux/crc32.h>
#include <linux/ieee80211.h>
#include <linux/module.h>
#include <linux/prandom.h>
#include <linux/sizes.h>
#include <linux/skbuff.h>
#include <linux/string.h>
#include <kunit/test.h>
#include <net/mac80211.h>

#include "bcm4360.h"
#include "chan.h"
#include "fw.h"
#include "phy_internal.h"
#include "rx.h"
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

/* Fields for the transmit power and the temperature */
static void srom_power_test(struct kunit *test)
{
	static const struct {
		u8 word;
		u16 value;
	} contents[] = {
		{ 0x40, 0x0634 }, { 0x51, 0x8204 }, { 0x52, 0x05ff },
		{ 0x53, 0x3fff }, { 0x57, 0x7803 }, { 0x5c, 0x4a28 },
		{ 0x64, 0x8032 }, { 0x65, 0x4321 }, { 0x66, 0x8765 },
		{ 0x68, 0xcba9 }, { 0x69, 0x0fed }, { 0x6c, 0xff4e },
		{ 0x6d, 0xff9c }, { 0x6e, 0x1964 }, { 0x6f, 0xfd44 },
		{ 0x72, 0x4650 }, { 0x73, 0x2854 }, { 0x74, 0x0001 },
		{ 0x77, 0x0002 }, { 0x7a, 0x0003 }, { 0x7d, 0x0004 },
		{ 0x7f, 0xfffb }, { 0x80, 0x004a }, { 0x81, 0x0032 },
		{ 0x83, 0xfd76 }, { 0x86, 0x524c }, { 0x87, 0x2748 },
		{ 0x93, 0x8000 }, { 0xa8, 0x3210 }, { 0xaa, 0x6542 },
		{ 0xab, 0xa987 }, { 0xae, 0x8642 }, { 0xaf, 0x0e42 },
		{ 0xb0, 0x1111 }, { 0xb1, 0x2222 }, { 0xb8, 0x3210 },
		{ 0xb9, 0x7654 }, { 0xc0, 0x5431 }, { 0xc1, 0x9876 },
		{ 0xc7, 0x00f7 }, { 0xc8, 0x5abc }, { 0xc9, 0x0001 },
		{ 0xca, 0x000d }, { 0xcd, 0x3000 }, { 0xcf, 0x0010 },
		{ 0xd1, 0x0020 }, { 0xe9, 0xca0b },
	};
	static const u8 maxpwr_5g[][BCM4360_NUM_5G_SUBBANDS] = {
		{ 80, 70, 84, 40 }, { 76, 82, 72, 39 },
	};
	struct bcm4360_board *board = board_create(test);
	__le16 *image = srom_create(test, SROM11_WORDS);
	const struct bcm4360_board_chain *chain = board->chain;
	const struct bcm4360_board_rates *rates = &board->rates;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(contents); i++)
		image[contents[i].word] = cpu_to_le16(contents[i].value);

	KUNIT_ASSERT_EQ(test, bcm4360_srom_parse(image, SROM11_WORDS, board),
			0);

	KUNIT_EXPECT_EQ(test, board->tempoffset, 3);
	KUNIT_EXPECT_EQ(test, board->temps_period, 10);
	KUNIT_EXPECT_EQ(test, board->temps_hysteresis, 4);
	KUNIT_EXPECT_EQ(test, board->pa_bw_version, 5);
	KUNIT_EXPECT_TRUE(test, board->pdet_offset_2g_unused);

	KUNIT_EXPECT_EQ(test, chain[0].antenna_gain_2g, 0x82);
	KUNIT_EXPECT_EQ(test, chain[1].antenna_gain_2g, 0x04);
	KUNIT_EXPECT_EQ(test, chain[0].antenna_gain_5g, 0xff);
	KUNIT_EXPECT_EQ(test, chain[1].antenna_gain_5g, 0x3f);
	KUNIT_EXPECT_EQ(test, chain[0].maxpwr_2g, 78);
	KUNIT_EXPECT_EQ(test, chain[1].maxpwr_2g, 74);
	KUNIT_EXPECT_MEMEQ(test, chain[0].maxpwr_5g, maxpwr_5g[0],
			   sizeof(maxpwr_5g[0]));
	KUNIT_EXPECT_MEMEQ(test, chain[1].maxpwr_5g, maxpwr_5g[1],
			   sizeof(maxpwr_5g[1]));
	KUNIT_EXPECT_EQ(test, chain[0].pa_2g[0], -100);
	KUNIT_EXPECT_EQ(test, chain[0].pa_2g[1], 6500);
	KUNIT_EXPECT_EQ(test, chain[0].pa_2g[2], -700);
	KUNIT_EXPECT_EQ(test, chain[1].pa_2g[0], 50);
	KUNIT_EXPECT_EQ(test, chain[1].pa_2g[2], -650);
	for (i = 0; i < BCM4360_NUM_5G_SUBBANDS; i++)
		KUNIT_EXPECT_EQ(test, chain[0].pa_5g[i][0], i + 1);
	KUNIT_EXPECT_EQ(test, chain[0].pa_5g[3][2], -5);
	KUNIT_EXPECT_EQ(test, chain[1].pa_5g[3][2], S16_MIN);

	KUNIT_EXPECT_EQ(test, chain[0].pdet_offset_2g_40m, 2);
	KUNIT_EXPECT_EQ(test, chain[1].pdet_offset_2g_40m, 3);
	KUNIT_EXPECT_EQ(test, chain[0].pdet_offset_cck, 7);
	KUNIT_EXPECT_EQ(test, chain[1].pdet_offset_cck, 15);
	KUNIT_EXPECT_EQ(test, chain[0].pdet_offset_5g_40m, 0x4321);
	KUNIT_EXPECT_EQ(test, chain[1].pdet_offset_5g_40m, 0x8765);
	KUNIT_EXPECT_EQ(test, chain[0].pdet_offset_5g_80m, 0xcba9);
	KUNIT_EXPECT_EQ(test, chain[1].pdet_offset_5g_80m, 0x0fed);

	KUNIT_EXPECT_EQ(test, rates->cck_2g, 0x3210);
	KUNIT_EXPECT_EQ(test, rates->ofdm_low_2g, 0x0e42);
	KUNIT_EXPECT_EQ(test, rates->ofdm_high_2g, 0x8642);
	KUNIT_EXPECT_EQ(test, rates->mcs_2g, 0xa9876542);
	KUNIT_EXPECT_EQ(test, rates->mcs_5g[0], 0x22221111);
	KUNIT_EXPECT_EQ(test, rates->mcs_5g[1], 0x76543210);
	KUNIT_EXPECT_EQ(test, rates->mcs_5g[2], 0x98765431);
	KUNIT_EXPECT_EQ(test, rates->mcs_low_5g[0], 0xabc);
	KUNIT_EXPECT_EQ(test, rates->mcs_low_5g[1], 0x001);
	KUNIT_EXPECT_EQ(test, rates->mcs_low_5g[2], 0x00d);
	KUNIT_EXPECT_EQ(test, rates->mcs89[0], 0x3000);
	KUNIT_EXPECT_EQ(test, rates->mcs89[1], 0x0010);
	KUNIT_EXPECT_EQ(test, rates->mcs89[2], 0x0020);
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
	KUNIT_CASE(srom_power_test),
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

/* A receive buffer with its header */
struct rx_image {
	struct bcm4360_rx_header hdr;
	u8 data[BCM4360_RX_BUF_SIZE - sizeof(struct bcm4360_rx_header)];
};

#define RX_TYPE_CCK		0
#define RX_TYPE_OFDM		1
#define RX_TYPE_HT		2
#define RX_TYPE_VHT		3
#define RX_PHY_VALID		0x0100	/* in receive status 2 */
#define RX_FCS_ERROR		0x0001	/* in receive status 1 */
#define RX_PADDED		0x0004	/* in receive status 1 */
#define RX_CHANNEL_6		0x1006
#define RX_CHANNEL_36		0xd024
#define RX_FRAME_LEN		100
#define RX_QOS_HDR_LEN		26

static struct bcm4360_rx *rx_create(struct kunit *test)
{
	struct bcm4360_rx *rx = kunit_kzalloc(test, sizeof(*rx), GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, rx);
	bcm4360_rx_init(rx);

	return rx;
}

/* A beacon without padding. The caller chooses the rate. */
static void rx_fill(struct rx_image *image, u8 type, u16 channel, u64 plcp)
{
	unsigned int i;

	memset(image, 0, sizeof(*image));
	image->hdr.len = cpu_to_le16(BCM4360_RX_PLCP_LEN + RX_FRAME_LEN +
				     FCS_LEN);
	image->hdr.phy_status0 = cpu_to_le16(type);
	image->hdr.rx_status2 = cpu_to_le16(RX_PHY_VALID);
	image->hdr.channel = cpu_to_le16(channel);
	image->hdr.power[0] = -50;
	image->hdr.power[1] = -60;
	for (i = 0; i < BCM4360_RX_PLCP_LEN; i++)
		image->data[i] = plcp >> (8 * i);
	image->data[BCM4360_RX_PLCP_LEN] = IEEE80211_STYPE_BEACON;
}

static struct rx_image *rx_image_create(struct kunit *test)
{
	struct rx_image *image = kunit_kzalloc(test, sizeof(*image),
					       GFP_KERNEL);

	KUNIT_ASSERT_NOT_NULL(test, image);

	return image;
}

static enum bcm4360_rx_result rx_try(struct bcm4360_rx *rx,
				     const struct rx_image *image,
				     struct bcm4360_rx_info *info)
{
	return bcm4360_rx_parse(rx, image, sizeof(*image), info);
}

static void rx_legacy_test(struct kunit *test)
{
	static const struct {
		u8 type;
		u16 channel;
		u8 plcp;
		int rate;	/* index in the band, or -1 */
	} cases[] = {
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x0a, 0 },
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x14, 1 },
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x37, 2 },
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x6e, 3 },
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x00, -1 },
		{ RX_TYPE_CCK, RX_CHANNEL_6, 0x3c, -1 },
		{ RX_TYPE_CCK, RX_CHANNEL_36, 0x0a, -1 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0b, 4 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0f, 5 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0a, 6 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0e, 7 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x09, 8 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0d, 9 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x08, 10 },
		{ RX_TYPE_OFDM, RX_CHANNEL_6, 0x0c, 11 },
		{ RX_TYPE_OFDM, RX_CHANNEL_36, 0x0b, 0 },
		{ RX_TYPE_OFDM, RX_CHANNEL_36, 0x0c, 7 },
	};
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		rx_fill(image, cases[i].type, cases[i].channel, cases[i].plcp);
		if (cases[i].rate < 0) {
			KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info),
					BCM4360_RX_RATE);
			continue;
		}
		KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
		KUNIT_EXPECT_EQ(test, (u32)info.status.encoding, RX_ENC_LEGACY);
		KUNIT_EXPECT_EQ(test, info.status.rate_idx, cases[i].rate);
		KUNIT_EXPECT_EQ(test, info.status.flag, RX_FLAG_MACTIME_START);
	}

	rx_fill(image, RX_TYPE_CCK, RX_CHANNEL_6, 0x14);
	image->hdr.phy_status0 |= cpu_to_le16(0x80);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, info.status.enc_flags, RX_ENC_FLAG_SHORTPRE);
	KUNIT_EXPECT_EQ(test, (u32)info.status.freq, 2437);
	KUNIT_EXPECT_EQ(test, info.status.band, NL80211_BAND_2GHZ);
	KUNIT_EXPECT_EQ(test, info.offset, sizeof(image->hdr) + 6);
	KUNIT_EXPECT_EQ(test, info.len, RX_FRAME_LEN);
	KUNIT_EXPECT_EQ(test, info.power.chain[1], -60);
}

static void rx_ht_test(struct kunit *test)
{
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	unsigned int i;

	/* MCS 15, 40 MHz, length 110, one STBC stream, LDPC, short GI */
	rx_fill(image, RX_TYPE_HT, RX_CHANNEL_36, 0xd7006e8f);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, (u32)info.status.encoding, RX_ENC_HT);
	KUNIT_EXPECT_EQ(test, info.status.rate_idx, 15);
	KUNIT_EXPECT_EQ(test, (u32)info.status.bw, RATE_INFO_BW_40);
	KUNIT_EXPECT_EQ(test, info.status.enc_flags,
			1 << RX_ENC_FLAG_STBC_SHIFT | RX_ENC_FLAG_LDPC |
			RX_ENC_FLAG_SHORT_GI);
	KUNIT_EXPECT_EQ(test, (u32)info.status.freq, 5180);
	KUNIT_EXPECT_FALSE(test, info.status.flag & RX_FLAG_AMPDU_DETAILS);

	/* MCS 31 is the last one, alone and at the start of an A-MPDU */
	for (i = 0; i < 2 * 128; i++) {
		rx_fill(image, RX_TYPE_HT, RX_CHANNEL_36,
			(i & 128 ? 0x0f006e00 : 0x07006e00) | (i & 127));
		KUNIT_EXPECT_EQ_MSG(test, rx_try(rx, image, &info),
				    (i & 127) < 32 ? BCM4360_RX_OK :
						     BCM4360_RX_RATE,
				    "MCS %u", i & 127);
	}
}

static void rx_vht_test(struct kunit *test)
{
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;

	/* 80 MHz, two streams, MCS 9, short GI, LDPC */
	rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36, 0x000295800406ULL);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, (u32)info.status.encoding, RX_ENC_VHT);
	KUNIT_EXPECT_EQ(test, (u32)info.status.bw, RATE_INFO_BW_80);
	KUNIT_EXPECT_EQ(test, info.status.nss, 2);
	KUNIT_EXPECT_EQ(test, info.status.rate_idx, 9);
	KUNIT_EXPECT_EQ(test, info.status.enc_flags,
			RX_ENC_FLAG_LDPC | RX_ENC_FLAG_SHORT_GI);

	/* The same with STBC has one spatial stream */
	rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36, 0x00029580040eULL);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, info.status.nss, 1);

	/* One stream cannot have STBC, and there is no MCS 10 */
	rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36, 0x00029580000eULL);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_RATE);
	rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36, 0x0002a5800406ULL);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_RATE);
}

/* The kernel must know the bit rate of each rate that is passed on */
static void rx_vht_rates_test(struct kunit *test)
{
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	unsigned int i, bw, nss, mcs, good = 0;
	struct bcm4360_rx_info info;
	struct rate_info rate;
	bool exists;

	for (i = 0; i < 4 * 8 * 16; i++) {
		bw = i % 4;
		nss = i / 4 % 8 + 1;
		mcs = i / 32;
		exists = mcs <= 9 &&
			 !(bw == 2 && mcs == 6 && (nss == 3 || nss == 7)) &&
			 !(bw == 2 && mcs == 9 && nss == 6) &&
			 !(bw == 3 && mcs == 9 && nss == 3);

		rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36,
			(u64)mcs << 28 | (nss - 1) << 10 | bw | 0x800000);
		KUNIT_EXPECT_EQ_MSG(test, rx_try(rx, image, &info),
				    exists ? BCM4360_RX_OK : BCM4360_RX_RATE,
				    "width %u, %u streams, MCS %u", bw, nss,
				    mcs);
		if (!exists)
			continue;

		rate = (struct rate_info){
			.flags = RATE_INFO_FLAGS_VHT_MCS,
			.bw = info.status.bw,
			.mcs = info.status.rate_idx,
			.nss = info.status.nss,
		};
		KUNIT_EXPECT_EQ(test, info.status.nss, nss);
		KUNIT_EXPECT_GT(test, cfg80211_calculate_bitrate(&rate), 0);
		good++;
	}
	KUNIT_EXPECT_EQ(test, good, 4 * 8 * 10 - 4);
}

/* A frame of an A-MPDU; only the last one has @status2 */
static void rx_expect_ampdu(struct kunit *test, struct bcm4360_rx *rx,
			    struct rx_image *image, u8 type, u64 plcp,
			    u16 status2, u8 mcs, struct bcm4360_rx_info *info)
{
	rx_fill(image, type, RX_CHANNEL_36, plcp);
	image->hdr.rx_status2 = cpu_to_le16(status2);
	KUNIT_ASSERT_EQ(test, rx_try(rx, image, info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, (u32)info->status.encoding,
			type == RX_TYPE_HT ? RX_ENC_HT : RX_ENC_VHT);
	KUNIT_EXPECT_EQ(test, info->status.rate_idx, mcs);
	KUNIT_EXPECT_TRUE(test, info->status.flag & RX_FLAG_AMPDU_DETAILS);
	KUNIT_EXPECT_TRUE(test, info->status.flag & RX_FLAG_AMPDU_LAST_KNOWN);
	KUNIT_EXPECT_EQ(test, !!(info->status.flag & RX_FLAG_AMPDU_IS_LAST),
			!!status2);
	KUNIT_EXPECT_EQ(test, info->power.status2, status2);
}

static void rx_ampdu_test(struct kunit *test)
{
	static const struct {
		u8 type;
		u64 first;
		u8 mcs;
		u8 nss;
	} cases[] = {
		{ RX_TYPE_HT, 0x0f006e07, 7, 0 },
		{ RX_TYPE_VHT, 0x000295800406ULL, 9, 2 },
	};
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	u32 reference = 0;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		rx_expect_ampdu(test, rx, image, cases[i].type, cases[i].first,
				0, cases[i].mcs, &info);
		KUNIT_EXPECT_NE(test, info.status.ampdu_reference, reference);
		reference = info.status.ampdu_reference;
		rx_expect_ampdu(test, rx, image, cases[i].type, 0, 0,
				cases[i].mcs, &info);
		KUNIT_EXPECT_EQ(test, info.status.nss, cases[i].nss);
		rx_expect_ampdu(test, rx, image, cases[i].type, 0, RX_PHY_VALID,
				cases[i].mcs, &info);
		KUNIT_EXPECT_EQ(test, info.status.ampdu_reference, reference);
	}

	/* One frame alone is not in an A-MPDU */
	rx_fill(image, RX_TYPE_VHT, RX_CHANNEL_36, 0x000295800406ULL);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_FALSE(test, info.status.flag & RX_FLAG_AMPDU_DETAILS);
}

/* The frames of an A-MPDU without the first one are good */
static void rx_ampdu_no_first_test(struct kunit *test)
{
	static const u8 types[] = { RX_TYPE_HT, RX_TYPE_VHT };
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	unsigned int i;
	u32 reference;

	for (i = 0; i < ARRAY_SIZE(types); i++) {
		rx_expect_ampdu(test, rx, image, types[i], 0, 0, 0, &info);
		KUNIT_EXPECT_EQ(test, (u32)info.status.bw, RATE_INFO_BW_20);
		KUNIT_EXPECT_EQ(test, info.status.nss, i);
		KUNIT_EXPECT_EQ(test, info.status.enc_flags, 0);
		reference = info.status.ampdu_reference;
		rx_expect_ampdu(test, rx, image, types[i], 0, RX_PHY_VALID, 0,
				&info);
		KUNIT_EXPECT_EQ(test, info.status.ampdu_reference, reference);
	}

	/* A rate is good although the FCS of its frame is not */
	rx_fill(image, RX_TYPE_HT, RX_CHANNEL_36, 0x0f006e07);
	image->hdr.rx_status1 = cpu_to_le16(RX_FCS_ERROR);
	image->hdr.rx_status2 = 0;
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0, 0, 7, &info);
	/* but it is not for a frame of the other type */
	rx_expect_ampdu(test, rx, image, RX_TYPE_VHT, 0, 0, 0, &info);

	/* The rate is forgotten after the last frame, also if that is dropped */
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0x0f006e07, 0, 7, &info);
	rx_fill(image, RX_TYPE_HT, RX_CHANNEL_36, 0);
	image->hdr.len = 0;
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_LENGTH);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0, 0, 0, &info);

	/* and after a reset, a legacy frame and a change of the channel */
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0x0f006e07, 0, 7, &info);
	bcm4360_rx_reset(rx);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0, 0, 0, &info);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0x0f006e07, 0, 7, &info);
	rx_fill(image, RX_TYPE_OFDM, RX_CHANNEL_36, 0x0b);
	image->hdr.rx_status2 = 0;
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0, 0, 0, &info);
	rx_expect_ampdu(test, rx, image, RX_TYPE_HT, 0x0f006e07, 0, 7, &info);
	rx_fill(image, RX_TYPE_HT, RX_CHANNEL_6, 0);
	image->hdr.rx_status2 = 0;
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, info.status.rate_idx, 0);
}

static void rx_status_test(struct kunit *test)
{
	static const struct {
		u16 phy_status0;
		u16 status1;
		u16 status2;
		enum bcm4360_rx_result result;
		u32 flag;
	} cases[] = {
		{ 0x0001, 0x0001, 0x0100, BCM4360_RX_OK,
		  RX_FLAG_FAILED_FCS_CRC },
		/* Decryption results, which are ignored */
		{ 0x0001, 0x0008, 0x0100, BCM4360_RX_OK, 0 },
		{ 0x0001, 0x0018, 0x0100, BCM4360_RX_OK, 0 },
		{ 0x0001, 0x0008, 0x0118, BCM4360_RX_OK, 0 },
		/* The MAC has answered, but the rest is not valid */
		{ 0x0001, 0x0003, 0x0100, BCM4360_RX_OK,
		  RX_FLAG_FAILED_FCS_CRC },
		{ 0x0011, 0x0002, 0x0100, BCM4360_RX_PHY, 0 },
		{ 0x0011, 0x0000, 0x0100, BCM4360_RX_PHY, 0 },
		{ 0x0101, 0x0000, 0x0100, BCM4360_RX_PHY, 0 },
		{ 0x0201, 0x0000, 0x0100, BCM4360_RX_PHY, 0 },
		/* Old errors: the PHY has not reported a status yet */
		{ 0x0311, 0x0000, 0x0000, BCM4360_RX_OK, 0 },
		{ 0x0021, 0x0000, 0x0000, BCM4360_RX_OK, 0 },
	};
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	unsigned int i;

	rx_fill(image, RX_TYPE_OFDM, RX_CHANNEL_36, 0x0b);
	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		image->hdr.phy_status0 = cpu_to_le16(cases[i].phy_status0);
		image->hdr.rx_status1 = cpu_to_le16(cases[i].status1);
		image->hdr.rx_status2 = cpu_to_le16(cases[i].status2);
		KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info),
				cases[i].result);
		KUNIT_EXPECT_FALSE(test, info.answered);
		if (cases[i].result != BCM4360_RX_OK)
			continue;
		KUNIT_EXPECT_EQ(test, info.status.flag,
				cases[i].flag | RX_FLAG_MACTIME_START);
		KUNIT_EXPECT_EQ(test, info.status.antenna, 0);
	}

	/* CCK always has a status */
	rx_fill(image, RX_TYPE_CCK, RX_CHANNEL_6, 0x0a);
	image->hdr.phy_status0 = cpu_to_le16(0x0010);
	image->hdr.rx_status2 = 0;
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_PHY);

	rx_fill(image, RX_TYPE_OFDM, RX_CHANNEL_36, 0x0b);

	image->hdr.phy_status0 = cpu_to_le16(RX_TYPE_OFDM);
	image->hdr.rx_status1 = cpu_to_le16(0x0002);
	image->hdr.rx_status2 = cpu_to_le16(RX_PHY_VALID);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OK);
	KUNIT_EXPECT_TRUE(test, info.answered);

	image->hdr.channel = cpu_to_le16(0x5024);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_CHANNEL);
	KUNIT_EXPECT_FALSE(test, info.answered);

	image->hdr.channel = cpu_to_le16(RX_CHANNEL_36);
	image->hdr.len = cpu_to_le16(U16_MAX);
	KUNIT_EXPECT_EQ(test, rx_try(rx, image, &info), BCM4360_RX_OVERSIZE);
	KUNIT_EXPECT_FALSE(test, info.answered);
}

/* What the caller relies on, whatever the card has written */
static void rx_expect_sane(struct kunit *test, const struct rx_image *image,
			   const struct bcm4360_rx_info *info)
{
	const struct ieee80211_rx_status *status = &info->status;
	const u8 *frame = (const u8 *)image + info->offset;
	u8 num_rates = status->band == NL80211_BAND_2GHZ ? 12 : 8;
	__le16 fc;

	KUNIT_ASSERT_GE(test, info->offset, sizeof(image->hdr));
	KUNIT_ASSERT_LE(test, info->offset + info->len, sizeof(*image));
	if (info->part == BCM4360_RX_PART_MIDDLE ||
	    info->part == BCM4360_RX_PART_LAST)
		return;

	KUNIT_ASSERT_GE(test, info->len, 10);
	memcpy(&fc, frame, sizeof(fc));
	if (!(status->flag & RX_FLAG_FAILED_FCS_CRC))
		KUNIT_ASSERT_GE(test, info->len, ieee80211_hdrlen(fc));

	switch (status->encoding) {
	case RX_ENC_LEGACY:
		KUNIT_ASSERT_LT(test, status->rate_idx, num_rates);
		break;
	case RX_ENC_HT:
		KUNIT_ASSERT_LE(test, status->rate_idx, 31);
		break;
	case RX_ENC_VHT:
		KUNIT_ASSERT_LE(test, status->rate_idx, 9);
		KUNIT_ASSERT_GE(test, status->nss, 1);
		KUNIT_ASSERT_LE(test, status->nss, 8);
		break;
	default:
		KUNIT_FAIL_AND_ABORT(test, "unexpected encoding");
	}
	KUNIT_ASSERT_NE(test, (u32)status->freq, 0);
}

static void rx_length_test(struct kunit *test)
{
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	enum bcm4360_rx_result result, expected;
	struct bcm4360_rx_info info;
	unsigned int len;

	/* PLCP, a header of 24 bytes and the FCS, with two bytes of padding */
	rx_fill(image, RX_TYPE_OFDM, RX_CHANNEL_36, 0);
	image->data[8] = IEEE80211_STYPE_BEACON;
	image->hdr.rx_status1 = cpu_to_le16(RX_PADDED);
	for (len = 0; len <= U16_MAX; len++) {
		image->hdr.len = cpu_to_le16(len);
		if (len > 1920)
			expected = BCM4360_RX_OVERSIZE;
		else if (len < 2 + 6 + 24 + 4)
			expected = BCM4360_RX_LENGTH;
		else
			expected = BCM4360_RX_OK;

		result = rx_try(rx, image, &info);
		KUNIT_ASSERT_EQ_MSG(test, result, expected, "length %u", len);
		if (result == BCM4360_RX_OK) {
			rx_expect_sane(test, image, &info);
			KUNIT_ASSERT_EQ(test, info.len, len - 2 - 6 - 4);
		}
	}
}

static void rx_random_test(struct kunit *test)
{
	struct rx_image *image = rx_image_create(test);
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	struct rnd_state rnd;
	unsigned int i, good = 0;

	prandom_seed_state(&rnd, 4360);
	for (i = 0; i < 200000; i++) {
		prandom_bytes_state(&rnd, image, 128);
		/* Without this, hardly any image would get far */
		if (i % 4) {
			image->hdr.len &= cpu_to_le16(0x7ff);
			image->hdr.phy_status0 &= cpu_to_le16(~0x0310);
			image->hdr.channel = cpu_to_le16(RX_CHANNEL_36);
		}
		if (rx_try(rx, image, &info) == BCM4360_RX_OK) {
			rx_expect_sane(test, image, &info);
			good++;
		}
	}
	KUNIT_EXPECT_GT(test, good, 1000);
}

static void rx_time_test(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, bcm4360_rx_extend_time(0x123456789ULL, 0x6789),
			0x123456789ULL);
	KUNIT_EXPECT_EQ(test, bcm4360_rx_extend_time(0x123456789ULL, 0x6700),
			0x123456700ULL);
	/* The low bits have wrapped since the frame was received */
	KUNIT_EXPECT_EQ(test, bcm4360_rx_extend_time(0x123450010ULL, 0xfff0),
			0x12344fff0ULL);
}

static struct kunit_case rx_cases[] = {
	KUNIT_CASE(rx_legacy_test),
	KUNIT_CASE(rx_ht_test),
	KUNIT_CASE(rx_vht_test),
	KUNIT_CASE(rx_vht_rates_test),
	KUNIT_CASE(rx_ampdu_test),
	KUNIT_CASE(rx_ampdu_no_first_test),
	KUNIT_CASE(rx_status_test),
	KUNIT_CASE(rx_length_test),
	KUNIT_CASE(rx_random_test),
	KUNIT_CASE(rx_time_test),
	{ }
};

static struct kunit_suite rx_suite = {
	.name = "bcm4360-rx",
	.test_cases = rx_cases,
};

/*
 * A part of a split A-MSDU, as it is after the header has been decoded. @size
 * is the size of the part, @len the length in the header of the subframe.
 */
static struct sk_buff *amsdu_part(struct kunit *test, enum bcm4360_rx_part part,
				  unsigned int size, u16 len,
				  struct bcm4360_rx_info *info)
{
	struct sk_buff *skb = alloc_skb(BCM4360_RX_BUF_SIZE, GFP_KERNEL);
	struct ieee80211_qos_hdr *hdr;
	u8 *sub;

	KUNIT_ASSERT_NOT_NULL(test, skb);
	memset(info, 0, sizeof(*info));
	info->part = part;
	skb_reserve(skb, sizeof(struct bcm4360_rx_header));

	if (part == BCM4360_RX_PART_FIRST || part == BCM4360_RX_PART_ONLY) {
		hdr = skb_put_zero(skb, RX_QOS_HDR_LEN);
		hdr->frame_control = cpu_to_le16(IEEE80211_FTYPE_DATA |
						 IEEE80211_STYPE_QOS_DATA);
		hdr->addr2[0] = 0x02;
		hdr->qos_ctrl =
			cpu_to_le16(IEEE80211_QOS_CTL_A_MSDU_PRESENT);
	}
	sub = skb_put_zero(skb, size);
	if (size >= 14) {
		sub[12] = len >> 8;
		sub[13] = len;
	}
	*IEEE80211_SKB_RXCB(skb) = info->status;

	return skb;
}

static enum bcm4360_rx_result amsdu_try(struct kunit *test,
					struct bcm4360_rx *rx,
					enum bcm4360_rx_part part,
					unsigned int size, u16 len,
					struct sk_buff_head *frames)
{
	struct bcm4360_rx_info info;
	struct sk_buff *skb = amsdu_part(test, part, size, len, &info);

	return bcm4360_rx_assemble(rx, skb, &info, frames);
}

static void amsdu_valid_test(struct kunit *test)
{
	static const unsigned int len[] = { 100, 101, 50 };
	struct bcm4360_rx *rx = rx_create(test);
	struct sk_buff_head frames;
	struct sk_buff *skb;
	unsigned int i;

	__skb_queue_head_init(&frames);

	/* 14 + 100 and 14 + 101 bytes, padded to a multiple of four */
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_FIRST, 116,
					len[0], &frames), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_MIDDLE, 116,
					len[1], &frames), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), 0);
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_LAST, 64,
					len[2], &frames), BCM4360_RX_OK);

	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), ARRAY_SIZE(len));
	for (i = 0; (skb = __skb_dequeue(&frames)); i++) {
		const struct ieee80211_hdr *hdr = (const void *)skb->data;
		bool more = IEEE80211_SKB_RXCB(skb)->flag & RX_FLAG_AMSDU_MORE;

		KUNIT_EXPECT_EQ(test, skb->len, RX_QOS_HDR_LEN + 14 + len[i]);
		KUNIT_EXPECT_TRUE(test,
				  ieee80211_is_data_qos(hdr->frame_control));
		KUNIT_EXPECT_EQ(test, more, i < ARRAY_SIZE(len) - 1);
		kfree_skb(skb);
	}

	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_ONLY, 64, 50,
					&frames), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), 1);
	__skb_queue_purge(&frames);
}

static void amsdu_invalid_test(struct kunit *test)
{
	static const struct {
		enum bcm4360_rx_part part;
		unsigned int size;
		u16 len;
	} cases[] = {
		{ BCM4360_RX_PART_FIRST, 0, 0 },
		{ BCM4360_RX_PART_FIRST, 14, 0 },
		{ BCM4360_RX_PART_FIRST, 116, 103 },
		{ BCM4360_RX_PART_FIRST, 116, 97 },
		{ BCM4360_RX_PART_FIRST, 116, 0xffff },
		{ BCM4360_RX_PART_ONLY, 68, 50 },
		/* These need a first part */
		{ BCM4360_RX_PART_MIDDLE, 116, 102 },
		{ BCM4360_RX_PART_LAST, 116, 102 },
	};
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	struct ieee80211_hdr *hdr;
	struct sk_buff_head frames;
	enum bcm4360_rx_result res;
	struct sk_buff *skb;
	unsigned int i;

	__skb_queue_head_init(&frames);
	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		res = amsdu_try(test, rx, cases[i].part, cases[i].size,
				cases[i].len, &frames);
		KUNIT_EXPECT_EQ_MSG(test, res, BCM4360_RX_AMSDU, "case %u", i);
	}

	/* A wrong part takes the good ones with it */
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_FIRST, 116,
					102, &frames), BCM4360_RX_OK);
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_MIDDLE, 116,
					90, &frames), BCM4360_RX_AMSDU);
	KUNIT_EXPECT_EQ(test, amsdu_try(test, rx, BCM4360_RX_PART_LAST, 116,
					102, &frames), BCM4360_RX_AMSDU);

	/* A protected frame cannot have been split */
	skb = amsdu_part(test, BCM4360_RX_PART_FIRST, 116, 102, &info);
	hdr = (void *)skb->data;
	hdr->frame_control |= cpu_to_le16(IEEE80211_FCTL_PROTECTED);
	KUNIT_EXPECT_EQ(test, bcm4360_rx_assemble(rx, skb, &info, &frames),
			BCM4360_RX_AMSDU);

	/* The sum of all parts is limited */
	res = amsdu_try(test, rx, BCM4360_RX_PART_FIRST, 1500, 1486, &frames);
	for (i = 1; res == BCM4360_RX_OK && i < 100; i++)
		res = amsdu_try(test, rx, BCM4360_RX_PART_MIDDLE, 1500, 1486,
				&frames);
	KUNIT_EXPECT_EQ(test, res, BCM4360_RX_AMSDU);
	KUNIT_EXPECT_EQ(test, i, 8);

	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), 0);
	KUNIT_EXPECT_EQ(test, skb_queue_len(&rx->amsdu), 0);
}

/*
 * Pass on two parts. The first one is marked as answered. Only the last one has
 * a signal strength, and the result of the FCS check.
 */
static enum bcm4360_rx_result
amsdu_try_pair(struct kunit *test, struct bcm4360_rx *rx, u32 last_flag,
	       struct bcm4360_rx_info *info, struct sk_buff_head *frames)
{
	struct sk_buff *skb;

	skb = amsdu_part(test, BCM4360_RX_PART_FIRST, 116, 102, info);
	info->answered = true;
	info->status.flag = RX_FLAG_NO_SIGNAL_VAL;
	*IEEE80211_SKB_RXCB(skb) = info->status;
	KUNIT_EXPECT_EQ(test, bcm4360_rx_assemble(rx, skb, info, frames),
			BCM4360_RX_OK);
	KUNIT_EXPECT_FALSE(test, info->answered);
	KUNIT_EXPECT_EQ(test, skb_queue_len(frames), 0);

	skb = amsdu_part(test, BCM4360_RX_PART_LAST, 64, 50, info);
	info->status.flag = last_flag;
	info->status.signal = -50;
	info->status.chains = BIT(0);

	return bcm4360_rx_assemble(rx, skb, info, frames);
}

static void amsdu_last_test(struct kunit *test)
{
	const struct ieee80211_rx_status *status;
	struct bcm4360_rx *rx = rx_create(test);
	struct bcm4360_rx_info info;
	struct sk_buff_head frames;
	struct sk_buff *skb;

	__skb_queue_head_init(&frames);

	KUNIT_EXPECT_EQ(test, amsdu_try_pair(test, rx, 0, &info, &frames),
			BCM4360_RX_OK);
	KUNIT_EXPECT_TRUE(test, info.answered);
	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), 2);
	while ((skb = __skb_dequeue(&frames))) {
		status = IEEE80211_SKB_RXCB(skb);
		KUNIT_EXPECT_FALSE(test, status->flag & RX_FLAG_NO_SIGNAL_VAL);
		KUNIT_EXPECT_EQ(test, status->signal, -50);
		KUNIT_EXPECT_EQ(test, status->chains, BIT(0));
		kfree_skb(skb);
	}

	/* With a bad FCS, all parts are dropped and the mark says nothing */
	KUNIT_EXPECT_EQ(test,
			amsdu_try_pair(test, rx, RX_FLAG_FAILED_FCS_CRC, &info,
				       &frames),
			BCM4360_RX_AMSDU);
	KUNIT_EXPECT_FALSE(test, info.answered);

	/* The mark belongs to one A-MSDU, even if its last part is missing */
	skb = amsdu_part(test, BCM4360_RX_PART_FIRST, 116, 102, &info);
	info.answered = true;
	KUNIT_EXPECT_EQ(test, bcm4360_rx_assemble(rx, skb, &info, &frames),
			BCM4360_RX_OK);
	skb = amsdu_part(test, BCM4360_RX_PART_ONLY, 64, 50, &info);
	KUNIT_EXPECT_EQ(test, bcm4360_rx_assemble(rx, skb, &info, &frames),
			BCM4360_RX_OK);
	KUNIT_EXPECT_FALSE(test, info.answered);
	KUNIT_EXPECT_EQ(test, skb_queue_len(&frames), 1);
	__skb_queue_purge(&frames);
}

static struct kunit_case amsdu_cases[] = {
	KUNIT_CASE(amsdu_valid_test),
	KUNIT_CASE(amsdu_invalid_test),
	KUNIT_CASE(amsdu_last_test),
	{ }
};

static struct kunit_suite amsdu_suite = {
	.name = "bcm4360-amsdu",
	.test_cases = amsdu_cases,
};

static void chan_decode_test(struct kunit *test)
{
	static const struct {
		u16 spec;
		int freq;
	} cases[] = {
		{ 0x1001, 2412 },	/* 1 */
		{ 0x100e, 2484 },	/* 14 */
		{ 0xd024, 5180 },	/* 36 */
		{ 0xd0a5, 5825 },	/* 165 */
		{ 0xd826, 5180 },	/* 36 in 40 MHz */
		{ 0xd926, 5200 },	/* 40 in 40 MHz */
		{ 0xe02a, 5180 },	/* 36 in 80 MHz */
		{ 0xe32a, 5240 },	/* 48 in 80 MHz */
		{ 0xe19b, 5765 },	/* 153 in 80 MHz */
		{ 0xd124, -EINVAL },	/* second part of 20 MHz */
		{ 0xda26, -EINVAL },	/* third part of 40 MHz */
		{ 0xe42a, -EINVAL },	/* fifth part of 80 MHz */
		{ 0xc824, -EINVAL },	/* 10 MHz */
		{ 0xe824, -EINVAL },	/* unknown width */
		{ 0x5024, -EINVAL },	/* unknown band */
		{ 0x1000, -EINVAL },
		{ 0x1801, -EINVAL },	/* below the band */
		{ 0x100f, -EINVAL },	/* above the band */
		{ 0xd026, -EINVAL },	/* between 36 and 40 */
		{ 0xd0a9, -EINVAL },	/* 169, not in the list */
		{ 0xffff, -EINVAL },
	};
	enum nl80211_band band;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++)
		KUNIT_EXPECT_EQ_MSG(test,
				    bcm4360_chan_decode(cases[i].spec, &band),
				    cases[i].freq, "0x%04x", cases[i].spec);

	bcm4360_chan_decode(0x1001, &band);
	KUNIT_EXPECT_EQ(test, band, NL80211_BAND_2GHZ);
	bcm4360_chan_decode(0xd024, &band);
	KUNIT_EXPECT_EQ(test, band, NL80211_BAND_5GHZ);
}

static void chan_encode_test(struct kunit *test)
{
	static const struct {
		enum nl80211_band band;
		enum nl80211_chan_width width;
		u32 primary;
		u32 center;
		int spec;
	} cases[] = {
		{ NL80211_BAND_2GHZ, NL80211_CHAN_WIDTH_20_NOHT, 2412, 2412,
		  0x1001 },
		{ NL80211_BAND_2GHZ, NL80211_CHAN_WIDTH_20, 2484, 2484,
		  0x100e },
		{ NL80211_BAND_2GHZ, NL80211_CHAN_WIDTH_40, 2437, 2427,
		  0x1904 },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_20, 5180, 5180,
		  0xd024 },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_20, 5825, 5825,
		  0xd0a5 },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_40, 5180, 5190,
		  0xd826 },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_40, 5200, 5190,
		  0xd926 },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_80, 5180, 5210,
		  0xe02a },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_80, 5240, 5210,
		  0xe32a },
		/* The primary channel is outside or between two parts */
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_20, 5180, 5200,
		  -EINVAL },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_80, 5260, 5210,
		  -EINVAL },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_80, 5160, 5210,
		  -EINVAL },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_80, 5190, 5210,
		  -EINVAL },
		{ NL80211_BAND_5GHZ, NL80211_CHAN_WIDTH_160, 5180, 5250,
		  -EINVAL },
		{ NL80211_BAND_6GHZ, NL80211_CHAN_WIDTH_20, 5955, 5955,
		  -EINVAL },
	};
	struct cfg80211_chan_def chandef = {};
	struct ieee80211_channel chan = {};
	enum nl80211_band band;
	unsigned int i;
	int spec;

	chandef.chan = &chan;
	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		chan.band = cases[i].band;
		chan.center_freq = cases[i].primary;
		chandef.width = cases[i].width;
		chandef.center_freq1 = cases[i].center;
		spec = bcm4360_chan_encode(&chandef);
		KUNIT_EXPECT_EQ_MSG(test, spec, cases[i].spec, "case %u", i);
		if (spec < 0)
			continue;
		KUNIT_EXPECT_EQ(test, bcm4360_chan_decode(spec, &band),
				cases[i].primary);
		KUNIT_EXPECT_EQ(test, band, cases[i].band);
	}
}

static void chan_subchannels_test(struct kunit *test)
{
	static const struct {
		enum nl80211_chan_width width;
		u32 center;
		int err;
		struct bcm4360_subchannels sub;
	} cases[] = {
		{ NL80211_CHAN_WIDTH_20_NOHT, 5200, 0, { 0xf0f, 0 } },
		{ NL80211_CHAN_WIDTH_20, 5200, 0, { 0xf0f, 0 } },
		{ NL80211_CHAN_WIDTH_40, 5210, 0, { 0x303, 0x2 } },
		{ NL80211_CHAN_WIDTH_40, 5190, 0, { 0x303, 0x1 } },
		{ NL80211_CHAN_WIDTH_80, 5210, 0, { 0xf0f, 0xc } },
		{ NL80211_CHAN_WIDTH_80, 5170, 0, { 0xf0f, 0x3 } },
		{ NL80211_CHAN_WIDTH_160, 5250, -EINVAL },
	};
	struct ieee80211_channel chan = {
		.band = NL80211_BAND_5GHZ,
		.center_freq = 5200,
	};
	struct cfg80211_chan_def chandef = { .chan = &chan };
	struct bcm4360_subchannels sub;
	unsigned int i;
	int err;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		chandef.width = cases[i].width;
		chandef.center_freq1 = cases[i].center;
		err = bcm4360_chan_subchannels(&chandef, &sub);
		KUNIT_EXPECT_EQ(test, err, cases[i].err);
		if (err)
			continue;
		KUNIT_EXPECT_EQ(test, sub.mask, cases[i].sub.mask);
		KUNIT_EXPECT_EQ(test, sub.other, cases[i].sub.other);
	}
}

static struct kunit_case chan_cases[] = {
	KUNIT_CASE(chan_decode_test),
	KUNIT_CASE(chan_encode_test),
	KUNIT_CASE(chan_subchannels_test),
	{ }
};

static struct kunit_suite chan_suite = {
	.name = "bcm4360-chan",
	.test_cases = chan_cases,
};

static void phy_channel_test(struct kunit *test)
{
	static const struct {
		u16 primary;
		u16 centre;
		enum nl80211_chan_width width;
		int position;	/* of the primary channel, or an error code */
	} cases[] = {
		{ 2412, 2412, NL80211_CHAN_WIDTH_20_NOHT, 0 },
		{ 2484, 2484, NL80211_CHAN_WIDTH_20, 0 },
		{ 2412, 2422, NL80211_CHAN_WIDTH_40, 0 },
		{ 2462, 2452, NL80211_CHAN_WIDTH_40, 1 },
		{ 5180, 5180, NL80211_CHAN_WIDTH_20, 0 },
		{ 5825, 5825, NL80211_CHAN_WIDTH_20, 0 },
		{ 5180, 5190, NL80211_CHAN_WIDTH_40, 0 },
		{ 5720, 5710, NL80211_CHAN_WIDTH_40, 1 },
		{ 5180, 5210, NL80211_CHAN_WIDTH_80, 0 },
		{ 5200, 5210, NL80211_CHAN_WIDTH_80, 1 },
		{ 5785, 5775, NL80211_CHAN_WIDTH_80, 2 },
		{ 5805, 5775, NL80211_CHAN_WIDTH_80, 3 },
		/* The channel tables of the driver do not have these */
		{ 5160, 5160, NL80211_CHAN_WIDTH_20, -EINVAL },
		{ 5845, 5845, NL80211_CHAN_WIDTH_20, -EINVAL },
		{ 5180, 5250, NL80211_CHAN_WIDTH_160, -EINVAL },
		{ 5180, 5180, NL80211_CHAN_WIDTH_10, -EINVAL },
		{ 2437, 2442, NL80211_CHAN_WIDTH_80, -EINVAL },
		/* The primary channel is not a part of the channel */
		{ 5180, 5200, NL80211_CHAN_WIDTH_20, -EINVAL },
		{ 5180, 5180, NL80211_CHAN_WIDTH_40, -EINVAL },
		{ 5220, 5190, NL80211_CHAN_WIDTH_40, -EINVAL },
		{ 5190, 5210, NL80211_CHAN_WIDTH_80, -EINVAL },
		{ 5160, 5210, NL80211_CHAN_WIDTH_80, -EINVAL },
		{ 5260, 5210, NL80211_CHAN_WIDTH_80, -EINVAL },
	};
	struct ieee80211_channel primary = {};
	struct cfg80211_chan_def def = { .chan = &primary };
	struct bcm4360_phy_channel chan;
	unsigned int i;
	bool is_5ghz;
	int err;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		primary.center_freq = cases[i].primary;
		is_5ghz = primary.center_freq > 5000;
		primary.band = is_5ghz ? NL80211_BAND_5GHZ : NL80211_BAND_2GHZ;
		def.center_freq1 = cases[i].centre;
		def.width = cases[i].width;

		err = bcm4360_phy_channel_get(&def, &chan);
		KUNIT_EXPECT_EQ_MSG(test, err, min(cases[i].position, 0),
				    "case %u", i);
		KUNIT_EXPECT_EQ(test, bcm4360_phy_channel_supported(&def),
				cases[i].position >= 0);
		if (err)
			continue;

		KUNIT_EXPECT_EQ_MSG(test, chan.primary, cases[i].position,
				    "case %u", i);
		KUNIT_EXPECT_EQ(test, chan.freq, cases[i].centre);
		KUNIT_EXPECT_EQ(test, chan.tune->freq, cases[i].centre);
		KUNIT_EXPECT_EQ(test, chan.is_5ghz, is_5ghz);
	}

	/* Parts of the channel must not be used */
	primary.center_freq = 5180;
	primary.band = NL80211_BAND_5GHZ;
	def.center_freq1 = 5210;
	def.width = NL80211_CHAN_WIDTH_80;
	KUNIT_EXPECT_TRUE(test, bcm4360_phy_channel_supported(&def));
	def.punctured = BIT(1);
	KUNIT_EXPECT_FALSE(test, bcm4360_phy_channel_supported(&def));
}

static void phy_resampler_test(struct kunit *test)
{
	static const struct {
		u16 freq;
		enum bcm4360_phy_width width;
		struct bcm4360_resampler want;
	} cases[] = {
		{ 2412, BCM4360_PHY_WIDTH_20,
		  { 0x169cccd, 0x1400, 0x27, 0x5a91c3 } },
		{ 2484, BCM4360_PHY_WIDTH_20,
		  { 0x174999a, 0x1400, 0x27, 0x57f1b6 } },
		{ 2422, BCM4360_PHY_WIDTH_40,
		  { 0x16b4ccd, 0x1400, 0x27, 0x5a3208 } },
		{ 5180, BCM4360_PHY_WIDTH_20,
		  { 0x1595555, 0x0f00, 0x27, 0x5ee356 } },
		{ 5190, BCM4360_PHY_WIDTH_40,
		  { 0x15a0000, 0x0f00, 0x27, 0x5eb488 } },
		{ 5210, BCM4360_PHY_WIDTH_80,
		  { 0x1cf1c72, 0x0b40, 0x04, 0x8d8332 } },
		{ 5775, BCM4360_PHY_WIDTH_80,
		  { 0x2015555, 0x0b40, 0x04, 0x7faae3 } },
	};
	struct bcm4360_resampler rs;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		bcm4360_resampler_calc(cases[i].freq, cases[i].freq > 5000,
				       cases[i].width, &rs);
		KUNIT_EXPECT_EQ_MSG(test, rs.a, cases[i].want.a, "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, rs.a_19c, cases[i].want.a_19c,
				    "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, rs.a_low, cases[i].want.a_low,
				    "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, rs.b, cases[i].want.b, "case %u", i);
	}
}

static void phy_regulator_test(struct kunit *test)
{
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0xfff0, 0x0900), 9);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0xfff0, 0xe0ff), 5);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0x0001, 0x0900), 6);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0x0001, 0x0300), 0);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0x0001, 0x0000), 0);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0xfff0, 0x0000), 5);

	/* A failed read must not give the highest code */
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0xfff0, 0xffff), -EIO);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0x0001, 0xffff), -EIO);
	KUNIT_EXPECT_EQ(test, bcm4360_phy_regulator_code(0xfff0, 0xfffe), 31);
}

/* Both bands have an external LNA */
#define BOARD_EXT_LNA		(BIT(12) | BIT(28))

static void phy_front_end_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);
	struct bcm4360_board_fem_rx *rx = board->chain[1].fem_rx;
	struct bcm4360_rx_frontend fe;

	rx[BCM4360_FEM_RX_2G] = (struct bcm4360_board_fem_rx){ 1, 5, true };
	rx[BCM4360_FEM_RX_5G] = (struct bcm4360_board_fem_rx){ 2, 6, true };
	rx[BCM4360_FEM_RX_5G_MID] = (struct bcm4360_board_fem_rx){ 7, 15, 1 };
	rx[BCM4360_FEM_RX_5G_HIGH] = (struct bcm4360_board_fem_rx){ 4, 7, 0 };

	/* No external LNA */
	bcm4360_rx_frontend_get(board, 1, 2412, false, &fe);
	KUNIT_EXPECT_FALSE(test, fe.has_lna);
	KUNIT_EXPECT_FALSE(test, fe.lna_bypass);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 0);
	KUNIT_EXPECT_EQ(test, fe.lna2_max_step, 6);
	KUNIT_EXPECT_EQ(test, fe.tr_loss, 18);

	board->boardflags = BOARD_EXT_LNA;
	bcm4360_rx_frontend_get(board, 1, 2412, false, &fe);
	KUNIT_EXPECT_TRUE(test, fe.has_lna);
	KUNIT_EXPECT_TRUE(test, fe.lna_bypass);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 8);

	/* The first chain decides about the second LNA stage */
	KUNIT_EXPECT_EQ(test, fe.lna2_max_step, 6);
	board->chain[0].fem_rx[BCM4360_FEM_RX_2G].lna_gain = 2;
	bcm4360_rx_frontend_get(board, 1, 2412, false, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna2_max_step, 5);
	board->chain[0].fem_rx[BCM4360_FEM_RX_2G].lna_gain = 3;
	bcm4360_rx_frontend_get(board, 1, 2412, false, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna2_max_step, 4);

	/* Channel 100 is the first one with the other data */
	bcm4360_rx_frontend_get(board, 1, 5320, true, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 10);
	KUNIT_EXPECT_EQ(test, fe.tr_loss, 20);
	KUNIT_EXPECT_EQ(test, fe.lna2_max_step, 6);
	bcm4360_rx_frontend_get(board, 1, 5500, true, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 14);
	KUNIT_EXPECT_EQ(test, fe.tr_loss, 22);
	KUNIT_EXPECT_FALSE(test, fe.lna_bypass);

	/* Missing data come from the next lower set */
	rx[BCM4360_FEM_RX_5G_HIGH] = (struct bcm4360_board_fem_rx){};
	bcm4360_rx_frontend_get(board, 1, 5500, true, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 10);
	rx[BCM4360_FEM_RX_5G_MID].lna_gain = 3;
	bcm4360_rx_frontend_get(board, 1, 5500, true, &fe);
	KUNIT_EXPECT_EQ(test, fe.lna_gain, 12);
}

/**
 * struct gain_example - a receive front-end and the gain settings for it
 * @is_5ghz: the channel is in the 5 GHz band
 * @width: channel width
 * @lna_gain: gain of the external LNA in dB, 0 if there is none
 * @tr_loss: loss of the switch in dB
 * @words: expected register values
 * @rfseq_word: expected value for the RF sequencer
 * @gain: expected gains in dB
 * @narrow_threshold: expected narrowband clip threshold in dBm
 * @narrow_tap: expected detector tap
 * @narrow_value: expected value of the radio register field for the tap
 * @wide_threshold: expected wideband clip threshold in dBm
 * @wide_range: expected range of the wideband clip detector
 * @wide_level: expected level within the range
 */
struct gain_example {
	bool is_5ghz;
	enum bcm4360_phy_width width;
	s8 lna_gain;
	u8 tr_loss;
	u16 words[BCM4360_NUM_GAINS][2];
	u16 rfseq_word;
	s8 gain[BCM4360_NUM_GAINS];
	s8 narrow_threshold;
	u8 narrow_tap;
	u16 narrow_value;
	s8 wide_threshold;
	u8 wide_range;
	u8 wide_level;
};

/* From the specification, where the LNA is never bypassed */
static const struct gain_example gain_examples[] = {
	{ false, BCM4360_PHY_WIDTH_20, 0, 0,
	  { { 0x016a, 0x0624 }, { 0x016a, 0x0014 }, { 0x013a, 0x0004 },
	    { 0x0126, 0x0008 }, { 0x0128, 0x0014 } },
	  0xc8b5, { 69, 48, 35, 19, 28 }, -43, 1, 0x300, -30, 0, 6 },
	{ false, BCM4360_PHY_WIDTH_40, 0, 0,
	  { { 0x016a, 0x0624 }, { 0x016a, 0x0014 }, { 0x013a, 0x0004 },
	    { 0x0126, 0x0008 }, { 0x0128, 0x0014 } },
	  0xc8b5, { 69, 48, 35, 19, 28 }, -38, 2, 0x000, -26, 1, 5 },
	{ false, BCM4360_PHY_WIDTH_20, 0, 18,
	  { { 0x016a, 0x0624 }, { 0x016a, 0x0014 }, { 0x013a, 0x0004 },
	    { 0x014a, 0x0008 }, { 0x0128, 0x0014 } },
	  0xc8b5, { 69, 48, 35, 20, 28 }, -43, 1, 0x300, -31, 0, 6 },
	{ false, BCM4360_PHY_WIDTH_40, 0, 18,
	  { { 0x016a, 0x0624 }, { 0x016a, 0x0014 }, { 0x013a, 0x0004 },
	    { 0x014a, 0x0008 }, { 0x0128, 0x0014 } },
	  0xc8b5, { 69, 48, 35, 20, 28 }, -38, 2, 0x000, -26, 1, 5 },
	{ false, BCM4360_PHY_WIDTH_20, 10, 18,
	  { { 0x015a, 0x0724 }, { 0x015a, 0x0024 }, { 0x015a, 0x0038 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xccad, { 70, 49, 34, 19, 19 }, -37, 2, 0x000, -28, 1, 13 },
	{ false, BCM4360_PHY_WIDTH_40, 10, 18,
	  { { 0x015a, 0x0724 }, { 0x015a, 0x0024 }, { 0x015a, 0x0038 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xccad, { 70, 49, 34, 19, 19 }, -34, 2, 0x000, -23, 2, 11 },
	{ false, BCM4360_PHY_WIDTH_20, 12, 18,
	  { { 0x014a, 0x0634 }, { 0x014a, 0x0024 }, { 0x014a, 0x0048 },
	    { 0x012a, 0x0018 }, { 0x012a, 0x0018 } },
	  0xcca5, { 69, 48, 36, 21, 21 }, -38, 2, 0x000, -30, 1, 13 },
	{ false, BCM4360_PHY_WIDTH_40, 12, 18,
	  { { 0x014a, 0x0724 }, { 0x014a, 0x0024 }, { 0x014a, 0x0048 },
	    { 0x012a, 0x0018 }, { 0x012a, 0x0018 } },
	  0xcca5, { 69, 48, 36, 21, 21 }, -35, 2, 0x000, -25, 2, 11 },
	{ false, BCM4360_PHY_WIDTH_20, 14, 22,
	  { { 0x014a, 0x0624 }, { 0x014a, 0x0014 }, { 0x014a, 0x0048 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xc8a5, { 68, 47, 34, 19, 19 }, -37, 2, 0x000, -28, 2, 10 },
	{ false, BCM4360_PHY_WIDTH_40, 14, 22,
	  { { 0x014a, 0x0714 }, { 0x014a, 0x0014 }, { 0x014a, 0x0048 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xc8a5, { 68, 47, 34, 19, 19 }, -34, 2, 0x000, -23, 2, 14 },
	{ true, BCM4360_PHY_WIDTH_20, 0, 0,
	  { { 0x02ea, 0x0614 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x0296, 0x0018 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 21, 27 }, -42, 2, 0x040, -31, 0, 6 },
	{ true, BCM4360_PHY_WIDTH_40, 0, 0,
	  { { 0x02ea, 0x0704 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x0296, 0x0018 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 21, 27 }, -37, 2, 0x000, -27, 1, 5 },
	{ true, BCM4360_PHY_WIDTH_80, 0, 0,
	  { { 0x02ea, 0x0704 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x0296, 0x0018 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 21, 27 }, -36, 2, 0x000, -26, 1, 5 },
	{ true, BCM4360_PHY_WIDTH_20, 0, 18,
	  { { 0x02ea, 0x0614 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x02ba, 0x0008 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 19, 27 }, -42, 2, 0x040, -30, 0, 6 },
	{ true, BCM4360_PHY_WIDTH_40, 0, 18,
	  { { 0x02ea, 0x0704 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x02ba, 0x0008 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 19, 27 }, -37, 2, 0x000, -26, 1, 5 },
	{ true, BCM4360_PHY_WIDTH_80, 0, 18,
	  { { 0x02ea, 0x0704 }, { 0x02ea, 0x0004 }, { 0x02aa, 0x0004 },
	    { 0x02ba, 0x0008 }, { 0x02a8, 0x0004 } },
	  0xc575, { 69, 48, 34, 19, 27 }, -36, 2, 0x000, -25, 1, 6 },
	{ true, BCM4360_PHY_WIDTH_20, 10, 18,
	  { { 0x016a, 0x0704 }, { 0x015a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xc4b5, { 70, 48, 34, 20, 20 }, -37, 2, 0x000, -28, 1, 13 },
	{ true, BCM4360_PHY_WIDTH_40, 10, 18,
	  { { 0x016a, 0x0704 }, { 0x015a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xc4b5, { 70, 48, 34, 20, 20 }, -34, 2, 0x000, -23, 2, 11 },
	{ true, BCM4360_PHY_WIDTH_80, 10, 18,
	  { { 0x016a, 0x0704 }, { 0x015a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xc4b5, { 70, 48, 34, 20, 20 }, -32, 2, 0x000, -22, 2, 11 },
	{ true, BCM4360_PHY_WIDTH_20, 12, 18,
	  { { 0x016a, 0x0604 }, { 0x015a, 0x0004 }, { 0x016a, 0x0018 },
	    { 0x012a, 0x0008 }, { 0x012a, 0x0008 } },
	  0xc0b5, { 69, 47, 36, 19, 19 }, -38, 2, 0x000, -29, 1, 14 },
	{ true, BCM4360_PHY_WIDTH_40, 12, 18,
	  { { 0x016a, 0x0604 }, { 0x015a, 0x0004 }, { 0x016a, 0x0018 },
	    { 0x012a, 0x0008 }, { 0x012a, 0x0008 } },
	  0xc0b5, { 69, 47, 36, 19, 19 }, -35, 2, 0x000, -24, 2, 11 },
	{ true, BCM4360_PHY_WIDTH_80, 12, 18,
	  { { 0x016a, 0x0604 }, { 0x015a, 0x0004 }, { 0x016a, 0x0018 },
	    { 0x012a, 0x0008 }, { 0x012a, 0x0008 } },
	  0xc0b5, { 69, 47, 36, 19, 19 }, -34, 2, 0x000, -23, 2, 12 },
	{ true, BCM4360_PHY_WIDTH_20, 14, 22,
	  { { 0x016a, 0x0504 }, { 0x014a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xa0b5, { 68, 49, 34, 20, 20 }, -37, 2, 0x000, -28, 2, 10 },
	{ true, BCM4360_PHY_WIDTH_40, 14, 22,
	  { { 0x016a, 0x0504 }, { 0x014a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xa0b5, { 68, 49, 34, 20, 20 }, -34, 2, 0x000, -23, 2, 13 },
	{ true, BCM4360_PHY_WIDTH_80, 14, 22,
	  { { 0x016a, 0x0504 }, { 0x014a, 0x0014 }, { 0x016a, 0x0018 },
	    { 0x013a, 0x0008 }, { 0x013a, 0x0008 } },
	  0xa0b5, { 68, 49, 34, 20, 20 }, -33, 2, 0x000, -22, 2, 13 },
};

static void phy_gain_test(struct kunit *test)
{
	static const struct bcm4360_biquad biquad[BCM4360_NUM_BIQUADS] = {
		{ { 0, 3, 6, 9, 12, 15, 18, 21 } },
		{ { 0, 3, 6, 9, 12, 15, 18, 21 } },
	};
	struct bcm4360_rx_gain gain;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(gain_examples); i++) {
		const struct gain_example *want = &gain_examples[i];
		struct bcm4360_rx_frontend fe = {
			.is_5ghz = want->is_5ghz,
			.has_lna = want->lna_gain,
			.lna_gain = want->lna_gain,
			.lna2_max_step = 6,
			.tr_loss = want->tr_loss,
		};

		if (!want->is_5ghz && want->lna_gain)
			fe.lna2_max_step = want->lna_gain > 10 ? 4 : 5;
		bcm4360_rx_gain_calc(&fe, biquad, want->width, false, &gain);

		KUNIT_EXPECT_MEMEQ_MSG(test, gain.words, want->words,
				       sizeof(gain.words), "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.rfseq_word, want->rfseq_word,
				    "example %u", i);
		KUNIT_EXPECT_MEMEQ_MSG(test, gain.gain, want->gain,
				       sizeof(gain.gain), "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.narrow_threshold,
				    want->narrow_threshold, "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.narrow_tap, want->narrow_tap,
				    "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.narrow_value, want->narrow_value,
				    "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.wide_threshold,
				    want->wide_threshold, "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.wide_range, want->wide_range,
				    "example %u", i);
		KUNIT_EXPECT_EQ_MSG(test, gain.wide_level, want->wide_level,
				    "example %u", i);
	}
}

static void phy_biquad_test(struct kunit *test)
{
	static const struct {
		u8 gain[BCM4360_BIQUAD_STEPS];
		u8 code[BCM4360_BIQUAD_STEPS];
		bool plausible;
	} cases[] = {
		{ { 0, 3, 6, 9, 12, 15, 18, 21 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		  true },
		{ { 1, 3, 6, 9, 12, 15, 17, 20 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		  true },
		/* No values, all bits set, or no steps */
		{ { }, { }, false },
		{ { 0, 3, 6, 9, 12, 15, 18, 21 }, { }, false },
		{ { }, { 0, 1, 2, 3, 4, 5, 6, 7 }, false },
		{ { 255, 255, 255, 255, 255, 255, 255, 255 },
		  { 255, 255, 255, 255, 255, 255, 255, 255 }, false },
		{ { 0, 3, 6, 6, 12, 15, 18, 21 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		  false },
		/* Negative gain */
		{ { 0, 3, 6, 9, 12, 15, 18, 200 }, { 0, 1, 2, 3, 4, 5, 6, 7 },
		  false },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(cases); i++)
		KUNIT_EXPECT_EQ_MSG(test,
				    bcm4360_biquad_is_plausible(cases[i].gain,
								cases[i].code),
				    cases[i].plausible, "case %u", i);
}

static void phy_signal_offset_test(struct kunit *test)
{
	struct bcm4360_board *board = board_create(test);
	unsigned int i;

	/* All gain errors are 0, only the initial gain counts */
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 2412, false, 69),
			0);
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 1, 2412, false, 72),
			3);

	/* Signed numbers in steps of 0.5 dB, rounded away from zero */
	board->chain[0].rxgainerr2ga = 5;
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 2412, false, 69),
			-3);
	board->chain[1].rxgainerr2ga = 0x1e;
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 1, 2412, false, 69),
			-2);
	board->chain[0].rxgainerr2ga = 0x3b;
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 2412, false, 69),
			3);

	/* One value for each group of channels */
	for (i = 0; i < BCM4360_NUM_5G_SUBBANDS; i++)
		board->chain[0].rxgainerr5ga[i] = 2 * (i + 1);
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 5240, true, 69),
			-1);
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 5260, true, 69),
			-2);
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 5640, true, 69),
			-3);
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 5660, true, 69),
			-4);

	/* Without factory data there is no correction at all */
	for (i = 0; i < BCM4360_MAX_CHAINS; i++) {
		board->chain[i].rxgainerr2ga = i ? 0x1f : 0x3f;
		memset(board->chain[i].rxgainerr5ga, i ? 0x1f : 0x3f,
		       sizeof(board->chain[i].rxgainerr5ga));
	}
	board->rawtempsense = 0x1ff;
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 2412, false, 72),
			0);
	board->rawtempsense = 0x100;
	KUNIT_EXPECT_EQ(test, bcm4360_signal_offset(board, 0, 2412, false, 72),
			4);
}

#define RX_CHAIN_INVALID	BIT(13)
#define RX_VALID		BIT(8)

static void phy_rx_signal_test(struct kunit *test)
{
	static const struct {
		u8 rx_chains;
		u16 status1;
		u16 status2;
		s8 power[2];
		int err;
		u8 chains;
		s8 combined;
	} cases[] = {
		{ 0x3, 0, RX_VALID, { -60, -50 }, 0, 0x3, -52 },
		{ 0x3, 0, RX_VALID, { -50, -60 }, 0, 0x3, -47 },
		{ 0x3, 0, 0, { -50, -60 }, -ENODATA, 0, 0 },
		{ 0x3, RX_CHAIN_INVALID, RX_VALID, { -60, -50 }, 0, 0x1, -57 },
		{ 0x2, RX_CHAIN_INVALID, RX_VALID, { -60, -50 }, 0, 0x2, -52 },
		{ 0x1, 0, RX_VALID, { -60, -50 }, 0, 0x1, -57 },
		{ 0x3, 0, RX_VALID, { -128, -50 }, 0, 0x2, -52 },
		{ 0x3, 0, RX_VALID, { -60, 0 }, 0, 0x1, -57 },
		{ 0x3, 0, RX_VALID, { -128, 0 }, -ENODATA, 0, 0 },
		/* The result stays in the range of the values */
		{ 0x3, 0, RX_VALID, { -2, -127 }, 0, 0x3, 0 },
		{ 0x3, 0, RX_VALID, { 0, -127 }, 0, 0x2, -128 },
	};
	struct bcm4360 *bcm = kunit_kzalloc(test, sizeof(*bcm), GFP_KERNEL);
	struct bcm4360_rx_signal signal;
	unsigned int i;
	int err;

	KUNIT_ASSERT_NOT_NULL(test, bcm);
	bcm->phy.signal_offset[0] = 3;
	bcm->phy.signal_offset[1] = -2;

	for (i = 0; i < ARRAY_SIZE(cases); i++) {
		bcm->rx_chains = cases[i].rx_chains;
		err = bcm4360_phy_rx_signal(bcm, cases[i].power,
					    cases[i].status1, cases[i].status2,
					    &signal);
		KUNIT_EXPECT_EQ_MSG(test, err, cases[i].err, "case %u", i);
		KUNIT_EXPECT_EQ_MSG(test, signal.chains, cases[i].chains,
				    "case %u", i);
		if (!err)
			KUNIT_EXPECT_EQ_MSG(test, signal.combined,
					    cases[i].combined, "case %u", i);
	}

	/* These flags of the board say that it is the other chain */
	bcm->rx_chains = 0x3;
	bcm->board.boardflags = BIT(22);
	bcm->board.boardflags2 = BIT(23);
	err = bcm4360_phy_rx_signal(bcm, cases[0].power, RX_CHAIN_INVALID,
				    RX_VALID, &signal);
	KUNIT_EXPECT_EQ(test, err, 0);
	KUNIT_EXPECT_EQ(test, signal.chains, 0x2);
}

static struct kunit_case phy_cases[] = {
	KUNIT_CASE(phy_channel_test),
	KUNIT_CASE(phy_resampler_test),
	KUNIT_CASE(phy_regulator_test),
	KUNIT_CASE(phy_front_end_test),
	KUNIT_CASE(phy_biquad_test),
	KUNIT_CASE(phy_gain_test),
	KUNIT_CASE(phy_signal_offset_test),
	KUNIT_CASE(phy_rx_signal_test),
	{ }
};

static struct kunit_suite phy_suite = {
	.name = "bcm4360-phy",
	.test_cases = phy_cases,
};

kunit_test_suites(&srom_suite, &fw_suite, &clock_suite, &rx_suite,
		  &amsdu_suite, &chan_suite, &phy_suite);

MODULE_DESCRIPTION("KUnit tests for the BCM4360 driver");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("EXPORTED_FOR_KUNIT_TESTING");
