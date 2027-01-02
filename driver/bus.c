// SPDX-License-Identifier: GPL-2.0-only
/*
 * Broadcom BCM4360 802.11ac wireless driver
 * Access to the cores on the backplane
 *
 * bcma finds the cores and provides the register access. Resetting a core is
 * done here: bcma_core_enable() does not wait for the reset to finish and
 * does not report a failure, but an access to a core that is still in reset
 * can hang the machine.
 */

#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/pci.h>
#include <linux/printk.h>
#include <linux/stdarg.h>

#include "bcm4360.h"

#define WINDOW_TRIES			10

#define POLL_INTERVAL_US		10

#define WRAPPER_TIMEOUT_US		300
#define WRAPPER_DISABLE_TIMEOUT_US	10300
#define WRAPPER_RELEASE_TRIES		9

/**
 * bcm4360_is_present() - check that the chip still answers
 * @bcm: the device
 *
 * The PCI configuration space alone does not tell: in a virtual machine, the
 * host answers in place of a card that has been passed through. The ID of the
 * chip comes from the card, and can be read whatever state the 802.11 core is
 * in.
 *
 * Return: true if the chip answers.
 */
bool bcm4360_is_present(struct bcm4360 *bcm)
{
	return pci_device_is_present(bcm->pdev) &&
	       bcma_cc_read32(bcm->cc, BCMA_CC_ID) != U32_MAX;
}

/**
 * bcm4360_error() - report an error, unless the reason is a lost device
 * @bcm: the device
 * @err: negative error code
 * @fmt: description of the error, a format string without a newline
 * @...: arguments for @fmt
 *
 * Any operation can fail in any way while the device disappears. That is
 * reported once, by the function that the kernel has called.
 *
 * Return: @err, or -ENODEV if the device is gone.
 */
int bcm4360_error(struct bcm4360 *bcm, int err, const char *fmt, ...)
{
	struct va_format vaf = { .fmt = fmt };
	va_list args;

	if (err == -ENODEV || !bcm4360_is_present(bcm))
		return -ENODEV;

	va_start(args, fmt);
	vaf.va = &args;
	dev_err(bcm->dev, "%pV: %d\n", &vaf, err);
	va_end(args);

	return err;
}

static int bcm4360_set_window(struct pci_dev *pdev, int reg, u32 addr)
{
	unsigned int i;
	u32 val;

	for (i = 0; i < WINDOW_TRIES; i++) {
		pci_write_config_dword(pdev, reg, addr);
		pci_read_config_dword(pdev, reg, &val);
		if (val == addr)
			return 0;
	}

	return -EIO;
}

/**
 * bcm4360_map_core() - let the register window show a core
 * @bcm: the device
 * @core: the 802.11 core or the PCIe core
 *
 * bcma moves the window when it is needed, but it does not check the result.
 * Call this function before the first access to @core after the window may
 * have moved.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_map_core(struct bcm4360 *bcm, struct bcma_device *core)
{
	struct bcma_bus *bus = core->bus;
	int err;

	/* After a failure the window can show parts of two cores */
	bus->mapped_core = NULL;

	err = bcm4360_set_window(bcm->pdev, BCMA_PCI_BAR0_WIN, core->addr);
	if (!err)
		err = bcm4360_set_window(bcm->pdev, BCMA_PCIE2_BAR0_WIN2,
					 core->wrap);
	if (err)
		return bcm4360_error(bcm, err, "cannot map a core");

	bus->mapped_core = core;

	return 0;
}

/**
 * bcm4360_poll32() - wait for a value in a 32 bit register
 * @core: core that the register belongs to
 * @reg: offset of the register
 * @mask: bits to compare
 * @want: value to wait for
 * @timeout_us: time limit
 *
 * Return: 0, -ETIMEDOUT, or -ENODEV if the device is gone.
 */
int bcm4360_poll32(struct bcma_device *core, u16 reg, u32 mask, u32 want,
		   u32 timeout_us)
{
	u32 val;
	int err;

	err = read_poll_timeout(bcma_read32, val,
				val == U32_MAX || (val & mask) == want,
				POLL_INTERVAL_US, timeout_us, false, core, reg);

	return val == U32_MAX ? -ENODEV : err;
}

/**
 * bcm4360_poll16() - wait for a value in a 16 bit register
 * @core: core that the register belongs to
 * @reg: offset of the register
 * @mask: bits to compare
 * @want: value to wait for
 * @timeout_us: time limit
 * @last: set to the value last read, also after a timeout
 *
 * Return: 0, -ETIMEDOUT, or -ENODEV if the device is gone.
 */
int bcm4360_poll16(struct bcma_device *core, u16 reg, u16 mask, u16 want,
		   u32 timeout_us, u16 *last)
{
	u16 val;
	int err;

	err = read_poll_timeout(bcma_read16, val,
				val == U16_MAX || (val & mask) == want,
				POLL_INTERVAL_US, timeout_us, false, core, reg);
	*last = val;

	return val == U16_MAX ? -ENODEV : err;
}

/* Wait until the wrapper of the 802.11 core has no reset operation pending */
static int bcm4360_wrapper_wait(struct bcm4360 *bcm, u32 timeout_us)
{
	u32 val;
	int err;

	err = read_poll_timeout(bcma_aread32, val, !val || val == U32_MAX,
				POLL_INTERVAL_US, timeout_us, false,
				bcm->core, BCMA_RESET_ST);

	return val == U32_MAX ? -ENODEV : err;
}

