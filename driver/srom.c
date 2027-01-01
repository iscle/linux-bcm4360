// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Decoding of the board data
 *
 * This file does not access the hardware.
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/crc8.h>
#include <linux/errno.h>
#include <linux/export.h>
#include <kunit/visibility.h>

#include "srom.h"

/* x^8 + x^7 + x^6 + x^4 + x^2 + 1, least significant bit first */
#define SROM_CRC8_POLY			0xab

#define SROM_BLANK			0xffff	/* value of an unwritten word */
#define SROM_SIGNATURE			0x40
#define SROM_WORDS_UNSIGNED		64	/* image without a signature */
#define SROM_REVISION_SUPPORTED		11

/* Last word of an image: revision in the low byte, CRC in the high byte */
#define SROM_LAST_REVISION		GENMASK(7, 0)

#define SROM_BYTE_LOW			GENMASK(7, 0)
#define SROM_BYTE_HIGH			GENMASK(15, 8)

/* Word offsets and fields of revision 11 */
#define SROM11_BOARD_TYPE		0x02
#define SROM11_BOARDFLAGS		0x42
#define SROM11_BOARDFLAGS2		0x44
#define SROM11_BOARDFLAGS3		0x46
#define SROM11_MACADDR			0x48
#define SROM11_CHAINS			0x54
#define  SROM11_TXCHAIN			GENMASK(3, 0)
#define  SROM11_RXCHAIN			GENMASK(7, 4)
#define  SROM11_ANTSWITCH		GENMASK(15, 8)
#define SROM11_FEM_2G			0x55
#define SROM11_FEM_5G			0x56
#define  SROM11_FEM_EXTPA_GAIN		GENMASK(3, 1)
#define  SROM11_FEM_PDET_GAIN		GENMASK(8, 4)
#define  SROM11_FEM_TSSI_TWO_RANGE	BIT(9)
#define  SROM11_FEM_2G_CTRL		GENMASK(15, 11)
#define SROM11_RAWTEMPSENSE		0x58
#define  SROM11_RAWTEMPSENSE_VALUE	GENMASK(8, 0)
#define SROM11_XTAL_KHZ			0x5a
#define SROM11_SUBBAND5G_VERSION	0x6b
#define SROM11_WORKAROUNDS		0xc9
#define  SROM11_X14_USI			BIT(15)
#define SROM11_RXGAINERR_2G		0xe3
#define SROM11_RXGAINERR_5G		0xe4
#define  SROM11_RXGAINERR_C0		GENMASK(5, 0)
#define  SROM11_RXGAINERR_C1		GENMASK(10, 6)
#define  SROM11_RXGAINERR_C2		GENMASK(15, 11)

/* Block of each chain, offsets relative to its first word */
#define SROM11_CHAIN(n)			(0x6c + 0x14 * (n))
#define SROM11_CHAIN_FEM_RX_5GMH	0x04	/* low byte mid, high byte high */
#define SROM11_CHAIN_FEM_RX_2G5G	0x05	/* low byte 2.4, high byte 5 GHz */
#define  SROM11_FEM_RX_LNA_GAIN		GENMASK(2, 0)
#define  SROM11_FEM_RX_TR_ISOLATION	GENMASK(6, 3)
#define  SROM11_FEM_RX_LNA_BYPASS	BIT(7)

/**
 * struct srom_format - layout of a board data image with a signature
 * @signature: value of the signature word
 * @words: size of the image in 16 bit words
 */
struct srom_format {
	u16 signature;
	u16 words;
};

static const struct srom_format srom_formats[] = {
	{ .signature = 0x5372, .words = 220 },	/* revisions 8-10 */
	{ .signature = 0x0634, .words = 234 },	/* revision 11 */
	{ .signature = 0x8888, .words = 512 },	/* revision 12 */
	{ .signature = 0x9999, .words = 1024 },	/* revision 13 */
};

static u16 srom_word(const __le16 *image, unsigned int word)
{
	return le16_to_cpu(image[word]);
}

static u32 srom_dword(const __le16 *image, unsigned int word)
{
	return srom_word(image, word) | (u32)srom_word(image, word + 1) << 16;
}

static u8 srom_byte(const __le16 *image, unsigned int word, unsigned int byte)
{
	return srom_word(image, word + byte / 2) >> (byte % 2 * 8);
}

/* A field with all bits set has not been given a value */
static u16 srom_known(u16 value, u16 all_ones)
{
	return value == all_ones ? 0 : value;
}

static void srom11_decode_fem(u16 value, struct bcm4360_board_fem *fem)
{
	fem->extpa_gain = FIELD_GET(SROM11_FEM_EXTPA_GAIN, value);
	fem->pdet_gain = FIELD_GET(SROM11_FEM_PDET_GAIN, value);
	fem->tssi_two_range = FIELD_GET(SROM11_FEM_TSSI_TWO_RANGE, value);
}

static void srom11_decode_fem_rx(u8 value, struct bcm4360_board_fem_rx *rx)
{
	rx->lna_gain = FIELD_GET(SROM11_FEM_RX_LNA_GAIN, value);
	rx->tr_isolation = FIELD_GET(SROM11_FEM_RX_TR_ISOLATION, value);
	rx->lna_bypass = FIELD_GET(SROM11_FEM_RX_LNA_BYPASS, value);
}

static u8 srom11_rxgainerr(u16 value, unsigned int chain)
{
	switch (chain) {
	case 0:
		return FIELD_GET(SROM11_RXGAINERR_C0, value);
	case 1:
		return FIELD_GET(SROM11_RXGAINERR_C1, value);
	default:
		return FIELD_GET(SROM11_RXGAINERR_C2, value);
	}
}

