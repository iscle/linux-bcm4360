// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Identification, start and stop of the PHY and the radio
 *
 * The driver only receives. Nothing here or in the other files of the PHY code
 * makes the chip send a signal: power control, predistortion and the baseband
 * gain of the transmitter are off, and the calibrations that loop a test tone
 * back to the receiver are left out.
 *
 * Lists of register changes have no comments on single registers because the
 * function of most of them is unknown.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <kunit/visibility.h>

#include "bcm4360.h"
#include "phy_internal.h"

#define PHY_REV_SUPPORTED	1
#define RADIO_REV_SUPPORTED	4

/*
 * Boards with two of the three chains connected, by PCI subsystem device ID.
 * The chip reports three chains there.
 */
#define BOARD_TWO_CHAINS_1	0x0117
#define BOARD_TWO_CHAINS_2	0x0137

#define CHAINS_SUPPORTED	GENMASK(BCM4360_PHY_CHAINS - 1, 0)

/* The only front-end that the driver knows how to control */
#define FEM_TYPE_SUPPORTED	2
#define FEM_SUBTYPE_SUPPORTED	1
#define FEM_PINS_SELECT		4	/* code for this front-end */
#define FEM_GPIO_LINES		(BIT(5) | BIT(7))

/* Value of extpa_gain for a power amplifier in the chip */
#define EXTPA_GAIN_INTERNAL_PA	2

/*
 * Board flags that ask for steps that the driver does not have. They choose
 * other RF sequences or a low-gain mode of the receiver, skip a calibration,
 * or are for a board that controls its power amplifier with a GPIO line.
 */
#define BFL_PA_GPIO9		BCM4360_BFL_PA_GPIO9
#define BFL_RFSEQ		GENMASK(16, 15)
#define  BFL_RFSEQ_OTHER	BIT(15)	/* and bit 16 clear */
#define BFL2_UNSUPPORTED	(GENMASK(21, 20) | GENMASK(31, 30))
#define BFL3_UNSUPPORTED	(BIT(3) | BIT(13))
#define BFL_BT_COEX		BIT(0)

#define GPIO_LINES_MAC		GENMASK(15, 0)

#define CCA_TIMEOUT_US		1000
#define RFSEQ_TIMEOUT_US	200000

/* Codes for a voltage regulator of the chip */
#define OTP_TRIES		2
#define REGULATOR_CODE_DEFAULT	5
#define REGULATOR_CODE_OFFSET	3

/* Codes for the filters with 25 bits in two entries of the table */
#define LPF_CAP1		GENMASK(16, 9)
#define LPF_CAP2		GENMASK(24, 17)
#define LPF_TX_CAP1		GENMASK(13, 6)
#define LPF_STAGES		9
#define LPF_LOW(c)		(0x142 + 0x10 * (c))
#define LPF_HIGH(c)		(0x362 + 0x10 * (c))
/* Three more filters, for the transmit path */
#define LPF_TX0_LOW(c)		(0x140 + 0x10 * (c))
#define LPF_TX0_HIGH(c)		(0x360 + 0x10 * (c))
#define LPF_TX1_LOW(c)		(0x141 + 0x10 * (c))
#define LPF_TX1_HIGH(c)		(0x361 + 0x10 * (c))
#define LPF_TX2_LOW(c)		(0x441 + 2 * (c))
#define LPF_TX2_HIGH(c)		(0x440 + 2 * (c))

/* Factors for the filters of the transmit path, 8 fractional bits */
#define LPF_TX_SCALE0		0xdd
#define LPF_TX_SCALE12		0xd7

#define DAC_CAP_LOW		GENMASK(4, 0)
#define DAC_CAP_HIGH		GENMASK(10, 6)

/* Entries for each chain: correction values, then the gain, and a copy */
#define TX_COEFF(c)		(0x60 + 4 * (c))
#define TX_COEFF_COPY(c)	(0x70 + 4 * (c))
#define TX_COEFF_NUM		4

/* Once after the PHY has been identified */
static const struct bcm4360_reg_op phy_setup[] = {
	REG_UPDATE(PHY_REG_2E4, 0x3000 | 0x0f00, 0x0f00),
	REG_WRITE(PHY_REG_1EC, PHY_REG_1EC_VALUE),
};

/* Hands the control over the converters and the radio to the PHY */
static const struct bcm4360_reg_op phy_override_defaults[] = {
	REG_WRITE(0x410, 0x0077),
	REG_WRITE(PHY_ALL_CHAINS(0x73e), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x725), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x722), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x723), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x724), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x725), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x726), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x727), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x750), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x728), 0x0080),
	REG_WRITE(PHY_ALL_CHAINS(0x720), 0x0180),
	REG_WRITE(PHY_ALL_CHAINS(0x729), 0x0000),
	REG_WRITE(PHY_ALL_CHAINS(0x721), 0x5000),
};

/* Initial values that are written while the first channel is set */
static const struct bcm4360_reg_op phy_init_regs0[] = {
	REG_SET(PHY_ACCESS, 0x01c0),
};

/* On 2.4 GHz, a register in between depends on the band */
static const struct bcm4360_reg_op phy_init_regs1[] = {
	REG_SET(PHY_ACCESS, 0x0200),
	REG_UPDATE(PHY_ACCESS, 0x002c | 0x0010, 0x0010),
	REG_SET(PHY_ACCESS, PHY_ACCESS_HOLD),
	REG_CLEAR(PHY_ACCESS, PHY_ACCESS_HOLD),
	REG_WRITE(0x1f2, 0x00c8),
	REG_WRITE(0x026, 0x0092),
	REG_WRITE(0x025, 0x0030),
};

