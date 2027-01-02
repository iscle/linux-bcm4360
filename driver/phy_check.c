// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Reading back what the transmit power depends on
 */

#include <linux/array_size.h>

#include "bcm4360.h"
#include "phy_internal.h"

/**
 * bcm4360_phy_checks_add() - add a result to a list
 * @checks: the list
 * @check: the result
 */
void bcm4360_phy_checks_add(struct bcm4360_phy_checks *checks,
			    const struct bcm4360_phy_check *check)
{
	/* Counted in any case, so that bcm4360_phy_checks_pass() notices it */
	if (checks->num < ARRAY_SIZE(checks->check))
		checks->check[checks->num] = *check;
	checks->num++;
}

/**
 * bcm4360_phy_check_reg() - read a PHY register back
 * @bcm: the device
 * @checks: list for the result
 * @name: what the register is for
 * @reg: the register
 * @mask: bits to compare
 * @want: value that these bits must have
 */
void bcm4360_phy_check_reg(struct bcm4360 *bcm,
			   struct bcm4360_phy_checks *checks, const char *name,
			   u16 reg, u16 mask, u16 want)
{
	bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
		.name = name,
		.reg = reg,
		.want = want,
		.got = bcm4360_phy_read(bcm, reg) & mask,
	});
}

/**
 * bcm4360_radio_check_reg() - read a radio register back
 * @bcm: the device
 * @checks: list for the result
 * @name: what the register is for
 * @reg: the register
 * @mask: bits to compare
 * @want: value that these bits must have
 */
void bcm4360_radio_check_reg(struct bcm4360 *bcm,
			     struct bcm4360_phy_checks *checks,
			     const char *name, u16 reg, u16 mask, u16 want)
{
	bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
		.name = name,
		.is_radio = true,
		.reg = reg,
		.want = want,
		.got = bcm4360_radio_read(bcm, reg) & mask,
	});
}

/**
 * bcm4360_phytab_check() - read a block of a PHY table back
 * @bcm: the device; PHY_ACCESS_TABLES must be set
 * @checks: list for the result
 * @name: what the block is for
 * @tab: the block with the values that it must have
 */
void bcm4360_phytab_check(struct bcm4360 *bcm,
			  struct bcm4360_phy_checks *checks, const char *name,
			  const struct bcm4360_phytab *tab)
{
	bcm4360_phy_checks_add(checks, &(struct bcm4360_phy_check) {
		.name = name,
		.got = bcm4360_phytab_compare(bcm, tab),
	});
}

/**
 * bcm4360_phy_checks_pass() - look for a wrong value in a list
 * @checks: the list
 *
 * Return: true if everything has the right value.
 */
bool bcm4360_phy_checks_pass(const struct bcm4360_phy_checks *checks)
{
	unsigned int i;

	if (!checks->num || checks->num > ARRAY_SIZE(checks->check))
		return false;

	for (i = 0; i < checks->num; i++)
		if (checks->check[i].got != checks->check[i].want)
			return false;

	return true;
}
