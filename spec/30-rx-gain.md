# 30 - Receive gain, clip levels, carrier sense, noise and RSSI (AC PHY rev 1, radio 2069)

Conventions: `PHY 0xNNN` = PHY register, `R 0xNN` = radio register. Chain c (0, 1, 2) adds 0x200*c to per-chain PHY registers and 0x200*c to radio
registers. Register and table access, and the carrier-search hold, are described in `20-radio-2069.md` and `10-phy-init.md`. "2G" and "5G" mean the bands.
**The target board always has two chains, 0 and 1, whatever the chain count in PHY 0x00b reads.** "Every chain", "each chain" and "all chains" below mean these two. Chain 2 is listed
only to complete the register map: do not write its registers and tables, and do not use its noise or signal values.
Statements without a mark were read directly from the register accesses; [likely] is an interpretation, [unknown] is open. [both] = found independently in two
reference drivers for different operating systems.

What is needed for a first working receiver: sections 2, 3, 4 and the default values of 5.1. Sections 5.2, 6 and 7 improve sensitivity and reporting.
Section 8 can be left out.

## 1. The receive chain
Order of the stages, as seen by the gain tables:

| stage | steps | table offset | 2069 behaviour |
|---|---|---|---|
| external LNA | 2 | 0x00 | both entries hold the same gain |
| LNA1 | 6 | 0x08 | variable |
| LNA2 | 7 | 0x10 | variable |
| mixer / TIA | 10 | 0x20 | all ten entries are the same: a fixed gain |
| biquad 0 | 8 | 0x60 | 3 dB per step, code = step; hardware contents, only read back |
| biquad 1 | 8 | 0x70 | 3 dB per step, code = step; hardware contents, only read back |

There are two tables per chain, 8 bits wide, same offsets in both:

| chain | gain in dB (signed) | gain code sent to the radio |
|---|---|---|
| 0 | 0x44 | 0x45 |
| 1 | 0x64 | 0x65 |
| 2 (not on this board) | 0x84 | 0x85 |

On PHY rev 1 the biquad entries are not written by any step, neither with the static tables nor later, so their contents are the reset values. The reference reads them
back after every loading of the gain tables in a full init and calculates with what it finds. [both] They are 3 * step and step on both chains of the target board [measured]. This was expected: for another
radio both drivers replace the values they read by exactly these, another PHY revision writes them to the same offsets, and the rest of the gain code counts 3 dB per code [both].
A driver can therefore calculate with 3 * step and code = step. Read the entries of both chains once on the card after the init (tables 0x44, 0x45, 0x64, 0x65, offsets 0x60-0x67
and 0x70-0x77). If they hold other plausible values (gains rising with the step), use those, as the reference does. If they read as zero or make no sense, first suspect the
read, keep 3 * step, and report it: what the reference would then do is calculate with the values read.

The TR switch is a further element: in its attenuated state it removes the "TR loss" (section 2) from the signal. Each gain setting says which state it uses.

## 2. Board data
`data/30-board-variables.csv` lists all variables with encodings. SROM positions: `data/50-srom-fields.csv`. The ones that matter for gain:

- External LNA present: `boardflags` bit 12 (2G), bit 28 (5G).
- External LNA gain in dB = 2 * (`elnagain` + 3). Use 0 when the band has no external LNA or the variable is missing.
- TR loss in dB = 2 * (`triso` + 4), with or without an external LNA. Use 0 when the variable is missing.
- `trelnabyp`: 1 = the external LNA is out of the path while the switch is in the attenuated state. Use 0 when the band has no external LNA or the variable is missing.
- Three sets exist for 5G. **Channels below 100 use the low set (`rxgains5g...`), channels 100 and up use the high set (`rxgains5gh...`).** The middle set is
  not used directly. If all three raw values of the middle set are zero, or they are 7, 15, 1 (erased SROM), the middle set is a copy of the low set. The same
  rule then gives the high set a copy of the middle set. For this test a missing variable counts as raw 0, and so do `elnagain` and `trelnabyp` when the 5G external LNA flag is clear.
- Consequence for boards without the 5G external LNA flag: if `triso` of the middle or high set is not zero, the formulas give that set an external LNA gain of 2 * (0 + 3) = 6 dB,
  and the reference calculates with it from channel 100 on. [both] This looks like an oversight [likely]; 0 dB is the physically correct value. It does not concern
  the target board, where the flag is set [measured]. Compare both if channels 100 and up behave
  differently from the lower ones.
- `boardflags2` bit 30 (2G) / bit 31 (5G) selects the alternative low-gain mode, called M below.

`femctrl` has no effect on receive gain in PHY rev 1. It selects the front-end switch table, `10-phy-init.md` section 6.4.

## 3. Loading the gain tables
When: at every channel change, with the MAC suspended; the 5G board values change at channel 100. Only the TIA entries with PHY 0x173b and 0x1726 (step 6) are limited to a full init and a
band change. Repeating them at every channel change is harmless [likely].