static const struct bcm4360_reg_op phy_init_regs2[] = {
	REG_CLEAR(0x40f, 0x0200),
	REG_CLEAR(0x2f1, 0x0020),
	REG_CLEAR(0x2ed, 0x0020),
	REG_CLEAR(0x2f9, 0x0020),
	REG_CLEAR(0x2f5, 0x0020),
	REG_UPDATE(0x2ef, 0x00ff, 0x0055),
	REG_UPDATE(0x2eb, 0x00ff, 0x0055),
	REG_UPDATE(0x2f7, 0x00ff, 0x0055),
	REG_UPDATE(0x2f3, 0x00ff, 0x0055),
	REG_WRITE(PHY_RFSEQ_MODE, 0x0000),
	REG_CLEAR(0x1ca, 0x1000),
};

/* After a CCA reset */
static const struct bcm4360_reg_op phy_init_regs3[] = {
	REG_SET(0x072, 0x0004),
	REG_CLEAR(0x1b0, 0x0020),
	REG_SET(0x1b1, 0x1000),
	REG_CLEAR(0x1b6, 0x8000),
};

static const struct bcm4360_reg_op phy_init_regs_chain[] = {
	REG_SET(PHY_CHAIN_REG_690, 0x0200),
	REG_SET(PHY_CHAIN_REG_690, 0x0400),
};

static const struct bcm4360_reg_op phy_init_regs4[] = {
	REG_WRITE(0x1e6, 0x0030),
	REG_UPDATE(0x2d1, 0x00f0, 0x0040),
	REG_UPDATE(0x2d1, 0x0f00, 0x0400),
	REG_UPDATE(0x2d2, 0x00f0, 0x0040),
	REG_UPDATE(0x2d2, 0x0f00, 0x0400),
};

static const struct bcm4360_reg_op phy_init_regs5[] = {
	REG_WRITE(0x358, 0xc07f),
	REG_WRITE(0x359, 0x0064),
	REG_WRITE(0x35a, 0x0064),
};

/* After the first channel has been set */
static const struct bcm4360_reg_op phy_init_final[] = {
	REG_SET(PHY_REG_16E, 0x0002),
	REG_SET(PHY_REG_16E, 0x0001),
	REG_SET(PHY_REG_16E, 0x0010),
	REG_WRITE(PHY_REG_16F, 0x07d0),
	REG_WRITE(PHY_REG_170, 0x07d0),
};

/* Turn off both parts of the interference mitigation */
static const struct bcm4360_reg_op phy_interference1_chain[] = {
	REG_CLEAR(0x728, 0x3800),
	REG_SET(0x721, 0x4000),
};

static const struct bcm4360_reg_op phy_interference1[] = {
	REG_CLEAR(0x550, 0x0001),
};

static const struct bcm4360_reg_op phy_interference2_chain[] = {
	REG_CLEAR(0x729, 0x1000),
	REG_SET(0x721, 0x1000),
};

static void phy_apply_chains(struct bcm4360 *bcm,
			     const struct bcm4360_reg_op *ops, size_t num)
{
	unsigned int c;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_apply(bcm, ops, num, PHY_CHAIN(0, c));
}

/**
 * bcm4360_phy_identify() - read the type and revision of the PHY
 * @bcm: the device; the 802.11 core and its PHY must have a clock
 *
 * Return: 0, -EOPNOTSUPP if the PHY is not supported, or another negative error
 * code. Errors have been reported, except for -ENODEV.
 */
int bcm4360_phy_identify(struct bcm4360 *bcm)
{
	u16 version = bcma_read16(bcm->core, D11_PHY_VERSION);

	if (version == U16_MAX)
		return bcm4360_error(bcm, -EIO, "the PHY does not respond");

	bcm->phy_type = FIELD_GET(D11_PHY_VERSION_TYPE, version);
	bcm->phy_rev = FIELD_GET(D11_PHY_VERSION_REV, version);

	if (bcm->phy_type != D11_PHY_TYPE_AC ||
	    bcm->phy_rev != PHY_REV_SUPPORTED) {
		dev_err(bcm->dev, "PHY type %u revision %u is not supported\n",
			bcm->phy_type, bcm->phy_rev);
		return -EOPNOTSUPP;
	}

	return 0;
}

/*
 * The PHY has to be set up in another way for each kind of radio front-end.
 * Refuse all that the driver has no tables for.
 */
static int phy_check_board(struct bcm4360 *bcm)
{
	const struct bcm4360_board *board = &bcm->board;
	u8 subtype = FIELD_GET(BCM4360_BFL3_FEM_SUBTYPE, board->boardflags3);

	if (bcm->tx_chains != CHAINS_SUPPORTED ||
	    bcm->rx_chains != CHAINS_SUPPORTED) {
		dev_err(bcm->dev,
			"TX chains 0x%x and RX chains 0x%x are not supported\n",
			bcm->tx_chains, bcm->rx_chains);
		return -EOPNOTSUPP;
	}

	if (!bcm4360_board_has_fem_data(board) ||
	    board->fem_ctrl != FEM_TYPE_SUPPORTED ||
	    subtype != FEM_SUBTYPE_SUPPORTED) {
		dev_err(bcm->dev,
			"radio front-end type %u.%u%s is not supported\n",
			board->fem_ctrl, subtype,
			bcm4360_board_has_fem_data(board) ? "" : " by table");
		return -EOPNOTSUPP;
	}

	if (board->fem_2g.extpa_gain == EXTPA_GAIN_INTERNAL_PA ||
	    board->fem_5g.extpa_gain == EXTPA_GAIN_INTERNAL_PA) {
		dev_err(bcm->dev,
			"boards without an external power amplifier are not supported\n");
		return -EOPNOTSUPP;
	}

	if ((board->boardflags & BFL_PA_GPIO9) ||
	    (board->boardflags & BFL_RFSEQ) == BFL_RFSEQ_OTHER ||
	    (board->boardflags2 & BFL2_UNSUPPORTED) ||
	    (board->boardflags3 & BFL3_UNSUPPORTED)) {
		dev_err(bcm->dev,
			"board flags 0x%08x 0x%08x 0x%08x are not supported\n",
			board->boardflags, board->boardflags2,
			board->boardflags3);
		return -EOPNOTSUPP;
	}

	return 0;
}