/* Returns the value that has been read back */
static u32 bcm4360_ioctl_write(struct bcm4360 *bcm, u32 val)
{
	bcma_awrite32(bcm->core, BCMA_IOCTL, val);

	return bcma_aread32(bcm->core, BCMA_IOCTL);
}

/**
 * bcm4360_ioctl_update() - change the I/O control of the 802.11 core
 * @bcm: the device
 * @clear: bits to clear
 * @set: bits to set afterwards
 */
void bcm4360_ioctl_update(struct bcm4360 *bcm, u32 clear, u32 set)
{
	u32 val = bcma_aread32(bcm->core, BCMA_IOCTL);

	bcm4360_ioctl_write(bcm, (val & ~clear) | set);
}

/* Put the 802.11 core into reset and turn its clock off */
static int bcm4360_wrapper_hold(struct bcm4360 *bcm)
{
	u32 val;

	bcma_awrite32(bcm->core, BCMA_RESET_CTL, BCMA_RESET_CTL_RESET);
	if (bcma_aread32(bcm->core, BCMA_RESET_CTL) == U32_MAX)
		return -ENODEV;
	udelay(1);

	if (bcm4360_ioctl_write(bcm, 0) == U32_MAX)
		return -ENODEV;
	usleep_range(10, 20);

	val = bcma_aread32(bcm->core, BCMA_RESET_CTL);
	if (val == U32_MAX)
		return -ENODEV;
	if (!(val & BCMA_RESET_CTL_RESET))
		return bcm4360_error(bcm, -EIO,
				     "the 802.11 core does not go into reset");

	return 0;
}

static int bcm4360_wrapper_reset(struct bcm4360 *bcm, u32 flags)
{
	struct bcma_device *core = bcm->core;
	unsigned int i;
	int err;

	err = bcm4360_wrapper_wait(bcm, WRAPPER_TIMEOUT_US);
	if (err)
		return err;

	bcma_awrite32(core, BCMA_RESET_CTL, BCMA_RESET_CTL_RESET);
	usleep_range(10, 20);
	err = bcm4360_wrapper_wait(bcm, WRAPPER_TIMEOUT_US);
	if (err)
		return err;

	bcm4360_ioctl_write(bcm, flags | BCMA_IOCTL_CLK | BCMA_IOCTL_FGC);
	err = bcm4360_wrapper_wait(bcm, WRAPPER_TIMEOUT_US);
	if (err)
		return err;

	for (i = 0; bcma_aread32(core, BCMA_RESET_CTL); i++) {
		if (i == WRAPPER_RELEASE_TRIES)
			return -ETIMEDOUT;

		err = bcm4360_wrapper_wait(bcm, WRAPPER_TIMEOUT_US);
		if (err)
			return err;
		bcma_awrite32(core, BCMA_RESET_CTL, 0);
		err = bcm4360_wrapper_wait(bcm, WRAPPER_TIMEOUT_US);
		if (err)
			return err;
	}

	bcm4360_ioctl_write(bcm, flags | BCMA_IOCTL_CLK);
	udelay(1);

	return 0;
}

/**
 * bcm4360_core_reset() - reset the 802.11 core and give it a clock
 * @bcm: the device
 * @flags: I/O control bits to set, in addition to the clock
 *
 * If the driver has started the core before, the caller must have disabled
 * its interrupts and stopped its DMA engines.
 *
 * If the function fails, the registers of the core must not be accessed.
 * Unless the device is gone or the error is -EIO, the core is then held in
 * reset without a clock.
 *
 * Return: 0 or a negative error code, which has been reported unless it is
 * -ENODEV.
 */
int bcm4360_core_reset(struct bcm4360 *bcm, u32 flags)
{
	int err = bcm4360_wrapper_reset(bcm, flags);

	if (!err)
		return 0;

	err = bcm4360_error(bcm, err, "cannot reset the 802.11 core");
	if (err == -ENODEV)
		return err;

	return bcm4360_wrapper_hold(bcm) ?: err;
}

/**
 * bcm4360_core_disable() - put the 802.11 core into reset
 * @bcm: the device
 *
 * If the driver has started the core before, the caller must have disabled
 * its interrupts and stopped its DMA engines. Afterwards the registers of the
 * core must not be accessed.
 *
 * Return: 0, or -ETIMEDOUT if the core was not idle, but is in reset now. -EIO
 * if it is not in reset. These errors have been reported. -ENODEV if the device
 * is gone, or if only the 802.11 core does not respond.
 */
int bcm4360_core_disable(struct bcm4360 *bcm)
{
	u32 val = bcma_aread32(bcm->core, BCMA_RESET_CTL);
	int err;

	if (val == U32_MAX)
		return -ENODEV;
	if (val & BCMA_RESET_CTL_RESET)
		return 0;

	err = bcm4360_wrapper_wait(bcm, WRAPPER_DISABLE_TIMEOUT_US);
	if (err) {
		err = bcm4360_error(bcm, err, "the 802.11 core is not idle");
		if (err == -ENODEV)
			return err;
	}

	return bcm4360_wrapper_hold(bcm) ?: err;
}