1. PHY 0x16c: remember bit 6, set it. PHY 0x19e: remember bit 1, set it.
2. LNA1 and LNA2, gain and code tables, all chains (values below).
3. Gain limit table 0x0b (below).
4. TR loss register of each chain (3.1).
5. External LNA gain at offsets 0x00 and 0x01 of the dB table.
6. TIA entries, and for the whole PHY: PHY 0x173b and 0x1726 (below).
7. Restore PHY 0x19e bit 1 and PHY 0x16c bit 6.

**Reading the tables** (the biquad entries of section 1, offsets 0x60-0x67 and 0x70-0x77 of tables 0x44, 0x45, 0x64 and 0x65). Both drivers read them in one place only: inside this sequence,
between steps 1 and 7, in a full PHY init. So the MAC is suspended, and PHY 0x19e bit 1 and PHY 0x16c bit 6 are both set. [both]
- They read other offsets of the same tables (0x08, for interference mitigation) with the MAC suspended and only PHY 0x19e bit 1 set [both]. So bit 6 of PHY 0x16c is not proved to be necessary for a read.
- No clock request, no wait and no other preparation belongs to these reads. [both]
- Our advice: read with the MAC suspended and both bits set, then restore both. A wrong read is not dangerous: it only gives wrong receive gain steps.

Values: `data/30-gain-stages.csv` (columns: band, ext_lna, ext_lna_bypassed, stage, table_offset, step, nominal_gain_db, gain_db_to_write, code_to_write).
Rules behind them:
- The code equals the step number. Step 0 is not usable: its gain and code are written as copies of step 1.
- A stage can have a highest permitted step; all steps above it are written as copies of that step. It is 5 for LNA1 and 6 for LNA2, except
  **LNA2 on 2G with an external LNA: 4 if the external LNA has more than 10 dB, 5 if it has 9 or 10 dB, 6 if it has 8 dB or less.** The external LNA gain of chain 0 decides for both chains. The CSV does not include this exception.
- Desense (section 8) lowers the highest permitted step.

| band | external LNA | TIA gain dB | TIA code | PHY 0x173b | PHY 0x1726 |
|---|---|---|---|---|---|
| 2G | no | 9 | 2 | 0x2c | 0x0c |
| 2G | yes | 3 | 2 | 0x18 (0x1c when bypassed by desense) | 0x0c |
| 5G | no | 16 | 5 | 0x2c | 0x0c |
| 5G | yes | 7 | 2 | 0x2c | 0x0c |

Gain limit table 0x0b, 8-bit, same for both bands and all chains: `data/30-gain-limits.csv`. LNA1 at 0x08 and again at 0x48, LNA2 at 0x10 and 0x50. An entry of
0x7f disables the step; it is used for the steps that desense forbids. All other offsets keep their reset contents. The unit is [unknown].

### 3.1 TR loss register
1. PHY 0x73e + 0x200*c: clear bits 10, 7 and 6 (mask 0x04c0).
2. PHY 0x6f9 + 0x200*c: bits 14:8 = TR loss + correction + 2, bits 6:0 = 2. Keep bits 15 and 7.

The correction is the difference of the two `rssi_delta` board values, attenuated minus normal state, for the band, width and chain: in dB if `rssi_cal_rev` = 0.
If it is 1, the values are in 0.25 dB (other variables, see 7.2). Add the temperature term: the difference of the two temperature coefficients (7.2), attenuated minus normal, times
(T - `gain_cal_temp`) / 250, rounded to the nearest integer (halves away from zero), T limited to -35..105. Then convert to dB with (x + 2) >> 2. Leave the temperature term out if
`gain_cal_temp` is missing or 0xff, or if `temp_comp_tr_loss` = 1. Without board values the correction is 0.

## 4. Gain control setup
Do this after section 3, for every chain, at each channel change. Five gain settings are written, then two clip detector levels.

### 4.1 Gain words
Each setting is a pair of registers:

| setting | first word | second word | target gain |
|---|---|---|---|
| initial gain | PHY 0x6dc | 0x6dd | 69 dB |
| high clip gain | 0x6de | 0x6df | 48 dB |
| middle clip gain | 0x6e0 | 0x6e1 | 35 dB |
| low clip gain | 0x6e2 | 0x6e3 | 20 dB (15 dB with M) |
| second clip gain | 0x6e4 | 0x6e5 | 20 dB with external LNA, 27 dB without |

(all + 0x200*c)

| word | bits | content |
|---|---|---|
| first | 0 | external LNA step, always 0 |
| first | 3:1 | LNA1 code |
| first | 6:4 | LNA2 code |
| first | 10:7 | TIA code |
| second | 2 | 1 = TR switch normal |
| second | 3 | 1 = TR switch attenuated (then bit 2 is 0) |
| second | 6:4 | biquad 0 code |
| second | 10:8 | biquad 1 code |

- Attenuated state: always for the low clip gain; for the middle and second clip gain when the band has an external LNA; never for the initial and high clip gain
  (only in desense with external LNA bypass). With M, bit 2 is set instead of bit 3 in every setting.
