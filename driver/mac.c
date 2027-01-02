// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Start and stop of the 802.11 core
 */

#include <linux/array_size.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/minmax.h>
#include <linux/pci.h>
#include <linux/string.h>

#include "bcm4360.h"
#include "chan.h"
#include "phy_internal.h"
#include "rx.h"
#include "tx.h"

#define CLOCK_SETTLE_US			64
#define CLOCK_HT_TIMEOUT_US		15000
#define CLOCK_PLL_TIMEOUT_US		100000
#define UCODE_START_TIMEOUT_US		1000000
#define MAC_SUSPEND_TIMEOUT_US		83000
#define MAC_ENABLE_TIMEOUT_US		100
#define MAC_ENABLE_POLL_US		10

/* MAC control while the microcode is stopped */
#define MACCTL_IDLE			(D11_MACCTL_AWAKE | \
					 D11_MACCTL_IHR_ENABLED)

/* GPIO lines that the MAC can drive */
#define GPIO_PA_CONTROL			BIT(9)
#define GPIO_ANT_SWITCH			GENMASK(13, 12)

/* Patterns for a test of the register access */
#define ACCESS_TEST_1			0xaa5555aa
#define ACCESS_TEST_2			0x55aaaa55

/* Transmit buffer manager */
#define TXBM_TIMEOUT_US			200
#define TXBM_BLOCKS_PER_QUAD		4
#define TXBM_FIFO_TEMPLATES		7
#define TXBM_TEMPLATE_BLOCKS		42	/* receive and templates */
#define TXBM_TEMPLATE_THRESHOLD		0x262a
#define TXBM_TX_LIMIT1			32
#define TXBM_TX_FIFO_DEF		11
#define TXBM_TX_THRESHOLD		0x1216

/* Defaults for the microcode and the MAC */
#define MAX_BURST_FRAMES		8
#define ANT_SWAP_THRESHOLD		10
#define SHORT_RETRY_LIMIT		7
#define LONG_RETRY_LIMIT		6
#define SHORT_FALLBACK_LIMIT		3
#define LONG_FALLBACK_LIMIT		2
#define FAST_PWRUP_DELAY_US		3000
#define EDCF_RETRY_LIMITS	(FIELD_PREP_CONST(D11_EDCF_RETRY_SHORT, \
						  SHORT_RETRY_LIMIT) | \
				 FIELD_PREP_CONST(D11_EDCF_RETRY_SHORT_FALLBACK, \
						  SHORT_FALLBACK_LIMIT) | \
				 FIELD_PREP_CONST(D11_EDCF_RETRY_LONG, \
						  LONG_RETRY_LIMIT) | \
				 FIELD_PREP_CONST(D11_EDCF_RETRY_LONG_FALLBACK, \
						  LONG_FALLBACK_LIMIT))
#define AIFSN_MIN			1
#define CW_MIN				15
#define CW_MAX				1023
#define SYNTH_POWER_UP_US		576
#define SLOT_TIME_SHORT_US		9
#define SLOT_TIME_LONG_US		20
/* For A-MPDUs of up to 64 KB */
#define RX_AMPDU_LIMIT			0xffff
#define RX_AMPDU_WATCHDOG		4
/* The microcode gives up at once and never answers a probe request */
#define PROBE_RESP_TIME_US		1
/* Contention-free period: as rare as possible, since it is not used */
#define CFP_INTERVAL_US			0x02000000
#define CFP_REP				0x80000000

/*
 * While the core has a clock, internal registers are always enabled and the
 * microcode never stays at its entry point. Anything else, and in particular
 * all ones, means that the device is gone.
 */
static bool mac_is_alive(struct bcm4360 *bcm)
{
	u32 val = bcma_read32(bcm->core, D11_MACCTL);

	return (val & (D11_MACCTL_IHR_ENABLED | D11_MACCTL_PSM_JMP0)) ==
	       D11_MACCTL_IHR_ENABLED;
}

static void mac_irq_disable(struct bcm4360 *bcm)
{
	bcma_write32(bcm->core, D11_IRQ_MASK, 0);
	bcma_read32(bcm->core, D11_IRQ_MASK);
	udelay(1);
}

/*
 * bcma_core_set_clockmode() is not used because it does not report a timeout,
 * and because it sets all other bits of the register to turn the clock off.
 */
static int mac_force_fast_clock(struct bcm4360 *bcm)
{
	int err;

	bcma_set32(bcm->core, D11_CLKCTL, D11_CLKCTL_FORCE_HT);
	fsleep(CLOCK_SETTLE_US);

	err = bcm4360_poll32(bcm->core, D11_CLKCTL, D11_CLKCTL_HAVE_HT,
			     D11_CLKCTL_HAVE_HT, CLOCK_HT_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err, "no fast clock");

	return 0;
}

static int mac_pll_on(struct bcm4360 *bcm)
{
	int err;

	bcma_set32(bcm->core, D11_CLKCTL, D11_CLKCTL_PLL_REQ);
	fsleep(CLOCK_SETTLE_US);

	err = bcm4360_poll32(bcm->core, D11_CLKCTL, D11_CLKCTL_PLL_READY,
			     D11_CLKCTL_PLL_READY, CLOCK_PLL_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err,
				     "802.11 and PHY PLL do not start");

	return 0;
}

static void mac_pll_off(struct bcm4360 *bcm)
{
	bcma_mask32(bcm->core, D11_CLKCTL, ~D11_CLKCTL_PLL_REQ);
	bcma_read32(bcm->core, D11_CLKCTL);
}

