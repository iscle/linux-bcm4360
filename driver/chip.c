// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Clocks, power resources and PCIe core
 *
 * bcma has already set up the parts of ChipCommon that are the same for all
 * chips, and does so again after a resume.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/export.h>
#include <linux/math64.h>
#include <linux/pci.h>
#include <kunit/visibility.h>

#include "bcm4360.h"

/* Baseband PLL. Its reference clock is the 40 MHz crystal. */
#define PLL_REF_HZ			40000000ULL
#define PLL_REF_KHZ			40000
#define PLL_CTL2			2
#define  PLL_CTL2_MODE			GENMASK(6, 4)
#define   PLL_CTL2_MODE_FRACTIONAL	3
#define  PLL_CTL2_NDIV_INT		GENMASK(31, 7)
#define PLL_CTL3			3
#define  PLL_CTL3_NDIV_FRAC		GENMASK(23, 0)
#define  PLL_CTL3_FRAC_BITS		24
#define PLL_CTL6			6
#define PLL_CTL14			14

/* 960.0098 MHz. The meaning of bit 0 of control 2 is unknown. */
#define PLL_CTL2_960MHZ			(FIELD_PREP(PLL_CTL2_NDIV_INT, 24) | \
					 FIELD_PREP(PLL_CTL2_MODE, \
						    PLL_CTL2_MODE_FRACTIONAL) | \
					 BIT(0))
#define PLL_CTL3_960MHZ			0x100e
/* Value for controls 6 and 14, meaning unknown */
#define PLL_CTL6_14_VALUE		0x09048562

/* The TSF divider is 2^26 MHz over a sixth of the PLL frequency */
#define TSF_CLK_FRAC_BITS		26
#define TSF_CLK_PLL_DIV			6

/* PMU resources. Only the numbers are known, not what they supply. */
#define PMU_RES_TIMER			6
#define  PMU_RES_TIMER_VALUE		0x00200001
#define PMU_RES_MAX_BASE		GENMASK(8, 0)
#define PMU_RES_ALWAYS_ON		GENMASK(10, 9)
#define PMU_RES_TIMEOUT_US		15000
#define PMU_RES_SETTLE_US		2000

/**
 * bcm4360_tsf_clk_frac() - calculate the clock divider of the TSF
 * @pll2: PLL control register 2
 * @pll3: PLL control register 3
 *
 * Return: value for the TSF clock registers, or 0 if the PLL settings make no
 * sense.
 */
u32 bcm4360_tsf_clk_frac(u32 pll2, u32 pll3)
{
	u64 ratio, pll_hz, frac;

	/* The ratio of the PLL as a number with 24 fractional bits */
	ratio = (u64)FIELD_GET(PLL_CTL2_NDIV_INT, pll2) << PLL_CTL3_FRAC_BITS;
	if (FIELD_GET(PLL_CTL2_MODE, pll2) == PLL_CTL2_MODE_FRACTIONAL)
		ratio |= FIELD_GET(PLL_CTL3_NDIV_FRAC, pll3);

	pll_hz = mul_u64_u64_shr(ratio, PLL_REF_HZ, PLL_CTL3_FRAC_BITS);
	if (!pll_hz)
		return 0;

	frac = DIV64_U64_ROUND_CLOSEST((u64)TSF_CLK_PLL_DIV * 1000000 <<
				       TSF_CLK_FRAC_BITS, pll_hz);

	return frac > U32_MAX ? 0 : frac;
}
EXPORT_SYMBOL_IF_KUNIT(bcm4360_tsf_clk_frac);

/* Let the PLL take over new values of its control registers */
static void bcm4360_pll_update(struct bcma_drv_cc *cc)
{
	bcma_pmu_set32(cc, BCMA_CC_PMU_CTL, BCMA_CC_PMU_CTL_PLL_UPD);
}

static void bcm4360_check_xtal(struct bcm4360 *bcm)
{
	u32 status = bcma_cc_read32(bcm->cc, BCMA_CC_CHIPSTAT);
	u16 xtal_khz = bcm->board.xtal_khz;

	if ((xtal_khz && xtal_khz != PLL_REF_KHZ) ||
	    !(status & BCMA_CC_CHIPST_4360_XTAL_40MZ))
		dev_warn(bcm->dev,
			 "crystal is not as expected: board data %u kHz, chip status 0x%08x\n",
			 xtal_khz, status);
}

/**
 * bcm4360_chip_init() - set up the baseband PLL
 * @bcm: the device, after bcm4360_board_read()
 *
 * Needed once after the chip has got power.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_chip_init(struct bcm4360 *bcm)
{
	struct bcma_drv_cc *cc = bcm->cc;
	u32 pll2, pll3, clkctl;

	clkctl = bcma_cc_read32(cc, BCMA_CLKCTLST);
	if (clkctl == U32_MAX)
		return -ENODEV;

	/* A running PLL has been set up by the system firmware */
	if (!(clkctl & BCMA_CLKCTLST_HAVEHT)) {
		bcma_chipco_pll_write(cc, PLL_CTL2, PLL_CTL2_960MHZ);
		bcma_chipco_pll_write(cc, PLL_CTL3, PLL_CTL3_960MHZ);
		bcm4360_pll_update(cc);
	}

	pll2 = bcma_chipco_pll_read(cc, PLL_CTL2);
	pll3 = bcma_chipco_pll_read(cc, PLL_CTL3);
	bcm->tsf_clk_frac = bcm4360_tsf_clk_frac(pll2, pll3);
	if (!bcm->tsf_clk_frac)
		return bcm4360_error(bcm, -EIO, "invalid PLL settings");

	bcm4360_check_xtal(bcm);

	return 0;
}

