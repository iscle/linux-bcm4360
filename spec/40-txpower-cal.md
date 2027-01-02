# 40 - Transmit power control and PHY calibration (AC PHY rev 1)

Scope: chip 0x4360 rev 3, 802.11 core rev 42, PHY type 11 rev 1, radio 0x2069 rev 3 or 4.
Notation: `P 0x...` PHY register, `R 0x...` radio register, `T t:o` PHY table t offset o, `M 0x...` MMIO.
Per-core registers are given for core 0. PHY: add 0x200 per core. Radio: add 0x200 per core. `x[a:b]` is a bit field.
`n` = core number 0..2. Power unit everywhere: **quarter dBm** (qdBm) unless stated. Board fields use the names of `data/50-srom-fields.csv`.
Everything is read from the binary unless marked [likely] or [unknown]. [both] = confirmed in a second, independent driver for the same hardware.
[one driver] = found in only one of the two. [microcode] = read from the behaviour of the microcode.

## 1. Safe starting configuration (do this first)

Goal: transmit something with no calibration data, no closed loop and no risk of overdriving the amplifier.

1. Load the TX gain table for the band (section 3) into T 0x20.
2. Keep closed-loop power control off: P 0x070[15:13] = 0.
3. Keep PA predistortion off: per core P 0x678[0] = 0, also [2] and [3] = 0.
4. Select one fixed, low-power gain index per core and load it by the fixed-index procedure (section 3.3).
   Index 0 is the highest power, 127 the lowest. Start at 100 or above and lower it only while measuring.
   This number is our advice, not a vendor value. The vendor's default starting index before closed loop is 20 for radio revision 4 (4.2 step 3).
5. Zero the TX IQ and LO coefficients: T 0x0c:(0x60..0x62)+4n and T 0x0c:(0x70..0x72)+4n = 0.
6. Zero the RX IQ coefficients: per core P 0x6a0 = 0, P 0x6a1 = 0. Zero means unity gain and no phase correction.
7. Use one TX chain and a legacy rate first.

Everything else here (idle TSSI, closed loop, IQ/LO calibration, RX IQ, PAPD) improves quality or power accuracy.
It can be added in this order: TX IQ/LO, RX IQ, idle TSSI, closed loop. PAPD last, or never.
When closed loop is first enabled, give it a low target: 20 qdBm (5 dBm) is the lowest target the vendor uses for closed loop.
**A fixed index cannot be bounded in dBm from this document.** Output then depends on the board's amplifier, band and temperature, and no limit is
enforced. Use it only into a dummy load or a shielded set-up, or with a power meter. See 6.5 before transmitting on air.

## 2. Preconditions for any calibration

| Condition | How |
|---|---|
| MAC suspended | M 0x120[0] = 0. Wait for it before touching the PHY |
| Air reserved | M 0x160 = 0x0001002e, then M 0x164 (16 bit) = duration in us. This is SHM 0xB8: the microcode sends a CTS-to-self at the next MAC suspend, which keeps other stations quiet. It is a transmission, so leave this step out while the driver only receives (`50-core-bringup.md` 11.8) |
| Closed loop off | P 0x070[15:13] = 0. Save the current index first (section 4.4) |
| Receiver deaf | section 2.1 |
| Gated PHY clock forced on | while loading an index and while measuring temperature |
| Not scanning | the vendor never calibrates during a scan or an off-channel stay; it retries 1000 ms later |

Reservation times used by the vendor (us): TX IQ/LO step 4400, RX IQ 9500, idle TSSI 1550, VCO 300, first step 4000,
PAPD 5000, 8000 or 12000, everything in one go 29000.

### 2.0 Number of chains: two on this board
P 0x00b[2:0] gives the number of chains in the chip. For chip 0x4360 with board type 0x0117 or 0x0137 the vendor ignores it and uses **2**, whatever the register says.
The active-core mask is then 0x3. Decide this once at attach, before any per-core loop, and use the same number everywhere.

Consequences for this document. "Each core" and "active cores" always mean cores 0 and 1 here:

| Topic | On this board |
|---|---|
| Registers of core 2 (PHY + 0x400, radio + 0x400) | not written by power control or calibration. Spec 10, section 7, handles the mask registers |
| T 0x80, T 0x82 and the other core 2 tables | not written |
| T 0x0c and T 0x07 entries with n = 2 | not written |
| T 0x21 | bits 23:16 = 0 |
| Targets, rate limits, "smallest over the cores" (section 6) | only cores 0 and 1. A core 2 value from the SROM must not take part |
| Engine commands (8.2) | only core codes 8 and 9 in P 0x380[15:12] |
| P 0x401 masks during calibration | 0x3 |
| Temperature (section 10) | divide by 2; G_2 is not used |

- Do not poll, measure or average core 2: an absent chain gives no useful tone, TSSI or I/Q power.
- Do not use the PHY all-core write (register + 0x1000) in calibration code. It would also reach core 2.
- The common radio block (0x8xx) and R 0x548-0x54c, 0x40b lie in the address range of other cores but are shared. They must still be written.

### 2.1 Deaf mode
Reference-counted; nested users only count up and down.

Enter:
1. P 0x140[2:0] = 4.
2. Clear bit 4 in P 0x2ed, 0x2f1, 0x2f5, 0x2f9.
3. Per core set P 0x6d4[14].
4. P 0x339 = 0.
5. Reset CCA (the same CCA reset as in the channel change, see spec 20). Repeat this on nested entries too.

Leave:
1. P 0x140[2:0] = 7 at 2.4 GHz, 6 at 5 GHz.
2. Set bit 4 in P 0x2ed, 0x2f1, 0x2f5, 0x2f9.
3. Per core clear P 0x6d4[14].
4. P 0x339 = 0x0fff, a constant (`10-phy-init.md` 4.3).

### 2.2 Table access while calibrating
Set P 0x19e[1] before accessing T 0x0c, 0x0e, 0x07, 0x20 and restore its old value afterwards.

## 3. TX gain

### 3.1 TX gain table, T 0x20
128 entries, 48 bit each. Loaded at every band change. Files, all with the same columns:

| File `spec/data/` | Use |
|---|---|
| `40-txgain-2g-extpa-r3.csv` | 2.4 GHz, external PA, radio rev 3 |
| `40-txgain-2g-extpa-r4.csv` | 2.4 GHz, external PA, radio rev 4 |
| `40-txgain-2g-extpa-r4-fem1.csv` | same, if boardflags3[6:4] = 1 |
| `40-txgain-2g-intpa.csv` | 2.4 GHz, internal PA, radio rev 3 and 4 |
| `40-txgain-5g-extpa-r3.csv` | 5 GHz, external PA, radio rev 3 |
| `40-txgain-5g-extpa-r4.csv` | 5 GHz, external PA, radio rev 4 |
| `40-txgain-5g-intpa.csv` | 5 GHz, internal PA, radio rev 3 and 4 |

**Internal PA** is a property of each band, and is the same test everywhere in this document (and in spec 10, 7.4). A band has an internal PA if either
of these board values is **2**; any other value, or a missing one, means external PA:

| Board value | Where it is in the SROM |
|---|---|
| `epagain2g`, `epagain5g` | SROM revision 11 and up: fem_2g_extpa_gain, fem_5g_extpa_gain (words 0x55, 0x56) |
| `extpagain2g`, `extpagain5g` | SROM revisions 8 to 10 only |

Testing fem_*_extpa_gain alone is therefore enough on a revision 11 SROM. Test both if the values come from NVRAM text. Mainline b43 (N PHY) and
brcmsmac read value 2 the same way. No step in this document depends on the raw value in any other way.

Columns: `index`; `word0..word2` = the three 16-bit words as written to the table, lowest first; then the decoded fields.

### 3.2 Entry format
Bytes b0 (lowest) to b5:

| Field | Bytes | Destination when the index is applied |
|---|---|---|
| bbmult (baseband multiplier) | b0 | T 0x0c:0x63+4n and T 0x0c:0x73+4n |
| gaincode_a | b2:b1 | T 0x07:0x100+n |
| gaincode_b | b4:b3 | T 0x07:0x103+n |
| gaincode_c | b5 | T 0x07:0x106+n |

With the internal PA tables only: if the board supplies a PA gain code for the band, it replaces b2 in all entries.
That board field is not in the SROM field list. Treat it as absent.

### 3.3 Fixed-index procedure
1. P 0x070[15:13] = 0.
2. Save P 0x19e[1], then set it.
3. For each active core read entry T 0x20:index, split it as above and write the five destinations.
4. Restore P 0x19e[1].
5. Only if PAPD is in use (section 9): apply the PAPD gain offset.

## 4. Closed-loop power control

### 4.1 Registers

| Register | Bits | Meaning |
|---|---|---|
| P 0x070 | 15:13 | all 1 = closed loop on, all 0 = off. Three functions, **not one bit per chain** (4.4.1) |
| | 14 | also used alone while an index is loaded |
| | 12 | load strobe for the initial index. Used only in 4.3; no other step sets, clears or reads it [both]. 0 after a reset [measured] |
| | 11 | cleared at set-up |
| | 10 | set at set-up |
| | 8 | cleared for radio rev 3, **set for radio rev 4 and 8** |
| P 0x071 | 7:0 | TSSI sampling delay |
| | 10:8 | 4. Base 2 logarithm of a number of frames, so 16 frames [likely] (4.4.1) |
| P 0x072 | 0, 14 | set at set-up |
| | 2 | set for idle TSSI |
| P 0x075 | 15:0 | 0x502c, only with two-range TSSI (see below) |
| P 0x397 | 7:0 | optional board value, write only if nonzero |
| P 0x640 (per core) | 14:8 | read: index now in use, see 4.3 for the time before the first frame |
| | 15 | read: the estimate in 7:0 is valid [both]. 0 = no reading yet (4.4.1) |
| | 7:0 | read: estimated power, qdBm, signed [both]. With an adjustment, probably the offset of the frame [likely: the N PHY in mainline has the same pair of registers and calls this one adjusted] |
| P 0x642 (per core) | 8, 7:0 | read: a second power estimate, signed; bit 8 = valid [both]. Probably the one **without** the adjustment [likely, as above; an earlier version called it the corrected one] |
| | 9 | [unknown]; 1 together with bit 8 in both readings so far [measured]. No driver uses it (4.4.1) |
| P 0x641 (per core) | 7:0, 15:8 | detector limits, lower and upper [likely]; 0x7f80 as a whole (see 4.2 step 8) [both] |
| P 0x643 (per core) | 7:0 | power cap of the core, qdBm; **0x7f = no extra cap** (see 4.2 step 5) |
| P 0x644 (per core) | 6:0 | initial index |
| P 0x645 (per core) | 9:0 | idle TSSI, signed |
| P 0x646 (per core) | 7:0 | target power, qdBm |
| P 0x648 (per core) | 9:0 | read: detector reading, signed, same scale as P 0x645. Both drivers use it for diagnosis only. **It has no valid bit, and it reads 0 before the first sample** [measured], which is no detector value. Use it only if P 0x640[15] = 1 (4.4.1) |
| P 0x64c (per core) | 9:0 | second idle TSSI, two-range only |

"Two-range TSSI" always means: fem_*_tssi_two_range is set **and** the band has an internal PA. With an external PA the SROM bit has no effect.

### 4.2 Set-up after a band or channel change
1. Set P 0x072[0]. Clear P 0x070[15]. Set P 0x070[8] per the radio revision. Set P 0x072[14].
2. Two-range TSSI only: program P 0x075.
3. Load the initial index for every core (4.3). **Default 20 for radio revision 4, this board, on both bands**; 50 for radio revision 3 [both]. An earlier version gave 50 for all. A board variable could replace it, but SROM revision 11 cannot hold one.
   Index 20 is strong: in the 5 GHz table of revision 4 it has the gain code that index 25 or so has in the table of revision 3. By the measurement in 8.4.4 it would give about 24 dBm at 5180 MHz, far more than any target of this board [estimate]. So do not use this default; load a weak index instead (6.5 item 8).
4. P 0x071[7:0] = delay: fem_*_pdet_gain 5 or more: 0xc8; 4: 0xdc; less: 0x96.
5. P 0x071[10:8] = 4. Clear P 0x070[11]. Set P 0x070[10].
   Per core P 0x643[7:0] = cap: 0x7f, or if a separate limit exists for this chain, max(chain limit - 6, 1).
   The name and the unit follow from how the value is computed; that the hardware enforces it is [likely]. Do not write 0.
6. Write the target of each core to P 0x646 (section 6). Read bits 7:0 back: the vendor treats a value above the board's highest ceiling as a fatal error.
   Do the same check before every enable, and stay off if it fails.
7. Write the estimated-power tables (section 5) and T 0x21 (5.3).
8. With closed loop off, write P 0x641 = 0x7f80 on every active core (P 0x641 and P 0x841 on this board). Both drivers do it at every channel change, as the last write before closed
   loop goes back to its former state, and again when the power settings change. They use the all-core address; write the two cores one by one instead (2.0).
   The value is the same on all channels. Another low byte belongs to a power mode without closed loop that is off on this board.
   On the target board both registers already hold 0x7f80 before the first write [measured]. With wrong limits the loop could ignore valid detector readings and stay at its initial index, so that the power is not controlled [likely].
9. Power detector gain (4.5) and idle TSSI (8.4) must already be valid. Then enable (4.4).

### 4.3 Load an initial index
1. Write P 0x644[6:0] of the core. Force the PHY clock on.
2. Save P 0x070. Clear bit 15. Set bit 14. Set bit 12, wait 2 us, clear bit 12.
3. Restore P 0x070, release the clock.

Step 3 writes back the whole saved value. If bit 12 was already set before step 2, it is set again afterwards. Both drivers rely on it being 0 and never check. Our advice: clear it once after each PHY reset,
before the first use of P 0x070, and check that it reads 0. That is harmless, because only the change from 0 to 1 in step 2 is meant to load [likely]. Log the value found before the first write.

**Reading the index back.** P 0x640[14:8] shows the loaded index at once, without a frame [measured]: after loading 100, both chains showed it in all 72 readings of 1 s and of 60 s, with nothing sent (4.4.1).
The field follows the load: after loading 90 both chains showed 0x5a00, after 100 again 0x6400, and chain 0 0x3c00 after 60 [measured]. Both drivers rely on it: they read it each time they turn closed loop off, and load what they read when they turn it on again (4.4) [both].
Neither driver compares the field with the loaded value. Our advice is to do so after every load. If the comparison fails, log the value and keep the loop off.
**Loading an index also clears the readings**: P 0x640[15] and [7:0], P 0x642 and P 0x648 are 0 afterwards [measured].
There is no other way to read the index in use: P 0x644 gives back only the preset, and the gain words in T 0x07 belong to fixed-index mode. No other read was found in either driver.

### 4.4 On and off
- Off: if P 0x070[15:13] is 7, read P 0x640[14:8] of each core and remember it. Then P 0x070[15:13] = 0.
- On: P 0x070[15:13] = 7. Then load the remembered index of each core (4.3). Then per core clear P 0x678[2].

### 4.4.1 What the loop does with frames
**The three bits P 0x070[15:13]** [likely]: by position they match mainline's command register for the N PHY and the HT PHY: 13 = use of the coefficients, 14 = loop in hardware, 15 = power control on. There one register serves all chains too. Both drivers fit
this: they write the three bits only together, also while one chain alone may transmit, and when an index is loaded for one chain they change bits 15 and 14 (4.3) [both]. So never set a single one of them to select a chain.
No switch that turns the loop off for one chain was found.

**Number of frames.** In mainline the field at the place of P 0x071[10:8] is the base 2 logarithm of the number of frames that are averaged, and the one at 7:0 the delay before the detector is sampled. With 4 that gives 16 frames [likely]. Both drivers have
an optional calibration that agrees: for each chain alone they send **16** short frames and then take over the index that the loop has reached [both]. So 16 frames are enough for the vendor to let the index settle.
With 0 one frame is enough for a reading and for a movement of the index [measured], as the formula 2^n says. Whether the index moves before the 16th frame with the setting 4 is [unknown]. How far it moves: 4.4.2.

**Shortest frame.** The frames of that calibration have 31 bytes without the FCS [both], sent at the lowest basic rate [one driver]. At 6 Mbit/s this is about 72 us on air. A frame of about 80 us at 6 Mbit/s is long enough for a reading, with the delay that the drivers set [measured]. The unit of the delay in
P 0x071[7:0] is [unknown].

**Before the first frame** [measured], 5180 MHz, 20 MHz wide, loop on, amplifiers enabled, index 100 loaded, nothing sent. All 72 readings in 1 s and in 60 s, with receptions in between, were the same on both chains:

| Register, chain 0 / 1 | Read | Meaning |
|---|---|---|
| P 0x640 / 0x840 | 0x6400 | index 100; bit 15 = 0, no valid estimate |
| P 0x642 / 0x842 | 0x0000 | bit 8 = 0, no valid estimate |
| P 0x648 / 0x848 | 0x0000 | no sample yet; **not** the idle value, which was -416 and -439 just before |

- **0 in P 0x648 is not a detector reading.** Taken as a number it would be 416 and 439 above idle, and a check for "rise of 32 or more" would take a card that has sampled nothing for one that sees a lot of power.
- The register does not follow the detector by itself, and receptions do not update it [measured]. So a sample is taken only for a transmission [likely].

**After the first frame** [measured]: one frame of about 80 us at 6 Mbit/s on chain 0 alone, same channel, offset 0, index 100, target 20 qdBm, P 0x071[10:8] = 0. Idle values directly before: -416 and -439, at 56 degrees C.

| Read | Chain 0: P 0x640, 0x642, 0x648 | Chain 1: P 0x840, 0x842, 0x848 |
|---|---|---|
| index 90 loaded | 0x5a00, 0, 0 | 0x5a00, 0, 0 |
| index 100 loaded, also directly before the frame | 0x6400, 0, 0 | 0x6400, 0, 0 |
| after the frame, MAC suspended | 0xd9ff, 0x03ff, 0x0260 | 0x6400, 0, 0 |
| index 100 loaded again | 0x6400, 0, 0 | 0x6400, 0, 0 |
| loop off and on, 100 loaded | 0x6400, 0, 0 | 0x6400, 0, 0 |

- 0xd9ff: valid, estimate -1 qdBm, index **89**. 0x0260 is -416, so D = 0. An estimate of -1 is the entry 127 of the table of this chain (8.4.4), which belongs to D = 0 by the formula of 8.4.1. That confirms the scale at this one point.
- The loop has moved the index by itself after this one frame (4.4.2).
- This frame shows that the detector is sampled, not that it sees power.

**The second frame** [measured], index 60, everything else as before: before it 0x3c00, 0, 0; after it **0xb90f, 0x030f, 0x029c**; chain 1 again 0x6400, 0, 0.
- Idle was -417, the reading is -356, so D = 61. The estimate is 15 qdBm = 3.75 dBm, and the table of the chain gives the same value for this D. So the loop converts as 5.2 and 8.4.1 say, now at a second point.
- The index afterwards is 57 (4.4.2).
- **The detector reacts to the transmission.** One reading is not yet a confirmation; the next run was one.
- Whether turning the loop off and on alone clears the readings is not shown, because the load before had already done it. It is not needed: load an index.

**Ten more frames** [measured], the detector test of 8.4.4 on the same chain and channel, 53 degrees C, idle -417 to -418, each frame after its own load, target 20 qdBm:

| Index | D | Power by the table entry for D, qdBm | P 0x640[7:0], qdBm | Index afterwards |
|---|---|---|---|---|
| 100 | 1 | -1 | -1 | 89 |
| 75 | 12 | 0 | 0 | 65 |
| 70 | 20 | 3 | 2 | 61 |
| 65 | 36 | 8 | 7 | 58 |
| 62 | 53 | 13 | 12 | 58 |
| 65 again | 37 | 8 | 8 | 59 |
| 70 again | 20 | 3 | 2 | 61 |
| 60, delay P 0x071[7:0] = 0x96, 0xc8, 0xdc | 62, 62, 63 | 15 | 15 | 57 |

- **The detector follows the strength up and down**, and a repeated index gives the same D within 1.
- **The delay does not matter** in a frame of 80 us: the detector has settled in all three cases.
- The estimate of the loop is at most 1 qdBm below the table entry and never above it.
- Chain 1 had no valid reading after any of these frames.

**Which reading is valid.** The drivers test P 0x642[8] and P 0x640[15], each for its own estimate, and replace an estimate without its bit by 0 [both]. Mainline does the same for the N PHY, whose registers have the same layout. Neither driver waits for the bits or repeats the reading.
The diagnostic reading of P 0x648 tests nothing [both]; do not copy that.
Our rule [our advice]: **a reading exists if P 0x640[15] = 1.** Then use P 0x648. That bit was 0 before the frame, 1 after it and 0 after the next load [measured]. P 0x642[8] may be tested in addition; it has agreed so far.
**Layout of P 0x642: settled** [measured]. 0x03ff came with an estimate of -1 and 0x030f with one of 15. So 7:0 is the estimate, bit 8 is a flag and not part of the number, as both drivers assume, and bit 9 is a second flag that was set both times. Its meaning is [unknown].
With an offset of 0 both estimates, P 0x640[7:0] and P 0x642[7:0], were equal.

**Do the bits go back to 0?** Yes, with every load of an index [measured]. So load an index before every test frame, and no old reading can look like a new one. Without a load the values stay, as far as is known, until the chain sends again.

**When P 0x640, P 0x642 and P 0x648 change** is not visible in either driver or in the microcode; the microcode never reads or writes them [microcode]. What can be said:
- **The first valid reading comes after one frame with P 0x071[10:8] = 0** [measured]. With the usual 4 it is [unknown]: after each frame, or only when an average of 16 is full [likely]. The vendor calibration sends 16, and in mainline, for another PHY type with the same field,
  the driver keeps an index of the loop only if more than 2^n frames were sent since the last time.
- 80 us are enough. For shorter frames see "Short frames and the responses of the MAC" below.
- Only frames that the chain itself sends count [measured for two frames], see below.
- **When the drivers read** [both]: the index at any time the loop is turned off, without looking at the valid bits; the estimates on request of the user and in one health check; after the calibration with 16 frames per chain the index, when all its frames are reported as sent, without a delay and without a check of validity.
- P 0x640 and P 0x642 are always read with the MAC suspended, at any time after the transmission, with receptions in between [both]. So suspending the MAC and receiving frames do not destroy the values [likely].
- P 0x648 is read without suspending the MAC [both]. Reading it while the MAC runs is therefore allowed, but the value may be older or newer than the frame of interest.
- No statement is possible about a CCA reset. Read before making one.

**Short frames and the responses of the MAC.** An ACK lasts 44 us at 6 Mbit/s, 32 at 12 and 28 at 24. Shorter than the 72 us of the calibration frames, and nobody has measured such a frame.

| Question | Answer |
|---|---|
| Do the drivers leave short frames out of the loop, or limit them? | **No** [both]. They set the delay by the detector gain only (4.2 step 4), never by rate or length, and keep the loop on while the station only receives |
| Does the microcode treat its own frames in another way? | No. It never touches the registers of the loop, and it gives the PHY the same three control words for a response as for a host frame: chains, offset and rate [microcode]. No bit "not for the loop" was found |
| So do ACK, CTS and block ACK count for the loop? | [likely] yes, like any other frame |
| When is the detector sampled? | [unknown]. From the measurement: with a delay of 0xdc = 220 units the sample still fell into a frame of 80 us, so the unit is at most 0.36 us [derived]. A frame of 28 us is long enough only if the unit is at most 0.14 us |
| What if the sample comes after the end? | [unknown]. Either no valid reading and no movement, which is harmless, or a **valid reading of about idle**. The second makes the index stronger with every average, as the frame at index 100 showed (4.4.2), up to full gain |

That both drivers run like this on every receiving station speaks for a sample early in the frame, but it is no proof for this board. A fault would be silent: the station only sends ACKs, and each of them pushes the gain up.
So **no response (entry 0x3F empty, `50-core-bringup.md` 11.4) while the loop is free, until step 7s of 8.4.4 has passed.**

**An aggregate (A-MPDU) counts as one frame** [likely]. The reasons:
- The microcode gives the PHY the three control words once per aggregate, before the transmission starts, and counts it once in SHM 0x54. What follows are only MAC functions, without a new start of the PHY [microcode]. The PHY sees one continuous transmission.
- The delay P 0x071[7:0] runs from the start of the transmission [likely], and with the value of both drivers the sample falls into the first 80 us [measured for a short frame]. In an aggregate that is the preamble and the first MPDU.
- All MPDUs of an aggregate have the same PHY control word 1, so also the same offset (`60-data-path.md` 4.1). It would make no difference which one is sampled.

What follows for the driver:
- **Number of frames that the loop has seen** = increase of SHM 0xE0 plus increase of SHM 0x54, as far as the chain has sent them. Not the number of MPDUs in the TX status.
- With the setting 4 an average of 16 takes up to 16 aggregates. With aggregates of 5.4 ms that is 0.1 s and more, so a correction may take that long. The index must be right before normal traffic starts (8.4.4 step 7); do not wait for the loop.
- **The RTS in front of an aggregate counts as a frame of its own**, and so does every response [likely]. Under load about half of all samples then come from short legacy frames. Their offsets in the SHM rate blocks (6.4) must be as right as those in the header, and step 7s of 8.4.4 must have passed, before RTS is used. An RTS at 24 Mbit/s lasts 28 us, as long as the shortest frame of that test.
- Read P 0x640 with the MAC suspended, as always. The suspend waits for the end of the aggregate, so up to about 6 ms.
- No test of its own is needed. If the loop sampled every MPDU, it would only settle faster: it corrects the whole distance at once (4.4.2), so the index it reaches is the same.

**A chain that does not transmit.** Two frames on chain 0 changed nothing on chain 1: no reading, index still 100 [measured]. Normal operation is the best evidence: both drivers send CCK and OFDM frames on chain 0 alone wherever the rule of `60-data-path.md` 3.4.1 says so, and in the state with one chain all frames, for any length of time. The loop stays on for both chains, nothing
watches or resets the index of chain 1, and when chain 1 is used again it starts from that index [both]. If frames on other chains drove it towards 0, each such change would begin with full gain.
So the loop of a chain ignores frames that the chain does not send [likely, and the two frames above agree]. The same holds for reception: both keep the loop on for hours without a transmission [both]. Our advice stays: record the index of
chain 1 after the first frames, and load a weak one before chain 1 may send.

**A reading after one single frame** [our construction, no driver does it on this PHY]. The field for it is P 0x071[10:8]. Both drivers write 4 and nothing else [both]. In mainline the N and HT PHY use 3 in the field at this place. The LCN PHY sets 0 while it prepares its detector and starts the loop with 1, that is 2 frames; so small values are meant to work there [likely].
With 0, one frame gives a reading on our PHY [measured].
- Change only bits 10:8 and leave the delay in 7:0. Set it only for the detector test, with the loop off, read it back, and write 4 again with the loop off before the loop is left to itself (8.4.4 step 7).
- The loop then also corrects the index after every single frame. That does no harm as long as the index is checked after each frame and loaded again before the next one (8.4.4).
- The idle measurement (8.4) has its own averaging in the driver. Its settings have no influence here.