/**
 * bcm4360_radio_identify() - read the radio type and find the chains in use
 * @bcm: the device; the PHY must be out of reset, its PLL must be running, and
 *	the microcode must be stopped. The board data must be there.
 *
 * Return: 0, -EOPNOTSUPP if the radio or the board is not supported, or another
 * negative error code. Errors have been reported, except for -ENODEV.
 */
int bcm4360_radio_identify(struct bcm4360 *bcm)
{
	unsigned int num_chains;
	u16 chains;
	u8 fitted;

	bcm->radio_rev = FIELD_GET(RADIO_REVISION_MASK,
				   bcm4360_radio_read(bcm, RADIO_REVISION));
	bcm->radio_id = bcm4360_radio_read(bcm, RADIO_ID);
	if (bcm->radio_id == U16_MAX)
		return bcm4360_error(bcm, -EIO, "the radio does not respond");
	if (bcm->radio_id != RADIO_ID_2069 ||
	    bcm->radio_rev != RADIO_REV_SUPPORTED) {
		dev_err(bcm->dev, "radio 0x%04x revision %u is not supported\n",
			bcm->radio_id, bcm->radio_rev);
		return -EOPNOTSUPP;
	}

	switch (bcm->core->bus->boardinfo.type) {
	case BOARD_TWO_CHAINS_1:
	case BOARD_TWO_CHAINS_2:
		num_chains = 2;
		break;
	default:
		chains = bcm4360_phy_read(bcm, PHY_CHAINS);
		if (chains == U16_MAX)
			return bcm4360_error(bcm, -EIO,
					     "the PHY does not respond");
		num_chains = FIELD_GET(PHY_CHAINS_NUM, chains);
		break;
	}
	if (!num_chains || num_chains > BCM4360_MAX_CHAINS) {
		dev_err(bcm->dev, "unexpected number of chains: %u\n",
			num_chains);
		return -EOPNOTSUPP;
	}

	/*
	 * The board data can exclude chains, but not add any. Masks that leave
	 * no chain are as good as missing.
	 */
	fitted = GENMASK(num_chains - 1, 0);
	bcm->tx_chains = (bcm->board.txchain & fitted) ?: fitted;
	bcm->rx_chains = (bcm->board.rxchain & fitted) ?: fitted;

	return phy_check_board(bcm);
}

/**
 * bcm4360_phy_force_clocks() - keep all clocks of the PHY running
 * @bcm: the device
 * @force: true to start, false to end it
 *
 * Needed while state machines are restarted and for some measurements.
 */
void bcm4360_phy_force_clocks(struct bcm4360 *bcm, bool force)
{
	if (force) {
		bcm4360_ioctl_update(bcm, 0, BCMA_IOCTL_FGC);
		bcma_write16(bcm->core, D11_PSM_PHY_HDR,
			     D11_PSM_PHY_HDR_CLKEN | D11_PSM_PHY_HDR_FORCE);
	} else {
		bcma_write16(bcm->core, D11_PSM_PHY_HDR,
			     D11_PSM_PHY_HDR_CLKEN);
		bcm4360_ioctl_update(bcm, BCMA_IOCTL_FGC, 0);
	}
}

/* Returns the old state of the access register for phy_restart_end() */
static u16 phy_restart_begin(struct bcm4360 *bcm)
{
	u16 access;

	bcm4360_phy_force_clocks(bcm, true);
	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	bcm4360_phy_set(bcm, PHY_ACCESS, PHY_ACCESS_HOLD);
	udelay(1);

	return access;
}

static void phy_restart_end(struct bcm4360 *bcm, u16 access)
{
	bcm4360_phy_clear(bcm, PHY_ACCESS, PHY_ACCESS_HOLD);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
	udelay(1);
	bcm4360_phy_force_clocks(bcm, false);
}

/**
 * bcm4360_phy_check_mac() - check that the PHY can be changed
 * @bcm: the device
 *
 * Return: 0, -EBUSY if the MAC is not suspended, or another negative error code.
 * Errors have been reported, except for -ENODEV.
 */
int bcm4360_phy_check_mac(struct bcm4360 *bcm)
{
	u32 macctl = bcma_read32(bcm->core, D11_MACCTL);

	if (macctl == U32_MAX)
		return bcm4360_error(bcm, -EIO,
				     "the 802.11 core does not respond");
	if (macctl & D11_MACCTL_ENABLED)
		return bcm4360_error(bcm, -EBUSY, "the MAC is not suspended");

	return 0;
}

/**
 * bcm4360_phy_check_tuned() - check that a measurement is possible
 * @bcm: the device
 *
 * Registers are often changed by reading them first. If nothing responds, this
 * would set all bits, also those that turn something on.
 *
 * Return: 0, -ESHUTDOWN if no channel is set, -EBUSY if the MAC is not
 * suspended, or another negative error code. Errors have been reported, except
 * for -ESHUTDOWN and -ENODEV.
 */
int bcm4360_phy_check_tuned(struct bcm4360 *bcm)
{
	int err;

	if (!bcm->phy.ready || !bcm->phy.tuned)
		return -ESHUTDOWN;
	err = bcm4360_phy_check_mac(bcm);
	if (err)
		return err;
	if (bcm4360_phy_read(bcm, PHY_REG_000) == U16_MAX)
		return bcm4360_error(bcm, -EIO, "the PHY does not respond");
	if (bcm4360_radio_read(bcm, RADIO_ID) == U16_MAX)
		return bcm4360_error(bcm, -EIO, "the radio does not respond");

	return 0;
}

