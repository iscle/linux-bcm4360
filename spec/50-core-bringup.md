# 50 - Chip and 802.11 core bring-up

Scope: PCI 14e4:43a0 rev 3, chip 0x4360 rev 3 package 0, subsystem 106b:0117, 802.11 core rev 42, PHY type 11 rev 1.
Cores: ChipCommon 43, 802.11 42, ARM CR4 2, PCIe Gen2 1, USB 2 device 17.
All register numbers are hexadecimal unless written as a count or a time. Numbers are authoritative. Names are those of b43/bcma where
they have one, otherwise our own descriptions.
Everything is read from the binary unless marked [likely] or [unknown]. "Mainline" statements come from the kernel source.
[both] = confirmed in a second, independent driver for the same hardware. [microcode] = read from the behaviour of the microcode for core rev 42, which is
identical in both drivers and has the version measured on the card (16.1).

Notation: `M 0x..` 802.11 core register (BAR0 + 0), `CC 0x..` ChipCommon register, `W 0x..` AXI wrapper register of the current core,
`PCIE 0x..` PCIe core register, `SHM 0x..` shared memory byte offset, `SCR n` scratch register n. `x[a:b]` is a bit field.
"Poll N us" means: read, if the condition is not met wait 10 us and read again, until N is used up.
"Flush" means: read the same register back.

DMA, frame headers, TX status, FIFO suspend/flush and the key tables are in `spec/60-data-path.md`; this file covers only what bring-up needs.

Data files: `50-srom-fields.csv`, `50-shm-map.csv`, `50-interrupts.csv`, `50-fifo-config.csv` (all in `spec/data/`).

## 1. Backplane and PCIe

### 1.1 PCI windows
Same as mainline bcma.

| BAR0 offset | Contents | Selected by |
|---|---|---|
| 0x0000 | registers of the current core | PCI config 0x80 = core base |
| 0x1000 | wrapper of the current core | PCI config 0x70 = wrapper base |
| 0x2000 | PCIe core | fixed |
| 0x3000 | ChipCommon | fixed |

Window writes are verified by reading the config register back, with up to 10 retries.

### 1.2 Wrapper registers
| Register | Meaning |
|---|---|
| W 0x408 | I/O control ("ioctrl") |
| W 0x500 | I/O status |
| W 0x800 | reset control, bit 0 = core held in reset |
| W 0x804 | reset status, 0 = no reset operation pending |

A core is up when ioctrl[1:0] = 1 and reset control bit 0 = 0.

802.11 core ioctrl bits:

| Bits | Meaning |
|---|---|
| 0x0001 | clock enable |
| 0x0002 | force gated clocks (FGC) |
| 0x0004 | PHY_CLKEN |
| 0x0008 | PHY_RESET |
| 0x0010 | MACPHYCLKEN: the MAC may switch the PHY clock |
| 0x00C0 | PHY bandwidth: 0x00 = 10 MHz, 0x40 = 20, 0x80 = 40, 0xC0 = 80 |
| 0x0300 | DAC mode: bit 9 clear, bit 8 set for the AC PHY |
| 0x2000 | GMODE: set in the 2.4 GHz band, clear in the 5 GHz band |

### 1.3 Core reset (any core)
"flags" are the wanted ioctrl bits, "extra" the bits wanted only while in reset (0 for the 802.11 core).
1. Poll W 0x804 = 0, 300 us.
2. W 0x800 = 1. Wait 10 us. Poll W 0x804 = 0, 300 us.
3. W 0x408 = flags | extra | 0x3. Flush. Poll W 0x804 = 0, 300 us.
4. Up to 9 tries while W 0x800 is not 0: poll W 0x804 = 0, write W 0x800 = 0, poll W 0x804 = 0.
5. W 0x408 = flags | 0x1. Flush. Wait 1 us.

### 1.4 Core disable
1. If W 0x800 bit 0 is already set, stop.
2. Poll W 0x804 = 0, 300 us; if it is still pending wait up to about 10 ms more.
3. W 0x800 = 1. Flush. Wait 1 us.
4. W 0x408 = final flags (0 for the 802.11 core). Flush. Wait 10 us.

### 1.5 Other cores
- ARM CR4: not needed for normal operation. Leave it in reset. Only code for a sleep-time offload firmware uses it.
  If it must be clocked (to size its memory), reset it with ioctrl bit 0x20 (CPU halt) held, and disable it again afterwards.
  Memory size: core register 0x04 holds two bank counts, [3:0] and [7:4]; for each bank write its index to 0x40 and read 0x44;
  bank size = (v[5:0] + 1) * 8 KiB.
- USB 2 device core: not touched by the code we read.

### 1.6 PCIe Gen2 core, revision 1
| Step | Detail | Mainline |
|---|---|---|
| indirect config access | address PCIE 0x120, data PCIE 0x124 | same |
| power management clock fix | read 16 bits at PCIE 0x868; if (v & 0xe) = 4, set indirect config 0x4E0 = 0x17 | mainline tests the word at 0x86C |
| clear forced clock | if PCIE 0x1E0 bit 0 is set, clear it | not done |
| SROM shadow check | PCIE 0x800, 16 bits: the top 4 bits must equal the PCIe core index; correct them if not | not done |
| PMU related | PCIE 0x1E0 bit 4 is set at the end of the PMU resource setup (section 2.3), chip rev < 4 only | not done |
| max read request size | 1024 bytes | same |
| wrapper of the 802.11 core | once at probe, before the first core reset: W 0x160 = 0x02848180, or 0x02838280 if Device Control 2 bit 10 (LTR enable) is set; then W 0x164 = 3. Flush each. Sets up the latency tolerance (LTR) messages of the PCIe link [both]; what the single bits mean is [unknown] | not done |
| OBFF off | once at probe, after the previous row: clear bits 14:13 of the PCIe Device Control 2 register (PCIe capability + 0x28) | not done |
| 0x1814 | bits 4:0 of indirect config 0x1814 are set only for PCIe core rev >= 2, so not here [both] | set for every revision |
| 0x184C | indirect config 0x184C = 2000000 / (ALP clock in kHz) only for two other chips, so not here [both] | written for core rev <= 13 |
| mailbox | indirect config 0x98 is never written [both] | written with 1 |
| LTR workaround, chip rev > 3 reset workaround | not applicable to PCIe core rev 1 / chip rev 3 | same |
| PCIE 0x000 bit 9 | one driver sets it at attach and at every power-up, whatever the chip rev; the other only for chip rev > 3. Mainline names it "no SPROM reload after a PCIe reset". Not needed for a first version | see mainline |

Device Control 2 is accessed through the normal PCI config space of the operating system, not through PCIE 0x120/0x124. The binary does not check whether
the write took effect, and we found no later use of the register for this chip, so it gives no answer for a write that does not reach the card (virtual
machine). In that case OBFF stays as the host has set it, and W 0x160 follows the LTR bit that the guest sees, not that of the card; the effect of either is
[unknown]. Our advice: no special handling. For the test, compare bits 10, 14 and 13 with the value that the host reads.

The rows 0x1814, 0x184C and mailbox are done by mainline bcma_core_pcie2_init() when bcma binds. The binary gives no reason for leaving them out and contains no step that
undoes them, so whether they harm this chip is [unknown]. They touch only the PCIe core, not the 802.11 core. Our advice: leave bcma as it is, and make the
first hardware test with bcma alone, before the 802.11 driver is loaded, so that a problem there is not taken for one in the driver.

Interrupt routing: PCI config 0x94 |= (1 << index of the 802.11 core) << 8. Same as bcma_host_pci_irq_ctl().

On driver detach the binary resets the whole chip. Only if PCI config 0x00 does not read 0xFFFFFFFF: write CC 0x80 (watchdog) = 4; wait 100 ms
without any access; then, for each of the config offsets 0x04, 0x4C, 0x58, 0x5C, 0x60, 0x64, 0xDC, 0x228, 0x248, 0x4E0, 0x4F4, read the value through the
indirect config access (PCIE 0x120/0x124) and write the same value back. Nothing is saved before the reset. It is not part of normal up/down.
The reset is not needed to make the chip usable again:
- The binary's own down and up cycle works without it.
- At probe the binary does not reset this chip revision either. It takes the chip as it finds it and goes through section 2.3 again.
- If the device no longer answers (config 0x00 reads 0xFFFFFFFF), the binary skips the reset as well. We found no recovery for that case.

Our advice: do not reset the chip while bcma stays bound. Finish the whole power-down of section 13 instead. What the binary never does is to probe again after
its own session without this reset, so that case is [not tested].

## 2. Clocks and PMU

### 2.1 Clock control and status, M 0x1E0
| Bits | Meaning |
|---|---|
| 0x00000002 | force the high-throughput (HT) clock |
| 0x00000010 | request the HT clock |
| 0x00000100 / 0x00000200 | request the 802.11 PLL / the PHY PLL |
| 0x00020000 | status: HT clock available |
| 0x01000000 / 0x02000000 | status: 802.11 PLL / PHY PLL ready |

- Fast clock on: M 0x1E0 |= 0x2, wait 64 us, poll bit 17 up to 15 ms.
- Dynamic clock: M 0x1E0 &= ~0x2.
- PLL on: read M 0x1E0. If both request bits 0x300 are already set, stop here, without polling. Otherwise set them. If both ready bits 0x03000000 were
  already set in the value read before the request, wait 64 us, because they may be stale [reason likely]. Then poll for both, up to 100 ms.
  Waiting 64 us in every case is also correct.
- PLL off: M 0x1E0 &= ~0x300. Flush.

A core reset clears M 0x1E0. The fast clock must be requested again after it.
M 0x1E0 belongs to the 802.11 core: it must not be touched before the core reset (1.3) has given the core a clock. Until then a fast clock
request is only remembered by the driver.

### 2.2 PMU registers in ChipCommon
| Register | Meaning |
|---|---|
| CC 0x600 | PMU control. Bit 9 is set for PMU rev >= 2 (as mainline), bit 10 = load the PLL controls |
| CC 0x60C | resource state |
| CC 0x610 | resources still pending |
| CC 0x618 / 0x61C | minimum / maximum resource mask |
| CC 0x620 / 0x624 / 0x628 | resource select / dependency mask / up-down timer |
| CC 0x650 / 0x654 | chip control index / data |
| CC 0x658 / 0x65C | regulator control index / data |
| CC 0x660 / 0x664 | PLL control index / data |
| CC 0x66C | crystal frequency measurement, started when the board data does not give a frequency. The result is not used for this chip: not needed |

Baseband PLL reference: 40 MHz crystal. PLL control 2 [6:4] = mode (0 = integer only, 3 = fractional), [31:7] = integer divider, all 25 bits, not masked;
PLL control 3 [23:0] = fraction. PLL output = 40 MHz * (integer + fraction / 2^24). In mode 0 the fraction is ignored.

The 40 MHz are a constant for this chip, in the programming (2.3 step 2) and in the formula. The crystal frequency of the board data (`xtal_khz`) is read but
changes nothing here. Chip status (CC 0x2C) bit 0 tells the ALP clock: 1 = 40 MHz, 0 = 20 MHz; mainline bcma reads it the same way.
Our advice: use 40 MHz always. Print a warning, not an error, if `xtal_khz` is given and is not 40000, or if chip status bit 0 is clear.

### 2.3 Chip setup, in order
Steps 1-3 run once at attach. Step 4 runs at attach and again each time the hardware is brought up from the down state.
1. CC 0x600 |= 0x200. CC 0x58 = 0 and CC 0x5C = 0 (GPIO pull-up and pull-down).
2. If ChipCommon clock status CC 0x1E0 bit 17 (HT available) is clear, program the PLL for 960.0098 MHz: PLL control 2 = 0x00000C31,
   PLL control 3 = 0x0000100E, then CC 0x600 |= 0x400. If the bit is set (normal case after firmware has used the chip), leave the PLL alone.
   Read the bit directly before the decision, after the core disable advised in section 4: that disable can take away the clock request which kept the bit
   set [likely]. Writing with the bit clear is the normal path of the binary for a chip that is not in use.
3. Read PLL control 2 and 3 back to learn the real PLL frequency. Section 8.4 needs it.
4. Resources:
   a. CC 0x620 = 6, CC 0x628 = 0x00200001.
   b. If chip status (CC 0x2C) bit 5 is clear and the chip rev is < 4: PLL control 6 = 0x09048562 and PLL control 14 = 0x09048562, then
      CC 0x600 |= 0x400. There is no other condition: not CC 0x1E0 bit 17, not the present value, not the state of the 802.11 core.
   c. Only if chip status bit 5 is clear: CC 0x61C |= 0x1FF, then CC 0x61C = 0x1FF exactly (higher bits are dropped). CC 0x618 is not written here.
   d. CC 0x61C |= 0x600, then CC 0x618 |= 0x600. After c the maximum mask is therefore 0x7FF.
   e. PCIE 0x1E0 |= 0x10.
   f. Poll CC 0x610 = 0, up to 15 ms. Then wait 2 ms.

Per-board overrides of resource timers and dependencies are possible through board variables; the board data of section 3 has no fields for them.
Mainline bcma does none of step 4 for this chip. The chip may work without it because the system firmware or the reset defaults
already cover it [unknown]; implement it.

Regulator control 0 bit 1 (CC 0x658 = 0, then read-modify-write of CC 0x65C):
- cleared at every MAC init: after the core reset, with the fast clock on and the interrupts off, before the first step of 8.1 (microcode load).
- set after the core disable: as the last step of the power-down (13), and at the end of the probe, which also leaves the core disabled.

### 2.4 Spur avoidance
No spur-avoidance PLL change is made for chip 0x4360. The PLL frequency stays fixed on all channels.

### 2.5 Apple board specifics
Subsystem vendor 106b, board types 0x112, 0x117, 0x134 and 0x13b. On power-down only:
1. PMU chip control 1: clear bit 23.
2. CC 0x28 (chip control): clear bit 3.

What sets them again:
- CC 0x28 bit 3 is set by the PHY init, on every power-up, when the front-end type of the board data needs it ("pin setup" in `10-phy-init.md`
  section 6.4). The bus and MAC code must not set it.
- PMU chip control 1 bit 23 is never set by either driver [both]; both only clear it, here. For the binary: every chip control write was checked, direct, indirect and from the PHY and radio code. After
  the first power-down it stays clear, and the next power-up runs with it clear.

What the driver should do: nothing for either bit in bring-up. Use read-modify-write for both registers so that the value left by reset or firmware
survives. The temperature read-out does not touch CC 0x28 on PHY revision 1. The power-down step is optional for a first version; its effect on the board is [unknown].

The subsystem vendor 106b also sets a minimum TX power of 1 (units as used by the power control topic) and turns on a SAR limit feature. **The SAR switch has no effect on this board** [both]: a value is taken from
the board data only for board types 0xd6, 0xef, 0xf5, 0x10f, 0x574 and 0x5c6, and 0x117 is not one of them. So no SAR limit for this computer is known from the board data or from either driver. A driver must
not assume that one is applied; keep to the board and regulatory limits (`40-txpower-cal.md` 6.5).
The board-flag corrections and PCIe SerDes writes that exist for other Apple boards do not apply to 0x117.