/* Read the hardware radio switch. The core must be in reset before and after */
static int mac_check_radio_switch(struct bcm4360 *bcm)
{
	u32 val;
	int err;

	err = bcm4360_core_reset(bcm, D11_IOCTL_PHY_CLKEN);
	if (err)
		return err;

	bcma_write32(bcm->core, D11_MACCTL, MACCTL_IDLE);
	val = bcma_read32(bcm->core, D11_PHY_DEBUG);

	err = bcm4360_core_disable(bcm);
	if (err)
		return err;
	if (val == U32_MAX)
		return -ENODEV;

	return val & D11_PHY_DEBUG_RADIO_OFF ? -ERFKILL : 0;
}

/* Set the bandwidth to 20 MHz and take the PHY through its reset */
static void mac_reset_phy(struct bcm4360 *bcm)
{
	const u32 dac_mode = FIELD_PREP(D11_IOCTL_DAC_MODE,
					D11_IOCTL_DAC_MODE_AC);

	bcm4360_ioctl_update(bcm,
			     D11_IOCTL_PHY_BW | D11_IOCTL_PHY_RESET |
			     D11_IOCTL_PHY_CLKEN | BCMA_IOCTL_FGC,
			     FIELD_PREP(D11_IOCTL_PHY_BW,
					D11_IOCTL_PHY_BW_20) |
			     D11_IOCTL_PHY_RESET | D11_IOCTL_PHY_CLKEN |
			     BCMA_IOCTL_FGC);
	udelay(2);

	bcm4360_ioctl_update(bcm, D11_IOCTL_DAC_MODE, dac_mode);
	bcm4360_ioctl_update(bcm,
			     D11_IOCTL_PHY_RESET | D11_IOCTL_PHY_CLKEN |
			     BCMA_IOCTL_FGC, 0);
	udelay(1);
	bcm4360_ioctl_update(bcm, 0, D11_IOCTL_PHY_CLKEN);
	udelay(1);
}

/* First part of a reset: give the core a clock, but not yet to its PHY */
static int mac_reset_core(struct bcm4360 *bcm)
{
	u32 flags = D11_IOCTL_PHY_CLKEN;

	if (bcm->band == NL80211_BAND_2GHZ)
		flags |= D11_IOCTL_GMODE;

	return bcm4360_core_reset(bcm, flags);
}

/* Second part of a reset: reset the PHY and start all clocks */
static int mac_start_clocks(struct bcm4360 *bcm)
{
	int err;

	bcm4360_ioctl_update(bcm, D11_IOCTL_DAC_MODE,
			     FIELD_PREP(D11_IOCTL_DAC_MODE,
					D11_IOCTL_DAC_MODE_AC));
	bcm4360_ioctl_update(bcm, D11_IOCTL_PHY_CLKEN | BCMA_IOCTL_FGC, 0);
	bcm4360_ioctl_update(bcm, 0, D11_IOCTL_PHY_CLKEN);

	bcma_write32(bcm->core, D11_MACCTL, MACCTL_IDLE);
	mac_irq_disable(bcm);

	err = mac_force_fast_clock(bcm);
	if (err)
		return err;

	mac_reset_phy(bcm);

	return mac_pll_on(bcm);
}

/*
 * Reset the 802.11 core and its PHY. Afterwards the registers of both can be
 * used and the fast clock is on. After an error, only the wrapper of the core
 * may be used.
 */
static int mac_reset(struct bcm4360 *bcm)
{
	int err;

	err = mac_reset_core(bcm);
	if (err)
		return err;

	return mac_start_clocks(bcm);
}

static bool mac_test_shm(struct bcm4360 *bcm, u32 pattern)
{
	u32 val;

	bcm4360_shm_write(bcm, 0, lower_16_bits(pattern));
	bcm4360_shm_write(bcm, sizeof(u16), upper_16_bits(pattern));
	val = bcm4360_shm_read(bcm, 0);
	val |= (u32)bcm4360_shm_read(bcm, sizeof(u16)) << 16;

	return val == pattern;
}

/* Check that the core works and learn its capabilities */
static int mac_identify(struct bcm4360 *bcm)
{
	u16 low, high;
	bool ok;

	low = bcm4360_shm_read(bcm, 0);
	high = bcm4360_shm_read(bcm, sizeof(u16));
	ok = mac_test_shm(bcm, ACCESS_TEST_1) &&
	     mac_test_shm(bcm, ACCESS_TEST_2);
	bcm4360_shm_write(bcm, 0, low);
	bcm4360_shm_write(bcm, sizeof(u16), high);

	bcma_write32(bcm->core, D11_TSF_CFP_START, 0);

	if (!ok || (bcma_read32(bcm->core, D11_MACCTL) & ~D11_MACCTL_GMODE) !=
		   MACCTL_IDLE)
		return bcm4360_error(bcm, -EIO,
				     "register access to the 802.11 core fails");

	bcm->mac_caps = bcma_read32(bcm->core, D11_MAC_CAPS);

	return bcm4360_radio_identify(bcm);
}

static int mac_start_ucode(struct bcm4360 *bcm)
{
	int err;

	bcma_write32(bcm->core, D11_MACCTL, MACCTL_IDLE | D11_MACCTL_PSM_JMP0);
	bcm4360_ucode_write(bcm);

	bcma_write32(bcm->core, D11_IRQ_STATUS, U32_MAX);
	bcma_write32(bcm->core, D11_MACCTL,
		     MACCTL_IDLE | D11_MACCTL_INFRA | D11_MACCTL_PSM_RUN);

	/* The microcode suspends itself when it is ready */
	err = bcm4360_poll32(bcm->core, D11_IRQ_STATUS, D11_IRQ_MAC_SUSPENDED,
			     D11_IRQ_MAC_SUSPENDED, UCODE_START_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err, "the microcode does not start");

	bcm->ucode_rev = bcm4360_shm_read(bcm, D11_SHM_UCODE_REV);
	bcm->ucode_patch = bcm4360_shm_read(bcm, D11_SHM_UCODE_PATCH);

	return 0;
}