### 4.4.2 How far the loop moves the index
Frames that each followed their own load, with a target of 20 qdBm [measured]:

| Loaded index | Estimate, qdBm | Distance, qdBm | Index afterwards | Movement |
|---|---|---|---|---|
| 100 | -1 | 21 | 89 | 11 |
| 75 | 0 | 20 | 65 | 10 |
| 70, twice | 2 | 18 | 61 | 9 |
| 65 | 7 | 13 | 58 | 7 |
| 65 | 8 | 12 | 59 | 6 |
| 62 | 12 | 8 | 58 | 4 |
| 60, four times | 15 | 5 | 57 | 3 |

All are exactly, with the division rounded down,

    movement = (target - estimate + 1) / 2        towards stronger if positive

the rule with which both drivers turn a power difference into an index difference elsewhere [both]. What this tells [derived]:
- The loop reckons with **0.5 dB per step** and corrects **the whole distance at once**, for a large and for a small distance. Only the product of gain and step size is measured.
- A limit for one movement was not seen. If there is one, it is 11 steps or more.
- The real distance was larger than the loop assumed: from index 76 on only bbmult changes, 9 at 100 and 18 at 89, so the power rose by about 6 dB instead of 5.5 [derived]. Between 76 and 100 a step is 0.73 dB on average. The loop overshoots a little there.
- Whether later movements without a load in between follow the same rule, and how the setting 4 changes them, is [unknown]. An estimate above the target, so a movement towards weaker, has not been seen yet.

**What this means for safety.** With a working detector a full correction is good: one frame brings the index close to the right one. **With a detector that sees nothing it is dangerous**: the estimate stays at the last entry of the table, and each new average moves the index by the full distance again [derived]:

| Target, qdBm | Movement per average, estimate -1 | From index 60 |
|---|---|---|
| 20 | 11 | 49, 38, 27, 16 |
| 32 | 17 | 43, 26, 9 |
| 60 | 31 | 29, 0 |

So the loop can go from a safe index to far too much power after **one** reading. Raising the target in small steps does not help, because the distance is counted from the estimate and not from the last target. The cap P 0x643 does not help either, because without a detector the loop does not see the power [likely].
What helps:
- **Look before the next frame goes out.** The new index is in P 0x640[14:8] before it is used. With the MAC suspended after each frame, no frame is sent at an index that was not checked. This works for single frames only, not for normal traffic.
- **A lower detector limit** in P 0x641 that hides a dead detector from the loop, see 8.4.4 step 7. It is the only protection that would also act during normal traffic.

### 4.5 Power detector gain
Sets the gain of the detector that closed loop and idle TSSI read. The values are in `data/30-pwrdet-gain.csv` (see also section 9 of `30-rx-gain.md`).

1. Choose the row: `pdgain` = fem_2g_pdet_gain or fem_5g_pdet_gain of the current band; `subband` = 0 at 2.4 GHz, sub-band of 5.1 plus 1 at 5 GHz; `core` = n.
2. For each active core write `table7_value` (bits 2:0 and 12:3 as in the file) to T 0x07:0x3cd + 0x10 * n, 16 bit.
3. Only with two-range TSSI (4.1): write the same value to T 0x07:0x3ce + 0x10 * n. Otherwise leave it alone.

- When: at channel setup, before idle TSSI and before closed loop is enabled. A new gain makes an old idle TSSI value useless.
- The SROM field is 5 bits wide but the file ends at 28. Treat 29 to 31 as an error and stay in fixed-index mode.
- If boardflags3 bit 30 is set, the vendor takes the pairs from a separate board value per core instead of this table (10 numbers: bits 2:0 and 12:3 for each of the 5 sub-bands).
  That value is not in the SROM field list. If the bit is set, do not enable closed loop.
- Fixed-index transmission does not depend on this setting.

**What makes two detector settings different.** Compared field by field for a board with external PA [both]:

| Field | Depends on |
|---|---|
| detector gain, T 0x07:0x3cd + 0x10 * n | chain, band, sub-band (table below). **Not** on the width |
| detector routing, `tssi_ovr_extpa`, `tssi_path_extpa` and the steps of 8.4 | chain only. Same for both bands and all widths |
| sampling delay P 0x071[7:0] | fem_*_pdet_gain, so the band |
| conversion to power, estimated-power table (5.2) | chain, band, sub-band. Not on the width |
| offsets T 0x21 (5.3) | band and sub-band; 40 and 80 MHz have entries of their own, in the same table for all channel widths |
| idle TSSI, P 0x645 | measured again on every channel and width |
| converter settings | the width; the drivers only take more readings for the idle value at 80 MHz (8.4 step 5) |

Values of T 0x07:0x3cd + 0x10 * n on this board (pdgain 16 on both bands):

| Chain | 2.4 GHz | sub-band 0 | 1 | 2 | 3 |
|---|---|---|---|---|---|
| 0 | 0x02d3 | 0x02d3 | 0x0392 | 0x03a2 | 0x03a2 |
| 1 | 0x0352 | 0x05d0 | 0x05d0 | 0x05d0 | 0x05d0 |

**How long a passed detector test (8.4.4) is valid** [our advice; the drivers have no such test]. Key: **chain, band, sub-band**. That is the gain row, and the sub-band also covers the conversion to power. The width need not be part of the key. The equal values in sub-bands 2 and 3, and for chain 1 in all
of them, would allow fewer tests for the question "connected?", but the conversion differs, so test each sub-band once.

Within one key and at the **same width** the result may be taken over to another channel if all of this holds, otherwise test again:
- the new channel has its own valid idle TSSI (8.4.1), and it differs by less than 16 from the one of the tested channel. 16 is our choice. How much healthy channels differ from each other is [unknown]; a limit that is too strict only costs another test;
- T 0x07:0x3cd of the chain and the routing registers read back as they were in the test;
- there was no PHY reset, no chain change and no switching of the amplifiers off and on in between that could undo the routing. After a PHY reset the wiring is still the same, but the routing was written anew: repeat the test once.

At the first use of **another width** in a tested sub-band the full series is not needed, but send one confirming frame **for each width of a frame in this channel**, see the next part. Conditions: offset 0, at the index that answered before, and D must be within 16 of the earlier one and at or above 32, in a **valid** reading. No reading: the sub-band counts as not tested. Do not compare the idle values of two widths with each other. The converter runs with other
settings there, and the temperature sensor, which is read through the same converter inputs P 0x012 and P 0x013, does read differently at 80 MHz (section 10). A scale error of 4 to 7 % alone would move an idle value of -417 by 17 to 29 [derived]. This does no harm, because the idle value is measured again at each width.

**Detector and loop at 40 and 80 MHz.**
- What is different: the converter settings (`20-radio-2069.md`), the idle value, and the offsets of 5.3. The registers of the loop, the PA parameters and the tables of section 5 are the same for all widths [both]. There is one index for all frames, wide or narrow.
- **The offsets of 5.3 are chosen by the PHY itself, per frame.** Both drivers write all 24 entries at every channel change, with the same content for every width, and nothing in the header or in a register selects an entry [both]. Which entry belongs to which kind of frame is [unknown]; the names of the board fields say only "40 MHz" and "80 MHz".
  Therefore one frame per channel width is not enough: a narrow frame in a wide channel may use another entry than a wide one.
- **Frames for the confirmation** [our construction], all in legacy format at 6 Mbit/s, about 80 us, to a group address, each after its own load of the index:

| Channel | Frames | PHY control 0, chain 0 / chain 1 | PHY control 1 |
|---|---|---|---|
| 20 MHz | 20 | 0x0045 / 0x0085 | 0 |
| 40 MHz | 20, then 40 as a duplicate | 0x0045, 0x4045 / 0x0085, 0x4085 | position for 20, then 0 |
| 80 MHz | 20, then 40, then 80, both as duplicates | 0x0045, 0x4045, 0x8045 / 0x0085, 0x4085, 0x8085 | position for 20, position for 40, 0 |

  Position = (channel specification bits 8 to 10) >> 0, 1, 2 as in `60-data-path.md` 3.4. A duplicate has the same PLCP as the 20 MHz frame. The limits of the chain and the offset 0 must hold for each width (6.5), otherwise the channel is not used at this width.
- **Judge each frame**: the stop rules of 8.4.4, D at or above 32, and P at or below P_max. In addition the estimate P 0x640[7:0] must be within 16 qdBm of the table entry for D; here this replaces the limit of 4 qdBm of 8.4.4, because the offsets of 5.3 may act. The difference between the two shows the offset of 5.3 [likely]; it is a 4-bit number, so 16 qdBm is its largest value if the unit is 0.5 dB, and 8 if it is 0.25 dB. Log the difference for each width: it gives the unit.
- The power of a duplicate is spread over the whole width, and the sum is the same as for 20 MHz at the same index [likely]. So D should be within 16 of the narrow frame. If it is not, but all rules above hold, log it and go on: the loop corrects it.
- **Then once with the loop free**, before normal traffic [our construction]: P 0x071[10:8] = 0, MAC suspended after each frame, no load in between, as in 8.4.4 step 7b. Four pairs of a 20 MHz frame and a frame of full width. After the first pair the index must stay within 4 (2 dB). If it jumps between two values more than that, the offsets do not fit the board. Then set all entries of 5.3 to 0 and repeat the confirmation once.
  Still jumping: use this sub-band at 20 MHz only.
- The results hold for the width, the sub-band and the chain, under the conditions above. For the two chains together one frame of full width with mask 3 is enough (8.4.6).
- HT and VHT frames need no confirmation of their own: at the same width and index their average power is that of a legacy frame [likely].

## 5. Estimated-power tables

T 0x40 (core 0), T 0x60 (core 1), T 0x80 (core 2): 128 entries of 16 bit, indexed by TSSI code i.

### 5.1 PA parameters
Each core has triples (a1, b0, b1), signed 16 bit, in that order.
- 2.4 GHz: pa_2g_cN.
- 5 GHz: pa_5g_cN holds four triples, one per sub-band, in the order of this table.

| Sub-band | Center frequency, MHz |
|---|---|
| 0 | 5170 to 5249 |
| 1 | 5250 to 5499 |
| 2 | 5500 to 5744 |
| 3 | 5745 and above, and anything below 5170 |

This is the map for the default sub-band version 4. Use the same sub-band for maxpwr_5g and the detector offsets.
"Center frequency" is the centre of the whole channel, also at 40 and 80 MHz. All borders of the 5 GHz band together: `20-radio-2069.md` 6.6.

**The same triples serve 20, 40 and 80 MHz.** The SROM also has fields for the wide channels (`pa_5g_bw40_cN`, `pa_5g_bw80_cN`, `pa_5g_bw40_80_cN`), but both drivers read them only for other PHY revisions [both]. Do not use them.
The differences between the widths are covered by the detector offsets of 5.3.

### 5.2 Formula
For i = 0..127, 32-bit signed integers:

    den = 0x8000 + a1 * i
    num = b0 * 512 + b1 * 32 * i
    P   = (num + den/2) / den          truncating division
    P   = clip(P, -8, 127)             qdBm
    entry = P & 0xff

In real numbers: P[qdBm] = (b0/64 + b1*i/1024) / (1 + a1*i/32768).
Scales: a1 is Q15, b0 is Q6 in qdBm, b1 is Q10 in qdBm per code.
Two-range TSSI: the formula is evaluated for both parameter sets; first set in bits 15:8, second in bits 7:0.
This holds for SROM revisions below 12. Revision 12 uses another model with four parameters, not documented here.

### 5.3 Detector offsets, T 0x21
24 entries of 32 bit. Byte n is the offset of core n (bits 7:0 core 0, 15:8 core 1, 23:16 core 2), a signed 4-bit board nibble, sign-extended to 8 bit.
All entries not listed are 0. (The name of the valid bit is misleading: 1 means the offsets are not used. A missing value counts as 0.)
Write all 24 entries at every channel width; the PHY chooses among them for each frame. Check at 40 and 80 MHz: 4.5.

| Band | Entry | Board field |
|---|---|---|
| 5 GHz | 1, 5, 6, 14 | pdet_offset_5g_40m_cN, nibble = sub-band |
| 5 GHz | 10 | pdet_offset_5g_80m_cN, nibble = sub-band |
| 2.4 GHz | 5 | pdet_offset_2g_40m_cN, **only if pdet_offset_2g_40m_valid = 0**; if it is 1, write 0 |
| 2.4 GHz | 17 | pdet_offset_cck_cN |

## 6. Target power and rate offsets

Closed loop regulates each core to one target. Lower power for a rate is requested per frame, as an offset below that target.
**An error in this section can break the legal or safe power limit.** All numbers are qdBm, signed, unless stated.

### 6.1 Order of the limits
1. Own ceiling of core n: maxpwr_2g_cN, or maxpwr_5g_cN[sub-band]. L = smallest own ceiling over the cores.
2. For each rate: board value = L minus the rate reduction (6.2).
3. Per core add (own ceiling - L), then clip to the own ceiling.
4. Take the minimum with the regulatory limit for this rate, channel width and number of TX chains.
5. Subtract the back-off, default 6 (1.5 dB).
6. Take the minimum with the user limit. If a power percentage is set, multiply by percent / 100.
7. Disable rates that are too weak (6.3).
8. Target of the core = **largest** result over all enabled rates, but at least 4 (1 dBm). Write it to P 0x646[7:0].
9. Offset of a rate = target of the core - result of the rate, >= 0. Use the **largest** offset over the cores. Then no core exceeds its limit.

The floor of 4 in step 8 can lie above a very low limit. Do not transmit on a channel whose limit is below 4.

**Values of `maxpwr_*`.** Neither driver gives 0 or 0xFF a special meaning: there is no "no limit" and no "not programmed" [both]. Step 1 compares the values as unsigned numbers, the later steps use them as signed
8-bit numbers. So 0 is a limit of 0 dBm, and values above 127 make no sense. Refuse 0 and everything above 127. This board: 80 (20 dBm) at 2.4 GHz; 72, 76, 76, 76 (18 and 19 dBm) in the four 5 GHz sub-bands, the same on both chains [measured].

**Antenna gain.** Only the regulatory limit of step 4 depends on it. Board limits (steps 1 to 3) are conducted power per chain and are never reduced by it [both].
- Encoding of `antenna_gain_2g_aN` and `antenna_gain_5g_aN`: bits 5:0 whole dB, bits 7:6 quarter dB [both]. In quarter dB: 4 * bits 5:0 + bits 7:6.
- One value per band: the largest of the three fields, and never below 0 [both]. The drivers do not assign antennas to chains, so the question which antenna belongs to which chain does not arise.
- 0xFF decodes to -0.25 dB and therefore counts as 0 dB [both]. This differs from mainline bcma, which takes 2 dB for older revisions. 0 dB is the unsafe direction. Our advice: if all fields of a band are 0xFF, or one decodes to 32 dB or more, do not transmit there.
- This board [measured]: 2.4 GHz 0x06 = 24 quarter dB (6.0 dB), 5 GHz 0x86 = 26 quarter dB (6.5 dB), the same in all three fields.
- The regulatory data of the vendor marks each limit as radiated or conducted. The gain is subtracted from radiated limits only, and by the driver itself [both]. The limits of the Linux regulatory database are radiated (EIRP): subtract the gain
  exactly once. Example: 20 dBm at 2.4 GHz is 80 - 24 = 56 quarter dBm for the sum of the chains, and 12 less per chain if two chains transmit.

### 6.2 Rate reduction from the board fields
SROM revision below 12. `u` = a 4-bit field taken as unsigned 0..15. `s` = a 4-bit field taken as signed -8..7. "Nibble k" = bits 4k+3:4k of the field (32 bit for the MCS fields).
One step is 2 qdBm (0.5 dB). Rates: CCK 1, 2, 5.5, 11; legacy OFDM 6, 9, 12, 18, 24, 36, 48, 54 Mbit/s; MCS 0-9, the same for one and two streams.

5 GHz fields by sub-band (5.1): 0 = `l`, 1 = `m`, 2 and 3 = `h`. Below, `X` stands for that letter.

| Rates | Reduction |
|---|---|
| CCK, 20 MHz channel | 2u, nibbles 0-3 of cckbw202gpo |
| CCK, 20 MHz frame in a 40 MHz channel | 2u, nibbles 0-3 of cckbw20ul2gpo |
| MCS 0 | 2u, nibble 0 of the MCS field for band and width: mcsbw202gpo, mcsbw402gpo, mcsbw205gXpo, mcsbw405gXpo, mcsbw805gXpo |
| MCS 1, 2 | as MCS 0, plus 2s_lr |
| MCS 3 to 9 | 2u, nibbles 1 to 7 of the same field |
| OFDM 6, 9; 20 MHz, 2.4 GHz | 2u, bits 3:0 of ofdm_lr_bw20_2gpo |
| OFDM 12, 18; 20 MHz, 2.4 GHz | 2u, bits 7:4 of ofdm_lr_bw20_2gpo |
| OFDM 24, 36, 48, 54; 20 MHz, 2.4 GHz | 2u, nibbles 0 to 3 of ofdm_hr_bw20_2gpo |
| OFDM 6, 9; all other cases | as MCS 0 of that band and width |
| OFDM 12, 18; all other cases | as MCS 1 of that band and width |
| OFDM 24, 36, 48, 54; all other cases | 2u, nibbles 1 to 4 of the MCS field |

s_lr:

| Band | 20 MHz | 40 MHz | 80 MHz |
|---|---|---|---|
| 2.4 GHz | ofdm_lr_bw20_2gpo bits 11:8 | bits 15:12 | - |
| 5 GHz | mcs_lr_5gXpo bits 3:0 | bits 7:4 | bits 11:8 |

If boardflags3 bit 11 is set, MCS 8 and MCS 9 each have a fifth bit. When it is 1, the reduction is 32 qdBm larger:

| Band | Width | Field | MCS 8 | MCS 9 |
|---|---|---|---|---|
| 2.4 GHz | 20 / 40 | sub40in80_hr_5glpo | bit 12 / 14 | bit 13 / 15 |
| 5 GHz | 20 / 40 / 80 | sub40in80_hr_5gXpo | bit 4 / 6 / 8 | bit 5 / 7 / 9 |

Frames narrower than the channel, and duplicated legacy frames, start from the value of their own width and band and get an **increase** of 2s (negative s lowers the power).
"Low" rates are OFDM 6 to 36 and MCS 0-4, "high" rates are OFDM 48, 54 and MCS 5-9.

| Frame | Field (low / high rates) | Bits of s |
|---|---|---|
| 20 in 40 MHz | sub20in40_lr_po / sub20in40_hr_po | 2.4 GHz 3:0; 5 GHz `l` 7:4, `m` 11:8, `h` 15:12 |
| duplicated OFDM in 40 or 80 MHz | ofdm_dup_lr_po / ofdm_dup_hr_po | same |
| 20 in 80 MHz | sub20in80_lr_5gXpo / sub20in80_hr_5gXpo | 3:0 |
| 20 in 80 MHz, outer two 20 MHz positions | same | a second s is added, see below |
| 40 in 80 MHz | sub40in80_lr_5gXpo / sub40in80_hr_5gXpo | 3:0 |

Second s: the vendor takes bits 5:2, which overlap the first field. Bits 7:4 would fit the layout, so this may be a vendor mistake [unknown].
Compute both and use the lower power.

A simpler and always safe choice for a first driver: ignore positive s in the last table, so that no increase is ever applied.

### 6.3 Rates that are switched off
T = 30 if fem_ctrl = 3 and boardflags3[2:0] = 2, otherwise 20 (7.5 and 5 dBm). T is the lowest power at which the vendor trusts closed loop.
The 20 is the value for board types 0x117 and 0x137 only; other boards with this chip use 22 or 24 [both]. On our board T = 20.

- Take for each core its highest rate result, and then the smallest of these over the cores. (If a separate limit exists for a chain, the one behind P 0x643 in 4.2 step 5, it caps the result of that core first. This board has none: the value is
  0x7f and never the smaller one.)
- If that is T or more: every group (CCK 4 rates, OFDM 8, each MCS set 8 or 10) that contains a rate below T is disabled as a whole.
- If it is below T: nothing is disabled, and the target lies below T. Power accuracy is then not assured [likely]. Our advice: do not transmit on such a channel.
  The detector has too little signal there: the loop can settle on a power that is too high [likely], and nothing else limits it.

### 6.4 How the offset reaches the hardware
Offsets are not written to PHY registers. The MAC applies them per frame, from two places. Both use the same unit and sign:

    field = offset_qdBm / 2        unit 0.5 dB, 6-bit field, positive = LESS power
    field <= 31                    so at most 15.5 dB = 62 qdBm below the target

| Frames | Where |
|---|---|
| sent by the host | TX header, PHY control 1 bits 8:3, for each rate in the header (`60-data-path.md`). Each rate needs the offset for its own number of chains and mode |
| ACK, block ACK, CTS, and the RTS and CTS-to-self in front of host frames: all made by the MAC | shared memory rate blocks, for the 12 legacy rates. One offset per rate for all widths: write the largest one of all widths up to the channel width (`60-data-path.md` 3.4.3) |

Rate block: p = 16-bit word at shared memory 0x1c0 (OFDM) or 0x200 (CCK) + 2 * (low 4 bits of the PLCP rate code). The block starts at byte address 2 * p.
The offset is in the word at block + 0x0e, bits 8:3; keep the other bits (mask 0xfe07). Word 0x0e is for core revision 40 and up (this board: 42); older cores use 0x14.
Write all 12 blocks after every change of the target. Leaving them out sends responses at full target power.
The 12 rates have 12 different blocks [both, from the initial values]. The blocks do not overlap, so each rate can have its own offset and a read-back of all 12 must match:

| PLCP code, OFDM | 0xB | 0xF | 0xA | 0xE | 0x9 | 0xD | 0x8 | 0xC |
|---|---|---|---|---|---|---|---|---|
| Mbit/s | 6 | 9 | 12 | 18 | 24 | 36 | 48 | 54 |
| p | 0x4d4 | 0x4de | 0x4e8 | 0x4f2 | 0x4fc | 0x506 | 0x510 | 0x51a |

| PLCP code, CCK (low 4 bits) | 0xA | 0x4 | 0x7 | 0xE |
|---|---|---|---|---|
| Mbit/s | 1 | 2 | 5.5 | 11 |
| p | 0x524 | 0x532 | 0x540 | 0x54e |

The table entries of unused codes point to the block of 6 Mbit/s or 1 Mbit/s; do not write through them. Read the pointers from SHM as described, and use the table only as a check: a difference means that the
initial values are not loaded.

- The vendor rounds down (offset >> 1), which allows 0.25 dB too much. **Round up.**
- The vendor clips at 31. **A rate that needs more than 62 qdBm is then sent above its limit.** Do not use such a rate, or lower the target of the core until the offset fits.
- The vendor writes 31 for a disabled rate. That does not stop the frame: the driver must not select the rate. For responses, take disabled rates out of the basic rate set.
- After each new target the vendor also clears the high byte of the shared memory word 0x5de (low byte kept). Purpose [unknown].
- Responses most likely take part in the loop, and they are short: 4.4.1, test in 8.4.4 step 7s. Their blocks must be written before the first response, not only before the first host frame.

### 6.4.1 The offset acts at once, not only through the loop
**A frame with an offset is weaker by that amount from the first frame on** [likely; not measured]. It does not wait for the loop, and it does not only shift the target. The reasons:
- There is one target and one index per chain, but frames of different rates, each with its own offset, follow each other directly, and the loop averages over several frames (4.4.1). Each frame can only have its own power if the offset changes the gain of that frame [derived].
- Both drivers have a mode, off on this board, for channels where the power is too low for the detector. There they raise the lower detector limit in P 0x641 [both], so that weak readings are ignored and the loop stays at the loaded index [likely], and load an index that belongs to the
  **target of the chain** [both]. The offsets per rate stay in use; for rates below the visible limit the drivers even lower the power by a further fixed amount through them [both]. That makes sense only if an offset works without any movement of the loop [derived].
- The index that fits such a target is calculated with 0.5 dB per step [both], the same unit as the offset. So an offset field of n should act like an index higher by about n [likely]. Whether P 0x640[14:8] shows the index with or without it is [unknown].

With closed loop **off** (P 0x070[15:13] = 0) nothing of this is shown: still [unknown], see 6.5.

**For the steps of 8.4.4:** the table there is for an offset of **0**. Example: index 60 with an offset of 6 dB (field 12) is like index 72, about -3 dBm instead of 4, and the detector gives too little for an answer. So send the test frames with offset 0. This is allowed whenever the limit of the rate is at least the target,
which is 20 qdBm during the test; item 3 of 6.5 refuses channels with less. An offset calculated for the target of 20 is then 0 by itself, on every channel where the test may run. Do not take over offsets that were calculated for a higher target. If the offset is not 0, do not run the test.
It is also not known whether the estimate in P 0x640[7:0] has the offset added back. So judge the loop (8.4.4 step 7) with frames of offset 0 only.

Test on hardware, after the detector has passed 8.4.4: same index loaded before each frame, once with field 0 and once with field 6 (3 dB less). Use an index at which the detector answers clearly but which is still at least 6 dB below the limit, because the sign is not confirmed on hardware either (`60-data-path.md`). If the offset acts at once,
the power computed from P 0x648 falls by about 3 dB. If it rises, the sign is wrong; if it stays, only the loop uses the offset. Both readings must be valid and new (4.4.1); without that the test says nothing.

### 6.5 Conditions for the first transmission and for a maximum power
Nothing is transmitted before **every** item from 1 to 13 is met; item 14 is checked directly after the first frame, before any further one. Each item can be checked by reading back or by a test in the driver; if a value is missing, a check fails or a
read-back differs, do not transmit. Pmax is the limit in qdBm, per chain, conducted, for the channel and width in use. It is the lower of two values: the board limit (6.1), and the regulatory
limit minus the antenna gain (6.1) and, for a limit on the total power, minus 12 if two chains transmit. The board data has no SAR value for this board
(`50-core-bringup.md` 2.5), so nothing in this list takes one into account.

Channel, target and offsets
1. **Channel.** The channel is not disabled in the kernel. Without the flags for radar or for "no own transmission first" the driver may send on it. With one of them it may send **only as a station, and only while beacons of the chosen access point arrive on this channel**; the exact
   conditions are in `50-core-bringup.md` 11.9.1, and the power limit in 8.4.6. Never as an access point, because the radar detector is not specified. The MAC, the PHY and the limits are set for the same channel and width.
2. **Target.** Every rate result of 6.1 is at most Pmax for that rate. P 0x646 of each core is the largest of them, read back and checked (4.2 step 6).
3. **Lowest target.** P 0x646 of each core is at least 20 qdBm (6.3, this board). If Pmax leaves less than that, do not transmit on this channel. Never raise the target to 20 to pass this check.
4. **Offsets.** Per-frame offsets are rounded up, fit in 31, belong to the number of chains that the frame uses, and are in the header of every frame (management, beacon and
   RTS included) and in all 12 response blocks (6.4). Disabled rates are not selected, and are not in the basic rate set.

