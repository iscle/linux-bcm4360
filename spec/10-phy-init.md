# PHY access and PHY initialisation (AC PHY rev 1, chip 0x4360)

Scope: everything the PHY needs from a cold core up to, and around, channel tuning.
Hand-over points to other documents are marked **[radio]**, **[gain]**, **[cal]** and **[txpower]**.

Conventions
- All numbers are hexadecimal when prefixed `0x`. "PHY 0x19e" is a PHY register, "MMIO 0x3fc" an offset in the 802.11
  core's register window, "IOCTL" the core's wrapper I/O control register (`BCMA_IOCTL`, wrapper offset 0x408).
- `reg[a:b]` is a bit field. "set 0x40" means OR; "clear 0x40" means AND with the complement.
- Statements without a mark are certain. [likely] = strong indirect evidence. [unknown] = not determined.
- [both] = found independently in two reference drivers for different operating systems, with the same result.
- Registers without a b43 name get a descriptive name of ours.
- The init sequence is the same for radio 2069 revisions 3 and 4; the only differences are in the radio tuning values and the
  AFE calibration, which are described elsewhere **[radio]**.

## 1. Register access

### 1.1 Host registers
| MMIO | width | use |
|---|---|---|
| 0x120 | 32 | `B43_MMIO_MACCTL`; bit 0 = MAC running |
| 0x160 / 0x164 / 0x166 | 32/16/16 | shared-memory selector / data low half / data high half |
| 0x3d8 / 0x3da | 16 | radio indirect address / data |
| 0x3e0 | 16 | `B43_MMIO_PHY_VER`, also used as the dummy read for write flushing |
| 0x3fc | 16 (or 32 combined) | `B43_MMIO_PHY_CONTROL`, PHY register address |
| 0x3fe | 16 | `B43_MMIO_PHY_DATA`, PHY register data |
| 0x492 | 16 | `B43_MMIO_PSM_PHY_HDR`: 2 = PHY clock enable, 4 = force PHY clock |

### 1.2 Single registers
- **Read**: 16-bit write of the address to 0x3fc, then 16-bit read of 0x3fe.
- **Write**: one 32-bit write to 0x3fc holding `(value << 16) | address`.
- **Modify**: 16-bit write of the address to 0x3fc, 16-bit read of 0x3fe, 16-bit write of 0x3fe. The address stays latched, so it is not
  written a second time.
- A memory barrier follows every posted write.

### 1.3 Limit on posted writes
On a PCI/PCIe attached device the number of consecutive posted writes is bounded: after 23 writes without a read, a dummy
read must be made before the 24th: 16-bit MMIO 0x3e0 before a PHY write, 32-bit MMIO 0x120 before a radio write. PHY and radio writes share
one count. Any PHY or radio read or modify restarts it. [both] The write that follows a dummy read is not counted by the reference, so up to 24 writes
can lie between two dummy reads. A fixed limit of 23 is always on the safe side. (One other board, subsystem 106b:0093, needs the read before every write.)

### 1.4 Registers of the individual chains ("cores")
- Chain n has its registers at stride 0x200: chain 0 at 0x6xx/0x7xx, chain 1 at 0x8xx/0x9xx, chain 2 at 0xaxx/0xbxx.
- Adding 0x1000 to a chain-0 address (0x16xx/0x17xx) writes the same value to all chains at once [likely]. This form is only ever used
  for writes; reads use the real address.

### 1.5 PHY tables
| PHY reg | use |
|---|---|
| 0x00d | table id |
| 0x00e | element offset |
| 0x00f | data, low 16 bits |
| 0x010 | data, high 16 bits |
| 0x011 | wide data port |

Write id, then offset, then the elements. The offset advances by one per complete element.

| element width | write | read |
|---|---|---|
| 8, 16 | 0x00f | 0x00f |
| 32 | 0x010 (high half) first, then 0x00f (low half) | 0x00f first, then 0x010 |
| 48 | three 16-bit words through 0x011, lowest first | same |
| 60, 64 | four 16-bit words through 0x011, lowest first | same |

For wide elements the address 0x011 is written once per element; the following words go directly to / come directly from MMIO 0x3fe.

Conditions around a table access:
1. If the MAC is running (MACCTL bit 0), suspend it first and keep it awake; enable it again afterwards.
2. Set PHY 0x19e bit 1 and remember whether it was set before.
3. Access the table.
4. If bit 1 was clear before, clear it again.

Nested accesses may leave bit 1 set over a whole group of tables.

## 2. Identification
- **PHY**: MMIO 0x3e0: revision = bits 4:0, type = bits 11:8 (0xb = AC), analog = bits 15:12.
- **Radio**: write 0 to MMIO 0x3d8 and read 0x3da: bits 7:0 are the radio revision. Write 1 to 0x3d8 and read 0x3da: radio id (0x2069).
  The high nibble of the revision is the "major", the low nibble the "minor" revision; revisions 3 and 4 both have major 0.
- **Number of chains**: PHY 0x00b bits 2:0. **Board exception**: on chip 0x4360 with board type (PCI subsystem device id /
  SROM `boardtype`) 0x0117 or 0x0137, and on chip 0x4352, exactly **2 chains** are used whatever the register says.
  The target board (106b:0117) therefore has TX and RX chain masks of 0x3.
- Once after identification: PHY 0x2e4 = (old & 0xcfff) | 0x0f00, i.e. bits 13:8 = 0x0f; PHY 0x1ec = 2. [both] This is the setting for radar detection off; with
  radar detection on it is bits 13:8 = 0x08 and PHY 0x1ec = 0x9c40 (seen in one of the two drivers). Neither reference driver repeats the "off" setting in a
  PHY init, although the PHY is reset there. Whether the reset changes the two registers is [unknown]. Writing them after every PHY reset gives the intended state in both cases.

## 3. Core and PHY reset
IOCTL bits of the 802.11 core:

| bit | meaning |
|---|---|
| 0 | core clock enable |
| 1 | force gated clocks on |
| 2 | PHY clock enable |
| 3 | PHY reset |
| 4 | MAC PHY clock enable (`B43_BCMA_IOCTL_MACPHYCLKEN`) |
| 7:6 | PHY bandwidth: 0 = 10, 1 = 20, 2 = 40, 3 = 80 MHz |
| 9:8 | DAC clock selection; set to 1 [name likely] |

Sequence (core revision 42, AC PHY):
1. Reset the core through its wrapper in the usual BCMA way with core flags 0x4 (PHY clock enable), plus 0x2000 (GMODE) for the 2.4 GHz band
   (`50-core-bringup.md` 1.3). Bit 1 is set only while the wrapper reset is active.
2. IOCTL[9:8] = 1. Clear IOCTL bits 2:1. Set IOCTL bit 2. Read back after each write.
3. MACCTL = 0x04000400.
4. In one modify of mask 0xce: IOCTL[7:6] = bandwidth, and set bits 3, 2 and 1 (PHY in reset, clocks forced). Wait 2 us.
5. IOCTL[9:8] = 1. Clear IOCTL bits 3:1. Wait 1 us.
6. Set IOCTL bit 2. Wait 1 us. The PHY is now out of reset.
7. Request the PHY PLL: set MMIO 0x1e0 bits 9:8; poll bits 25:24 until both are set, every 10 us, for at most about 100 ms.
   If bits 9:8 were not all set before but bits 25:24 already were, wait 64 us before polling.

Changing bandwidth later does **not** need a PHY reset: change IOCTL[7:6] and wait 2 us. There is no separate analog
on/off switch for this PHY type; the AFE is controlled through the override registers of section 5.