- PHY 0x6e3 + 0x200*c bit 1 = M. Write it after the gain words.
- The initial gain also goes to PHY table 7 (16-bit), offset 0xf9 + c: bits 2:0 LNA1, 5:3 LNA2, 9:6 TIA, 12:10 biquad 0, 15:13 biquad 1.

### 4.2 Splitting a target gain over the stages
Go through the stages in signal order and give each the highest step that satisfies both conditions:
1. Its gain is not more than the gain still missing, after reserving the lowest gain of each later stage.
2. The sum up to and including this stage is not more than the limit for the stage.

| limit, dB | ext. LNA | LNA1 | LNA2 | TIA | biquad 0 | biquad 1 |
|---|---|---|---|---|---|---|
| 2G | 43 | 43 | 43 | 52 | 52 | 100 |
| 5G | 47 | 47 | 47 | 52 | 52 | 100 |

Details:
- A step whose code equals the code of step 0 is always permitted, so every stage finds a step. This is also why the TIA is always used with its fixed gain.
- Before biquad 0: if the missing gain modulo 3 is 2, add 1 dB; then limit it to 30 dB. Both changes are made to the missing gain itself, so they also count for biquad 1:
  it gets the changed value minus the gain of biquad 0. [both]
- For a setting in the attenuated state add the TR loss to the target and to all limits first. Its resulting gain is the sum of the stages minus the TR loss.
- M with the low clip gain: LNA1 is fixed at its lowest step and, instead of the TR loss, use TR loss - highest LNA1 gain + lowest LNA1 gain.

Keep the achieved gains G(...); the next step needs them.

### 4.3 Clip thresholds
Constants by channel width:

| width | N | F |
|---|---|---|
| 20 | 25 | -66 |
| 40 | 22 | -63 |
| 80 | 19 | -60 |

With E = external LNA gain, L = TR loss, and L counted only for settings in the attenuated state:
- lower bound of a setting: A = max( -(N + G), F + L - E * trelnabyp ) (L and the E term only in the attenuated state)
- upper bound of a setting: B = min( 23 - G, -16 - E + L )

| threshold | A from | B from | 20 MHz | 40 and 80 MHz |
|---|---|---|---|---|
| narrowband clip | middle | high | (A + B) >> 1 | -((-26*A - 39*B) >> 6) |
| wideband clip | low | middle | (A + B) >> 1 | -((-26*A - 39*B) >> 6) |

Shifts are arithmetic (they round down, also for negative numbers). All values are dBm at the antenna [likely]. If NVRAM `x14usi` is set, on 5G only: both thresholds -2 at 40 MHz; narrowband -2 and wideband -4 at 80 MHz.

### 4.4 Narrowband clip level
1. X = 10 * (narrowband threshold + gains of external LNA, LNA1, LNA2, TIA and biquad 0 in the initial gain).
2. Choose the nearest level in `data/30-clip-nb.csv`; a tie goes to the higher one; outside the range use the end entries.
3. PHY 0x6ee + 0x200*c bits 1:0 = detector tap (0, 1 or 2) from the CSV.
4. R 0x45 + 0x200*c: write the code to the field that belongs to the tap: bit 7 for tap 0, bits 9:8 for tap 1, bit 6 for tap 2.
5. If X is more than 20 above the top level (116), the biquad 0 code of the initial gain is above 0 and the biquad 1 code is below 7: move one step from biquad 0 to
   biquad 1 in PHY 0x6dd + 0x200*c. The copy in table 7 is not changed.

### 4.5 Wideband clip level
1. X = 10 * (wideband threshold + external LNA gain + LNA1 gain of the initial gain - LNA1 gain of step 5). "Step 5" is the step with the number 5, the sixth and last entry of
   the table, counted from 0. Use the gain as it is written to the table, i.e. after the limit to the highest permitted step. [both]
2. `data/30-clip-w1.csv` has three ranges of 12 levels: 0 = low, 1 = middle, 2 = high. Use the high range if X is above the top of the middle range, the low range if X is below
   the bottom of the middle range, else the middle range. Nearest level, a tie goes to the higher one.
3. PHY 0x6ee + 0x200*c bits 3:2 = range.
4. R 0x2c (2G) or R 0x33 (5G) + 0x200*c bits 7:4 = step + 4, i.e. the column radio_bits_7_4.

In 4.4 and 4.5, subtract the TR loss from the sum if desense bypasses the external LNA.

### 4.6 Worked examples
`data/30-agc-examples.csv` has the complete result for 25 combinations of band, width, external LNA gain and TR loss (trelnabyp = 0, M = 0, no desense). It was
computed from the rules above and can serve as a test for an implementation.

## 5. Carrier sense and energy detect

### 5.1 Minimum-power thresholds
| PHY | bits | content |
|---|---|---|
| 0x324, 0x321, 0x327, 0x32a | 7:0 | carrier sense minimum power, chain 0 |
| 0x330, 0x32d, 0x333, 0x336 | 7:0 | same, second group |
| all eight | 15:8 | 0x20; the same threshold for the high clip gain [likely] |
| 0x910-0x913 | 7:0 and 15:8 | chain 1: signed offset to chain 0, same value in both bytes |
| 0xb10-0xb13 | 7:0 and 15:8 | chain 2: as chain 1; not written on this board |
| 0x304, 0x307, 0x30a, 0x30d | 15:0 | 0x4e51 |

