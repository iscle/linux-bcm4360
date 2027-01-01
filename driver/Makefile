# SPDX-License-Identifier: GPL-2.0-only
obj-$(CONFIG_BCM4360) += bcm4360.o
bcm4360-y := main.o
bcm4360-y += board.o
bcm4360-y += bus.o
bcm4360-y += chip.o
bcm4360-y += dma.o
bcm4360-y += fw.o
bcm4360-y += mac.o
bcm4360-y += objmem.o
bcm4360-y += phy.o
bcm4360-y += phy_access.o
bcm4360-y += srom.o
bcm4360-y += tables_phy.o
bcm4360-y += tables_radio.o

obj-$(CONFIG_BCM4360_KUNIT_TEST) += bcm4360-tests.o
bcm4360-tests-y := tests.o