**Forced clock window.** Operations that restart PHY state machines need:
- before: set IOCTL bit 1 (read back); MMIO 0x492 = 6;
- after: MMIO 0x492 = 2; clear IOCTL bit 1 (read back).

## 4. Elementary operations

### 4.1 CCA reset
The MAC must be stopped: if MACCTL bit 0 is 1, do nothing and report an error.
1. Open the forced clock window of section 3 (IOCTL bit 1, then MMIO 0x492).
2. PHY 0x19e: set bit 1 (remember its old state), then set bit 0. Wait 1 us.
3. PHY 0x001 (`BBCFG`): set 0x4000 (reset CCA). Wait 1 us. Clear 0x4000.
4. Poll PHY 0x403 bit 5 until it is 0; every 10 us, at most about 1 ms.
5. Wait 10 us.
6. Read PHY 0x1f0 once and ignore the value; then poll PHY 0x1f0 bits 4:0 until non-zero; every 10 us, at most about 1 ms.
7. PHY 0x19e: clear bit 0; clear bit 1 if it was clear before step 2. Wait 1 us.
8. Close the forced clock window.

Treat a timeout in step 4 or 6 as fatal: a full core reset and re-init is needed [recovery likely].

### 4.2 RF sequencer
| PHY reg | name (ours) | use |
|---|---|---|
| 0x400 | RF sequencer mode | bits 1:0 set while a sequence is triggered by hand |
| 0x401 | RF sequencer chain enable | see section 7 |
| 0x402 | RF sequencer trigger | one bit per command |
| 0x403 | RF sequencer status | same bits; 1 = command still running. Bit 5 is also used in 4.1 |

| command | trigger/status bit | events at table 7 | delays at table 7 |
|---|---|---|---|
| RX to TX | 0x01 | 0x00 | 0x70 |
| TX to RX | 0x02 | 0x10 | 0x80 |
| reset to RX | 0x20 | 0x20 | 0x90 |
| update gain, high | 0x04 | 0x30 | 0xa0 |
| update gain, low | 0x08 | 0x40 | 0xb0 |
| update gain, ultra-low | 0x10 | 0x50 | 0xc0 |

The bits are certain. The command names, and which table block belongs to which bit, are [likely]: they follow from the same command set of the
N PHY in b43 and from the event lists.

To run a command:
1. Save PHY 0x400. Open the forced clock window.
2. PHY 0x19e: set bit 1 (remember), then bit 0. Wait 1 us.
3. PHY 0x400: set 0x3.
4. PHY 0x402: set the command bit.
5. Poll PHY 0x403 until the command bit is 0; every 10 us, at most 200 ms. A timeout is fatal.
6. Restore PHY 0x400.
7. PHY 0x19e: clear bit 0; clear bit 1 if it was clear before. Wait 1 us. Close the forced clock window.

**Table 7** (RF sequencer, 16-bit). A sequence is a list of up to 16 event codes plus a parallel list of up to 16 delays. Event 0x1f ends a
sequence. Known other contents:

| offset | content |
|---|---|
| 0x000-0x05f | event lists, 16 entries per command |
| 0x070-0x0cf | delay lists, 16 entries per command |
| 0x100+n, 0x103+n, 0x106+n | three parts of the TX gain code of chain n **[txpower]** |
| 0x121, 0x124, 0x131, 0x137 | pairs of per-chain constants, section 6.3 |
| 0x140+0x10*n, 0x360+0x10*n | analog gain/filter words of chain n, section 6.2 |
| 0x3c0+0x10*n.. | TX power detector settings of chain n [likely], **[txpower]** |
| 0x3f0, 0x060, 0x0d0 | DAC buffer codes of chain 0, 1, 2, section 6.2 |
| 0x440-0x445 | receive filter words for 80 MHz, section 6.2: high part even, low part odd offset |

### 4.3 Classifier and carrier search
- **PHY 0x140 bits 2:0** is the packet classifier (same role as the N PHY `CLASSCTL`): bit 0 = CCK, bit 1 = OFDM, bit 2 = wait for energy
  detect [bit names likely]. Normal values: 7 on 2.4 GHz, 6 on 5 GHz. Value 4 stops all reception.

"Carrier search hold" keeps the receiver from detecting anything while the PHY is reprogrammed. It nests; only the outermost
entry and exit touch the hardware, except that the CCA reset at the end of entry is made every time.

Enter:
1. Classifier = 4.
2. Clear bit 4 of PHY 0x2ed, 0x2f1, 0x2f5, 0x2f9 (carrier-sense enables of the four 20 MHz sub-channels [likely]).
3. For each used chain: PHY 0x6d4 + 0x200*n set 0x4000.
4. PHY 0x339 = 0.
5. CCA reset (4.1).

Leave:
1. Classifier = 7 (2.4 GHz) or 6 (5 GHz).
2. Set bit 4 of PHY 0x2ed, 0x2f1, 0x2f5, 0x2f9.
3. For each used chain: PHY 0x6d4 + 0x200*n clear 0x4000.
4. PHY 0x339 = 0x0fff. [both] This is a constant, not a value read from the chip.

### 4.4 Energy-detect thresholds
| PHY registers | use | default |
|---|---|---|
| 0x33a, 0x33b, 0x33e, 0x33f, 0x342, 0x343, 0x346, 0x347 | busy above | 0x3ac |
| 0x33c, 0x33d, 0x340, 0x341, 0x344, 0x345, 0x348, 0x349 | idle below | 0x32c |

With a threshold T in dBm (SROM/NVRAM `ed_thresh2g`, `ed_thresh5g`; 0 or missing = use the default), using integer division that rounds toward zero:

    busy = (T * 640000 + 73045696) / 30103
    idle = (T * 640000 + 69205696) / 30103

One step is 3.01/64 dB and the hysteresis is 6 dB; the defaults correspond to about -70 dBm. When the band changes after the first
init, a missing threshold is replaced by T = -69 (0x3bf / 0x340) instead of the default values. [both]
The 1 dB is of no importance; one fixed pair will do. The final threshold step of the full init uses
`ed_thresh2g` on both bands.

## 5. Bring-up order
Preconditions: section 3 done; microcode may be loaded but the MAC is stopped.

1. Set IOCTL[7:6] to the channel width, if it differs.
2. Power up the radio **[radio]**. Do this in every full init, also when the radio is already on: the reference then repeats the power-up with both calibrations,
   without a power-down before it. [both] No step of the power-up uses the channel or its width, and a later width change repeats only the AFE calibration. [both]
   So the radio can be powered up at 20 MHz, and step 1 can be left to 5.2 step 4, before the tuning [likely].
   (The matching power-down leaves PHY 0x173e, 0x1739, 0x173a, 0x1729, 0x1728 = 0, 0x1725 = 0x1fff,
   0x1721 = 0xffff, 0x1720 = 0x3ff, 0x408 bit 1 clear, 0x417 = 0, 0x416 = 1, 0x410 = 0xf; the sequence below overwrites what matters.)
3. Interference mitigation setup (section 7.3); nothing to do when it is off.
4. PHY 0x1b0: set 0x8000. (Bit 6 of this register belongs to LDPC reception. Both drivers expect it to be 1 after a reset and do not write it, see
   `60-data-path.md` 4.2. So change only the named bits here and in 5.3 row 17.)
