// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * PHY and radio
 */

#include <linux/bitfield.h>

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

	return 0;
}