/* Hand the GPIO lines to the MAC that the board needs there */
static void mac_init_gpio(struct bcm4360 *bcm)
{
	u16 *hostf3 = &bcm->hostf[BCM4360_HOSTF3];
	u32 lines = 0;

	bcma_mask32(bcm->core, D11_MACCTL, ~D11_MACCTL_GPOUTSMSK);

	switch (bcm->board.antswitch) {
	case BCM4360_ANTSWITCH_GPIO:
		bcma_set16(bcm->core, D11_GPIO_ENABLE, GPIO_ANT_SWITCH);
		bcma_set16(bcm->core, D11_GPIO_OUT, GPIO_ANT_SWITCH);
		lines |= GPIO_ANT_SWITCH;
		*hostf3 &= ~D11_HOSTF3_ANT_SELECT1;
		*hostf3 |= D11_HOSTF3_ANT_SELECT0;
		break;
	case BCM4360_ANTSWITCH_2:
	case BCM4360_ANTSWITCH_3:
		*hostf3 |= D11_HOSTF3_ANT_SELECT0 | D11_HOSTF3_ANT_SELECT1;
		break;
	}

	if (bcm->board.boardflags & BCM4360_BFL_PA_GPIO9)
		lines |= GPIO_PA_CONTROL;

	bcma_chipco_gpio_control(bcm->cc, lines, lines);
}

static void txbm_init_fifo(struct bcm4360 *bcm, unsigned int fifo, u16 limit0,
			   u16 limit1, u16 def, u16 threshold)
{
	struct bcma_device *core = bcm->core;

	bcma_write16(core, D11_TXBM_LIMIT0, limit0);
	bcma_write16(core, D11_TXBM_LIMIT1, limit1);
	bcma_write16(core, D11_TXBM_FIFO_DEF, def);
	bcma_write16(core, D11_TXBM_THRESHOLD, threshold);
	bcma_write16(core, D11_TXBM_CONFIG, D11_TXBM_CONFIG_DEFAULT);
	bcma_write16(core, D11_TXBM_LATCH, fifo | D11_TXBM_LATCH_SET);
}

/* Divide the packet memory of the core between the FIFOs */
static int mac_init_txbm(struct bcm4360 *bcm)
{
	struct bcma_device *core = bcm->core;
	const unsigned int last_block = TXBM_TEMPLATE_BLOCKS - 1;
	unsigned int i, last, total;
	u16 val;
	int err;

	total = TXBM_BLOCKS_PER_QUAD *
		FIELD_GET(D11_MAC_CAPS_TXBM_QUADS, bcm->mac_caps);
	if (total <= TXBM_TEMPLATE_BLOCKS + TXBM_TX_LIMIT1)
		return bcm4360_error(bcm, -EIO, "packet memory is too small");

	bcma_write16(core, D11_TXBM_TOTAL, total);
	bcma_write16(core, D11_TXBM_CTL, D11_TXBM_CTL_INIT);
	err = bcm4360_poll16(core, D11_TXBM_CTL, D11_TXBM_CTL_BUSY, 0,
			     TXBM_TIMEOUT_US, &val);
	if (err)
		return bcm4360_error(bcm, err,
				     "transmit buffer manager does not start, control 0x%04x",
				     val);

	txbm_init_fifo(bcm, TXBM_FIFO_TEMPLATES, TXBM_TEMPLATE_BLOCKS,
		       TXBM_TEMPLATE_BLOCKS, TXBM_TEMPLATE_BLOCKS,
		       TXBM_TEMPLATE_THRESHOLD);
	for (i = 0; i < D11_NUM_TX_FIFOS; i++)
		txbm_init_fifo(bcm, i, total - TXBM_TEMPLATE_BLOCKS,
			       TXBM_TX_LIMIT1, TXBM_TX_FIFO_DEF,
			       TXBM_TX_THRESHOLD);

	/* Take the blocks for receive and templates out of the pool */
	for (i = 0; i <= last_block; i++) {
		last = min(i + 2, last_block);
		bcma_write16(core, D11_TXBM_ALLOC_FIRST, i);
		bcma_write16(core, D11_TXBM_ALLOC_LAST, last);
		bcma_write16(core, D11_TXBM_ALLOC_COUNT, last - i + 1);
		bcma_write16(core, D11_TXBM_ALLOC_CMD,
			     FIELD_PREP(D11_TXBM_ALLOC_FIFO,
					TXBM_FIFO_TEMPLATES) |
			     FIELD_PREP(D11_TXBM_ALLOC_BLOCK, i) |
			     D11_TXBM_ALLOC_START);
		err = bcm4360_poll16(core, D11_TXBM_ALLOC_CMD,
				     D11_TXBM_ALLOC_START, 0, TXBM_TIMEOUT_US,
				     &val);
		if (err)
			return bcm4360_error(bcm, err,
					     "cannot allocate transmit buffer block %u, command 0x%04x",
					     i, val);
	}

	return 0;
}

static void mac_write_initvals(struct bcm4360 *bcm,
			       const struct bcm4360_initvals *table)
{
	bcm4360_initvals_write(bcm, table);
	/* The table comes from a file and may have enabled interrupts */
	mac_irq_disable(bcm);
}

/*
 * Load the microcode and set up the MAC. On return the microcode runs, but it
 * is suspended and no interrupt is enabled.
 */