5. PMU regulator control register 0 (ChipCommon 0x658 = 0, then 0x65c): field 24:20 = V. With f = bits 12:8 of word 0x10 of the
   on-chip OTP (access: `50-core-bringup.md` 3.1). The reference sets ChipCommon 0x190 bit 4 for this read, whether or not an SROM is in use, and restores
   the register afterwards; it skips the write only if ChipCommon capabilities bit 30 is clear. [both] When board data is read through the OTP window the bit is
   left alone, so the window does not need it [likely]; setting it there as well follows the reference. The reference has no time limit for a bit, only a limit of
   10 million register reads, which just catches a dead device [both]; 1 ms per bit is our choice and ample [likely]. The value:
   if PHY 0x000 bits 3:0 are 0, V = f, or 5 when f = 0; otherwise V = f - 3, or 0 when f <= 3. [both]
   **When the OTP word cannot be read, use f = 0**, so V = 5 or 0. This is what both reference drivers arrive at when the OTP is absent, disabled or does not power
   up: the word then keeps the value 0. Only an error or timeout of a single bit gives the word 0xffff there, and so f = 31 and V = 31 or 28. They do not check
   for it, so these two values are a side effect and not a choice. Do not write them after a failed read. We recommend: read once more, then use f = 0, give a
   warning and go on. That V = 5 or 0 is harmless on a chip that has a trim value is [likely], not measured: both are regular results, V = 0 even for every f <= 3
   when PHY 0x000 bits 3:0 are not 0. The meaning of the code in volts, whether a higher code is a higher voltage, and the value of the field before the write are
   [unknown], but on the target board the field already held the same code before the write [measured, `50-core-bringup.md` 16.1].
6. ChipCommon 0x6c (GPIO control): clear bits 15:0.
7. Shared memory 0x184 = 0; 0x186 = 0x32; 0x180 = 0x527; 0x182 = 0x1f4 (limits at which the microcode forces the antenna switch to the attenuated side, and its mark; see 6.6 [microcode]).
8. AFE and override registers (5.1).
9. Static tables (6.1), only once after each PHY reset; then PHY 0x1645 = 0x25c, and PHY 0x164c = 0x25c too when the band has both an internal PA
   (section 7.4) and the two-range power detector (`tworangetssi2g`/`5g`).
10. Channel set with everything enabled (5.2).
11. 5 GHz: radar detector setup [not documented here]. Without radar detection the only action is to clear bit 13 (0x2000) of the microcode host-flag word at
    shared memory 0x5e; no PHY register is written.
12. Energy-detect thresholds (4.4).
13. PHY 0x16e: set 0x2, then 0x1, then 0x10. PHY 0x16f = 0x7d0. PHY 0x170 = 0x7d0.
14. Idle-TSSI measurement **[txpower]**, then the initial calibration set, which includes temperature sensing **[cal]**.

### 5.1 AFE and override defaults
In this order (all but the first go to all chains):

| PHY | value |
|---|---|
| 0x410 | 0x77 |
| 0x173e | 0 |
| 0x1725, 0x1722, 0x1723, 0x1724, 0x1725, 0x1726, 0x1727, 0x1750 | 0 |
| 0x1728 | 0x80 |
| 0x1720 | 0x180 |
| 0x1729 | 0 |
| 0x1721 | 0x5000 |
| 0x173a | (value of 0x73a) OR 0x100 |
| 0x1725 | (value of 0x725) OR 0x400 |

Pairing seen throughout: a value register and an override-enable register belong together (0x73a with 0x725, 0x728 with 0x721, 0x720 with its
own low/high half [likely]). An override takes effect only when its enable bit is set.

### 5.2 Channel set during a full init
Steps marked (I) are made only in a full init, (B) also on band change, (W) also on channel width change; the rest always.

1. Clear bit 9 (0x200) of the microcode host-flag word at shared memory 0xd4. Shared memory 0x24 = SROM `papdwar` value.
2. (B) Per-chain TX power index preparation **[txpower]**; energy-detect thresholds for the band.
3. PHY 0x19e: set bit 0, remembering its old state.
4. (W) IOCTL[7:6] = channel width; wait 2 us.
5. **Band select: PHY 0x003 (`BANDCTL`) bit 8: 0 = 2.4 GHz, 1 = 5 GHz.**
6. Enter carrier search hold (4.3).
7. Radio channel tuning **[radio]**.
8. Restore PHY 0x19e bit 0.
9. (I) Register init (5.3), then table init (6.2, 6.3), then chain setup (7.2).
10. (B) TX gain table and power detector setup **[txpower]**. In the same step, table 7 offset 0x18e = 0x49 on 5 GHz or 0 on 2.4 GHz, only if SROM
    `pdgain5g` is 9 or 16. Then the interference mitigation switches E1 and E2 (7.3).
11. (W) Width setup (5.4). It is not made when only the band changes [both], so the rows of `data/10-width-registers.csv` that have values for 5 GHz only stay unwritten
    after such a change from 2.4 to 5 GHz. We recommend to run it on every band change too, or to make a full init.
12. Channel setup (5.5). Then, (B) and (W) only, shared memory 0x186, 0x180, 0x182 as in section 5 step 7.
13. Receiver gain control **[gain]**.
14. (W) CCA reset, 1 us, AFE calibration **[radio]**.
15. If SROM/NVRAM `pwrdampingen` is set: PHY 0x074 field mask 0xbf = 0x40. TX power index and limits for each chain **[txpower]**.
16. Wait for the radio's VCO calibration to finish **[radio]**.
17. CCA reset, always, also when neither band nor width changed.
18. Leave carrier search hold.

### 5.3 Register init
In this order:

| # | PHY | action |
|---|---|---|
| 1 | 0x19e | set 0x1c0 |
| 2 | 0x3c4 | = 0x668, 2.4 GHz only (see below) |
| 3 | 0x19e | set 0x200 |
| 4 | 0x19e | field mask 0x2c = 0 and set 0x10 (one modify) |
| 5 | 0x19e | set bit 0, then clear bit 0 |
| 6 | 0x1f2 | = 0xc8 |
| 7 | 0x026 | = 0x92 |
| 8 | 0x025 | = 0x30 |
| 9 | - | IOCTL: set bit 4 (MAC PHY clock) |
| 10 | 0x40f | clear 0x200 |
| 11 | 0x2f1, 0x2ed, 0x2f9, 0x2f5 | clear 0x20 |
| 12 | 0x2ef, 0x2eb, 0x2f7, 0x2f3 | low byte = 0x55 |
| 13 | 0x400 | = 0 |
| 14 | 0x1ca | clear 0x1000 |
| 15 | - | CCA reset (4.1) |
| 16 | 0x072 | set 0x4 |
| 17 | 0x1b0 | clear 0x20 |
| 18 | 0x1b1 | set 0x1000 |
| 19 | 0x1b6 | clear 0x8000 |
| 20 | 0x690 + 0x200*n | set 0x200, then set 0x400 |
| 21 | 0x1e6 | = 0x30 |
| 22 | 0x2d1 | [7:4] = 4, [11:8] = 4 |
| 23 | 0x2d2 | [7:4] = 4, [11:8] = 4 |
| 24 | - | interference mitigation switch E1 = 0 (7.3) |
| 25 | 0x358 | = 0xc07f |
| 26 | 0x359, 0x35a | = 0x64 |

Row 2: nothing else writes PHY 0x3c4, and a band change is not a full init. So the reference leaves the reset value when the first channel was in the 5 GHz band.
[both] This looks like an oversight [likely]. Writing it also on a later change to 2.4 GHz gives the same state as an init on 2.4 GHz; we recommend it.
Row 4: PHY 0x19e bits 2, 3 and 5 are cleared and bit 4 is set. Rows 22-23: a second setting (0x2d1: 2, 0; 0x2d2: 2, 2) exists for a runtime
mode whose meaning is [unknown]; 4 is the init value.