/**
 * bcm4360_phy_cca_reset() - restart the detection of signals
 * @bcm: the device; the MAC must be suspended
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error, the PHY needs a reset.
 */
int bcm4360_phy_cca_reset(struct bcm4360 *bcm)
{
	u16 access, val;
	int err;

	access = phy_restart_begin(bcm);

	bcm4360_phy_set(bcm, PHY_BBCFG, PHY_BBCFG_RESET_CCA);
	udelay(1);
	bcm4360_phy_clear(bcm, PHY_BBCFG, PHY_BBCFG_RESET_CCA);

	err = bcm4360_phy_poll(bcm, PHY_RFSEQ_STATUS, PHY_RFSEQ_STATUS_CCA, 0,
			       CCA_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err, "CCA reset does not finish");
	fsleep(10);

	/* The first value is from before the reset */
	bcm4360_phy_read(bcm, PHY_CCA_STATE);
	err = read_poll_timeout(bcm4360_phy_read, val,
				val & PHY_CCA_STATE_READY, 10, CCA_TIMEOUT_US,
				false, bcm, PHY_CCA_STATE);
	if (val == U16_MAX)
		err = -EIO;
	if (err)
		return bcm4360_error(bcm, err, "no CCA after its reset");

	phy_restart_end(bcm, access);

	return 0;
}

static int phy_rfseq_run(struct bcm4360 *bcm, u16 command)
{
	u16 mode, access;
	int err;

	mode = bcm4360_phy_read(bcm, PHY_RFSEQ_MODE);
	access = phy_restart_begin(bcm);

	bcm4360_phy_set(bcm, PHY_RFSEQ_MODE, PHY_RFSEQ_MODE_MANUAL);
	bcm4360_phy_set(bcm, PHY_RFSEQ_TRIGGER, command);
	err = bcm4360_phy_poll(bcm, PHY_RFSEQ_STATUS, command, 0,
			       RFSEQ_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "RF sequence 0x%x does not finish",
				     command);

	bcm4360_phy_write(bcm, PHY_RFSEQ_MODE, mode);
	phy_restart_end(bcm, access);

	return 0;
}

/**
 * bcm4360_phy_regulator_code() - find the setting of a voltage regulator
 * @reg0: value of PHY register 0
 * @otp: word %OTP_WORD_REGULATOR of the OTP
 *
 * An OTP word with all bits set looks like the result of a failed read. A code
 * from it could be wrong for the chip.
 *
 * Return: code for the regulator, or -EIO if @otp cannot be right.
 */
int bcm4360_phy_regulator_code(u16 reg0, u16 otp)
{
	int code = FIELD_GET(OTP_REGULATOR_CODE, otp);

	if (otp == U16_MAX)
		return -EIO;

	if (!FIELD_GET(PHY_REG_000_LOW, reg0))
		return code ?: REGULATOR_CODE_DEFAULT;

	return code > REGULATOR_CODE_OFFSET ? code - REGULATOR_CODE_OFFSET : 0;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_phy_regulator_code);

/* The OTP does not change, and is read again only after a failure */
static int phy_find_regulator_code(struct bcm4360 *bcm)
{
	struct bcm4360_phy *phy = &bcm->phy;
	int code = -EIO;
	unsigned int i;
	u16 otp;

	if (phy->has_otp)
		return bcm4360_phy_regulator_code(phy->report.version,
						  phy->otp);

	for (i = 0; i < OTP_TRIES && code < 0 && code != -ENODEV; i++) {
		code = bcm4360_otp_read_word(bcm, OTP_WORD_REGULATOR, &otp);
		if (!code)
			code = bcm4360_phy_regulator_code(phy->report.version,
							  otp);
	}
	if (code < 0)
		return bcm4360_error(bcm, code, "cannot read the OTP");

	phy->otp = otp;
	phy->has_otp = true;

	return code;
}

static int phy_set_regulator(struct bcm4360 *bcm)
{
	struct bcm4360_phy_report *report = &bcm->phy.report;
	struct bcma_drv_cc *cc = bcm->cc;
	int code;
	u32 old;

	code = phy_find_regulator_code(bcm);
	if (code < 0)
		return code;

	bcma_pmu_write32(cc, BCMA_CC_PMU_REGCTL_ADDR, 0);
	bcma_pmu_read32(cc, BCMA_CC_PMU_REGCTL_ADDR);
	old = bcma_pmu_read32(cc, BCMA_CC_PMU_REGCTL_DATA);
	if (!report->has_regulator) {
		report->old_regulator = old;
		report->has_regulator = true;
	}
	report->regulator_code = code;

	/* For the case that the chip or the bus does not survive the change */
	dev_dbg(bcm->dev,
		"PHY 0x%04x, OTP word 0x%04x, regulator control 0x%08x, new code %d\n",
		report->version, bcm->phy.otp, old, code);
	bcma_chipco_regctl_maskset(cc, 0, ~PMU_REGCTL0_CODE,
				   FIELD_PREP(PMU_REGCTL0_CODE, code));

	return 0;
}

/**
 * bcm4360_phy_set_mac_params() - tell the microcode about the PHY
 * @bcm: the device
 *
 * These are the limits above which it attenuates the input of the receiver. The
 * unit of the last one is unknown.
 */
void bcm4360_phy_set_mac_params(struct bcm4360 *bcm)
{
	bcm4360_shm_write(bcm, D11_SHM_PHY_PARAM_186, D11_PHY_PARAM_186);
	bcm4360_shm_write(bcm, D11_SHM_PHY_PARAM_180, D11_PHY_PARAM_180);
	bcm4360_shm_write(bcm, D11_SHM_PHY_PARAM_182, D11_PHY_PARAM_182);
}