static int mac_init(struct bcm4360 *bcm)
{
	struct bcma_device *core = bcm->core;
	u32 preserved;
	int err;

	bcma_chipco_regctl_maskset(bcm->cc, 0, ~PMU_REGCTL0_MAC_OFF, 0);
	memset(bcm->hostf, 0, sizeof(bcm->hostf));
	bcm->hostf[BCM4360_HOSTF1] = D11_HOSTF1_EDCF;
	bcm4360_txguard_reset(bcm);

	err = mac_start_ucode(bcm);
	if (err)
		return err;

	mac_init_gpio(bcm);
	bcm4360_amt_clear(bcm);

	preserved = bcm4360_scr_read(bcm, D11_SCR_PRESERVED);
	mac_write_initvals(bcm, &bcm->fw.common);

	err = mac_init_txbm(bcm);
	if (err)
		return err;

	bcm4360_shm_write(bcm, D11_SHM_MAX_BURST_FRAMES, MAX_BURST_FRAMES);
	bcm4360_shm_write(bcm, D11_SHM_ANT_SWAP_THRESHOLD, ANT_SWAP_THRESHOLD);
	/* The microcode has cleared them, but a check relies on it */
	bcm4360_shm_write(bcm, D11_SHM_PHY_COMMAND, 0);
	bcm4360_shm_write(bcm, D11_SHM_PHY_REQUESTS, 0);

	/* One interrupt for each received frame */
	bcma_write32(core, D11_RX_IRQ_LAZY,
		     FIELD_PREP(D11_RX_IRQ_LAZY_FRAMES, 1));

	bcma_maskset32(core, D11_MACCTL, ~D11_MACCTL_AP,
		       D11_MACCTL_DISCPMQ | D11_MACCTL_INFRA);

	bcma_write32(core, D11_TSF_CFP_REP, CFP_REP);
	bcma_write32(core, D11_TSF_CFP_START, CFP_INTERVAL_US);
	bcma_write32(core, D11_IRQ_STATUS, D11_IRQ_TIMER1);
	bcma_write32(core, D11_DMA_RX_IRQ_MASK, D11_DMA_IRQ_RX_DONE);

	bcm4360_ioctl_update(bcm, 0, D11_IOCTL_MACPHYCLKEN);
	bcma_write16(core, D11_FAST_PWRUP_DELAY, FAST_PWRUP_DELAY_US);

	bcm4360_shm_write(bcm, D11_SHM_CORE_REV, core->id.rev);
	bcm4360_shm_write(bcm, D11_SHM_UCODE_STATE, D11_UCODE_STATE_SUSPENDED);
	bcm4360_shm_write(bcm, D11_SHM_MAC_CAPS_LOW,
			  lower_16_bits(bcm->mac_caps));
	bcm4360_shm_write(bcm, D11_SHM_MAC_CAPS_HIGH,
			  upper_16_bits(bcm->mac_caps));

	bcm4360_scr_write(bcm, D11_SCR_SHORT_RETRY_LIMIT, SHORT_RETRY_LIMIT);
	bcm4360_scr_write(bcm, D11_SCR_LONG_RETRY_LIMIT, LONG_RETRY_LIMIT);
	bcm4360_scr_write(bcm, D11_SCR_PRESERVED, preserved);
	bcm4360_shm_write(bcm, D11_SHM_SHORT_FALLBACK_LIMIT,
			  SHORT_FALLBACK_LIMIT);
	bcm4360_shm_write(bcm, D11_SHM_LONG_FALLBACK_LIMIT,
			  LONG_FALLBACK_LIMIT);

	bcma_mask16(core, D11_IFS_CTL, D11_IFS_CTL_KEEP);
	bcma_write16(core, D11_IFS_AIFSN, AIFSN_MIN);

	bcm4360_dma_tx_start(bcm);
	err = bcm4360_dma_rx_start(bcm);
	if (err)
		return err;

	bcma_set16(core, D11_PSM_CORECTL, D11_PSM_CORECTL_BIT7);

	bcma_write16(core, D11_TSF_CLK_FRAC_LOW,
		     lower_16_bits(bcm->tsf_clk_frac));
	bcma_write16(core, D11_TSF_CLK_FRAC_HIGH,
		     upper_16_bits(bcm->tsf_clk_frac));

	return 0;
}

/* Set up the MAC for the current band, up to the point where the PHY starts */
static void mac_init_band(struct bcm4360 *bcm)
{
	bcma_read16(bcm->core, D11_PHY_VERSION);
	bcm4360_hostf_write(bcm);

	mac_write_initvals(bcm, &bcm->fw.band);
}

/* Write how the FIFO of an access category gets the channel */
static void mac_write_edcf(struct bcm4360 *bcm, unsigned int ac)
{
	const unsigned int fifo = BCM4360_AC_FIFO(ac);
	u16 words[D11_EDCF_NUM_WORDS];
	unsigned int i;
	u16 status;

	status = bcm4360_shm_read(bcm, D11_SHM_EDCF(fifo, D11_EDCF_STATUS));
	bcm4360_tx_encode_edcf(&bcm->edcf[ac],
			       bcma_read16(bcm->core, D11_RANDOM), status,
			       words);
	for (i = 0; i < ARRAY_SIZE(words); i++)
		bcm4360_shm_write(bcm, D11_SHM_EDCF(fifo, i), words[i]);
}

