// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Contents of the debugfs files of the PHY
 */

#include <linux/bitfield.h>
#include <linux/seq_file.h>

#include "bcm4360.h"
#include "phy_internal.h"

/**
 * bcm4360_phy_show_report() - show what was found while the PHY was started
 * @bcm: the device
 * @file: output
 *
 * The caller must hold the mutex of the driver. Does not use the hardware.
 */
void bcm4360_phy_show_report(const struct bcm4360 *bcm, struct seq_file *file)
{
	const struct bcm4360_phy *phy = &bcm->phy;
	const struct bcm4360_phy_report *report = &phy->report;
	unsigned int c, i;

	if (report->has_version) {
		seq_printf(file, "PHY register 0x000: 0x%04x\n",
			   report->version);
		seq_printf(file, "PHY register 0x00b: 0x%04x\n",
			   report->chains);
	}
	if (phy->has_otp)
		seq_printf(file, "OTP word 0x%02x: 0x%04x\n",
			   OTP_WORD_REGULATOR, phy->otp);
	if (report->has_regulator) {
		seq_printf(file, "old regulator control 0: 0x%08x, code %u\n",
			   report->old_regulator,
			   FIELD_GET(PMU_REGCTL0_CODE, report->old_regulator));
		seq_printf(file, "new regulator code: %u\n",
			   report->regulator_code);
	}
	seq_printf(file, "RC calibration: filter %u, DAC %u\n",
		   phy->filter_cap, phy->dac_cap);

	for (c = 0; report->has_biquads && c < BCM4360_PHY_CHAINS; c++)
		for (i = 0; i < BCM4360_NUM_BIQUADS; i++)
			seq_printf(file,
				   "chain %u biquad %u: gains %*ph, codes %*ph\n",
				   c, i, BCM4360_BIQUAD_STEPS,
				   report->biquad_gain[c][i],
				   BCM4360_BIQUAD_STEPS,
				   report->biquad_code[c][i]);

	if (phy->tuned)
		seq_printf(file,
			   "channel: centre %u MHz, width %u MHz, primary part %u\n",
			   phy->chan.freq, 20 << phy->chan.width,
			   phy->chan.primary);
	else
		seq_puts(file, "channel: none\n");
}

/**
 * bcm4360_phy_show_registers() - show registers that matter for reception
 * @bcm: the device
 * @file: output
 *
 * The caller must hold the mutex of the driver, and the 802.11 core must be up.
 * The MAC may run, because it is always kept awake.
 *
 * Return: 0, -EBUSY if the microcode is not ready for it, or another negative
 * error code.
 */
int bcm4360_phy_show_registers(struct bcm4360 *bcm, struct seq_file *file)
{
	static const u16 regs[] = {
		PHY_BANDCTL, PHY_CLASSIFIER, PHY_ACCESS, PHY_REG_1B0,
		PHY_CRS_SUBCHANNEL(0), PHY_CRS_MIN_POWER(0), PHY_CRS_ENABLE,
		PHY_RFSEQ_MODE, PHY_RFSEQ_CHAINS, PHY_RFSEQ_STATUS,
		PHY_FEM_CTL, PHY_FEM_REG_414, PHY_FEM_PINS,
		PHY_CRS_CHAIN1_OFFSET(0),
	};
	const u16 gain_end = PHY_GAIN_WORDS(BCM4360_NUM_GAINS);
	u32 macctl = bcma_read32(bcm->core, D11_MACCTL);
	unsigned int c, i;
	u16 state, reg;

	if (macctl == U32_MAX)
		return bcm4360_is_present(bcm) ? -EIO : -ENODEV;
	state = bcm4360_shm_read(bcm, D11_SHM_UCODE_STATE);
	if (!(macctl & D11_MACCTL_AWAKE) ||
	    (state != D11_UCODE_STATE_ACTIVE &&
	     state != D11_UCODE_STATE_SUSPENDED))
		return -EBUSY;

	if (bcm->phy.tuned)
		seq_printf(file, "PHY 0x%03x before the first write: 0x%04x\n",
			   PHY_REG_1B0, bcm->phy.report.old_1b0);
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		seq_printf(file, "PHY 0x%03x: 0x%04x\n", regs[i],
			   bcm4360_phy_read(bcm, regs[i]));
	for (c = 0; c < BCM4360_PHY_CHAINS; c++) {
		reg = PHY_CHAIN(PHY_CRS_CHAIN, c);
		seq_printf(file, "PHY 0x%03x: 0x%04x\n", reg,
			   bcm4360_phy_read(bcm, reg));
		for (reg = PHY_GAIN_WORDS(0); reg < gain_end; reg++)
			seq_printf(file, "PHY 0x%03x: 0x%04x\n",
				   PHY_CHAIN(reg, c),
				   bcm4360_phy_read(bcm, PHY_CHAIN(reg, c)));
	}
	seq_printf(file, "chip control: 0x%08x\n",
		   bcma_cc_read32(bcm->cc, BCMA_CC_CHIPCTL));
	/* Line 2 is an input that may ask for a lower transmit power */
	seq_printf(file, "GPIO input: 0x%08x\n",
		   bcma_cc_read32(bcm->cc, BCMA_CC_GPIOIN));

	return 0;
}