2G only: PHY 0x299 = 0x4477, PHY 0x3c1 = 0x0010.

Safe static choice: threshold 0x36, offsets 0. One step is about 0.36 dB [likely]. On PHY rev 1 all eight registers always get the same value, at every width, so their assignment does not matter
for the driver. Another PHY revision treats 0x324 separately at every width, 0x321 in addition at 40 and 80 MHz, and 0x327 and 0x32a only at 80 MHz. So the four registers of a group
are the four 20 MHz sub-channels, 0x324 the first one in use [likely]. What separates the two groups is [unknown].

### 5.2 Threshold from the measured noise
1. Take the noise of each chain in dBm (section 6), add 1 dB, and average over up to four measurements. Before the first measurement use -98, -95 and -91 dBm for 20, 40, 80 MHz.
2. Look up the threshold in `data/30-crs-threshold.csv` (columns width_mhz, step, noise_dbm, threshold; noise_dbm is the value after step 1); noise outside the table uses the end entries. The start values give
   0x3a, 0x3c and 0x3d.
3. Both chains receiving (the normal case on this board): chain 0 threshold to the eight registers, difference chain 1 - chain 0 to 0x910-0x913.
4. Only chain 0 receiving: its threshold to the eight registers and offset 0. Three-chain boards use another rule, which is not needed here.
5. Do this at each channel change with the stored noise of the sub-band, and after a noise measurement if the noise moved by 3 dB or more.

Noise is stored per 5G sub-band and chain as the 20 MHz value: subtract 3 dB for 40 MHz and 7 dB for 80 MHz before storing, add it back when used.

### 5.3 Energy detect
| purpose | PHY registers | value for a level of P dBm |
|---|---|---|
| assert | 0x33a, 0x33b, 0x33e, 0x33f, 0x342, 0x343, 0x346, 0x347 | (P * 640000 + 73045696) / 30103 |
| release | 0x33c, 0x33d, 0x340, 0x341, 0x344, 0x345, 0x348, 0x349 | (P * 640000 + 69205696) / 30103 |

64 units are 3.01 dB, and release is 6 dB below assert. The division truncates. When to write which level:

| when | level | without board value |
|---|---|---|
| end of a full init (after the channel was set) | `ed_thresh2g`, on either band | 0x3ac and 0x32c (about -70 dBm) |
| band change | `ed_thresh2g` or `ed_thresh5g` for the new band | -69 dBm: 0x3bf and 0x340 |

So without board values the level differs by 1 dB between the first band and the time after a band change. [both] Use one of the two throughout; the difference is of no importance.

## 6. Noise measurement
1. Clear the shared memory words 0x88, 0x8a and 0x308-0x30e.
2. Set bit 4 in the MAC command register 0x124 (b43: `B43_MACCMD_BGNOISE`). The microcode measures and raises interrupt reason bit 18 (b43: `B43_IRQ_NOISESAMPLE_OK`).
3. For chains c = 0 and 1 read shared memory 0x308 + 4*c (low 16 bits) and 0x30a + 4*c. Of the second word, bits 13:0 are the high part of the sum; bits 14 and 15 are flags. If a flag
   is set in the word of chain 1, do not put the sample into the history (step 6). The reference ignores the flags of chain 0, and still uses a flagged sample for the thresholds of 5.2.
   The meaning of the flags is [unknown].
4. A sum of 0 means no result for the chain: use -101 dBm. If the sums of both chains are 0, do not update the thresholds of 5.2.
5. S = sum >> 9 (512 samples). Let m be the position of the highest set bit of S, and h the bit below it (0 if m = 0). **Noise in dBm = 3*m + 2*h - 104.** The constant contains the
   receive gain during the measurement (67 dB) [likely].
6. Keep the last eight values per chain. Report the strongest chain.

Start a new measurement only if the last one is older than about 0.95 s.

The board values `noiselvl2ga`, `noiselvl5ga` are factory noise levels: dBm = -70 - value. They are not used by the steps above.

## 7. RSSI of received frames
Input: one signed byte per chain from the receive header (`60-data-path.md` section 7.2), in dBm: offset 0x09 = chain 0, 0x0A = chain 1. The byte at 0x0B (chain 2) is not used on this board.

Which values count:
- RX status 2 (offset 0x12) bit 8 clear: the frame has no RSSI at all.
- RX status 1 (offset 0x10) bit 13 set: the value of one chain is not valid. This is chain 1, except when only one chain is receiving or when `boardflags` bit 22 and `boardflags2`
  bit 23 are both set; then it is chain 0.
- A byte of 0x80 (-128) or 0 means that the chain has no value.

Skip chains without a value in all steps below. If no chain is left, the RSSI of the frame is 0, which means "unknown".

Rounding: "round" is to the nearest integer with halves away from zero. All values are signed.

### 7.1 Default method, 1 dB resolution
Used when `rxgaincal_rssical` = 0 or missing. For each chain with a value:

