// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Reading of the board data
 *
 * bcma does not look for board data in the OTP of this chip, and it decodes
 * only the fields that revision 11 shares with older revisions.
 */

#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/delay.h>

#include "bcm4360.h"

/* PMU resource that supplies the OTP */
#define PMU_RES_OTP			BIT(8)
#define PMU_RES_TIMEOUT_US		15000
#define PMU_RES_SETTLE_US		1000
#define OTP_READY_TIMEOUT_US		3000

/* Header before the hardware region */
#define OTP_HEADER_WORDS		4
#define OTP_HEADER_END			GENMASK(15, 4)	/* word 0 */

#define OTP_HEADER_PROG			GENMASK(15, 12)	/* word 3 */
/* Hardware region in OTP_HEADER_PROG and BCMA_CC_OTPS_GU_PROG_IND */
#define OTP_PROG_HW			FIELD_GET(BCMA_CC_OTPS_GU_PROG_IND, \
						  BCMA_CC_OTPS_GU_PROG_HW)

/* Size of an OTP of the supported type in words, by size code */
static const u16 otp_words[] = { 0, 128, 192, 256, 320, 384, 0, 512 };

/**
 * struct otp_layout - position of the board data in the OTP
 * @size_code: code for the size of the OTP
 * @type: type of the OTP
 * @first: first word of the hardware region
 * @end: end of the hardware region as stored, 0 if not given or not read
 */
struct otp_layout {
	u8 size_code;
	u8 type;
	u16 first;
	u16 end;
};

static void board_read_words(struct bcm4360 *bcm, u16 base, unsigned int first,
			     unsigned int end)
{
	unsigned int i;

	for (i = first; i < end; i++)
		bcm->srom[i] =
			cpu_to_le16(bcma_read16(bcm->cc->core,
						base + i * sizeof(u16)));
}

/*
 * Read and decode the image that starts at register @base of ChipCommon, where
 * @avail words can be read. Returns -ERANGE if the image does not fit there.
 */
static int board_read_image(struct bcm4360 *bcm, u16 base, unsigned int avail)
{
	int words, err;

	if (avail < BCM4360_SROM_HEAD_WORDS)
		return -ERANGE;
	board_read_words(bcm, base, 0, BCM4360_SROM_HEAD_WORDS);
	words = bcm4360_srom_image_words(bcm->srom);
	if (words < 0)
		return words;
	if (words > BCM4360_SROM_MAX_WORDS) {
		bcm->board.revision = BCM4360_SROM_REVISION_LARGE;
		return -EOPNOTSUPP;
	}
	if (words > avail)
		return -ERANGE;

	board_read_words(bcm, base, BCM4360_SROM_HEAD_WORDS, words);
	err = bcm4360_srom_parse(bcm->srom, words, &bcm->board);
	if (err)
		return err;

	bcm->srom_blob.data = bcm->srom;
	bcm->srom_blob.size = words * sizeof(*bcm->srom);

	return 0;
}

static bool srom_is_present(struct bcma_drv_cc *cc)
{
	return (cc->capabilities & BCMA_CC_CAP_SPROM) &&
	       (bcma_cc_read32(cc, BCMA_CC_SROM_CONTROL) &
		BCMA_CC_SROM_CONTROL_PRESENT);
}

static int srom_read(struct bcm4360 *bcm)
{
	u32 chipctl;
	int err;

	/* Chip control has to be the same after the access as before */
	chipctl = bcma_cc_read32(bcm->cc, BCMA_CC_CHIPCTL);
	err = board_read_image(bcm, BCMA_CC_SPROM, BCM4360_SROM_MAX_WORDS);
	bcma_cc_write32(bcm->cc, BCMA_CC_CHIPCTL, chipctl);

	return err;
}

static int pmu_wait_settled(struct bcma_drv_cc *cc)
{
	int err;

	err = bcm4360_poll32(cc->pmu.core, BCMA_CC_PMU_RES_PEND, U32_MAX, 0,
			     PMU_RES_TIMEOUT_US);
	if (err)
		return err;
	fsleep(PMU_RES_SETTLE_US);

	return 0;
}

/* Request the OTP resource and everything that it depends on */
static int otp_request_power(struct bcma_drv_cc *cc, u32 min_res)
{
	u32 need = PMU_RES_OTP;
	u32 done = 0;
	u32 todo;
	int err;

	while ((todo = need & ~done)) {
		unsigned int res = __ffs(todo);

		bcma_pmu_write32(cc, BCMA_CC_PMU_RES_TABSEL, res);
		need |= bcma_pmu_read32(cc, BCMA_CC_PMU_RES_DEPMSK);
		done |= BIT(res);
	}
	bcma_pmu_write32(cc, BCMA_CC_PMU_MINRES_MSK, min_res | need);

	err = pmu_wait_settled(cc);
	if (err)
		return err;

	err = bcm4360_poll32(cc->pmu.core, BCMA_CC_PMU_RES_STAT, PMU_RES_OTP,
			     PMU_RES_OTP, PMU_RES_TIMEOUT_US);
	if (err)
		return err;

	err = bcm4360_poll32(cc->core, BCMA_CC_OTPS, CC_OTPS_READY,
			     CC_OTPS_READY, OTP_READY_TIMEOUT_US);
	if (err)
		return err;
	fsleep(PMU_RES_SETTLE_US);

	return 0;
}