static void srom11_decode_chain(const __le16 *image, unsigned int n,
				struct bcm4360_board_chain *chain)
{
	const __le16 *block = image + SROM11_CHAIN(n);
	unsigned int i;
	u16 v;

	v = srom_word(block, SROM11_CHAIN_FEM_RX_2G5G);
	srom11_decode_fem_rx(FIELD_GET(SROM_BYTE_LOW, v),
			     &chain->fem_rx[BCM4360_FEM_RX_2G]);
	srom11_decode_fem_rx(FIELD_GET(SROM_BYTE_HIGH, v),
			     &chain->fem_rx[BCM4360_FEM_RX_5G]);
	v = srom_word(block, SROM11_CHAIN_FEM_RX_5GMH);
	srom11_decode_fem_rx(FIELD_GET(SROM_BYTE_LOW, v),
			     &chain->fem_rx[BCM4360_FEM_RX_5G_MID]);
	srom11_decode_fem_rx(FIELD_GET(SROM_BYTE_HIGH, v),
			     &chain->fem_rx[BCM4360_FEM_RX_5G_HIGH]);

	chain->rxgainerr2ga =
		srom11_rxgainerr(srom_word(image, SROM11_RXGAINERR_2G), n);
	for (i = 0; i < BCM4360_NUM_5G_SUBBANDS; i++) {
		v = srom_word(image, SROM11_RXGAINERR_5G + i);
		chain->rxgainerr5ga[i] = srom11_rxgainerr(v, n);
	}
}

static void srom11_decode(const __le16 *image, struct bcm4360_board *board)
{
	unsigned int i;
	u16 v;

	board->board_type = srom_word(image, SROM11_BOARD_TYPE);
	board->boardflags = srom_dword(image, SROM11_BOARDFLAGS);
	board->boardflags2 = srom_dword(image, SROM11_BOARDFLAGS2);
	board->boardflags3 = srom_dword(image, SROM11_BOARDFLAGS3);

	/* The high byte of a word comes first */
	for (i = 0; i < ETH_ALEN; i++)
		board->il0mac[i] = srom_byte(image, SROM11_MACADDR, i ^ 1);

	v = srom_word(image, SROM11_CHAINS);
	board->txchain = srom_known(FIELD_GET(SROM11_TXCHAIN, v),
				    FIELD_MAX(SROM11_TXCHAIN));
	board->rxchain = srom_known(FIELD_GET(SROM11_RXCHAIN, v),
				    FIELD_MAX(SROM11_RXCHAIN));
	board->antswitch = srom_known(FIELD_GET(SROM11_ANTSWITCH, v),
				      FIELD_MAX(SROM11_ANTSWITCH));

	v = srom_word(image, SROM11_FEM_2G);
	srom11_decode_fem(v, &board->fem_2g);
	board->fem_ctrl = FIELD_GET(SROM11_FEM_2G_CTRL, v);
	srom11_decode_fem(srom_word(image, SROM11_FEM_5G), &board->fem_5g);

	board->rawtempsense = FIELD_GET(SROM11_RAWTEMPSENSE_VALUE,
					srom_word(image, SROM11_RAWTEMPSENSE));
	board->xtal_khz = srom_known(srom_word(image, SROM11_XTAL_KHZ),
				     U16_MAX);
	board->subband5g_version = srom_word(image, SROM11_SUBBAND5G_VERSION);
	board->x14_usi = FIELD_GET(SROM11_X14_USI,
				   srom_word(image, SROM11_WORKAROUNDS));

	for (i = 0; i < BCM4360_MAX_CHAINS; i++)
		srom11_decode_chain(image, i, &board->chain[i]);
}

/**
 * bcm4360_srom_image_words() - find the size of a board data image
 * @head: first %BCM4360_SROM_HEAD_WORDS words of the image
 *
 * Return: size of the image in 16 bit words, which can be larger than
 * %BCM4360_SROM_MAX_WORDS, or -ENODATA if nothing has been programmed.
 */
int bcm4360_srom_image_words(const __le16 *head)
{
	u16 signature = srom_word(head, SROM_SIGNATURE);
	unsigned int i;

	if (srom_word(head, 0) == SROM_BLANK)
		return -ENODATA;

	for (i = 0; i < ARRAY_SIZE(srom_formats); i++)
		if (srom_formats[i].signature == signature)
			return srom_formats[i].words;

	return SROM_WORDS_UNSIGNED;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_srom_image_words);

/**
 * bcm4360_srom_parse() - check and decode a board data image
 * @image: the image, as stored
 * @words: size of the image in 16 bit words, as returned by
 *	bcm4360_srom_image_words()
 * @board: result. If the CRC is correct but the revision is not supported,
 *	only the revision is valid.
 *
 * Return: 0, -EINVAL if the size is wrong, -EBADMSG if the CRC is wrong, or
 * -EOPNOTSUPP if the driver does not know the revision.
 */
int bcm4360_srom_parse(const __le16 *image, size_t words,
		       struct bcm4360_board *board)
{
	u8 table[CRC8_TABLE_SIZE];

	memset(board, 0, sizeof(*board));

	if (!words || words > BCM4360_SROM_MAX_WORDS)
		return -EINVAL;

	crc8_populate_lsb(table, SROM_CRC8_POLY);
	if (crc8(table, (const u8 *)image, words * sizeof(*image),
		 CRC8_INIT_VALUE) != CRC8_GOOD_VALUE(table))
		return -EBADMSG;

	board->revision = FIELD_GET(SROM_LAST_REVISION,
				    srom_word(image, words - 1));
	if (board->revision != SROM_REVISION_SUPPORTED)
		return -EOPNOTSUPP;
	if (words < BCM4360_SROM_HEAD_WORDS ||
	    bcm4360_srom_image_words(image) != words)
		return -EINVAL;

	srom11_decode(image, board);

	return 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_srom_parse);