## 3. Board data (SROM / OTP)

### 3.1 Where it is
1. SROM present: ChipCommon capabilities bit 30 set and CC 0x190 bit 0 set. Otherwise the same image is in on-chip OTP.
2. SROM access: 16-bit reads at CC 0x800 + 2 * word for the first 512 words. For higher words write the byte address (2 * word) to CC 0x194,
   CC 0x190 = 0x80000000, poll bit 31 clear (at most 1000 reads; on a timeout the word counts as 0xFFFF), data = low 16 bits of CC 0x198.
   CC 0x28 is read before and written back unchanged after the access.
3. OTP access:
   a. The OTP needs PMU resource 8. If CC 0x60C bit 8 is already set, nothing is needed. Otherwise: save CC 0x618; write it with bit 8 and the
      bits of all resources that 8 depends on added (write the resource number to CC 0x620, read the mask from CC 0x624, repeat for each new one);
      poll CC 0x610 = 0 (15 ms); wait 1 ms; poll CC 0x60C bit 8 (15 ms); poll CC 0x10 bit 12 (3 ms); wait 1 ms. After reading, write the saved
      value back to CC 0x618, poll CC 0x610 = 0 and wait 1 ms.
   b. CC 0x10: bit 8 = hardware region programmed, bit 9 = software region programmed.
   c. CC 0x1C: bits [18:16] = OTP type (1 is the type handled here), bits [11:4] = first word of the hardware region, where the board
      image starts. The 4 words before it are a header. Bits [15:12] of header word 3 are ORed into bits [11:8] of CC 0x10, so "programmed" (b) can
      come from either place. If the hardware region is programmed, header word 0 >> 4 is the end of that region: an absolute OTP word number, exclusive, in
      the same count as the first word. So the region has (end - first word) words. 0 = not given, the region then ends with the OTP.
      Header word 1 >> 4 is the end of the software region in the same way.
   d. No SROM present: OTP word w is read, 16 bit, at CC 0x800 + 2 * w. The binary does not touch CC 0x190 for this.
   e. SROM present (CC 0x190 bit 0 set): the window shows the SROM, so a single OTP word is read bit by bit. This is needed for the OTP word in
      `10-phy-init.md` section 5, not for the board data. For bit i (0-15) of word w, with n = 16 * w + i: CC 0x14 = 0; CC 0xF4 = 0;
      CC 0x18 = 0x80000000 | (n / 32) << 8 | (n mod 32); poll CC 0x18 bit 31 clear. Bit 28 set = error, the word counts as 0xFFFF; bit 29 = the data bit.
   f. ChipCommon capabilities bits [21:19] = OTP size code. Sizes for OTP type 1 in 16-bit words: 0 = no OTP, 1 = 128, 2 = 192, 3 = 256, 4 = 320, 5 = 384,
      7 = 512; 6 is not defined. Other OTP types use other sizes.
   g. The binary reads the whole hardware region and then tries the CRC over each image size of 3.2. Our advice: do not read beyond the end of the region or
      of the OTP, and let signature and CRC decide, not the region size.

### 3.2 Format
| Image size (words) | Signature (word 0x40) | Revision byte offset | Revision |
|---|---|---|---|
| 64 | none | 0x7E | 1-3 |
| 220 | 0x5372 | 0x1B6 | 8-10 |
| 234 | 0x0634 | 0x1D2 | 11 |
| 512 | 0x8888 | 0x3FE | 12 |
| 1024 | 0x9999 | 0x7FE | 13 |

- CRC8 over the whole image including the last byte: initial value 0xFF, good residue 0x9F, same polynomial table as mainline bcma.
- First word 0xFFFF = not programmed.
- Accepted revisions are 1-5 and 8-12. An image of revision 13 is recognised and then rejected.
- Mainline bcma does not look for an OTP on chip 0x4360. If the data is there, the driver must read it itself.
- This board has revision 11, in the SROM [measured, 16.1]. The code must still check.
- Only revision 11 is described here. In the binary the front-end description, board flags 3 and the crystal frequency exist only from revision 11 on, so an
  older image lacks data that the PHY topics need. Our advice: for any other revision stop the probe with a message that names the revision. Do not use the
  revision 11 offsets for it. Revision 12 has its own layout in the binary, which can be added here if a board needs it.
- Mainline bcma reads images of 64, 220, 230 and 234 words but extracts only the old revision 8 style fields. Revision 11 extraction is new work.