### 5.4 Width setup
1. Width and band dependent registers: `data/10-width-registers.csv`, rows with phase `width_setup`, in file order. Empty cell = register untouched.
   Two notes: 0x6ef/0x8ef low byte is written twice, the later value (0x0f/0x1e/0x3c) stays. For chain 1 the register is 0x200 higher.
2. Filter bandwidth code of gain index 8 (section 6.2, fields LPF-A and LPF-B) = 3, 4, 5 for 20, 40, 80 MHz.
3. Table 4, 8-bit: offsets 0x01-0x03 = 8, 6, 4 and 0x3d-0x3f = 4, 6, 8 at 20 MHz; all six = 0 at 40 and 80 MHz.
4. If SROM `boardflags` has bit 15 set and bit 16 clear: new RX-to-TX sequence and width dependent delays (table 7, offsets 0x00 and 0x70;
   `data/10-table-writes.csv`, phase `width_setup`).

A complete list of everything that depends on the width, with tests: `20-radio-2069.md` 6.4.

### 5.5 Channel setup
1. TX filter/resampler and DAC rate registers **[radio]**. This ends with a read of PHY 0x601 and a write of the same value to PHY 0x1601 (chain 0 copied to
   all chains).
2. Power detector gain **[txpower]**.
3. For each used chain: PHY 0x73a + 0x200*n set 0x80, then PHY 0x725 + 0x200*n set 0x200. Same for all widths.
4. Gain-update sequences in table 7, offsets 0x30, 0xa0, 0x40, 0xb0, 0x50, 0xc0. There is one set for 20/40 MHz and another for 80 MHz. At 80 MHz only, first
   write table 0x14 (48-bit) offsets 0x30, 0x31, 0x32 = 0x960fd2, 0x860fc2, 0x860fd2, which are used by the events 0xb0-0xb2 [likely].
   All contents: `data/10-table-writes.csv`, phase `channel_setup`. Keep PHY 0x19e bits 1 and 0 set during this step and restore them after it.
5. PHY 0x371-0x376: per-channel values from the radio tuning table **[radio]**.
6. Primary 20 MHz sub-channel:

   | width | primary position | PHY 0x30f[15:14] | PHY 0x164 bit 4 |
   |---|---|---|---|
   | 20 | - | 0 | 0 |
   | 40 | lower / upper | 0 / 1 | 0 / 1 |
   | 80 | 1st / 2nd / 3rd / 4th from the bottom | 0 / 1 / 2 / 3 | unchanged (0 from width setup) |

7. PHY 0x31c, 0x31d, 0x31e, 0x31f = 0xff (2.4 GHz), 0xbf (5 GHz, 20/40 MHz), 0x100 (80 MHz).
8. Carrier-sense minimum-power thresholds from the stored noise of the channel: PHY 0x321, 0x324, 0x327, 0x32a, 0x32d, 0x330, 0x333, 0x336 and the offsets of the
   other chains in 0x910-0x913 and 0xb10-0xb13 **[gain]** (`30-rx-gain.md` 5.1 and 5.2).
9. 2.4 GHz CCK transmit filter: PHY 0x3a9 bits 6 and 11 and, by filter type, ten coefficient registers (see 5.6). The reference makes the same
   writes on 5 GHz, where no CCK is sent.
10. Optional: PHY table 0x11, 48-bit, offsets 0x000-0x1cf, holds chain phase corrections for transmit beamforming [use likely]. It is written only if the chip has more
   than one chain and the board value for the band (`rpcal2g`, or `rpcal5gb0`-`rpcal5gb3` by 5 GHz sub-band) is non-zero. Otherwise it is never written, by any
   step. A driver without transmit beamforming can leave it out.

### 5.6 CCK transmit filter
Needed on 2.4 GHz only. SROM/NVRAM `cckdigfilttype` = F selects the filter; F = 1 when it is missing.

| channel | PHY 0x3a9 bit 6 | PHY 0x3a9 bit 11 | coefficient set |
|---|---|---|---|
| 1-13 | bit 1 of F | bit 2 of F | bit 0 of F |
| 14 (2484 MHz) | 0 | 1 | 0 |

Other bits of PHY 0x3a9 are preserved. Coefficients, PHY 0x0ec to 0x0f5 in ascending order:

| set | values |
|---|---|
| 0 | 0xa94, 0x373, 0x005, 0xa93, 0x298, 0x004, 0xa52, 0x21d, 0x004, 0x080 |
| 1 | 0xb54, 0x290, 0x004, 0xa40, 0x290, 0x005, 0xa06, 0x240, 0x005, 0x080 |

## 6. Tables

### 6.1 Static tables
`data/10-static-tables.csv` holds 23 blocks. Load them in `load_order`, all from offset 0, with PHY 0x19e bit 1 set around the whole load.
Columns: load_order, table_id, width_bits, offset, value.

| order | id | elements | width |
|---|---|---|---|
| 1 | 0x01 | 128 | 16 |
| 2 | 0x02 | 38 | 8 |
| 3 | 0x04 | 256 | 8 |
| 4 | 0x03 | 256 | 32 |
| 5 | 0x05 | 22 | 32 |
| 6, 7, 8 | 0x40, 0x60, 0x80 | 128 | 16 |
| 9, 10, 11 | 0x41, 0x61, 0x81 | 128 | 32 |
| 12, 13, 14 | 0x42, 0x62, 0x82 | 128 | 16 |
| 15, 16, 17 | 0x40, 0x60, 0x80 | 128 | 16 |
| 18, 19, 20 | 0x47, 0x67, 0x87 | 64 | 32 |
| 21, 22, 23 | 0x48, 0x68, 0x88 | 64 | 32 |

Ids 0x4x, 0x6x, 0x8x belong to chains 0, 1, 2. Blocks 15-17 completely replace blocks 6-8, so 6-8 can be left out. The chain 2 tables are loaded on
2-chain boards too. The purpose of the single tables is [unknown].

### 6.2 Analog gain, filter and DAC words in table 7
These are read-modify-write operations for each used chain n.

**Gain word**, 25 bits, gain index i = 0..8: bits 15:0 at offset 0x142 + 0x10*n + i, bits 24:16 at 0x362 + 0x10*n + i.

| bits | field (ours) | init value |
|---|---|---|
| 5:3 | LPF-A bandwidth code | unchanged (index 8: section 5.4) |
| 8:6 | LPF-B bandwidth code | unchanged (index 8: section 5.4) |
| 16:9 | filter capacitor code 1 | C |
| 24:17 | filter capacitor code 2 | C |

C is the result of the radio's RC calibration **[radio]**; 0x80 is used when there is none. Write it to all nine indices.

**Receive filter words**, 25 bits, for the **receive** path only. Field 13:6 = first code, field 24:17 = C. Word 0 is used at 20 MHz, word 1 at 40 MHz and word 2 at 80 MHz [both: the RX IQ calibration selects them in this way]. All other fields keep the value
the hardware has after the reset. Note that for word 2 the **high** part has the lower offset [both]. Each part is one 16-bit access; the drivers do not read the result back. On the card the high part of word 2 reads 0 after the write, for both chains [measured]: see `20-radio-2069.md` 3.3.

| word | low 16 bits at | high 9 bits at | first code |
|---|---|---|---|
| 0 | 0x140 + 0x10*n | 0x360 + 0x10*n | (C * 0xdd) >> 8 |
| 1 | 0x141 + 0x10*n | 0x361 + 0x10*n | (C * 0xd7) >> 8 |
| 2 | 0x441 + 2*n | 0x440 + 2*n | (C * 0xd7) >> 8 |