static void phy_load_static_tables(struct bcm4360 *bcm)
{
	u16 access;
	size_t i;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (i = 0; i < bcm4360_phy_num_static_tables; i++)
		bcm4360_phytab_write(bcm, &bcm4360_phy_static_tables[i]);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);
}

/*
 * Keep the transmitter from doing anything: no automatic power control, no
 * predistortion, no corrections, and a gain of zero in the baseband. The
 * receiver gets neutral correction values because it is not calibrated.
 */
static void phy_mute_tx(struct bcm4360 *bcm)
{
	unsigned int c, i;
	u16 access;

	/*
	 * It is not known if an initial gain is being loaded after a reset.
	 * Nobody else turns that off.
	 */
	bcm->phy.tx_report.old_power_ctl =
		bcm4360_phy_read(bcm, PHY_TX_POWER_CTL);
	bcm4360_phy_clear(bcm, PHY_TX_POWER_CTL,
			  PHY_TX_POWER_CTL_ENABLE | PHY_TX_POWER_CTL_LOAD);

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		bcm4360_phy_clear(bcm, PHY_CHAIN(PHY_PREDISTORTION, c),
				  PHY_PREDISTORTION_ENABLE);
		for (i = 0; i < TX_COEFF_NUM; i++) {
			bcm4360_phytab_write16(bcm, PHYTAB_TX_COEFF,
					       TX_COEFF(c) + i, 0);
			bcm4360_phytab_write16(bcm, PHYTAB_TX_COEFF,
					       TX_COEFF_COPY(c) + i, 0);
		}
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_RXIQ_COEFF_A, c), 0);
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_RXIQ_COEFF_B, c), 0);
	}
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	bcm4360_phy_clear(bcm, PHY_RX_SLOPE_CTL, PHY_RX_SLOPE_CTL_ENABLE);
}

static int phy_start(struct bcm4360 *bcm)
{
	struct bcm4360_phy_report *report = &bcm->phy.report;
	int err;

	report->version = bcm4360_phy_read(bcm, PHY_REG_000);
	report->chains = bcm4360_phy_read(bcm, PHY_CHAINS);
	report->has_version = true;
	if (report->version == U16_MAX)
		return bcm4360_error(bcm, -EIO, "the PHY does not respond");

	bcm4360_phy_apply(bcm, phy_setup, ARRAY_SIZE(phy_setup), 0);

	err = bcm4360_radio_on(bcm);
	if (err)
		return err;

	/* LDPC is probably on after a reset, but do not depend on it */
	report->old_1b0 = bcm4360_phy_read(bcm, PHY_REG_1B0);
	bcm4360_phy_set(bcm, PHY_REG_1B0,
			PHY_REG_1B0_BIT15 | PHY_REG_1B0_LDPC);
	err = phy_set_regulator(bcm);
	if (err)
		return err;
	bcma_chipco_gpio_control(bcm->cc, GPIO_LINES_MAC, 0);

	bcm4360_shm_write(bcm, D11_SHM_PHY_PARAM_184, 0);
	bcm4360_phy_set_mac_params(bcm);

	bcm4360_phy_apply(bcm, phy_override_defaults,
			  ARRAY_SIZE(phy_override_defaults), 0);
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_OVERRIDE_73A),
			  bcm4360_phy_read(bcm, PHY_OVERRIDE_73A) |
			  PHY_OVERRIDE_73A_BIT8);
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_OVERRIDE_ENABLE_725),
			  bcm4360_phy_read(bcm, PHY_OVERRIDE_ENABLE_725) |
			  PHY_OVERRIDE_ENABLE_725_BIT10);

	phy_load_static_tables(bcm);
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_TX_IDLE_DETECTOR),
			  PHY_TX_IDLE_DETECTOR_DEFAULT);
	phy_mute_tx(bcm);

	return bcm4360_is_present(bcm) ? 0 : -ENODEV;
}

/**
 * bcm4360_phy_forget() - forget the state of the PHY
 * @bcm: the device, whose 802.11 core has been reset or is gone
 */
void bcm4360_phy_forget(struct bcm4360 *bcm)
{
	bcm->phy.ready = false;
	bcm->phy.tuned = false;
	bcm->phy.amplifiers = false;
}

/**
 * bcm4360_phy_init() - start the PHY and the radio
 * @bcm: the device
 *
 * Needed after each reset of the 802.11 core, but not when the band changes.
 * Afterwards bcm4360_phy_set_channel() has to be called before frames can be
 * received.
 *
 * The caller must hold the mutex of the driver. The 802.11 core must be up as
 * bcm4360_power_up() leaves it, with its fast clock on and the MAC suspended.
 * Word 0x0a0 of the shared memory must hold the channel that will be set first.
 *
 * Takes the GPIO lines of the chip away from the MAC.
 *
 * Does not emit a signal. May sleep.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error the radio is off, unless the device is gone, and the
 * 802.11 core has to be reset before the next attempt.
 */
int bcm4360_phy_init(struct bcm4360 *bcm)
{
	int err;

	bcm4360_phy_forget(bcm);
	bcm->phy.filter_cap = 0;
	bcm->phy.dac_cap = 0;

	err = bcm4360_phy_check_mac(bcm);
	if (err)
		return err;

	err = phy_start(bcm);
	if (err) {
		bcm4360_phy_exit(bcm);
		return err;
	}

	bcm->phy.ready = true;

	return 0;
}