### 3.3 Revision 11 fields
`50-srom-fields.csv` lists every field: name, group, word and byte offset, mask, shift, bits, encoding. Rules:
- `.lo` and `.hi` rows are two parts of one value. The `.hi` part is placed above the `.lo` part.
- No revision 11 field is marked signed in the binary. Where a value is used as signed, the topic that uses it says so.
- Encodings: `unsigned`; `signed` (two's complement in the given width); `mac` (high byte first); `chars` (two characters, high byte first, 0 = none);
  `duty` (high byte on time, low byte off time).
- `absent_if_all_ones`: the value means "not given" when all its bits are 1.
- Names are the ssb_sprom field names where that structure has one.

Per-chain block: word 0x6C + 0x14 * chain, chains 0-2. Revision 12 uses 0x100 + 0x48 * chain, revisions 8-10 use 0x60 + 0x10 * chain (4 chains).

| Words | Contents |
|---|---|
| 0x02, 0x03, 0x30, 0x41 | board type, subsystem vendor, device id, board revision |
| 0x42-0x47 | board flags 1, 2, 3 |
| 0x48-0x4A | MAC address |
| 0x4B, 0x4C | country code, regulatory revision |
| 0x4D-0x4F | LED behaviour, LED duty cycle |
| 0x50-0x54 | antennas, antenna gains, TX/RX chain masks, antenna switch |
| 0x55, 0x56 | front-end description, 2.4 GHz and 5 GHz |
| 0x57-0x5D | temperature sensor, crystal frequency |
| 0x5F-0x6B | TSSI floors, detector offsets, 5 GHz sub-band version |
| 0x6C-0xA7 | per chain: maximum power, PA parameters, RX gains |
| 0xA8-0xDA | power offsets per rate |
| 0xDD-0xE7 | SAR limits, noise levels, RX gain errors |

Some fields share words: the bandwidth-specific PA parameters reuse words of chains 1 and 2. **On PHY revision 1 (this card) they are never used:** both drivers take `pa_2g_cN` and `pa_5g_cN` for every chain, channel width and
rate, CCK included [both]. An earlier version said that `pa_bw_version` (word 0xC8 [15:12]) selects the set. That was wrong. The drivers only note whether it is 0 and report it [both]. The selector is `boardflags3` bit 7,
and only on PHY revisions 2, 3, 5, 6, 8, 14 and 15:

| PHY revision | `boardflags3` bit 7 set |
|---|---|
| 2, 5, 6 (one chain [likely]) | words of chains 1 and 2 hold the other sets of chain 0 |
| 3, 8, 14, 15 (two chains [likely]) | words of chain 2 and some single words hold the other sets of chains 0 and 1 |

On this card both are 0 [measured]: `pa_bw_version` = 0 and bit 7 clear. Our advice: require bit 7 = 0 and `pa_bw_version` = 0, and do not transmit otherwise. What a value other than 0 says about the words is [unknown].

Antenna gains: encoding and use in `40-txpower-cal.md` 6.1. `tempoffset`: conversion in `40-txpower-cal.md` 10.

LED behaviour byte: [6:0] = function, bit 7 = active low.

### 3.4 Board variable names
The PHY, radio, RX gain and TX power specs name board values by their variable names. This section says where each one comes from on a board with revision 11
data. Names that are not listed are CSV field names already (among them `boardflags`, `boardflags2`, `boardflags3`, `rawtempsense`, `tempoffset`,
`phycal_tempdelta` and the `fem_`, `pdet_`, `ofdm_`, `mcs_lr_`, `sub20in`, `sub40in` and `rx_phase_cal_` fields).
Notation: {n} or N = chain 0-2; X in `5gXpo` = sub-band letter l, m or h; [i] = element i of an array field. In the last column "=" means that the member of struct ssb_sprom has the same name as the field,
"-" that there is none.

| Variable in the specs | Field in `50-srom-fields.csv` | struct ssb_sprom |
|---|---|---|
| `boardtype` | `board_type` | = |
| `femctrl` | `fem_ctrl` | - |
| `epagain2g`, `epagain5g` | `fem_2g_extpa_gain`, `fem_5g_extpa_gain` | `fem.ghz2.extpa_gain`, `fem.ghz5.extpa_gain` |
| `pdgain2g`, `pdgain5g` | `fem_2g_pdet_gain`, `fem_5g_pdet_gain` | - |
| `tworangetssi2g`, `tworangetssi5g` (`tworangetssi` = both) | `fem_2g_tssi_two_range`, `fem_5g_tssi_two_range` | - |
| `subband5gver` | `subband5g_version` | - |
| `x14usi` | `x14_usi` | - |
| `rpcal2g` | `rx_phase_cal_2g` | - |
| `rpcal5gb0` to `rpcal5gb3` | `rx_phase_cal_5g_sub0` to `_sub3` | - |
| `rxgains2gelnagaina{n}` | `fem_rx_lna_gain_2g_cN` | - |
| `rxgains2gtrisoa{n}` | `fem_tr_isolation_2g_cN` | - |
| `rxgains2gtrelnabypa{n}` | `fem_lna_bypass_2g_cN` | - |
| `rxgains5g...`, `rxgains5gm...`, `rxgains5gh...` | the same three fields with `_5g_`, `_5gm_`, `_5gh_` | - |
| `elnagain`, `triso`, `trelnabyp` | short forms of the three kinds above | - |
| `rxgainerr2ga0` to `rxgainerr2ga2` | `rxgainerr2ga_cN` | `rxgainerr2ga[N]` |
| `rxgainerr5ga0` to `rxgainerr5ga2` | `rxgainerr5ga_cN[0]` to `[3]` | `rxgainerr5gla[N]`, `5gma`, `5gha`, `5gua` |
| `noiselvl2ga{n}` | `noiselvl2ga_cN` | `noiselvl2ga[N]` |
| `noiselvl5ga{n}` | `noiselvl5ga_cN[0]` to `[3]` | `noiselvl5gla[N]`, `5gma`, `5gha`, `5gua` |
| `maxpwr_2g_cN` | same | `core_pwr_info[N].maxpwr_2g` |
| `maxpwr_5g_cN` | same, `[0]` to `[3]` | `core_pwr_info[N].maxpwr_5gl`, `5g`, `5gh` (three sub-bands only) |
| `pa_2g_cN`, `pa_5g_cN` | same; `pa_5g_cN[3 * sub-band + i]` | `core_pwr_info[N].pa_2g` and others (three sub-bands only) |
| `cckbw202gpo`, `cckbw20ul2gpo` | same | = |
| `mcsbw202gpo`, `mcsbw402gpo` | same, `.lo` and `.hi` | = |
| `mcsbw205gXpo`, `mcsbw405gXpo` | same, `.lo` and `.hi` | = |
| `mcsbw805gXpo` | same, `.lo` and `.hi` | - |

Mainline bcma does not fill any of these members from revision 11 data. The member names only show where a value would go.

**Not in SROM revision 11.** The reference then uses the value in the last column. Do not look for these in the board data:

| Variable | Exists in | Value when missing |
|---|---|---|
| `extpagain2g`, `extpagain5g` | revisions 8-10 | 0. So on revision 11 a band has an internal PA only if `fem_2g_extpa_gain` / `fem_5g_extpa_gain` = 2 |
| `swctrlmap_2g` | revision 10 | all words 0 |
| `swctrlmapext_2g`, `swctrlmap_5g`, `swctrlmapext_5g` | no revision | all words 0 |
| `txswctrlmap_2g`, `txswctrlmap_5g` | no revision | 0 |
| `txswctrlmap_2g_mask` | no revision | 0x3FFF |
| `interference` | no revision | 7 for PHY revision 1. `10-phy-init.md` 7.3 recommends 0 for a first version |
| `cckdigfilttype` | no revision | 1 |
| `pwrdampingen` | no revision | 0 |
| `papdwar` | no revision | -1: shared memory 0x24 gets 0xFFFF, not 0 |
| `ed_thresh2g`, `ed_thresh5g` | no revision | 0 = use the default thresholds of `10-phy-init.md` 4.4 |
| `rxgaincal_rssical`, `rssi_cal_rev` | no revision | 0 |
| `boardflags4` | revision 12 | not used below revision 12; the two variables above take its place |
| `gain_cal_temp` | revision 12 | 0xFF = none |
| `temp_comp_tr_loss` | revision 12 | 0 |
| `rssi_cal_freq_grp_2g` | revision 12 | group 0 for every channel |
| `rssicorrnorm_c{n}` | revision 12 | 0 |
| `rssicorrnorm5g_c{n}` | no revision | 0 |
| `rssi_delta_2g_c{n}`, `rssi_delta_5g{s}_c{n}` | no revision | 0 |
| `rssi_delta_2gb0` to `b4`, `rssi_delta_5gl`, `5gml`, `5gmu`, `5gh` | revision 12 | 0 |
| `rstr_rxgaintempcoeff...`, with and without `_elnaoff` | revision 12 | 0 |
| `rssi_corr_pchan2g_...`, `rssi_corr_pchan5g_...` | no revision | no correction |
| TX power spec: PA gain code of the board (3.2), detector gain pairs for `boardflags3` bit 30 (4.5) | no revision | none given |
| `epacal2g`, `epacal5g` (PAPD with an external PA, TX power spec 9) | no revision | 0 |

On this PCIe card the reference takes board variables only from the SROM or OTP image. If that image is not valid it falls back to a variable list supplied by the system [likely].

Front-end control method B (`10-phy-init.md` 6.4, `boardflags3` bit 8) has no data source in revision 11: with all arrays missing, every entry of its table would be 0. If
the card sets that bit, report it and do not transmit [our advice].

## 4. Power-up order

At probe, once: board data (3); 2.3 steps 1-4; the rows of 1.6 down to the SROM shadow check, then the two "once at probe" rows; the first core reset with the
access check (5); identification of PHY and radio; core disable (1.4); regulator control 0 bit 1 set (2.3).

This is the order of the binary. It does not look at the 802.11 core before 2.3. If the firmware left the core running, the binary writes PLL control 6 and
14 (2.3 step 4b) while it runs. Whether that does harm is [unknown].

**Our advice, not in the binary [not tested]: disable the 802.11 core (1.4, final flags 0) before 2.3 step 1.** Before or after the board data makes no
difference. Reasons why this is safe with respect to 1.3 and 1.4:
- 1.4 uses only the wrapper, which may be accessed whether the core is up or in reset. If the core is already in reset it does nothing.
- It gives the state in which every later power-up starts: there too 2.3 step 4, with the PLL writes, runs with the core in reset and the core reset follows.
  1.3 does not need a running core; it asserts the reset itself in any case.
- A transfer of a core that the firmware left active can be cut off. The first reset of the binary has the same risk, and it waits less for W 0x804 (300 us;
  1.4 adds up to 10 ms).

What to observe:
- Check PCI config 0x00 first. If W 0x800 reads 0xFFFFFFFF the device does not answer; do not take that for "already in reset".
- Log W 0x408 and W 0x800 before the disable (16.2, item 11).
- If W 0x804 is still not 0 after the waits of 1.4, stop the probe; do not go on to the PLL. The binary would continue.
- Both windows must point to the 802.11 core during 1.4, and back to ChipCommon for 2.3 (1.1).
- No M access between this disable and the first core reset.

Each power-up starts with the core in reset:

1. Restore PCI config state after a power transition. PMU resources (2.3 step 4). Do not touch any M register yet: the 802.11 core is in reset.
   The fast clock request becomes effective in step 5.
2. PCIe steps of 1.6. Nothing to do for GPIO lines without coexistence (12.2).
3. Enable interrupt routing (1.6). Keep M 0x12C = 0.
4. Read the radio switch (12.1). If the radio is disabled, stop here and power down.
5. 802.11 core reset (section 5).
6. Select band and channel, prepare the PHY.
7. Clear regulator control 0 bit 1 (2.3). Core init (sections 6 and 8).
8. Band and PHY init (section 9).
9. Dynamic clock. Remaining settings (8.5 and 9.4). MAC enable (11.2). Interrupt mask on.

## 5. 802.11 core reset

1. Fast clock on, if the core is already running.
2. If the core is up, stop all TX DMA engines, then the RX engine.
3. Core reset (1.3) with flags = band flags | 0x4 (GMODE for 2.4 GHz; PHY_CLKEN).
   Then, the first time only, read M 0x3E0 (16 bit): PHY type = bits [11:8], PHY revision = bits [4:0]. Expected: 11 and 1.
4. PHY type 11 only: three separate ioctrl updates, each flushed: clear 0x200 and set 0x100; clear 0x6; set 0x4.
5. M 0x120 (MACCTL) = 0x04000400 (AWAKE, IHR_ENABLED).
6. Fast clock on again.
7. PHY bandwidth and clock: replace ioctrl bits 0xCE by bandwidth | 0x0E. Flush. Wait 2 us.
8. Release the PHY:
   a. ioctrl: clear 0x200, set 0x100.
   b. ioctrl: clear 0xE (FGC, PHY_CLKEN and PHY_RESET together). Flush. Wait 1 us.
   c. ioctrl: set 0x4. Flush. Wait 1 us.
9. PHY analog core on: nothing to do for the AC PHY (`10-phy-init.md` section 3).
10. 802.11 and PHY PLL on (2.1).
11. Dynamic clock, unless the caller wants the fast clock kept.

Steps 1 and 2 are for a core that this driver has started itself. **First reset after probe**, when the system firmware may have left the core running:
- The binary goes directly to step 3. Before it there is no M access at all: no interrupt mask write, no fast clock request, no DMA stop, no MAC suspend. The
  only preparation is the first step of 1.3, which waits until W 0x804 reads 0.
- No core reset needs a MAC suspend first. The binary suspends the MAC only in the normal power-down. It resets a running core without it after a fatal
  error and at system shutdown; in both cases the interrupts are off and the DMA engines are stopped by step 2.
- A core that is found up is a normal case: at system shutdown the binary itself leaves the core up, just reset and with interrupts off.
- A core that is up by the test of 1.2 has its clock, so steps 1 and 2 would be allowed by the rule of section 14. But the binary never does them on a core that
  another driver or the firmware has set up. Our advice: do what the binary does and start with step 3.
- With the core disable advised in section 4 the core is already in reset here. Nothing changes: start with step 3, and 1.3 runs in full.
- After this reset write M 0x12C = 0 before the interrupt handler may touch the core [our advice].

To put the PHY into reset: ioctrl clear 0x2000, set 0xA; wait 1 us; clear 0x2, set 0x8; wait 1 us.

Changing only the bandwidth (channel change) needs no reset: replace ioctrl bits 0xC0. See the radio/channel topic.

Access check, done once after the first reset:
1. SHM 0 (4 bytes, accessed as two 16-bit halves): write 0xAA5555AA, read back; write 0x55AAAA55, read back; restore.
2. M 0x18C = 0.
3. M 0x120 must read 0x04000400, ignoring bit 31. Bit 31 follows the GMODE flag of the ioctrl register [likely]; no driver ever writes it [both].
4. M 0x15C = MAC capabilities; keep the value for 8.1 and 8.2.

## 6. Microcode and initial values

### 6.1 Where they are
Vendor's Windows driver file, 10586840 bytes, sha256 `da11849970054773cdeffbf4de4bc396e41c1833b68c5e3addbf706711e08c62`.

| Object | File offset | Size in bytes | Notes |
|---|---|---|---|
| microcode, core rev 42 | 0x42AB20 | 65536 | only the first 48566 bytes are used, the rest is 0 |
| alternate microcode, core rev 42 | 0x536650 | 65536 | multi-channel variant, first 49550 bytes used. Not needed |
| common initial values, AC PHY | 0x3FB4D0 | 4992 | 623 records and the end record, registers 0x100-0xA40 |
| band initial values, AC PHY | 0x427F80 | 592 | 73 records and the end record, registers 0x160-0x700, one table for both bands |

sha256 of the microcode: `bc132a6bc9fd8fb8e41f3fb513808245c9916e214ab948279f746fe6d35473e0`.
Mainline b43 asks for ucode42, ac1initvals42 and ac1bsinitvals42, which correspond to rows 1, 3 and 4.
b43 firmware files are big-endian and have a header; this file holds little-endian data without a header.

### 6.2 Initial value record
8 bytes, little-endian: u16 register offset, u16 width in bytes (2 or 4), u32 value. Register 0xFFFF ends the table.
Write each value to the M register with the given width, in table order, without delays. The tables also write through the object memory registers
(M 0x160, 0x164), so nothing else may use them meanwhile.

### 6.3 Loading and starting
Done once per power-up of the core; a later re-init without power loss does not load the code again.
1. M 0x120 = 0x04000404 (AWAKE, IHR_ENABLED, PSM_JMP0).
2. M 0x160 = 0x03000000 (microcode memory, address 0, auto-increment on read and write). Flush.
3. Write the whole image as 32-bit little-endian words to M 0x164. No delay between words.
4. M 0x128 = 0xFFFFFFFF.
5. M 0x120 = 0x04020402 (AWAKE, INFRA, IHR_ENABLED, PSM_RUN).
6. Poll M 0x128 bit 0 (MAC_SUSPENDED), up to 1 s. Set means: the microcode has run its own init and suspended itself.
7. Microcode version: SHM 0x00 = revision, SHM 0x02 = patch level. Read them after step 6 or later.

SHM and scratch registers are not cleared by the host before loading. b43 clears both; this is harmless.
No PCM (cipher) image is loaded for core rev 42.

## 7. Internal memories

### 7.1 Access
M 0x160 = select << 16 | (byte offset >> 2) | flags. Flush. Then access M 0x164 (32 bit, or 16 bit for byte offset bit 1 clear)
or M 0x166 (16 bit, byte offset bit 1 set).

| Select | Memory | Offset unit |
|---|---|---|
| 0 | microcode | 32-bit word |
| 1 | shared memory (SHM) | byte offset >> 2 |
| 2 | scratch registers (SCR) | register number |
| 3 | internal hardware registers (IHR) | byte offset >> 2 |
| 4 | address match table (b43: RCMTA) | 32-bit word, two per entry |

Width for the scratch registers: both widths work. The common initial values write them with 32 bits at M 0x164, as brcmsmac does. The binary's code writes
SCR 3, 4, 6 and 7 with 16 bits at M 0x164, and copies SCR 9 as two 16-bit halves, M 0x164 (low) and M 0x166 (high).

Flags: 0x01000000 and 0x02000000 = auto-increment on write and on read.
Every select must be protected together with its data access by one lock.

### 7.2 Shared memory map
`50-shm-map.csv` lists every location the binary sets or reads, when, and its meaning. Pointers stored in SHM count 16-bit words: multiply by 2.

Scratch registers used by the host:

| SCR | Value |
|---|---|
| 3 | minimum contention window, 0xF |
| 4 | maximum contention window, 0x3FF |
| 6 | short retry limit, 7 |
| 7 | long retry limit, 6 |
| 9 | 32-bit value saved before and restored after the initial values (meaning [unknown]) |

### 7.3 EDCF parameters
SHM 0x240 + 0x20 * TX FIFO (0-3), 16-bit words, written as a block of 16 words:

| Word | Contents |
|---|---|
| 0 | TXOP limit in us (the 802.11 value * 32) |
| 1, 2 | CWmin, CWmax |
| 3 | current contention window = CWmin |
| 4 | AIFS number (1-15) |
| 5 | random backoff = M 0x65A (random generator) & current window |
| 6 | word 5 + word 4 |
| 7 | status: old value with 0x100 set |
| 8-15 | 0 |

Same layout as b43. The common initial values already hold usable defaults for all four FIFOs: TXOP 0, CWmin 31, CWmax 1023, AIFS number 2 for FIFO 0 and 1 for the others, backoff 0.

**EDCF needs three things together** [both]: this block, M 0x688 bit 2 (9.4), and **HOSTF1 bit 8 (0x100)**. An earlier version left out the host flag. Both drivers set the two bits under the same condition (WMM is used, the normal
case [likely]). Without the host flag the microcode still uses the block to choose between FIFOs, but takes the contention window from SCR 3 to 5, one for all FIFOs [microcode]. Whether it works correctly with only one of the two bits is [unknown].

With the host flag set, the retry limits also come from another place: SHM 0x300 + 2 * FIFO (0-3) instead of SCR 6, SCR 7, SHM 0x44 and SHM 0x46 [microcode]. Bits 0-3 short retry limit, 4-7 short fallback limit, 8-11 long retry
limit, 12-15 long fallback limit. The initial values set all four words to 7, 3, 6 and 2, and both drivers write them again after every init. They do not matter for frames without ACK.

**What both drivers write: 0x2637 to all four words**, so short 7, short fallback 3, long 6, long fallback 2, the same for every FIFO and access category [both]. The long limit 6 is set by the drivers themselves for core revision 40 and later, in place of their general default 4; the other
three are read from the initial values. Only an explicit retry setting by the user or the system changes them (short or long limit for all FIFOs).

### 7.4 Template RAM
M 0x130 = byte address, then M 0x134 = data, 32 bits at a time, auto-increment. Lengths are rounded up to 4 bytes.

| Template | Address on rev 42 | Older cores (mainline) | Length goes to |
|---|---|---|---|
| beacon 0 | 0x200 | 0x068 | SHM 0x18, then M 0x124 bit 0 |
| beacon 1 | 0x480 | 0x468 | SHM 0x1A, then M 0x124 bit 1 |
| probe response | 0x700 | 0x268 | SHM 0x4A |

Client mode needs none of them.

## 8. Core init, in order

State on entry: core just reset, fast clock on, interrupts off.

### 8.1 Sequence
1. Load and start the microcode (6.3). Before loading, prepare the Bluetooth coexistence mode; for "none": host flags 1 clear 0x10,
   host flags 2 clear 0x100, host flags 3 clear 0x2000.
2. GPIO setup (12.3).
3. Clear the address match table: for each of the 64 entries read both 32-bit words (select 4, byte offsets 0-0x1FF), then write both as 0. Core rev >= 40 only.
   The microcode is running but suspended at this point. Own MAC address and BSSID must therefore be written after every core init (11.4).
4. Save SCR 9.
5. Write the common initial values (6.2).
6. Buffer manager setup (8.2).
7. SHM 0x80 = 8. SHM 0x5C = 10.
8. M 0x100 = 0x01000000 (one RX interrupt per frame).
9. MACCTL: clear 0x00040000 (AP), set 0x40020000 (DISCPMQ, INFRA). All MACCTL bits: 11.7.
10. M 0x188 = 0x80000000. M 0x18C = 0x02000000. M 0x128 = 0x4000. M 0x24 = 0x10000 (DMA channel 0 interrupt mask: RX only).
11. ioctrl |= 0x10 (MACPHYCLKEN).
12. M 0x6A8 = 3000 (fast power-up delay in us).
13. SHM 0x16 = 42. SHM 0x40 = 3. SHM 0xC0 = low half and SHM 0xC2 = high half of M 0x15C.
14. SCR 6 = 7, SCR 7 = 6 [both; an earlier version said 4, the default of older cores]. Restore SCR 9. SHM 0x44 = 3, SHM 0x46 = 2.
15. M 0x688 &= 0x0FFF. M 0x69C = 1.
16. Initialise the TX DMA engines, then the RX engine, then post RX buffers (DMA topic).
17. Bluetooth coexistence parameters: read the block pointer from SHM 0x92. Nothing is needed without coexistence [likely].
18. M 0x4F0 |= 0x80 (16-bit register, read-modify-write; purpose [unknown]). This is the last step of the core init, before 8.4 and the band init. The
    initial value tables do not contain this register.
19. After the band init: the receive settings of 8.5.

DMA registers and rings: `60-data-path.md` section 1.

### 8.2 Transmit buffer manager, M 0x520-0x550 (new on core rev >= 40)
The TX FIFO size scheme of older cores (M 0x520/0x52C/0x540 commands and SHM 0x98-0x9E) is not used. The TX and RX FIFOs share one packet memory of 512-byte blocks.
All registers here are 16 bits wide and must be accessed with 16 bits. Each write is ordered before the next; nothing is read back between them and there is no delay except in the polls.
1. total = 4 * M 0x15C[11:3] blocks (32-bit read, done again at this point). M 0x542 = total.
2. M 0x540 = 5. Poll M 0x540 until bit 0 is clear; the other bits do not count.
3. For each row of `50-fifo-config.csv`, in that order, write M 0x54A, M 0x54C, M 0x520, M 0x54E, then M 0x550 = 0x740C, then M 0x548 = fifo | 0x10.
   `total-0x2a` means the value of step 1 minus 42. M 0x54A is the maximum and M 0x54C the minimum number of blocks [likely].
4. Allocate the first 42 (0x2A) blocks for RX and templates. For i = 0 to 0x29: M 0x534 = i; M 0x536 = e, with e = min(i + 2, 0x29); M 0x532 = e - i + 1;
   M 0x530 = (i << 4) | 0x8007; poll M 0x530 until bit 15 is clear; the other bits do not count.
   Fields of M 0x530: bit 15 = start, cleared when the command is done [measured; the second driver also takes bit 15 still set after the wait as the sign of a failed command]; bits 11:4 = block and bits 2:0 = FIFO 7 [likely].

Both polls: the first read follows the write at once, then up to 20 more reads, each after a delay of 10 us (200 us in all).

The row values, for reference (16-bit writes):

| FIFO | M 0x54A | M 0x54C | M 0x520 | M 0x54E | M 0x550 | M 0x548 |
|---|---|---|---|---|---|---|
| 7, first | 0x2A | 0x2A | 0x2A | 0x262A | 0x740C | 0x17 |
| 0-5, in order | total - 0x2A | 0x20 | 0x0B | 0x1216 | 0x740C | 0x10 + FIFO |

M 0x54E = ((2 * t - 4) << 8) | (2 * t) for FIFOs 0-5 with t = M 0x520 value 0x0B; for FIFO 7 it is ((0x2A - 4) << 8) | 0x2A.
These agree with `60-data-path.md` section 2.2. The values 1 and 0x0202 belong to core revs 48 and 49.
None of these registers is written by the initial value tables.

**State at this point.** The binary needs nothing that is not already part of 8.1:
- The microcode has been started and has suspended itself (6.3): M 0x120 = 0x04020402. So PSM_RUN is set and the MAC is suspended; the PSM is not stopped.
- The fast clock is held, the 802.11 and PHY PLL are on (5 step 10), PHY_CLKEN is set. MACPHYCLKEN is still clear; it follows in 8.1 step 11.
- The common initial values were written just before. They contain no register of this section, and no other code enables or resets the buffer manager. M 0x540 = 5 is the
  only candidate for a reset or an enable [likely].
- The microcode image contains no access to M 0x530-0x536, 0x540 or 0x542 [likely; its instruction format is inferred], so it can neither complete nor block the two polls. It does use M 0x548, as a command register with the
  FIFO number in the low bits. Step 3 therefore needs the microcode suspended [our conclusion].

**End of a command in step 4.** The binary waits until all of M 0x530 is 0 and ignores the timeout: no message, no retry, no abort. On this core that wait
never succeeds. Measured after the command for block 0: 0x0007, so the start bit is clear and the FIFO number stays. With the condition of the binary all 42 commands
run into the timeout, which costs about 10 ms and does no harm. Step 2 does not time out.

Our advice: wait for bit 15 only. A timeout of either poll is then a real failure. Stop the bring-up, because blocks that were not allocated would leave the
templates without memory.
The binary does not check the total, so it gives no minimum. Our advice: stop if the total is not larger than 42 + 32 blocks, because then the maximum of FIFOs 0-5
would be below their minimum.
The RX engine FIFO pointer registers M 0x406, 0x42C, 0x42E, 0x43A and 0x43C are written on other revisions but not on rev 42.

### 8.3 Transmit prefix, M 0xA00
16-bit register. Bit 0 clear = every transmit buffer starts with a 4-byte prefix before the header (format: `60-data-path.md` section 3.1).
1. The common initial values already write M 0xA00 = 0 (and M 0xA40 = 1).
2. At the end of the power-up, after the MAC init, read M 0xA00. If bit 0 is set, write it back with bit 0 cleared.

The driver must build its frames to match this bit. Not present in b43.

### 8.4 TSF clock
M 0x62E = low 16 bits and M 0x630 = high 16 bits of round(2^26 / (PLL MHz / 6)). For 960.0098 MHz: 0x66662.
The value does not depend on the channel or the bandwidth for this chip. Written after core init, before the band init.

### 8.5 Receive settings in SHM, after every core init
16-bit words. They are written after the band init (9.1) and before the MAC is enabled.
The common initial values (8.1 step 5) put defaults into all three, so they must be written again after every core init, including a re-init.

| SHM | Value | Meaning |
|---|---|---|
| 0x20 | 1920 (0x780) | largest receive length, without the 40-byte header; the microcode drops longer frames. Must be at most the real buffer size - 40: for 1920 post buffers of at least 1960 bytes (`60-data-path.md` section 1.6) |
| 0xBA | 0xFFFF | longest receive A-MPDU; 0x8000 if the driver advertises less than 64 KB |
| 0x3C | 4 | microcode watchdog limit for it; 3 together with 0x8000 |

0x20 is always needed. 0xBA and 0x3C are written only when HT is enabled; "64 KB" means that the low two bits of the advertised length exponent are 3,
the default. Mainline brcmsmac has the same three locations, with 10 and 5 for 0x3C. b43 calls 0x3C the default IV location; that is not its use here.
Details: `60-data-path.md` sections 1.6 and 4.2.

## 9. Band and PHY init after the core init

### 9.1 Sequence
1. Read M 0x3E0 (16 bit), ignore the value.
2. Write host flags 1-5 to SHM 0x5E, 0x60, 0x62, 0x78, 0xD4.
3. Write the band initial values (6.2).
4. PHY init (PHY topic). Before it SHM 0xA0 must hold the channel specification (9.6). Left out when only the band changes (9.7).
5. SCR 3 = 0xF, SCR 4 = 0x3FF.
6. Slot time: short (always in 5 GHz): M 0x684 = 0x207, SHM 0x10 = 9. Long: M 0x684 = 0x212, SHM 0x10 = 20.
7. SHM 0x52 = 11 (PHY type). SHM 0x50 = 1 (PHY revision).
8. Response PHY control words (9.2).
9. SHM 0x94 = 576 (synthesizer power-up in us).
10. Host flags 5 bit 3: set in the 5 GHz band, clear in the 2.4 GHz band.
11. Enable the GPIO outputs the MAC drives for coexistence, if any (12.3). None on a board without it.
12. SHM 0x64 = 0x480 (power-saving value for the external LNA [likely]).

### 9.2 Response rate blocks
Two kinds of table: a *direct* map (rate -> rate block) and a *basic-rate* map (received rate -> rate block of the response).

| SHM | Table | Index |
|---|---|---|
| 0x1C0 | direct, OFDM | low 4 bits of the PLCP rate code (6M 0xB, 9M 0xF, 12M 0xA, 18M 0xE, 24M 0x9, 36M 0xD, 48M 0x8, 54M 0xC) |
| 0x1E0 | basic-rate, OFDM | the same |
| 0x200 | direct, CCK | low 4 bits of the PLCP rate byte (1M 0xA, 2M 0x4, 5.5M 0x7, 11M 0xE) |
| 0x220 | basic-rate, CCK | the same |

Entries are 16-bit words at table + 2 * index, each a pointer in 16-bit words.
The initial values fill 0x1E0 and 0x220 with a copy of 0x1C0 and 0x200: every frame would be answered at its own rate [microcode tables].

**What the driver writes** when the basic rates change (association, disassociation, band change), for each rate R of the band [both; the OFDM case of step 2 was read in one driver]:
1. B = the highest basic rate of the BSS that is not above R and of the same kind (CCK or OFDM).
2. If there is none: for CCK, R itself; for OFDM the mandatory rate not above R: 6 for 6 and 9, 12 for 12 and 18, 24 for the rest.
3. basic-rate map[index of R] = direct map[index of B]. The direct maps are never changed.

After a disassociation the same is done without basic rates, so step 2 applies to all.

**HT and VHT frames need nothing extra.** The microcode takes the response to MCS 0 to 7 (any stream count; VHT MCS 8 and 9 count as 7) from the entries
of 6, 12, 18, 24, 36, 48, 54 and 54 Mbit/s in the OFDM basic-rate map [microcode]. HOSTF2 bit 12 would change that; leave it clear.
The same map gives the duration field (`60-data-path.md` 3.7).

A wrong map does not stop the link, but a response at a rate that is not basic can be too fast for the other side [our assessment].

**The PHY control word of the rate blocks.** For each of the 8 OFDM rates: pointer p = SHM (0x1C0 + 2 * low 4 bits of the PLCP rate code), rate block at 2 * p, and the word at 2 * p + 0x12 is a PHY control word.
The binary reads and writes it back; for the AC PHY the value is not changed. So no action is needed for this word; the basic-rate maps above do need one.

### 9.3 Host flags
Same words as b43 (HOSTF1-5). Bits seen here: HOSTF1 0x1 (receive antenna diversity, see below), 0x10 (coexistence), 0x100 (EDCF, 7.3), 0x400 (see below); HOSTF2 0x100 (coexistence); HOSTF3 0x1 and 0x2 (antenna selection),
0x8 and 0x2000 (coexistence); HOSTF5 0x1 (see below), 0x8 (5 GHz), 0x10 (alternate microcode only).

- HOSTF5 0x1 is set on all bands for chip 0x4360 with subsystem vendor 106b, as part of the coexistence set-up. [both] The microcode of this core never tests the bit [microcode], so it has no effect; setting it is optional.
- HOSTF1 0x1 is set only when receive antenna diversity is selected, and on the AC PHY only if the board allows it. Leave it clear.
- HOSTF1 0x400 lets the microcode acknowledge certain **group-addressed** frames without a match of the receiver address [microcode]. Leave it clear; see 11.8.

### 9.4 Remaining settings before the MAC is enabled
1. Key table address = 2 * SHM 0x56.
2. Own MAC address and BSSID (11.4). Copy of the own MAC address at SHM 0x78C, 0x78E, 0x790 (low byte first).
3. SHM 0x74 = probe response time limit. b43 writes 1 so that the microcode never answers by itself.
4. M 0x688 |= 0x4 and HOSTF1 |= 0x100 when WMM is used. EDCF parameters and retry limits (7.3).
5. Microcode version (6.3 step 7).
6. MAC enable (11.2).
7. M 0x3DC = 10000000 (decimal) [both]. Mainline brcmsmac calls it the "RF disable delay timer" and writes the same value. Its unit is [unknown]. It belongs to the radio switch, not to the sending of a frame [likely]. Write it as the drivers do.
8. M 0x12C = interrupt mask.

Before step 6 also write, after **every** core init [both]:
- the four transmit chain words SHM 0x5D4 to 0x5DA (`60-data-path.md` 3.4.1). The initial values hold masks for three chains;
- the duty cycle words SHM 0xA4, 0xB4 and 0xD6 (`40-txpower-cal.md` 10.1).

Neither matters while the driver only receives, because nothing is sent.

### 9.5 Sub-channel selection for carrier sense, per bandwidth
These registers select 20 MHz sub-channels, for the clear-channel assessment [likely, from their use]. **They have nothing to do with the number of receive
chains**; an earlier version of this section said so and was wrong. The values are the same on boards with two and with three chains [both].
The host writes the same value to M 0x6C6 and SHM 0x5A. M 0x6C8 is written only for 40 and 80 MHz.

| Bandwidth | M 0x6C8 | M 0x6C6 and SHM 0x5A |
|---|---|---|
| 20 MHz | not written | 0xF0F |
| 40 MHz, control channel in the lower half | 0x2 | 0x303 |
| 40 MHz, upper half | 0x1 | 0x303 |
| 80 MHz, control channel in the lower 40 MHz | 0xC | 0xF0F |
| 80 MHz, upper 40 MHz | 0x3 | 0xF0F |

Then set PHY register 0x42 bit 15 (part of the dynamic bandwidth signalling [likely]).

- With these values a frame waits until all 20 MHz parts of the channel are free [likely]; the host has nothing to do for a busy secondary channel (`60-data-path.md` 3.4.3).
- Always write these values. Both drivers have a reduced form (only the low 4 bits, PHY 0x42 bit 15 clear), but it is reached only through a diagnostic setting.
  A third form exists for HOSTF1 bit 0: M 0x6C6 and SHM 0x5A are then XORed with the M 0x6C8 value. That bit stays clear here (9.3).
- M 0x6C8 selects the sub-channels of the half that does not hold the control channel.
- Low byte = sub-channel mask. The second byte is a second mask that is switched off while this station transmits: the microcode writes SHM 0x5A & 0xF to
  M 0x6C6 when it starts a transmission or a response, and SHM 0x5A back afterwards [microcode]. What it measures is [unknown]. SHM 0x5A must therefore always be
  written together with M 0x6C6.
- When [both]: in every channel change, after the PHY part is finished and while the MAC is still suspended; and once more at the end of the bring-up.

### 9.6 Channel specification in SHM 0xA0
SHM 0xA0 (16 bit) = the full channel specification of the current channel, in the encoding of `20-radio-2069.md` section 5.1: centre channel, position of the
primary 20 MHz channel, bandwidth, band [both]. This is not the b43 encoding (channel number plus flags 0x100 and 0x200), which applies to older cores only.

- When: as the **first** step of every channel change, before any PHY or radio write, and again at the start of the PHY init. The MAC is suspended.
- Who uses it [microcode]: the microcode copies it into offset 0x16 of the receive header when a reception starts, so a frame carries the channel
  it was received on. When the MAC is enabled it reads the bandwidth and the position of the primary channel from it, so the word must be right **before** each enable.
  Transmit headers are compared with it as well: a frame made for another channel is suppressed.
- If it is not written, it is 0: the common initial values (8.1 step 5) write 0 there at every core init. The receive header then has no valid channel, and the
  microcode works with a bandwidth code that does not exist.

### 9.7 Changing the band at run time
No core reset, no microcode load, no core init and **no PHY init** [both]. The whole change is made with the MAC suspended and the interrupts masked.
1. Suspend the MAC (11.1). Interrupts off (10).
2. ioctrl: set 0x2000 (GMODE) for 2.4 GHz, clear it for 5 GHz. Flush. The PHY clock and the radio stay on.
3. The sequence of 9.1 **without step 4**: dummy read, host flags, initial values of the new band, SCR 3 and 4, slot time, SHM 0x52 and 0x50, SHM 0x94,
   HOSTF5 bit 3, SHM 0x64.
4. Channel change: SHM 0xA0 (9.6), then the PHY and radio part (`10-phy-init.md`, `20-radio-2069.md`), then the transmit power limits, then 9.5. Before the MAC is enabled, the chain words
   and the duty cycle words (9.4) must fit the new channel.
5. Receive filter if it changes (11.7). Enable the MAC (11.2), restore the interrupt mask.

- MACCTL bit 31 is not written. The microcode samples it each time the MAC is enabled [microcode], so step 2 must come before the enable.
- The band initial values write neither the locations of 8.5 nor the address match table, so these stay valid. They do write M 0x684, SHM 0x10 and SHM 0x94,
  so slot time and SHM 0x94 must be written after them, as the order of 9.1 has it.
- PHY tables that hold band-specific data are rewritten by the channel change itself; that is part of the PHY topics.
- A full power cycle per band change also works, but it costs the microcode load and the PHY init each time.

## 10. Interrupts

M 0x128 = status, write 1 to clear. M 0x12C = mask. `50-interrupts.csv` lists the bits.
Default mask: 0xF9E7A860. Bits 1, 2 and 19 are added only when beacons or TBTT events are needed.

Handler:
1. Read M 0x128. 0xFFFFFFFF = device is gone. AND with the mask; 0 = not ours.
2. M 0x12C = 0. Flush.
3. M 0x128 = the masked status.
4. If bit 15 is set: M 0x20 = 0x10000 (acknowledge RX DMA).
5. Process the events, then restore M 0x12C.

Interrupts off: M 0x12C = 0, flush, wait 1 us.

TX status (bit 29): one record is two reads of the four registers M 0x170-0x17C; see `60-data-path.md` section 6.

Bits 11 and 29 without a transmission (the microcode raises neither itself; the hardware does) [microcode]:
- **Bit 29** appears only when the microcode has finished with a frame that it took from a **transmit FIFO**. Without transmit DMA, or with nothing posted, it cannot
  appear, and a PHY calibration does not cause it. Seen in a receive-only driver, it proves that a host frame was processed, which is an error. It does not
  prove that the frame was on the air: frames that are suppressed get a record too. ACK, CTS and block ACK sent by the MAC **never** set it, so its
  absence proves nothing about responses.
- **Bit 11** reports that the PHY signalled an error for a transmit attempt. A normal transmission does not set it. So it is not needed for a
  transmission and is no proof of one. The microcode checks the same error condition while the MAC is suspended, so that it can be raised by a
  calibration without any frame cannot be excluded [unknown]. Both drivers only count it; the microcode counts the same event in SHM 0xFC and 0xFE.
- What to use instead: the counters of 11.8.

Fatal events (bits 13, 24, 30): reset and re-initialise the core. For diagnosis read M 0x154 (microcode state), M 0x158 (PHY debug),
M 0x490 (microcode program counter [likely]) and for bit 24 SHM 0x1AE.

## 11. MAC control, suspend, TSF, addresses

### 11.1 Suspend
Calls nest; only the first one acts.
1. MACCTL |= 0x04000000 (AWAKE). If it was not set before, wait 40 us, then poll SHM 0x40 = 2 in 10 us steps. Limit: 3 * (fast power-up delay + 576 + 3) us, about 10.7 ms.
2. MACCTL &= ~0x1 (ENABLED). Flush.
3. Poll M 0x128 bit 0, up to 83 ms.

**If SHM 0xB8 is not 0 at this moment, the microcode sends a CTS-to-self before it suspends** [microcode]; see 11.8.

**What "suspended" means** [microcode]:
- Between step 2 and the bit in M 0x128 the MAC may still transmit: it finishes the exchange that is in progress. If a response is still pending after 20 ms, it breaks that off. So counters may still rise during step 3.
- **From M 0x128 bit 0 on, nothing more is sent, and no response can follow.** Before it sets the bit, the microcode stops its transmit unit and drops what was pending. Then it stays in a small loop that only waits for the enable and serves requests of the host (FIFO suspend and flush, one debug access). Reception and responses are not
  reached from there, so SHM 0xE0 and 0x54 stand still until the next enable. Read them after the bit, not before.
- SHM 0x40 = 3 is **not** a proof: it is written before the CTS-to-self above. Use M 0x128 bit 0, and make sure that it was cleared before step 2.
- At the enable the microcode starts with all pending flags cleared. A frame that was received before the suspend is not answered later.
- **So entry 0x3F may be cleared while the MAC is suspended, and then no response follows**, not for earlier frames and not for later ones, under the conditions of 11.8. This is the safe order for "closed means silent": suspend, wait for the bit, clear the entry, read the counters as the new base, enable.
- **The suspend does not wait for the retries of a frame.** It waits for the answer to the transmission on the air at most. The frame stays loaded with its number of attempts and goes on after the enable, as long as its FIFO is neither suspended nor flushed meanwhile (`60-data-path.md` 2.3).

### 11.2 Enable
Only the last of the nested calls acts.
1. MACCTL |= 0x1.
2. M 0x128 = 0x1. Flush.
3. Poll SHM 0x40 until it is not 3, up to 100 us.
4. Drop AWAKE if nothing else needs it.

**A timeout in step 3 is a fatal error** [both]: the microcode does not run, and the reference resets and re-initialises the core. It does not retry and does not go on.
Only when it is already handling a fatal error does it ignore the timeout. Further checks, treated as errors too:

| When | Expected |
|---|---|
| before step 1 | MACCTL bit 0 = 0, bit 1 = 1, bit 2 = 0 |
| after step 3 | MACCTL bit 0 = 1, bit 1 = 1, bit 2 = 0; M 0x128 bit 0 = 0 |

MACCTL reading 0xFFFFFFFF means that the device is gone.

### 11.3 TSF
Read M 0x180 (low), then M 0x184 (high). Same as b43 for core rev >= 3. Writing, and the beacon timers: 11.9.

### 11.4 MAC address, BSSID (new on core rev >= 40)
The match registers M 0x420/0x422 are not used. All receive addresses are in the address match table, select 4, 64 entries of 8 bytes:

| Word | Contents |
|---|---|
| 0 | address bytes 0-3, byte 0 in the low bits |
| 1 | address bytes 4-5 in [15:0], attributes in [31:16] |

| Entry | Use | Attributes |
|---|---|---|
| 0x3F (63) | own MAC address | 0x8008 |
| 0x3E (62) | BSSID | 0x8006 as a station in a BSS, 0x8002 as AP or in IBSS, 0 when the BSSID is all zero |
| lower entries | peers of pairwise keys | `60-data-path.md` section 8.3 |

Without entry 0x3F the MAC does not acknowledge frames (exact statement and its limits: 11.8). The table is cleared during core init (8.1 step 3), so both entries are written again after it.

| Attribute | Compared with | Effect of a match |
|---|---|---|
| 0x8000 | | entry valid |
| 0x0008 | receiver address | the frame is for us: ACK, CTS, block ACK, delivery |
| 0x0004 | transmitter address | group-addressed **data** frames from this station are delivered; key lookup for received frames |
| 0x0002 | BSSID field | beacons and other group-addressed **management** frames of this BSS are delivered; beacons set the TSF (11.9) |

[microcode for the effects; the bits are written the same way by both drivers]. So a station needs 0x0002 and 0x0004 in entry 0x3E: with 0x8002 alone broadcast data such as ARP would be dropped.

Each entry i also has a settings word at SHM 0x668 + 2 * i [both]. Bit 10: unicast data frames of this transmitter for other stations are delivered without MACCTL bit 24, and A-MSDUs are then not split. Bit 11: group-addressed management
frames of this transmitter may be acknowledged; keep it 0 [microcode].

**Old attribute bits stay.** When the drivers write an entry with new attributes they read it first and OR the old attribute bits into the new ones [both]. Only removing an entry clears them. This is what lets the BSSID entry and a key share
one entry. It also means: to change an entry to *fewer* attributes, write it as 0 first. An implementation may simply write the complete value. To remove an entry write both words as 0.

### 11.5 TX mute
1. Suspend TX FIFOs 1, 3, 0, 2, 4.
2. Write entry 0x3F of the address match table as 0, so that no ACK is sent.
To undo: resume the FIFOs, write entry 0x3F again.
FIFO 5 is not in the list because nothing uses it on this chip. One driver uses it, and then also suspends it here, on two other chips only; the other driver never does. Our advice: never post to FIFO 5.
Both drivers use this on channels where transmission is not allowed yet, so they rely on it for silence. What else can transmit: 11.8.

**With frames in the rings** [both]: the mute neither flushes nor takes frames back, and undoing it only resumes the engines. At a channel change a flush comes first (11.9). Details: `60-data-path.md` 2.3.
**When the chip is too hot**, neither driver stops a FIFO. They go to one transmit chain and limit the duty cycle (`40-txpower-cal.md` 10.1) [both]; the rings stay as they are.

**Stopping at any moment with full rings** [our advice]:

| Step | Action |
|---|---|
| 1 | stop posting |
| 2 | MAC suspend (11.1). From its end on the card is silent, whatever is in the rings. Nothing has to be done to the FIFOs for that |
| 3 | keep the MAC suspended, and clear entry 0x3F |
| 4a | to go on later with the same frames on the same channel: enable the MAC, nothing else |
| 4b | to go on without them, or on another channel: flush (`60-data-path.md` 2.4) |
| 4c | to end: section 13, without a flush |

If the suspend runs into its time limit, silence is not proved: reset the core (section 5).

### 11.6 TX FIFO flush
See `60-data-path.md` sections 2.3 and 2.4.

### 11.7 MACCTL bits and receive filter
| Bit | Name | Meaning on this core |
|---|---|---|
| 0, 1, 2 | ENABLED, PSM_RUN, PSM_JMP0 | see 6.3, 11.1, 11.2 |
| 14-15 | GPOUTSMSK | 12.3 |
| 17, 18 | INFRA, AP | station in a BSS: 1, 0. AP: 1, 1. IBSS: 0, 0 |
| 20 | BEACPROMISC | keep beacons and probe responses of every BSS |
| 22 | KEEPCTL | keep control frames |
| 23 | KEEPBAD | keep frames with a wrong FCS. Side effect: control frames are then kept without bit 22 |
| 24 | PROMISC | keep frames for other receivers and of other BSSs |
| 25 | HPS | power save: the microcode may sleep between beacons, and it sets the power management bit in frames it sends (11.10) |
| 26 | AWAKE | never sleep, whatever bit 25 says (11.1, 11.10) |
| 27 | NOBCPROBE | AP: the microcode does not answer broadcast probe requests |
| 28 | TBTTHOLD | set while the TSF is written (11.9) |
| 29 | TXSTDISC | discard TX status |
| 30 | DISCPMQ | discard power management queue entries |
| 31 | GMODE | read only in practice: 2.4 GHz selected (5, 9.7) |

The positions are those of b43 and brcmsmac. What the filter bits really do was read from the microcode, which decides for each frame [microcode]; the use by the drivers
agrees [both].

| Frame (receiver address not in the match table) | Kept if |
|---|---|
| beacon or probe response of any BSS, to a group or to another station | bit 20 or bit 24 |
| other group-addressed management frame whose third address is the wildcard BSSID | always |
| other group-addressed management or data frame of a foreign BSS | bit 24 |
| group-addressed data frame on its way to an access point | never |
| unicast data or management frame for another station | bit 24 |
| control frame for another station | bits 22 **and** 24 together, or bit 23 |

| Other frames | Kept if |
|---|---|
| control frame for our own address (entry 0x3F) | bit 22 or bit 23 |
| data or management frame for our own address | always |
| beacons, group frames of the BSS in entry 0x3E | always |
| wrong FCS | bit 23, whatever the address |
| shorter than its header needs (16 bytes, or 22 for data and management frames) | never |

- **A passive scan needs bit 20 and nothing else.** It delivers beacons and probe responses of all BSSs with an empty match table. This is exactly what
  both drivers set for a scan, and they clear it when they return to the home channel.
- Without bit 20 and bit 24 an empty table gives no beacons at all.
- Monitor mode: bits 20, 22 and 24, and 23 if bad frames are wanted. Bit 22 alone does nothing while the match table is empty.
- The filter decides only about delivery to the host. **It has no influence on ACK, CTS and block ACK**, so promiscuous reception does not make the MAC answer (11.8).
- Change the filter bits while the MAC is suspended, as the drivers do. The microcode reads them for every frame; no further action is needed. Bits 25 and 26 are different: 11.10.

### 11.8 What makes the MAC transmit, and how to prove silence
**Responses.** Every path of the microcode that sends an ACK, a CTS as answer to an RTS, a block ACK or a beamforming report needs a match of the receiver address
with an entry of the address match table [microcode]. The reference mutes a station in the same way (11.5) [both]. So an empty table guarantees that none of these is sent, **under
these conditions**:
1. All 64 entries are 0. The table memory is undefined after a reset, so it must be cleared after every core init and before the MAC is enabled for the first time (8.1 step 3).
2. HOSTF1 bit 10 (0x400) is clear. With it, or with an entry that matches the transmitter and has such a flag in its peer settings, group-addressed
   frames can be acknowledged without a match. With an empty table and the bit clear neither case exists.

The receive filter does not matter. A missing entry 0x3F alone is not the condition: any valid entry with the receiver attribute would do.

**Transmissions that an empty table does not prevent** [microcode]:

| What | Cause | How to keep it off |
|---|---|---|
| CTS-to-self | SHM 0xB8 not 0 when the MAC is suspended. The value is the time to reserve, in us; the microcode clears it after use. The common initial values set it to 0 | never write SHM 0xB8. The reference does it during the periodic PHY calibration ("air reserved", `40-txpower-cal.md`) [both]; a receive-only driver must leave that step out |
| beacons, probe responses | IBSS or AP mode, and for beacons a template marked as valid (M 0x124 bits 0-1) | MACCTL INFRA = 1, AP = 0 (8.1 step 9); no template |
| null frames and CTS for Bluetooth coexistence | HOSTF1 bit 4 | keep it clear (8.1 step 1) |
| data and management frames | host frames in a transmit FIFO | no transmit DMA |
| test transmissions | SHM 0xD8 | leave it 0 |

A PHY calibration that plays a tone or a sample also radiates, without the MAC. None of the evidence below shows it; only leaving the calibration out prevents it.

**Evidence.** The microcode counts its transmissions in SHM, 16 bits each, wrapping [microcode]. The counters are 0 after the microcode start, and the common initial values do not touch them except for 0x54, which they set to 0. One of the drivers reads the
block 0xE0-0x15F regularly as statistics.

| SHM | Counts |
|---|---|
| 0xE0 | **every transmission that is not an A-MPDU**: data, RTS, CTS, ACK, block ACK, beacons, null frames |
| 0x54 | transmitted A-MPDUs (not counted in 0xE0). Only host frames can cause them |
| 0xE2, 0xE4, 0xE6 | RTS, CTS (with CTS-to-self), ACK |
| 0xE8, 0xEA | null frames made by the microcode, beacons |
| 0x156 | block ACK |
| 0xFC, 0xFE | transmit errors reported by the PHY or the template unit; belongs to interrupt bit 11 |

| Evidence | Reliable? |
|---|---|
| change of SHM 0xE0 or 0x54 | **Yes, in both directions**: every frame is counted where the transmission starts. Use this as the decision |
| RX status 1 bit 1 (`60-data-path.md` 7.3) | If set: yes, the MAC has decided to respond and started it; no false alarm was found. If clear: proves nothing, because frames that are answered may be filtered out and never reach the host (an RTS without bit 22) |
| interrupt bit 29 | If set: a host frame was processed, always an error here. If clear: proves nothing about responses |
| interrupt bit 11 | Neither. Possible false alarm, see section 10 |

Our advice for a receive-only driver: read SHM 0xE0, 0x54, 0xFC and 0xFE after the core init, before the first MAC enable, as base values. Compare 0xE0 and 0x54 at every watchdog run,
after every suspend and before power-down, and stop the device on any change. Keep stopping on status 1 bit 1 and on interrupt bit 29. On bit 11 read the counters at once:
stop if 0xE0 or 0x54 changed, otherwise log the event with 0xFC and 0xFE. SHM can be read while the MAC runs. An increase before the
first MAC enable or during a calibration is just as real. The base values must be read again after every microcode start.
All of this is read from the microcode. Measured so far: the counters start at 0 and stay 0 while the card only receives (16.1). That they rise with a transmission has not been tested.

**Useful receive counters** in the same block, for the first tests: 0x110 receptions started, 0x10A bad FCS, 0x106 too short, 0x104 too long, 0x132 beacons of other BSSs, 0x12E
beacons of our BSS, 0x112 data for us, 0x120 management frames for other stations, 0x12A group-addressed management frames. They count before the filter. A rising 0x132 with no
frame at the host therefore points to the filter or the receive DMA, not to the radio; a rising 0x110 with only 0x10A points to the PHY.
More of them: 0x108 invalid MAC header, 0x10C PLCP bad, 0x10E carrier sense without a frame, 0x11E good unicast data frames for other stations, 0x14E receptions
that do not cover the primary 20 MHz channel (at 20 MHz it means nothing, because it rises with every reception [measured]) [microcode; the names of 0x108 to 0x11E agree with mainline brcmsmac]. 0x11E is counted before the filter and before the loss of A-MSDUs described in `60-data-path.md` 7.7.

**While the driver only receives, these may be left out**: own address and BSSID in the match table, its copy at SHM 0x78C, the EDCF parameters, all transmit DMA.
Reception does not use them, apart from the filter decisions of 11.7 [microcode; for EDCF likely].

**How the counters react to a host frame** [microcode]:
- One host frame without ACK, sent without RTS and CTS-to-self, raises **SHM 0xE0 by exactly 1** and no other transmit counter: 0x54, 0xE2 to 0xEA, 0x156, 0xFC and 0xFE stay as they are. It is sent once, without retries.
- The receive counters in the same block (0x100 and up) go on counting whatever is on the air. So never compare the whole block 0xE0 to 0x15F, only the transmit counters.
- With an ACK expected, every retry counts again in 0xE0. An RTS counts in 0xE0 and 0xE2, a CTS-to-self in 0xE0 and 0xE4.
- **Suppressed and flushed frames do not count.** The counter is raised where the transmission starts, and these frames never get there.
- The TX status is written after the end of the transmission, so 0xE0 is **already raised when the status arrives**. The opposite does not hold: 0xE0 can have risen with the status still to come. If the status says "sent" and 0xE0 has not moved, something is wrong.
- A transmission that breaks off with an error has already raised 0xE0; 0xFC or 0xFE rises as well.

**First transmission: what a host frame without ACK needs** beyond the receive-only state:

| Setting | Needed? |
|---|---|
| a running transmit engine, the frame header and the posting rule (`60-data-path.md` 1.5, 2.5, 3.6) | yes |
| SHM 0xA0 equal to header offset 0x06 | yes, otherwise suppress code 4 [microcode]. SHM 0xA0 is written at every channel change anyway |
| MACCTL bit 30 (DISCPMQ) set | yes, it is part of 8.1 step 9. Otherwise a sleeping neighbour station could lead to suppress code 1 [microcode] |
| chain words SHM 0x5D4 to 0x5DA, duty cycle words SHM 0xA4, 0xB4, 0xD6 (9.4) | the chain words act only on frames made by the microcode, but write them before anything can answer. Duty cycle words 0 = no limit [microcode] |
| EDCF: block 7.3, M 0x688 bit 2, HOSTF1 bit 8 | as the drivers do: all three. The defaults from the initial values are good enough for the first frame [likely] |
| retry limits (SCR 6, SCR 7, SHM 0x44, 0x46, SHM 0x300 to 0x306) | no effect without an ACK; keep the normal init values |
| own address at SHM 0x78C to 0x790 | not for this frame. The transmitter address comes from the frame itself. The only use found in the microcode is the CTS-to-self on suspend [microcode] |
| entry 0x3F (own address) and the BSSID in the match table | **no**. The table is used for received frames only [microcode]. Leaving 0x3F out keeps the card from sending ACKs (11.5). A probe response to our address is then not acknowledged and the other side repeats it |
| M 0x3DC | not needed for sending [likely]; the drivers always write it |
| conditions of the PHY and the power control | `40-txpower-cal.md` 6.5 |

None of this has been tested on the card yet. What the M 0x688 bit itself changes in the hardware is [unknown]; only its mainline name ("use EDCF") and the common condition with the host flag are known.

### 11.9 Joining a network as a station
Nothing in the microcode has to be told "associated". The MAC needs four things: the match table entries, the response rates, the slot time and contention parameters, and the beacon timing.
The association ID is **never written to the hardware** by either driver; only the host uses it (TIM check, PS-Poll) [both]. It is not needed in the VHT PLCP either (`60-data-path.md` 5.4: partial AID 0).

**What starts ACKs.** Entry 0x3F (own address, 0x8008) alone. ACKs do not depend on entry 0x3E, on INFRA, on the filter bits or on an association [microcode]. Both drivers write 0x3F once when the interface
comes up and again after every core init, and leave it there. Both conditions of first transmission (11.8) must be met before, because from this moment the card transmits by itself.

**Order of the reference** [both; the Windows driver was compared at the writes, not at every step between]:

| When | Action |
|---|---|
| interface up | entry 0x3F; MACCTL: bit 17 (INFRA) = 1, bit 18 (AP) = 0, bit 30 = 1, as after 8.1 |
| before authentication | 1. MAC suspend, change to the channel of the BSS, MAC enable. 2. **entry 0x3E = BSSID with 0x8006**. 3. send authentication, then association request |
| association response: success | with the MAC suspended: channel with the full bandwidth of the BSS if it differs; entries 0x3E and 0x3F again; basic-rate maps (9.2); slot time; INFRA = 1, AP = 0; pre-TBTT time (below); EDCF block (7.3) from the WMM element or the defaults. MAC enable |
| first beacon of the BSS after that | TSF and beacon timers (below); DTIM period to SHM 0x12. Only now power save may start |
| disassociation, or connection lost | send the frame first if the other side should know, and wait for its status. Then with the MAC suspended: entry 0x3E = 0 (both words); M 0x188 = 0x80000000; SCR 3 = 0xF, SCR 4 = 0x3FF; slot time long in 2.4 GHz; basic-rate maps without basic rates. MAC enable. Delete the keys |

Setting the BSSID before the first authentication frame is not needed for ACKs or for the unicast answers; it makes the beacons and group frames of the BSS arrive, and the TSF follow.
In mac80211 terms the rows belong to `BSS_CHANGED_BSSID`, `BASIC_RATES`, `ERP_SLOT`, `QOS`, `BEACON_INT`, `BEACON_INFO` and `ASSOC`; every one can be done when mac80211 reports it, the order between them is not critical [our assessment].

**TSF.** With INFRA = 1 and AP = 0 the microcode copies the timestamp of **every** good beacon whose BSSID field matches entry 0x3E into the TSF, corrected for the reception delay, forwards and backwards. Probe responses are not used [microcode].
So the host does not have to keep the TSF in step. HOSTF2 bit 4 (0x10) switches this off; the reference sets it while it is away from the home channel for a scan, and clears it on return [one driver].

**Beacon timers.** All times in us, BI = beacon interval * 1024, T = timestamp of the beacon (use 100 TU if the interval is 0):

| Register | Value |
|---|---|
| M 0x120 bit 28 | 1 before the next four writes, 0 after them |
| M 0x180, M 0x184 | TSF low, high = T + time since the beacon was received |
| M 0x188 | beacon interval in TU << 16 (= BI << 6) |
| M 0x18C | start = low 32 bits of a future beacon time: T - (T mod BI) + n * BI with n = floor((BI + (T mod BI) + 102399) / BI), i.e. about 100 ms ahead |
| M 0x612 (16 bit) and SHM 0x96 | pre-TBTT time, **0x400 us for this chip**. The initial value of SHM 0x96 is 0x32 |
| SHM 0x12 | DTIM period, 8-bit value |

[both for all values]. The MAC is not suspended for this [one driver]. The start must lie in the future of the *new* TSF: what the timer does with a start in the past is [unknown]. Therefore do it when the first beacon after the association has been received.
mac80211 offers this with `IEEE80211_HW_TIMING_BEACON_ONLY` (`sync_tsf`, `sync_device_ts`, `dtim_period`).
**While power save is off none of the timers is needed for the link**; a wrong value costs at most useless TBTT interrupts [likely].

**Slot time.** 5 GHz: always short. 2.4 GHz: short only if the BSS says so and all rates allow it (ERP). Both M 0x684 and SHM 0x10 (9.1 step 6), with the MAC suspended: the microcode also calculates with SHM 0x10.

**Short preamble and protection** have no register. They are decided per frame by the host: PHY control 0 bit 4 and the protection control word of the rate block (`60-data-path.md` 3.4). Short preamble as mac80211 says (`use_short_preamble`); when to use RTS or CTS-to-self: `60-data-path.md` 3.4.3.
For its own CCK responses above 1 Mbit/s the microcode takes the preamble type of the received frame [microcode].

**Frames in the queues at a channel change.** The microcode compares header offset 0x06 of every frame with SHM 0xA0 when it is about to send it, and returns it with suppress code 4 if they differ. Nothing is sent on the wrong channel, and the FIFO goes on with the next frame [microcode].
A change of bandwidth or of the primary channel counts as a difference as well.
The reference does not rely on this: before it leaves the home channel, and before it comes back, it suspends the MAC, flushes all FIFOs (`60-data-path.md` 2.4), takes the frames back and queues them again later with a new header; for a channel switch ordered by the AP it throws them away [one driver].
Our advice for mac80211: stop the queues, implement `flush`, and for frames with code 4, and for frames taken back after a flush, report "not acknowledged" without counting it as a bad rate. Code 4 is then the safety net.

### 11.9.1 Channels where the station must listen first (radar channels)
For every channel with one of the kernel flags "radar" or "no own transmission first" (`IEEE80211_CHAN_RADAR`, `IEEE80211_CHAN_NO_IR`). Statements marked [mac80211] were read in the source of Linux 7.2.11 (mac80211 and cfg80211).

**What mac80211 does by itself** [mac80211]: it scans such channels without probe requests, connects only to access points from its scan results, refuses to connect while the access point announces a channel switch, stops its queues when an announced switch has mode 1, and includes the power constraint of the access point in the transmit power once the station is associated.
**What it does not do**: wait for a fresh beacon before the first frame; the scan result may be many seconds old [mac80211]. It also has no influence on the ACKs of the MAC, frames already in the rings, and the test frames of `40-txpower-cal.md` 8.4.4. All that is the job of the driver.

**What the reference does** [one driver, except where marked]: on such a channel the card is muted (11.5) when the channel is set [both for the mute itself]. The first beacon or probe response received there from the network lifts the mute, unless a channel switch is announced.
A channel switch announcement with mode 1 mutes at once. A station carries out the quiet element with the same mute.

**Rule for the driver** [our advice]. A listen-first channel is either *closed* or *open*:

| | |
|---|---|
| closed | the card is silent: nothing posted, entry 0x3F = 0 (11.5). Reception goes on: entry 0x3E and the filter stay as they are |
| open | normal operation with entry 0x3F |
| opens | a beacon with a good FCS from the chosen access point, received on exactly this channel, without a channel switch announcement and without a quiet element of count 1. "Chosen" = the BSSID that mac80211 has set (`BSS_CHANGED_BSSID`); it reports it after the change of the channel and before `mgd_prepare_tx` [mac80211]. Probe responses do not open it: a beacon is enough, and it comes by itself |
| stays open | as long as the last such beacon is at most **1 s** old (about 10 beacons). Check it every 100 ms while open |
| after a scan or another absence | the same rule: the channel is open at once if the last beacon from there is at most 1 s old, otherwise closed until the next one |
| every other state | closed: after the channel is set, during a scan, without a chosen access point, after a disconnect |

**What closes it at once:**

| Event | How it is seen | What to do |
|---|---|---|
| channel switch announced | element 37 or 60 in a beacon of the access point, **read by the driver itself**: every frame passes the driver first, and mac80211 handles a beacon only later in a work item [mac80211]. Its callback `pre_channel_switch` comes for stations too, but later, and not for action frames without protection: for these it only stops its queues, and only with mode 1 [mac80211]. The next beacon has the element anyway | close, whatever the mode says. Mode 0 would allow sending until the switch, but one rule is simpler and costs about a second at most. mac80211 leaves its queues running with mode 0 [mac80211], so the driver stops them itself |
| quiet element, element 40, with count 1 | in the beacon. Body: count, period (1 byte each), duration, offset (2 bytes each, little-endian, in TU) [IEEE 802.11]. Count 1: the quiet time starts "offset" after the next beacon time. mac80211 does not look at this element at all [mac80211], so the driver reads it in the beacon | close now, until one beacon interval + offset + duration after this beacon. The next beacon after that opens it. With a larger count do nothing; the count goes down with every beacon |
| no beacon for 1 s | own timer | close, then `ieee80211_connection_loss()`. Do not wait for mac80211: it notices the loss after 7 beacon intervals and then sends test frames to the access point, with 500 ms of waiting for each [mac80211] |

**How to close**: 11.5, "Stopping at any moment with full rings": stop posting and the queues of mac80211, MAC suspend, entry 0x3F = 0, flush, MAC enable. Frames taken back are reported as not acknowledged. While closed, take frames from mac80211 and report them in the same way; that also covers the deauthentication frame after a lost connection. A frame must never wait for the opening: it might belong to another channel by then.
**How to open**: MAC suspend, entry 0x3F again, MAC enable, then wake the queues.

- **After the switch to the new channel** the same rules hold there. With mode 1 mac80211 keeps its queues stopped until the first beacon on the new channel; with mode 0 it does not wait [mac80211].
  If the new channel is in a sub-band whose detector test has not been passed, do not test in the middle of a connection: **return an error from `pre_channel_switch`**, which has the new channel in its parameters. mac80211 then disconnects at once, with mode 1 without a deauthentication frame [mac80211]. The next connection goes the normal way, with the test.
- mac80211 ignores an announced switch to the same channel with mode 0 [mac80211]. The rule above covers it: the channel opens again with the first beacon without the element.
- **What `ieee80211_connection_loss()` does** [mac80211]: only something while associated. A work item asks the driver to flush with "drop", calls `mgd_prepare_tx` for a deauthentication frame, hands that frame over, asks for a second flush and removes the access point from the scan results, so that the next connection needs a new scan. Both flushes must return at once while the channel is closed.
  Before the association it has no effect; there the frames without ACK end the attempt.
- **Connection**: mac80211 first sets the channel, then the BSSID, then calls `mgd_prepare_tx`, and sends the frame directly after the return. The callback may sleep and has no return value [mac80211]. So wait there for the opening, at most 1 s, and do the detector test there if it is missing (`40-txpower-cal.md` 8.4.6). If the channel does not open, return: the frame is reported as not acknowledged. mac80211 tries the authentication three times, each time with this callback, and gives up [mac80211].
  - It comes before **every** authentication, association and deauthentication frame; `subtype` in its data tells which [mac80211]. Wait and test only for authentication and association. For a deauthentication frame return at once.
  - It is called with the lock of the wiphy held, so nothing of mac80211 that needs this lock, such as the handling of beacons, runs while the driver waits [mac80211]. The beacon must therefore be seen in the receive path of the driver, and that path must not take this lock.
- **Never** on such a channel: access point, mesh or ad-hoc mode, monitor injection, active scan. Announce only the station mode while there is no radar detector, and leave radar detection out of the interface combinations (`radar_detect_widths` = 0).
- **Wide channels**: the flags belong to each 20 MHz channel, and `hw.conf.chandef.chan` is only the primary one [mac80211]. If one of the parts has the flag, the whole channel counts as listen-first. `cfg80211_chandef_usable(wiphy, chandef, IEEE80211_CHAN_RADAR | IEEE80211_CHAN_NO_IR)` looks at all parts and returns false then [mac80211]. The beacon arrives on the primary channel; that is enough, because the access point answers for its whole channel [our reading of the rules].
- The flag "no own transmission first" can disappear: with the world-wide default rules the kernel removes it from a channel, not from a radar channel, when a scan has received a beacon there [mac80211]. So read the flags at every channel change and do not keep a copy.
- Other callbacks: none is needed. Without `channel_switch` mac80211 does the switch itself with a timer and a normal change of the channel; drivers with the emulated channel contexts are ready for that [mac80211].
- The limits for the power on these channels: `40-txpower-cal.md` 8.4.6.

### 11.10 Power save as a station
**May be left out at first without harm**: bit 25 (HPS) = 0 and bit 26 (AWAKE) = 1, as after the core init, and do not announce `IEEE80211_HW_SUPPORTS_PS`. The cost is power only. One point matters even then, see "PM bit".

**The PM bit is written by the microcode** [microcode]. In every data, control and action frame it replaces the power management bit of the frame by the state of MACCTL bit 25; in the other management frames it writes 0. What the host put into the frame is **lost**.
- mac80211 announces an absence (software scan, offchannel) with a null frame with PM = 1. With HPS = 0 this frame goes out with PM = 0, the access point does not hold back its frames, and they are lost during the scan.
- Remedy [our advice, same effect as in the reference]: when a null frame with PM = 1 is queued, set HPS = 1 and leave AWAKE = 1; set HPS = 0 before the null frame with PM = 0. The reference does the same for a scan: power save on, null frame, wait for its status, then leave the channel [one driver].
- With AWAKE = 1, HPS = 1 never makes the chip sleep [microcode].
- **When it may be changed:** at any time, also while the MAC runs. Both drivers do so without a suspend [both], and the microcode only reads MACCTL and never writes it [microcode]. The register is shared with the suspend and the filter, so change a saved copy under the same lock and write the whole value.
- **When it is read:** at the **start of each transmission**, not when the frame is fetched, and again for every retry [microcode]. In a burst, or after a CTS-to-self or RTS, the value from the start of the exchange stays for the frames that follow directly.
- So the bit does not belong to a frame but to a time. Frames already queued, in this or another FIFO, go out with PM = 1 as soon as HPS is set, also before the null frame. That is harmless: the access point only begins to hold back frames a little earlier. **Do not try to make the bit fit exactly one frame.** Treat it as the state of the station [our advice]:
  set HPS = 1 before the null frame with PM = 1 is posted, leave it until mac80211 gives the null frame with PM = 0, set HPS = 0 and then post that one. What must be avoided is HPS = 0 in between: any data frame or retry would tell the access point that the station is back.
- Before leaving the channel, wait for the status of the null frame. Frames that are still queued behind it must not start on the home channel with PM = 0; they cannot while HPS stays 1.
- The status record tells whether the frame went out with PM = 1 (`60-data-path.md` 6.2, word 1 bit 3).

**Doze, if it is implemented** [both for the two MACCTL bits and the wait for SHM 0x40; one driver for the frames and their order; microcode for the rest]:

| Step | Action |
|---|---|
| preconditions | associated; beacon timers and DTIM period of 11.9 written from a real beacon; SHM 0x94 from the band initial values (9.1) |
| listen interval | SHM 0xB6: 0 = wake only for DTIM beacons; low byte n = wake for every n-th beacon; high byte n = wake for every n-th DTIM beacon. Use 1 (every beacon) at first [our advice] |
| 1 | HPS = 1, AWAKE stays 1. Queue a null data frame |
| 2 | wait for its status: bit 3 set and acknowledged. The reference repeats the frame up to two times and then goes on anyway |
| 3 | AWAKE = 0. From now on the microcode sleeps by itself when no TX FIFO has work, no response is pending and the last beacon announced no group traffic |
| wake up | AWAKE = 1, wait 40 us, then poll SHM 0x40 until it reads 2, every 20 us, for up to three times the fast power-up delay of section 8. **Do this before any register access that must not fail**, and before a MAC suspend |
| leave power save | AWAKE = 1, HPS = 0, queue a null data frame (goes out with PM = 0) |

SHM 0x40, state of the microcode: 1 starting, 2 running, 3 suspended, 4 asleep, 7 waking up [microcode].

**What the microcode does alone** [microcode]: it wakes the pre-TBTT time plus SHM 0x94 before the beacon, corrects the TSF for the time slept, reads the TIM element of our beacons, stays awake after a DTIM beacon that announces group traffic until a group frame without More Data arrives, and delivers beacons to the host as usual.
It does **not** look at the bit for our association ID.

**What the host does.** In each beacon it checks the TIM bit of its own ID. If set there are two ways; the reference has both and the choice is a setting:
- leave power save with a null frame, get the traffic, go back after a time without traffic. This is the better first choice [our advice];
- send a PS-Poll for each frame, and the next one while the received frame has More Data set. A PS-Poll is a control frame sent by the host through the best-effort FIFO with one basic-rate block, like other control frames. Its ID field (the association ID with bits 14 and 15 set) must be filled in by the host; the microcode does not touch it.

mac80211 does both by itself with `SUPPORTS_PS`, `PS_NULLFUNC_STACK` and `REPORTS_TX_ACK_STATUS`, and only HPS and AWAKE remain for the driver. HPS must be set when the null frame is queued, before mac80211 reports `IEEE80211_CONF_PS`; AWAKE is cleared at `IEEE80211_CONF_PS`. U-APSD needs nothing in the hardware that was seen, but leave it out.
Whether the sleeping state also needs clock or PCIe settings that the normal bring-up does not make is [unknown]; no such step was found in the path of the reference for this chip.

## 12. Radio switch, GPIO, LED

### 12.1 Radio switch
M 0x158 bit 16 set = radio disabled by hardware. Same register and bit as b43. Interrupt bit 28 reports a change.
If the core has no clock: reset it with flags 0x4, M 0x120 = 0x04000400, read, then disable the core again.

### 12.2 Reset of the coexistence GPIO lines
Not needed for this chip without Bluetooth coexistence, which is the default: the set of lines is then empty and the binary writes nothing at all.
The lines belong to the Bluetooth coexistence interface, not to the LEDs.

Only for a later coexistence mode with its own GPIO lines (on this chip lines 4 and 5, with line 5 as output, on boards with board flags 1 bit 14 set and
board flags 2 bit 7 clear):
1. All lines: clear their bits in CC 0x6C (GPIO control) and CC 0x68 (output enable).
2. Output lines: clear their bits in CC 0x64 (output).
3. Output lines: clear their bits in M 0x49E (MAC GPIO mask, 16 bit), **only while the 802.11 core is up and has its clock**. At power-up (4 step 2) the core is
   still in reset, so this write is left out. At power-down (13 step 1) the core is still up.

### 12.3 GPIO setup during core init
1. MACCTL: clear 0xC000 (GPOUTSMSK).
2. By antenna switch type of the board: type 1: M 0x49E |= 0x3000, M 0x49C |= 0x3000, HOSTF3 set bit 0 and clear bit 1, SHM 0xC2 = 6 (see below). Types 2 and 3: HOSTF3 set bits 0 and 1. Type 0: nothing.
3. Board flags 1 bit 1 (PA control by GPIO 9): GPIO 0x200 is given to the MAC.
4. CC 0x6C: set the control bits for the lines given to the MAC, clear the others in the mask.

**Order with the PHY init.** This section runs in the core init. The PHY init comes later (9.1 step 4) and clears CC 0x6C bits 15:0 without any condition (`10-phy-init.md`
section 5 step 6). So after the bring-up none of these lines belongs to the MAC, whatever step 4 set. Only the coexistence lines of 9.1 step 11 are set after
it. This is the real order of the reference, not a mistake in one of the two topics. On the target board steps 2-4 give no line to the MAC, so nothing is lost. A band change at run time has no
PHY init (9.7) and leaves CC 0x6C alone.

b43 gives GPIOs 0-3 to the microcode in every case. The binary does not.
The 2-bit antenna mux for coexistence is M 0x4F0 bits [10:9], a 16-bit register. Core init also sets bit 7 of it (8.1 step 18).
SHM 0xC2 = 6 is a leftover for older cores [likely]: 8.1 step 13 overwrites it on every core rev >= 13, before the MAC is enabled for the first time. Whether the
microcode reads it in between, while it is suspended, cannot be seen from the driver [unknown]. Our advice: leave it out.
Front-end control lines (field `fem_ctrl`) are a PHY topic.

### 12.4 Power throttle input, GPIO 2
On this board GPIO 2 (CC 0x60, GPIO input, bit 2) is an input that asks the card to use less power. What drives it is [unknown]; the power management of the computer is [likely].

| | What it does |
|---|---|
| one driver | reads the pin at every MAC init and once per second while the interface is up. Low: transmit on chain 0 only. High: both chains. The receive chains and the duty cycle do not change on this board |
| the other driver | knows the same pin for this board type, but switches the function off. It never reads the pin |
| our advice | read it as the first driver does. First version: do not transmit while it is low. Later: chain 0 only, in the headers and in the chain words (`60-data-path.md` 3.4.1) |

- Use it only as an input: bit 2 of CC 0x68 (output enable) stays 0, and bit 2 of CC 0x64 is not written. Driving the pin could work against another output on the mainboard.
- 2.3 step 1 switches the pull-up and pull-down resistors off. If nothing drives the pin, its level is undefined. Log it in the receive-only tests, idle and under load, on mains and on battery, before trusting it.
- If the signal is ignored, the card may draw more current than the computer allows at that moment [likely]. Nothing in the card is known to enforce it.
- CC 0x60 is a ChipCommon register: reading it needs the ChipCommon window and the lock around it (1.1), not a suspended MAC.

## 13. Power-down order

1. Interrupts off. Fast clock on. Nothing to do for GPIO lines without coexistence (12.2).
2. If the core is up and MACCTL bit 0 is set: MAC suspend (11.1).
3. Wait until the interrupt handler has finished. Then, if the core is up, one more core reset (section 5), with the fast clock kept. Its step 2 stops the DMA
   engines; nothing else in this list does.
4. Radio off (PHY topic). The AC PHY has no analog core switch.
5. PLL request off (2.1).
6. CC 0x6C = 0.
7. Core disable with ioctrl 0 (1.4). No M access from here on.
8. Apple board steps (2.5).
9. Regulator control 0: set bit 1.

If the device no longer answers, skip all register accesses and only free the queued frames.

### 13.1 Suspend and resume of the computer
**What is lost when:**

| Event | Lost |
|---|---|
| every core reset (each power-up, each error recovery) | MAC registers, match table, interrupt mask, DMA engine state and ring pointers, FIFO set-up, PHY registers and tables, radio registers |
| written again by every core init, whatever is left of it | microcode, SHM, SCR, templates, keys and key info, TSF, statistics counters |
| power loss of the card | in addition PMU and PLL set-up, ChipCommon settings, the PCIe settings of 1.6, PCI configuration |
| PCI resume, even without power loss | the window registers config 0x80 and 0x70 and the interrupt routing bit of 1.6 lie outside the part that the Linux PCI layer saves: write them again [general knowledge of Linux] |

- One driver asks the system firmware to switch the power of the card off completely while the computer sleeps, and by its conditions it does so on this machine. The other driver has no such request.
- So after a resume the card may have lost everything: PCI configuration, PMU and PLL set-up, microcode, SHM, match table, PHY and radio. Whether it does so under Linux is [unknown]; it depends on the firmware.

Our advice: before suspend run the whole power-down above. After resume let the PCI layer restore the configuration space, check that config 0x00 answers, then run the same sequence as at probe (section 4, with 2.3
steps 1-4), including all once-at-probe rows. Do not rely on any earlier register or memory content, and do not skip a step because a register still looks right. All conditions of
`40-txpower-cal.md` 6.5 count as not met until they have been checked again.

**Order with mac80211** [our advice]:

| Step | Action |
|---|---|
| 1 | mac80211 calls `stop` before the PCI device is suspended. It ends the association and removes keys and stations itself. `stop` runs section 13, 1-9 |
| 2 | PCI suspend: make sure that `stop` has run, cancel the timers and work of the driver, mark the device as not accessible. No register access after this, also not from the (possibly shared) interrupt handler |
| 3 | PCI resume: config 0x00 must not read 0xFFFFFFFF. Windows (1.1), then the probe sequence of section 4 up to and including the core disable |
| 4 | mac80211 calls `start`: normal power-up. Then it gives channel, interface, BSSID, rates and keys again, as after an error recovery. Nothing has to be kept in the driver except the board data and the calibration results that may be used as start values |

If step 3 fails, refuse `start` with an error. Do not retry in a loop.

**Wake on WLAN not offered: nothing is needed** [both, from the code that is skipped then]. The reference uses the ordinary power-down if waking is off. Waking needs a second microcode with its own initial values, frame templates and key area; none of it is
loaded otherwise, and the normal microcode has no wake function that must be switched off. Leave `wiphy->wowlan` unset and do not enable PME for the device. The reference clears a pending PME status only on its wake path.
Without waking a pending connection is simply lost; the network manager joins again.

## 14. Bus safety

An access to a core that is in reset or has no clock can hang the PCIe bus and the machine [general knowledge of this bus, not tested here].
The preconditions follow the order of operations in the binary; rows marked [advice] are our own caution.

| Access | Precondition |
|---|---|
| any device register | memory space enabled, device in D0, PCI config 0x00 does not read 0xFFFFFFFF |
| registers of the current core (BAR0 + 0) and its wrapper (BAR0 + 0x1000) | both windows set to the same core and read back (1.1); no other code path may move them meanwhile |
| wrapper registers W | allowed while the core is in reset; this is how it is brought up |
| any M register, including M 0x1E0, 0x120, 0x128, 0x12C, 0x158 | 802.11 core up: ioctrl[1:0] = 1 and W 0x800 bit 0 = 0 (1.3). Never before the first core reset or after the core disable |
| radio switch, M 0x158, while the core is down | the temporary reset of 12.1, then disable again |
| M 0x548 (8.2) | microcode suspended; it uses this register itself |
| PHY type and revision, M 0x3E0 (read) | core up and ioctrl PHY_CLKEN set (5 step 3; 0x4 is part of the reset flags) |
| PHY and radio registers behind M 0x3F0-0x3FE | core up, ioctrl PHY_CLKEN set, PHY reset released (5 step 8); PLL ready (2.1) before PHY init. While the microcode runs: AWAKE set in MACCTL and SHM 0x40 = 2 first (11.1 step 1) |
| SHM, SCR, microcode memory, match table (M 0x160-0x166) | core up; one lock around select and data |
| microcode load | PSM stopped: M 0x120 = 0x04000404 |
| core reset (section 5) or core disable, core started by this driver | interrupts off and handler finished; DMA engines stopped. A MAC suspend is not needed for the reset; the normal power-down does one first (13 step 2) |
| first core reset after probe, and the core disable advised before it (section 4), whatever state the firmware left | none: wrapper accesses only, no M access before the reset (section 5) |
| changing ioctrl bandwidth or clock bits without a reset | MAC suspended |
| M 0x49E and M 0x49C (12.2, 12.3) | core up, as every M register; never at power-up before the core reset |
| ARM CR4 core registers | never in normal operation. Only after a reset with ioctrl bit 0x20 (CPU halt) held; then disable the core again (1.5) |
| ARM CR4 memory [advice] | not needed; do not map or read it |
| OTP words, by window or bit by bit | window only without SROM; PMU resource 8 up and CC 0x10 bit 12 set (3.1) |
| PMU masks CC 0x618 / 0x61C | only add bits, except 2.3 step 4c; then poll CC 0x610 = 0 before going on |
| PLL control 2 and 3 (CC 0x660 / 0x664) | only when CC 0x1E0 bit 17 is clear (2.3 step 2) |
| PLL control 6 and 14 (2.3 step 4b) | binary: none; at probe it writes them even if the firmware left the 802.11 core running. [advice]: 802.11 core in reset; at probe through the core disable of section 4, at power-up it already is |
| other PLL controls [advice] | do not write |
| watchdog CC 0x80 [advice for the first condition] | 802.11 core disabled; no access for 100 ms; then the config rewrite of 1.6. All cores must be set up again from section 2.3 |
| USB 2 device core | never touched |

Checks that the driver should keep:
- Before a group of M accesses in the interrupt handler, suspend, enable and power-down paths: (M 0x120 & 0x404) must be 0x400. Any other value, in
  particular 0xFFFFFFFF, means that the device is gone. Stop all register accesses then. Without a clocked core use PCI config 0x00 for this check.
- Every poll has a limit. After a timeout in 1.3, 1.4, 2.1 or 6.3 stop the bring-up; do not go on to M or PHY accesses [our advice; the binary continues in
  some of these cases]. The same goes for the polls of 8.2, with the condition given there.
- The interrupt line may be shared: the handler must return without touching M registers while the core is down.

## 15. Comparison with mainline

### 15.1 Same as b43 or brcmsmac
| Step | Where |
|---|---|
| PCI windows, core reset, IRQ routing, 1024-byte read requests | bcma |
| M 0x1E0 use, PLL request and timeout | b43, brcmsmac |
| microcode start and 1 s wait; MACCTL values (binary equals brcmsmac; b43 also sets SHM_ENABLED 0x100) | both |
| initial values order: common first, then band | both |
| retry limits 7/6 (b43 itself uses 7/4), fallback limits 3/2, contention window 0xF/0x3FF | b43 |
| burst 8, antenna swap 10, M 0x100, 0x188, 0x18C, 0x688, 0x69C, M 0x24 = 0x10000 | brcmsmac |
| slot time, TSF, EDCF layout, rate pointer tables, key table pointer | b43 |
| suspend and enable order, interrupt handler order | both |
| power-down order | brcmsmac |

### 15.2 Different or new for rev 42
| Topic | Binary | Mainline |
|---|---|---|
| PMU resources, PLL control 6/14 (2.3) | programmed | bcma: nothing for chip 0x4360 |
| receive settings in SHM 0x20, 0xBA, 0x3C (8.5) | written after every core init | b43: none; brcmsmac: all three, other values for 0x3C |
| OTP as board data source (3.1) | supported | bcma: not for chip 0x4360 |
| board data revision 11 | full extraction | bcma: revision 8 style fields only |
| PHY reset release (5 step 8) | FGC, PHY_CLKEN, PHY_RESET cleared together, then PHY_CLKEN set | b43 AC path keeps FGC set while releasing reset, then clears FGC and sets PHY_CLKEN |
| microcode image | raw, no clearing of SHM/SCR, no delays | b43 clears SHM/SCR first, 10 us per word |
| packet buffer setup (8.2) | required | b43 has none; brcmsmac sizes the older FIFOs |
| address match table (8.1 step 3) | all 64 entries cleared after the microcode start | none |
| transmit prefix, M 0xA00 (8.3) | bit 0 cleared, 4-byte prefix in use | none |
| own MAC / BSSID (11.4) | address match table 0x3F / 0x3E | M 0x420/0x422 |
| template addresses (7.4) | 0x200 / 0x480 / 0x700 | 0x68 / 0x468 / 0x268 |
| TX status (10) | two groups of four words | two words |
| sub-channel registers M 0x6C6/0x6C8 (9.5) | written per bandwidth | none |
| SHM 0xA0 (9.6) | full channel specification | b43: channel number and flags |
| timeout after the MAC enable (11.2) | fatal, core re-init | b43 does not check |
| M 0x6A8 | 3000 | b43 3700 |
| synthesizer delay SHM 0x94 | 576 | b43 computes it for older PHYs |
| interrupt mask | 0xF9E7A860 | b43 has no bits 13, 17, 21-24, 30, 31 |
| suspend timeout | 83 ms, and a wait for SHM 0x40 = 2 first | b43 40 ms |
| MAC GPIO mask | none by default | b43 0xF |

## 16. Measured values and open questions

### 16.1 Measured on hardware
First run of the driver on the target card, in a virtual machine. Chip, core, microcode, board data and radio were read without errors, and the power-down was clean.

| Item | Measured |
|---|---|
| PHY | type 11, revision 1 |
| Radio | 0x2069, revision 4 |
| Microcode version | revision 937, patch 52608 |
| Board data | revision 11, in the SROM, not in the OTP |
| Chains | 2 |
| `boardflags` | 0x10401001: bits 0, 12, 22, 28 |
| `boardflags2` | 0x00000002: bit 1 |
| `boardflags3` | 0x00000001: bit 0 |
| `fem_ctrl` | 2 |
| `fem_2g_extpa_gain`, `fem_5g_extpa_gain` | 0: external PA on both bands |
| `fem_2g_pdet_gain`, `fem_5g_pdet_gain` | 0x10 (16) |
| `fem_2g_tssi_two_range`, `fem_5g_tssi_two_range` | 0 |
| `subband5g_version` | 4 |
| 802.11 core at probe | in reset. VFIO resets the card before the virtual machine starts, so this says nothing about the system firmware |
| Buffer manager setup (8.2) | step 2 finishes in time. In step 4, M 0x530 reads 0x0007 after the command for block 0, never 0 |
| Packet memory (8.2) | 1536 blocks |
| PHY 0x000, 0x00b | 0xcb01, 0x2bdb: three chains in the chip, two of them used on this board |
| OTP word 0x10 | 0x0400, so f = 4. The regulator field already holds the code 1 that follows from it, before the driver writes it |
| RC calibration | filter 167 or 168, DAC 14 |
| Biquad entries (`30-rx-gain.md` 1) | 3 * step and step, on both chains |
| Receive filter (11.7) | MACCTL bit 20 alone delivers the beacons of all access points, with an empty match table |
| Transmit counters (11.8) | 0 after the microcode start, and still 0 after scans and monitor mode on both bands |
| Receive header (`60-data-path.md` 7) | channel, rate, length and signal are plausible. No frame was refused because of its header |
| GPIO 2 (12.4) | high in all readings of two runs |
| Temperature fields (`40-txpower-cal.md` 10) | `tempthresh` 98, `tempoffset` 0xFF (= 0 degrees C), `rawtempsense` 34, `temps_period` 1, `temps_hysteresis` 5, `phycal_tempdelta` 40 |
| Antenna gain (`40-txpower-cal.md` 6.1) | 2.4 GHz 0x06 (6.0 dB), 5 GHz 0x86 (6.5 dB), the same in all three fields of a band |
| `pa_bw_version` (3.3) | 0 |
| `maxpwr_2g`, `maxpwr_5g` | 80; 72, 76, 76, 76 (quarter dBm), the same on both chains |
| Temperature (`40-txpower-cal.md` 10) | 43 degrees C at the start, 61 after about 30 s of reception, 66 to 67 after about 90 s, and steady from then on. The chains differ by 2 degrees C at most, the halves a and b of one chain by 9 units |
| TX FIFOs, M 0x150 (`60-data-path.md` 2.3) | 0 in all readings |
| PHY 0x070 after a reset | 0x0100: bit 12 is 0 |
| PHY 0x641, 0x841 before the first write | 0x7f80, the value that the drivers write |
| PHY registers in monitor mode at 5530 MHz, 80 MHz wide, primary channel 100 | 0x003 = 0x0100, 0x140 = 0x05F6, 0x19E = 0x03D0, 0x2ED = 0x001C, 0x321 = 0x203D, 0x339 = 0x0FFF, 0x400 = 0, 0x401 = 0x7733, 0x403 = 0, 0x40A = 0x0390, 0x414 = 0x0555, 0x418 = 0x0010, 0x6D4 and 0x8D4 = 0x0C60. Every field that the drivers write has the value that both would write on this channel and board; the other bits are reset values |
| PHY 0x1B0 | 0xA6EB after a reset, 0xA6CB after our init. So bit 6 (LDPC) and bit 15 are 1 after a reset |
| TX gain table (`40-txpower-cal.md` 4.3) | reads back as written on both bands |
| Widths of received frames | good: 20 MHz in HT and legacy format up to MCS 7, and one frame of 40 MHz with MCS 7. With a bad FCS: HT with two streams at 40 MHz, and three VHT frames of 80 MHz with one user, MCS 9 and LDPC. See 16.2 no. 17 |

Consequences for the bus and MAC part: board flags 1 bit 1 is clear, so GPIO 0x200 is not given to the MAC (12.3 step 3); bit 14 is clear, so the
coexistence GPIO lines of 12.2 do not exist on this board. The PHY topics list their own consequences.

### 16.2 Open questions
1. Board function of PMU chip control 1 bit 23 and CC 0x28 bit 3. Who sets them is settled (2.5): bit 23 by neither driver. On the hardware, read both registers after the firmware has
   left the chip and after our init, to see whether the firmware had set bit 23. Read on the card after our init [measured]: PMU chip control 1 = 0x00000210, so bit 23 is clear, as the drivers have it after their first power-down; CC 0x28 =
   0x01000008. Still open: the value before our init, the function of both bits, and the source of bit 9, which neither driver writes.
2. Whether section 2.3 step 4 is needed when the chip was already set up by the system firmware.
3. Meaning of chip status bit 5, PMU resources 6, 9 and 10, and PLL controls 6 and 14.
4. Meaning of SCR 9 and M 0x4F0 bit 7; for M 0x3DC only the mainline name is known (9.4). Both drivers treat them in the same way; keep the steps as they are. SCR 9 is saved before the core init and restored in it, except in the first
   core init after probe. Settled: W 0x160 and 0x164 belong to the PCIe latency tolerance messages (1.6); SHM 0x64 is a value for the external LNA [likely].
5. Meaning of interrupt bits 17, 21, 22 and 25, and of the SHM rows marked unknown.
6. Settled: board data revision 11 in the SROM (16.1).
7. What the second byte of the values in 9.5 measures. Settled: the registers do not select chains, and the microcode switches this byte off while it transmits.
8. Names "maximum" and "minimum" for M 0x54A/0x54C, and the meaning of M 0x54E and 0x550, are inferred from the values only.
9. Whether the PCIe writes that only mainline does (1.6) have any effect on PCIe core revision 1. Neither driver does any of them on this card [both].
10. Whether the running microcode looks at SHM 0xC2 before 8.1 step 13 (12.3).
11. In which state the system firmware of this machine leaves the 802.11 core: read W 0x408 and W 0x800 at probe, before the core
    disable advised in section 4, and log them. Still open: only a run without a reset before it (no virtual machine) can tell.
12. Settled: M 0x530 does not return to 0 on this core; its start bit is cleared (8.2).
13. Whether interrupt bit 11 can be raised by a PHY calibration with the MAC suspended (10). On the hardware: after each calibration log M 0x128 together with SHM 0xE0, 0xFC and 0xFE.
14. Level of GPIO 2 and what drives it (12.4).
15. Whether the card keeps its power while the computer sleeps (13.1). After a resume, before any write, log PCI config 0x04 and 0x10 and W 0x800 of the 802.11 core.
16. Mostly settled: SHM 0x5DC is used for frames in HT or VHT format that the microcode makes itself (`60-data-path.md` 3.4.1). Open: whether any occurs without beamforming.
17. Why no VHT frame is received without errors. On an 80 MHz channel with a strong access point (-31 dBm), the card received 432 frames of 24 Mbit/s without errors in 6 s, which look like the answers
    to data frames, but no VHT frame, and counted 247 frames with a bad FCS. A missing setting was not found: the registers read agree with both drivers (16.1), and the
    LDPC bit PHY 0x1B0 bit 6 is 1 after a reset (16.1). More likely the frames cannot reach a monitor: encrypted A-MSDUs for other stations are
    thrown away by the microcode without a trace, and beamformed, three-stream and 256-QAM frames are hard or impossible to receive here (`60-data-path.md` 7.7) [likely]. Not proved; the
    measurements that decide it are listed there. Reception of 80 MHz wide and of two-stream frames has not been shown to work yet.
    Most frames with a bad FCS are settled [measured]. In 62 s on this channel, 5774 damaged frames looked like legacy OFDM of 6 Mbit/s. HT, VHT and HE frames all begin with a legacy header that says
    6 Mbit/s, and the length in it is a multiple of 3 for HT, VHT and EHT, and never one for HE (IEEE 802.11). Here it was 1 modulo 3 in 5766 of them, the value of an HE frame for a single user, and the
    access point announces HE and EHT. This PHY cannot receive such frames, so they are no fault. About 520 damaged HT frames were near -80 dBm, too weak for their rates.
    Still open: 31 VHT frames of 80 MHz in 68 s, at -30 to -50 dBm, most with MCS 9, all with a bad FCS. That good ones are missing agrees with the loss of encrypted A-MSDUs above, and MCS 9 needs the calibration
    of the receiver (`60-data-path.md` 7.7). Only data for our own station can prove it.
18. What the TSF timer does when the start of the beacon interval (M 0x18C) lies in the past (11.9). Avoided by the order given there.
19. Whether the doze state needs further clock or PCIe settings (11.10). Only for power save.
20. How much the MAC loses if the host never writes the beacon timers while power save is off (11.9): nothing is expected. To confirm: TSF against the timestamps of received beacons.