/* The settings of the MAC that follow the initial values of the band */
static void mac_init_late(struct bcm4360 *bcm)
{
	struct bcma_device *core = bcm->core;
	unsigned int i;

	/* Without EDCF, the windows would be these for all FIFOs */
	bcm4360_scr_write(bcm, D11_SCR_CW_MIN, CW_MIN);
	bcm4360_scr_write(bcm, D11_SCR_CW_MAX, CW_MAX);
	bcma_set16(core, D11_IFS_CTL, D11_IFS_CTL_EDCF);
	for (i = 0; i < IEEE80211_NUM_ACS; i++) {
		mac_write_edcf(bcm, i);
		bcm4360_shm_write(bcm, D11_SHM_EDCF_RETRY(BCM4360_AC_FIFO(i)),
				  EDCF_RETRY_LIMITS);
	}

	if (bcm->band == NL80211_BAND_5GHZ) {
		bcma_write16(core, D11_IFS_SLOT, D11_IFS_SLOT_SHORT);
		bcm4360_shm_write(bcm, D11_SHM_SLOT_TIME, SLOT_TIME_SHORT_US);
		bcm4360_hostf_update(bcm, BCM4360_HOSTF5, 0, D11_HOSTF5_5GHZ);
	} else {
		bcma_write16(core, D11_IFS_SLOT, D11_IFS_SLOT_LONG);
		bcm4360_shm_write(bcm, D11_SHM_SLOT_TIME, SLOT_TIME_LONG_US);
		bcm4360_hostf_update(bcm, BCM4360_HOSTF5, D11_HOSTF5_5GHZ, 0);
	}

	bcm4360_shm_write(bcm, D11_SHM_PHY_TYPE, bcm->phy_type);
	bcm4360_shm_write(bcm, D11_SHM_PHY_REV, bcm->phy_rev);
	bcm4360_shm_write(bcm, D11_SHM_SYNTH_POWER_UP, SYNTH_POWER_UP_US);
	bcm4360_shm_write(bcm, D11_SHM_WORD_64, D11_SHM_WORD_64_VALUE);
	bcm4360_shm_write(bcm, D11_SHM_PROBE_RESP_TIME, PROBE_RESP_TIME_US);
}

/* The common initial values have defaults for these, hence not earlier */
static void mac_init_rx(struct bcm4360 *bcm)
{
	bcm4360_shm_write(bcm, D11_SHM_RX_MAX_LEN, BCM4360_RX_MAX_LEN);
	bcm4360_shm_write(bcm, D11_SHM_RX_AMPDU_LIMIT, RX_AMPDU_LIMIT);
	bcm4360_shm_write(bcm, D11_SHM_RX_AMPDU_WATCHDOG, RX_AMPDU_WATCHDOG);
}

/**
 * bcm4360_mac_tsf() - read the time of the MAC
 * @bcm: the device; the 802.11 core must be up
 *
 * Return: the TSF in us.
 */
u64 bcm4360_mac_tsf(struct bcm4360 *bcm)
{
	u32 low = bcma_read32(bcm->core, D11_TSF_LOW);

	return (u64)bcma_read32(bcm->core, D11_TSF_HIGH) << 32 | low;
}

/*
 * Stop the MAC after the current frame. It is always kept awake, so that
 * there is no need to wake it first. Also fails if the MAC has sent something,
 * or if the device waits for a restart: nothing is known about its state then,
 * so nobody but the restart may change anything.
 */
static int mac_suspend(struct bcm4360 *bcm)
{
	int err;

	/* The restart reports the reason */
	if (bcm4360_has_failed(bcm))
		return -EIO;
	if (!mac_is_alive(bcm))
		return bcm4360_error(bcm, -EIO, "the 802.11 core has stopped");

	bcma_mask32(bcm->core, D11_MACCTL, ~D11_MACCTL_ENABLED);
	bcma_read32(bcm->core, D11_MACCTL);

	err = bcm4360_poll32(bcm->core, D11_IRQ_STATUS, D11_IRQ_MAC_SUSPENDED,
			     D11_IRQ_MAC_SUSPENDED, MAC_SUSPEND_TIMEOUT_US);
	if (err)
		return bcm4360_error(bcm, err, "the MAC cannot be suspended");

	return bcm4360_rxonly_check_counters(bcm);
}

static int mac_check_state(struct bcm4360 *bcm, u32 want)
{
	u32 val = bcma_read32(bcm->core, D11_MACCTL);

	if ((val & (D11_MACCTL_ENABLED | D11_MACCTL_PSM_RUN |
		    D11_MACCTL_PSM_JMP0)) != want)
		return bcm4360_error(bcm, -EIO,
				     "unexpected state of the MAC, control 0x%08x",
				     val);

	return 0;
}

static int mac_enable(struct bcm4360 *bcm)
{
	u16 state;
	int err;

	err = mac_check_state(bcm, D11_MACCTL_PSM_RUN);
	if (err)
		return err;
	/* This may be new since the MAC was suspended */
	if (bcm4360_has_failed(bcm))
		return -EIO;
	/* First, because the other one clears what this one looks for */
	err = bcm4360_rxonly_check_mac(bcm);
	if (err)
		return err;
	err = bcm4360_txguard_enforce(bcm);
	if (err)
		return err;
	err = bcm4360_rxonly_enforce(bcm);
	if (err)
		return err;

	bcma_set32(bcm->core, D11_MACCTL, D11_MACCTL_ENABLED);
	bcma_write32(bcm->core, D11_IRQ_STATUS, D11_IRQ_MAC_SUSPENDED);
	bcma_read32(bcm->core, D11_IRQ_STATUS);

	err = read_poll_timeout(bcm4360_shm_read, state,
				state != D11_UCODE_STATE_SUSPENDED,
				MAC_ENABLE_POLL_US, MAC_ENABLE_TIMEOUT_US,
				false, bcm, D11_SHM_UCODE_STATE);
	if (err)
		return bcm4360_error(bcm, err, "the MAC does not start");

	err = mac_check_state(bcm, D11_MACCTL_ENABLED | D11_MACCTL_PSM_RUN);
	if (err)
		return err;
	if (bcma_read32(bcm->core, D11_IRQ_STATUS) & D11_IRQ_MAC_SUSPENDED)
		return bcm4360_error(bcm, -EIO, "the MAC has suspended itself");

	return 0;
}