1. x = `rxgainerr` of the chain and channel group (unit 0.5 dB) - 2 * (G_init - 69), where G_init is the achieved initial gain of section 4.2 in dB. x = 0 if the SROM was never programmed:
   all gain errors read -1 and `rawtempsense` reads 0x1ff. A variable that does not exist counts as 0, not as -1.
2. t = round( (T - `rawtempsense`) * 7 / 25 ), T = chip temperature in degrees C limited to 0..105. t is in 0.25 dB. t = 0 if `rawtempsense` is 0x1ff.
3. RSSI = raw - round( (2*x - t) / 4 )
4. Add `rssicorrnorm` (2G: by width; 5G: by sub-band of 7.4 and width), `rssi_delta` for the normal switch state, and the per-channel correction (7.5). All three are in dB.

If `rawtempsense` is missing, the reference calculates with 0 degrees C as calibration temperature. That adds about 3.5 dB at 50 degrees C and is not meaningful: use t = 0 instead.

Channel groups for `rxgainerr5g`: up to 48, up to 64, up to 128, above. The chain 1 value is a difference to chain 0.

So with an unprogrammed SROM the result is RSSI = raw. With gain errors of 0 and no temperature value it is RSSI = raw + (G_init - 69).

### 7.2 Calibrated method, 0.25 dB resolution
Used when `rxgaincal_rssical` = 1. RSSI * 4 = 4*raw + `rssicorrnorm` + D + C + 4 * per-channel correction (7.5); then RSSI = round( sum / 4 ).
`rssicorrnorm` is in 0.25 dB here, whatever `rssi_cal_rev` is. D and C are:

- `rssi_cal_rev` = 0 or missing: D = 4 * `rssi_delta` (variables with the chain in the name, as in 7.1), C = t of 7.1. `rssicorrnorm5g` uses the sub-band of 7.4.
- `rssi_cal_rev` = 1: D = `rssi_delta` in 0.25 dB, C = round( coefficient * (T - `gain_cal_temp`) / 250 ), T limited to -35..105. Both come from other variables, which are
  sorted by calibration group and hold all chains in one list. `rssicorrnorm5g` also uses the calibration group instead of the sub-band.

| `rssi_cal_rev` = 1 | variable, one per group | element (chain c; width w = 0, 1, 2 for 20, 40, 80 MHz) |
|---|---|---|
| D, 2G | `rssi_delta_2gb0` ... `rssi_delta_2gb4` | c*8 + w*4 + state |
| D, 5G | `rssi_delta_5gl`, `rssi_delta_5gml`, `rssi_delta_5gmu`, `rssi_delta_5gh` | c*12 + w*4 + state |
| coefficient, 2G | `rstr_rxgaintempcoeff2g_sub` (all groups in one list) | c*5 + group |
| coefficient, 5G | `rstr_rxgaintempcoeff5gl`, `...5gml`, `...5gmu`, `...5gh` | c |

- state: 0 = normal, 1 = attenuated switch; 2 and 3 are not needed here. Received frames use state 0; the TR loss register (3.1) uses both.
- The coefficients for the attenuated state are in the variables of the same name with `_elnaoff` appended. Unit: 0.001 dB per degree.
- Every missing variable counts as 0. C = 0 if `gain_cal_temp` is missing, 0xff or 0xffff.
- Calibration groups: 2G from `rssi_cal_freq_grp_2g`; 5G by centre frequency: 5170-5499 MHz = 0 (l), 5500-5619 = 1 (ml), 5620-5744 = 2 (mu), others = 3 (h).

### 7.3 Result for the frame
Limit each chain to -128..0 dBm. The frame value over the chains with a value is the maximum (default), minimum or average.

### 7.4 Sub-bands on 5G
`rssicorrnorm5g` and the stored noise use this split by centre frequency, selected by `subband5gver`:

| subband5gver | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| 4 (default), 5 | 5170-5249 | 5250-5499 | 5500-5744 | the rest |
| 0 | 5170-5499 | 5500-5744 | the rest | - |
| 1 | 5170-5249 | 5250-5744 | the rest | - |
| any other value | 4900-5099 | 5100-5499 | the rest | - |

A missing `subband5gver` counts as 4.

### 7.5 Per-channel corrections
`rssi_corr_pchan2g_20_c{n}`, `rssi_corr_pchan2g_40_c{n}`, `rssi_corr_pchan5g_20_c{n}`, `rssi_corr_pchan5g_40_c{n}`, `rssi_corr_pchan5g_80_c{n}`, n = chain. Each is a list of pairs: channel number, correction
in dB. Up to 14 pairs on 2G and 25 on 5G. Compare with the number of the centre channel. Without a matching pair or without the variable the correction is 0.

### 7.6 One chain much weaker than the other on 2G
**Measured on the target card**, mean level of beacons in dBm:

| MHz | format | chain 0 | chain 1 |
|---|---|---|---|
| 2412 | CCK | -95.5 | -77.0 |
| 2427 | OFDM (see below) | -87.9, later -84.1 | -37.0 |
| 2472 | CCK | -94.8 | -51.4 |
| 5300 | OFDM | -84.3 | -87.7 |
| 5500 | OFDM | -37.9 | -39.6 |
| 5680 | OFDM | -53.0 | -57.8 |