static int phy_init_registers(struct bcm4360 *bcm, bool is_5ghz)
{
	int err;

	bcm4360_phy_apply(bcm, phy_init_regs0, ARRAY_SIZE(phy_init_regs0), 0);
	if (!is_5ghz)
		bcm4360_phy_write(bcm, PHY_REG_3C4, PHY_REG_3C4_2GHZ);
	bcm4360_phy_apply(bcm, phy_init_regs1, ARRAY_SIZE(phy_init_regs1), 0);
	bcm4360_ioctl_update(bcm, 0, D11_IOCTL_MACPHYCLKEN);
	bcm4360_phy_apply(bcm, phy_init_regs2, ARRAY_SIZE(phy_init_regs2), 0);

	err = bcm4360_phy_cca_reset(bcm);
	if (err)
		return err;

	bcm4360_phy_apply(bcm, phy_init_regs3, ARRAY_SIZE(phy_init_regs3), 0);
	phy_apply_chains(bcm, phy_init_regs_chain,
			 ARRAY_SIZE(phy_init_regs_chain));
	bcm4360_phy_apply(bcm, phy_init_regs4, ARRAY_SIZE(phy_init_regs4), 0);
	phy_apply_chains(bcm, phy_interference1_chain,
			 ARRAY_SIZE(phy_interference1_chain));
	bcm4360_phy_apply(bcm, phy_interference1,
			  ARRAY_SIZE(phy_interference1), 0);
	bcm4360_phy_apply(bcm, phy_init_regs5, ARRAY_SIZE(phy_init_regs5), 0);

	return 0;
}

/*
 * Entries of the front-end table for the transmit state of each chain and band.
 * The idle values are those of the states in which nothing is received or
 * sent. With them, the RF sequencer cannot turn on the external power
 * amplifiers.
 */
static const struct {
	const char *name;
	u8 offset;
	u8 idle;
	u8 transmit;
} front_end_tx[] = {
	{ "2.4 GHz, chain 0", 0x09, 0x00, 0x01 },
	{ "5 GHz, chain 0", 0x19, 0x00, 0x02 },
	{ "2.4 GHz, chain 1", 0x29, 0x00, 0x80 },
	{ "5 GHz, chain 1", 0x39, 0x40, 0x41 },
};

static bool phy_check_front_end(struct bcm4360 *bcm, bool transmit)
{
	struct bcm4360_phy_tx_report *report = &bcm->phy.tx_report;
	struct bcm4360_phy_checks *checks;
	unsigned int c, i;
	u16 access, val;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	checks = transmit ? &report->transmit : &report->idle;
	checks->num = 0;
	for (i = 0; i < ARRAY_SIZE(front_end_tx); i++) {
		val = bcm4360_phytab_read16(bcm, PHYTAB_FEM_CTL,
					    front_end_tx[i].offset);
		bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
			.name = front_end_tx[i].name,
			.want = transmit ? front_end_tx[i].transmit :
					   front_end_tx[i].idle,
			/* The upper byte is not defined */
			.got = val & 0xff,
		});
	}
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	/* This would be stronger than the table */
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_check_reg(bcm, checks, "amplifier",
				      PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				      PHY_SWITCH_OVERRIDE_AMPLIFIER, 0);

	return bcm4360_phy_checks_pass(checks);
}

static bool phy_write_front_end(struct bcm4360 *bcm, bool transmit)
{
	unsigned int i;
	u16 access;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	for (i = 0; i < ARRAY_SIZE(front_end_tx); i++)
		bcm4360_phytab_write16(bcm, PHYTAB_FEM_CTL,
				       front_end_tx[i].offset,
				       transmit ? front_end_tx[i].transmit :
						  front_end_tx[i].idle);
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	return phy_check_front_end(bcm, transmit);
}

/**
 * bcm4360_phy_hold_amplifiers() - keep the power amplifiers off
 * @bcm: the device; the MAC must be suspended
 *
 * This only removes their amplification. It does not keep the chip silent: a
 * signal from its own output stage could still leak to the antenna.
 *
 * The power loop must not stay on, because it sees no power any more and would
 * raise the gain to its maximum.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error, the PHY needs a reset.
 */
int bcm4360_phy_hold_amplifiers(struct bcm4360 *bcm)
{
	const struct bcm4360_phy_check *check = bcm->phy.tx_report.idle.check;
	const struct bcm4360_phy_check *old = check + ARRAY_SIZE(front_end_tx);
	bool overridden = true, idle = true;
	unsigned int c, i;

	if (phy_write_front_end(bcm, false)) {
		bcm->phy.amplifiers = false;
		return 0;
	}

	for (i = 0; i < ARRAY_SIZE(front_end_tx); i++)
		if (check[i].got != check[i].want)
			idle = false;

	/* This also affects the switches, which does not matter any more */
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				  PHY_SWITCH_OVERRIDE_AMPLIFIER);
	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		if (!(bcm4360_phy_read(bcm, PHY_CHAIN(PHY_SWITCH_OVERRIDE, c)) &
		      PHY_SWITCH_OVERRIDE_AMPLIFIER))
			overridden = false;

	/* For example from an earlier call, if the PHY was not reset since */
	if (idle)
		return bcm4360_error(bcm, -EIO,
				     "the front-end is idle, but its override was already on, 0x%04x 0x%04x",
				     old[0].got, old[1].got);

	return bcm4360_error(bcm, -EIO,
			     "the front-end does not stay idle, 0x%02x 0x%02x 0x%02x 0x%02x, and its override %s",
			     check[0].got, check[1].got, check[2].got,
			     check[3].got,
			     overridden ? "is on" : "does not work");
}

/**
 * bcm4360_phy_release_amplifiers() - let the PHY turn the amplifiers on
 * @bcm: the device; the MAC must be suspended and the power loop off
 *
 * From now on, the power amplifiers are on whenever the PHY transmits. Nothing
 * else may be missing for that.
 *
 * Return: true if the front-end keeps the new state. If not, the caller must
 * use bcm4360_phy_hold_amplifiers().
 */