**DAC buffer code** D (default 0xc, replaced by the calibration result): nine 6-bit fields per chain. Bit 5 of each field is preserved, bits 4:0 = D.
Base offset 0x3f0 (chain 0), 0x060 (chain 1), 0x0d0 (chain 2); add 0xb, 0xc, 0xe, 0xf (two fields each, bits 5:0 and 11:6) and 0xa (one field, bits 5:0).

### 6.3 RF sequences and other fixed writes
`data/10-table-writes.csv` holds all writes with fixed contents, in order. Columns: phase, write_order, condition, table_id, width_bits, offset, value.
In the `condition` column, `2g20` means 2.4 GHz with 20 MHz and so on.

Order of the table init:
1. Front-end control (6.4).
2. The modifications of 6.2, in the order gain word, DAC buffer, TX filter words 0, 1, 2.
3. Phase `table_init` of the CSV.
   - The write of 0x78 to table 7 offset 0x80 is made only if `boardflags2` bit 20 (2.4 GHz) or bit 21 (5 GHz) is set.
4. Table 0x10, 32-bit, offsets 0x4c4-0x5b6: `data/10-table-0x10.csv`.

The main sequences for reference (events / delays):
- RX to TX: 00 01 05 08 02 00 06 03 0f 04 00 35 0f 00 36 1f / 08 06 04 04 06 02 10 26 02 05 01 04 fa fa 02 01
- TX to RX: 04 03 06 02 00 05 01 08 2a 0f 00 0f 2b 1f 1f 1f / 01 08 04 01 02 02 03 04 06 04 0a 04 02 01 01 01
- reset to RX: 04 03 06 02 05 01 08 2a 2b 0f 1f.. / 0c 02 02 04 04 06 01 04 01 02 01..

### 6.4 Front-end control, table 0x0a
Table 0x0a maps RF states to the levels of the front-end control lines. Which method applies depends on SROM `boardflags3` and `femctrl`.

**Method A** (`boardflags3` bit 8 = 0). Front-end type = `femctrl`, sub-type = `boardflags3` bits 2:0. Missing variables count as 0.

Types 1, 2, 3, 5, 6 and every type above 11 (data of type 1): write 32 entries of 8 bits per used chain n at
offset 0x20*n from `data/10-frontend-table.csv` (columns: front_end_type, sub_type, core, table_0x0a_offset, value). Type 6 has data for sub-types 0, 1, 2; its
sub-types 3-7 use the data of sub-type 0. Extra steps, **after the table** unless the row says "before", from left to right as listed:

| type | sub-type | other registers |
|---|---|---|
| 1 | any | PHY 0x40a: set 0x100, before the table |
| 2 | 0 | pin setup S = 0, G = 0xa0; then GPIO bit 4 as in the pin setup |
| 2 | 1, 2 | pin setup S = 4, G = 0xa0 |
| 2 | 3 | PHY 0x417: clear 0x3ff0; ChipCommon 0x28: mask 0x0100000c = 0x01000004 |
| 2 | 4 | PHY 0x417: clear 0x3ff0; ChipCommon 0x28: set 0x0100000c; pin setup S = 2, G = 0x60 |
| 2 | 5, 6, 7 | PHY 0x40a: clear 0x100; ChipCommon 0x28: mask 0x01400090 = 0x01400010; pin setup S = 0, G = 0xa0 |
| 3 | any | PHY 0x40a: clear 0x100; PMU regulator control register 0: set 0x4; both before the table |
| 3 | 0, 1 | ChipCommon 0x28: mask 0x00fffffd = 0x10 |
| 3 | 5 | ChipCommon 0x28: mask 0x00fffffd = 0x30 |
| 5 | any | pin setup S = 8, G = 0xc0 |
| 6 | any | none |

"Pin setup S, G": PHY 0x40a set 0x100; PHY 0x414 = 0x555; ChipCommon 0x28 set 0x8; PHY 0x418[5:2] = S; PHY 0x40a set 0x200; then for the GPIO bits
in G: ChipCommon 0x64 (output) = 0, 0x68 (output enable) = 1, 0x6c (control) = 0.

Types above 11 also make the PHY 0x40a write of type 1.

Types 4 and 7-11: write 16-bit entries, one table for all chains, from `data/10-frontend-table-16bit.csv` (columns: front_end_type, sub_type, table_0x0a_offset,
value). No other registers. Write every offset 0x000-0x0ff (type 11: 0x000-0x2ff); the CSV lists only the offsets with a value of their own, the others get a default:
- type 4, sub-types 6 and 7: 4 if offset bit 4 is set, otherwise 9;
- all others: 0.

Type 7 has two value sets: `internal_pa` if the first band brought up (2.4 GHz on a dual-band card) has an internal PA (7.4), otherwise `other`. The set is not
changed later. Offsets from 0x100 up, where method B keeps chain 1, are not written for types 4 and 7-10 in this PHY revision, so these types are unlikely on a
2-chain board; if the target board reports one of them, compare the table with a dump from the running reference system.

Type 0: table 0x0a is not written at all.

**Method B** (`boardflags3` bit 8 = 1). Table 0x0a is written as 16-bit entries that are computed from the SROM arrays `swctrlmap_2g`, `swctrlmapext_2g`,
`swctrlmap_5g`, `swctrlmapext_5g` (five 32-bit words each). Chain 0 has 256 entries at 0x000-0x0ff; chain 1 has 64 entries at offsets
0x100-0x10f, 0x110-0x11f, 0x120-0x12f, 0x130-0x13f. Offset bits:

| bit | meaning |
|---|---|
| 0, 1, 2, 3, 5 | RF state bits |
| 4 | band, 0 = 2.4 GHz, 1 = 5 GHz; selects the SROM arrays |
| 6, 7 | further state bits, chain 0 only |

An entry is 10 bits wide: bits 7:0 from `swctrlmap`, bits 9:8 from the low two bits of the same byte position in `swctrlmapext`. "Word w, byte k"
below selects both. Missing SROM arrays count as 0. Inputs:
- H (transmit alternative): 5 GHz: `txswctrlmap_5g`; 2.4 GHz: 0 if `txswctrlmap_2g` is 0 or missing, otherwise bit (channel - 1) of
  `txswctrlmap_2g_mask` (0x3fff when missing). On 2.4 GHz the table is written again when a channel change alters H.
- L (external LNA): `boardflags` bit 12 for 2.4 GHz entries, bit 28 for 5 GHz entries.
- X: PHY 0x40a bit 9 at the time of writing. Chain 0 on 2.4 GHz shares its states with another radio (Bluetooth [likely]): offsets with bit 7 = 1 are
  the shared states. With X = 0 its offsets with bit 7 = 0 are all written as 0, so X must be 1 for normal 2.4 GHz operation with this method.

Own states, for chain n. They exist for chain 1; for chain 0 on 5 GHz; and for chain 0 on 2.4 GHz only if X = 1. Bit 7 must be 0. Bits 5 and 6 are ignored:

| state bits 3,2,1,0 | word | byte |
|---|---|---|
| 1001 (transmit [likely]) | 0 | n, or n + 2 if H is not 0 |
| 0010 | 1 | n + 2*L |
| 0011 (receive variants [likely]) | 2 | n + 2*L |

Shared states, chain 0, 2.4 GHz, bit 7 = 1. Bits 0, 3 and 5 are ignored:

| condition | word | byte |
|---|---|---|
| bit 6 = 1, and not (X = 1 and bit 1 = 1) | 3 | 2 |
| otherwise, X = 1 and bit 2 = 1 | 3 | 0 |
| otherwise | 3 | L |

Every other entry is 0.