Closed loop
5. **Cap.** P 0x643 of each core as in 4.2 step 5, never 0. Read back.
6. **Detector limits.** P 0x641 = 0x7f80 on cores 0 and 1, written at this channel change with closed loop off (4.2 step 8). Read back.
7. **Feedback.** PA parameters of this band and sub-band in the estimated-power tables (5.2), T 0x21 (5.3), detector gain (4.5), detector routing left in place, and an idle TSSI
   measured after the last band, channel or gain change and plausible by the checks of 8.4.1. If a receive-only mode had switched the amplifiers off, the four transmit entries of table 0x0a
   (0x09, 0x19, 0x29, 0x39 = 0x01, 0x02, 0x80, 0x41) are back and read back, and P 0x73e and 0x93e bit 12 are 0, **before** the idle TSSI measurement and with closed loop off (`10-phy-init.md` 6.4.1). Otherwise the
   loop sees no power and goes to full gain.
8. **Loop on.** P 0x070[15:13] = 7 before the first frame after a channel change. The initial index (default 20, 4.2 step 3) is used until the loop has seen some frames, and is not limited
   [likely]; 20 is too strong for this board (8.4.4). Start from index 100, and raise the power only by the steps of 8.4.4. The loop may raise it by itself only after the detector has passed that test. Until then load the index again before every single frame, because the loop changes it after each one (4.4.2).
9. **Predistortion off.** P 0x678 bits 0, 2 and 3 = 0 on both cores (section 9).

Chains
10. **Chain words.** SHM 0x5D4, 0x5D6, 0x5D8, 0x5DA = 1, 1, 1, 0, written after the initial values and before the MAC is enabled, read back; chain mask 1 (bit 6 only) in
   PHY control 0 of every frame; no two-stream rate (`60-data-path.md` 3.4.1). Without this write the initial values stay, and the MAC sends its OFDM responses with mask 7, on all
   chains: about 3 dB more than calculated for one chain. For chain 1 alone all of this with mask 2 (8.4.6); at 2.4 GHz always that, and never chain 0 (8.4.5).

Heat and supply
11. **Temperature.** The check of 10.1 runs, a valid reading (10.2) below the limit was taken before the first frame, and reaching the limit, a failed reading or an implausible one stops
    transmission. The limit for the first version is 98 degrees C (10.1, our advice). SHM 0xA4, 0xB4 and 0xD6 hold the values of 10.1 and were written after the microcode load.
12. **GPIO 2.** Read as an input before the first frame and once per second (`50-core-bringup.md` 12.4). Low: do not transmit in the first version.

Stop
13. **A way to stop.** On a failed item, a hot card, GPIO 2 low or a MAC error the driver stops its transmit FIFOs and clears address match entry 0x3F (`50-core-bringup.md` 11.5), so that
    responses stop as well. Test this before the first transmission.
14. **Count.** After the first frame the counters SHM 0xE0 and 0x54 (`50-core-bringup.md` 11.8) have grown only by the frames that were meant to be sent and
    the responses of this card. If not, stop. A frame at index 100 is too weak for the detector; whether the detector works is decided by the steps of 8.4.4.

Order of changes: write new, lower targets and offsets **before** moving to a channel with a lower limit. Items 1 to 10 must be checked again after every change of channel, width, limit or
chains, items 10 to 12 also after every core init.

Not covered by this list: air reservation (SHM 0xB8) sends a CTS, and the calibrations of 8.2 and 8.3 play tones with a fixed gain. The external amplifiers are held off during 8.2 and 8.3, but a weak signal
can still leave the antenna [likely]. Leave them out of the first test; the coefficients are then 0 (section 1). The idle TSSI measurement uses a tone with amplitude 0 and zero gain.