A second run on the same channels recorded the format of every frame:

| MHz | frames | count | chain 0 | chain 1 |
|---|---|---|---|---|
| 2412 | CCK beacons | 27 | -95.6 | -79.9 |
| 2427 | OFDM beacons | 29, 28 | -86.0, -87.6 | -43.1, -41.3 |
| 2427 | other good OFDM, strongest group | 76, 166 | -70.6, -70.9 | -33.4, -33.7 |
| 2427 | HT, all with a bad FCS | 12, 11 | -75 to -88 | -35 to -42 |
| 2472 | CCK beacons | 29, 29, 7 | -95 | -51 to -56 |
| 2472 | other good OFDM | 16 | -95.0 | -57.4 |
| 5500 | OFDM beacons | 29 | -39.7 | -39.7 |
| 5680 | OFDM beacons | 29, 28 | -55.6 | -56.2 |

So **the band makes the difference, not the format**: on 2G chain 0 is 37 to 51 dB below chain 1 for OFDM, HT and CCK, and stays near -95 dBm unless the signal is very strong. The first run did not record the format;
the beacons on 2427 MHz are entered as OFDM after the second one. The cause is [unknown]; this section lists what is excluded, what is left, and how to find out.

None of the 23 HT frames on 2427 MHz was received correctly, although chain 1 had a strong signal. Frames with two streams need both chains, so this is what a deaf chain 0 would cause [likely; the number of streams
was not recorded].

**CCK and the chains**
- PHY rev 1 has no special rule for CCK in the reference: the level of every format comes from the same two bytes with the same corrections. [both]
- For PHY revs 2, 5 and 6 there is a rule: the level of a CCK frame is calculated for chain 0 only, from the gain the receiver used, and the other chains get "no value". [both] So a receiver that takes CCK from
  one chain does exist in this family, but there chain 0 is the one that hears, and the other one reports nothing. That is the opposite of the picture measured here.
- No register that selects a chain for CCK was found, in the drivers or in the microcode. The chain masks PHY 0x160 and 0x401 apply to all formats, and PHY 0x140 bit 0 only turns CCK on or off. A selection inside the
  PHY, or by a register that nobody writes, cannot be excluded this way [unknown].
- The level of chain 0 changes with the signal, so the PHY does measure something on chain 0 during a CCK frame. It is not a fixed "no value" [our conclusion].
- The microcode takes the largest of the chain levels of every frame for its own use, without regard to the format [microcode].
- A difference of this size is not expected by the reference [likely]: no rule, correction or comment for it was found. It would also stay unnoticed there, because the frame value is the maximum of the chains (7.3).

**Excluded by values read on the card**

| possible cause | value read |
|---|---|
| wrong gain settings | the ten gain words (4.1) of both chains are equal on 2G, except that chain 1 has one more step of biquad 0 (3 dB) in the initial and the high clip gain |
| chain 0 switched off in the sequencer | PHY 0x401 = 0x7733 on both bands |
| front-end given to Bluetooth by the override | PHY 0x418 = 0x0010 on both bands, so bits 1:0 are 0 (`10-phy-init.md` 6.4.1) |
| wrong classifier or pin setup | PHY 0x140 = 0x0df7 on 2G, the value the microcode itself writes there; PHY 0x40a = 0x0390, 0x414 = 0x0555, ChipCommon 0x28 = 0x01000008 |

The corrections of 7.1 cannot reach 50 dB either: `rxgainerr` is limited to 16 dB, and the others are normally a few dB.

**What the reference sets differently on 2G.** At equal width, and apart from the transmitter and its calibrations, the channel change differs between the bands only in the items below. None of them treats chain 0 alone, except the rows marked "chain 0".
All of them are already in these documents.

