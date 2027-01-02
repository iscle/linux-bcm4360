.. SPDX-License-Identifier: GPL-2.0-only

=================================
Linux driver for Broadcom BCM4360
=================================

Work in progress on a mac80211 driver for the Broadcom BCM4360 802.11ac
chip (PCI ID 14e4:43a0), as fitted in the 2015 MacBook Air.

Status
======

The code for milestone 1 of ``DESIGN.md`` starts the chip, reads the board data,
runs the microcode and reports what it found. It has run on one card, a BCM4360
rev 3 with the subsystem ID 106b:0117, in a virtual machine with PCI
passthrough. Not tested on hardware are other boards, use without a virtual
machine, board data in the OTP of the chip, and a radio that is disabled by a
switch.

For milestone 2, reception, the driver sets up the PHY and the radio, and
provides a network interface that can scan. On the same card, in a virtual
machine, a scan found all access points that a USB adapter for 2.4 GHz saw, and
more on 5 GHz. Monitor mode received frames in both bands. Not tested on the
card are frames of 40 and 80 MHz, the recovery from errors, and suspend. Errors
and suspend have been tested with a simulated card.

For milestone 3, transmission, the driver measures the temperature, watches the
line with which the computer asks for less power, and calculates and sets the
transmit power. On the same card, the temperature was plausible and all settings
were kept, but the power has not been measured, as nothing was sent. The debugfs
file ``transmit`` shows the results. If the chip has 98 degrees C or more for 13
seconds, or if its temperature cannot be read for that time, the driver stops
the card and closes the interface.

If all conditions for transmission are met, the driver turns the power
amplifiers and the loop that controls their power on for a moment, to see if
they work. At the moment this is never the case, because no channel is allowed.
On the same card, test builds that allowed one channel did this 15 times at 2437
MHz and 12 times at 5180 MHz. The detectors gave usable values without a signal,
and the card sent nothing. Not tested on the card are other channels, the
detectors with a signal, and the handling of errors, which has been tested with
a simulated card.

The driver only receives, it never transmits. Its transmit engines are
suspended and nothing is put into their rings. Scans are passive, and the
interface cannot connect to an access point. ``driver/rxonly.c`` describes how
this is made sure.

Most of the specifications have not been confirmed on hardware. They say which
values have been measured.

Layout
======

``DESIGN.md``
  Goals, sources, clean-room rules, code requirements and milestones.

``driver/``
  The kernel module, and KUnit tests in a second module.

``tools/``
  Extraction of the microcode from a vendor driver.

``spec/``
  Hardware specifications, written in our own words from static analysis
  of a vendor driver. Only reviewed specifications are committed.

``spec/data/``
  Tables that belong to the specifications, as CSV.

Building
========

The module builds against the headers of the installed kernel, which must have
``CONFIG_BCMA_HOST_PCI`` and ``CONFIG_MAC80211``::

  make -C /lib/modules/$(uname -r)/build M=$PWD/driver \
          CONFIG_BCM4360=m modules

Add ``CONFIG_BCM4360_KUNIT_TEST=m`` to build the unit tests too. They need a
kernel with ``CONFIG_KUNIT``, and no hardware.

Microcode
=========

The chip needs vendor microcode. It is not part of this tree and must not
be added to it. ``tools/bcm4360-fwcut.py`` extracts it from a vendor driver
file that you already have. The tool accepts only the version of the file that
it knows, and describes the format of its output::

  tools/bcm4360-fwcut.py -o core42.fw VENDOR_FILE

The driver looks for the result as ``bcm4360/core42.fw`` in the firmware
directory, usually ``/lib/firmware``.

Loading
=======

The module does not load by itself. It uses the ``bcma`` bus driver, and only
one driver can have the 802.11 core: ``b43`` claims the same core and must not
be loaded.

License
=======

GPL-2.0-only, see ``COPYING``.