/**
 * bcm4360_pmu_init_resources() - set up the power resources
 * @bcm: the device; the driver must not have the 802.11 core running
 *
 * bcma does not know the resources of this chip.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_pmu_init_resources(struct bcm4360 *bcm)
{
	struct bcma_drv_cc *cc = bcm->cc;
	int err;

	err = bcm4360_map_core(bcm, bcm->pcie->core);
	if (err)
		return err;

	bcma_pmu_write32(cc, BCMA_CC_PMU_RES_TABSEL, PMU_RES_TIMER);
	bcma_pmu_write32(cc, BCMA_CC_PMU_RES_UPDNTM, PMU_RES_TIMER_VALUE);

	if (!(bcma_cc_read32(cc, BCMA_CC_CHIPSTAT) & CC_CHIPSTAT_BIT5)) {
		bcma_chipco_pll_write(cc, PLL_CTL6, PLL_CTL6_14_VALUE);
		bcma_chipco_pll_write(cc, PLL_CTL14, PLL_CTL6_14_VALUE);
		bcm4360_pll_update(cc);

		/* Add the missing resources before the others are removed */
		bcma_pmu_set32(cc, BCMA_CC_PMU_MAXRES_MSK, PMU_RES_MAX_BASE);
		bcma_pmu_write32(cc, BCMA_CC_PMU_MAXRES_MSK, PMU_RES_MAX_BASE);
	}

	bcma_pmu_set32(cc, BCMA_CC_PMU_MAXRES_MSK, PMU_RES_ALWAYS_ON);
	bcma_pmu_set32(cc, BCMA_CC_PMU_MINRES_MSK, PMU_RES_ALWAYS_ON);

	pcie2_set32(bcm->pcie, BCMA_CLKCTLST, PCIE2_CLKCTL_BIT4);

	err = bcm4360_poll32(cc->pmu.core, BCMA_CC_PMU_RES_PEND, U32_MAX, 0,
			     PMU_RES_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err, "power resources are not ready");
	fsleep(PMU_RES_SETTLE_US);

	return 0;
}

/**
 * bcm4360_pcie_init() - set up the PCIe core
 * @bcm: the device; the driver must not have the 802.11 core running
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_pcie_init(struct bcm4360 *bcm)
{
	struct bcma_drv_pcie2 *pcie = bcm->pcie;
	u8 index = pcie->core->core_index;
	u16 shadow;
	int err;

	err = bcm4360_map_core(bcm, pcie->core);
	if (err)
		return err;

	shadow = pcie2_read16(pcie,
			      BCMA_CORE_PCIE2_SPROM(PCIE2_SHADOW_PM_WORD));
	if (shadow == U16_MAX && !bcm4360_is_present(bcm))
		return -ENODEV;
	if (FIELD_GET(PCIE2_SHADOW_PM_CLOCK, shadow) ==
	    PCIE2_SHADOW_PM_CLOCK_FIX) {
		pcie2_write32(pcie, BCMA_CORE_PCIE2_CONFIGINDADDR,
			      PCIE2_CFG_PM_CLOCK);
		pcie2_write32(pcie, BCMA_CORE_PCIE2_CONFIGINDDATA,
			      PCIE2_CFG_PM_CLOCK_VALUE);
	}

	/* Do not keep the clock running when nobody needs it */
	if (pcie2_read32(pcie, BCMA_CLKCTLST) & PCIE2_CLKCTL_FORCED)
		pcie2_mask32(pcie, BCMA_CLKCTLST, ~PCIE2_CLKCTL_FORCED);

	/* The shadow of the board data has to name the PCIe core */
	shadow = pcie2_read16(pcie, BCMA_CORE_PCIE2_SPROM(0));
	if (FIELD_GET(PCIE2_SHADOW_CORE_INDEX, shadow) != index) {
		FIELD_MODIFY(PCIE2_SHADOW_CORE_INDEX, &shadow, index);
		pcie2_write16(pcie, BCMA_CORE_PCIE2_SPROM(0), shadow);
	}

	/* Sets the maximum read request size */
	bcma_host_pci_up(bcm->core->bus);

	return 0;
}

/**
 * bcm4360_pcie_init_once() - set up how the 802.11 core uses the PCIe link
 * @bcm: the device, after bcm4360_pcie_init() and with the 802.11 core mapped
 *
 * Needed once, before the first reset of the 802.11 core. Uses only the
 * wrapper of the core, which works in any state of the core.
 */
void bcm4360_pcie_init_once(struct bcm4360 *bcm)
{
	u32 oob = D11_WRAP_OOB_SEL_NO_LTR;
	u16 devctl2;

	pcie_capability_read_word(bcm->pdev, PCI_EXP_DEVCTL2, &devctl2);
	if (devctl2 & PCI_EXP_DEVCTL2_LTR_EN)
		oob = D11_WRAP_OOB_SEL_LTR;

	bcma_awrite32(bcm->core, D11_WRAP_OOB_SEL, oob);
	bcma_aread32(bcm->core, D11_WRAP_OOB_SEL);
	bcma_awrite32(bcm->core, D11_WRAP_OOB_SEL_HIGH,
		      D11_WRAP_OOB_SEL_HIGH_VALUE);
	bcma_aread32(bcm->core, D11_WRAP_OOB_SEL_HIGH);

	/* Both OBFF enable bits; together they stand for the WAKE# signal */
	pcie_capability_clear_word(bcm->pdev, PCI_EXP_DEVCTL2,
				   PCI_EXP_DEVCTL2_OBFF_WAKE_EN);
}
