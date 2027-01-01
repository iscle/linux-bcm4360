.. SPDX-License-Identifier: GPL-2.0-only

=================================
Linux driver for Broadcom BCM4360
=================================

Work in progress on a mac80211 driver for the Broadcom BCM4360 802.11ac
chip (PCI ID 14e4:43a0), as fitted in the 2015 MacBook Air.

Status
======

The driver has the code for milestone 1 of ``DESIGN.md``: it starts the chip,
reads the board data, runs the microcode and reports what it found. It does not
provide a network interface.

It has run on one card, a BCM4360 rev 3 with the subsystem ID 106b:0117, in a
virtual machine with PCI passthrough. Not tested on hardware are other boards,
use without a virtual machine, board data in the OTP of the chip, and a radio
that is disabled by a switch.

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
``CONFIG_BCMA_HOST_PCI``::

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