Who does what: items 2, 4 to 10 and the limit of item 11 follow both reference drivers, except that the rounding, the weak index, the one-chain choice and the read-backs are our advice. Item 3: both take
20 qdBm as the lowest power for closed loop, refusing to transmit below it is our advice. Item 12: one driver. Items 1, 13 and 14 and stopping instead of throttling are our advice.
Accuracy of the detector and settling time of the loop are not given by the binary [unknown]. Keep a margin (the vendor's is the 1.5 dB back-off) and verify with a power meter.

**Fixed-index mode has no such guarantee.** The binary has no table from gain index to dBm, and the hardware enforces no limit in this mode.
Whether P 0x643 or the per-frame offset act without closed loop is [unknown]; do not rely on it.
Only a measurement on the board itself can bound it, per band, channel and index, and only at that temperature.

## 7. Tone generator and I/Q estimator

### 7.1 Tone samples, T 0x0e
Each 32-bit entry: bits 19:10 = round(A * cos), bits 9:0 = round(A * sin), 10-bit two's complement.
Both drivers compute the samples as if the sample rate were equal to the channel width [both]:

| Width, MHz | Assumed rate fs, MS/s | Default number of samples | Phase step per sample |
|---|---|---|---|
| 20 | 20 | 40 | 360 * f / 20 MHz |
| 40 | 40 | 80 | 360 * f / 40 MHz |
| 80 | 80 | 160 | 360 * f / 80 MHz |

The buffer must hold a whole number of periods, because it is played in a loop. The default fits all multiples of 0.5 MHz.
f is signed: a negative f turns the other way. Amplitude 0 is a special case: no samples are loaded, bbmult is set to 0 and a one-sample tone is played.
So both drivers play whatever entry 0 still holds from before, and only bbmult = 0 makes it silent [both].
Nothing speaks against writing 0 to T 0x0e entry 0 first: it is the same table load that precedes every other tone. We recommend it, because silence then does not depend on bbmult alone.

**All tone frequencies in this document are nominal**: they are the f of this table. Use the phase steps and numbers of samples as given; then the card gets the same samples as from the drivers, whatever the real rate is.

**The player needs half the time that the table predicts, at every width** [measured]: a loop of 40, 80 or 160 samples takes 1 us at 20, 40 or 80 MHz (7.2.1). Two readings are left, and the time cannot separate them [unknown]:
- (a) The samples leave at twice the width, 40, 80 and 160 MS/s. Then every real tone has **twice its nominal frequency**.
- (b) The rate is that of the table, and P 0x461 counts every loop twice. Then the frequencies are right.

An earlier version preferred 40 MS/s at 20 MHz and expected the rate of the table at 40 and 80 MHz. The second half of that is refuted: the factor is the same at all widths. What the drivers say about it:

| Found in the drivers | Points to |
|---|---|
| The conversion ratios between PHY and radio (`20-radio-2069.md` 6.1) are the same at 20 and 40 MHz in all 123 channels. At 80 MHz the product q * k, in which the channel frequency cancels, is exactly twice as large [both] | the side of the converters runs equally fast at 20 and 40 MHz, and twice as fast at 80 MHz, 40, 40, 80 MS/s, if the samples enter there. The measured times do not follow this pattern, so the samples enter elsewhere, or it says nothing about the player [derived] |
| The tone code has two other settings besides "rate = width": **always 40 MS/s** and always 80 MS/s, whatever the width, with 80 and 160 samples [both]. They belong to a mode of the converters. Newer radios choose it per band and width, with converter clocks of 200, 400 or 600 MHz; the setting "always 40" goes with 400 MHz at 20 and at 40 MHz width [clocks: one driver] | the rate follows the converters, not the channel width |
| For our radio the mode is set once to "rate = width" and never changed [both] | 20 MS/s at 20 MHz. But it is only the assumption of the code; no step of the drivers would notice an error |
| The gain search of 8.3 loads 20 samples, which the code derives as two periods of the tone at rate = width; the predistortion tables have 20, 40 and 80 samples [both] | the same assumption again, no independent proof |
| Tone frequencies in all uses: 1, 2, 4 or 2, 4, 8 MHz by width, 2 MHz for the silent tone. No test tone of a given frequency exists for this PHY, no spur or noise function uses the player, and no register name gives a rate [both] | nothing |

- No filter and no calibration step was found that works only if the tone has its nominal frequency. Twice the frequency stays inside the channel for every tone of sections 7 and 8, so the drivers would work with it unnoticed.
- **If you need a tone of a certain real frequency**, make the test of the frequency in 7.2.1 first. Until then stay at nominal frequencies up to a fifth of the width: with both readings they are inside the channel.

### 7.2 Start
1. Enter deaf mode for the duration of the start. Save the bbmult of each core. Wait 15 us.
2. Clear P 0x471[0].
3. P 0x463 = samples - 1. P 0x461 = 0xffff (loop forever [likely]; a limited count: 7.2.1). P 0x462 = 0x3c.
4. Save P 0x400, then set P 0x400[0].
5. Clear P 0x460[2], then P 0x460[0]. P 0x382[15:14] = 0.
6. For TX IQ/LO calibration set P 0x382[15]. Otherwise set P 0x460[0], with P 0x19e[1] set around it. See 8.2, "P 0x382 and the start of the tone".
7. Poll P 0x403[0] = 0, first at once, then every 10 or 20 us, about 1 ms.
8. Restore P 0x400. Leave deaf mode.

If step 7 times out, both drivers go on without any message, and a later reading is then worthless [both]. Our advice: treat it as an error. Stop the tone (7.3) and leave closed loop off.

### 7.2.1 A tone that ends by itself: P 0x461
**Both drivers always write 0xffff and stop the tone themselves** [both], in every use of the tone generator. P 0x464 is no count: it is a status that is read once, in the stop, to choose what has to be stopped (7.3). They never use a limited number, so they do not prove that this PHY can do it. For two older PHY types mainline calls the register the loop count, and its code treats 0xffff as
"endless" and every other value as the number of loops minus 1. But there too every caller passes 0xffff.
**On the card the count works** [measured], at 20, 40 and 80 MHz width and in calibration mode too: the tone ends by itself and P 0x464 goes to 0. It counts passes through the buffer, not samples.

**Length of one loop**, with the default number of samples (40, 80, 160 at 20, 40, 80 MHz):

| Width, MHz | Samples in a loop | One loop [measured] | Periods of the search tone (nominal 2, 4, 8 MHz) in it |
|---|---|---|---|
| 20 | 40 | 1 us | 4 |
| 40 | 80 | 1 us | 8 |
| 80 | 160 | 1 us | 16 |

    time = (P 0x461 + 1) * samples / (2 * width in MHz) us          at most 0xfffe = 65535 loops = 65 ms

Measured with silent tones, from the start command to P 0x464 = 0; 11 to 34 us of it belong to the start:

| Setting | Expected | Ends after |
|---|---|---|
| default samples, count 0x01f3, 20, 40 and 80 MHz | 500 us | 511 to 524 us |
| twice as many loops, count 0x03e7, 20, 40 and 80 MHz | 1000 us | 1012 to 1025 us |
| 20 MHz, 80 samples, count 0x01f3 | 1000 us | 1013 to 1024 us |
| 20 MHz, 20 samples, count 0x01f3 | 250 us | 274 to 284 us |
| 20 MHz, 1 sample, count 0xc34f | 1250 us | 1262 to 1273 us |
| 20 MHz, calibration mode, count 0x01f3 | 500 us | 514 to 526 us |

After a stop the player ends within 11 us [measured].

For the gain search of 8.3 the drivers load only 20 samples at every width [both]. The default number gives the same tone. Use it everywhere, otherwise the count means another time.
A silent tone has one sample: even 0xfffe lasts only 1.6 ms at 20 MHz.

| Use | Needed | P 0x461 | Ends after |
|---|---|---|---|
| One round of the gain search | 51 us and the start | 0x01f3 | 0.5 ms |
| One measurement tone of 8.3, both chains one after the other | 1.5 ms at 20 MHz [measured], less at 40 and 80 MHz | 0x09c3 | 2.5 ms |
| The same with the second measurement at 2.4 GHz | 1.4 ms and some register writes | 0x09c3 | 2.5 ms |
| TX IQ/LO, one tone for a whole pass (8.2) | 10 ms for the full pass [measured]; own limit 40 ms | 0xc34f | 50 ms |

**It is a second safety, not a replacement for the stop** [our advice]:
- Always do the complete stop of 7.3. Whether the sequencer returns to receive by itself when the count runs out is [unknown].
- If the count runs out too early, the estimator measures noise and gives a plausible wrong result. So read P 0x464[0] once more after the estimator has finished and **before** the stop. It must still be 1; otherwise discard the result.
- In calibration mode (8.2) the tone is started by P 0x382[15]. The count works there in the same way, and bit 1 of P 0x464 shows the tone [measured]. P 0x382 still reads 0x8a09 when the count has run out, so it does not show the end.
  A tone that ends in the middle of a pass would give wrong coefficients without any error. So read P 0x464 also after the last command of the pass, before the stop, and discard the pass if it is 0.
- The count does not help if the CPU stops while the amplifiers are on for another reason. What protects the amplifiers here is P 0x73e.

**Setting for a silent tone**, as in the tests above: all loaded samples 0, bbmult 0, P 0x73e of both chains at [12] = 1 and [5:4] = 0. Poll P 0x464 until 0, then stop as usual. It runs the transmit sequence, so all guards for a tone apply.
P 0x462 has always been 0x3c, as in the drivers; its effect on the time is [unknown].

**Smallest test of the frequency** [our proposal], with a real tone. Amplifiers held off, 20 MHz width, MAC suspended, set-up of 8.3 (steps 1 to 3), no gain search afterwards: one fixed gain for all tones.
1. Level without a tone: II + QQ of one chain, 0x1000 samples.
2. Nominal tone of 2 MHz. Lower the amplitude or the TX gain until the level is about 20 times the one without a tone; that is the least signal needed. Keep this setting.
3. Nominal tones of 1, 2, 3, 4, 5, 6, 7 and -7 MHz, each below 1 ms, 40 samples. All of them fit into the buffer with whole periods.
4. Reading (b) of 7.1, 20 MS/s: the level stays about the same up to 7 MHz. Reading (a), 40 MS/s: the tones of 5 to 7 MHz lie at 10 to 14 MHz, outside the filters, and the level falls strongly between 4 and 6 MHz.
   Where exactly the filters end and how steeply is [unknown], also whether the estimator sits before the digital channel filter. So judge the shape of the curve, not one value. If it is unclear, repeat at 40 MHz width with the same nominal frequencies: there 7 MHz is inside in any case.
5. Nothing has to be learned from it for the calibrations themselves: they use the samples of the drivers.

### 7.3 Stop
1. Read P 0x464. If bit 0 is set, set P 0x460[1]. If bit 1 is set, clear P 0x382[15].
2. Clear P 0x460[2]. Restore the bbmult values. Reset CCA.

- **P 0x460[1] is never cleared by either driver**, not after the stop and not before the next start. The start changes only bits 2 and 0 and keeps the others, and many tones follow each other in one calibration
  [both]. So the bit clears itself, or only writing it counts [likely]. To be safe, read it before a start and clear it if it is still set; that is our addition.
- **P 0x464 is read once, before the stop**, to choose what has to be stopped: bit 0 = a tone is playing, bit 1 = calibration mode. Neither driver polls it afterwards, waits for it or has a timeout here [both].
  Bits 1:0 = 0 therefore show at most that the player has ended. They do not show that the sequencer is back in receive [unknown].
- **The CCA reset brings the PHY back to receive.** It is the step with a check: it waits until P 0x403[5] = 0 and then until P 0x1f0[4:0] is not 0, about 1 ms each, and a timeout is a fatal error (`10-phy-init.md` 4.1) [both].
  Do not leave it out. Waiting up to 1 ms for P 0x464[1:0] = 0 before it does no harm and is stricter than the drivers. A check that P 0x403 is 0 after it is a good addition [our advice].

### 7.4 I/Q estimator
There are two modes. **All chains together** is used by the gain search of 8.3. **One chain at a time** is used by the measurements of 8.3, and only at 5 GHz; at 2.4 GHz these also take all chains together [both].

1. Hold the ADC: sequence `est_adc_hold`, wait 1 us, restore the three registers, wait 1 us.
2. P 0x272 = number of samples. P 0x271[7:0] = 0x20. Clear P 0x270[1]. Set P 0x270[0].
3. Poll P 0x270[0] = 0, every 10 us, at most 10 ms.
   Both drivers treat a timeout as a fatal error.
4. Per core read (high:low): IQ = P 0x6c1:0x6c0 (signed), II = P 0x6c3:0x6c2, QQ = P 0x6c5:0x6c4.

One chain at a time [both]: steps 1 and 2 once, without setting P 0x270[0]. Then for each chain c:
1. For every **other** chain o save P 0x720, 0x728, 0x721, 0x729 (+ 0x200*o). Then set 0x720[0] = 1, 0x728[0] = 0, 0x721[2] = 1, 0x729[1] = 0. This takes the receive input of chain o out of use [likely], so that its loopback signal does not
   reach chain c. Wait 1 us.
2. Set P 0x270[0] and poll as in step 3. Restore the four registers of the other chains, in reverse order.
3. Read the six result registers of chain c only.

The number of samples applies to each chain, so the time doubles with two chains.

**Rate of the estimator: one sample per 1/width** [measured, without a tone]. 0x4000 samples take 822 to 828 us at 20 MHz, 411 to 418 us at 40 MHz and 206 to 212 us at 80 MHz.
Only the durations depend on it, no result: II, QQ and IQ are used as ratios, or per sample.
**Without a tone** the estimator measures whatever is received, and needs no amplifiers. On the target card chain 1 then shows a correlation between I and Q in the noise at 5 GHz that chain 0 does not have [measured]; meaning, limits and next tests: `20-radio-2069.md` 6.5, step G.

**Can the median of strong received signals replace the calibration of 8.3?** No, but it is worth a trial on chain 1 [derived; neither driver does this]. Values for 5530/80 with 191 loud runs: gain 1.50 %, phase 3.57 degrees on chain 1 [measured].

What speaks for it: the statistical error of this median is about 0.3 degrees if the runs are independent, perhaps 0.6 because several runs fall into one frame. Median and sum differ by 1.2 degrees. With an error of 1.5 degrees in all, the image in the measured part of the channel would fall from about -30 to about -37 dB,
enough for MCS 9.

Why it is not enough:
1. **Only one side of the channel was measured**, 20 to 40 MHz below the centre. A constant phase error and one that grows with the frequency look the same there. P 0x6a0 and 0x6a1 correct only the constant part. If the error is all slope, it has the opposite sign above the centre, and the correction would make it about
   7 degrees there, an image of -24 dB instead of -30. An 80 MHz frame uses both sides. The tones of 8.3 lie on both sides, and the slope filter needs them.
2. **It needs strong traffic in the right place.** On the other channels 1 to 14 of 64 runs were loud, and the medians scatter by several degrees. A quiet channel gives no value, and the quiet runs must not be used: they would put 13 degrees into the correction.
3. Noise of the chain itself falsifies weaker runs: about 13.6 degrees * (quiet power / power of the run). Use only runs with at least 50 times the quiet power (then below 0.3 degrees).
4. Not yet shown: that the value holds at other gains, temperatures and channels.

**Result of the trial** [measured], 2427 MHz, 20 MHz wide, three runs with two visits of 7 s each, alternating every 250 ms. HT MCS 7, one stream, nearly all from one client at -35 to -45 dBm on chain 1:

| Correction a, b (a = 61, 46, 21 is 3.4, 2.6, 1.2 degrees) | Visits | Bad without it | Bad with it | Phase median of chain 1 before and after, degrees |
|---|---|---|---|---|
| 61, 0 (fixed) and 46, 3 (measured) | 5 | 129 of 249, 52 % | 32 of 242, 13 % | 2.4 to 3.0, then 0.5 to 0.6 with a = 61, and 1.7 with a = 46 |
| 21, 2 (measured; too small for 3.4 degrees) | 1, with much traffic | 446 of 2520, 18 % | 263 of 2549, 10 % | 1.2, then 1.3 |
| all, only frames longer than 800 bytes | 6 | 141 of 221, 64 % | 41 of 231, 18 % | - |

- **Here the I/Q mismatch of chain 1 is the main cause of the bad MCS 7 frames**, and the constant correction works with the sign of step 6 of 8.3. MCS 0 to 6 had few errors on both sides. This is shown for 2427 MHz at 20 MHz width, where chain 1 receives
  practically alone, and nearly for one client. It is not shown for 5 GHz, wide channels or chain 0. Bad frames come in groups, so the counts are less certain than they look; but the difference is the same in all visits, and the sides alternate every 250 ms.
- **The estimator sits behind the correction** [measured]: with a and b loaded, the tones of 8.3 show at most 0.19 degrees and 0.28 % that are left. So a median taken with a correction loaded shows only the rest, and a new value must be added to the old one.
  In this trial the medians moved less than the correction: 1.8 to 2.5 degrees for 3.4, about 1 for 2.6, and nothing for 1.2. The set of strong runs is another one each time, which can explain it.
- The value from a median is not reliable: 46 and 21 were too small, measured against the 3.4 degrees that worked best; the true value is not known. In the last visit the strong runs came from other senders too, and the quartiles reached from 0 to 3.7 degrees. So the calibration with the tone stays necessary. It gives 4.9 to 5.1 degrees for this channel (8.3), more than any value of the trial.
- 10 to 18 % are still bad. Whether a better value, the slope filter, chain 0 or the client explains the rest is [unknown].

**Steps of the trial, receive only, chain 1** (chain 0: leave 0; its 1 degree is within the error of the method):
1. Compute a and b with step 6 of 8.3. For the values above: a = 65, b = 13, so P 0x8a0 = 0x041 and P 0x8a1 = 0x00d. The same with the sum of the loud runs: a = 87, b = 14. MAC suspended for the write; slope filter off.
2. Repeat the 2000 runs at the same setting. The phase median of chain 1 should fall to about 0. Twice the value: wrong sign. No change: the write had no effect, read it back.
3. The proof are frames. At 2427 MHz HT frames with MCS 7 arrive at -35 to -41 dBm practically on chain 1 alone, and 74 of 128 are bad, while MCS 0 to 4 have 1 bad of 153 [measured]. Measure the median there with 2000 runs first, then alternate every few seconds between 0 and the
   correction, until each side has some 200 frames of MCS 7. A clear fall of the bad share shows that mismatch was the cause and that the correction works. No change shows only that something else dominates there.
4. Write 0 again at every channel change, and do not store the value. In a driver the registers stay 0 until the calibration of 8.3 has run.

An earlier version did not have the mode for one chain. Without it the measurement at 5 GHz contains crosstalk between the chains; how much is [unknown].

## 8. Calibrations

### 8.1 Register sequence file
`spec/data/40-reg-sequences.csv`. Columns: `sequence`, `step`, `bands`, `widths_mhz` (both "any" if not conditional), `space` (phy or radio),
`register_core0`, `per_core` (1 = repeat for each core with the offset), `keep_mask`, `set_bits`.
New value = (old & keep_mask) | set_bits. keep_mask 0 is a plain write. Steps are in order within one sequence.
Save every register before the first change and write the saved values back at the end. **Exception:** `tssi_ovr_*` and `tssi_path_*` stay in place, see 8.4.

| Sequence | Use |
|---|---|
| `txiqlo_radio` | TX IQ/LO: radio loopback and detector path |
| `txiqlo_afe`, `txiqlo_afe_path`, `txiqlo_override`, `txiqlo_lpf`, `txiqlo_gains` | TX IQ/LO: PHY side |
| `est_adc_hold` | 7.4 |
| `tssi_ovr_extpa`, `tssi_ovr_intpa`, `tssi_path_extpa`, `tssi_path_intpa`, `tssi_zero_gain` | idle TSSI |
| `rxiq_radio`, `rxiq_phy_a`, `rxiq_phy_c`, `rxiq_phy_d` | RX IQ. Order: `a` steps 1-3, then per core `c`, `d`, `a` step 4. `a` step 5 last |
| `temp_radio`, `temp_phy` | temperature |

Fields that are not constant are not in the file. They are:

| Sequence | Where | Write |
|---|---|---|
| `rxiq_phy_d` | before step 21 | P 0x735[10:8] = w[2:0] |
| `rxiq_phy_d` | before step 22 | P 0x735[13:11] = w[5:3] |
| `rxiq_phy_d` | before step 23 | P 0x737[7:0] = w[13:6] |
| `tssi_path_extpa` | section 8.4 | detector routing |
| `tssi_zero_gain` | section 8.4 | zero gain words, R 0x04e[11:9] |

w = analog filter word of the core, read from T 0x07: offset 0x140 + 0x10 * n at 20 MHz, 0x141 + 0x10 * n at 40 MHz, 0x441 + 2 * n at 80 MHz.

"intpa" and "extpa" are the internal and external PA cases of 3.1.

**Corrected at 40 MHz:** in `rxiq_phy_c`, `txiqlo_lpf` and `temp_phy` the filter fields of P 0x73a are 2 (bits 2:0), 0 (bit 3) and 1 (bit 4) at 40 MHz [both]. An earlier version of the file had the values of a clock option that is off by default.
This also concerns the **temperature reading** on 40 MHz channels. A driver made from the old file has to be changed before it transmits on 40 MHz.

### 8.1.1 Amplifiers, radiation, time, and what can be tested without amplifiers

| | TX IQ/LO (8.2) | RX IQ (8.3) | Idle TSSI (8.4) |
|---|---|---|---|
| External amplifiers | **forced off** [both] | **forced off** [both] | **on**, about 0.2 ms per chain (8.4.2) |
| How | P 0x73e[12] = 1 and [5:4] = 0, before the first tone; restored after the last tone stop | the same | - |
| Antenna switch | held on the receive side: P 0x73e[10] = 1, [7:6] = 0 [both] | not held, follows the sequencer [both]; may be held, see below | follows the sequencer |
| Signal at the chip's transmit output | tone, amplitude 250, TX index 20 and 30 | tone, amplitude 181, TX index from 0 (5 GHz) or 10 (2.4 GHz) | none, zero gain |
| Reserved time in the reference | 4.4 ms for each two commands, 8 x 4.4 ms in all | 9.5 ms | 1.55 ms |

- **The hold of the amplifiers is part of both drivers in both calibrations**, and it does not take the tone away from the receiver: with it the level of 8.3 was reached on both bands and both chains, and at 5 GHz with 3 filter steps less than at the start of the search [measured].
- The output stage inside the chip works in both IQ calibrations, and at high gain. What gets through an amplifier that is switched off is radiated. Its strength is in neither driver [unknown].
  So these two calibrations are not "silent". Treat them like a transmission: only on a channel where the card may send, although no amplifier is at risk.
- The air reservation of section 2 is a real frame. Leave it out as long as the driver does not transmit. The calibration works without it; strong signals of others may then disturb it [likely].
- Check before each tone, as a guard of our own: read P 0x73e of both chains back and do not start unless [12] = 1 and [5:4] = 0.
- Restore P 0x73e only after the tone has been stopped (P 0x464[1:0] = 0). In the other order the amplifiers can come on with a tone at the input.

**Holding the antenna switch during RX IQ.** The drivers do not do it, but it can be done like in TX IQ: P 0x73e[7:6] = 0, then [10] = 1, per chain, together with the amplifier bits and before the first tone. P 0x73e is then 0x1400 in both calibrations.
It is already in the save list, and the restore of the whole register ends it. Extend the check before each tone to [10] = 1 and [7:6] = 0.

- **Which value is which side**: [6] = 1 is the transmit or attenuated side, [6] = 0 the normal receive side [likely]. 0x0440 holds the switch on the transmit side during the temperature measurement, and the same bits are set for the predistortion loop, with the amplifiers on [one driver].
  [7] is never set by either driver; its meaning is [unknown].
- **On this board it probably changes nothing at the front-end** [derived, from the likely meanings in `10-phy-init.md` 6.4.1]. With the amplifiers held off and the sequencer in transmit, the state is 0x01, 0x11, 0x21 or 0x31 in table 0x0a when the switch follows, and 0x00, 0x10, 0x20 or 0x30 when it is held.
  Both groups contain the same idle values: 0x00, and 0x40 for chain 1 at 5 GHz. So what keeps the tone away from the antenna is the amplifier override. Holding the switch is a second safety, no reduction to count on.
- **If the receiver counts as on in the front-end state during the tone** [unknown], holding would select the normal receive entry instead of the attenuated one and so switch the external LNA on. Then more of what leaks back reaches the receiver, not less, and holding is the worse choice.
  P 0x73e[11] = 1 with [3:0] = 0 probably keeps the external LNA off [likely: one driver sets [11] and clears [2] and [0] in the predistortion loop]. Neither driver uses it in these two calibrations; do not add it without need.
- **Does the loop use the switch?** Nothing points to it for the main measurement: the drivers set loopback values in the radio (`rxiq_radio`), and TX IQ works with a held switch. That is another loop (a detector in the transmitter), so it is only a hint. The loop of 8.3 is inside the chip [likely].
  **The second measurement at 2.4 GHz is different**: it takes the tone through the normal input, so through whatever path the front-end leaves. Leave the switch free there, as the drivers do. That may be the reason why they do not hold it at all [likely].
- **Recommendation** [our advice]: hold the switch in the main measurement if you want the second safety, and compare once with and without it on the same channel: filter step at the end of the gain search, level, a and b. Equal results (a and b within the scatter of repeated runs) show that the loop does not use the switch.
  A level that rises when the switch is held means the LNA case above: then go back to the setting of the drivers. Always use one setting for the gain search and the measurement.

Tests in the order of their risk:

| Step | TX IQ/LO | RX IQ |
|---|---|---|
| Computation only | gain ladder, digital LO tables | a and b with the numbers of 8.3, slope filter row |
| Hardware, no tone: nothing leaves the chip | set up and restore everything, then compare all registers and tables with a dump made before. Write and read back the coefficients T 0x0c:0x60-0x62, 0x70-0x72. Reception must be as good as before | the same. The estimator can run on received noise: II and QQ must be similar and grow with the receive gain. Write test values to P 0x6a0 and 0x6a1, read back, then 0 |
| Tone with the amplifiers held off | the whole calibration | the whole calibration. Success shows directly in reception: high rates, 80 MHz |
| Amplifiers needed | only to see the gain in transmit quality at another receiver | nothing |

The idle TSSI cannot be measured without the amplifiers: they are part of what it measures. The two IQ calibrations do not need its result, nor closed loop. A driver that only receives can therefore run TX IQ/LO and RX IQ and leave out the idle TSSI.

### 8.2 TX IQ and LO leakage
Corrects the gain/phase mismatch and the carrier leak of the transmitter. Engine registers:

| Register | Meaning |
|---|---|
| P 0x380 | command. 15:12 = 8 + core; 11:8 = type; 7:0 = search parameters [likely]. 15:14 read nonzero while busy |
| P 0x381 | high byte 0x79, low byte 0x76 / 0x87 / 0x98 for 20 / 40 / 80 MHz |
| P 0x382 | 0x8a09 while calibrating, 0 afterwards. [15] = calibration mode on; the other bits see "P 0x382 and the start of the tone" |
| P 0x383 | gain control word, see step 7 |

Types: 0 = IQ, 2 = digital LO, 3 and 4 = analog LO (fine/coarse or the two stages, [unknown]).

Order with respect to the other parts [both]: closed loop is switched off first and its index remembered (4.4). Idle TSSI comes before this calibration if it is due, but nothing here uses it. RX IQ must come after it, because it needs the
result of the partial pass. Closed loop goes back to its former state at the very end. Run the full pass first, then the partial pass, each with all steps below. The MAC is suspended from before the first step until after RX IQ.

**P 0x382 and the start of the tone.** All accesses of a pass, in this order, the same in both drivers:

| Where | Access | [15] afterwards |
|---|---|---|
| step 5, before the start coefficients | write 0x8a09 | 1 |
| step 6, start of the tone: samples loaded, P 0x471, 0x463, 0x461, 0x462, 0x400[0] and 0x460 done (7.2) | clear [15:14] | 0 |
| directly after it | set [15] | 1 |
| directly after it | poll P 0x403[0] = 0, restore P 0x400, wait 5 us, then the first command in P 0x380 | 1 |
| step 7, all commands of both chains | no access | 1 |
| step 9.1, stop of the tone | clear [15], only if P 0x464[1] = 1 | 0 |
| directly after the stop | write 0 | 0 |

- **So [15] is indeed set early**, before the samples are loaded. Whether that already starts something is [unknown]: the drivers read no status there. If it does, an old or empty sample buffer plays until the tone start clears the bit. Amplifiers and switch are already held then (step 3).
- **Writing 0x0a09 in step 5 and setting [15] only at the start is better** [our advice]. Nothing was found that speaks against it:
  - Between step 5 and the tone start no command is given and no result or status is read. Only the start coefficients, the samples and bbmult are written [both].
  - Table 0x0c does not need the bit: both drivers read and write other entries of it while P 0x382 is 0 (bbmult, the IQ pair of RX IQ) [both]. The same holds for 0x40-0x45 of both chains, with P 0x382 = 0x0a09 [measured].
  - The drivers clear the bit themselves just before the real start. Before the first command the register is 0x8a09 either way.
- **Keep the order of 7.2 at the start**: clear [15:14], then set [15], as two writes.
- **[15] must stay 1 from the start of the tone to the last command.** Every command of both drivers runs with it. Whether a command is refused without it is [unknown]; mainline calls the same bit of the older N PHY the enable of the IQ/LO calibration, and sets, clears and sets it again in the same order.
- After the stop always write 0, also when P 0x464[1] was 0 and after an error between step 5 and the start.
- With 0x0a09, P 0x464 and P 0x380 stay 0, so nothing plays. 70 set-ups with restore, without a tone, on 2427, 5300, 5500/20 and 5500/80 left no register and no other table entry different [measured].

The other bits of 0x8a09: [14] is cleared together with [15] at every tone start, also for tones without calibration, and never set [both]. [11], [9], [3] and [0] are written only with this constant [both]. They are settings, not triggers [likely], because some other PHY revisions use another constant at one channel width (0x8304)
and the N PHY others again. What each of them sets is [unknown]. Do not change them.

**Overview of one pass** [both]: save and set up everything; write the start coefficients; start **one** tone; run all commands of chain 0, then all of chain 1, with the same tone playing all the time; write the results; stop the tone; restore.
Full pass 6 commands per chain, partial pass 2. If a chain does not receive at that moment (receive mask 1 or 2), both drivers first switch the receiver to all chains by `10-phy-init.md` 7.2, and back at the end.

1. Per core save P 0x678 and clear bit 0. Enter deaf mode. Save P 0x140, set P 0x140[2:0] = 4.
2. Save and program the radio (`txiqlo_radio`). Registers: 0x01a, 0x01b, 0x01c, 0x01e, 0x01f, 0x024, 0x170.
3. Save the PHY registers 0x19e, 0x40f and per core 0x720, 721, 723, 724, 725, 727, 728, 729, 735, 736, 737, 738, 739, 73a, 73c, 73e, each as a whole.
   Clear P 0x40f[9]. Per core run `txiqlo_afe`, `txiqlo_afe_path`, `txiqlo_override`, `txiqlo_lpf`, `txiqlo_gains`.
   In the partial pass P 0x736 gets 0x022a instead of 0x0152. Then set P 0x19e[6], [7], [8].
   Finish with the ADC hold of 7.4.
4. With P 0x19e[1] set: save the gain words (T 0x07:0x100+n, 0x103+n, 0x106+n) and bbmult (T 0x0c:0x63+4n) of each core. Load the calibration gain from T 0x20, the three gain words and bbmult only:
   index 20 for core 0 and 30 for cores 1 and 2; at 5745 MHz and above 20, 30, 20. Remember the calibration bbmult of each core for step 7.1. bbmult always goes to 0x63+4n and 0x73+4n (3.3).
5. Force the PHY clock on. P 0x382 = 0x8a09 in the drivers; our advice is 0x0a09, see above. Write the start coefficients (stride 8 per core): T 0x0c:0x40,0x41 (IQ) in both passes; 0x43, 0x44, 0x45 (LO) **only in the full pass**.
   Zero for a full search, the previous result for a restart. In the partial pass the three LO words keep what the full pass left there.
6. Check P 0x73e as in 8.1.1. Start a tone of amplitude 250 in calibration mode: nominal 1, 2 or 4 MHz (7.1) for 20, 40 or 80 MHz width, default number of samples. The start does not enter or leave deaf mode here, step 1 has done it [both]. Wait 5 us. Per core clear P 0x73a[8], set P 0x725[10].
   If the samples cannot be loaded, go straight to step 9.
7. For each core, for each command of the list:
   1. At the first command of the core load the gain ladder, with P 0x19e[1] set: `40-iqlo-gain-ladder.csv`, offsets into T 0x0c, 18 entries from 0x00 and 18 from 0x20. There is one ladder, not one per core: it is loaded again for the next core.
      Entry = (bbmult_percent * bbmult / 100) << 8 | env_gain, with the calibration bbmult of this core.
   2. P 0x381 as above. Before type 3 and 4 write 0 to T 0x0c:0x43+8n; before type 4 also to 0x44+8n.
   3. P 0x383 = 0x3d. P 0x380 = command | (8 + core) << 12.
   4. Poll P 0x380[15:14] = 0, first at once, then every 10 or 20 us, 20 ms in all. A timeout is a fatal error in both drivers, see "Errors" below.
   5. Read R 0x144[2] of the core. If set (overload), set and clear P 0x73a[8] and repeat from 3 with the next value of 0x3d, 0x1e, 0x0f, 0x07, 0x03, 0x01. The next command starts with 0x3d again.
   6. Copy the result to the start coefficient, so that later commands build on it, and keep it in memory:

   | Type | Result (stride 7 per core) | Start coefficient (stride 8) |
   |---|---|---|
   | 0 | T 0x0c:0x80, 0x81 | 0x40, 0x41 |
   | 2 | 0x83 | 0x43 |
   | 3 | 0x84 | 0x44 |
   | 4 | 0x85 | 0x45 |

8. After the **full** pass write the final values (stride 4 per core):

   | Value | OFDM | CCK |
   |---|---|---|
   | IQ a, b | T 0x0c:0x60, 0x61 | 0x70, 0x71 |
   | digital LO | T 0x0c:0x62 | 0x72 |

   Digital LO is one 16-bit word, two signed bytes (I and Q order [unknown]).
   Analog LO: the engine leaves it in R 0x002-0x005 of each core [likely]; these four must be saved and restored with the cached result. They are in no save list of this pass, so the clean-up does not touch them.
   After the **partial** pass write nothing here. Its IQ pair goes to a separate software buffer, used only while RX IQ is measured (8.3).
   It is measured with a different loopback setting; loading it for normal transmission would replace the good full-pass values.
9. Clean up in this order [both]:
   1. Stop the tone (7.3; this also writes bbmult and resets the CCA). P 0x382 = 0. Stop forcing the clock. Write the digital LO tables (below).
   2. Set P 0x19e[1]. Per core the three gain words and bbmult. P 0x19e[1] back.
   3. Per core P 0x73e, 0x721, 0x729, 0x720, 0x728, 0x724, 0x736, 0x723, 0x735, 0x737, 0x738, 0x727, 0x73c, 0x725, 0x739, 0x73a. Then P 0x19e, P 0x40f. CCA reset.
   4. The seven radio registers of each core. P 0x140. Leave deaf mode. P 0x678 of each core.

   The stop of the tone writes back the bbmult that was there at the **start of the tone**, which is the calibration value. Only step 9.2 brings back the value from before.

**Time** [measured at 20 MHz width, 2427 and 5180 MHz]: the tone plays 9.8 to 10.0 ms in the full pass and 3.6 to 3.7 ms in the partial pass. One command takes 0.65 to 0.75 ms, type 0 with the parameter 56 about 1.0 ms and type 2 with 67 about 1.1 ms.
There was no overload in any command. The reference reserves 4.4 ms of air for two commands, so about 26 ms for the full and 9 ms for the partial pass, and sets no limit for the whole pass [both]. With six overload values and a timeout just missed each time, one command could take 120 ms.
Our advice: an own limit of **40 ms** for a pass, checked before every start of a command and again after its end, and P 0x461 = 0xc34f, which ends the tone after 50 ms (7.2.1).
A command that starts just before the limit and runs into its timeout of 20 ms can outlast the tone; then the pass is discarded anyway. Log the time of every command, its overload repeats and its result.

**First results** [measured], target card, 20 MHz wide, full pass from zero; three runs at 2427 MHz, one at 5180 MHz:

| Channel, chain | Full pass, a and b | Partial pass, a and b | Digital LO, two signed bytes | Image without the correction |
|---|---|---|---|---|
| 2427, chain 0 | 102 to 103, -27 | 101 to 103, -33 to -34 | 2 2, 1 -1, 0 1 | -26 dB |
| 2427, chain 1 | 40, -19 to -21 | 41 to 42, -12 to -13 | 0 -4, -1 2, -1 -1 | -33 dB |
| 5180, chain 0 | -43, -42 | -42, -48 | 0 1 | -31 dB |
| 5180, chain 1 | -138, 8 | -137, 15 | -3 1 | -23 dB |

- The IQ pairs repeat within 2 units, and the full and the partial pass agree within 8. The digital LO values are small and change by a few units from run to run.
- The last column is [derived] under the assumption that one unit is 1/1024, as for the receiver [likely]: 20 log10(sqrt(a^2 + b^2) / 2048). The test at the end of 8.3 checks the unit.

**Errors.** On a timeout both drivers leave at once **without any clean-up**: the tone still plays, the amplifiers stay held off, and the card is restarted from the beginning [both]. Nothing else is checked, neither the start nor the stop of the tone. Our advice:

| Error | What to do |
|---|---|
| P 0x73e wrong before the tone | no tone; step 9 without the stop; all coefficients 0; message |
| tone does not start (P 0x403[0] stays 1, or P 0x464[1:0] = 0 after the start) | stop (7.3), then as the next row |
| command timeout, or own limit of the pass reached | stop the tone. If P 0x464[1:0] becomes 0, the CCA reset succeeds and P 0x380[15:14] = 0: complete step 9, coefficients T 0x0c:0x60-0x62, 0x70-0x72 (+4n) = 0, digital LO tables as below |
| tone does not stop, CCA reset times out, or the engine is still busy after the stop | do **not** restore P 0x73e. Full restart of the core; no transmission before that |
| overload also with the last value 0x01 | the drivers go on with this result. Coefficients of this chain 0 |
| partial pass fails, full pass good | keep the full pass. Do not run RX IQ, or discard its result |

After a timeout the engine may still be busy, and it could then change values that were just restored. So also check P 0x380[15:14] = 0 before every command. If it is not, only a restart helps [our advice].

If all six values of the overload loop (step 7.5) fail, both drivers go on with the last result. Neither driver checks the size of the coefficients. Our advice: log them.

**What is stored per channel:** see section 11. The partial-pass pair is not stored in the cache; it only has to live until RX IQ is done.

Digital LO tables: T 0x42, 0x62, 0x82 (cores 0, 1, 2), 128 entries of 16 bit. Entry i = digital LO value of the core, plus a correction
for cores 1 and 2 at 5 GHz. Add `high` to bits 15:8 and `low` to bits 7:0, each modulo 256. Channel = center channel number.
The vendor writes these tables after each pass, and for the partial pass it uses 0 as the digital LO value, so after a complete calibration
Entry i = correction only. The digital LO value itself is then active only through T 0x0c:0x62 and 0x72. Do the same.

| Core | Channel | Entries | high | low |
|---|---|---|---|---|
| 0 | any | all | 0 | 0 |
| 1, 2 | 2.4 GHz | all | 0 | 0 |
| 1 | below 149 | all | 0 | 0 |
| 1 | 149 and above | 0-26 | -10 | -5 |
| 1 | 149 and above | 27-127 | -20 | 0 |
| 2 | below 100 | 0-32 | -8 | -4 |
| 2 | below 100 | 33-127 | -10 | -14 |
| 2 | 100 and above | 0-28 | -6 | -5 |
| 2 | 100 and above | 29-127 | -10 | -10 |

Command lists for PHY rev 1, without the core bits:

| Pass | First time | Restart from the previous result |
|---|---|---|
| full | 0434 0334 0084 0267 0056 0234 | 0423 0334 0073 0267 0045 0234 |
| partial | 0084 0056 | 0073 0045 |

Result marker: T 0x0c:0x5f = 0xacdc after a successful calibration.
Only cores 0 and 1 are calibrated on this board (2.0).

**Without this calibration**, with all coefficients 0:
- Neither driver holds back frames until it has run. During a scan no calibration is made at all (section 2), and it is only scheduled after a channel change (section 11), so the reference too sends frames on channels without a result [both]. Quality is lower then, but that is no danger.
- How strong the carrier leakage and the mirror image are is in neither driver [unknown]. The digital LO correction is two signed bytes; what one unit means in dB is [unknown], so its range gives no limit.
- The leakage arises at the mixer. With the same gain code it does not get weaker when only bbmult falls [likely]. So at 5 GHz it is equally strong from index 76 to 127, while the signal falls by 17.6 dB up to index 100. **At index 100
  it can be as strong as the signal or stronger.** A bad constellation at index 100 is therefore no fault of the transmit path; judge quality at index 76 or stronger.
- It should not move the detector at index 100: it stays below the signal at index 76, and that is already some 10 dB below the lowest visible power (8.4.4) [estimate]. At index 100 D was 0 [measured]. The idle TSSI does not contain it, because it is measured with zero gain.

### 8.3 RX IQ
Corrects the receiver's gain and phase mismatch, by looping a transmitted tone back.

**Needs the TX IQ partial pass of 8.2 first.** The tone must be clean: a mirror image made by the transmitter looks like an error of the receiver. With a zero pair in step 2 the result contains both errors [derived].

Save before the first change, and restore at the end [both]:

| What | Registers |
|---|---|
| PHY, per core | P 0x720-0x729, 0x730-0x73e, 0x747, 0x678 |
| PHY, common | P 0x401, 0x40f, 0x19e[1] |
| Tables, per core | T 0x07:0x100+n, 0x103+n, 0x106+n; bbmult T 0x0c:0x63+4n; the IQ pair T 0x0c:0x60+4n, 0x61+4n; the TX index in use |
| Radio, per core | the registers of `rxiq_radio`: R 0x020-0x023, 0x03a, 0x03d |

Steps:

1. Enter deaf mode. Per core P 0x6a0 = P 0x6a1 = 0. Disable the slope filter: clear P 0x211[0].
2. Save T 0x0c:0x60, 0x61 (+4n) and load the IQ pair of the TX **partial** pass there.
3. Program PHY (`rxiq_phy_a`, `_c`, `_d`) and radio (`rxiq_radio`). Also P 0x401[2:0] = mask of active cores, P 0x401[14:12] = 0. The P 0x73e steps of `rxiq_phy_c` hold the amplifiers off; the antenna switch stays free in the drivers and may be held (8.1.1).
4. Gain search per core. Tone of nominal 2, 4 or 8 MHz (7.1) for 20, 40 or 80 MHz width, amplitude 181, 0x400 samples.
   Level = (II + 512 >> 10) + (QQ + 512 >> 10). Wanted: 0xb57 to 0x169d. Filter gain steps: `40-rxiq-gain-steps.csv`.
   For each core, before each measurement:
   - P 0x730 = G << 6 | lna2 << 3, with G = P 0x6dc[10:7] read once before the search **for each chain** (P 0x6dc, 0x8dc) [both], and lna2 = 6 at 5 GHz, 0 at 2.4 GHz.
     The fields are those of the gain word in T 0x07:0xf9 (`30-rx-gain.md` 4.1): bits 2:0 LNA1, 5:3 LNA2, 9:6 TIA [derived]. So LNA1 is at its lowest step on both bands. LNA2 is at its **highest** step at 5 GHz, the same as in the initial gain there, and at its lowest at 2.4 GHz.
   - P 0x731 = 4 at 5 GHz, 0 at 2.4 GHz.
   - P 0x734 = lpf_gain0 << 3 | lpf_gain1 of the current step.
   - Set P 0x722[1], [2] and [3], which make these three registers effective.
   - Load the TX gain index (3.3), start value `tx_index_base`.

   Start at step 0 (2.4 GHz) or 4 (5 GHz). One step is about a factor of 2 in level. The rules for each chain [both]:

   | Situation | What happens |
   |---|---|
   | first level in the window | finished |
   | first level L too high | direction "down" for the rest of the search. Jump down by the smallest n of at least 1 with L / 2^n at or below 0x169d, but not below step 1 |
   | first level L too low | direction "up" for the rest. Jump up by the smallest n of at least 1 with L * 2^n at or above 0xb57, but not above step 8. No jump if L = 0 or if the step is already above 8 |
   | later, direction down | finished as soon as the level is not above 0x169d. Otherwise one step down |
   | later, direction up | finished as soon as the level is above 0xb57. Otherwise one step up |
   | step would be above 10 | finished, the level is accepted |
   | step would be below 0 | step 0, and the TX gain index rises by 4. Once it has reached 100, lna2 falls by 1 instead. lna2 already 0: finished |

   - **The direction never turns round.** If the jump or a single step goes past the window, the search is finished and that level is accepted, without any test of the other bound.
   - The jump goes to the nearer edge of the window, not to its middle. A jump to the middle by a rounded logarithm to base 2 differs by at most one step. It is as good, because the window is almost a factor of 2 wide.
   - Turning round once after the jump is a harmless addition of our own, as long as the number of rounds stays limited.

   Keep the settings found for step 5. Stop the tone after every single measurement and start it again for the next [both].
   A chain that is finished is not written any more and keeps its registers and its TX gain while the other goes on.
   The search works on all chains at the same time, each with its own step. Use the estimator for all chains together (7.4).
   These rules end the search after at most about 45 rounds [derived]. Our advice: a limit of 50, and no result for the chain after that.
5. Measure the tones one after the other, amplitude 181. At 5 GHz use the estimator for one chain at a time (7.4) [both]:

   | Width, MHz | Tones, nominal MHz | Samples each |
   |---|---|---|
   | 20 | +1, -1 | 0x3000 |
   | 40 | +2, -2 | 0x3000 |
   | 80 | +4, -4, +8, -8, +16, -16 | 0x4000 |

6. Compute theta and g per tone, average each of them over the tones, then compute a and b once from the averages:

       sin(theta) = -IQ / sqrt(II * QQ)
       g          = sqrt(QQ / II)
       a = round(1024 * g * sin(theta))
       b = round(1024 * g * cos(theta)) - 1024
       clip a and b to -512..511

7. Per core P 0x6a0 = a & 0x3ff, P 0x6a1 = b & 0x3ff. Both drivers write them here, right after the last tone and **before** the restore of step 9; the restore does not touch them.
8. 2.4 GHz only: second measurement through the normal receive path, and a correction of theta, see below. A first version can skip it.
9. Restore, in this order [both]:
   1. The tone is already stopped. Radio registers. Set P 0x19e[1]. P 0x401.
   2. Per core: the three gain words; the TX index in use (3.3); bbmult; then P 0x73e, 0x678, 0x720-0x725, 0x727, 0x726, 0x728, 0x729, 0x732, 0x733, 0x730, 0x731, 0x734, 0x735, 0x737, 0x738, 0x736, 0x739-0x73d, 0x747.
   3. P 0x40f. Trigger the reset-to-receive RF sequence. P 0x19e[1] back. The saved full-pass TX IQ pair to T 0x0c:0x60, 0x61 (+4n). Leave deaf mode.

Notes on saving:
- **bbmult has two places**, T 0x0c:0x63+4n and 0x73+4n (3.3). The drivers read and save only 0x63 and write that value to both, at every change and at the restore [both]. Saving both separately is harmless.
- The estimator registers P 0x270-0x272 and the tone registers are not saved by either driver. If you restore them, never write P 0x270 back with bit 0 set: that starts the estimator.
- If a receive mask of 1 or 2 is set, both drivers switch to all chains for the whole calibration (`10-phy-init.md` 7.2) and back afterwards.

**After the restore nothing is missing** [both]. The last steps are, in this order: the reset-to-receive sequence, which waits for its own end (`10-phy-init.md` 4.2: P 0x403 bit 5 = 0, then 1 us), P 0x19e[1], the TX IQ pair, and the release of deaf mode. There is no CCA reset, no delay and no check between them or after them.
Until the MAC is enabled only the marker T 0x0c:0x5f is written, the results are read for the cache, and closed loop is turned on.
- A CCA reset does belong to the calibration, but earlier: one when deaf mode is entered, and one in every tone stop (7.3). **A run without a tone has only the first of them**, before the registers are changed. So it is not quite the sequence of the drivers.
- For such a run make a CCA reset after step 9.3 and before the release of deaf mode. It is harmless, and with it the run ends at least as clean as the drivers' [our advice].

**Registers that change although nobody writes them** [measured], in a set-up and restore without a tone:

| Register | Seen | In the drivers |
|---|---|---|
| P 0x53d, 0x53e, 0x53f | 0x0f81, 0x9021, 0x0f00 became 0x0f8a, 0x1021, 0x0f05 at 5500/80 and stayed. P 0x53e is 0x9021 at 5300, 0x1021 at 5500/20 and 2.4 GHz | **never written and never used** [both]. Not used by the microcode either, as far as its PHY addresses are constants [microcode]. One driver has a diagnostic listing of all PHY registers of this PHY revision; they are in it, with P 0x53c, and are only printed [one driver] |
| P 0x3bf, 0x3d3, 0x3ee, 0x3ca | not 0, or bit 9 set, together with P 0x53e[6] | the same: only in that listing |
| R 0x041 (chain 0) | 0x22c7, for a short time 0x2247 | bit 7: never. Only [15:12] and [11:8] are set, both to 2, and only in the predistortion calibration, which we leave out [one driver]. They read 2 and 2 here already |
| R 0x04e | 0xe400, for a short time 0x9e00 | only [11:9], in the idle TSSI measurement (8.4), where they get bits 2:0 of T 0x07:0x17e, the "zero gain" value [both]. Here they went from 2 to 7. The other bits: never |
| R 0x050 | 0x000e, for a short time 0x000a | **never** [both] |

- **The meaning of all these PHY registers is [unknown].** They are probably status [likely]: the drivers give them no value at the init, at a channel change or in any calibration, and never put one back. The order of the listing suggests that 0x53d:0x53c and 0x53f:0x53e are two values of 32 bit, high word first [likely];
  results of the estimator are listed in the same way.
- So there is nothing to restore. Whether the new value of P 0x53d-0x53f is a harmless trace or goes with a lasting change of the receiver cannot be told from the drivers. If it were a lasting change, the drivers would have it too: they write the same registers and do not look at these.
- **The three radio registers follow the gain of the receiver**, see the control test below. Before it, the RF sequencer was the likely reason: they changed without a write, came back by themselves, and did so before a set-up too. R 0x04e[11:9] is a gain field in the only place where the drivers touch it, which fits. Not proven; meaning of R 0x041[7] and R 0x050[2] [unknown].
- **No driver waits for them** [both]. The only radio registers that are polled at all in the channel change and the calibrations used here are those of the VCO and the converter calibration (`20-radio-2069.md` 4.2, 4.3). What the calibration waits for is the end of the sequence in P 0x403.
- For the comparison of dumps: leave out the four groups above, but log them. R 0x04e must be compared only while the receiver is held deaf and P 0x403 = 0.

**Settled by a control test on the card** [measured]. In 5 visits (2427 twice, 5300, 5500/20, 5500/80 with a second tuning) the same registers were copied after a pause, deaf mode on and off, a CCA reset, a reset-to-receive sequence, and the whole set-up with restore:
- P 0x53d-0x53f change in pauses too, on every channel. They switch between the same two sets, 0x0f8a 0x1021 0x0f05 and 0x0f81 0x9021 0x0f00. So they are status and no effect of the set-up.
- No register and no table entry changed only with the set-up (6 set-ups per visit, 12 at 5500/80).
- R 0x041, 0x04e and 0x050 of both chains are the same before and after a set-up while the receiver is held deaf and P 0x403 = 0.
- **R 0x04e shows the gain that the receive filters have at the moment**: [14:12] biquad 1, [11:9] biquad 0. Idle, it agrees with the initial gain words (P 0x6dd, 0x8dd) on both chains, and in the set-up with P 0x734 [measured]. While receiving it changes for short times on both chains,
  probably because frames arrive [likely]. R 0x041 and 0x050 mostly change with it; their fields are [unknown].

Examples for step 6, as a test of the computation:

| IQ | II | QQ | a | b |
|---|---|---|---|---|
| 0 | 1000000 | 1000000 | 0 | 0 |
| -20000 | 1000000 | 1000000 | 20 | 0 |
| 20000 | 1000000 | 1102500 | -20 | 51 |
| -50000 | 1102500 | 1000000 | 46 | -50 |

**Time.** All tones of one calibration at 20 MHz width, with the gain search: 3.3 ms at 2.4 GHz without step 8 (6 tones) and 6.2 ms at 5 GHz (7 tones), the longest 0.8 and 1.5 ms [measured]. Step 5 alone is about 2.5, 1.2 and 2.5 ms at 5 GHz for 20, 40 and 80 MHz [derived from the rate in 7.4].
The reference reserves 9.5 ms for everything. An own limit of 50 ms for the whole calibration is ample.

**What the real tone frequency changes here** (7.1): nothing in the computation.
- Steps 4 to 7 use the frequency nowhere: theta, g, a and b come from ratios. The sequence of tones, the samples and the limits of the levels are copied from the drivers and stay right.
- With reading (a) of 7.1 the tones of step 5 lie at twice their nominal frequency. At 20 MHz that is 2 MHz, still near the centre, so the meaning of a and b does not change.
- The slope filter uses the frequencies as numbers, at 80 MHz only. Keep the nominal f_i of the drivers in any case: their table of taps was made for them. With reading (a) the slope per real MHz would be half of what the formula says [derived].
- Computed by ourselves from the rate, and not by the drivers, are only: the times and limits of 7.2.1, the limit for a pass in 8.2, the times given here and the expected times of the tests. The values of P 0x461 and all numbers of samples can stay.

**If it fails.** Neither driver checks the result. Our advice: a chain has no result if II or QQ is 0, if its level at the end of the gain search is outside a quarter to four times the window, or if a or b had to be clipped. Then P 0x6a0 = P 0x6a1 = 0
for that chain, which is the state before the calibration, and a message in the log.

**Limits for a first version** [our advice; neither driver has any]. These are limits of plausibility, not of quality:

| Check | Limit | Remark |
|---|---|---|
| a | -180 to 180, 10 degrees | measured: 3 to 5 degrees at 2427 MHz; 3 and **13** degrees at 5180 MHz, see below |
| b | -128 to 127, 12.5 % | measured: 1.0 to 1.5 % at 2427 MHz, 6 and 8 % at 5180 MHz |
| difference between the tones +f and -f | 2 degrees, 3 % | at 20 MHz. At 80 MHz a phase error that grows with frequency is normal; use the six tones and the slope filter there instead |
| level at the end of the search | a quarter to four times the window | |
| P 0x464[0] after the estimator, before the stop | 1 | otherwise the tone ended early |
| second run with the correction loaded | 1 degree, 1.5 % left | see below |

**A limit never ends the run.** A chain outside of a limit keeps a = b = 0 and gets a message with the measured values; the other chain, the second run and the clean-up go on [our advice].

**Measuring again with a and b loaded** is not in the drivers, but it is a good test. On the target card 0.19 degrees and 0.28 % were left at most [measured], so the estimator sits behind the correction. Read it in this way:

| Rest, compared with the first run | Meaning |
|---|---|
| near 0 | correct; the estimator sits behind the correction |
| the same | the correction did not take effect: check the writes to P 0x6a0 and 0x6a1. Do not use the result |
| twice as large | wrong sign |

**None of these checks finds an error of the transmitter.** What its correction leaves over goes into a and b, is equal at both tones to first order, and disappears in the second run too. What does find it is a source that is not the own transmitter: the noise of the receiver, see "First results" below.

**Second measurement at 2.4 GHz** [both], PHY rev 1 only. In step 5, after the samples of each tone and while the tone still plays: write the saved values back to the radio registers of `rxiq_radio`, take 0x4000 samples, set the loopback values again.
The tone then reaches the receiver through its normal input. Do not hold the antenna switch for it (8.1.1). With index 1 = loopback, 2 = normal path, for each tone and chain:

    P = II + QQ,  r = sqrt(P2 / P1)
    if r >= 42/1024:   sin(theta) = sin1 + r * (sin1 - sin2)
    else:              sin(theta) = sin1

Only theta is corrected. g stays as it was measured in the loopback. (An earlier version of this section said that both are corrected.)

**Slope filter**, 80 MHz only: corrects a phase error that grows with frequency. At 20 and 40 MHz leave it off (P 0x211[0] = 0).

1. Per core, from the six tones, with f_i = signed tone frequency in units of 0.5 MHz (so +8, -8, +16, -16, +32, -32) and theta_i in degrees:

       slope = sum(theta_i * f_i) / sum(f_i * f_i)        degrees per 0.5 MHz
       s     = round(-60 * slope)

   s is the correction needed at 15 MHz, in half degrees.
2. P 0x210[1:0] = 0, P 0x210[2] = 1. Clear P 0x211[1] and [2]. Clear P 0x212[0] and [2], set P 0x212[1] and [3].
3. Row = min(|s|, 10) of `40-rxiq-slope-filter.csv`: 11 signed 16-bit taps, 1024 = 1.0. s >= 0: tap k to P 0x6a4 + k. s < 0: tap k to P 0x6ae - k. Per core.
4. Set P 0x211[0].

After a restore from the cache write the filter again from the cached s, or leave it off.

**Check the filter with the tones before using it** [our advice]. Taken as a plain filter in one of the two branches, at 80 MS/s, the taps turn the phase at 15 MHz by 4.2, 8.3, 12.3, 14.1 ... 31.8 degrees in rows 1, 2, 3, 4 ... 10 [derived], and not by the 0.5 to 5 degrees that s stands for.
A wrong sample rate does not explain a factor of 6 to 8. Probably the hardware weights the taps in another way [unknown]. So measure the six tones again with the filter on: the slope must fall to about 0. If it turns round and grows, leave the filter off.

**First results, and the 13 degrees of chain 1 at 5 GHz** [measured], 20 MHz wide. "Improper part" and its direction as in `20-radio-2069.md` 6.5, step G: the vector x = (II - QQ) / (II + QQ), y = 2 IQ / (II + QQ).

| Setting | Chain 0: phase, gain | Chain 1: phase, gain | Chain 1: improper part, direction |
|---|---|---|---|
| tone, 2427, three runs | -3.3 to -3.5 degrees, -1.2 % | 4.9 to 5.1 degrees, 1.1 to 1.3 % | 8.4 to 9.5 %, -97 to -100 degrees |
| noise, 2427 | too weak to compare | 4.4 degrees, 0.5 % | 7.7 %, -94 degrees |
| tone, 5180, one run | -3.3 degrees, 5.8 % | **13.4 degrees, 8.2 %** | **24.4 %, -109 degrees** |
| noise, 5300, 5500, 5680 | improper part 2.4 to 4.0 % | 11.8 to 13.4 degrees, 8.6 to 9.3 % | 21.9 to 24.7 %, -111 to -112 degrees |
| noise, 5530/80 | -0.7 degrees, 4.3 % | 13.6 degrees, 7.8 % | 24.6 %, -108 degrees |
| strong frames, 5530/80, lower quarter | -1.0 degrees, 0.3 % | **3.6 degrees, 1.5 %** | 6.4 %, -103 degrees |

- **The 13 degrees belong to the receiver, not to the transmitter** [derived, likely]. The noise shows the same mismatch in size and direction, and no transmitter takes part in it. The tone is about 1000 times stronger than the noise, so it is neither additional noise behind the mixer nor a fixed DC offset:
  both would show a much smaller part with the tone. 5180 MHz itself has not been measured with noise yet.
- **The correction of the transmitter works, in the order and with the sign of 8.2** [derived]. Its pair on chain 1 is 0.135 long in the same units. With a wrong sign about twice that would be left in the result, and without effect 0.135. Tone and noise differ by 0.005 to 0.03 on chain 1.
  Noise added behind the mixer makes the noise values up to about a fifth too small, so the true difference may reach 0.05. On chain 0 it is about 0.05, and its pair is 0.06 long. So a rest of the transmitter on chain 0 is possible.
- Both drivers load the pair of the partial pass as a, b to T 0x0c:0x60 and 0x61 (+4n), without a change of sign, and use the same loopback, gains and hold of the amplifiers [both]. No step of them was found that is missing in 8.1 and 8.3.
- **Why strong frames show only 3.6 degrees** is [unknown]. Most likely the mismatch depends on the gain: noise and loopback both have LNA2 at step 6, while strong signals mostly use lower steps (the start values are 5 in the high and 3 in the low clip gain, but 6 again in the middle one) [likely]. Filter gain and LNA1 are not the reason: they differ between noise and loopback.
  The other possibility is the place in the channel, 20 to 40 MHz below the centre. But at 20 MHz width the few strong runs gave 0.2 to 5 degrees too.
- If it depends on the gain, the value of the loopback is right for weak signals and wrong by some 10 degrees for strong ones, which carry the high rates. Both drivers use it without a check [both].
- **Rule until the test below has run**: at 5 GHz do what the limits say, so leave chain 1 at a = b = 0 when it shows more than 10 degrees. Without the correction strong frames have an image of about -30 dB there, with the 13 degrees it would be about -21 dB [derived].

**Where the tone enters the receiver** is [unknown] in detail. The search changes the level with the TX gain index and with LNA2 [both], so the coupling lies behind the gain stages of the transmitter and before LNA2, inside the chip [derived]. The external amplifiers come after it; holding them off changes nothing there.

**Smallest test that separates the cases** [our proposal], 5180 MHz, 20 MHz wide, amplifiers held off as always. P 0x6a0 = P 0x6a1 = 0 on both chains during the whole test.
First, in normal reception and without a tone: 64 runs of 0x4000 samples; the quiet ones give the noise value of this channel. Then one normal calibration up to the end of the gain search, and with the settings found there:

| No. | Tone | LNA2 | Filter step | TX pair | Question |
|---|---|---|---|---|---|
| M0 | **none**, estimator only | 6 | as found, 1 in the first run | partial pass | DC offset and noise; subtract its II, QQ and IQ from all others |
| M1 | +1 and -1 MHz | 6 | as found | partial pass | the normal measurement |
| M2 | +1 MHz | 6 | as found | 0, 0 on both chains | does the pair act, and how large is its unit |
| M3 | +1 MHz | 5 | one higher | partial pass | dependence on the gain |
| M4 | +1 MHz | 3 | three higher | partial pass | the same |
| M5 | +1 MHz | 6 | as found | partial pass | repeat of M1, drift |

- 0x3000 samples, one chain at a time, P 0x461 = 0x09c3. Between the tones only P 0x730, P 0x734 and the IQ pair change; the TX gain index stays and is not loaded again. By the nominal gains (`30-rx-gain.md` 3) the level falls by 1 dB in M3 and by 2 dB in M4.
- 6 tones of 1.5 ms after the search. With the full and the partial pass about 27 ms of tone in all.

| Result | Meaning | Then |
|---|---|---|
| chain 1: M1 within 0.05 of the noise | the mismatch is that of the receiver | as expected |
| M1 away from the noise by more, and M2 nearer to it than M1 | the TX pair is wrong in this loop | do not use RX IQ; check 8.2 |
| M2 - M1 is about 0.13 long on chain 1 and 0.06 on chain 0 | the pair acts, and its unit is 1/1024 | as expected. Another length gives the unit |
| M2 = M1 within 0.02 | the pair does not act in the loop | the transmitter is fully contained in a and b: do not use RX IQ |
| M3 and M4 within 2 degrees of M1 on chain 1 | no dependence on the gain | raise the limit for a to 350, load the values, and let frames decide (11.2, L3) |
| M3 and M4 clearly smaller, 3 to 6 degrees expected | dependence on the gain | at 5 GHz load a and b from the mean of M3 and M4 instead of M1 [our choice], then L3 |
| level in M3 or M4 away from the expected one by more than 3 dB | the tone does not pass LNA2 as assumed | the comparison of the gains is not valid |
| M5 differs from M1 by more than 0.5 degrees or 0.5 % | drift | repeat once |

**That the result moves with the TX pair is no proof of an error of the transmitter**: if the pair works at all, it must move. What counts is the distance of M1 from the noise.
The direction of M2 - M1 says nothing either: the transmitter's part is turned by twice the unknown phase of the loop [derived].
Stop rules: those of 11.2 for tones. A value outside of a limit is a result here and ends nothing.

### 8.4 Idle TSSI
The detector reading with no output power. Needed by closed loop only.

1. Enter deaf mode. Run `tssi_ovr_*`, then `tssi_path_*`.
   In `tssi_path_extpa`, between step 7 and step 8, also per core: set R 0x01a[2], then route the detector:
   core 0: R 0x54b[15:8] = 1. Core 1: R 0x54b[7:0] = 1. Core 2: R 0x54c[15:8] = 1.
2. P 0x401[2:0] and [14:12] = mask of active cores.
3. For the core being measured, save then zero the TX gain: `tssi_zero_gain` step 1; P 0x732 = P 0x733 = P 0x747 = 0, P 0x734[5:3] = 0;
   steps 2 and 3; bbmult = 0; R 0x04e[11:9] = bits 2:0 of T 0x07:(0x17e + 0x10 * n); step 4 (R 0x166[1]); step 5. Wait 100 us.
   The vendor does this on all cores for each core measured.
4. Start a 2 MHz tone with amplitude 0. Wait 100 us.
5. ADC hold (7.4), wait 100 us. Select the sensor of the core: P 0x394 = 0x110 + core, set P 0x393[15].
   Read P 0x012: **once at 20 and 40 MHz**, and the average of 256 reads at 80 MHz [both]. Before each read of it, read P 0x013 and drop the value. Value = register >> 2, as a 10-bit signed number.
   More reads at 20 and 40 MHz do no harm and show the spread; the drivers just do not do it.
6. Stop the tone. Restore P 0x401 and the zero-gain settings (P 0x722, 0x727, 0x732, 0x733, 0x734, 0x73c, 0x747, bbmult, R 0x04e, R 0x166) to their values
   **after** step 1. Also restore P 0x394, then P 0x393, and P 0x40f[9] and P 0x19e[1], which are changed for the reading [both]. The loop does not need the sensor selection of step 5: both drivers put the
   old values of P 0x394 and P 0x393 back before closed loop goes on. Then leave deaf mode. **Do not undo step 1**: closed loop reads the detector through this routing. The vendor also runs step 1
   at each band change, without a measurement. This is step 9 of the channel change (`20-radio-2069.md`): also in a full init, after the PHY registers and tables and before the width setup. Deaf mode
   is already on there, entered in step 6 and left at the end of the channel change [both]. So step 1 always runs in deaf mode, and needs no deaf mode of its own inside the channel change.
7. If fem_2g_pdet_gain = 25 and boardflags3[2:0] = 5, add 15 to the result (the vendor does this on either band).
   P 0x645[9:0] = result. This board has pdet_gain 16, so nothing is added.

### 8.4.1 Which results are usable
**The drivers have no useful check.** Both reject only a result below -512. A 10-bit signed value, or an average of such values, can never be that, so the check never fires. If it did, the driver would
still write the value and then ask for a full restart of the chip: no retry, no default, no old value. Neither driver looks at the spread of the readings or at the difference between the two chains [both].
An earlier version of this section said "results below -512 are invalid"; that is no test at all.

A normal value for this board, its spread and the difference between the chains are in neither driver [unknown]. Only measurements can give them: log all single readings of both chains on several channels.

What the drivers do give is the relation between a reading and the index i of the estimated-power table (section 5). Both have a routine that measures a tone with real power and computes its power with the formula of 5.2 from

    i = (T - reading + 1) >> 3        T = idle value taken as an unsigned 10-bit number (idle + 1024 if idle is negative)

It is part of a calibration, not of the normal start [both]. That the loop uses the same scale is [likely]; a diagnostic calculation in both drivers, 1023 + idle - P 0x648, agrees with it. It follows [derived, not measured]:
- More power gives a **higher** reading and a **lower** i. No power gives i of about 127.
- The idle value has to be **negative**. With 0 or more, the calculation above gives nonsense as soon as the reading rises.
- The reading ends at 511, so the loop cannot see any i below about (514 + idle) / 8. This must be well below i_T, the largest i whose table entry is still at least the target power.
  Condition: **idle <= 8 * (i_T - 8) - 514**, for each chain with its own table. The 8 is a margin of our choice. If the detector saturates before the target is reached, the loop sees too little power and raises the gain.

Our advice for the first version: accept a result only if it is negative, meets this condition, and no single reading is -512 or 511. Otherwise keep closed loop off.

**This does not find a detector that is not connected and reads something in between.** No idle measurement can, because it contains no power. Such a detector shows itself only with power:
the reading stays at the idle value, i stays near 127, and the loop raises the gain. The test for it needs frames of a certain power and is described in 8.4.4. An earlier version asked for it after a single weak frame; that cannot work.

**Measured on the target card** at 2437 MHz, three measurements of 64 readings per chain at 45 to 49 degrees C [measured]:

| Chain | Averages | Single readings |
|---|---|---|
| 0 | -424, -424, -424 | -426 to -421 |
| 1 | -453, -453, -452 | -455 to -450 |

This leaves the power table entries from (514 - 424) / 8 = 11 on for chain 0, and from 7 on for chain 1.

At 5180 MHz, 20 MHz wide, twelve measurements of 64 readings per chain in three loads of the driver, at 47 to 52 degrees C, all valid [measured]:

| Chain | Averages | Single readings | P 0x645 of the chain |
|---|---|---|---|
| 0 | -419 once, -418 four times, -417 seven times | -420 to -414 | 0x025d to 0x025f |
| 1 | -440 eleven times, -439 once | -441 to -436 | 0x0248, once 0x0249 |

- The value of chain 0 rises by 2 while the chip warms up by about 5 degrees C. An idle value from a cold chip is therefore slightly wrong later, but by less than one table entry (8 units).
- This leaves the table entries from 12 on for chain 0, and from 9 on for chain 1.
- The target was 60 qdBm on both chains (regulatory limit 66 after the antenna gain). The condition above gave only the limit "negative" (-1), so i_T is 73 or more [derived]. At the target the reading is then at most
  8 * (128 - 73) = 440 above idle, about +23 for chain 0 and 0 for chain 1, far from the end of the range at 511.
- P 0x070 was 0xe500 with the loop on, 0x0500 with it off, and 0x0100 after the reset. No frame was sent.

### 8.4.2 How long the amplifiers are on
- During the measurement the transmit state is entered with the tone start of step 4 and left with the stop of step 6. In between lie two waits of 100 us and the reading: **a little over 200 us per chain** at 20 and 40 MHz [both]. At 80 MHz the
  256 reads are added, some milliseconds at most [estimate].
- It is done once for each chain. Both chains are in the transmit state each time, because step 2 selects all active cores, so both amplifiers are on twice [both].
- There is no time limit and no watchdog for it in either driver [both]. A driver that fails between step 4 and step 6 leaves the amplifiers on. Our advice: one exit path that always stops the tone and resets CCA, also after an error.
- Outside the measurement, with closed loop on, neither driver holds the amplifiers off in any additional way [both]. They rely on the front-end table alone: in the receive states it has them off. P 0x73e bit 12 is used for
  that only during the TX IQ and RX IQ calibrations and for a change of the active chains.
- Around the measurement both drivers also give the antenna to Wi-Fi instead of Bluetooth (M 0x6b4 and M 0x6b8), but only at 2.4 GHz and with `boardflags` bit 29. This board has the bit clear: leave it out.

On the target card they were on for 1.36 to 1.59 ms in 27 measurements, with 64 readings per chain from a virtual machine [measured].

### 8.4.3 What is left behind after the measurement
**End of the measurement in the reference**, in this order [both]:
1. Stop the tone (7.3). Its last step is a CCA reset. At that moment the zero-gain settings are still in place, and P 0x401 still has the masks of step 2.
2. Restore the zero-gain settings, then the sensor selection, P 0x40f[9] and P 0x19e[1]. Steps 3 to 6 are then repeated for the next chain.
3. After the last chain restore P 0x401.
4. Leave deaf mode. This writes the fixed values of `10-phy-init.md` 4.3 and makes **no** CCA reset.

Nothing else follows: no separate reset-to-receive sequence, no rewrite of the receive gain or its tables, no radio receive register except the two that were saved (R 0x04e, R 0x166) [both].
The drivers do run a separate reset-to-receive sequence elsewhere: after the RX IQ calibration [both], and in one driver also directly after the CCA reset that follows a change of the power targets (next paragraph) [one driver].
The CCA reset itself seems to run that sequence: it waits for the status bit of the same command, P 0x403[5] [likely]. The event list of reset-to-receive holds every event of transmit-to-receive (`10-phy-init.md` 6.3).

**Closed loop.** When the power targets are changed at run time, both drivers turn closed loop off, write the targets, turn it on again and then make a CCA reset [both]. After a calibration they turn it on without one [both].

**Masks.** P 0x401[2:0] and [14:12] hold **all** active chains during the measurement of each single chain [both]. On this board P 0x401 is 0x7733 in normal operation [measured], so only bit 14 changes, to 0x3733.
By position the four fields match mainline's register for the N PHY: 2:0 transmit on, 6:4 receive on, 10:8 transmit off, 14:12 receive off [likely]. With the mask of one chain only, the other chain would go through the sequence in another way than in
the reference.

**No full receive set-up afterwards.** In a full init the idle TSSI measurement comes after the whole channel set-up, and only a temperature reading follows. In a split calibration it is the last part, and the MAC is enabled right after it [both].
In an unsplit calibration the other calibrations follow, but no receive set-up either. So the reference receives in the state that the measurement leaves. A leftover would be there in the reference too; nothing in the drivers looks for a small
loss of signal, so they give no proof that there is none.

**What can change the receive gain.** Neither driver names a register that the tone, the sequence or closed loop changes by itself and that needs a repair, and both keep closed loop on while they receive. What the hardware changes
inside is [unknown]. But the measurement itself changes settings that act on reception:

| Setting | Why it matters for reception |
|---|---|
| P 0x722[3] with P 0x734 | the same pair fixes the receive filter gain when the reference forces a receive gain (with P 0x722[1], [2] and P 0x730, 0x731) [both]. If bit 3 stays set, this gain no longer follows the gain control [likely]. Normal value of P 0x722: 0 |
| R 0x04e[11:9], R 0x166[1] | saved and restored in the reference; purpose [unknown] |
| P 0x739[7], P 0x73a[7], P 0x725[2], [9] | ADC hold (7.4), on all chains; must be back to the old values. P 0x73a[8] and P 0x725[10] are normally set (`10-phy-init.md` 5.1) |
| P 0x401, P 0x400 | chains used by the sequencer; 0x7733 and 0 |
| P 0x140, 0x2ed, 0x2f1, 0x2f5, 0x2f9, 0x339, 0x6d4[14] | deaf mode |
| step 1 (detector routing) | stays by design. The reference has it in place from each full init or band change on, so it is no difference between before and after a measurement. It is one if a driver runs step 1 only for the measurement |

A channel change within a band rewrites the receive gain settings and tables and makes CCA resets, but it does **not** write P 0x722, 0x732, 0x733, 0x734 or 0x747, R 0x04e or R 0x166, nor repeat the ADC calibration
(`20-radio-2069.md` 5) [both]. Only the PHY init sets P 0x722 to 0; apart from that, only calibrations, measurements and the forced receive gain touch it. So an effect that survives a channel change and ends with a PHY reset fits this group or the ADC. That narrows the search; it is not evidence of a cause.

**How to find out** [our advice]:
1. Read these registers of both chains, table 0x07 and the receive entries of table 0x0a before the measurement, after it, and after the channel change, and compare. Any difference that is not step 1 is a fault in the restore.
2. Compare with a run that changes the channel in the same way but without the measurement. A full PHY reset also repeats the ADC calibration and all tables, so "better after a reset" alone does not point to the measurement.
3. Leave out one part at a time: the closed-loop check, the amplifiers, the tone, everything except the zero-gain settings and their restore.
4. Take raw levels of each chain, in alternating order, with the temperature. The reference corrects the level by 0.07 dB per degree C (`30-rx-gain.md` 7.1), so a few tenths of a dB can be temperature alone.
5. Try one CCA reset between the last restore and leaving deaf mode. It is harmless. The reference does not do it.

Changing the amplifier entries of table 0x0a while the tone runs is not in the reference for this PHY revision. Make sure that the receive entries are unchanged, and that P 0x19e[1] is set during these writes and restored after them.

**Result on the target card** [measured]: nothing that weakens reception stays behind. In the order without, with, with, without, the beacons of one access point on channel 1 were averaged in 8 windows of 6 s each
after a channel change from channel 6. Without a measurement: -79.75 dBm, 45 beacons in each window. After one: -79.80 dBm, 46 beacons. Slow changes between the four parts were larger (up to 3 dB), so an effect below
about 1 dB cannot be excluded. Carrier sense without a frame was as frequent as without the measurement.

### 8.4.4 The first frames: does the detector see power?
**What the drivers do** [both]: nothing. The first frame after a channel change goes out with the loop on and with an index from earlier: the one remembered when the loop was last turned off (4.4), the one cached for the channel, or the default of 20. Which of
them wins in each case was not traced. There is no limit on the number of frames, no test frame and no check of the detector or of the estimate. The calibration with 16 frames per chain (4.4.1) runs only on channels
whose limits are close to the lowest visible power, and its result is not checked either. The estimate in P 0x640[7:0] is used for display. One health check looks for index 127, but only in a power mode that is off on this board.

**P 0x640[7:0] is the measured power, not the target** [both for "estimate", by its use]. It should approach the target only once the loop has settled.

**Lowest visible power.** Both drivers hold a number for the lowest power that the detector can see, and for board type 0x117 it is **20 qdBm = 5 dBm** [both]. It is the T of 6.3.

**From index to power.** No table of it exists [both]. What is known:
- One index step is 0.5 dB: both drivers use this to turn a power difference into an index difference [both], and the loop does too (4.4.2) [measured].
- **The 5 GHz table of radio revision 4 agrees with that** [derived]. Read bits 7:0 and 15:8 of `gaincode_b` as two linear gain factors (bit 7 is 0 in this table; at 2.4 GHz it is 1 and does not count, 8.4.5) and multiply them with bbmult: from index 0 to 76 this gives 0.52 dB per step on average, 2.2 to 3.1 dB for 5 steps, and 1.1 to 2.1 dB for 3 steps. That the fields are linear is [likely], because only then are the steps so even.
  From index 76 on the gain code is constant and only bbmult falls, so the steps are uneven and larger: index 100 is 17.6 dB below index 76.
- The **absolute** power at one index is in neither driver [unknown]. It depends on the amplifier of the board.
- At index 60 the detector gave 3.75 dBm on chain 0 at 5180 MHz (4.4.1) [measured, four frames in two runs]. All other values follow from the table [estimate for this chain and channel, error about 2 dB near index 60, more at both ends]:

| Index, 5 GHz | 20 | 30 | 40 | 45 | 50 | 55 | 57 | 60 | 65 | 70 | 75 | 100 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Power, dBm | 24 | 19 | 14 | 11 | 9 | 6 | 5 | 4 | 1 | -2 | -4 | -23 |

Above about 15 dBm these are calculated numbers only; the amplifier may give less.

**Not corrected after the second run.** The detector gave 3.25, 2 and 0.75 dBm at index 62, 65 and 70, which is about 0.6, 1.2 and 2.8 dB more than the gain table says relative to index 60. But at such small D the conversion is wrong and not the gain table, see "How D depends on the power" below.

**The earlier estimate was 7 dB too low** (-3 dBm at index 60). It took index 20, the start value of both drivers, as the index for the usual target of 16 to 18 dBm. Nothing in the drivers says so: 20 is only a start value, and the loop then goes to the right index, about 38 for 15 dBm on this chain.
**Settled** [measured]: the other explanation, a detector that is sampled before it has settled, is refuted. The three delays that the drivers know gave 62, 62 and 63 at index 60 (4.4.1). Keep the delay of 4.2. The absolute power still needs a power meter.

**Allow for 7 dB in both directions** on other chains, channels and boards [our choice]. The steps below do not rely on the table once the detector answers.

So index 100 is some 28 dB below what the detector can see. Such a frame tests the MAC, the header, the counters, and whether the detector is sampled. It cannot show that the detector sees power.

**Expected reading.** With the table of the chain (5.2), let i20 be the largest i whose entry is 20 qdBm or more. At 5 dBm the reading is then above idle by about

    rise20 = 8 * (128 - i20)

This follows from the scale in 8.4.1 [derived]. It needs the PA parameters of the chain (sub-band 0 for 5180 MHz), which are in the board data of the card and not in this document; calculate i20 and rise20 in the driver and log them.
Neither driver has default values for these parameters, a missing one counts as 0 [one driver]. So there are no "usual values" to calculate with.
**On this card** the driver gives these values [measured board data, derived]. All ten tables fall steadily:

| Chain, band, sub-band | i20 | rise20 | P_H = entry at 123, qdBm | Entry at 127, qdBm |
|---|---|---|---|---|
| 0, 2.4 GHz | 120 | 64 | 14 | 3 |
| 0, 5 GHz, 0 (5180 MHz) | 117 | 88 | 8 | -1 |
| 0, 5 GHz, 1 / 2 / 3 | 119 / 120 / 118 | 72 / 64 / 80 | 10 / 14 / 9 | 0 / 4 / -3 |
| 1, 2.4 GHz | 120 | 64 | 14 | 2 |
| 1, 5 GHz, 0 (5180 MHz) | 117 | 88 | 11 | 4 |
| 1, 5 GHz, 1 / 2 / 3 | 115 / 115 / 116 | 104 / 104 / 96 | 7 / 8 / 8 | 0 / 0 / 1 |

At 5180 MHz the idle values are -417 and -440, single readings are at most 4 away from them, and warming up moves them by 2 (8.4.1) [measured]. So 40 is far above all of that.

**The idle readings have to be quiet too**: if the highest and the lowest idle reading of a chain are more than 16 apart, do not test [our choice; on this card they stay within 4]. With noise of 80 units and more, a detector can pass the test by chance.

**Limit: H = 40, fixed, for every chain and sub-band** [our choice]. Earlier versions used values from rise20, then 32. 32 was too low: the reading was good, but the confirmation had almost no margin left, see below.

**How D depends on the power** [derived from the run in 4.4.1]. The step in dB is that of the gain table:

| Index | Step | D | D changes by the factor | Units per dB, measured | Units per dB by the table of 5.2 |
|---|---|---|---|---|---|
| 60 to 62 | 1.1 dB | 62 to 53 | 1.2 | 8 | 15 |
| 62 to 65 | 1.8 dB | 53 to 36.5 | 1.45 | 9 | 14 |
| 65 to 70 | 2.8 dB | 36.5 to 20 | 1.8 | 6 | 13 |
| 70 to 75 | 2.4 dB | 20 to 12 | 1.7 | 3 | 12 |

- **At the low end D falls by a factor per dB and not by a fixed number of units.** With D below about 30 it goes nearly with the power in mW, above that more slowly. That is how a diode detector behaves [likely]. So the smaller the first D is, the smaller is every difference after it, and a fixed limit fails just there.
- **The conversion is what bends the scale**: the table of 5.2 is a fit for the powers at which the card normally works. Near idle it goes to a fixed power of about -1 dBm, while the real power goes to nothing. So it makes differences at low power too small, 1.75 dB from index 65 to 60 where the gain table has 2.9 dB, and its powers below about 3 dBm are too high [likely].
- Not the reason: a constant offset or noise. Index 100 gives D = 1, and repeated readings differ by 1 at most. Leakage of the carrier does not explain it either; it would show at index 100, where the gain code is the same as at 76.
- Steps of the gain table that are smaller than calculated cannot be excluded without a power meter, but they would have to shrink in just this regular way.
- The earlier text expected 16 units per dB from the table of 5.2. For chain 0 at 5180 MHz that table gives 15 units at 0 dBm, 40 at 2, 54 at 3, 69 at 4, 85 at 5, 104 at 6, 145 at 8, 200 at 10 and 376 at 14.5 dBm. Use it only from about 5 dBm up; there it has not been checked.

**Condition for the test, before the first frame.** Let P_H be the table entry at i = 123: the power at which the reading should reach H. At 5180 MHz it is 8 qdBm (2 dBm) for chain 0 and 11 qdBm for chain 1, so both may be tested.
- P_H at most 16 qdBm (4 dBm): use the test. The first answer then comes at P_max = 7 dBm or less, because the frame before it was below P_H and a step of 5 is at most 3 dB [derived]. All ten sets of this card meet it.
- P_H above 16 qdBm, or a table that does not fall steadily with i: do not test, leave the loop off, log the three parameters.
- Log i20, P_H and the entry at 127 for both chains and all sub-bands.

**The estimate alone proves nothing at low power.** A dead detector, always at idle, shows about the last entry of the table in P 0x640[7:0]. On this card that is at most 1 dBm, 4 dB below a target of 20 qdBm, but with other board data it can be close to the target. Always judge D, the distance from idle, as well.

**Steps** [our advice, no vendor procedure], for one chain, 5 GHz, with the channel, limits and idle TSSI of 6.5 in place, and with the lowest target, 20 qdBm. "Reading" means a valid one in the sense of 4.4.1 (P 0x640[15] = 1), D = P 0x648 - idle of the chain. Never compute D without the valid bit.
**P is the power of a reading**: the larger of P 0x640[7:0] and the table entry for D. **P_max = 28 qdBm (7 dBm)** is the strongest power that a test frame may have [our choice].
Every frame has about 0.1 ms, offset 0 and a group address, so that it is not repeated. One test is: load the index and compare it; check that P 0x640[15] is 0; send one frame; suspend the MAC; read P 0x640, P 0x642 and P 0x648 of both chains.

**After every frame the loop has already chosen another index**, possibly a stronger one than the test allows (4.4.2). So keep the MAC suspended until the next index is loaded and compared, also at the end of the test and after a stop: then loop off or index 100, before the MAC may run.

1. **Preparation.** Measure the idle TSSI. MAC suspended, loop off: P 0x071[10:8] = 0, read back. Loop on, load index 90, then 100 (4.3), compare P 0x640[14:8] each time. Both chains must show no valid reading now.
2. **Index 100**, in every run. Needed: a reading with D from -15 to 15. It shows that the load, the header, the chain, the counter and the reading work in this run too, before a stronger frame goes out.
3. **Search: index 75, 70, 65, 60, 55, 50**, until the first D of **40** or more (H). That index is called I. A D from 16 to 39 is no answer yet; go on. **50 is the last index of the search**, and it is allowed only if the table above plus 7 dB is at or below the limit of the chain (6.1); otherwise stop the search one or more steps earlier.
   No answer up to there: not passed, loop off, no transmission.
4. **Confirm: I + 10, then I again.** Both must hold:
   - I + 10 gives a D that is lower than at I by **16 or more**.
   - I the second time gives the first D within 16.

   Then the chain is **confirmed**. No frame is stronger than I.
5. At the end: loop off, MAC still suspended, P 0x071[10:8] = 4, and the idle TSSI once more. It should be within 8 of the first value.
6. (Was the test with three delays. Done, see above; not needed for other chains.)
7. **Only now leave the index to the loop**, see below.

**Stop, for every frame.** Four reasons, always with loop off and no further frame:
- **Wrong state**: the index read back is not the loaded one, a reading is valid before the frame, or the counters do not fit (6.5 item 14).
- **Too strong or wrong way**: P above P_max, D at or below -16, the reading is 511 or -512, or at index 100 D of 16 or more.
- **Not plausible**: a condition of step 4 fails, or in the search D is more than 8 lower than at the weaker index before, or **with D of 32 or more P 0x640[7:0] is more than 4 qdBm below the table entry for D**.
- **Wrong chain**: the other chain shows a valid reading with D of 16 or more.

**No reading** on the sending chain is not a number and not a reason for a stronger frame: repeat the same index once. Again none: stop, undecided. On the other chain it is the expected result [measured], and no proof that this chain is silent; that follows from the chain mask in the header and the words of 6.5 item 10.

**One upper limit is enough.** An earlier version had a limit for D at each index, calculated from the estimated power. It stopped the second run at index 60 (D = 61, limit 56), although 3.75 dBm is harmless. The estimate is too uncertain for that. Now:
- Before the first answer the **search** is safe for two independent reasons. With a working detector, no answer means less than P_H, so the next frame is below P_H plus 3 dB. With a dead detector only the table protects, and therefore the search ends at index 50: 9 dBm by the table, 16 dBm if the table is 7 dB too low. At 5180 MHz the limit is 16.5 dBm.
- After the first answer only the reading counts, not the table.

**Why the estimate of the loop is checked in one direction only.** A loop that estimates too little raises the power later, up to full gain. One that estimates too much only makes it weaker. 1 qdBm was the largest difference measured (4.4.1); below D = 32 the comparison says little, because there the table is almost flat.

**With an error of 7 dB** [derived from the D measured on chain 0]: a chain that is 7 dB stronger gives the first answer at index 75 with D of about 50, one that is 7 dB weaker at index 50 with about 45. Both can be confirmed. A chain that is weaker still is refused although it may be healthy. That is accepted: not passed, no transmission on this chain and sub-band.

**Why H = 40 and ten steps.** In the search 5 steps are at most 3 dB, so the detector cannot go from "no answer" to more than P_max at once, and six frames cover 13 dB.
- Ten steps are at least 5.0 dB at 5 GHz and 4.7 dB at 2.4 GHz, for every I of the search [derived]. On chain 0 five steps changed D by a factor of 1.7 to 1.8, so ten by about 3: from 40 that is a fall of **about 26**. Even if D goes only with the voltage^1.2, as between index 60 and 62, it is 19 to 20.
- Against it stand 2 units of drift during a whole warm-up and at most 4 units between a single reading and its average (8.4.1) [measured], so at most about 10 between two readings. 16 lies between the two.
- The old rule (H = 32, then I - 3, I, I + 5) passed on chain 0 with differences of 17 and 17, by luck. From D = 32 five steps give a fall of 13 to 14, and a healthy chain would have failed. With H = 32 and ten steps it would be 15 to 21, still too close.
- The new rule applied to the same readings: index 65 with 36 is no answer, I = 60 with 62, then index 70 with 20 is **42 lower**, and index 60 again is within 1.
- **What cannot pass**: a dead or stuck detector never rises. A drift that reaches 40 within the search goes on and does not fall by 16 in the next frame and come back. Noise of that size is refused before the first frame by the spread of the idle readings. A single wrong reading does not pass, because the two frames after it have to fit.
- What the test does not show: the absolute power. A reading with a wrong scale passes. Only a power meter tells that.

**Number of frames.** One for index 100, one to six for the search, two to confirm: 4 to 9. With the repeats for a missing reading the upper limit is **12 frames for one run**; if it is reached, stop as undecided. 12 frames of 0.1 ms are 1.2 ms of transmission.

**Result for chain 0 at 5180 MHz: confirmed** [measured], with the old rule, and the readings meet the new one as well. A run with the new rule is expected to be 100, 75, 70, 65, **60**, 70, 60, that is 7 frames, with D of 1, 12, 20, 36, 62, 20, 62.

**What is still unknown**: the absolute power (no power meter); every other card; chain 1, the other channels and sub-bands, 2.4 GHz and the wider channels; how D depends on the power above index 60; and everything about a loop that runs free, because an index was loaded before every frame so far.

**Step 7: before the loop is left to itself.** Not part of the detector test, and only for a chain with a **confirmed** answer. An earlier version went straight to P 0x071[10:8] = 4 and 32 frames, with a fixed limit "index not below 20". That is too weak, because one movement can be 17 or 31 steps (4.4.2): from 60 and with a target of 60 the index would be 29 at once.
- **Limit for the index, calculated instead of fixed.** From the confirmed frame with index I and its power P, the larger of the two as above: I_t = I - (t - P) / 2 for the target t, in qdBm. Allowed is I_t - 6 to I_t + 6, which is 3 dB each way, and never below 10. Example with I = 60 and P = 15: target 32 gives 51 or 52, target 60 gives 37 or 38.
  Outside of it: loop off **before** the next frame.
- **7a. Test the lower detector limit, at index 100.** Loop off, P 0x641 = 0x7f14 on the core, loop on, load 100, one frame. The low byte is a power in qdBm, and 0x14 is the lowest visible power; both drivers write it in the mode where weak readings are to be ignored [both, for this use]. If the index stays at 100 instead of going to 89, the limit works [our test]: a dead detector can then no longer
  raise the gain. Keep it for all that follows if so, with targets of 32 and more. If the index goes to 89 again, go back to 0x7f80; then there is **no** protection during normal traffic. Whether the limit has side effects, for example on frames with a large offset, is [unknown].
- **7b. Single frames, loop free, P 0x071[10:8] = 0**, MAC suspended after each frame, no load in between, starting from index I with a target of 32 (if the real target is 44 or more, otherwise 20). Up to 8 frames. Before each next frame: new index in the allowed range, D at or above 32 (with the target of 20: 16), and no "not plausible" for the estimate of the loop. The index should come to rest after two or three movements and then stay within 2, and **P, the larger of P 0x640[7:0] and the table entry for D**, within 2 dB of the target. Never compare the target with P 0x640[7:0] alone: a loop that estimates too little would pass.
  One movement may not be enough, because the table of 5.2 makes differences at low power too small. From index 60 to a target of 32 expect 52 at first and then 48 to 50 [estimate].
  Without a load an old reading looks like a new one. Therefore compare the transmit counter too, and expect small changes in P 0x648.
- **7c. The same with the real target**, and the same comparison with P. Calculate I_t anew, from index and P of the last good frame of 7b: it lies nearer to the target than I [our advice]. The first movement is large even for a healthy detector, 14 steps for 32 to 60. So the check before the second frame matters most here.
- **7s. Short frames, after 7c and before the first ACK** [our construction]. Still P 0x071[10:8] = 0, offset 0, MAC suspended after each frame. Use the same kind of frame, to a group address, cut down to 28 bytes with FCS (a null data frame). It lasts exactly as long as an ACK:

| Rate of the 28-byte frame | Time on air | Same as an ACK at |
|---|---|---|
| 12 Mbit/s | 44 us | 6 Mbit/s |
| 36 Mbit/s | 28 us | 24 Mbit/s |

  First part: load the confirmed index I, send the 80 us frame, note D. Load I again, send the 44 us frame; again with the 28 us frame. Second part, only if the first is good: no load in between, up to 8 frames of 28 us as in 7b, with the same limits.

| Result of the short frame | Meaning | What to do |
|---|---|---|
| valid, D within 16 of the long frame, index stays in the range | short frames are measured correctly | responses may be enabled, and they count as evidence |
| P 0x640[15] = 0 and the index unchanged | short frames are ignored | responses may be enabled. They neither help nor harm the loop |
| valid, but D clearly smaller, or the index leaves the range towards stronger | sampled too late | **stop.** No responses with a free loop. Repeat once with the delay 0x96 (4.2), and if that gives the first result, repeat 7b with this delay as well. Both good: keep 0x96 for this chain and band, and log it. Otherwise: no transmission on this chain and band |

  Rule for a check of the detector during operation ("dead detector"): before 7s has passed it may judge only readings after frames of the host of 80 us or more, with SHM 0xE6 and 0x156 (ACK, block ACK sent) unchanged since the last load. After the first result it may judge every valid reading. After the second result a reading belongs to
  the last long frame, and the check must not conclude anything from a time in which only responses were sent. Keep the basic rates at 24 Mbit/s or below, so that no response is shorter than the tested 28 us.
- **7d. P 0x071[10:8] = 4**, written with the loop off. 32 single frames, read after each. This shows whether the index moves only after 16 frames.
- **7e. Normal traffic.** Read the index and the estimate regularly, for example every 100 ms, and turn the loop off if the index leaves the allowed range. This limits the time of a fault but does not prevent it: if the detector fails during operation, one average is enough for full power. The drivers have no protection against that [both]. Only the limit of 7a could be one.

Do the test again for chain 1 before chain 1 may send, with chain mask 2 (`60-data-path.md` 3.4.1), and for every sub-band (4.5). The same steps serve all of 5 GHz.

**Other chains and bands**: 2.4 GHz in 8.4.5, chain 1 and the other sub-bands of 5 GHz in 8.4.6. Do not use the index numbers of this section at 2.4 GHz.

### 8.4.5 2.4 GHz: plan with its own index numbers
For chain 1. Everything of 8.4.4 holds unless this section says something else: the preparation, H = 40, P_max = 28 qdBm, the four reasons to stop, the MAC suspended after each frame, a load before each frame. Our construction; nothing of it has been measured.

**Chain 1 only.** Chain 0 receives some 40 dB less here (`30-rx-gain.md` 7.6), most probably because of its path outside the chip, and such a path would weaken transmission as well [likely].
So for the whole first version **chain 0 never transmits at 2.4 GHz** [our advice]: mask 2 for every class of frame, CCK included, and no rate with two streams. This differs from the drivers, which take chain 0 for CCK and legacy OFDM whenever it is usable [both]. Reception keeps both chains.
What mask 2 means for the header, SHM and PHY: 8.4.6.

**From index to power.** An earlier version said that the table cannot be read from index 60 on. It can: the lower byte of `gaincode_b` has bit 7 set in all 128 entries, so only bits 6:0 are the gain factor [derived, likely]. Then the product of bits 15:8, bits 6:0 and bbmult falls by 0.5 dB per step over the **whole** table,
without the large steps that the 5 GHz table has from index 76 on. That evenness is the evidence for the reading. 3 steps are 1.1 to 2.7 dB and 5 steps 2.2 to 3.8 dB; between 55 and 95, 5 steps are at most 2.9 dB.
The absolute power is [unknown]. The estimate takes index 60 to be as strong as on chain 0 at 5180 MHz, 3.75 dBm, only because both drivers start from index 20 on both bands [both]:

| Index, 2.4 GHz | 45 | 50 | 55 | 60 | 65 | 70 | 75 | 80 | 85 | 90 | 95 | 100 | 120 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Power, dBm [estimate] | 12 | 10 | 6 | 4 | 1 | -1 | -3 | -6 | -8 | -11 | -13 | -16 | -26 |

This estimate is weaker than the one at 5 GHz, where one point was measured. Therefore the search begins lower: with an error of 15 dB in the dangerous direction index 95 would still give only 2 dBm.

**Before the first frame**, in addition to 6.5 and 8.4.4:

| Check | Value |
|---|---|
| channel | 2437 MHz, 20 MHz wide. The only 2.4 GHz channel with a measured idle value: chain 1 -452 to -453 (8.4.1) |
| gain table | read back T 0x20 at index 60: 0x0032, 0xffff, 0xa707 for this board. At 5 GHz the same entry is 0x0039, 0x1700, 0xf32f. A wrong band here makes every number of this section wrong |
| detector gain of chain 1 | T 0x07:0x3dd = 0x0352 (4.5) |
| delay | P 0x071[7:0] = 0xc8, the same as at 5 GHz on this board (4.2) |
| front-end | T 0x0a entry 0x29 = 0x80 and P 0x93e bit 12 = 0 (`10-phy-init.md` 6.4.1). Entry 0x09 of chain 0 = **0x00**, its idle value: then the amplifier of chain 0 stays off even if a mask is wrong. Write it before the idle measurement. This is the one exception to item 7 of 6.5; restore 0x01 before chain 0 is ever to send here. The entries of 5 GHz stay as they are |
| Bluetooth | switched off in the computer. It shares the antenna of chain 1 [likely] |
| P_H of chain 1 | 14 qdBm (3.5 dBm), so the condition of 8.4.4 is met |
| limit | Pmax of the chain at least 20 qdBm, as in 6.5. Example: 20 dBm radiated minus 6 dB of antenna gain is 56 qdBm |

**Series:**
1. **Index 120** first, as index 100 in 8.4.4: D from -15 to 15 needed.
2. **Search: 95, 90, 85, 80, 75, 70, 65, 60, 55**, until the first D of 40 or more; this is I. The last index is 55. It is allowed only if 13 dBm, the estimate plus 7 dB, is at or below Pmax; otherwise stop at 60 (11 dBm).
3. **Confirm: I + 10, then I**, as in 8.4.4 step 4.
4. At the end as in 8.4.4 step 5.

- Expected: 120, 95, 90, 85, 80, 75, 70, 65, **60**, 70, 60, that is 11 frames [estimate]. Limit for one run: **12 frames**, as at 5 GHz. An answer only at 55 uses all 12; if a reading was missing in such a run, it ends as undecided.
- The first answer comes at 6.5 dBm or less: below 3.5 dBm before it, and at most 2.9 dB more.
- **No answer up to 55**: not passed, loop off, no transmission on this chain and band. It can mean a weaker chain as well as a dead detector; the driver does not try to tell them apart and does not go on to stronger frames.
- Afterwards step 7 of 8.4.4 with the same rules. The limits I_t - 6 to I_t + 6 fit better here than at 5 GHz, because the table is even.

**Margin** [derived]: ten steps are 4.7 to 5.4 dB here. If the detector bends as on chain 0 at 5 GHz, D falls from 40 to about 15, by 25. That it does so here is [likely], not measured.

**CCK comes after that**, not in the same run. An access point may use CCK for frames to us, and the answer to them has to be CCK. So CCK cannot be left out at 2.4 GHz for good.
- Test: load I, one OFDM frame of 6 Mbit/s as before; load I, one CCK frame of 11 Mbit/s, then one of 1 Mbit/s, each of 28 bytes to a group address. They last about 0.21 and 0.42 ms with the long preamble. Offset 0. Header: type 0, mask 2, so PHY control 0 = 0x0084, PHY control 2 = 3 and 0, PLCP by `60-data-path.md` 5.1.
- D within 32 of the OFDM frame: good. The same gain code gives a slightly different power or reading for CCK, and how much is [unknown]; the drivers correct for it with entry 17 of T 0x21 (5.3) [both].
- More than 32 apart: no CCK, and log the three readings. Then the driver does not use 2.4 GHz for transmission at all, because it could not answer CCK frames. Do not correct it by hand.

**Chain 0 as a diagnosis** [our idea]: **optional, only after everything else works**, and never a part of the normal start. The same series with mask 1 and entry 0x09 = 0x01. If the detector answers at about the same index as on chain 1, then the transmit path up to the detector is good and the fault lies behind it: switch, connector, cable or antenna. No answer points to the chip side or the amplifier.
Where the detector is connected is [unknown], probably at the amplifier [likely]. It changes nothing for the first version, in which chain 0 stays silent here.

### 8.4.6 Chain 1, and the other sub-bands of 5 GHz
**One chain alone: what has to be set** [both for the header and the four SHM words, which also holds for "chain 1 only" in the drivers]:

| Where | Chain 0 alone | Chain 1 alone | Both |
|---|---|---|---|
| PHY control 0 in the header, bits 9:6 | 0x0040, e.g. 0x0045 for OFDM at 20 MHz | 0x0080, e.g. 0x0085 | 0x00c0 |
| SHM 0x5D4, 0x5D6, 0x5D8, 0x5DA | 1, 1, 1, 0 | 2, 2, 2, 0 | 1, 1, 1, 3 in our first version (`60-data-path.md` 3.4.2) |
| SHM 0x5DC [our advice] | 1 | 2 | 1 |
| P 0x401[2:0], by `10-phy-init.md` 7.2 | 1 | 2 | 3 |
| receive mask P 0x160[2:0], P 0x401[6:4] | 3 | 3 | 3 |
| index register, loop registers | P 0x644, 0x640 to 0x648 | P 0x844, 0x840 to 0x848 | both |

- The chain in PHY control 0 and the SHM words are enough to send on chain 1: for their calibration with 16 frames both drivers leave P 0x401[2:0] at 3 [both]. **For the tests set P 0x401[2:0] to the same single chain** [our advice]: a wrong header can then not switch on the other one [likely].
- Order: 7.2 with the new mask, then the channel set-up with the idle measurement, then the checks of 6.5, then the series. 7.2 writes 0 to P 0x73e and 0x93e, and a chain change after the test makes the test incomplete (4.5).
- Both chains get their own target, cap, limits, tables and idle value at each channel change, also the one that stays silent. Keep the silent one at index 100.
- In the conditions of 6.5, item 10, read mask 2 and the values of this table for chain 1. In the stop reason "wrong chain" the roles are exchanged.
- **Before both chains send together** (P 0x401[2:0] = 3): one confirming frame for each chain alone with the new mask, at its index I, D within 16 of the test. Then one frame with mask 3, both at their own I: both chains must give a valid D within 16 of their own. The limit is then the one for two chains, 12 qdBm less where it is for the sum (6.5). Targets and offsets for normal traffic with two streams, and one more check of the loop: `60-data-path.md` 3.4.2.

**Series for chain 1 at 5180 MHz:** the index numbers of 8.4.4, also 50 as the last one of the search. P_H is 11 qdBm (2.75 dBm), so by the table the first answer is at 60 with D of about 60 [estimate; the gain of chain 1 is unknown, hence again 7 dB in both directions].

The rule is that of 8.4.4 without an exception, for every chain and sub-band: the first D of 40 or more, then I + 10, then I. Expected for chain 1: 100, 75, 70, 65, **60**, 70, 60, that is 7 frames; the limit is 12.
The ten steps are the same number of dB for all of 5 GHz, and the ten tables of this card put D = 40 between 1.75 and 3.5 dBm, so the margins of 8.4.4 apply [derived]. Only chain 0 in sub-band 0 has been measured.

**The other sub-bands.** The tested unit is chain and sub-band (4.5). For each of them:

| | |
|---|---|
| index numbers | those of 8.4.4. Same gain table. That the gain of the amplifier changes by less than 7 dB over the band is an assumption |
| measure again | idle TSSI on the channel itself, as always; then the series |
| other values of the board | detector gain: for chain 0 another one in sub-bands 1, 2 and 3; for chain 1 the same in all (4.5). Estimated-power table (5.2), T 0x21 (5.3), `maxpwr_5g` and the rate reductions (6.1, 6.2) by sub-band |
| P_H | 10, 14, 9 qdBm for chain 0 and 7, 8, 8 for chain 1 in sub-bands 1, 2, 3. All below 16, so all may be tested |
| not again | 7a and 7s of 8.4.4: once per chain and band, because the limit, the delay and the routing do not depend on the sub-band. 7b once more, with 3 frames. 7d once per chain |

| Sub-band | Channels of 20 MHz | 80 MHz blocks, centre | Can it be tested now? |
|---|---|---|---|
| 0 | 36 to 48 | 5210 | yes |
| 1 | 52 to 64 | 5290 | radar channels: only as a station under its access point, see below |
| 2 | 100 to 140; 144 as well | 5530, 5610, 5690 | as sub-band 1 |
| 3 | 149 to 165 | 5775 | where the rules allow it with enough power, see below |

- **Radar channels** (sub-bands 1 and 2) [our advice]. The channel has to be *open* in the sense of `50-core-bringup.md` 11.9.1: a station, and a beacon of the chosen access point within the last second. For the test there are four more rules:
  1. **When.** Only when mac80211 announces a connection (`mgd_prepare_tx`, which may sleep), before the first authentication frame, on the channel of this access point and after one of its beacons. Never on the driver's own account, for example at the start or during a scan. The result is kept (4.5), so this happens once per chain and sub-band.
  2. **Measure first, then listen.** Channel set-up and idle TSSI need no transmission and come before the beacon. Then wait for a beacon, for at most 1 s. No beacon: no test, and the connection fails.
  3. **In step with the beacons.** During the test the MAC is suspended most of the time and hears nothing. So send test frames only within 90 ms after a beacon whose announcements allow it. Not finished by then: loop off, MAC on, wait for the next beacon, check it, go on with the next frame of the series. The index is loaded before every frame anyway, so nothing is lost.
     At step 7 of 8.4.4, where no index is loaded in between, begin the step again. Each of its steps is short enough for one interval [estimate].
  4. **What ends it at once**: a channel switch announcement or a quiet element of count 1 in the beacon, no beacon within 1 s, or the end of the connection attempt. Then loop off, card silent, result "not tested". After a quiet element the test may begin again when the quiet time is over.

  The test frame names the chosen access point: its BSSID and its SSID in the probe request, still with a group address as the receiver. The other access points on the channel then need not answer.
- **Power on radar channels** [our advice]. Radiated limit = the smaller of the kernel's value and **23 dBm**. The 23 dBm (200 mW) are the usual limit for a station without a radar detector of its own [general knowledge]; the kernel does not know that we have none, and its value for sub-band 2 can be higher.
  - **Kernel's value** = the smallest of these, in whole dBm radiated [Linux 7.2.11, mac80211]:

    | Source | Contains |
    |---|---|
    | `vif->bss_conf.txpower`, reported with `BSS_CHANGED_TXPOWER`; leave it out while it is `INT_MIN` | limit of the channel, setting of the user, and the limit of the access point |
    | `hw.conf.power_level`, `IEEE80211_CONF_CHANGE_POWER` | the same, but it is calculated only at a change of the channel or of the user's setting. **A new power constraint in a beacon does not reach it** |
    | `max_power` of every 20 MHz part of the channel | the limit of the country. mac80211 takes only the one of the primary channel |

    (An earlier version named only `power_level`. That was wrong.) The antenna gain is in none of them: subtract it once (6.1).
  - **Transmit power control.** The limit of the access point is the power in its country element minus the power constraint element, or the value of a vendor element, whichever is lower. mac80211 applies it only from the first beacon **after** the association on, and forgets it at the disconnect [mac80211]. Until then the driver subtracts the power constraint (element 32, one byte, dB) of the beacon that opened the channel from the limit of the country itself [our advice].
    Requests for a power report are not answered by mac80211 [mac80211]; the driver need not do it either. Where the rules allow 3 dB more with transmit power control, **do not add them**: take the kernel's number as it is.
  - When `BSS_CHANGED_TXPOWER` or `IEEE80211_CONF_CHANGE_POWER` comes, calculate 6.1 again and write targets, caps, header offsets and the 12 response blocks at once (6.4). If one chain then falls below 20 qdBm (item 3 of 6.5), use one chain only if that is enough, otherwise close the channel and report the loss of the connection.
  - As numbers on this board: chain limit = 4 * (dBm) - 26, minus 12 for two chains (6.1), minus the back-off of 6. So 23 dBm give a target of 60 qdBm for one chain and 48 for each of two; 20 dBm give 48 and 36. The lowest usable radiated limit is 13 dBm with one chain and 16 with two.
  - The search of 8.4.4 ends where the table plus 7 dB reaches the limit of the chain: index 50 at 23 dBm (16.5 dBm conducted), **index 55** at 20 dBm (13.5 dBm), the usual value in sub-band 1.
- **Sub-band 3 with a limit of 14 dBm radiated**, as in some countries: minus 6.5 dB of antenna gain that is 30 qdBm (7.5 dBm). The target is possible, but the search may then end only where the table plus 7 dB is at most 7.5 dBm, at index 70, and there no answer is expected. So leave sub-band 3 out in such a country.
- Centre frequencies decide, also for wide channels: 5210 MHz is in sub-band 0 like 5180. For the first use of another width one confirming frame for each width of a frame in the channel is enough (4.5).

**Order of the tests** [our advice]: chain 0 at 5180 MHz (confirmed); chain 1 at 5180 MHz; chain 1 at 2437 MHz. So each step has only one new thing, first the chain and then the band. After that the confirming frames for both chains together at 5180 MHz, and the other sub-bands as they are needed.

### 8.5 Chain phase table, T 0x11: can stay unused
T 0x11 (48 bit, offsets 0x000-0x1cf) holds phase corrections between the chains, as 11-bit sine and cosine values. Its use for transmit beamforming is [likely].

- Source: rx_phase_cal_2g, or rx_phase_cal_5g_sub0 to _sub3 by 5 GHz sub-band (`50-srom-fields.csv`). Two 8-bit phases per value.
- The vendor writes it at channel setup only if there is more than one chain and the value for the band is not 0. With value 0 it never touches the table.
- So **a driver may leave it out**: not writing it is a state the vendor driver itself runs in. No power control or calibration step here reads it.
- If beamforming is ever added: this board has two chains, so the first condition is met and only the SROM value decides. The entry format is not documented here.

### 8.6 VCO
Only the trigger is repeated; see spec 20 for details and for the wait.

## 9. PA predistortion (PAPD)

- **Which bands use it:** the vendor runs PAPD on a band if it has an internal PA (3.1). It is then on by default. A band with an external PA uses it only if NVRAM
  has `epacal2g` or `epacal5g` nonzero. These two have no SROM field, so a board with an SROM only never uses PAPD with an external PA.
  fem_*_papd_capable is not read by any power control or calibration step. The target board has an external PA on both bands (measured, section 12 item 2), so PAPD stays off [both].
- **What is lost without it:** nothing with an external PA. With an internal PA the amplifier is not linearised: more distortion (EVM and spectral regrowth) near
  full power, which hurts high MCS rates first. Closed-loop average power is still controlled. Without PAPD, lower the targets of an internal PA band;
  by how much must be measured, the binary has no number for it.
- **Keep it off:** per core P 0x678[0] = 0, P 0x678[2] = 0, P 0x678[3] = 0. No table needs to be written. With an external PA this is the normal state.

Tables and registers, in case it is needed later:

| Item | Meaning |
|---|---|
| T 0x47, 0x67, 0x87 (cores 0, 1, 2) | predistortion curve, 64 x 32 bit, cleared before the run |
| T 0x48, 0x68, 0x88 | scaling, 64 x 32 bit, fixed initial contents |
| T 0x43, 0x63, 0x83 | gain offset per TX index, 128 x 16 bit |
| P 0x678 | [0] enable, [2] fixed-index override, [12:4] offset for the override |
| P 0x679 | [15:7] gain offset for closed loop [likely], cleared with a fixed index; [6:0] low bits set to 8 (keep mask 0xff88) after the run |
| P 0x120-0x127, 0x129, P 0x67a[15:14] | engine. P 0x124[0] starts it, poll until 0 |
| P 0x67c | [12] and [13] reference and enable control [likely] |

Outline: MAC suspended, closed loop off, deaf mode; clear tables; per core select the core (P 0x129[1:0]) and the gain index, play a tone, start the engine,
read the curve back and smooth it; restore; then set P 0x678[0] and clear P 0x67c[13] to enable.
This is an outline only. It is not enough to implement PAPD, and a driver does not need it (see above).

## 10. Temperature

**At 40 MHz use the corrected rows of `temp_phy` (8.1).** With the rows of earlier versions the converter runs with a wrong clock setting [likely], and the reading is not trustworthy. Check after the correction: switch between 20, 40 and 80 MHz on a warm card.
The three readings should agree within 2 or 3 degrees C if they are taken directly after each other. This test needs no amplifiers and must be done before the first transmission on a wide channel. The first result for 80 MHz did not agree, see "20 and 80 MHz" below.

1. Suspend the MAC, force the PHY clock on. Save and program `temp_phy` and `temp_radio`. Clear P 0x40f[9]. Save P 0x393, P 0x394.
2. ADC hold (7.4).
3. For each core **that receives** (P 0x160[2:0], see 10.3) select its sensor: P 0x394 = 0x110 + core, set P 0x393[15].
4. Take four readings m0 to m3. For each: set R 0x16e[1], write R 0x00e[1], set R 0x16e[0], write R 0x00e[2], wait 10 us,
   average 8 reads of P 0x013 (register >> 2, as a 10-bit signed number). Sum, then arithmetic shift right by 3.

   | Reading | R 0x00e[1] | R 0x00e[2] |
   |---|---|---|
   | m0 | 1 | 0 |
   | m1 | 0 | 0 |
   | m2 | 1 | 1 |
   | m3 | 0 | 1 |

5. Restore everything. Compute with integer arithmetic (divisions truncate):

       d_n = ((m1 - m0 - m2 + m3) * 8766 / 2) * 256 / G_n / (number of these cores)
       T   = (sum(d_n) + 1902100) / 16384 + tempoffset        degrees C

   G = 527, 521, 522 for cores 0, 1, 2. On this board normally cores 0 and 1, so the number is 2. These constants are for the main radio variant (rev 3, 4).

`tempoffset` in this formula is not the raw board field. Both drivers convert the field first, taken as a signed 8-bit number [both]:

| Board field | tempoffset, degrees C |
|---|---|
| 0xFF, 0 or missing | 0 |
| 0x10 to 0x30 | field - 32, so -16 to +16 |
| 0x31 to 0x7F | +16 |
| 0x01 to 0x0F, 0x80 to 0xFE | -16 |

This board has 0xFF [measured], so its offset is **0**.

- Deaf mode is not used, and no CCA reset follows, in any of the periodic readings [both]. Suspended MAC and forced PHY clock are enough; step 5 puts all registers back.
  The sequence of 7.4 and 8.4 needs deaf mode for its own reasons (received signal, tone), not for the sensor.
- Other temperature fields: `tempsense_slope`, `tempcorrx` and `tempsense_option` are not used for this PHY type [both], so their values on this board (0xFF, 0x3F, 3, all ones) need no
  meaning. `rawtempsense` is a temperature in degrees C, signed 9 bit, all ones = none: both drivers take it only as the first "temperature of the last calibration" (section 11), not as a correction. Here 34.

### 10.0 20 and 80 MHz: different readings
**Measured on the target card:** 50 degrees C at 5300/20 MHz, 58 at 5530/80 about 5 s later, 53 at 5680/20 another 5 s later, then 52 to 53. In earlier runs 80 MHz was also 8 to 9 degrees higher, and rose by another 6 within a minute. At 20 MHz the reading m1 stays constant while m0 follows the temperature;
at 80 MHz m1 changed from -225 to -216 (chain 0) and from -246 to -229 (chain 1).

**All three widths, measured on the target card** at 5180 MHz, warm, receive only, three rounds of 20, 40, 80 and 20 MHz with a few seconds for each. Each value was read directly after a start at this width:

| Width, MHz | Reading, degrees C | m1, chain 0 and 1 | Mean of a and b, chain 0 and 1 |
|---|---|---|---|
| 20 | 57 to 58 | -224, -246 | -222, -223 |
| 40 | 59 to 60 | -218, -238 | -215, -215 |
| 80 | 61 to 62 | -215, -230 | -209, -207 |

So 40 MHz lies between the other two, about 2 degrees above 20 MHz, and 80 MHz about 4. m1 moves in the same order. Every return to 20 MHz gave the old value again within a few seconds. This fits the part that the setting explains below, but it does not exclude a fast heating of the chip.

**What the drivers do** [both]: the width changes only the converter settings in `temp_phy` (P 0x73a and P 0x739, steps 19, 21, 23 and 27). Sensor, number of readings and the constants of the formula are the same for all widths. So for the drivers the results are comparable, and they use one limit. They do not check it.

**Interpretation** [derived, not proven]. Probably both effects are present:
- *The converter reads a little differently at 80 MHz* [likely]. m1 does not depend on the temperature at 20 MHz, so its jump at 80 MHz points to the setting. This alone does not say that the temperature is wrong: a shift that is the same in all four readings cancels in a = m1 - m0 and b = m3 - m2.
- If instead the converter has less gain, by the factor k = 216/225 = 0.96 or 229/246 = 0.93, then x shrinks by this factor. At 50 degrees C (x = -508) the reading is then too high by 2.6 to 4.6 degrees C. To explain all 8 degrees the gain would have to fall by 12 %, more than m1 shows. So **the setting explains
  0 to 5 of the 8 degrees**, if m1 is a fair measure of it.
- *Real heating: plausible in size and speed for the rest.* 80 MHz means four times the converter and filter clock. With 20 to 30 degrees C per watt, a usual value for such a package, 5 degrees need about 0.2 W more [estimate; the drivers contain no power figures]. The chip itself follows within a second or so, the
  board within a minute [estimate]. The slow rise by 6 at 80 MHz within a minute, without any change of settings, is real in any case, and so is at least a part of the 3 degrees that were left after the return to 20 MHz, unless the card was still warming up.

**Meaning for the limit.** Nothing has to be changed: keep 98 degrees C (10.1) at all widths, and use the reading of the current width **without a correction**.
- If the 80 MHz reading is wrong, it is too **high**, which only stops us too early.
- An error of the gain shrinks near the limit, because x goes to 0 at 116 degrees C: at 98 degrees C k = 0.93 makes 1.3 degrees C, and even 12 % only 2.2. An additive error would stay at up to 8 degrees C.
- Do not subtract 8 degrees at 80 MHz. If the heating is real, that would remove the protection. Also do not replace the 80 MHz reading by one taken at 20 MHz before or after.
- With a gain error the reading above 116 degrees C would be too low. That is one more reason for 98 instead of 120.
- The remaining doubt is whether 20 MHz reads too **low**. No measurement at two widths can tell this, only a comparison with a known temperature: the first reading after a cold start, when the whole card has room temperature [our advice].

**Measurement that decides it**, receive only, no amplifiers. In all parts log m0 to m3 of both chains, and take 32 or more reads of P 0x013 per value instead of 8:
1. **Fast alternation.** Warm card. Change between 5500/20 and 5530/80 MHz every 50 to 100 ms, equal times, at least 20 cycles, and read the sensor at the end of each stay. The chip then has nearly the same mean temperature at both widths. The difference of the two averages is the error of the setting, apart from
   a small part of fast heating.
2. **Step.** 60 s at 80 MHz, then change to 20 MHz and read as soon as possible (within 10 ms), then after 20, 50, 100, 200 and 500 ms and 1, 2, 5, 10 and 30 s. Then the other direction. A jump already in the first reading, equal and opposite in both directions: setting. A curve that starts at the old value: heat.
3. **Control:** the same as 2 between 5500/20 and 5680/20, so that the effect of the channel change itself is known; and once with 40 MHz.
4. Do 1 once soon after a cold start and once warm. The difference gets smaller with rising temperature: gain error. It stays the same: additive error.

| Result of 1 and 2 | Conclusion |
|---|---|
| difference below 3 degrees C, curves without a jump | the heating is real. 80 MHz needs more attention to heat; the reading is right |
| difference of 3 to 5 degrees C, and a curve after the jump | both, as expected here |
| difference of 8 degrees C, no curve | error of the setting. Check `temp_phy` at 80 MHz: after the writes P 0x73a[6:0] = 0x18 and P 0x739[6:1] = 0x3f on each chain, and that the converter was calibrated at this width (`20-radio-2069.md` 4.3) |

In the evaluation separate (m0 + m1 + m2 + m3) / 4, which is the shift of the converter, from a and b, which carry the temperature. a and b must change alike; if only one of them jumps, the reading is disturbed.

Transmission at 20 MHz does not have to wait for this. For 80 MHz it is a question of accuracy, not of safety, as long as the limit is 98 and no correction is made.

### 10.1 Temperature limit
Both drivers protect the card against heat with this reading.

| Item | Value on this board | Found in |
|---|---|---|
| Limit | hot at **120 degrees C or more**. Fixed for board types 0x111, 0x117 and 0x142; the board data (`tempthresh`, **98** on this board [measured]) is read first and then replaced | both |
| Back to normal | at **115 degrees C or less**. The difference is `temps_hysteresis`, here 5 [measured]; 0, 15 or missing count as 5 | both |
| Between the two | the state does not change | both |
| Period | `temps_period` if it is 1 to 14 s, otherwise 10 s. Here **1 s** [measured] | both, as the start value |
| Variable period | 10 s while hot; longer, up to 900 s, when the chip is cool and sends and receives little | one driver |
| While hot | transmit on chain 0 only, and limit the transmit duty cycle to 50 % | both |
| Last resort | a check about once per second; 13 hot checks in a row: radio off, then a restart of the card from the beginning | both |
| What counts as hot for it | 150 degrees C or more | one driver |
| | the hot state itself, or 120 degrees C or more | the other |

**Duty cycle limit**, for d percent: v = (1600 - 16 * d) / d, integer division; v = 0 for d = 0 or 100 means no limit. v is the pause in 1/16 of the transmit time; 50 % gives 16. Values above 100 are refused.

| SHM (16 bit) | Normal | Hot | |
|---|---|---|---|
| 0xA4 | 0 | 16 | CCK [both] |
| 0xB4 | 0 | 16 | OFDM and everything above [both] |
| 0xD6 | 0 | 0xFFFF | **switch for the two above** [both]. The microcode compares it with a value of the frame before it reads 0xA4 or 0xB4. With 0 it skips the limit [likely, microcode] |

- Both drivers write all three when the interface comes up and at every channel change, and when the hot state changes. Write them after every microcode load: the initial values set only 0xA4, so the other two
  are undefined until then.
- If 0xD6 is left at 0 while hot, the duty cycle limit probably has no effect, without any error.
- "Chain 0 only" needs the chain mask in the headers **and** in the SHM words of `60-data-path.md` 3.4.1. Otherwise ACK, CTS and block ACK still use both chains.

What goes wrong without it: nothing in the hardware is known to stop the card before it is damaged [unknown]. A limit that is too high, a reading that is not repeated or a failed reading taken
for "cool" all leave the power amplifier and the chip without protection.

**Which limit to use.** `tempthresh` has no other user for this PHY type: on other boards it is the limit itself (0, 0xFF or missing then mean 150), on our board type both drivers put 120 in its place [both]. So 120 is what the reference does
here, and why it ignores the 98 of its own board data is [unknown]. Our advice for the first version is the lower one: **hot at 98 degrees C or more, normal at 93 or less.** Two reasons:
- We stop instead of throttling, so a limit that is too low costs only throughput.
- A sensor or converter that gives a constant value reads as exactly 116 degrees C (10.2). With 98 that counts as hot without any further test. With 120 it passes as a good reading.

If the card gets close to 98 while it only receives, do not raise the limit; log the eight raw readings and look for the reason first.

Our advice:
- No transmission without this check. Read every 1 to 10 s while transmitting is possible (this board asks for 1 s), and once before the first frame.
- Treat a failed reading (10.2), or one outside about -20 to 150 degrees C, as hot.
- First version: stop transmitting while hot instead of throttling. That is simpler, safer, and does not depend on the three SHM words; still write them as 0, 0, 0.
- For the last resort use the stricter rule: 13 s in the hot state. Then radio off, a message, and no transmission until the temperature is back to normal. The reading needs a running core, so read it after
  the restart and before the first frame.

### 10.2 Failed readings
Neither driver can recognise a failed reading: the result is stored and compared with the limit without any check [both]. The following is derived from the formula of section 10 and is our advice.

For one chain let a = m1 - m0 and b = m3 - m2, and x = a + b. The temperature of that chain alone is T = 116 + 0.130 * x (+ tempoffset). The two halves use opposite sensor polarity, so a and b come from the
same signal and should be about equal [likely].

| T, degrees C | x |
|---|---|
| 25 | -701 |
| 50 | -508 |
| 98 | -139 |
| 116 | 0 |
| 120 | +30 |

- Four equal readings, whatever their value, give x = 0 and T = 116. The same happens if the polarity switch R 0x00e[1] has no effect. This is the most likely kind of failure, and it lies **below** the vendor's limit of 120.
- A reading at the end of the converter range (-512 or 511) is not usable either.
- **Count a chain as failed if its four readings lie within 8 of each other**, or if one is at the end of the range. An earlier version asked for four equal readings. That is not enough: a sensor whose chain does not receive gives for example 4, 4, 4, 3 (10.3) [measured].
  The new rule can hit a right reading only from about 114 degrees C up [derived], and that is hot anyway.
- Do not look at the average of the chains only. With one dead sensor it is (T + 116) / 2: 82 to 86 degrees C were shown at 49 to 57 [measured].
- Once logged values of a good card confirm that a and b are about equal, also count a chain as failed if a or b is not negative. That means about 116 degrees C or more, or a switch without effect. Until then log it only.
- Compare the two chains with each other. They sit on one chip, so a large difference points to a fault. On the target card it was 2 degrees C at most between 43 and 61 degrees C, and a and b differed by 9 or less [measured, 8 readings].
- If a chain that receives fails, the whole reading has failed. Do not use the other chain alone. A chain that is switched off for receiving has not failed, it must be left out (10.3).

### 10.3 Receive mask and temperature
**Measured on the target card**, 2412 to 5680 MHz, 20 MHz wide, 49 to 57 degrees C, 7 of 7 times:

| Receive mask | Sensor of chain 0 | Sensor of chain 1 |
|---|---|---|
| 3 | right | right, at most 1 degree from chain 0 |
| 2 (chain 1 alone) | four readings of 3 or 4: 115 to 116 degrees | right, as with mask 3 |
| 1 (chain 0 alone) | right, as with mask 3 | four readings of 2 or 3: 115 to 116 degrees |

So the sensor can be read only through a receive chain that is on [measured]; probably the converter of the other chain is off [likely].

**What the drivers do** [both]: they set up and read the sensors of exactly the chains in the **present receive mask**, and divide by their number. They do not switch on a chain for the reading, and do not look at the transmit mask.
With one receive chain they therefore rely on one sensor, and compare it with the same limit. When the card is hot they reduce the transmit chains and leave the receive mask as it is.

**Is the sensor of chain 1 enough while chain 0 transmits?** The drivers accept it without any check. What is known:
- The heat of a transmission arises in two places: in the external amplifiers, which are parts of their own beside the chip, and in the chip (output stage of the sending chain, synthesizer, converters, digital part). Neither sensor measures an amplifier. Both feel it only through the board [derived].
- Both sensors are in the radio part of one chip [both, by their registers]. How far apart they are is in neither driver [unknown]. While receiving they differ by 2 degrees at most [measured], but then both chains heat alike. How much they differ while only chain 0 transmits is [unknown].
- On one chip a few degrees are more likely than tens [estimate]. The limit of 98 instead of 120 leaves 22 degrees for it.

**Our advice:**
1. **Read with both chains on.** If the receive mask is not 3: suspend the MAC, set mask 3 by `10-phy-init.md` 7.2, read, set the old mask again, go on. The MAC is suspended for the reading anyway. Both sensors were right directly in such alternating tests [measured].
   Neither driver does this; it is stricter than they are.
2. Compare the **hotter** of the two with the limit, not the average, as soon as chains transmit alone.
3. Simpler for the first transmissions: leave the receive mask at 3 while transmitting is possible. Chain 0 alone as transmitter needs only transmit mask 1. Then the question does not arise.
4. Measure it at the first longer transmission with chain 0 alone and receive mask 3: log both chains once per second. If they stay within 3 degrees of each other, one sensor is enough on this card.

## 11. When each calibration runs

| Event | Action |
|---|---|
| Channel change, result for this channel cached | restore the cache (below), no measurement |
| Channel change, no cache | schedule a full calibration, split in steps |
| Association, start of an AP or IBSS | full calibration including idle TSSI, unless cached (in split mode also in parts, see below). Record the temperature |
| Periodic tick, at least 120 s after the last calibration or check | decide by the rule below |
| PHY init | temperature read once |

Rule for the periodic tick, D = phycal_tempdelta:

| Board value | D used |
|---|---|
| missing | 0 |
| 0 to 64 | as it is |
| above 64 (also 0xff, an unprogrammed SROM) | 40 degrees C |

This board: 0x28, so D = 40 [measured].

- D = 0: temperature is not looked at. Every tick runs a full calibration, so about every 120 s.
- D > 0: skip the calibration if the temperature moved by **less than** D since the last one, **and** less than 900 s have passed, **and** the channel is the same.
  Otherwise run it.

Order of a full calibration [both]: closed loop off; idle TSSI; calibration gains; TX IQ/LO full pass; partial pass; RX IQ; write the marker T 0x0c:0x5f; PAPD if used; save the cache; closed loop on again.
If the channel has changed since the last calibration, TX IQ/LO starts from zero with the first list of 8.2; otherwise with the second, if there is a valid result.
If only one chain receives at the moment, both are switched on for the calibration and the old mask is set again afterwards [one driver].
When split, each part runs in its own air reservation, a few ms apart: gains, TX IQ/LO full pass (11 parts with two commands each; with two chains only the first 6 do something), PAPD if used, partial pass (3 parts), RX IQ, VCO, idle TSSI.
In split mode the idle TSSI part runs only if association or the start of an AP or IBSS asked for the calibration.
The vendor default is split mode. Closed loop is off during each reservation and goes back to its former state after it.

Cached per channel and core: T 0x0c:0x60-0x62 and 0x70-0x72 (+4n), R 0x002-0x005, P 0x6a0, P 0x6a1, the TX index (P 0x640[14:8], written back by 4.3),
idle TSSI, at 80 MHz the slope value s of 8.3, and with PAPD also T 0x47/0x67/0x87 and T 0x43/0x63/0x83. The marker is rewritten after a restore.
The cache is filled only if the marker T 0x0c:0x5f reads 0xacdc at that moment. "Channel" means the whole channel word: centre, width and position of the primary channel. A result for 20 MHz is not used for 40 or 80 MHz.

**All periodic work, and what of it a driver needs.** Both drivers do this from timers of one second, each part with its own interval:

| Work | Needed? | Why |
|---|---|---|
| Temperature limit (10.1), every 1 to 10 s, with the check for failed readings (10.2) | **necessary** as soon as the driver can transmit | the only protection against heat |
| Check for 13 s in the hot state (10.1) | **necessary**, or stop transmitting at once when hot, which makes it superfluous | last resort |
| Duty cycle words at every channel change (10.1) | **necessary**, as 0, 0, 0 | undefined after the microcode load |
| Keeping the index of the loop over off and on (4.3, 4.4) | **necessary** with closed loop | otherwise the gain jumps |
| TX IQ/LO and RX IQ once per channel | **necessary for good quality**, above all at 80 MHz and for MCS 7 to 9 [likely; not measured, 11.1 and `20-radio-2069.md` 6.5]. Not for safety | 8.2, 8.3 |
| Idle TSSI once per channel | **necessary** with closed loop | the reference point of the loop |
| Repeating the calibrations by time and temperature (rule above) | recommended, later. Without it quality falls slowly as the chip warms up. A simple form: repeat all when the temperature has moved by 15 degrees C or more, at a moment without traffic [our advice] | on this board the reference accepts up to 40 degrees C, but at most 900 s |
| New idle TSSI when the temperature moves | recommended; measured drift 2 units for 5 degrees C (8.4.1), so about one table entry for 20 degrees C [derived] | power accuracy |
| VCO trigger again during operation | optional. The reference makes it only as one part of a split calibration, so never on a channel where the calibration is made in one go or comes from the cache | follows slow drift [likely] |
| Noise measurement and carrier-sense threshold (`30-rx-gain.md` 5.2, 6) | optional. The fixed threshold works; the measurement improves the start of reception in noisy places. mac80211 wants a noise value for its statistics | tuning |
| Interference control (`30-rx-gain.md` 8) | optional, leave out | tuning |
| Split calibration, in parts with pauses | optional. It avoids one long pause of about 30 ms. Make the calibration in one go first | comfort |
| Longer intervals for a cool, idle chip | optional, leave out [one driver] | saves power |
| Temperature correction of gain and TR loss (`30-rx-gain.md` 3.1) | not on this board: it needs `gain_cal_temp`, which its SROM does not have | - |
| Switching R 0x885 (`20-radio-2069.md` 6.5) | optional, leave out [one driver] | workaround for high rates |
| Restart after a failed health check of the PHY | optional [one driver]. Count fatal timeouts instead and restart the card after one | robustness |

**Test without amplifiers:** the temperature part completely, also with artificially low limits (for example hot at 50 and normal at 45 degrees C): transmission must be refused, allowed again after cooling, and be refused when a reading is replaced by four equal values.
The timer can also repeat the IQ calibrations, which keep the amplifiers off (but see 8.1.1 for what they radiate).

For a first driver: run TX IQ/LO and RX IQ once after each channel change, with the MAC suspended. The rule above, which repeats a calibration when the temperature has moved, can be added
later. The temperature **limit** of 10.1 cannot: it is needed before the first transmission.

### 11.1 What MCS 7 to 9 need on transmit
**What runs on PHY rev 1 with radio revision 4.** Revision 4 has no branch of its own in any of these parts [both].

| Part | Done? | Note |
|---|---|---|
| Correction of gain and phase between I and Q | **yes**, always [both] | 8.2, types 0. One pair per chain for the whole width; the same for all gain indexes |
| Carrier leakage (LO) | **yes**, always, in the same pass [both] | 8.2, types 2, 3 and 4. There is no separate run for it |
| Correction that depends on the frequency, for transmission | **no** [both] | the slope filter of 8.3 belongs to the receiver |
| PAPD | **no** on this board [both] | external amplifier on both bands, section 9 |
| Power reduction per rate | **yes**, for every frame [both] | 6.2 to 6.4. Keeps the amplifier linear for the high rates |

Order [both], once per channel, the channel meaning centre, width and position of the primary channel:
closed loop off; idle TSSI; calibration gains (8.2 step 4); TX IQ/LO full pass; partial pass; RX IQ; marker; cache; closed loop on. The full pass is the only one that matters for transmission.

**Which errors each rate allows** [derived]. An error g of the gain and p (in radian) of the phase puts a mirror image at 20 log10(sqrt(g^2 + p^2) / 2) dB below the signal, and it counts as error of every subcarrier.
The limits of IEEE 802.11 for a transmitter are the scale; 3 dB are kept for everything else (phase noise, amplifier):

| MCS | Limit | Image at most | Gain error alone | Phase error alone |
|---|---|---|---|---|
| 5 | -22 dB | -25 dB | 11.2 % | 6.4 degrees |
| 6 | -25 dB | -28 dB | 8.0 % | 4.6 degrees |
| 7 | -27 dB | -30 dB | 6.3 % | 3.6 degrees |
| 8 | -30 dB | -33 dB | 4.5 % | 2.6 degrees |
| 9 | -32 dB | -35 dB | 3.6 % | 2.0 degrees |

The leakage falls on the centre, where no data is sent. It disturbs only the one or two subcarriers next to the centre, and only as far as the clocks of the two stations differ. So it matters less than the image, as long as it is well below the signal: judge at index 76 or stronger (8.2).

**What is realistic** [estimate]. From the first results in 8.2 the image of this transmitter without the calibration is about -26 and -33 dB at 2427 MHz and -31 and -23 dB at 5180 MHz on chains 0 and 1 [derived, if the unit is 1/1024]. So chain 1 needs the calibration at 5 GHz, and chain 0 at 2.4 GHz:

| State | One stream | Two streams |
|---|---|---|
| nothing calibrated | MCS 0 to 4 safe, 5 and 6 probable on a good link, 7 by luck | MCS 0 to 4; the worse chain decides |
| TX IQ/LO done, no power reduction per rate | up to 7; 8 and 9 only some dB below the full power | the same |
| TX IQ/LO done and power reduction per rate | up to 9 at 40 and 80 MHz, up to 8 at 20 MHz (9 is not valid there) | the same |
| without the LO part only | no loss at index 76 and stronger [likely]; at weak indexes all high rates get worse | the same |
| without PAPD | no loss [both] | no loss |
| without RX IQ | no loss for transmission. Reception of ACK and block ACK uses low rates | the same |

At 80 MHz the edges of the channel can keep an image that the single pair does not remove. The drivers accept that [both].

**Rule for the driver** [our advice]:
1. Run the full pass once per channel before the first data frame, in the order above. Write all coefficients as 0 if it fails (8.2, "Errors").
2. As long as the calibration or the offsets per rate (6.4) are not in the driver, announce MCS 0 to 7 in the transmit part of the VHT MCS map; with both, MCS 0 to 9. mac80211 uses no rate above the own map [Linux 7.2.11, mac80211].
3. No other limit. If the calibration fails on one channel, traffic goes on, and minstrel finds the best rate by itself. Nothing here is needed for safety.
4. PAPD: never on this board.

**Tests on the card.** Test 1 keeps the amplifiers held off (8.1.1, it counts as a transmission all the same). Tests 2 and 3 need a connection to our own access point with single frames that are acknowledged.

| No. | Test | Limits | Expected | Shows |
|---|---|---|---|---|
| 1 | full pass from zero, then twice again with the restart list, on 2427/20, 5180/20 and 5180/80; log all six results per chain, overload repeats and times | 3 passes per channel, 40 ms per pass, pause of 1 s between | the second and third results agree with each other, and the IQ pair with the first, except for small steps | the search is stable; typical values (8.2). **Done from zero** at 2427/20, three times, and at 5180/20, once [measured]. Open: the restart list and 5180/80 |
| 2 | ladder MCS 4, 5, 6, 7 and, as VHT, 8 and 9 (9 only at 40 and 80 MHz): 200 single frames of 1000 bytes each, one rate block, fixed index, no aggregate. Blocks of 50 frames alternate between coefficients 0 and calibrated. First chain 0 alone, then chain 1 alone, then two streams | the power index of the earlier tests, never stronger; at most 5000 frames per session; access point 2 to 4 m away | share of acknowledged frames at MCS 7 to 9 higher with calibration | gain from TX IQ/LO, per chain |
| 3 | MCS 7, 8, 9 calibrated, at the index of test 2 and 3 and 6 dB weaker | as test 2 | the same or worse when weaker | if it gets **better** when weaker, the amplifier or the driver stage is the limit and not the mixer: check the offsets of 6.2 |

Stop test 1 at once on: command timeout, tone that does not start or stop, P 0x380[15:14] not 0 after the stop, overload also with the last value, SHM 0xE0 or 0x54 rises. After a stop follow "Errors" in 8.2.
Stop tests 2 and 3 on: temperature limit, SHM 0xFC or 0xFE rises, estimate of the power P 0x640[7:0] above the target plus 8 qdBm with the loop on, or above P_max of 8.4.4 with a fixed index, no status record for 2 s, fewer than 20 % acknowledged at MCS 4 (then the link is the problem, not the quality). If a rate has fewer than 5 % acknowledged in both states, leave out the higher ones.
A rate counts as usable when at least 90 % of 200 frames are acknowledged.

### 11.2 What two streams, MCS 8 and 9 and VHT need on receive
**What both drivers do for it on PHY rev 1:**

| Part | Done? | Note |
|---|---|---|
| RX IQ, one pair per chain | **yes**, always, directly after the partial pass of TX IQ/LO [both] | 8.3. On both bands and at every width |
| Slope filter | **only at 80 MHz** [both] | 8.3. Off at 20 and 40 MHz |
| Setting for two streams | **none** besides the chain masks [both] | both chains receive after the normal init; nothing is switched per frame or per peer |
| Setting for VHT, MCS 8 and 9 | **none** [both] | `60-data-path.md` 7.7 |
| LDPC | nothing is written [both] | P 0x1b0[6] is 1 after the reset [measured] |
| Announced rates | MCS 0 to 9 for every stream, before and without any calibration [both] | `60-data-path.md` 4.2 |
| Switching R 0x885 when MCS 8 and 9 fail | only one driver | `20-radio-2069.md` 6.5; leave it out |

So the only thing that is missing for good high rates is the calibration, and its tone needs the partial pass of 8.2. There is no receive-only replacement in the drivers.

**How much is needed.** The image limits of 11.1 hold for the receiver too: 3.6 degrees or 6.3 % for MCS 7, 2.6 or 4.5 % for MCS 8, 2.0 or 3.6 % for MCS 9 [derived]. The error of the sender comes on top, so these are upper bounds. Known without the calibration [measured]:

| Setting | Chain 0 | Chain 1 | Frames |
|---|---|---|---|
| 2427/20 | weak, no statement | 2.4 to 4.6 degrees | HT MCS 0 to 6 good; of the long frames (800 bytes and more) with MCS 7 64 % bad. With a trial correction on chain 1 18 % (7.4) |
| 5530/80, lower quarter of the channel, strong frames | 1 degree, 0.3 % | 3.6 degrees, 1.5 %, quartiles 1.5 to 5.2 degrees | no VHT frame yet without error, and no proof against the receiver either (`20-radio-2069.md` 6.5) |

With the tone of 8.3 [measured]: 2427/20 3.4 degrees on chain 0 and 5.0 on chain 1; 5180/20 3.3 degrees and 5.8 % on chain 0, 13.4 degrees and 8.2 % on chain 1. The last value is probably right only for the highest LNA step (8.3, "First results").

With one stream the good chain dilutes the error of the bad one. With two streams both chains are needed to separate the streams, so the error of the worse chain goes fully into both [derived].

**What is realistic** [estimate from these values]:

| State | One stream | Two streams |
|---|---|---|
| no calibration, 5 GHz | MCS 7 good, 8 at the limit, 9 mostly bad | MCS 5 good, 6 and 7 at the limit |
| no calibration, 2.4 GHz | MCS 6 good, 7 bad for long frames [measured] | not usable: chain 0 is about 40 dB weaker on this card (`30-rx-gain.md` 7.6) |
| RX IQ done, 20 and 40 MHz | up to the highest rate | the same at 5 GHz |
| RX IQ done, 80 MHz, slope filter off | MCS 7 good, 8 and 9 depend on the slope, which is not known yet | one or two steps less |
| RX IQ and slope filter, 80 MHz | up to 9 | up to 9 |

**Rule for the driver** [our advice]:
1. Run RX IQ once per channel directly after the partial pass. If it fails or a limit of 8.3 is exceeded, P 0x6a0 = P 0x6a1 = 0 for that chain. Traffic goes on in any case.
2. Leave the slope filter off until test T3 below has shown that it lowers the slope. Leave out the second measurement at 2.4 GHz at first.
3. Announce:

| What | Before RX IQ works in the driver | Afterwards |
|---|---|---|
| HT, 5 GHz | MCS 0 to 15 | the same |
| HT, 2.4 GHz | MCS 0 to 7, as long as the cause of the weak chain 0 is open | the same; 0 to 15 when it is found |
| VHT, receive part of the MCS map | MCS 0 to 7 for two streams (0xFFF0) | MCS 0 to 9 for two streams (0xFFFA) |
| LDPC reception, short guard interval | yes, as in `60-data-path.md` 4.2 | the same |
| STBC, beamforming, MU | no | no |

   The announcement is fixed per driver version and does not change with the result on a channel: the sender finds the best rate by itself. mac80211 cuts the rates of the peer with this map [Linux 7.2.11, mac80211].
4. Count received frames by format, width, streams, MCS, LDPC and FCS from the beginning (debugfs). All tests below need these counters, and a list of the last frames is misleading (`30-rx-gain.md` 7.7).

**Which question needs what:**

| Question | Listening only | Tone, amplifiers held off | Connection |
|---|---|---|---|
| Are VHT, LDPC, two streams and 80 MHz received at all, at MCS 0 to 7? | **yes**, L1, if somebody sends such frames | - | surest proof, C1 |
| Is the I/Q error constant, or does it grow with the frequency? | partly, L2 | **T3** | - |
| Does a correction help at 5 GHz and for two streams? | **yes**, L3 | - | C2 |
| Which chain limits? | **yes**, L4 | - | - |
| Does the estimator sit behind the correction? | settled: yes | T2 [measured] | - |
| Does the mismatch depend on the gain? | partly, by comparing noise and strong frames | **M1 to M5** of 8.3 | - |
| True values of a and b | no: a median scatters by degrees (7.4) | **T1** | - |
| Is the calibration right? | **yes**, L3 with its values | T2 only shows that it agrees with itself | C2 |
| Long aggregates of 64 KB and more, block ACK, decrypted A-MSDU | no | no | **C1** |

**Listening only.** No tone, amplifiers off. Before each run read SHM 0x54, 0xE0, 0x104, 0x10A, 0x10C, 0x11E, 0x14E, and again after it.
L1, L3 and L4 need traffic between two other stations of which at least one is **not newer than VHT**, for example an access point with HE and EHT switched off. Otherwise there is nothing to receive, and that is no result.

| No. | Test | Limits | Reading |
|---|---|---|---|
| L1 | 5 GHz channel of that traffic, receiver at 80, 40 and 20 MHz in turn, access point entered as known transmitter (`20-radio-2069.md` 6.5, step C) | 10 turns of 30 s each | sort by width, streams, MCS, LDPC. At least 30 frames of a kind, otherwise no statement. Good frames of 80 MHz, of two streams, with LDPC: each settles its question at once |
| L2 | 2000 estimator runs at 80 MHz with a strong access point in the lowest quarter, the same in the highest; median of the loud runs, at least 30 | 2 s of samples per setting | phase of chain 1 equal on both sides: constant error, RX IQ is enough. Opposite sign: slope, the filter is needed |
| L3 | as 7.4: correction on and off in turns of 250 ms, MAC suspended for each write, at 5 GHz with MCS 7, 8 and 9. First a = 65, b = 13 on chain 1 (the median above, 7.4), later the values of T1, at 5 GHz those of M3 and M4 (8.3) | 5 minutes per setting | share of bad frames per MCS for both sides, at least 100 frames of the same sender and similar length on each side. Less bad ones with correction in at least 4 of 5 minutes: it helps |
| L4 | receive masks 1, 2 and 3 in turns of 250 ms (`10-phy-init.md` 7.2), 5 GHz, one stream | 5 minutes | mask 1 better than 3: chain 1 spoils the result. Both single masks worse than 3: normal |
| L5 | a = 180, b = 0 on chain 1, 50 runs on noise, then a = 0, 50 runs; repeat 5 times | 1 s in all | no longer needed: T2 has shown it |

Stop at once if SHM 0x54 or 0xE0 changes, MAC interrupt reason bit 29 appears, or a write to P 0x6a0 to 0x8a1 does not read back; stop a run when interrupt bit 14 (receive FIFO overflow) comes more than once. At the end P 0x6a0, 0x6a1, 0x8a0, 0x8a1 = 0, the address match entry 0, receive mask 3.

**With a tone, amplifiers held off** (8.1.1: it counts as a transmission). Requires test 1 of 11.1, because the partial pass must work.

| No. | Test | Limits | Reading |
|---|---|---|---|
| T1 | partial pass and RX IQ, three times each on 5180/20 and 2427/20; log a, b, the level and the step at the end of the search, per tone theta and g | 50 ms per calibration, 1 s pause, 3 per channel | the three results agree within 1 degree and 1.5 %; the values are inside the limits of 8.3. **Done at 2427/20** [measured]: agreement within 0.3 degrees and 0.3 %, chain 1 at 5.0 degrees. At 5180/20 one run: chain 1 outside of the limit, next the test at the end of 8.3 |
| T2 | measure again with a and b loaded | once per channel | table "Rest" in 8.3. **Done** [measured]: at most 0.19 degrees and 0.28 % left |
| T3 | 5210/80: six tones with the slope filter off, compute s, six tones with the filter on | 3 calibrations | slope falls to less than a third: use the filter at 80 MHz. Otherwise leave it off |

Stop: P 0x73e not as in 8.1.1 before a tone (then no tone), tone that does not start or stop, timeout of the estimator, more than 50 rounds of the search, more than 50 ms, SHM 0x54 or 0xE0 changes. Then the clean-up and the table "Errors" of 8.2.
After T1 to T3 repeat L3 with the new values. **That is the proof**, because neither driver checks its result. Without frames only the comparison with the noise can tell an error of the transmitter from one of the receiver (8.3).

**With a connection to our own access point.** Last, when single frames and aggregates work (`60-data-path.md` 4.1.1).

| No. | Test | Limits | Reading |
|---|---|---|---|
| C1 | download by UDP, 5 GHz, 20, 40, 80 MHz; first one stream without LDPC, then LDPC, then two streams, then MCS 8 and 9. If the access point cannot be set to a rate, sort by the received rate | 60 s per setting | share of bad first MPDUs per kind; a rate is usable when at least 90 % of 200 are good. SHM 0x104 and interrupt bit 14 stay 0 |
| C2 | the best setting of C1 with the correction on and off in turns of 5 s | 2 minutes | rate that the access point chooses, and share of bad frames, for both sides |

Stop: the rules of `60-data-path.md` 4.1.1. Our part are answers and a few frames, at the power that the earlier tests have confirmed.

## 12. Open questions

1. Settled, measured on hardware: radio revision 4. TX gain tables `40-txgain-2g-extpa-r4.csv` and `40-txgain-5g-extpa-r4.csv`; P 0x070[8] is set.
2. Measured on hardware (`50-core-bringup.md` 16.1): fem_*_extpa_gain = 0 (external PA on both bands), fem_*_pdet_gain = 16 (delay 0xc8 in 4.2), fem_*_tssi_two_range = 0,
   fem_ctrl = 2, boardflags3 = 0x00000001: bits 6:4 = 0 (not the fem1 table), bit 11 clear, bit 30 clear (detector gain from the table of 4.5). Still open: rx_phase_cal_*.
3. Which byte of the digital LO word is I and which is Q.
4. Meaning of the analog LO types 3 and 4, and whether the engine writes R 0x002-0x005 by itself.
5. Whether P 0x643 and the per-frame power offset have any effect while closed loop is off. With closed loop on the offset probably acts on each frame at once (6.4.1).
6. Bit position of the second 20 in 80 MHz adjustment (6.2).
7. SROM revision 12 power model; two-range TSSI details.
8. Full PAPD procedure (section 9). Not needed for a working driver.
9. Meaning of the two bytes of P 0x641. Settled: it already holds 0x7f80 before the first write (4.2 step 8).
10. Which value of the frame the microcode compares with SHM 0xD6 (10.1).
11. Settled, measured on hardware: `temps_period` 1, `temps_hysteresis` 5, `tempthresh` 98, `tempoffset` 0xFF (10, 10.1).
12. Why both drivers replace the `tempthresh` of this board type by 120 (10.1).
13. Settled for reception, measured on hardware: the chains differ by 2 degrees C at most, a and b by 9 or less (10.2, 10.3). Open: the difference while only one chain transmits.
14. Settled, measured on hardware: P 0x070 bit 12 is 0 after a reset (4.3).
15. Idle TSSI of this card: measured at 2437 and 5180 MHz (8.4.1). Still open: the upper 5 GHz sub-bands, other widths, and what is normal for other cards.
16. Settled [measured]: P 0x640[14:8] follows a load at once; the readings are 0 until the chain sends; one frame gives a valid reading with P 0x071[10:8] = 0; loading an index clears it; a chain that does not send shows nothing; the loop moves by 11 steps for 21 qdBm after one frame (4.4.1, 4.4.2).
    The detector of chain 0 at 5180 MHz is confirmed with six strengths, D from 1 to 63 (4.4.1), and the delay P 0x071[7:0] does not change the reading; bit 8 of P 0x642 is a flag and not part of the number; a distance of 5 qdBm moves the index by 3.
    Open: the same for the other chains, channels and bands; the unit of the delay; bit 9 of P 0x642; after how many frames the index moves with the setting 4; whether a single movement has a limit above 11; a movement towards weaker;
    whether an aggregate gives one sample (4.4.1) [likely], which needs no test; which entry of T 0x21 belongs to which width, and its unit (4.5, 5.3); whether frames of 28 to 44 us, the length of an ACK, are sampled before they end (4.4.1, 8.4.4 step 7s); whether the lower limit in P 0x641 stops the loop for weak readings (8.4.4 step 7a); whether a CCA reset changes these registers.
17. Whether P 0x460[1] clears itself after a stop, and whether P 0x464[1:0] = 0 says anything about the sequencer (7.3).
18. Whether the PHY hardware can start a transmit sequence without the MAC or the host. Nothing in the drivers or the microcode points to it (`60-data-path.md` 2.6).
19. Settled: an idle TSSI measurement does not weaken reception afterwards (8.4.3) [measured].
20. Output power for a given index on this board. Readings of the detector exist for index 60 to 100 on chain 0 at 5180 MHz; below about 3 dBm their conversion to power is not reliable (8.4.4). Open: index 59 and stronger, the other chain and channels, 2.4 GHz (plans in 8.4.5 and 8.4.6), and the absolute value by a power meter.
21. Strength of the carrier leakage without the TX IQ/LO calibration (8.2). The mirror image follows from the first results there, if the unit is 1/1024; M2 in 8.3 checks the unit. 11.1 test 2 shows the effect on the rates.
22. What is radiated during the IQ calibrations with the amplifiers held off (8.1.1).
23. Calibration results: first values of this card are in 8.2 and 8.3 [measured]. Open: other cards, 40 and 80 MHz, the upper 5 GHz sub-bands, the slope value s. Neither driver has limits for them.
24. How strong the crosstalk between the chains is in the RX IQ loopback (7.4).
25. Settled [measured]: the IQ estimator takes one sample per 1/width (7.4).
26. How much of the higher temperature reading at 80 MHz is an error of the converter setting (10.0). Needs the measurement given there.
27. Settled [measured]: a count below 0xffff in P 0x461 ends the tone, at all widths and in calibration mode (7.2.1). Open: what the sequencer does then. Avoided by the complete stop.
28. Settled [measured]: the estimator sits behind the receive correction P 0x6a0, 0x6a1 (7.4, 8.3).
29. What P 0x53c-0x53f, 0x3bf, 0x3d3, 0x3ee, 0x3ca and R 0x041[7], 0x050 show (8.3). No driver uses them.
30. Whether P 0x382[15] alone starts the player in step 5 of 8.2, and the meaning of P 0x382[14], [11], [9], [3], [0]. Avoided by writing 0x0a09 first.
31. Whether holding the antenna switch changes the result of RX IQ, and which receiver state the front-end sees during the tone (8.1.1). One comparison on the card settles the first part.
32. Real frequency of the tones: nominal or twice as high, the same at all widths (7.1). Only the test of the frequency in 7.2.1 can settle it. No calibration depends on it.
33. How the hardware weights the taps of the slope filter (8.3). Needed only for 80 MHz with the filter on.
34. Whether bit 7 of the lower byte of `gaincode_b` is a flag at 2.4 GHz (8.4.5). If it were part of the gain, index 95 would be only 4 dB weaker than index 60, and index 85 weaker than 90. The start of the search would still be harmless, and a confirmation that does not fit would stop it.
35. How much CCK and OFDM differ in power and in the detector at the same index (8.4.5).
36. Why chain 1 shows 13 degrees at 5 GHz with noise and with the tone, and only 3 to 5 with strong frames: gain or frequency (8.3, tests M0 to M5). Until then chain 1 stays without a correction there.

Which of these can block an implementation: **none of 3, 4, 6 to 10, 12, 13, 15 to 19, 21, 23 to 36.** 5 and 20 do not block the code, but the power of the first frame is only an estimate because of them.
22 blocks no code either; it is the reason why the calibrations count as a transmission (8.1.1).