/* The microcode tells from it on which channel a frame was received */
static int mac_write_chanspec(struct bcm4360 *bcm,
			      const struct cfg80211_chan_def *chandef)
{
	int spec = bcm4360_chan_encode(chandef);

	if (spec < 0)
		return bcm4360_error(bcm, spec, "the channel is not supported");
	bcm4360_shm_write(bcm, D11_SHM_CHANSPEC, spec);

	return 0;
}

/* Select the parts of the channel for carrier sense, after the PHY is tuned */
static int mac_write_subchannels(struct bcm4360 *bcm,
				 const struct cfg80211_chan_def *chandef)
{
	struct bcma_device *core = bcm->core;
	struct bcm4360_subchannels sub;
	int err;

	err = bcm4360_chan_subchannels(chandef, &sub);
	if (err)
		return bcm4360_error(bcm, err, "the channel is not supported");

	if (sub.other)
		bcma_write16(core, D11_CCA_SUBCHANNELS_OTHER, sub.other);
	bcma_write16(core, D11_CCA_SUBCHANNELS, sub.mask);
	bcm4360_shm_write(bcm, D11_SHM_CCA_SUBCHANNELS, sub.mask);

	bcm4360_phy_set(bcm, PHY_CCA_SUBCHANNELS, PHY_CCA_SUBCHANNELS_ALL);

	return 0;
}

/* Tune to @chandef, which is in the current band. The MAC is suspended. */
static int mac_tune(struct bcm4360 *bcm,
		    const struct cfg80211_chan_def *chandef)
{
	int err;

	err = bcm4360_txguard_leave_channel(bcm);
	if (err)
		return err;
	err = mac_write_chanspec(bcm, chandef);
	if (err)
		return err;
	err = bcm4360_phy_set_channel(bcm, chandef);
	if (err)
		return bcm4360_error(bcm, err, "cannot set the channel");
	err = bcm4360_txguard_set_channel(bcm, chandef);
	if (err)
		return err;

	return mac_write_subchannels(bcm, chandef);
}

/* Change the band. The MAC is suspended and the interrupts are disabled. */
static void mac_set_band(struct bcm4360 *bcm, enum nl80211_band band)
{
	bcm->band = band;
	/* The microcode looks at the flag when the MAC is enabled */
	if (band == NL80211_BAND_2GHZ)
		bcm4360_ioctl_update(bcm, 0, D11_IOCTL_GMODE);
	else
		bcm4360_ioctl_update(bcm, D11_IOCTL_GMODE, 0);

	mac_init_band(bcm);
	mac_init_late(bcm);
}

/**
 * bcm4360_mac_set_filter() - select the frames to receive
 * @bcm: the device, after bcm4360_start_rx()
 * @macctl: bits of %D11_MACCTL_RX_FILTER
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error the MAC stays suspended.
 */
int bcm4360_mac_set_filter(struct bcm4360 *bcm, u32 macctl)
{
	int err;

	err = mac_suspend(bcm);
	if (err)
		return err;
	bcma_maskset32(bcm->core, D11_MACCTL, ~D11_MACCTL_RX_FILTER, macctl);

	return mac_enable(bcm);
}

/**
 * bcm4360_mac_set_edcf() - change how an access category gets the channel
 * @bcm: the device, after bcm4360_start_rx()
 * @ac: the category, whose parameters in @bcm have changed
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error the MAC stays suspended.
 */
int bcm4360_mac_set_edcf(struct bcm4360 *bcm, unsigned int ac)
{
	int err;

	err = mac_suspend(bcm);
	if (err)
		return err;
	mac_write_edcf(bcm, ac);

	return mac_enable(bcm);
}

/**
 * bcm4360_mac_check_tx() - check the conditions for transmission again
 * @bcm: the device, after bcm4360_start_rx()
 * @chandef: the current channel
 *
 * To be called about once per second and after a change of a power limit.
 * Interrupts reception for a moment if necessary.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error the MAC stays suspended.
 */
int bcm4360_mac_check_tx(struct bcm4360 *bcm,
			 const struct cfg80211_chan_def *chandef)
{
	const bool limits = bcm4360_txguard_limits_changed(bcm, chandef);
	const bool temperature = bcm4360_txguard_temperature_due(bcm);
	const bool supply = bcm4360_txguard_check_supply(bcm);
	int err;

	if (!limits && !temperature && !supply)
		return 0;

	err = mac_suspend(bcm);
	if (err)
		return err;
	if (limits) {
		err = bcm4360_txguard_set_channel(bcm, chandef);
		if (err)
			return err;
	}
	if (temperature) {
		err = bcm4360_txguard_read_temperature(bcm);
		if (err)
			return err;
	}

	return mac_enable(bcm);
}

/**
 * bcm4360_mac_set_channel() - change the channel
 * @bcm: the device, after bcm4360_start_rx()
 * @chandef: the channel
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV. After an error the MAC stays suspended, and the interrupts may be
 * disabled.
 */