static u16 otp_read_word(struct bcma_drv_cc *cc, unsigned int word)
{
	return bcma_read16(cc->core, BCMA_CC_SPROM + word * sizeof(u16));
}

static int otp_read_powered(struct bcm4360 *bcm, struct otp_layout *layout)
{
	struct bcma_drv_cc *cc = bcm->cc;
	u16 first, end, size, prog;
	u32 status, val;

	status = bcma_cc_read32(cc, BCMA_CC_OTPS);
	if (!(status & CC_OTPS_READY))
		return -EIO;

	val = bcma_cc_read32(cc, BCMA_CC_OTPL);
	layout->type = FIELD_GET(CC_OTPL_TYPE, val);
	first = FIELD_GET(CC_OTPL_HW_WORD, val);
	layout->first = first;
	if (layout->type != CC_OTPL_TYPE_SUPPORTED)
		return -ERANGE;

	size = otp_words[layout->size_code];
	if (first < OTP_HEADER_WORDS || first >= size)
		return -ERANGE;

	/* The status can be in the last word of the header instead */
	prog = FIELD_GET(BCMA_CC_OTPS_GU_PROG_IND, status);
	prog |= FIELD_GET(OTP_HEADER_PROG, otp_read_word(cc, first - 1));
	if (!(prog & OTP_PROG_HW))
		return -ENODATA;

	/* Without an end, the region fills the rest of the OTP */
	end = FIELD_GET(OTP_HEADER_END,
			otp_read_word(cc, first - OTP_HEADER_WORDS));
	layout->end = end;
	if (!end || end > size)
		end = size;
	if (end <= first)
		return -ERANGE;

	return board_read_image(bcm, BCMA_CC_SPROM + first * sizeof(u16),
				end - first);
}

static int otp_read(struct bcm4360 *bcm, struct otp_layout *layout)
{
	struct bcma_drv_cc *cc = bcm->cc;
	u32 min_res;
	int err, ret;

	layout->size_code = FIELD_GET(CC_CAP_OTP_SIZE, cc->capabilities);
	if (!layout->size_code)
		return -ERANGE;

	if (bcma_pmu_read32(cc, BCMA_CC_PMU_RES_STAT) & PMU_RES_OTP)
		return otp_read_powered(bcm, layout);

	min_res = bcma_pmu_read32(cc, BCMA_CC_PMU_MINRES_MSK);
	ret = otp_request_power(cc, min_res);
	if (!ret)
		ret = otp_read_powered(bcm, layout);
	if (ret == -ENODEV)
		return ret;

	bcma_pmu_write32(cc, BCMA_CC_PMU_MINRES_MSK, min_res);
	err = pmu_wait_settled(cc);

	return ret ?: err;
}

/**
 * bcm4360_board_read() - read and decode the board data
 * @bcm: the device
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_board_read(struct bcm4360 *bcm)
{
	struct otp_layout layout = {};
	const char *source;
	int err;

	if (srom_is_present(bcm->cc)) {
		bcm->board_source = BCM4360_BOARD_SROM;
		source = "SROM";
		err = srom_read(bcm);
	} else {
		bcm->board_source = BCM4360_BOARD_OTP;
		source = "OTP";
		err = otp_read(bcm, &layout);
	}

	/* Without the device, the data look empty or damaged */
	if (err && !bcm4360_is_present(bcm))
		return -ENODEV;

	switch (err) {
	case 0:
		break;
	case -ENODATA:
		dev_err(bcm->dev, "no board data in the %s\n", source);
		break;
	case -ERANGE:
		dev_err(bcm->dev,
			"OTP layout is not usable: type %u, size code %u, first word %u, end word %u\n",
			layout.type, layout.size_code, layout.first,
			layout.end);
		break;
	case -EBADMSG:
		dev_err(bcm->dev, "wrong CRC of the board data in the %s\n",
			source);
		break;
	case -EOPNOTSUPP:
		dev_err(bcm->dev,
			"board data in the %s are not supported, revision %u\n",
			source, bcm->board.revision);
		break;
	default:
		dev_err(bcm->dev, "cannot read the board data in the %s: %d\n",
			source, err);
		break;
	}

	return err;
}