bool bcm4360_phy_release_amplifiers(struct bcm4360 *bcm)
{
	bcm->phy.amplifiers = true;

	return phy_write_front_end(bcm, true);
}

/* Give the PHY control over the switches and amplifiers on the board */
static int phy_init_front_end(struct bcm4360 *bcm)
{
	struct bcma_drv_cc *cc = bcm->cc;
	int err;

	bcm4360_phytab_write(bcm, &bcm4360_phy_fem_table);
	err = bcm4360_phy_hold_amplifiers(bcm);
	if (err)
		return err;

	bcm4360_phy_set(bcm, PHY_FEM_CTL, PHY_FEM_CTL_BIT8);
	bcm4360_phy_write(bcm, PHY_FEM_REG_414, PHY_FEM_REG_414_VALUE);
	bcma_cc_set32(cc, BCMA_CC_CHIPCTL, CC_CHIPCTL_FEM_PINS);
	bcm4360_phy_update(bcm, PHY_FEM_PINS, PHY_FEM_PINS_SELECT,
			   FIELD_PREP(PHY_FEM_PINS_SELECT, FEM_PINS_SELECT));
	bcm4360_phy_set(bcm, PHY_FEM_CTL, PHY_FEM_CTL_BIT9);
	bcma_chipco_gpio_out(cc, FEM_GPIO_LINES, 0);
	bcma_chipco_gpio_outen(cc, FEM_GPIO_LINES, FEM_GPIO_LINES);
	bcma_chipco_gpio_control(cc, FEM_GPIO_LINES, 0);

	if (bcm->board.boardflags & BFL_BT_COEX)
		bcma_cc_set32(cc, BCMA_CC_CHIPCTL, CC_CHIPCTL_BT_COEX);

	return 0;
}

static void phy_update_filter(struct bcm4360 *bcm, u16 low, u16 high, u32 mask,
			      u32 value)
{
	u32 word;

	word = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ, low);
	word |= (u32)bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ, high) << 16;
	word = (word & ~mask) | value;
	bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, low, lower_16_bits(word));
	bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, high, upper_16_bits(word));
}

static void phy_set_dac_cap(struct bcm4360 *bcm, u16 offset, u16 mask)
{
	u16 cap = bcm->phy.dac_cap;
	u16 val;

	val = bcm4360_phytab_read16(bcm, PHYTAB_RFSEQ, offset);
	val &= ~mask;
	val |= (FIELD_PREP(DAC_CAP_LOW, cap) | FIELD_PREP(DAC_CAP_HIGH, cap)) &
	       mask;
	bcm4360_phytab_write16(bcm, PHYTAB_RFSEQ, offset, val);
}

/* Use the results of the RC calibration of the radio */
static void phy_apply_rc_calibration(struct bcm4360 *bcm)
{
	static const u16 dac_base[BCM4360_PHY_CHAINS] = { 0x3f0, 0x060 };
	static const u8 dac_offset[] = { 0xb, 0xc, 0xe, 0xf };
	const u32 cap = bcm->phy.filter_cap;
	const u32 tx_mask = LPF_TX_CAP1 | LPF_CAP2;
	unsigned int c, i;
	u32 tx0, tx12;

	tx0 = FIELD_PREP(LPF_TX_CAP1, (cap * LPF_TX_SCALE0) >> 8) |
	      FIELD_PREP(LPF_CAP2, cap);
	tx12 = FIELD_PREP(LPF_TX_CAP1, (cap * LPF_TX_SCALE12) >> 8) |
	       FIELD_PREP(LPF_CAP2, cap);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		for (i = 0; i < LPF_STAGES; i++)
			phy_update_filter(bcm, LPF_LOW(c) + i, LPF_HIGH(c) + i,
					  LPF_CAP1 | LPF_CAP2,
					  FIELD_PREP(LPF_CAP1, cap) |
					  FIELD_PREP(LPF_CAP2, cap));

		for (i = 0; i < ARRAY_SIZE(dac_offset); i++)
			phy_set_dac_cap(bcm, dac_base[c] + dac_offset[i],
					DAC_CAP_LOW | DAC_CAP_HIGH);
		phy_set_dac_cap(bcm, dac_base[c] + 0xa, DAC_CAP_LOW);

		phy_update_filter(bcm, LPF_TX0_LOW(c), LPF_TX0_HIGH(c), tx_mask,
				  tx0);
		phy_update_filter(bcm, LPF_TX1_LOW(c), LPF_TX1_HIGH(c), tx_mask,
				  tx12);
		phy_update_filter(bcm, LPF_TX2_LOW(c), LPF_TX2_HIGH(c), tx_mask,
				  tx12);
	}
}

static int phy_init_tables(struct bcm4360 *bcm)
{
	u16 access;
	size_t i;
	int err;

	access = bcm4360_phy_set_saved(bcm, PHY_ACCESS, PHY_ACCESS_TABLES);
	err = phy_init_front_end(bcm);
	if (err)
		goto out;
	phy_apply_rc_calibration(bcm);
	for (i = 0; i < bcm4360_phy_num_init_tables; i++)
		bcm4360_phytab_write(bcm, &bcm4360_phy_init_tables[i]);
out:
	bcm4360_phy_update(bcm, PHY_ACCESS, PHY_ACCESS_TABLES, access);

	return err;
}

/*
 * Take a chain that the board does not connect out of use. The sequencer has
 * to run through its states for this. The power amplifiers are held off, which
 * is checked before and after it, because the override that is used meanwhile
 * ends here.
 */