int bcm4360_mac_set_channel(struct bcm4360 *bcm,
			    const struct cfg80211_chan_def *chandef)
{
	enum nl80211_band band = chandef->chan->band;
	bool new_band = band != bcm->band;
	int err;

	err = mac_suspend(bcm);
	if (err)
		return err;
	set_bit(BCM4360_POLL_RX_RESET, &bcm->poll_requests);
	if (new_band) {
		/* After a fatal error, a restart is necessary anyway */
		if (!bcm4360_irq_disable(bcm))
			return -EIO;
		mac_set_band(bcm, band);
	}

	err = mac_tune(bcm, chandef);
	if (err)
		return err;
	err = mac_enable(bcm);
	if (err)
		return err;

	if (new_band)
		bcm4360_irq_enable(bcm);

	return 0;
}

/**
 * bcm4360_start_rx() - start the PHY and receive frames
 * @bcm: the device, after bcm4360_power_up()
 * @chandef: the channel, in the band that bcm4360_power_up() was called for
 * @filter: bits of %D11_MACCTL_RX_FILTER
 *
 * bcm4360_power_down() stops everything again, also after an error.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_start_rx(struct bcm4360 *bcm,
		     const struct cfg80211_chan_def *chandef, u32 filter)
{
	int err;

	err = mac_write_chanspec(bcm, chandef);
	if (err)
		return err;
	err = bcm4360_phy_init(bcm);
	if (err)
		return bcm4360_error(bcm, err, "cannot start the PHY");
	bcm->phy_up = true;

	err = mac_tune(bcm, chandef);
	if (err)
		return err;
	mac_init_late(bcm);
	mac_init_rx(bcm);
	bcma_maskset32(bcm->core, D11_MACCTL, ~D11_MACCTL_RX_FILTER, filter);
	err = mac_write_subchannels(bcm, chandef);
	if (err)
		return err;

	bcm4360_txguard_check_supply(bcm);
	err = bcm4360_txguard_read_temperature(bcm);
	if (err)
		return err;
	err = mac_enable(bcm);
	if (err)
		return err;
	bcma_write32(bcm->core, D11_MMIO_3DC, D11_MMIO_3DC_VALUE);
	bcm4360_irq_enable(bcm);

	return 0;
}

/* Stop the clock of the core. Does not use the registers of the core. */
static int mac_core_off(struct bcm4360 *bcm)
{
	int err;

	err = bcm4360_core_disable(bcm);
	if (err != -ENODEV)
		bcma_chipco_regctl_maskset(bcm->cc, 0, U32_MAX,
					   PMU_REGCTL0_MAC_OFF);

	return err;
}

/*
 * Last part of a power-down, also used after a failed power-up. At that point
 * no DMA engine has been started since the last reset, unless the core does not
 * work any more.
 */
static int mac_power_off(struct bcm4360 *bcm)
{
	bcm->mac_up = false;
	bcm->phy_up = false;
	/* Not done yet if the core does not work any more */
	bcm4360_phy_forget(bcm);
	if (!bcm4360_is_present(bcm))
		return -ENODEV;

	bcma_chipco_gpio_control(bcm->cc, U32_MAX, 0);

	return mac_core_off(bcm);
}

/*
 * Put the 802.11 core into reset, whatever state it is in.
 *
 * The system firmware may have used the core, for example to boot from the
 * network, and may have left it running. The clocks of the chip must not be
 * set up under a running core. Nothing else is known about its state, so only
 * its wrapper is used.
 */
static int mac_take_over(struct bcm4360 *bcm)
{
	int err;

	err = bcm4360_map_core(bcm, bcm->core);
	if (err)
		return err;

	/* If the next accesses hang the machine, this tells why */
	dev_info(bcm->dev,
		 "802.11 core found with I/O control 0x%08x, reset control 0x%08x\n",
		 bcma_aread32(bcm->core, BCMA_IOCTL),
		 bcma_aread32(bcm->core, BCMA_RESET_CTL));

	return bcm4360_core_disable(bcm);
}

/* Set up what the chip loses without power. The 802.11 core is in reset. */
static int mac_init_chip(struct bcm4360 *bcm)
{
	int err;

	err = bcm4360_chip_init(bcm);
	if (err)
		return err;
	err = bcm4360_pmu_init_resources(bcm);
	if (err)
		return err;
	err = bcm4360_pcie_init(bcm);
	if (err)
		return err;

	err = bcm4360_map_core(bcm, bcm->core);
	if (err)
		return err;
	bcm4360_pcie_init_once(bcm);

	return 0;
}

/* Reset the 802.11 core for the first time and find out what it is */
static int mac_probe_core(struct bcm4360 *bcm)
{
	int err;

	err = mac_reset_core(bcm);
	if (err)
		return err;

	err = bcm4360_phy_identify(bcm);
	if (err)
		return err;

	err = mac_start_clocks(bcm);
	if (err)
		return err;

	return mac_identify(bcm);
}

/**
 * bcm4360_attach() - set up the chip and find out what it is
 * @bcm: the device
 *
 * Reads the board data and identifies the PHY and the radio. Needed once.
 *
 * On return the 802.11 core is in reset, unless the device is gone or its
 * register window cannot be moved.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_attach(struct bcm4360 *bcm)
{
	int err, off;

	if (!bcm4360_is_present(bcm))
		return -ENODEV;

	err = mac_take_over(bcm);
	if (err)
		return err;

	err = bcm4360_board_read(bcm);
	if (err)
		return err;
	err = mac_init_chip(bcm);
	if (err)
		return err;

	err = mac_probe_core(bcm);
	off = mac_core_off(bcm);

	return err ?: off;
}

/**
 * bcm4360_resume() - set up the chip after it may have lost its power
 * @bcm: the device, after bcm4360_attach()
 *
 * On return the 802.11 core is in reset, unless the device is gone.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_resume(struct bcm4360 *bcm)
{
	int err;

	if (!bcm4360_is_present(bcm))
		return -ENODEV;

	err = mac_take_over(bcm);
	if (err)
		return err;

	return mac_init_chip(bcm);
}

/**
 * bcm4360_radio_is_off() - look at the radio switch while the core is off
 * @bcm: the device, whose 802.11 core must be in reset
 *
 * Return: true if the radio is disabled by the switch or cannot be used.
 */