| setting | value on 2G, this board | chains | where |
|---|---|---|---|
| table 0x0a offsets 0x02, 0x06 (normal receive) | 0x04, **the same as on 5G** (0x12, 0x16) | chain 0 | `10-phy-init.md` 6.4.1 |
| table 0x0a offsets 0x03, 0x07 (attenuated receive) | 0x00, the same as on 5G | chain 0 | same |
| R 0x112 | 0x0790 for channels 1-3, 0x0780 for 4-6, 0x0670 for 7-12, 0x0570 for 13-14; 0 on 5G | single register at an address of core 0 | tuning table, `20-radio-2069.md` 4. Whether it serves chain 0 only or both is [unknown]. R 0x11a and 0x11b are the same kind for 5G, and both chains work there |
| R 0x629, 0x65b, 0x65e, 0x668 | tuning table; 0x2000, 0x007f, 0, 0x0070 on 5G | both | same. If the write to all cores failed for core 0, chain 0 would be detuned |
| R 0x630, 0x65c, 0x662, 0x66d, 0x719, 0x11a, 0x11b | 0, 0x00ac, 0x00ff, 0x18c0, 0, 0, 0 | both | same |
| synthesizer R 0x8xx, PHY 0x371-0x376, resampler, energy thresholds 0x33a-0x349 | by channel and band | common | `20-radio-2069.md` 4 and 6, `10-phy-init.md` 4.4 |
| PHY 0x003 bit 8 | 0 | common | `10-phy-init.md` 5.2 |
| PHY 0x140 bits 2:0 | 7 (6 on 5G) | common | `10-phy-init.md` 4.3 |
| PHY 0x299, 0x3c1 | 0x4477, 0x0010 | common | 5.1; they belong to CCK reception |
| PHY 0x3c4 | 0x0668 | common | `10-phy-init.md` 5.3 |
| PHY 0x19c, 0x1a3 | 0x1400 | common | `20-radio-2069.md` 6.1 |
| tables 0x44, 0x45 (chain 1: 0x64, 0x65), table 0x0b, gain words, R 0x02c (+ 0x200*c), TR loss PHY 0x6f9 (+ 0x200*c) | by the same formulas on both chains, from the board values of each chain | each | sections 3 and 4. The board values shift a level by a few dB only |
| table 7 offset 0x18e | 0 | common | transmitter only |

Nothing in the PMU, in ChipCommon 0x28 or in the GPIO setup depends on the band. No regulator or bias for the LNA of a single chain and band is switched at run time. [both]

The Bluetooth settings point to chain 1, not to chain 0: `boardflags` bit 22 (front-end shared with Bluetooth) is set and `boardflags2` bit 23 (shared antenna on chain 0) is clear. The state bit of
table 0x0a for the other user makes no difference in the receive entries. New in these documents, in `10-phy-init.md` 6.4.1 and 7.1: PHY 0x418 bits 1:0, the GPIO levels, and the chain mask of the microcode.

**Not read yet:** bits 10, 7 and 6 of PHY 0x73e and 0x93e, which force the switch to the attenuated side (`10-phy-init.md` 6.4.1). The checks logged so far cover bit 12 only. The microcode and the temperature
reading set them for both chains at once, so they would weaken both chains and hardly explain the difference [our conclusion].

**What is left** [our conclusion, in no order]: (a) a property of CCK reception in this PHY, now excluded by test 1; (b) an item of the table above that did not reach the hardware, above all R 0x112, the four registers after it, and table 0x0a;
(c) the 2G part of the front-end, filter or antenna path of chain 0 on the board, which no register shows. The 5G path of chain 0, its converter, its filters and the front-end line in table 0x0a bit 2 work.

**Tests without transmission**, the most useful first:

| # | test | reading it |
|---|---|---|
| 1 | on 2427 MHz compare the levels of both chains for OFDM and HT frames of the same access point that sends the CCK beacons | OFDM equal on both chains: (a), chain 0 is fine and its level must be ignored for CCK. OFDM also about 50 dB apart: (a) is excluded. **Done: 37 to 47 dB apart** |
| 2 | noise of both chains (section 6) on a free 2G channel and on a free 5G channel | compare the difference between the chains on both bands. Chain 0 clearly lower on 2G only: the external LNA of this path is off or its noise does not arrive. About equal: everything from the LNA on works, and the signal is lost before it [likely] |
| 3 | read back after the 2G channel change: table 0x0a offsets 0x02, 0x03, 0x06, 0x07 (0x04, 0, 0x04, 0); R 0x112; R 0x029, 0x05b, 0x05e, 0x068 and the same + 0x200; tables 0x44, 0x45 against 0x64, 0x65; PHY 0x160 (bits 2:0 = 3) | any other value, or a difference between the two cores in the radio registers: (b) |
| 4 | PHY 0x73e and 0x93e, all bits; shared memory 0x184 and 0x18d2; HOSTF3 (0x62) bit 7 | 0 and 0; 0 and 7 (only used if the next one is set); 0. 0xDEAD in 0x184 means that the microcode moved the switches (`10-phy-init.md` 6.4.1) |
| 5 | write 0 to table 0x0a offsets 0x02 and 0x06 for some seconds and watch level and noise of chain 0; as a control do the same with 0x12 and 0x16 on 5G; restore the values | effect on 5G and none on 2G: the line does not act on the 2G path, or the signal is lost before the LNA. An effect on both: the 2G LNA of chain 0 works. Write only 0 or 0x04: bits 0 and 1 turn on amplifiers |
| 6 | receive with chain 0 alone (`10-phy-init.md` 7.2, RX mask 1; its step 5 holds the amplifiers off), then with chain 1 alone | beacons from stations at -50 to -80 dBm are lost with chain 0 alone: chain 0 is really deaf. They arrive: only the reported level is wrong. The strong station does not decide it, -84 dBm is still enough for CCK |
| 7 | levels on all channels 1-13 with the same stations; the same with Bluetooth switched off on the host | a change with the channel points to tuning, a change with Bluetooth to the sharing of the antenna |
| 8 | level of each antenna under the original operating system, if it can be shown there | the same difference there: (c) |