static int phy_init_chains(struct bcm4360 *bcm)
{
	u16 override[BCM4360_PHY_CHAINS];
	u16 chains, mode, reg_6d8, fitted, reg;
	unsigned int c;
	int err;

	fitted = bcm4360_phy_read(bcm, PHY_CHAINS);
	if (fitted == U16_MAX)
		return bcm4360_error(bcm, -EIO, "cannot read the chains");
	if (BIT(FIELD_GET(PHY_CHAINS_NUM, fitted)) - 1 == bcm->rx_chains)
		return 0;

	/* With this, they stay off when the override below ends */
	err = bcm4360_phy_hold_amplifiers(bcm);
	if (err)
		return err;
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		reg = PHY_CHAIN(PHY_SWITCH_OVERRIDE, c);
		override[c] = bcm4360_phy_read(bcm, reg);
	}

	chains = bcm4360_phy_read(bcm, PHY_RFSEQ_CHAINS);
	mode = bcm4360_phy_read(bcm, PHY_RFSEQ_MODE);
	reg_6d8 = bcm4360_phy_read(bcm, PHY_CHAIN_REG_6D8);

	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_CHAIN_REG_6D8), U16_MAX);
	fsleep(10);
	bcm4360_phy_update(bcm, PHY_RX_CHAINS, PHY_RX_CHAINS_MASK,
			   bcm->rx_chains);
	bcm4360_phy_update(bcm, PHY_RFSEQ_CHAINS, PHY_RFSEQ_CHAINS_RX,
			   FIELD_PREP(PHY_RFSEQ_CHAINS_RX, bcm->rx_chains));
	bcm4360_phy_set(bcm, PHY_RFSEQ_CHAINS, PHY_RFSEQ_CHAINS_SWITCH);
	bcm4360_phy_clear(bcm, PHY_RFSEQ_CHAINS, PHY_RFSEQ_CHAINS_TX);
	bcm4360_phy_set(bcm, PHY_RFSEQ_MODE, PHY_RFSEQ_MODE_BIT0);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				  PHY_SWITCH_OVERRIDE_PA_OFF);
	bcm4360_phy_set(bcm, PHY_REG_406, PHY_REG_406_BIT3);
	bcm4360_phy_clear(bcm, PHY_REG_406, PHY_REG_406_HIGH);

	err = phy_rfseq_run(bcm, PHY_RFSEQ_RX2TX);
	if (err)
		return err;
	err = phy_rfseq_run(bcm, PHY_RFSEQ_TX2RX);
	if (err)
		return err;

	for (c = 0; c < BCM4360_PHY_CHAINS; c++)
		bcm4360_phy_write(bcm, PHY_CHAIN(PHY_SWITCH_OVERRIDE, c),
				  override[c]);
	bcm4360_phy_clear(bcm, PHY_REG_406, PHY_REG_406_BIT3);

	bcm4360_phy_update(bcm, PHY_RFSEQ_CHAINS, PHY_RFSEQ_CHAINS_TX,
			   bcm->tx_chains);
	bcm4360_phy_update(bcm, PHY_RFSEQ_CHAINS, PHY_RFSEQ_CHAINS_SWITCH,
			   chains);
	bcm4360_phy_write(bcm, PHY_RFSEQ_MODE, mode);
	bcm4360_phy_write(bcm, PHY_ALL_CHAINS(PHY_CHAIN_REG_6D8), reg_6d8);

	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		reg = PHY_CHAIN(PHY_SWITCH_OVERRIDE, c);
		if (bcm4360_phy_read(bcm, reg) != override[c])
			return bcm4360_error(bcm, -EIO,
					     "the front-end of chain %u keeps its override",
					     c);
	}
	if (!phy_check_front_end(bcm, false)) {
		err = bcm4360_error(bcm, -EIO,
				    "the front-end has not stayed idle");
		/* Until the PHY is reset */
		bcm4360_phy_hold_amplifiers(bcm);
		return err;
	}

	return 0;
}

/**
 * bcm4360_phy_init_first_channel() - second part of the PHY setup
 * @bcm: the device
 * @is_5ghz: the first channel is in the 5 GHz band
 *
 * To be called while the first channel is set, after the radio has been tuned.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_phy_init_first_channel(struct bcm4360 *bcm, bool is_5ghz)
{
	int err;

	err = phy_init_registers(bcm, is_5ghz);
	if (err)
		return err;
	err = phy_init_tables(bcm);
	if (err)
		return err;

	return phy_init_chains(bcm);
}

/**
 * bcm4360_phy_finish_first_channel() - last part of the PHY setup
 * @bcm: the device, after the first channel has been set
 */
void bcm4360_phy_finish_first_channel(struct bcm4360 *bcm)
{
	bcm4360_phy_apply(bcm, phy_init_final, ARRAY_SIZE(phy_init_final), 0);
}

/**
 * bcm4360_phy_interference_off() - turn the interference mitigation off
 * @bcm: the device
 */
void bcm4360_phy_interference_off(struct bcm4360 *bcm)
{
	phy_apply_chains(bcm, phy_interference1_chain,
			 ARRAY_SIZE(phy_interference1_chain));
	bcm4360_phy_apply(bcm, phy_interference1,
			  ARRAY_SIZE(phy_interference1), 0);
	phy_apply_chains(bcm, phy_interference2_chain,
			 ARRAY_SIZE(phy_interference2_chain));
}

/**
 * bcm4360_phy_exit() - turn the radio off
 * @bcm: the device
 *
 * Belongs between the last reset of the 802.11 core and turning off the PLL
 * during a power-down. Can be called in any state of the PHY, also after an
 * error.
 *
 * The caller must hold the mutex of the driver. The 802.11 core must be up and
 * its MAC suspended or stopped. May sleep.
 */
void bcm4360_phy_exit(struct bcm4360 *bcm)
{
	bcm4360_phy_forget(bcm);

	if (bcm4360_is_present(bcm))
		bcm4360_radio_off(bcm);
}