Last of all, in both methods: if `boardflags` bit 0 (Bluetooth coexistence) is set, set ChipCommon 0x28 bit 24. So the order on the target board (type 2, sub-type 1)
is: table 0x0a, pin setup S = 4, G = 0xa0, ChipCommon 0x28 bit 24. [both]

### 6.4.1 What the entries and the lines do (type 2, sub-type 1, our board)
The table contents are certain and equal in both drivers. Neither driver describes the lines, so **all meanings below are [likely]**: they follow from the pattern of the
table, from the same pattern in the other front-end types, and from the override register at the end.

**Table offset** = 0x20 * chain + state. Bits of the state:

| bit | meaning |
|---|---|
| 0 | transmit/receive switch: 1 = transmit side. During reception 1 is the attenuated state of `30-rx-gain.md` |
| 1 | receiver on |
| 2 | state of another user of the antenna, probably Bluetooth. Here it makes no difference in the receive entries, and no transmit entry has it set |
| 3 | transmitter (amplifier) on |
| 4 | band: 0 = 2.4 GHz, 1 = 5 GHz |

**Entries**:

| State | 2.4 GHz: offsets, chain 0 / chain 1 | Value, chain 0 / 1 | 5 GHz: offsets, chain 0 / chain 1 | Value, chain 0 / 1 |
|---|---|---|---|---|
| transmit | 0x09 / 0x29 | 0x01 / 0x80 | 0x19 / 0x39 | 0x02 / 0x41 |
| receive, normal | 0x02, 0x06 / 0x22, 0x26 | 0x04 / 0x30 | 0x12, 0x16 / 0x32, 0x36 | 0x04 / 0x46 |
| receive, attenuated | 0x03, 0x07 / 0x23, 0x27 | 0x00 / 0x20 | 0x13, 0x17 / 0x33, 0x37 | 0x00 / 0x42 |
| idle: all others | | 0x00 / 0x00 | | 0x00 / 0x40 |

So there is exactly **one transmit entry per chain and band**: 0x09, 0x19, 0x29, 0x39. Combinations that make no sense, such as transmitter and receiver on together, hold the idle value.

**Output lines** (bits of the value):

| Chain | bit | on in | does |
|---|---|---|---|
| 0 | 0 | transmit 2.4 GHz only | 2.4 GHz power amplifier on; probably also moves the antenna switch to transmit |
| 0 | 1 | transmit 5 GHz only | the same for 5 GHz |
| 0 | 2 | normal receive, both bands | external LNA on, with the antenna switch on receive. Off in the attenuated state |
| 1 | 7 | transmit 2.4 GHz only | 2.4 GHz power amplifier on, as above |
| 1 | 0 | transmit 5 GHz only | 5 GHz power amplifier on, as above |
| 1 | 5 | receive 2.4 GHz, normal and attenuated | 2.4 GHz receive path, antenna switch |
| 1 | 4 | normal receive 2.4 GHz only | 2.4 GHz external LNA on |
| 1 | 1 | receive 5 GHz, normal and attenuated | 5 GHz receive path, antenna switch |
| 1 | 2 | normal receive 5 GHz only | 5 GHz external LNA on |
| 1 | 6 | every 5 GHz entry, also idle | band, not transmit: a switch between the bands on this chain, which also shares its antenna with Bluetooth |
| 0: 3-7, 1: 3 | | never | not used |

[unknown]: which pin of the chip and which input of the front-end parts each line reaches, and the polarity at the part. No line is on in every receive or every transmit state of chain 0, so its antenna switch
has no line of its own that could be recognised; it must be tied to bits 0, 1 or 2.

**GPIO levels** [measured, in reception]: ChipCommon 0x60 reads 0x0085 on 2.4 GHz (lines 0, 2 and 7 high) and 0x8045 on 5 GHz (lines 0, 2, 6 and 15 high), the same in every reading. Lines 6, 7 and 15 change with the band, although the
pin setup gives line 7 the output level 0. So some GPIO lines carry front-end signals. They probably belong to chain 1, because only its entries differ between the bands in reception [likely]. Which line carries the entry 0x04 of
chain 0 is [unknown]; line 0 is a candidate, since it is high on both bands. Line 2 is the throttle input of `50-core-bringup.md` 12.4.

**PHY 0x418 bits 1:0 override the front-end between Wi-Fi and Bluetooth**, apart from the field S in bits 5:2. One driver sets both to 0 (no override) in its periodic work if `boardflags` bit 22 is set, as on this board, and if
the chain that shares its antenna with Bluetooth is in use; bit 1 alone and bits 1 and 0 together are the two forced states [likely: bit 1 = override on, bit 0 = Bluetooth]. 0 is also what the target card holds without any write
(0x418 = 0x0010 after the pin setup [measured]). The shared chain is chain 1 here, because `boardflags2` bit 23 is clear; with that bit set it would be chain 0. Nothing has to be written; include the bits in a check of the register.

**Can the amplifiers be kept off while the driver only receives?** Yes [likely, not tested]: after section 6.4 write the idle value into the four transmit entries:

| offset | 0x09 | 0x19 | 0x29 | 0x39 |
|---|---|---|---|---|
| value to keep the amplifier off | 0x00 | 0x00 | 0x00 | **0x40** (not 0: bit 6 is on in every 5 GHz entry) |
| value for transmission | 0x01 | 0x02 | 0x80 | 0x41 |

- Reception does not use these entries: every receive state has other offsets, and those keep their values.
- Rewriting single transmit entries at run time is known to work: for another PHY revision both drivers replace 0x29 and 0x39 (by
  other values than the idle ones) for the time of a detector or temperature measurement and restore them [both]. They do it with the MAC
  suspended and PHY 0x19e bit 1 set. Do the same, and read the entries back.
- The table is written in every full PHY init and not at a channel or band change. So the change has to be repeated after every PHY init, before the MAC is enabled.
- Neither driver has such a receive-only mode. This is our construction.

**Second means: PHY 0x73e (chain 1: 0x93e)** forces the front-end states, whatever the sequencer does [both for the use, likely for the single bits]: bit 12 = take the amplifier state from bits 5:4; bit 10 = take the switch state from bits
7:6 (bit 6 = 1: attenuated, i.e. transmit side; bit 7 is never set by either driver); bit 11 belongs to a third group with bits 3:0, probably the external LNA [likely]. Both drivers set bit 12 with bits 5:4 = 0 during the RX IQ and TX IQ calibrations, and use 0x1c00 in 7.2 step 5 to hold the amplifiers off.
For a receive-only driver bit 12 alone (0x1000) would be the matching setting. Do not use 0x1c00 for that: it also fixes the switch, and reception would suffer.
7.2 step 5 leaves this register at 0, and the temperature reading and the TX IQ calibration replace it while they run, so it must be checked and set again after them. The table entries are the more durable of the two.

**The microcode writes this register too**, for all chains at once [microcode]:
- 0 each time it starts. A value written before the microcode start is lost.
- In its sleep and wake path, and for Bluetooth coexistence: it changes bit 12 and clears bits 5:4, or writes the whole register. Neither happens while the MAC is kept awake and coexistence is off [likely].
- It sets bits 10 and 6 (switch to the attenuated side) when a level reaches a limit, and leaves 0xDEAD in shared memory 0x184 as a mark. The limits are in shared memory 0x182, for bits 13:7 of the PHY register named in 0x180,
  and in 0x186, for a level the microcode measures. With the values of section 5 step 7 the first limit cannot be reached, because a 7-bit field is never 500, and the second (50) is not expected [likely].
  With 0 in 0x182 every value reaches the limit. So write these words before the MAC runs, and if reception is weak look for 0xDEAD in 0x184.