Log the raw bytes 0x09 and 0x0A and RX status 1 bit 13 in every test.
While chain 0 is weak on 2G nothing has to be changed in 7.3: the maximum gives the right level.

## 8. Interference mitigation (optional)
Normal operation needs none of it: with every desense value at zero, sections 3 to 5 give the normal settings. Leave it off at first.

What the mechanism changes when it is used:
- It lowers the highest permitted LNA1 and LNA2 steps (section 3) and marks the forbidden steps with 0x7f in table 0x0b.
- It can raise the lower bound A of the clip thresholds (4.3) by a further offset, which is 0 in normal operation.
- It can take the external LNA out of the path (2G: other LNA2 values, PHY 0x173b = 0x1c, initial and high clip gain in the attenuated state).
- OFDM desense in dB, d: PHY 0x304, 0x307, 0x30a, 0x30d = 0x5f62; minimum power = 0x36 + ((d - 1 - r) * 88 >> 5), not below the noise based value of 5.2. At most 48 dB.
  If this value is above the noise based one, bits 15:8 of the eight threshold registers become 0x36 + ((d - 1 - 21) * 88 >> 5), at least 0x20; otherwise they stay 0x20. Count d - 1 as 0 for d = 0,
  and d - 1 - r as 0 when it is negative.
- CCK desense in dB, b (2G, at most 24 dB): row (b + 1) >> 1 of `data/30-desense-2g.csv`, last row 12: PHY 0x299, 0x3c1 and the reduction r of the initial gain.

The automatic control works from counts of false detections (glitches) that the microcode keeps in shared memory [likely: 0x10c, 0x10e, 0x158, 0x15e]. It raises desense while there are many and limits it by the
weakest station. A bluetooth coexistence variant and a detector for pulsed interference exist; the latter is off by default.

## 9. Handed over: power detector gain
PHY table 7 offset 0x3cd + 0x10*c (16-bit) is transmit side, not receive gain. Value = `data/30-pwrdet-gain.csv` column table7_value, by `pdgain2g` / `pdgain5g`, sub-band (0 = 2G, 1-4 as in 7.4) and chain (ignore the rows of core 2).
Write the same value to 0x3ce + 0x10*c if the band has a two-range power detector (`tworangetssi`) and an internal PA (`10-phy-init.md` 7.4). Step 2 of `10-phy-init.md` 5.5.

Also transmit side: PHY table 0x11 (48-bit) is filled at channel setup from the board values `rpcal2g`, `rpcal5gb0`-`rpcal5gb3`, only when they are non-zero. This is a chain phase calibration for
transmit beamforming [likely]; it can be left out.

## 10. Data files
| file | content |
|---|---|
| `data/30-gain-stages.csv` | gain and code of every step, per band and external LNA case |
| `data/30-gain-limits.csv` | table 0x0b |
| `data/30-clip-nb.csv`, `data/30-clip-w1.csv` | clip detector levels in 0.1 dB and their register fields |
| `data/30-agc-examples.csv` | computed results of section 4 |
| `data/30-crs-threshold.csv` | noise to carrier sense threshold |
| `data/30-desense-2g.csv` | CCK desense |
| `data/30-board-variables.csv` | board variables, encodings, use |
| `data/30-pwrdet-gain.csv` | section 9 |

## 11. Open questions
1. Board values of the target card. Measured on hardware (`50-core-bringup.md` 16.1): external LNA on both bands (`boardflags` bits 12 and 28 set), M = 0 on both bands
   (`boardflags2` bits 30 and 31 clear), `subband5gver` = 4, `pdgain2g` = `pdgain5g` = 16, no two-range detector, radio revision 4. `boardflags2` bit 23 is clear, so RX status 1
   bit 13 refers to chain 1 (section 7). `rxgaincal_rssical` and `rssi_cal_rev` have no source in board data revision 11 and count as 0. Still to be read: the `rxgains...` values.
2. Reset contents of table 0x0b outside the listed offsets. Settled: the biquad entries hold 3 * step and step (section 1).
3. Unit of table 0x0b, the difference between the two groups of threshold registers in 5.1, and the sub-channel meaning of 0x304/0x307/0x30a/0x30d.
4. Scale of the carrier sense threshold: 0.36 dB per step is inferred from the desense formula only.
5. Meaning of flag bits 14 and 15 in the noise result. They are set by the microcode; the driver side only shows that such a sample is not kept in the history.
6. PHY 0x6ed, 0x6ef, 0x312, 0x313 change with the width and are probably gain control timing; see `10-phy-init.md`.
7. Another TIA setting exists for radio revisions 0x20-0x2f with an external LNA on 2G (gain 9, PHY 0x173b = 0x28 or 0x2c). It does not apply to radio revisions 3 and 4.
8. PHY 0x397 is used by a receiver measurement that was not analysed.
9. Why chain 0 is 37 to 51 dB weaker than chain 1 on 2G in all formats (7.6).

Settled: a noise shaping table for spurs (written to PHY table 3) and a table of squelch thresholds (PHY table 0x12) exist in both reference drivers, but only for other PHY
revisions. For PHY rev 1 neither is written in the init or at a channel change. [both] Leave them out.
