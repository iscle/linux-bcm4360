.. SPDX-License-Identifier: GPL-2.0-only

=================================
Linux driver for Broadcom BCM4360
=================================

Work in progress on a mac80211 driver for the Broadcom BCM4360 802.11ac
chip (PCI ID 14e4:43a0), as fitted in the 2015 MacBook Air.

Status
======

There is no driver yet. The tree holds the design and the hardware
specifications that the driver will be written from. Nothing in the
specifications has been confirmed on hardware.

Layout
======

``DESIGN.md``
  Goals, sources, clean-room rules, code requirements and milestones.

``spec/``
  Hardware specifications, written in our own words from static analysis
  of a vendor driver. Only reviewed specifications are committed.

``spec/data/``
  Tables that belong to the specifications, as CSV.

Microcode
=========

The chip needs vendor microcode. It is not part of this tree and must not
be added to it.

License
=======

GPL-2.0-only, see ``COPYING``.