So set bit 12 only after the microcode start, read it back regularly, and do not count on it as the only barrier.

**What this does not do.**
- It does not stop a transmission. The chip's own output stage would still work and a small part of the signal would leak out of the antenna; how much is [unknown]. An empty address match table and
  no transmit DMA remain the real protection (`50-core-bringup.md` 11.8); this is a second barrier behind them.
- **Before any transmission the original values must be back, before the idle TSSI measurement and with closed loop off.** With the amplifier off the detector sees no power: closed loop would then raise
  the gain to its maximum, and restoring the entries in that state would send at full power, far above the target [our conclusion]. An idle TSSI taken with the amplifier off is not valid either [likely].
  The safe order is: restore the four entries and PHY 0x73e, then the whole channel set-up with idle TSSI, then the checks of `40-txpower-cal.md` 6.5.

Test on the card: receive with the original table and with the changed one, on both bands and with each chain alone. Level and frame count must be the same.

### 6.4.2 Selection of the type, and chain 0 in all types
**Selection** [both]. Type = `femctrl` (SROM word 0x55 bits 15:11), sub-type = `boardflags3` bits 2:0, method = `boardflags3` bit 8. Nothing else has a part in it: not the board type 0x0117, the board revision, the SROM revision, the antenna
switch type, `boardflags` or `boardflags2`. The card holds 0x1101 in word 0x55 and `boardflags3` = 0x00000001 [measured], so type 2, sub-type 1, method A is certain. The table is not changed later for this type.

**Chain 0 on 2.4 GHz in the tables of all types** [both], as an aid for comparisons. Offsets: 0x02 and 0x06 normal receive, 0x03 and 0x07 attenuated receive, 0x09 transmit. Two values mean "first / second offset".

| type, sub-type | 0x02 / 0x06 | 0x03 / 0x07 | 0x09 | idle |
|---|---|---|---|---|
| 1; 2.0; **2.1 (our board)**; 5; above 11 | 0x04 | 0x00 | 0x01 | 0x00 |
| 2.2, 2.3, 2.4 | 0x04 / 0x06 | 0x06 | 0x07 | 0x06 |
| 2.5 | 0x07 / 0x03 | 0x02 / 0x03 | 0x01 | 0x03 |
| 2.6, 2.7 | 0x07 / 0x00 | 0x02 / 0x00 | 0x01 | 0x00 |
| 3.0, 3.1, 3.4, 3.7 | 0x00 | 0x00 | 0x00 | 0x00; the band bit seems to have another meaning in these types |
| 3.2, 3.3 | 0x03 | 0x02 | 0x24 | several |
| 3.5 | 0x03 | 0x02 | 0x0c | several |
| 3.6 | 0x01 / 0x02 | 0x02 | 0x2c | 0x02 |
| 6.0, 6.2 and its copies | 0x06 | 0x02 | 0x01 | 0x00 |
| 6.1 | 0x02 | 0x06 | 0x05 | 0x00 |

Types 4 and 7-11 have one table for all chains, so their values are not entries of chain 0 alone; see the CSV.

So other types do have other bits than 0x04 in this entry: 0x06, 0x07, 0x03, 0x02 and 0x01. Within type 2 every normal receive entry at 0x02 has bit 2 set; sub-types 5 to 7 add bits 0 and 1. **These values must not be tried on our board**: here bits 0
and 1 are on only in transmit entries, so they probably turn on amplifiers. For the values that are safe in a receive-only test see `30-rx-gain.md` 7.6.

**Third chain.** The tables have data for a third chain as well (for sub-type 1 the same as for chain 0). They are written only for chains in use, so not on this board.

**Pins.** Neither driver says which pin carries which line [unknown]. What can be said:
- PHY 0x40a bits 8 and 9, PHY 0x414 and ChipCommon 0x28 bit 3 belong to the pin setup and are all set as in the drivers. By its use the pin setup is for chain 1, the chain that shares its antenna with Bluetooth [likely].
- For PHY revision 0 the same step gives the GPIO lines 5, 6 and 7 to the PHY instead of driving 5 and 7 low [one driver]. So lines 5 to 7 are tied to the shared chain, which is chain 1 here [likely], and not to chain 0.
- On the card ChipCommon 0x60 reads 0x0085 on 2.4 GHz and 0x8045 on 5 GHz, with 0x64 = 0, 0x68 = 0x00a0 and 0x6c = 0 [measured]. Line 7 is high on 2.4 GHz although its output level is 0, so the front-end function overrides the GPIO function
  there [our conclusion]. Chain 0 sends the same value on both bands, so its line must be one that does not change: of the lines that can be read only 0 and 2 are high on both, or it uses a pin that cannot be read.
- ChipCommon 0x28 bit 24 is set for Bluetooth coexistence on this board, by both drivers, and bit 3 by the pin setup. 0x01000008 on the card is therefore the value the drivers work with. What the two bits connect is [unknown].
- PMU chip control 1 reads 0x00000210 on the card. Bit 4 is set by both drivers. Bit 9 is not written by either of them for this chip; it comes from the reset or from the computer's firmware [unknown]. Bit 23 is clear.
- A general pin selection for serial port, debug port and similar functions exists in one driver. It runs only when a board variable asks for it, which SROM revision 11 cannot hold. The debug port through PHY registers is used for diagnosis only.
  The coexistence GPIO lines need `boardflags` bit 14, which is clear. The LED fields are blank. So no second user of a line of chain 0 was found.

## 7. Chains

### 7.1 Registers
| PHY | field | meaning |
|---|---|---|
| 0x00b | 2:0 | number of chains in the chip |
| 0x160 | 2:0 | RX chain mask of the baseband |
| 0x401 | 2:0 | TX chain mask of the RF sequencer |
| 0x401 | 6:4 | RX chain mask of the RF sequencer |
| 0x401 | 14:12 | chains that the sequencer may switch; 7 while chains are changed [meaning likely] |

These masks hold for all frame formats; no separate mask for CCK was found.

**The microcode can change the RX masks too** [microcode]. If HOSTF3 (shared memory 0x62) bit 7 is set, it writes the mask in shared memory 0x18d2 to PHY 0x160[2:0] and 0x401[6:4]: 1 (chain 0 alone) when it wakes up for a beacon,
and 7 afterwards, which is not our mask 0x3. The driver that has this mode uses it only on newer 802.11 cores [likely]. Keep HOSTF3 bit 7 clear.

### 7.2 Changing the chain masks
Do this in a full init if the RX mask or the mask of used chains differs from `(1 << PHY 0x00b[2:0]) - 1`. On the target board both masks are always 0x3
(section 2), so it is needed at every init if PHY 0x00b[2:0] reads 3, and not needed if it reads 2. It reads 3 on the target board [measured]. The MAC must be stopped for the whole procedure.

1. Save PHY 0x401, 0x400 and 0x6d8.
2. PHY 0x16d8 = 0xffff (all chains). Wait 10 us.
3. PHY 0x160[2:0] = RX mask. PHY 0x401[6:4] = RX mask.
4. PHY 0x401[14:12] = 7. PHY 0x401[2:0] = 0. PHY 0x400 set 0x1.
5. Run the sequencer with the PAs held off:
   (in this step "each chain" means each chain n of the new RX mask)
   - internal PA on this band (7.4): each chain PHY 0x720 + 0x200*n set 0x2, PHY 0x728 + 0x200*n clear 0x2;
   - each chain PHY 0x73e + 0x200*n = 0x1c00; PHY 0x406 set 0x8; PHY 0x406 clear 0xf000;
   - run RX to TX, then TX to RX (4.2);
   - internal PA: each chain PHY 0x720 + 0x200*n clear 0x2;
   - each chain PHY 0x73e + 0x200*n = 0; PHY 0x406 clear 0x8.