bool bcm4360_radio_is_off(struct bcm4360 *bcm)
{
	return !bcm4360_is_present(bcm) || bcm4360_map_core(bcm, bcm->core) ||
	       mac_check_radio_switch(bcm);
}

/*
 * Stop a core that runs. Returns -ENODEV if it does not respond, which can
 * also mean that only the 802.11 core is broken, and -EIO if it is not in reset
 * afterwards, which has been reported.
 */
static int mac_shutdown(struct bcm4360 *bcm)
{
	int err, off;

	/* First, because mac_suspend() is refused until an error is handled */
	bcm4360_irq_disable(bcm);

	/* Without a working core, all that can be done is to turn it off */
	if (!mac_is_alive(bcm)) {
		err = -ENODEV;
		goto out;
	}

	/*
	 * The DMA engines must not run while the core is reset. They have a
	 * clock even if the fast clock does not start.
	 */
	mac_irq_disable(bcm);
	err = mac_force_fast_clock(bcm);
	if (err != -ENODEV &&
	    (bcma_read32(bcm->core, D11_MACCTL) & D11_MACCTL_ENABLED))
		err = mac_suspend(bcm);
	if (err != -ENODEV)
		bcm4360_txguard_shutdown(bcm);
	/* The PHY may have been in use without the MAC */
	if (err != -ENODEV)
		err = bcm4360_rxonly_check_counters(bcm);
	if (err != -ENODEV)
		err = bcm4360_dma_stop(bcm);
	if (err == -ENODEV)
		goto out;
	if (err)
		dev_warn(bcm->dev, "DMA was not stopped: %d\n", err);

	/* An engine that did not stop is stopped by the reset */
	err = mac_reset(bcm);
	if (!err) {
		if (bcm->phy_up)
			bcm4360_phy_exit(bcm);
		mac_pll_off(bcm);
	}

out:
	off = mac_power_off(bcm);
	/* If the core is not in reset, keep it from using freed memory */
	if (off)
		pci_clear_master(bcm->pdev);
	bcm4360_dma_rx_free(bcm);
	bcm4360_rx_reset(&bcm->rx);
	/* They are about the microcode that has just been stopped */
	bcm->tx_counters_valid = false;
	bcm->poll_requests = 0;

	if (err == -ENODEV || off == -ENODEV)
		return -ENODEV;

	/* After other errors, the core is in reset */
	return off == -EIO ? off : 0;
}

/**
 * bcm4360_power_up() - start the 802.11 core and its microcode
 * @bcm: the device, after bcm4360_attach() and with the firmware loaded
 * @band: band to set the core up for
 *
 * On success, the microcode runs and the MAC is set up, but suspended. The
 * fast clock is on and interrupts are disabled. After an error, the core is in
 * reset, unless the device is gone.
 *
 * Return: 0, -ERFKILL if the radio is disabled by a switch, or another
 * negative error code. Errors have been reported, except for -ERFKILL and
 * -ENODEV.
 */
int bcm4360_power_up(struct bcm4360 *bcm, enum nl80211_band band)
{
	int err, off;

	if (!bcm4360_is_present(bcm))
		return -ENODEV;
	bcm->band = band;

	err = bcm4360_pmu_init_resources(bcm);
	if (err)
		return err;
	err = bcm4360_pcie_init(bcm);
	if (err)
		return err;
	err = bcma_host_pci_irq_ctl(bcm->core->bus, bcm->core, true);
	if (err)
		return bcm4360_error(bcm, pcibios_err_to_errno(err),
				     "cannot route the interrupt");

	err = bcm4360_map_core(bcm, bcm->core);
	if (err)
		return err;

	err = mac_check_radio_switch(bcm);
	if (err)
		goto err_power_off;

	err = mac_reset(bcm);
	if (err)
		goto err_power_off;
	bcm->mac_up = true;

	/* Not before the reset, see mac_shutdown() */
	pci_set_master(bcm->pdev);

	err = mac_init(bcm);
	if (err)
		goto err_shutdown;
	err = bcm4360_rxonly_init_counters(bcm);
	if (err)
		goto err_shutdown;
	mac_init_band(bcm);

	if (!mac_is_alive(bcm)) {
		err = bcm4360_error(bcm, -EIO, "the 802.11 core has stopped");
		goto err_shutdown;
	}

	return 0;

err_shutdown:
	mac_shutdown(bcm);

	return bcm4360_is_present(bcm) ? err : -ENODEV;

err_power_off:
	off = mac_power_off(bcm);
	/* The state of the switch does not matter if the core has failed */
	if (err == -ERFKILL && off)
		err = off;

	return bcm4360_is_present(bcm) ? err : -ENODEV;
}

/**
 * bcm4360_power_down() - stop the 802.11 core
 * @bcm: the device
 *
 * On return reception has ended. On success the 802.11 core is in reset. Does
 * nothing if the core is not running.
 *
 * Return: 0, -ENODEV if the device is gone, or -EIO if only the 802.11 core
 * does not respond or does not go into reset, which has been reported.
 */
int bcm4360_power_down(struct bcm4360 *bcm)
{
	int err;

	if (!bcm->mac_up)
		return 0;

	err = mac_shutdown(bcm);
	if (err == -ENODEV)
		return bcm4360_error(bcm, -EIO,
				     "the 802.11 core does not respond");
	if (err)
		return err;

	return bcm4360_is_present(bcm) ? 0 : -ENODEV;
}
