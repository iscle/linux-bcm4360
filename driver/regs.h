/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Register definitions
 *
 * Names follow b43 and brcmsmac where these drivers have one.
 */

#ifndef BCM4360_REGS_H
#define BCM4360_REGS_H

#include <linux/bits.h>

/* Size of the register window of a core */
#define D11_REG_SPACE			0x1000

/*
 * Wrapper registers of the 802.11 core that look like a selection of signals
 * between the cores. The meaning of the values is unknown.
 */
#define D11_WRAP_OOB_SEL		0x160
#define  D11_WRAP_OOB_SEL_NO_LTR	0x02848180
#define  D11_WRAP_OOB_SEL_LTR		0x02838280
#define D11_WRAP_OOB_SEL_HIGH		0x164
#define  D11_WRAP_OOB_SEL_HIGH_VALUE	0x3

/* ChipCommon, in addition to BCMA_CC_* */
#define CC_CHIPSTAT_BIT5		BIT_U32(5)	/* meaning unknown */
#define CC_OTPS_READY			BIT_U32(12)
#define CC_CAP_OTP_SIZE			GENMASK_U32(21, 19)
#define CC_OTPL_TYPE			GENMASK_U32(18, 16)
#define  CC_OTPL_TYPE_SUPPORTED		1
#define CC_OTPL_HW_WORD			GENMASK_U32(11, 4)

/* PCIe Gen2 core, in addition to BCMA_CORE_PCIE2_* */
#define PCIE2_CLKCTL_FORCED		BIT_U32(0)
#define PCIE2_CLKCTL_BIT4		BIT_U32(4)	/* meaning unknown */
#define PCIE2_SHADOW_CORE_INDEX		GENMASK_U32(15, 12)	/* first word */
#define PCIE2_SHADOW_PM_WORD		52
#define PCIE2_SHADOW_PM_CLOCK		GENMASK_U32(3, 1)
#define  PCIE2_SHADOW_PM_CLOCK_FIX	2
#define PCIE2_CFG_PM_CLOCK		0x4e0
#define  PCIE2_CFG_PM_CLOCK_VALUE	0x17

#endif /* BCM4360_REGS_H */