6. PHY 0x401[2:0] = TX mask. PHY 0x401[14:12] = saved field. PHY 0x400 = saved value.
7. PHY 0x16d8 = saved value of 0x6d8.
8. Receiver gain control must be updated for the new chains if it was already running **[gain]**. This means only the adaptive gain reduction of `30-rx-gain.md` section 8: if it is active for the channel, its registers are written again. If it is
   not used, there is nothing to do here.

**Not only at an init.** Both drivers run the same procedure also while operating, each time the usable transmit or receive chains change, with the MAC suspended by the procedure itself [both]. Examples: one chain alone because of heat, and calibrations of a single
chain. In the state "only chain 0 may transmit" PHY 0x401[2:0] is therefore 1, not 3. For the first transmission with one chain: run it with TX mask 1 and RX mask 3.

**Receive mask 1 or 2.** Any non-empty part of the existing chains is accepted [both]. Beyond the steps above nothing else is set for it: no gain table, no CCA register, no host flag [both]. What follows indirectly:
- Steps that are done "for each chain" afterwards (gain, clip levels, carrier sense threshold, noise) leave out a chain that does not receive [one driver]. So after going back to two chains, run the channel setup again, or keep writing both.
- **Start with both chains, reduce the mask later** [our advice]. What needs a receiving chain, or leaves out the others:

  | Step | Chains | A chain that does not receive |
  |---|---|---|
  | converter calibration (`20-radio-2069.md` 4.3) | receive mask [both] | never finishes [measured]. It is not made up for when the chain is switched on later [both] |
  | temperature (`40-txpower-cal.md` 10.3) | receive mask [both] | constant wrong reading [measured] |
  | channel setup: part of the radio settings, filter settings, the three table 7 words of the chain, gain and clip levels | receive mask [one driver] | keeps the values of an earlier channel, or none |
  | channel setup **for transmitting**: loading the TX index, cap P 0x643, detector bits P 0x072 | receive mask [one driver] | the same. So a chain that only transmits is not set up correctly by a channel change |
  | noise measurement, signal strength | receive mask [one driver] | no meaning |
  | I/Q calibrations (`40-txpower-cal.md` 8.2, 8.3) | all: both drivers switch to all chains and back [both] | - |
  | idle TSSI (`40-txpower-cal.md` 8.4) | all existing chains, **without** changing the receive mask [one driver] | whether the reading is right then is [unknown]. Measure with mask 3 |
  | VCO calibration, CCA reset, tables | common to all chains | no influence known |

  No other step of the PHY start or the channel change was found that waits for a single receive chain.
- Noise and signal strength of the other chain mean nothing and must be skipped (`30-rx-gain.md` 6 and 7).
- The own HT and VHT capabilities and the supported rates must be reduced to one stream, otherwise an access point sends two streams that cannot be decoded.
- The microcode changes the receive chains only with HOSTF3 bit 7 (7.1) [microcode].

**Transmit mask 2, chain 1 alone.** Accepted in the same way [both]. The PHY needs nothing more for it: no register, table or GPIO that depends on "chain 1 without chain 0" was found in either driver. Both use it: the calibration with 16 frames
per chain (`40-txpower-cal.md` 4.4.1) sends with chain 1 alone, with PHY 0x401[2:0] left at 3 and the chain chosen by the header. That it works on this board has not been measured.

### 7.3 Interference mitigation switches
These belong to the optional interference mitigation of `30-rx-gain.md` section 8. Board variable `interference`, used for both bands, is a bit mask; a missing
variable means 7 for this PHY revision. E1 = 1 if bit 1 or bit 4 is set; E2 = 1 if bit 2 or bit 4 is set. So the reference runs with E1 = E2 = 1 by default.

**Recommendation: leave it off at first.** This equals `interference` = 0, which the reference supports: E1 = E2 = 0 everywhere and no detector setup.

| item | writes |
|---|---|
| E1 switch | each chain: PHY 0x728 + 0x200*n bits 13:11 = E1, PHY 0x721 + 0x200*n set 0x4000. Then once: PHY 0x550 clear bit 0 |
| E2 switch | each chain: PHY 0x729 + 0x200*n bit 12 = E2, PHY 0x721 + 0x200*n set 0x1000; if E2 = 1 also radio 0x033 + 0x200*n bits 15:12 = 4 |

| when | action |
|---|---|
| section 5 step 3 | if E1 = 1: E1 switch, then detector setup. If E2 = 1: E2 switch. Section 5.1 then turns both switches off again; the detector setup stays |
| 5.3 row 24 | E1 switch with E1 = 0, whatever the setting |
| 5.2 step 10 | E1 switch and E2 switch with their real values |

Detector setup (default values, `interference` bit 4 = 0):
- each chain: radio 0x045 + 0x200*n set 0x80; radio 0x049 + 0x200*n clear 0xffc0;
- PHY 0x550: clear 0x1, set 0xffc (one write); PHY 0x551: low byte = 0xff;
- PHY 0x552, 0x553 = 0x1; 0x554, 0x555 = 0x3e8; 0x556, 0x557 = 0x1f4; 0x558 = 0xb8d8, 0x559 = 0x5.

### 7.4 Internal or external PA
A band has an **internal PA** if `extpagain2g`/`extpagain5g` = 2, or if `epagain2g`/`epagain5g` = 2. Any other value means an external PA; missing variables count as 0.

## 8. Open questions
1. Mostly settled, measured on hardware (all values: `50-core-bringup.md` 16.1). Radio revision 4, PHY type 11 revision 1. Board data revision 11 with `femctrl` = 2,
   `boardflags` = 0x10401001, `boardflags2` = 0x00000002, `boardflags3` = 0x00000001, `epagain2g/5g` = 0, `pdgain2g/5g` = 16, `tworangetssi2g/5g` = 0. So on this card:
   - 6.4: method A, type 2, sub-type 1: pin setup S = 4, G = 0xa0. `boardflags` bit 0 is set, so ChipCommon 0x28 bit 24 is set after the table.
   - 6.4, L: an external LNA on both bands (`boardflags` bits 12 and 28); this input belongs to method B, which is not used.
   - 7.4: external PA on both bands. Section 5 step 9: PHY 0x164c is not written.
   - 5.2 step 10: `pdgain5g` is 16, so table 7 offset 0x18e is written.
   - The steps that need `boardflags` bit 15, or `boardflags2` bit 20 or 21, do not apply.
   `extpagain2g/5g`, `cckdigfilttype` and `interference` have no source in board data revision 11; their defaults apply (`50-core-bringup.md` 3.4).
2. Settled: PHY 0x00b[2:0] reads 3 on the target board, so 7.2 runs. Two chains are used.
3. Meaning of the single bits of PHY 0x19e, apart from the required use of bits 0 and 1.
4. 6.4 method B: one further input bit is taken from a status register that does not exist in PHY rev 1 (register number 0xffff is read, bit 1). If it
   read as 1, the transmit state of chain 0 would be empty; the tables above assume 0. Who sets PHY 0x40a bit 9 with method B is also open.
5. Mostly settled: purpose of the shared-memory words 0x180-0x186 (6.6). Open: the unit of the limit in 0x186, and values other than the defaults.
6. Purpose of the static tables and of table 0x10.
7. The exact meaning of the 0x1000 broadcast bit is inferred from its use; verify it on hardware by reading back 0x73e, 0x93e and 0xb3e.
8. Meaning of IOCTL bits 9:8.
