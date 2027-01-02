# 60 - Data path (802.11 core rev 42)

Scope: PCI 14e4:43a0 rev 3, 802.11 core rev 42, 2 chains on this board [measured], PCIe Gen2 host core.
Register offsets are relative to the 802.11 core window. All multi-byte fields are little endian.
SHM addresses are byte addresses in shared memory (selector 1 of the object-memory port 0x160/0x164/0x166).
Statements without a tag were read directly from the reference; [likely] = inferred, [unknown] = not determined.
"Policy" marks what the reference driver chooses, as opposed to what the hardware demands.

## 1. DMA engine

### 1.1 Engine type and addresses
- 64-bit descriptor engine ("DMA64"). The engine type is indicated by bit 12 of the core's I/O status word.
- On this PCIe Gen2 host core every bus address handed to the engine (ring base and buffers) is the host DMA address
  with **0x80000000 added to the high 32-bit word**. The low word is unchanged and the address-extension fields stay 0.

### 1.2 Register blocks
| Block | Offset |
|---|---|
| TX FIFO n (n = 0..5) | 0x200 + 0x40*n |
| RX FIFO 0 (the only receive FIFO used) | 0x220 |

Within a block (same as b43 `B43_DMA64_*`):

| +off | Register | Content |
|---|---|---|
| 0x00 | control | see 1.4 |
| 0x04 | pointer | byte offset of the first descriptor not owned by hardware (plus low ring address bits, see 1.3) |
| 0x08 | ring address low | |
| 0x0C | ring address high | |
| 0x10 | status 0 | bits 31:28 state, low bits current descriptor pointer |
| 0x14 | status 1 | bits 31:28 error code (non-zero = error), low bits active descriptor pointer |

States: 0 disabled, 1 active, 2 idle/waiting, 3 stopped, 4 suspend pending.

### 1.3 Descriptors and ring
16 bytes each:

| Word | Bits |
|---|---|
| 0 | 31 start of frame, 30 end of frame, 29 interrupt on completion, 28 end of table (wrap) |
| 1 | 0-14 byte count, 16-17 address extension (0 here), 18 parity (only when parity checking is enabled; makes the XOR of all 128 bits even) |
| 2 | buffer address low |
| 3 | buffer address high (+0x80000000, see 1.1) |

TX: start-of-frame on the first fragment, end-of-frame and interrupt-on-completion on the last. End-of-table on the last
descriptor of the ring, TX and RX.
RX: the reference also sets start-of-frame (bit 31) in every receive descriptor. b43 does not; whether it matters is [unknown].

Policy ring sizes: 512 TX descriptors per FIFO, 256 RX descriptors, 64 receive buffers of 1920 bytes posted.
A ring may not cross an 8 KB boundary when the 13-bit pointer form is used, nor a 64 KB boundary in the other form, so
512 descriptors is the limit for the 13-bit form.

Alignment is probed per core at attach (engine disabled):
1. Write 0xFF0 to a ring-address-low register and read it back.
2. Reads 0: the ring must be aligned to 4 KB, or to 8 KB when any ring of that engine has 256 or more descriptors.
   Write the ring address **after** setting enable.
3. Reads non-zero: 16-byte alignment is enough. Write the ring address **before** setting enable. The pointer and both
   status registers then contain the low bits of the ring address, i.e. pointer = (ring low + 16*index).

Pointer mask probe (engine disabled): write 0xFFFFFFFF to ring-address-low. If the low 12 bits read back non-zero, the mask
is (value now in the pointer register | 0xF), otherwise 0x1FFF.
Current index = ((status0 & mask) - (ring low & mask)) & mask, divided by 16; the ring-low term is only used in case 3.

A driver that always uses 8 KB-aligned rings of at most 512 descriptors satisfies both cases as far as alignment goes. It
still has to respect the order of address and enable, and the pointer base.

### 1.4 Control registers
| Bits | TX | RX |
|---|---|---|
| 0 | enable | enable |
| 1 | suspend | bits 1-7: receive offset in bytes |
| 2 | loopback | |
| 4 | flush | |
| 6-8 | outstanding-read code | |
| 9 | | separate header buffer |
| 10 | | continue a frame in the next descriptor when it overflows a buffer |
| 11 | parity check disable | parity check disable |
| 16-17 | address extension | address extension |
| 18-20 | burst length code | burst length code |
| 21-23 | prefetch control code | prefetch control code |
| 24-25 | prefetch threshold code | prefetch threshold code |

Values programmed for this chip:

| | TX | RX |
|---|---|---|
| outstanding reads | 1 | - |
| burst length | 6 | 3 |
| prefetch control | 3 | 3 |
| prefetch threshold | 3 | 3 |
| receive offset | - | 40 |
| parity | disabled | disabled |
| **resulting value** | **0x03780841** | **0x036C0851** (overflow-continue, bit 10, stays off) |

Overflow-continue (bit 10) is clear in both drivers [both], and in b43 and brcmsmac too. What the engine does with a frame that is longer than one buffer while the
bit is clear, go on in the next buffer or cut the frame, is [unknown]: no driver depends on it in normal operation, and it has not been measured. 1.6 shows how to avoid the case.

The physical units of the codes are [unknown] from this source. The codes are written to every TX FIFO and to RX FIFO 0.
The TX code fields are written first with enable clear, enable follows as a separate step.

### 1.5 Start, stop, reset
TX start: write the code fields; ring address and enable in the order given by 1.3; then post work through the pointer register.

RX start: ring address and control (one write with enable, offset, codes) in the order given by 1.3; fill buffers; write the pointer.

TX reset:
1. control = 0x2 (suspend only, enable clear).
2. Poll status 0 every 10 us, at most 10 ms, until the state is 0, 2 or 3.
3. control = 0.
4. Poll every 10 us, at most 10 ms, until the state is 0.

RX reset: control = 0, then poll every 10 us, at most 10 ms, until the state is 0.

Flush bit: set control bits 4 and 1 together (OR 0x12). To clear, wait for state 0, 2 or 3, then clear bit 4.

MAC bring-up order: all TX FIFOs, then RX FIFO 0 enable, then receive buffers.

**Enabled engines with an empty ring are silent.** Both drivers enable all TX engines during the core init and leave them enabled and resumed, with empty rings, for as long as the interface is up [both]. The microcode starts a host
frame only when the MAC reports a frame in a FIFO [microcode].

**Enabled and suspended from the start** is possible in this order: enable first, with the suspend bit clear and the MAC suspended, then suspend as in 2.3. This is what both drivers do when they come up on a channel where they must not
transmit yet [both]. Neither driver ever sets enable and suspend in one write; what that does is [unknown].

**Stopping with frames still in the ring** needs no flush (2.4) if the core is reset afterwards. Both drivers stop in this way [both]: suspend the MAC; TX reset as above for every FIFO, then the RX reset; reset the core; free the
buffers that are still in the rings, without waiting for a TX status. Free them only when the engine has reached state 0, or after the core reset: before that it may still read them [our advice]. The flush is for a driver that goes on
working without a core reset.

### 1.6 Receive buffers
- The engine puts the 40-byte receive header (section 7) at the start of the buffer, and the frame after it. The offset field
  must match (40, not 38 or 30 as on older cores).
- Before a buffer is posted, its first 16-bit word is zeroed. Hardware fills that word with the number of bytes that follow the
  40-byte header. The reference does not wait for it to become non-zero once the current-descriptor pointer has passed the buffer.
  A driver may keep b43's re-read loop as a safeguard.
- Required SHM set-up after each core init: **SHM 0x0020 = largest length that the header may announce**, in bytes [called "maximum receive frame length" in mainline
  brcmsmac]. The microcode drops a longer frame, counts it in SHM 0x104 and never gives it to the host; the 2 pad bytes are included in the comparison, the 40 header bytes are
  **not** [microcode]. Both drivers write their buffer size there: 1920 in one, 2044 in the other [both].
- The reference therefore leaves a gap of 40 bytes: with buffers of B bytes and SHM 0x20 = B, a frame with a length of B - 39 to B is accepted but does not fit (1881 to 1920
  for B = 1920). This is the only way in which a frame can need more than one buffer, and then it needs exactly two. Ordinary frames of a 1500-byte network are far below it.

**Close the gap [our advice]: make SHM 0x20 at most B - 40.** Either post buffers of at least 1960 bytes and keep SHM 0x20 = 1920, which is the better choice, or keep 1920-byte
buffers and write 1880. The byte count in the descriptor (1.3) must be the real buffer size. Then every frame has exactly one buffer, and the [unknown] of 1.4 does not matter.

What the reference does with a frame of two buffers [both]:
- There is no mark for the end of a frame in the descriptor or in the following buffer. The count comes only from the length in the first header: after the first buffer it takes
  ceil((length + 40 - B) / B) more, without looking into them, and **drops the whole frame**. It never joins the buffers.
- It stops early when it reaches the engine's current descriptor, and then forgets the rest. A buffer that completes later would be read as a new header.
- It assumes that the engine goes on in the next buffer, although bit 10 is clear. If the engine cuts the frame instead, the reference loses the next good frame.
- A mode that frees only the first buffer exists in the code of both drivers, but neither selects it for this core.
- b43 counts differently: it leaves out the 40 header bytes and so can skip one buffer too few.

What to do with a header whose length + 40 is larger than the buffer [our advice]: with the gap closed this cannot be a real frame; the driver has lost its place in the ring or the header is
damaged. Do not guess how many buffers to skip. Stop the receive processing and re-initialise the MAC and the receive ring. Log the length, the slot and the current descriptor.

### 1.7 Interrupts
| Register | Value | Meaning |
|---|---|---|
| 0x100 | 0x01000000 | receive interrupt moderation FIFO 0: frame count 1 (bits 24-31), timeout 0 (bits 0-23) |
| 0x20 + 8*n | | DMA interrupt reason, FIFO n |
| 0x24 | 0x00010000 | DMA interrupt mask FIFO 0: receive done only |
| 0x128 | | MAC interrupt reason; bit 15 = DMA (service receive), bit 29 = TX status available, bit 11 = PHY TX error, bit 16 = flush done |

No DMA interrupt is enabled for FIFOs 1-5: transmit completion comes only from TX status (section 6).
Errors are polled by a periodic watchdog with a period of 1 s (confirmed in both reference drivers). For n = 0..5 read 0x20 + 8*n and test 0xDC00:

| Bit | Meaning | Action |
|---|---|---|
| 10 | descriptor error | full MAC re-init |
| 11 | data error | full MAC re-init |
| 12 | descriptor protocol error | full MAC re-init |
| 13 | receive descriptor underflow | not part of the 0xDC00 test: ignored |
| 14 | receive FIFO overflow | full MAC re-init |
| 15 | transmit FIFO underflow | full MAC re-init |

### 1.8 Differences from mainline
| | This core | b43 `dma.c` | brcmsmac `dma.c` |
|---|---|---|---|
| Register layout, state codes, error bits | - | same | same |
| Descriptor byte count | 15 bits | 13 bits (0x1FFF) | 15 bits |
| Ring | 512 TX / 256 RX | 256 / 256 | 64 / 256 |
| Alignment | probed | fixed 8 KB ring memory | same probe and same write order |
| Pointer base | ring low bits included in the 16-byte-aligned case | assumes 0 | handled |
| Pointer mask | probed | 0x1FFF | fixed |
| Burst / prefetch / outstanding reads | programmed, 1.4 | never written (reset default) | not programmed |
| Receive offset | 40 | 38 (firmware 598 format) / 30 | 38 |
| Enable vs. address | depends on probe | enable first, then address | depends on probe |
| High address word | +0x80000000 | same, through the translation bit | same |

The smallest change to b43 is: receive offset 40, the new headers below, the control codes of 1.4, and 512 descriptors if
wanted. The register code can stay.

## 2. Transmit FIFOs

### 2.1 Mapping
| FIFO | Use | 802.1D priorities |
|---|---|---|
| 0 | background (AC_BK) | 1, 2 |
| 1 | best effort (AC_BE) | 0, 3 |
| 2 | video (AC_VI) | 4, 5 |
| 3 | voice (AC_VO) | 6, 7 |
| 4 | broadcast/multicast after DTIM | - |
| 5 | ATIM, not attached by the reference | - |

This is the same order as in b43. Before a frame is posted to FIFO 4, its frame ID (3.2, offset 0x0C) is written to
SHM 0x00A8, so that the microcode knows the last multicast frame.

### 2.2 FIFO memory
FIFO memory is a pool of 512-byte buffers handed out by a buffer manager; there are no fixed per-FIFO start/end registers as
on older cores. Total = ((reg32 0x15C >> 3) & 0x1FF) * 4 buffers.
1. 0x542 = total; 0x540 = 5; poll 0x540 bit 0 until clear (10 us steps, about 200 us).
2. For each FIFO in the order 7, then 0..5, write the limits below, then 0x550 = 0x740C and 0x548 = FIFO | 0x10 to latch.

| FIFO | 0x54A (max) | 0x54C (min) | 0x520 | 0x54E |
|---|---|---|---|---|
| 7 (microcode templates) | 42 | 42 | 42 | 0x262A |
| 0..5 | total - 42 | 32 | 0x0B | 0x1216 |

   Values 1 / 0x0202 for FIFOs 0-5 belong to other core revisions; do not use them here.
3. The 42 buffers of the template FIFO are then reserved one by one through 0x530-0x536. Without this step the microcode templates
   have no memory. Exact sequence: core bring-up topic (spec 50, section 8.2).

### 2.3 Suspend and resume a FIFO
Register 0x150, bits 0 to 5: bit n set = **FIFO n has been asked to suspend, and the microcode has not confirmed it yet** [likely]. It does **not** say whether frames are left. (An earlier version said "the MAC still has work from FIFO n". That was wrong.) The reasons: both drivers call a FIFO suspended
when its DMA is suspended and its bit is 0 [both]; and the microcode has a register with one bit per FIFO in the same order, where it confirms each request by writing the bit back [microcode]. Bits 8 to 13 are the same for another kind of request, probably a flush by the DMA engine [likely]. Neither driver uses that on this chip.
So a clear 0x150 is normal with full rings as long as no suspend is asked for, it does not prove that a ring is empty, and posting to a suspended engine does not set it. Compare the ring pointers to see whether frames are left. Our advice: post only to an engine that is enabled and resumed.
FIFOs 0 to 4 are used on this chip; FIFO 5 is not (`50-core-bringup.md` 11.5).
Suspend: (1) force the MAC awake (MACCTL 0x120 bit 26) and wait for it; (2) suspend the MAC; (3) set DMA control bit 1;
(4) poll 0x150 until 0, 10 us steps, at most 80 ms; (5) enable the MAC.
In step 4 both drivers test the whole 32-bit register, not only the bit of this FIFO [both]. Read the register once before the first transmission: if it is not 0
then, suspending would run into the time limit every time. A run into the time limit is an error: do not assume silence.
A FIFO is suspended when its DMA is suspended and bit n of 0x150 is clear. Resume: clear DMA control bit 1, then drop the
forced wake when no other user holds it.

**Suspending with frames left works** [microcode]. The microcode answers the request also while the MAC is suspended, and whatever is in the FIFO. So 0x150 becomes 0 without a flush, and the flush is not needed first. What it does for the FIFO:
- It throws the frame that was loaded, with its count of attempts, and all frames already in the FIFO memory out of its queue, until nothing new has arrived for about 32 us. Then it confirms.
- It writes **no TX status** for them.
- Frames in the ring that the engine has not fetched stay there.

Whether the engine fetches the discarded frames again after the resume is [unknown]. Both drivers resume after a quiet time without touching the ring [both], so they expect it [likely]. **Do not build on it** [our advice]: to pause with frames left, use the MAC suspend alone, which loses nothing (`50-core-bringup.md` 11.1, 11.5). If FIFOs had to be
suspended with frames left, flush them afterwards and post the frames again.

### 2.4 Flush
1. Suspend the MAC and select the fast clock.
2. Save the low 16 bits of reg32 0x1A0; write (old & 0x0000C8FF) | 0x800. The upper half is written as 0, also when restoring.
3. Resume every listed FIFO that is suspended and has its 0x150 bit clear.
   Register 0x1A0 is called "MAC control 1" in mainline brcmsmac, without bit names. The write sets the field in bits 8-13 to 8 for the time of the flush. Apart from debug dumps, no other use was found in either driver; its meaning is [unknown].
4. For each listed FIFO: write SHM 0x007E = 1 << FIFO (the flush request to the microcode). Poll every 10 us, at most 80 ms, until
   0x150 == 0 **and** the FIFO's DMA state is 2 **and** SHM 0x007E reads 0.
5. If all succeeded: for each listed FIFO set DMA suspend, and poll (same limits) until 0x150 == 0 and the state is 2.
6. Restore the clock and 0x1A0.
7. Read the TX status queue until it is empty, enable the MAC, take **all** frames that are left in the rings back, reset and re-init the DMA channels.

**Flushed frames get no TX status** [microcode]. (An earlier version said that they report suppress code 2. That was wrong.)

| Question | Answer |
|---|---|
| Record per frame? | None, neither for frames in the FIFO nor for frames in the ring. While the MAC is suspended, and here it always is, the microcode discards them silently. Both drivers take everything that is left in the ring back by themselves, as if it had not been sent [both] |
| What are the records of step 7? | Those of frames that were finished before the suspend. Read them **before** taking the rest back, otherwise a frame that was sent counts as flushed. Both drivers empty the queue here without the limit of 6.1, once, with the MAC still suspended [both] |
| Must the queue be read during step 4? | No. The flush adds nothing to it, and no driver reads it there [both]. How many records it holds is [unknown]; it does not matter for the flush |
| Is the reset of the rings necessary? | Do it always. Both drivers do, also when nothing was left [both]. After step 5 the engine is suspended and has run to the end of the ring; whether the same ring could simply go on was not seen anywhere. The reset also sets the pointers of host and engine to the same start |
| One FIFO after the other? | Yes [both]: request, wait, next FIFO. Waiting for the whole of 0x150 is no contradiction, because it shows open requests and not frames (2.3). Frames in FIFO 3 do not hold up the flush of FIFO 1. All FIFOs of one flush share the same MAC suspend |
| How long? | The engine fetches the rest of the ring, and the microcode discards it. Some hundred frames of 1500 bytes should take a few milliseconds [our estimate]; 80 ms per FIFO is the limit for an error |

If a limit in step 4 or 5 runs out, the state of the FIFO is unknown: do not go on, reset the core (`50-core-bringup.md` section 5) and free the frames as in 1.5.

For the implementation [our advice]: after step 7 report each frame taken back to mac80211 as not acknowledged, without feeding it to the rate control, or post it again with a new header. Aggregated frames that are dropped leave a hole in the sequence numbers of their session, which mac80211 must close with a BAR.
At a channel change within a scan the null frame has already been waited for, so the rings are normally almost empty.

### 2.5 Posting workaround
Core rev 42 needs the MAC awake when the DMA pointer register moves. If MACCTL bit 26 is not already set: set it, wait for
wake, write the pointer, release. The reference skips this only when its own power state says the MAC cannot be asleep.

### 2.6 What starts a transmission in the microcode
The question behind this: the card only receives, closed loop is on, the front-end table has its transmit entries, and there is nothing to send. Can something start a transmit sequence by itself? The microcode is the same in both drivers,
so every statement marked [microcode] holds for both.

**A frame is started in one way only**: the microcode sets bit 0 of M 0x500 [microcode]. All places that do so, and what each needs:

| What is sent | Needs |
|---|---|
| host frame | a frame in a transmit FIFO, so an active transmit DMA engine |
| beacon | AP or IBSS mode (or HOSTF1 bit 2), and a template marked as valid in M 0x124[1:0] |
| probe response | AP or IBSS mode, and a received probe request |
| ACK, CTS, block ACK, beamforming report as an answer | a received frame that matches the address match table |
| beamforming report after a poll | the same, and a sounding frame received before it |
| null data packet for sounding | an announcement frame of our own, sent from a FIFO directly before it |
| CTS-to-self | SHM 0xB8 not 0 when the MAC is suspended |
| null frames and CTS for Bluetooth coexistence | HOSTF1 bit 4 |
| test transmission | SHM 0xD8 not 0 |

With no transmit engine, an empty match table, INFRA = 1 and AP = 0, no template, HOSTF1 bits 2, 4 and 10 clear, and SHM 0xB8 and 0xD8 = 0, none of them can happen. This agrees with `50-core-bringup.md` 11.8, which also
has the counters that prove it.

**Things that look as if they could transmit, and do not** [microcode]:
- Noise measurement: uses the I/Q estimator of the PHY (P 0x270 to 0x272), receive only.
- CCA reset by the microcode, and its change of the receive chains: they trigger only the reset-to-receive sequence. The receive chains are changed only if HOSTF3 bit 7 is set, and then go back to all chains (7), not to the mask of
  the host. Keep the bit clear with a one-chain mask.
- Tones and calibrations: the microcode never writes P 0x460, P 0x400 or P 0x382. There is no periodic calibration in it. Only the host starts one.
- Direct trigger of a PHY sequence (P 0x402): one routine does it, and only after a command of the host. See the next paragraph.

**The distance-measurement words, SHM 0x1838 and 0x183A.** The only direct trigger of a PHY sequence in the microcode belongs to a function that measures the time of flight to another station [likely for the purpose; the mechanism is
[microcode]]. SHM 0x1838 is the command word of the host, SHM 0x183A the working copy and state of the microcode. The command is given by writing 0x1838 and then bit 9 (0x200) of M 0x124. The microcode copies the whole word to 0x183A
and clears the M 0x124 bit. It reads 0x1838 nowhere else, so 0x1838 alone does nothing.

| Bits of 0x183A | Who sets them | Effect [microcode] |
|---|---|---|
| 0 | host command | prepares for a measurement frame from the other side. Needs also bit 0 of SHM 0x18A2, which only the host sets |
| 3:0 = 2, then 4 | microcode, only if bit 0 was set, for a received measurement frame that matches the address match table and is answered | 4: the acknowledgment uses prepared settings. 2 or 4: the measurement routine runs when that transmission ends |
| 7:4 = 2 | microcode, only while it sends a frame of the host whose transmit header carries the measurement flag | the measurement routine runs when that transmission ends, or when an ACK for us arrives |
| 8 | host command | the acknowledgment may use the prepared settings (state 4 above) |
| 9 | host command | the measurement routine runs the PHY sequence. Without this bit it only sets the end state |
| 11:0 = 0x088 | microcode, at the end of the measurement routine | end state, nothing follows. Bits 8 and 9 are cleared with it |
| 11:10 | nobody except through the command word | never tested |
| 15:12 | nobody except through the command word | never tested, never changed |

- *Writers outside the microcode*: neither initial-value table writes the two words, so a band or channel change does not touch them. One driver writes 0x1838 only for a distance measurement (0x000, 0x001, 0x101, 0x200 or 0x201,
  each followed by M 0x124 = 0x200) and never writes 0x183A. In the other driver no use of this function was found.
- *Receive only*: if 0x183A is 0 and no command is given, no bit of it can become 1. Every write by the microcode needs a bit that is already set or a host frame in transmission. Beacons, damaged frames, sounding frames and band changes
  do not reach these writes. At its start the microcode clears all of SHM up to 0x1FFF, unless bit 5 of M 0x124 is set.
- *What starts a transmission*: none of the bits. They change an acknowledgment that is sent anyway, or act after a transmission. Bit 9 is the only bit that allows the write to P 0x402, and it needs bit 1, 2, 5 or 6 as well, plus the end
  of a transmission or an ACK that matches the address match table. The values for P 0x402 come from a list of the host from SHM 0x1892 on. The known list uses trigger bits 10 and 13, which are not among the commands of `10-phy-init.md` 4.2.
  Whether they turn the transmitter on is [unknown]; treat them as if they did.
- *Check in a receive-only driver* [our advice]: clear both words after the initial values, never write bit 9 of M 0x124, and refuse to enable the MAC if `0x1838 & 0x0FFF` or `0x183A & 0x0FFF` is not 0. Bits 15:12 have no effect and may be
  ignored. Testing all 16 bits of both words is stricter and is also safe for a healthy card, because nothing sets any bit without a command.

**The PHY alone**: in neither driver nor in the microcode is there a sign that the PHY starts a transmit sequence without the MAC or the host. What the hardware itself can do cannot be read from software, so this is [likely].
Closed loop only changes the gain of transmissions; turning it on starts none [likely]. For proof on the card use the counters of `50-core-bringup.md` 11.8. They do not see tones.

**The microcode also writes the front-end override P 0x73e and P 0x93e**, see `10-phy-init.md` 6.6. It never accesses the registers of the power loop, P 0x070, 0x640, 0x642 and 0x648.

## 3. Transmit header

### 3.1 Layout of a transmit buffer
```
[4-byte prefix][124-byte (0x7C) header][802.11 header][IV][body][space for ICV is NOT included]
```
The prefix is present when bit 0 of 16-bit register 0xA00 is clear; the reference clears it. A prefix with byte 0 bit 0 set is
16 bytes long instead of 4; only the 4-byte form is used here. There is no PLCP between header and frame.

Prefix (32-bit, initial value 0x00000002):

| Byte.bit | Meaning |
|---|---|
| 0.0 | prefix length: 0 = 4 bytes, 1 = 16 bytes |
| 0.1 | always 1 [unknown] |
| 2.0 | extension of the aggregation epoch |
| 2.1 | aggregation epoch, section 4 |

### 3.2 Fixed part
Offsets from the start of the 124-byte header:

| Off | Size | Field |
|---|---|---|
| 0x00 | 2 | length of the IV in the frame (4 WEP, 8 TKIP/CCMP, 18 WAPI), 0 if not encrypted |
| 0x02 | 2 | MAC control low, 3.3 |
| 0x04 | 2 | MAC control high, 3.3 |
| 0x06 | 2 | channel specification of the current channel |
| 0x08 | 1 | offset of the IV = length of the 802.11 header incl. QoS and 4th address |
| 0x09 | 1 | never written, 0 [unknown] |
| 0x0A | 2 | on-air MPDU length: 802.11 header + IV + body + ICV + 4 (FCS), +8 if hardware appends the TKIP MIC |
| 0x0C | 2 | frame ID, echoed in TX status |
| 0x0E | 2 | sequence control field of the frame |
| 0x10 | 2 | expiry time = TSF low word >> 8 (256 us units). Valid only with control-low bit 12 |
| 0x12 | 2 | status, write 0 |
| 0x14 | 4 x 20 | four rate blocks, 3.4 |
| 0x64 | 1 | bits 4-7 cipher code (8.1), bits 0-3 BSS index |
| 0x65 | 1 | hardware key slot |
| 0x66 | 1 | max MPDUs per A-MPDU, primary rate |
| 0x67 | 1 | max MPDUs per A-MPDU, fallback rates (same value is written) |
| 0x68 | 2 | bits 4-15: max A-MPDU duration in us (low nibble dropped); bits 0-3: minimum MPDU start spacing code |
| 0x6A | 1 | block-ack window size - 1 |
| 0x6B | 1 | log2 of max A-MPDU length = 13 + length exponent of the peer. The reference writes 0 for HT peers; better fill it for them too (4.1) |
| 0x6C | 10 | TKIP phase-1 key, five 16-bit words; 0 for others |
| 0x76 | 3 | TKIP: first three bytes of the IV |
| 0x79 | 3 | 0 |

Frame ID: bits 0-2 FIFO number, bits 5-14 free for the host (the reference uses 5-8 for the fragment number and 9-14 as a counter),
bit 15 marks rate-probe frames by convention. Bits 0-2 must hold the FIFO, because TX status is routed by them.

### 3.3 MAC control
Low word (0x02):

| Bit | Meaning |
|---|---|
| 0x0002 | forces a new aggregate to start with this MPDU; the epoch is flipped as well. Not seen set on this core: write 0 |
| 0x0040 | may be aggregated (A-MPDU) |
| 0x0080 | expect an acknowledgment |
| 0x0100 | count retries against the long retry limits instead of the short ones [microcode] |
| 0x0200 | ignore the power-save filter, 6.3 (used for beacons and frames sent to sleeping peers) [microcode] |
| 0x0400 | frame burst allowed |
| 0x0800 | hardware assigns the sequence number |
| 0x1000 | expiry time valid |
| 0x2000 | hardware computes and appends the TKIP MIC |
| 0x4000 | first fragment (set on every unfragmented frame) |
| 0x8000 | RIFS [likely] |

High word (0x04):

| Bit | Meaning |
|---|---|
| 0x0002 | fixed rate. Clear = the four rate blocks are an auto-rate table. Changes the count format in TX status |
| 0x0004 | VHT frame that is not part of an aggregate; it is then sent as a single-MPDU A-MPDU. Must be clear when 0x0040 is set in the low word |

**When to set 0x0004** [both]: if the rate is VHT and the frame is not aggregated. For CCK, legacy OFDM and HT it stays clear. So 0x4800 with **0x0002** is right for a broadcast management frame at OFDM 6 Mbit/s with one rate block.
(An earlier version of the table in 4.1 said that every frame outside an aggregate has the bit. That was wrong.) One exception was seen: at least one driver also sets it on every frame that went through the queue of an aggregation session and was then
sent alone, whatever its rate. The microcode looks at the bit only for frames in HT or VHT format, so for a legacy frame 0x0006 would have the same effect as 0x0002 [microcode]. Write 0x0002.

Unicast QoS data to QoS-capable peers carries a host-assigned sequence number per TID (aggregated or not). For all other
non-control frames the reference sets 0x0800.

**Fragments** [both, and microcode]: the host does not need to know the number.

| | First fragment | Every further fragment |
|---|---|---|
| unicast QoS data: number from the host | 0x4000 set, 0x0800 clear | both clear. Same number as the first; the counter of the TID goes up only after the last fragment |
| all other frames: number from the hardware | 0x4000 and 0x0800 set | **0x0800 set**, 0x4000 clear |

With 0x0800 the microcode raises its own counter only if 0x4000 is set too. Without 0x4000 it writes the present value again, so the further fragments get the number of the first [microcode]. The fragment number, bits 3:0 of the sequence control field, always comes from the host and is kept.
- There is one hardware counter for all FIFOs and receivers. If another frame with 0x0800 and 0x4000 starts between two fragments, the rest would get a wrong number [derived]. Fragments normally follow each other directly, so this needs a failed fragment; the receiver then drops the incomplete frame.
- Our advice: follow the table. mac80211 numbers unicast QoS data per TID and gives all its fragments the same number; for the rest it asks the driver, and that is 0x0800. Do **not** add a counter of the host for the other frames: it would run beside the one of the hardware for the same receiver, and equal numbers look like repetitions there.
- mac80211 makes fragments only if the user sets a threshold. Aggregated frames are never fragmented.

### 3.4 Rate block (20 bytes; block i at 0x14 + 20*i)
| Off | Size | Field |
|---|---|---|
| 0x00 | 2 | PHY control 0 |
| 0x02 | 2 | PHY control 1 |
| 0x04 | 2 | PHY control 2 |
| 0x06 | 6 | PLCP, section 5 |
| 0x0C | 2 | alternative for a narrower transmission: bits 0-1 its bandwidth code, 3 = none; bit 2 beamformed, bits 3-8 its power offset. Used only with HOSTF1 bit 0 and when the wide channel is not free [microcode; the last condition likely]. Both drivers write 3: always write 3 |
| 0x0E | 2 | rate in 500 kbit/s units |
| 0x10 | 2 | protection control |
| 0x12 | 2 | beamforming word; bit 6 set if STBC. 0 if beamforming is not used |

The hardware tries the blocks in order. The last valid block has bit 5 of protection control set.
A fixed-rate frame uses one block, with that bit in block 0. Management and multicast frames may use a second block with the lowest basic rate.

PHY control 0:

| Bits | Meaning |
|---|---|
| 0-1 | 0 CCK, 1 OFDM (legacy), 2 HT, 3 VHT |
| 2 | always 1 |
| 3 | beamformed |
| 4 | short preamble (CCK) / greenfield (HT) |
| 6-9 | TX chain mask, bit 6 = chain 0 |
| 14-15 | bandwidth: 0 = 20, 1 = 40, 2 = 80, 3 = 160 MHz |

The mask is chosen per class of frame, see 3.4.1. STBC doubles the stream count for VHT and adds one for HT. Beamformed frames use all chains.

PHY control 1:

| Bits | Meaning |
|---|---|
| 0-2 | position of the transmission in the channel: (channel specification bits 8-10) shifted right by 0 for 20 MHz, 1 for 40 MHz, 2 for 80 MHz |
| 3-8 | signed 6-bit power offset, -32..31, 0.5 dB steps; **positive lowers the power**. 0 = no change. Values and rounding: `40-txpower-cal.md` 6.4, which also covers ACK, CTS and other responses made by the MAC |

PHY control 2:

| Type | Bits 0-5 | Bit 6 |
|---|---|---|
| HT | MCS 0..32 | STBC |
| VHT | bits 0-3 MCS, bits 4-5 streams - 1 | STBC |
| OFDM | index 0..7 for 6, 9, 12, 18, 24, 36, 48, 54 Mbit/s | 0 |
| CCK | index 0..3 for 1, 2, 5.5, 11 Mbit/s | 0 |

Protection control (low bits):

| Bits | Meaning |
|---|---|
| 0 | RTS/CTS rate is OFDM (clear = CCK) |
| 2 | RTS/CTS protection |
| 3 | CTS-to-self (used instead of bit 2) |
| 4 | short preamble for the RTS/CTS |
| 5 | this is the last valid rate block |
| 6 | beamforming related, no index available |
| 8-11 | PLCP rate nibble of the RTS/CTS rate (as in the OFDM SIGNAL field; for CCK the low nibble of the PLCP rate byte) |
| 12-15 | beamforming index |

Bits 0-4 and 8-11 matter only if bit 2 or 3 is set. There is no RTS frame or RTS PLCP in the header: hardware builds both.
LDPC, SGI and group ID appear only in the PLCP, not in the PHY control words.

### 3.4.1 Choice of the transmit chains, and SHM 0x5D4 to 0x5DA
An earlier version said that the mask comes from a table of the board. That was wrong: the table is the same for every board, and a rule adjusts it [both].

| Class | Chains | SHM word (16 bit) |
|---|---|---|
| CCK | chain 0, or both by the rule | 0x5D4 |
| legacy OFDM | chain 0, or both by the rule | 0x5D6 |
| one space-time stream | chain 0, or both by the rule | 0x5D8 |
| two space-time streams | both. Not possible while only one chain may transmit: write 0 | 0x5DA |

**Rule** [both]. For each class take the largest per-frame power offset over its rates (unit 0.5 dB, `40-txpower-cal.md` 6.4), once as sent with one chain and once as sent with two; a rate that is switched off counts as 31.
Use both chains if (offset with two chains) < (offset with one chain) + 6. The 6 are the 3 dB that the second chain adds, so the second chain is used only if it raises the total power. The
offsets for one and for two chains can differ because the limits do.

**SHM words** [both]. Value: bit 0 = chain 0, bit 1 = chain 1. They are written after every core init, and again after every change of channel width, power limits or usable chains.
The microcode uses them for the frames that it makes itself, such as ACK, CTS and block ACK: it puts the CCK or the OFDM word into bits 6 and up of PHY control 0. If 0x5D4 is 0 it skips this step; the mask of
such frames is then [unknown]. [likely, microcode]
- The common initial values already set these words, for three chains: 0x5D4 = 0x0001, 0x5D6 = 0x0207, 0x5D8 = 0x0207, 0x5DA = 0x0307, 0x5DC = 0x0007. Here only the low bits are the mask; the high byte belongs to older PHYs
  and is written as 0. If the host leaves its write out, OFDM responses go out on all chains.
- For frames in HT or VHT format that the microcode makes itself it takes 0x5DC, which neither driver writes on this core rev. It keeps the 7 of the initial values [microcode]. Frames of the host are not affected, their
  mask comes from the header. Five places in the microcode use these words [microcode]. Four of them send RTS, CTS, null frames, beacons or probe responses, always as CCK or OFDM [likely]. The fifth sends the
  responses; ACK, CTS and block ACK are CCK or OFDM frames. Only a response in HT or VHT format would use 0x5DC, and the beamforming report is the only candidate [likely].
  So a station that does not announce beamforming should never use it [likely].

**When only one chain may transmit** (heat, `40-txpower-cal.md` 10.1; GPIO 2, `50-core-bringup.md` 12.4): mask 1 in every header, no two-stream rates, and SHM 1, 1, 1, 0. Changing only the headers
leaves the responses on both chains. The power offsets in the headers and in the response blocks must be those for the number of chains really used; with offsets for one chain on two chains the
total power is up to 3 dB too high. In this state PHY 0x401[2:0] is the transmit mask too (1, not 3); run `10-phy-init.md` 7.2 for it, with the MAC suspended [both].
Our advice for the first transmission: this one-chain state, all the time. In this state also write SHM 0x5DC = 1. The drivers do not do this, but the word is used in the same way as the other four and the
write can only take chains away [likely]. Never write 0 there: the frame would have no chain at all.

**Only chain 1 may transmit** [both]: the rule takes chain 0 if it is usable, otherwise chain 1. So mask 2 in every header (bit 7 of PHY control 0), also for CCK, no two-stream rates, and SHM 0x5D4, 0x5D6, 0x5D8, 0x5DA = 2, 2, 2, 0.
0x5DC = 2 is our advice; the drivers do not write it. The microcode copies the CCK or the OFDM word into bits 13:6 unchanged, so ACK and CTS follow [microcode]. Before the first such frame load a weak index for chain 1
and do the steps of `40-txpower-cal.md` 8.4.4 for it. Not measured on this board. The complete set, also for the PHY mask: `40-txpower-cal.md` 8.4.6. At 2.4 GHz our first version always uses it (8.4.5 there).

Bit 12 of 0x5D4 makes the microcode leave the chain field of its own frames alone [microcode]. The drivers set it only during a calibration [both]. Keep it 0.

### 3.4.2 One and two streams on two chains
**The host gives two things: the number of streams and the chain mask.** The streams stand in PHY control 2 and in the PLCP, the mask in PHY control 0. There is no third field for "which stream on which chain", and no register for it is written for this PHY; only an older PHY type has such a word [one driver]. So the PHY does the mapping itself.
Two streams on mask 3 are one stream per chain; one stream on mask 3 is the same signal on both, with a small cyclic shift on one of them [likely; the drivers look up the power limit of such frames under that name]. Which stream goes to which chain is [unknown] and does not matter to the host.

**Rule for our first version** [our advice, simpler than 3.4.1]:

| Frame | Mask, PHY control 0 bits 9:6 | Condition |
|---|---|---|
| CCK, legacy OFDM, one stream in HT or VHT | **one chain**. 5 GHz: chain 0, or chain 1 if chain 0 has not passed its test. 2.4 GHz: chain 1 | |
| two streams | both (0x00C0) | both chains passed on this sub-band, and together (`40-txpower-cal.md` 8.4.6); the chip is not too hot; the peer receives two streams. Never at 2.4 GHz in the first version |

- One stream on both chains is left out. It gains 3 dB at most, and nothing where the limit is for the sum of the chains; there the rule of 3.4.1 takes one chain as well.
- SHM 0x5D4, 0x5D6, 0x5D8, 0x5DA = 1, 1, 1, **3** and 0x5DC = 1, with P 0x401[2:0] = 3. If a condition of the second row fails: the one-chain state of 3.4.1, and no two-stream rate in any block.
- The mask must hold at least as many chains as the frame has streams [derived]. Check it in the code for every rate block.
- No STBC: do not announce it for transmission.
- What the station announces: reception with two streams stays. If only one chain may send, give the lower transmit capability (HT: "transmit set differs", one stream; VHT: transmit map with one stream) [IEEE 802.11]; mac80211 then offers no two-stream rate [Linux 7.2.11, mac80211]. For a short time, such as heat, replace such a rate in the driver by the same MCS with one stream.

**Power with two streams** [both for the calculation, `40-txpower-cal.md` 6.1]. Each chain has its own target and its own limit. A limit for the sum is 12 qdBm less for each of two chains, the same for two streams, for one stream on two chains and for STBC [one driver for "the same"]. The board limits are per chain and are not reduced.
- One offset field per frame serves both chains. So **give both chains the same target**: the one for one-stream frames, also on the chain that never sends such frames. Otherwise the offset for the one chain makes the other 3 dB too weak. If the board limits of the chains differ, take the lower one.
- Example: limit 23 dBm radiated at 5 GHz, no board limit in the way. 92 - 26 = 66 for the sum. One chain: 66 - 6 (back-off) = 60. Two chains: 66 - 12 - 6 = 48 each. Target of both chains 60; one stream offset 0; two streams offset 12 qdBm, **field 6**, PHY control 1 = 0x0030.

**The loop on the second chain** sees only frames with an offset then. The drivers run like this as well whenever the sum limit counts [derived], so the loop should take the offset into account [likely]. Check it once before normal traffic with two streams [our construction]:
1. The test of `40-txpower-cal.md` 6.4.1 for the sign and the immediate effect.
2. Chain 1 alone (mask 2), step 7b of 8.4.4 there, 8 frames with offset 0. Note the index.
3. The same with field 6. The index must stay within 2 of the noted one.

If the index moves about 6 steps towards stronger, the loop does not know the offset and would cancel it. Then use no offsets for the number of streams: set both targets to the value for two chains (48 in the example), for all frames. One-stream frames are then 3 dB weaker than allowed, and nothing is above its limit.

### 3.4.3 Protection, and RTS, CTS and responses on wide channels
**Width of the frames that the MAC makes itself** [microcode]. All of them are CCK or legacy OFDM. With OFDM and a width above 20 MHz the same 20 MHz signal is sent in every 20 MHz part (a duplicate) [IEEE 802.11]. The MAC writes the width and the position of such a frame as in 3.4, so the host has nothing to do:

| Frame | Width | Position |
|---|---|---|
| RTS, CTS-to-self, OFDM | that of the data frame that follows, from its rate block | that of the data frame |
| RTS, CTS-to-self, CCK | 20 MHz | primary channel |
| ACK, block ACK, CTS | that of the **received** frame: 20, 40 or 80 MHz, as the PHY found it | calculated from SHM 0xA0 |
| CTS after an RTS that announces its width | see below | the same |

- So after a data frame of 80 MHz with RTS, the RTS, the CTS of the peer and its block ACK cover the whole 80 MHz. Stations that know only 20 MHz understand them on every part.
- **An RTS can announce its width.** The transmitter address then has the group bit set, and the PHY reads width and "dynamic" from the scrambler bits [IEEE 802.11]. Our MAC answers such an RTS like this [microcode]: width announced narrower than our channel: CTS with the announced width.
  As wide as our channel: full width if the secondary part was last seen free within SHM 0x18A4 (60 from the initial values, probably us [likely]); otherwise one step narrower if the RTS says "dynamic", and **no CTS** if it does not. In such a CTS bit 7 of PHY control 2 is set, which makes the PHY announce the width too [likely].
  This needs PHY 0x42 bit 15 and the masks of `50-core-bringup.md` 9.5 [likely]. No CTS in this case is correct behaviour, not a fault.
- Our own RTS does not announce a width: neither driver sets anything for it [both], and the MAC sets bit 7 only in the CTS above. An access point then answers with the width of the RTS. Good enough.
- Two switches change these rules; leave both at 0: HOSTF1 bit 15 (RTS and CTS over the whole channel, whatever the width of the data) and HOSTF2 bit 5 (answers at 20 MHz if the received frame is weaker than SHM 0x18E, initially -80 dBm [likely]) [microcode]. Neither was seen set [one driver; the other was not searched for it].

**Power of these frames** [microcode]. RTS and CTS-to-self take their offset from the same SHM rate block as an ACK of that rate (`40-txpower-cal.md` 6.4), not from the header. There is **one offset per rate, for all widths**. Both drivers write the value of the full channel width for OFDM, which is the one for duplicates, and the value "20 MHz frame in this channel" for CCK [both].
An ACK of 20 MHz in an 80 MHz channel then goes out with the offset for 80 MHz. That is only right if this one is the larger offset.
Our rule: **for each of the 12 rates write the largest offset field of all widths from 20 MHz up to the channel width** [our advice], for the chain that sends them. It costs a little power on some responses and never exceeds a limit.

**When to protect.** The header bits are those of 3.4: bit 2 RTS, bit 3 CTS-to-self, never both.

| Frame | What to do | Source |
|---|---|---|
| every MPDU that may be aggregated (control low 0x0040) | **RTS, in every rate block** | both drivers do this by default [both] |
| HT or VHT frame that is not aggregated, if `bss_conf.ht_operation_mode` bits 1:0 are not 0 | RTS | [our advice]. mac80211 only stores this field and reports it with `BSS_CHANGED_HT`; it protects nothing because of it [Linux 7.2.11, mac80211]. The drivers use CTS-to-self here, and only for 40 MHz frames beside stations with 20 MHz [one driver, likely] |
| rate with `IEEE80211_TX_RC_USE_RTS_CTS` | RTS | mac80211: frames above the RTS threshold at legacy rates, every rate after the first, two streams to a peer in dynamic power save |
| frame longer than `wiphy->rts_threshold` at an HT or VHT rate | RTS | mac80211 sets the flag of the rate only for legacy rates, and `control.use_rts` for all [mac80211]. So test `control.use_rts` too |
| rate with `IEEE80211_TX_RC_USE_CTS_PROTECT` | CTS-to-self | 2.4 GHz only: 802.11b stations nearby |
| group address, CCK data | nothing | |

- The first row also covers the protection against stations that know only older formats, hidden stations, and a busy secondary channel at the receiver. With aggregates the RTS costs little: about 0.1 ms for up to 5.4 ms of data.
- If the RTS bit is set, the CTS answers are counted as in 4.1 and 6.4.

**Rate of the RTS** [both]: the highest basic rate that is not above the reference rate of the data rate, for each rate block by itself. **mac80211 does not calculate it for HT and VHT**: `rts_cts_rate_idx` is then 0, the lowest rate of the band, and not a basic rate by rule [mac80211]. So do it in the driver:

| MCS, without the streams | 0 | 1 | 2 | 3 | 4 | 5 | 6 to 9 |
|---|---|---|---|---|---|---|---|
| Reference rate, Mbit/s [both] | 6 | 12 | 18 | 24 | 36 | 48 | 54 |

With the basic rates 6, 12 and 24 this gives 6, 12, 12 and then 24. The reference uses a CCK rate of at most 11 Mbit/s if 802.11b stations have to hear it (2.4 GHz with `use_cts_prot`) [both].

**A busy secondary channel: the host does nothing** [both]. With the masks of `50-core-bringup.md` 9.5 and HOSTF1 bit 0 clear, the carrier sense covers all 20 MHz parts of the channel, and a frame waits until all are free [likely: if that flag is set the drivers take the secondary part out of the mask, and the microcode then chooses the narrower alternative of offset 0x0C when that part is busy].
- It waits for a 20 MHz frame as well [likely]. That costs some time beside a busy neighbour and harms nobody.
- Waiting is not a failed attempt, so the rate control does not see it. If throughput at 80 MHz is poor while the error rate is low, this is the reason. The remedy is a narrower channel, chosen by the user or the access point, not by the driver.
- Keep HOSTF1 bit 0 clear and offset 0x0C at 3 in the first version. Sending 40 or 20 MHz instead is an optimization for later.

### 3.5 Differences from the b43 header
b43 (up to the 598 format) has one main and one fallback rate, a 32-bit MAC control, a copy of the frame control and receiver
address, host-built RTS frame and PLCPs, and durations. None of those exist here. The IV is no longer copied into the header except for TKIP.
The key slot and cipher moved from MAC control to 0x64/0x65. PHY control 0 has b43's type and antenna bits in the same places, without the
power field, which moved to PHY control 1.

### 3.6 Worked example: all 128 bytes for one frame
Meant as a test vector. The frame: a broadcast probe request, legacy OFDM 6 Mbit/s, 20 MHz on channel 36 (5180 MHz), chain 0, fixed rate, no ACK, sequence number by the hardware, not encrypted, station not
associated, FIFO 3, first frame after the driver start. The values were worked out by hand from the header construction of both drivers; they have **not** been compared with a header captured from a driver.

Choices made for the example, to be replaced by the real ones: an 802.11 frame of 36 bytes without FCS (24 header, empty SSID element, 8 supported rates), a frame counter of 0, and a power offset of 0.

```
buffer 0x00:  02 00 00 00                                       prefix
buffer 0x04:  00 00 00 48 02 00 24 D0 18 00 28 00 03 00 00 00   header 0x00
buffer 0x14:  00 00 00 00 45 00 00 00 00 00 0B 05 00 00 00 00   header 0x10
buffer 0x24:  03 00 0C 00 20 00 00 00 00 00 00 00 00 00 00 00   header 0x20
buffer 0x34:  00 x 76                                           header 0x30 to 0x7B
buffer 0x80:  the 802.11 frame, 36 bytes
```

| Header | Bytes | Field | Why | Certainty |
|---|---|---|---|---|
| prefix | 02 00 00 00 | 3.1 | 4-byte form; epoch bits 0, nothing was aggregated before | value [both]; meaning of bit 1 [unknown] |
| 0x00 | 00 00 | IV length | not encrypted | [both] |
| 0x02 | 00 48 | MAC control low 0x4800 | 0x0800 sequence number by the hardware, 0x4000 first fragment. 0x0080 clear: group address, no ACK | [both] |
| 0x04 | 02 00 | MAC control high 0x0002 | fixed rate; 0x0004 only for VHT, see 3.3 | [both] |
| 0x06 | 24 D0 | channel specification 0xD024 | 5 GHz 0xC000, 20 MHz 0x1000, channel 36 | [both]. Must be equal to SHM 0xA0, otherwise suppress code 4 [microcode] |
| 0x08 | 18 | offset of the IV | 24 bytes of 802.11 header, also without an IV | [both] |
| 0x09 | 00 | never written | | value [both], meaning [unknown] |
| 0x0A | 28 00 | MPDU length 40 | 36 + 4 (FCS) | [both]; **depends on the frame** |
| 0x0C | 03 00 | frame ID | FIFO 3 in bits 0-2, fragment 0, counter 0 | format [both]; FIFO 3 because management frames get priority 7, read in one driver, [likely] for the other; **counter is a choice** |
| 0x0E | 00 00 | sequence control field of the frame | 0; the microcode replaces it here and in the frame | [both], [microcode] |
| 0x10 | 00 00 | expiry time | not used, low bit 0x1000 is clear | [both] |
| 0x12 | 00 00 | status | | [both] |
| 0x14 | 45 00 | block 0: PHY control 0 | 1 = OFDM, bit 2, bit 6 = chain 0, 20 MHz | [both]; the chain mask is the choice of this example |
| 0x16 | 00 00 | PHY control 1 | position 0 for 20 MHz; bits 3-8 = power offset | layout [both]; **the offset is a placeholder**: take field * 8 from `40-txpower-cal.md` 6.4, for 6 Mbit/s and one chain. 0 means full target power |
| 0x18 | 00 00 | PHY control 2 | OFDM index 0 | [both] |
| 0x1A | 0B 05 00 00 00 00 | PLCP | 0xB (6 Mbit/s) + 40 << 5 = 0x50B | [both]; **depends on the length** |
| 0x20 | 03 00 | no narrower alternative | | value [both], meaning [microcode] |
| 0x22 | 0C 00 | rate | 12 * 500 kbit/s | [both] |
| 0x24 | 20 00 | protection control | bit 5: last valid block; no RTS, no CTS-to-self | [both] |
| 0x26 | 00 00 | beamforming word | | [both] |
| 0x28 to 0x63 | 00 x 60 | blocks 1 to 3 | not used. 6 Mbit/s is already the lowest basic rate, so there is no second block | [both] |
| 0x64 | 00 | cipher 0, BSS index 0 | the index is filled in only when several BSSs are in use | cipher [both], index [likely] |
| 0x65 | 00 | key slot | | [both] |
| 0x66 to 0x6B | 00 x 6 | aggregation parameters | not aggregated | [both] |
| 0x6C to 0x7B | 00 x 16 | TKIP fields and unused bytes | | [both] |

The 802.11 frame used for the length: `40 00 00 00`, receiver `FF FF FF FF FF FF`, transmitter = own address, BSSID `FF FF FF FF FF FF`, sequence control `00 00`, `00 00`, `01 08 8C 12 98 24 B0 48 60 6C`.
The duration field stays 0 for a group address [both].

What the frame needs besides the header: `50-core-bringup.md` 11.8, "First transmission". What the status should look like: 6.2.

### 3.6.1 Worked examples for HT and VHT, one and two streams
Test vectors, calculated from the header construction of both drivers like the one of 3.6, **not captured** from a driver. The two drivers build these fields alike [both].

**The rate block by format.** Common to all rows: MPDU length 1546 (0x060A; only HT has it in the PLCP), offset 0, a frame to an access point (group ID 0), HT in mixed format (bit 4 of PHY control 0 clear), no LDPC, no STBC, no beamforming, the primary channel at position 0 (so PHY control 1 = 0), chain 0 for one stream and both chains for two. MCS in the HT rows is the HT number, 8 to 15 for two streams.

| Format, MHz | Streams | MCS | Guard interval | PHY control 0 | PHY control 2 | PLCP bytes | Rate word |
|---|---|---|---|---|---|---|---|
| HT 20 | 1 | 0 | long | 0x0046 | 0x0000 | 00 0A 06 07 00 00 | 0x000D (13) |
| HT 20 | 1 | 7 | long | 0x0046 | 0x0007 | 07 0A 06 07 00 00 | 0x0082 (130) |
| HT 20 | 1 | 7 | short | 0x0046 | 0x0007 | 07 0A 06 87 00 00 | 0x0090 (144) |
| HT 20 | 2 | 15 | long | 0x00C6 | 0x000F | 0F 0A 06 07 00 00 | 0x0104 (260) |
| HT 20 | 2 | 15 | short | 0x00C6 | 0x000F | 0F 0A 06 87 00 00 | 0x0120 (288) |
| HT 40 | 1 | 0 | long | 0x4046 | 0x0000 | 80 0A 06 07 00 00 | 0x001B (27) |
| HT 40 | 1 | 7 | long | 0x4046 | 0x0007 | 87 0A 06 07 00 00 | 0x010E (270) |
| HT 40 | 1 | 7 | short | 0x4046 | 0x0007 | 87 0A 06 87 00 00 | 0x012C (300) |
| HT 40 | 2 | 15 | long | 0x40C6 | 0x000F | 8F 0A 06 07 00 00 | 0x021C (540) |
| HT 40 | 2 | 15 | short | 0x40C6 | 0x000F | 8F 0A 06 87 00 00 | 0x0258 (600) |
| VHT 20 | 1 | 8 | long | 0x0047 | 0x0008 | 04 00 80 80 02 00 | 0x009C (156) |
| VHT 20 | 2 | 8 | long | 0x00C7 | 0x0018 | 04 04 80 80 02 00 | 0x0138 (312) |
| VHT 40 | 1 | 9 | long | 0x4047 | 0x0009 | 05 00 80 90 02 00 | 0x0168 (360) |
| VHT 40 | 1 | 9 | short | 0x4047 | 0x0009 | 05 00 80 91 02 00 | 0x0190 (400) |
| VHT 40 | 2 | 9 | long | 0x40C7 | 0x0019 | 05 04 80 90 02 00 | 0x02D0 (720) |
| VHT 40 | 2 | 9 | short | 0x40C7 | 0x0019 | 05 04 80 91 02 00 | 0x0320 (800) |
| VHT 80 | 1 | 0 | long | 0x8047 | 0x0000 | 06 00 80 00 02 00 | 0x003A (58) |
| VHT 80 | 1 | 7 | long | 0x8047 | 0x0007 | 06 00 80 70 02 00 | 0x0249 (585) |
| VHT 80 | 1 | 7 | short | 0x8047 | 0x0007 | 06 00 80 71 02 00 | 0x028A (650) |
| VHT 80 | 1 | 9 | long | 0x8047 | 0x0009 | 06 00 80 90 02 00 | 0x030C (780) |
| VHT 80 | 1 | 9 | short | 0x8047 | 0x0009 | 06 00 80 91 02 00 | 0x0362 (866) |
| VHT 80 | 2 | 0 | long | 0x80C7 | 0x0010 | 06 04 80 00 02 00 | 0x0075 (117) |
| VHT 80 | 2 | 7 | long | 0x80C7 | 0x0017 | 06 04 80 70 02 00 | 0x0492 (1170) |
| VHT 80 | 2 | 7 | short | 0x80C7 | 0x0017 | 06 04 80 71 02 00 | 0x0514 (1300) |
| VHT 80 | 2 | 9 | long | 0x80C7 | 0x0019 | 06 04 80 90 02 00 | 0x0618 (1560) |
| VHT 80 | 2 | 9 | short | 0x80C7 | 0x0019 | 06 04 80 91 02 00 | 0x06C5 (1733) |

- **Rounding of the rate word** [both]. Exact order with whole numbers: N = (data subcarriers * streams * bits * code numerator) / code denominator, rounded down, with 52, 108 or 234 subcarriers. Long guard interval: kbit/s = N * 250. Short: (N * 2500 + 4) / 9, rounded down. Rate word = kbit/s / 500, rounded down. So 29.25 Mbit/s gives 58.
- Other variants: chain 1 alone = 0x0080 instead of 0x0040 in PHY control 0. LDPC: +0x40 in PLCP byte 3 for HT, +0x04 in byte 3 for VHT; PHY control 0 to 2 do not change. A power offset field n: PHY control 1 + 8 * n. A VHT frame that does not go to an access point has group ID 63: 0x3F0 is added to SIG-A1, so the first two bytes of `06 00 80` become `F6 03`, and those of `06 04 80` become `F6 07`.
- MCS 9 at 20 MHz does not exist for one or two streams [IEEE 802.11]; the formula would give a number, so the driver must refuse it itself.

**Position of the primary channel.** PHY control 1 bits 0-2 for a frame of the given width in an 80 MHz channel at 5210 MHz:

| Primary channel | Header 0x06 | 20 MHz frame | 40 MHz frame | 80 MHz frame |
|---|---|---|---|---|
| 36 | 0xE02A | 0 | 0 | 0 |
| 40 | 0xE12A | 1 | 0 | 0 |
| 44 | 0xE22A | 2 | 1 | 0 |
| 48 | 0xE32A | 3 | 1 | 0 |

In a 40 MHz channel, centre 38: 0xD826 with the primary on 36 and 0xD926 on 40; a 20 MHz frame has position 0 or 1, a 40 MHz frame always 0.

**A whole header**: the first QoS data frame of an aggregation session, 80 MHz, four rate blocks. Conditions, all of them choices of the example:
- channel 36 in the 80 MHz block at 5210 MHz, to the access point, best effort (FIFO 1), sequence number 1 from the host, frame counter 0;
- CCMP with key slot 4: 26 bytes of 802.11 header, 8 IV, 1500 body, 8 ICV, 4 FCS = 1546;
- the access point receives two streams, window 64, VHT length exponent 7, spacing code 5 or less;
- rates: MCS 7 and MCS 4 with two streams, then MCS 4 and MCS 0 with one; long guard interval. Offset field 6 for two streams and 0 for one, as in the example of 3.4.2.

```
buffer 0x00:  02 00 02 00 08 00 C0 40 00 00 2A E0 1A 00 0A 06
buffer 0x10:  01 00 10 00 00 00 00 00 C7 80 30 00 17 00 06 04
buffer 0x20:  80 70 02 00 03 00 92 04 00 00 00 00 C7 80 30 00
buffer 0x30:  14 00 06 04 80 40 02 00 03 00 BE 02 00 00 00 00
buffer 0x40:  47 80 00 00 04 00 06 00 80 40 02 00 03 00 5F 01
buffer 0x50:  00 00 00 00 47 80 00 00 00 00 06 00 80 00 02 00
buffer 0x60:  03 00 3A 00 20 00 00 00 50 04 30 30 25 15 3F 14
buffer 0x70:  00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
buffer 0x80:  the 802.11 frame, starting with 88 41
```
Offsets are those of the buffer, with the 4-byte prefix in front; header offset = buffer offset - 4.

| Header | Value | Why | Certainty |
|---|---|---|---|
| prefix | 02 00 **02** 00 | the epoch is flipped, because the frame before it was not aggregated (4.1) | [both] |
| 0x00 | 8 | length of the IV | [both] |
| 0x02 | 0x40C0 | first fragment, ACK expected, may be aggregated. 0x0800 is clear, the number comes from the host | [both] |
| 0x04 | 0 | not fixed rate; not 0x0004, because the frame is aggregated | [both] |
| 0x06 | 0xE02A | 5 GHz, 80 MHz, position 0, centre 42. Equal to SHM 0xA0 | [both] |
| 0x08 | 26 | offset of the IV | [both] |
| 0x0A | 1546 | MPDU length | [both]; depends on the frame |
| 0x0C | 0x0001 | FIFO 1, counter 0 | format [both], counter is a choice |
| 0x0E | 0x0010 | sequence number 1, fragment 0 | [both] |
| 0x14, 0x28 | 0x80C7, 0x0030, 0x0017 and 0x0014 | VHT 80 MHz, both chains; field 6; MCS 7 and 4 with two streams | layout [both], the offset is an example |
| 0x3C, 0x50 | 0x8047, 0x0000, 0x0004 and 0x0000 | one stream, chain 0, offset 0 | the same |
| 0x60 | 0x0020 | protection word of the last block: last valid block. The other three have 0 | [both] |
| 0x64, 0x65 | 0x50, 0x04 | CCMP (5), BSS index 0; key slot 4 | [both] |
| 0x66, 0x67 | 48, 48 | MPDUs per aggregate for a peer with two streams (4.1) | [both] |
| 0x68 | 0x1525 | 0x1520 us, spacing code 5 | [both] |
| 0x6A, 0x6B | 63, 20 | window - 1; 13 + 7 | [both] |

**The same frame sent alone** (no session): prefix byte 2 as for the frame before it, control low 0x4080, control high 0x0004, and 0x66 to 0x6B all 0. With only one block and fixed rate: control high 0x0006, and 0x0020 in the protection word of block 0.
**With HT**: control high 0 in every case, and for an aggregate 0x6B = 13 + the exponent of the peer (4.1).

### 3.7 Fields of the frame that the hardware changes
[microcode]

| Field | What happens |
|---|---|
| duration | **Calculated by the microcode** for frames with an individual receiver address: SIFS + response at the rate of the basic-rate map. The value from the host is used only for group addresses (write 0), for fragments with More Fragments set (the host must calculate them), and for PS-Poll (the association ID) |
| sequence control | with control-low bit 0x0800 the number (bits 15:4) is replaced: by a new one if 0x4000 is set as well, by the last one given out if not (3.3, Fragments). Retries keep their number. Without 0x0800 the value of the frame is sent |
| retry | set for every repetition |
| power management | always overwritten, `50-core-bringup.md` 11.10 |
| IV, packet number | not touched, 8.5 |

## 4. Aggregation

### 4.1 Transmit A-MPDU: built by hardware
The host queues single MPDUs, each with its own header and prefix, to the AC FIFO. Hardware builds the aggregate: it
fetches consecutive MPDUs, inserts delimiters and padding, retries and collects the block ack. The host never writes delimiters.

Two neighbouring MPDUs may share an aggregate only if control-low bit 0x0040 is set in both and their epoch bits
(prefix byte 2 bit 1, with bit 0 as extension) are equal. The host must flip the epoch when any of these changes from one queued
MPDU to the next:
- receiver or TID;
- in rate block 0: PHY control 0, PHY control 1, or the PLCP rate bytes (bytes 0 and 3 for HT, bytes 0-4 for VHT). Blocks 1-3 and
  PHY control 2 are not compared;
- the sequence number is not the previous one + 1;
- the previous frame was not aggregated;
- this frame or the previous one is a rate-probe frame (frame ID bit 15), or has control-low bit 0x0002.

Extra flips only shorten aggregates, missing ones mix incompatible MPDUs. Legacy-rate frames are never aggregated.

| Field | Aggregated MPDU | Any other frame |
|---|---|---|
| control low 0x0040 | 1 | 0 |
| control high 0x0004 | 0 | 1 if the rate is VHT, otherwise 0 (3.3) |
| 0x66-0x6B | see below | 0 |

| Parameter | Reference value |
|---|---|
| max MPDUs per aggregate (0x66/0x67) | 32 if the peer receives 1 stream, 48 for 2, 64 for 3; at most 16 for some peers with fewer than 3 streams [condition unknown]. Not derived from the peer's max A-MPDU length |
| max duration (0x68) | 0x1528 us, written as 0x1520; 0x9C0 only on 2.4 GHz with certain antenna-switch boards, or for peers with a special mark [unknown]. Use 0x1520 |
| spacing (0x68 bits 0-3) | the larger of 5 (4 us) and the peer's advertised code |
| block-ack window (0x6A) | negotiated window - 1; 64 offered |
| max length (0x6B) | n = 13 + length exponent of the peer: the limit is 2^n - 1 bytes. The reference fills it for VHT peers only and gives HT peers 0 |

**What limits an aggregate** [microcode]. The microcode gives the hardware these limits for every aggregate, from the header of its first MPDU:
- number of MPDUs: 0x66 with rate block 0, 0x67 with any later block;
- bytes: the smaller of duration (0x68, in units of 16 us) * rate (block offset 0x0E, 500 kbit/s units) and 2^n - 1 with n = 0x6B. If 0x6B is 0 only the first counts. For HT never more than 65535, for VHT never more than 1048575;
- span of sequence numbers: 0x6A + 1;
- distance between MPDU starts: the spacing code c of 0x68 becomes (rate >> (7 - c)) bytes, rounded up to 4. The hardware fills with empty delimiters. Code 0: none;
- what is in the FIFO at that moment.

The length rule does not look at the frame format. So **write 0x6B = 13 + exponent for HT peers too** (13 to 16) [our advice; the reference leaves their limit unenforced]. Then 0x66/0x67 need no correction for small peers.
The rate in block offset 0x0E must be right, because the length limit is calculated from it.

**Retries** are done by the MAC inside the aggregation engine; the header has no retry field. Limits are in SHM 0x300 + 2 * FIFO, initial value 0x2637 [microcode]:

Both drivers leave this value in all four words (`50-core-bringup.md` 7.3).

| Bits | Value | Meaning |
|---|---|---|
| 0-3 | 7 | transmissions, short limit |
| 4-7 | 3 | transmissions before the next rate block, short |
| 8-11 | 6 | transmissions, long limit |
| 12-15 | 2 | transmissions before the next rate block, long |

- After a block ACK that does not contain the first MPDU of the aggregate: the long limit applies (6 transmissions).
- After no block ACK at all: the short limit (7), or the long one if control-low bit 0x0100 is set.
- Missing CTS answers are counted separately, against the short limit. For an aggregate this limit does not end the attempt: it counts as one failed transmission of the data, the next rate block is used, and the CTS count starts again.
- At the limit the MPDU is reported as not acknowledged, together with those in front of it.
- **After a missing block ACK the host does nothing.** The MAC repeats the MPDUs as data, with RTS in front if block 0 asks for it; it never sends a BlockAckReq by itself [microcode]. The host sees only the final record.

This needs HOSTF1 bit 8 (`50-core-bringup.md` 9.3). Without it the limits come from SCR 6, SCR 7, SHM 0x44 and SHM 0x46, which the core init sets to the same 7, 6, 3 and 2 (`50-core-bringup.md` 8.1 step 14). If that step is left out, the initial value 100 of the last two means that the rate never falls back.

**Window.** MPDUs leave the FIFO only from its head, in order. The head is the first MPDU that is not acknowledged, and an aggregate never reaches further than the window counted from there. So the window moves when a status record releases the head, and the host has nothing to do for it [microcode; the comparison itself is hardware].

Division of work on this core:
1. The host assigns consecutive sequence numbers per TID for aggregated traffic, and queues in that order.
2. The MAC keeps the transmissions inside the block-ack window, using header byte 0x6A. The host does **not** hold frames back at
   window start + window size. Policy limit of MPDUs queued to hardware and not yet reported: 256 for TID 0, 32 for each other TID.
3. An MPDU reported in TX status is final. Bitmap bit 0 means it was given up after all retries: free it, do not queue it again. Only
   suppressed MPDUs (6.3) may be queued again.
4. After a lost MPDU with sequence number s the receiver must be moved past it: send a BlockAckReq with starting sequence s + 1. The reference
   does so when (last queued sequence - s) mod 4096 < window size, or when s is at least two windows ahead of the last acknowledged one.
   It keeps one BlockAckReq outstanding per TID. Otherwise later MPDUs have already moved the window.
5. A gap in the sequence numbers at queueing time (frames dropped in the host) also needs a BlockAckReq for the new sequence number.
6. When a session becomes operational (ADDBA response accepted) the reference first sends a BlockAckReq with the starting sequence number. Not needed with the start rule below [derived].

No register or SHM write opens a TX block-ack session: the header fields are sufficient [both]. HOSTF3 bit 6 belongs to another way of aggregation (by the microcode): keep it 0.

**With mac80211** [our advice; the behaviour of the kernel is from Linux 7.2.11, mac80211]. Set `IEEE80211_HW_AMPDU_AGGREGATION`, leave `TX_AMPDU_SETUP_IN_HW` clear, `max_tx_aggregation_subframes` = 64:

| Event | Driver |
|---|---|
| `IEEE80211_AMPDU_TX_START` | no frame of this station and TID outstanding in the ring: return `IEEE80211_AMPDU_TX_START_IMMEDIATE`. Otherwise return `IEEE80211_AMPDU_TX_START_DELAY_ADDBA`, and call `ieee80211_start_tx_ba_cb_irqsafe` when the last one has been reported |
| `TX_OPERATIONAL` | keep min(`buf_size`, 64) - 1 for 0x6A. From now on set 0x0040 in frames with `IEEE80211_TX_CTL_AMPDU` |
| `TX_STOP_CONT` | return 0. Frames already queued go out as they are. Call `ieee80211_stop_tx_ba_cb_irqsafe` when the last of them has been reported, at once if there is none. **Without this call the TID stays stopped for ever.** It can come before `TX_OPERATIONAL` |
| `TX_STOP_FLUSH`, `TX_STOP_FLUSH_CONT` | the station goes away. Return 0, no callback; its frames are freed as their records come, or by the flush (2.4) |
| status, bitmap bit 1 | `IEEE80211_TX_STAT_ACK`; lengths and counts as in 6.4 |
| status, bitmap bit 0 | the same without ACK. In addition `IEEE80211_TX_STAT_AMPDU_NO_BACK` for the **last** lost MPDU of the record: mac80211 then sends one BlockAckReq with the next sequence number (rule 4) |
| gap in the sequence numbers (rule 5) | `ieee80211_send_bar`; its last parameter is the sequence number shifted left by 4 |
| restart of the card | free all frames. mac80211 stops all sessions afterwards with `TX_STOP_CONT`, so the callback comes at once; new sessions start by themselves |
| `RX_START`, `RX_STOP` | return 0. mac80211 reorders |

- **Why the start may have to wait:** mac80211 stops the queue of the TID and takes the next number as the start of the session. It does not know of frames that are still in the ring. The ADDBA goes through another FIFO and can overtake them, and the peer then drops them as older than the window.
- mac80211 starts sessions by itself once a peer with HT or VHT gets QoS data, not for voice. It always offers a window of 64, waits one second for the answer, and tries again later if there is none. A negative return only means: no session, frames go on one by one.
- mac80211 assigns the sequence numbers of QoS data, so control-low bit 0x0800 stays 0 for them. Frames of one TID must reach the FIFO in the order of their numbers; a frame dropped after it got its number is a gap (rule 5).
- A BlockAckReq is an ordinary control frame in the FIFO of its TID: fixed rate, one basic-rate block, 0x0080 set (an answer is expected), 0x0800 and 0x0040 clear. It changes the epoch. Report its result truthfully and **do not repeat it in the driver**: after a failure mac80211 remembers it and sends it again after the next acknowledged frame of the TID. (The reference tries about 50 times by itself.)
- Suppressed MPDUs (6.3) must go before newer frames of the TID if they are queued again. Simpler, and the rule here: report them as lost, with `IEEE80211_TX_STAT_AMPDU_NO_BACK` for the last one. Do not use `IEEE80211_TX_STAT_TX_FILTERED` for them: mac80211 frees aggregated frames reported that way, and the gap stays.
- Use the hardware for one TID per FIFO run: frames of several TIDs or peers may share a FIFO, each change only starts a new aggregate.

**FIFO and ring size at 80 MHz with two streams** (866.7 Mbit/s):
- The pool of 2.2 has no fixed part per FIFO. Each FIFO may take everything except the 42 blocks of the templates. When the pool is full the DMA engine waits; nothing is lost and the host need not count bytes [likely].
- An aggregate can only hold what is already in the FIFO. 48 MPDUs of 1540 bytes need about 150 blocks of 512 bytes. Print the total of 2.2 once: if it is smaller, aggregates are shorter, and nothing else happens.
- 5408 us (0x1520) at this rate are about 586 kB, so with normal frames the number of MPDUs is the limit, not the time.
- Ring: 512 descriptors, two per MPDU, hold 256 MPDUs, or about 3.6 ms of 1500-byte frames at full rate. That is why the reference allows 256 outstanding MPDUs for TID 0. Do not use less for the best-effort FIFO. Stop the mac80211 queue at the ring limit and wake it at about three quarters.
- The frame ID must be unique among all outstanding MPDUs, 256 or more.
- **Full FIFO or full ring is no error**: the DMA engine waits, and nothing is reported. The only limit the host must keep is the ring.
- At low rates a full ring of 256 frames is a queue of several 100 ms. Set `NL80211_EXT_FEATURE_AQL`: mac80211 then keeps only about 5 to 12 ms of air time per station and access category in the driver [Linux 7.2.11, mac80211] [our advice].

### 4.1.1 Aggregation: tests on the card
Requires: single data frames to our own access point work and are acknowledged, with the power setting of that test. Nothing is changed in the power here.
Limits for all tests: 60 s of traffic each, rates up to MCS 7 with one stream unless stated, temperature limit active.

**Stop** (no more frames, MAC suspended) when: a record has 0 or more than 64 MPDUs, or its frame ID is not the head of the ring; frames are outstanding and no record comes for 2 s; SHM 0xFC or 0xFE rises; a FIFO or DMA error interrupt comes; the chip is hot; more than 50 % of the MPDUs of a test are lost.
Before and after each test read SHM 0x54 (aggregates), 0xE0 (other frames), 0xFC, 0xFE.

| No. | Test | Expected | Shows |
|---|---|---|---|
| 1 | 0x66 and 0x67 = 2, 200 frames of 1500 bytes | records of 1 or 2 MPDUs, bitmap complete, 0x54 rises by 100 or a little more | header, epoch, records |
| 2 | 0x66 and 0x67 = 8, then the values of the table; 2000 frames each | histogram of the MPDUs per record has its maximum near the limit; the sum of acknowledged MPDUs is the number of frames sent | limits, bitmap above 32 |
| 3 | HT, 0x6B = 13 for a peer that takes more, 500 frames | (rise of 0x54) about 500 / 5 or more, because 8191 bytes hold 5 frames | 0x6B acts for HT; settles the open point |
| 4 | one rate too high for the link, 500 frames, no lower blocks | records with holes; after each a BlockAckReq from mac80211; the traffic goes on without a pause of 100 ms or more at the receiver | rule 4, missing block ACK |
| 5 | 20 times stop and start of the session under load, by `agg_status` in the debugfs directory of the station | every stop is followed by a new session, the TID never hangs | both callbacks |
| 6 | more UDP than the link carries, 30 s | queue stops and wakes, no frame is lost in the host ring | full FIFO and ring |
| 7 | in all tests: sum of the sent counts of the blocks against the MPDUs sent, the counts of 6.4 | equal within 1 % over 2000 frames, if no count reached 255 | the open point of 6.4 |

### 4.2 Receive A-MPDU
De-aggregation and the block-ack response are done by hardware and microcode. Reordering and session state are host tasks.
Nothing is written to the device per session: accepting an ADDBA request is pure host work.

There **is** a global set-up, written after every core init when HT is enabled. Without it long aggregates may be cut off [likely]:

| SHM | 64 KB receive A-MPDUs advertised (reference default) | smaller limit advertised |
|---|---|---|
| 0x00BA | 0xFFFF | 0x8000 |
| 0x003C | 4 | 3 |

0xBA is the longest receive aggregate, 0x3C a microcode watchdog that must allow for it [meaning from mainline brcmsmac, whose values for
0x3C differ]. Advertised by the reference: HT length exponent 3, VHT exponent 7, minimum spacing code 5 (4 us), window 64.

Each MPDU arrives in its own buffer with its own header; see 7.4 for how to recognise the members.

**Advertised receive capabilities** (defaults, confirmed in both reference drivers):

| Capability | HT | VHT |
|---|---|---|
| LDPC reception | yes | yes |
| STBC reception | **no** | **no** |
| short guard interval | 20 and 40 MHz | 80 MHz |
| longest A-MSDU / MPDU | 7935 bytes | 11454 bytes |
| widths | 20, 40 MHz; DSSS/CCK in 40 MHz | 80 MHz; no 160 MHz |
| MCS | 0 to 7 per stream | 0 to 9 for every stream, without regard to a calibration |
| beamforming | see below | **both roles for a single user**, on a chip with two or more chains |
| other | SM power save off, greenfield | A-MPDU exponent 7 |

- HT capability word 0x181E, plus bit 0 (LDPC) and bits 5 and 6 (short guard interval). VHT capability word 0x32 plus the exponent in bits 25:23.
  On this core revision both drivers add the beamforming fields: bits 11 and 12 (beamformer and beamformee for a single user), 2 in bits 15:13, number of chains - 1 in bits 18:16, 3 in bits 27:26 [both]. An earlier version did not mention this.
- **Leave beamforming out** [our advice]: keep bits 11 to 18, 26 and 27 at 0. As a beamformee the microcode must answer sounding frames, which needs a set-up of its own in SHM that is not described here. Without the announcement no access point sends steered frames to us; the loss is some dB of range, no function.
- What to announce for rates and streams in our driver, step by step: `40-txpower-cal.md` 11.2.
- LDPC: PHY 0x1B0 bit 6 switches LDPC reception [both]. Both drivers have code that changes the bit when the LDPC setting changes, but they start from the assumption that it is already 1, and
  LDPC is on by default. So with default settings **neither driver ever writes it**, not per band, not per width and not after a PHY reset [both]. They rely on the reset value 1. That
  this is the reset value is [likely]: reception of LDPC frames, which both drivers advertise, depends on it, and for other PHY revisions both write a full value with bit 6 set. Not yet read on the card.
  No other register, table, host flag or SHM word for LDPC reception was found in the drivers [both], and the microcode does not look at the LDPC bit of a received frame [microcode].
  What to do: read PHY 0x1B0 after the PHY init; expected bit 15 = 1, bit 6 = 1, bit 5 = 0. Setting bit 6 after every PHY reset is harmless and makes the driver independent of the reset value.
- STBC stays off. That the reference does not advertise it is certain, the reason is [unknown].
- The advertised length does not change the buffer handling: each subframe arrives in its own buffer (7.6), and that must work with any value. A smaller value, for
  example 3895 bytes for VHT, is allowed and only costs throughput. Our advice: keep it until split A-MSDUs have been tested on the hardware.

### 4.3 A-MSDU
Transmit: built entirely by the host as one MPDU, possibly in several DMA fragments. Policy defaults: at most 2 subframes and 3835
bytes (configurable up to 11398), and never more than the peer accepts. A-MSDU inside A-MPDU is allowed on this core if the peer set the
A-MSDU bit in its ADDBA response.
Receive: hardware splits an A-MSDU into one buffer per subframe, see 7.6. Advertised maximum: 7935 bytes (HT), MPDU of 11454 bytes (VHT), see 4.2.

### 4.4 Diagnostic registers
Read by the reference only for debug output [names descriptive]: 0x522 frame count, 0x524 byte count, 0x812/0x814 max length
low/high, 0x816 aggregation parameters, 0x818 min length, 0x820 aggregation state, 0x822/0x824 current length low/high,
0x82C-0x832 block-ack bitmap, 0x838 ready FIFOs.

## 5. PLCP (6 bytes)

### 5.1 CCK
| Byte | Content |
|---|---|
| 0 | rate in 100 kbit/s: 0x0A, 0x14, 0x37, 0x6E |
| 1 | service: 0x04, plus 0x80 (length extension) for 11 Mbit/s when ceil(8L/11)*11 - 8L >= 8 |
| 2-3 | duration in us: 8L (1M), 4L (2M), ceil(16L/11) (5.5M), ceil(8L/11) (11M) |
| 4-5 | 0 |

L = length including FCS.

### 5.2 OFDM
24-bit value: SIGNAL rate nibble in bits 0-3, length (12 bits) in bits 5-16. Other bytes 0. Parity is left to hardware.

### 5.3 HT
| Byte | Content |
|---|---|
| 0 | MCS in bits 0-6; bit 7 = 40 MHz (also set for MCS 32) |
| 1-2 | length |
| 3 | 0x07, + 0x10 STBC, + 0x40 LDPC, + 0x80 short guard interval. On receive bit 3 = aggregation |
| 4-5 | 0 |

### 5.4 VHT
Bytes 0-2 hold VHT-SIG-A1, bytes 3-5 VHT-SIG-A2 (24 bits each):

| SIG-A1 bits | Content |
|---|---|
| 0-1 | bandwidth 0 = 20, 1 = 40, 2 = 80, 3 = 160 MHz |
| 2 | 1 (reserved) |
| 3 | STBC |
| 4-9 | group ID: 0 for frames sent to an AP (To-DS set, From-DS clear), otherwise 63 |
| 10-12 | space-time streams - 1 (streams are doubled when STBC is set) |
| 13-21 | partial AID, written 0 |
| 23 | 1 (reserved) |

| SIG-A2 bits | Content |
|---|---|
| 0 | short guard interval |
| 1 | SGI length disambiguation, written 0 |
| 2 | LDPC |
| 3 | LDPC extra symbol, written 0 |
| 4-7 | MCS |
| 8 | beamformed |
| 9 | 1 (reserved) |
| 10 and up | 0 (CRC and tail are left to hardware) |

The PLCP has no length; hardware takes it from the header's MPDU length. If a frame is beamformed, STBC is dropped and the
stream count rewritten accordingly.

**The fields that are written 0** [both]:
- **Bits 1 and 3 of SIG-A2** depend on the number of symbols of the whole transmission: bit 1 must be 1 with a short guard interval if that number ends in 9, bit 3 if LDPC needs one more symbol [IEEE 802.11]. The host cannot know them, because the length of an aggregate is decided later. Both drivers use the short guard interval and LDPC with these bits at 0, so the **hardware sets them**, like the CRC and the length in SIG-B [likely].
  Check when VHT first works: aggregates of one MPDU at MCS 4 with a short guard interval and lengths from 100 to 1500 bytes in steps of 50. If about one length in ten always fails, and all lengths work without the short guard interval, the bit is not set. Then do not use the short guard interval. The same with LDPC instead.
- **Partial AID**: IEEE 802.11 wants bits 39 to 47 of the BSSID in a frame to an access point. Both drivers write 0 and work with that, for every receiver. Nothing in the microcode fills it in [no place found]. A receiver uses the field only to sleep through frames for others, which an access point does not do. So write 0. The group ID must be right: 0 to the access point.

**LDPC on transmit** is only the PLCP bit (HT byte 3 bit 6, VHT SIG-A2 bit 2) [both]. No register, no PHY control bit. Both drivers set it for every HT and VHT rate if the peer announces LDPC reception, and never for legacy rates.
With mac80211: set the bit if `info->flags` has `IEEE80211_TX_CTL_LDPC`, which the rate control sets when the peer can receive it [mac80211]. Together with STBC the VHT transmission needs no change, because we do not use STBC.
First traffic without LDPC and with the long guard interval, then each of them alone [our advice]. So a fault in one of them is not mistaken for another one.

**MCS 9 at 20 MHz** [both]: not for one or two streams. At 40 and 80 MHz all of MCS 0 to 9 are valid for one and two streams. (A private extension allows it at 20 MHz between devices of the same manufacturer; do not use it.)
The rate control of mac80211 leaves this rate out by itself [mac80211], but a fixed rate from the user may still ask for it. The driver then takes MCS 8 instead. The same check belongs to a 20 MHz rate inside a wider channel: the width of the **frame** counts.

## 6. Transmit status

### 6.1 Reading
Triggered by MAC interrupt reason bit 29. One record = two consecutive reads of the four registers 0x170, 0x174, 0x178, 0x17C,
always in that order:
1. Read 0x170. Bit 0 clear: queue empty. Value 0xFFFFFFFF: the device is gone.
2. Read 0x174, 0x178, 0x17C. These are words 1-4.
3. Read all four again: words 5-8. Word 5 must have bit 0 set as well and not be 0xFFFFFFFF, otherwise stop.
4. Repeat; the reference handles at most 8 records per pass and then reschedules.

b43 reads only 0x170 and 0x174 (two words) for older cores.

### 6.2 Record
| Word | Bits | Meaning |
|---|---|---|
| 1 | 0 | valid |
| 1 | 2 | intermediate status: the frame is not finished, another record follows |
| 1 | 3 | HPS was set when the frame was sent the last time, so a data frame went out with the power management bit set (our own, `50-core-bringup.md` 11.10). Management frames other than action frames go out with 0 even if this bit is 1 [microcode]. Not a statement about the peer |
| 1 | 4-7 | suppress code, 6.3 |
| 1 | 8-14 | number of MPDUs consumed by this record. 0 is invalid: ignore the record |
| 1 | 15 | acknowledged. Use it only for frames without control-low 0x0040. For an MPDU of an aggregate it only says that a block ACK came; take the bitmap, also if bits 8-14 = 1 [both] |
| 1 | 16-31 | frame ID of the **first** MPDU |
| 2 | 0-15 | sequence |
| 2 | 16-23 | PHY TX error, 0 = none |
| 3, 4 | | transmission counts, below |
| 5 | 0 | valid |
| 5 | 2-3 | beamforming related, ignore |
| 5 | 16-23 | RTS sent |
| 5 | 24-31 | CTS received |
| 6, 7 | | 64-bit acknowledgment bitmap, word 6 = bits 0-31 |
| 8 | 0-15 | only added to a per-queue statistic, once per record; possibly air time [unknown]. Ignore it |

Counts when the frame had the fixed-rate bit: word 3 bits 0-15 = transmissions, 16-31 = acknowledged.
Counts for auto rate, one byte each from the lowest byte up: word 3 = block 0 sent, block 0 acknowledged, block 1 sent, block 1
acknowledged; word 4 = the same for blocks 2 and 3.

Bitmap: bit i belongs to the i-th MPDU consumed, **in queue order**, not relative to a sequence number. The record releases exactly
that many MPDUs from the head of the FIFO given by frame ID bits 0-2. A record never covers more than 64 MPDUs, because the window is at most 64 [derived].
An aggregate can end in several records: MPDUs are released up to the first one that is still to be repeated. MPDUs behind it stay in the FIFO even if they were acknowledged, and come with a later record [microcode].

**A frame without ACK** (group address) comes back with suppress code 0, one MPDU consumed and bit 15 of word 1 **clear**. That is the normal result and not a failure: the microcode sets bit 15 only when an acknowledgment
arrives [microcode]. The transmission count should be 1 [likely].

### 6.3 Suppress codes
0 none, 1 power-save filter, 2 flush, 3 previous fragment failed, 4 channel mismatch, 5 lifetime expired, 6 underflow, 7 not
acknowledged [names from mainline; the reference's handling is consistent for 2, 3, 4 and 5]. Suppressed MPDUs were not sent.
Code 2 is not expected at all: the only place that writes it is skipped while the MAC is suspended, and flushed frames get no record (2.4) [microcode]. If it comes, treat the frame as not sent. Code 1 frames are queued again by the reference once the peer is awake, code 7 only in some power-save
cases; frames with the other codes are freed.

Code 1 and group-addressed frames [microcode]: the microcode suppresses a frame with a group address while the table of sleeping stations reports an entry (M 0x7EE bit 1), except in the time after a DTIM beacon or with control-low bit 0x0200.
It adds stations to that table only if MACCTL bit 30 (DISCPMQ) is clear. Both drivers set bit 30 in the core init (`50-core-bringup.md` 8.1 step 9), so a station should never see the code for a broadcast frame [likely]. If it comes, check this bit first.
Code 4 comes when header offset 0x06 differs from SHM 0xA0. Suppressed frames (and flushed ones, which get no record) do not count in SHM 0xE0 (`50-core-bringup.md` 11.8).

### 6.4 Rate selection with minstrel
**Nothing else is needed**: the microcode has no rate selection of its own, no per-station table and no register or SHM entry for a peer. It walks through the rate blocks of the header and reports counts [microcode]. The reference selects rates in the host in the same way [both].

**Walk through the blocks** (HOSTF1 bit 8 set, SHM 0x300 + 2 * FIFO = 0x2637) [microcode]:

| Transmission | Block, short limits | Block, long limits (control-low 0x0100) |
|---|---|---|
| 1, 2 | 0 | 0 |
| 3 | 0 | 1 |
| 4 | 1 | 2 |
| 5 | 2 | 3 |
| 6 | 3 | 3, last |
| 7 | 3, last | - |

- It stops at the block with protection-control bit 5 and uses that one for the rest. The number of tries per block **cannot be given per frame**, only per FIFO with the four limits.
- Failed RTS frames (3 with the short limits) move from block 0 to block 1, not further.
- Aggregates answered by a block ACK without the first MPDU: blocks as in the column "short", but the end is after transmission 6.
- With the fixed-rate bit it stays at block 0.
- An aggregate that contains an MPDU which has already used up block 0, behind its first MPDU, starts with block 1. All blocks should therefore be fit for aggregation: HT/VHT rates, or accept that a legacy block sends the MPDUs one by one.

**Driver settings** [our advice]: `max_rates` = 4, `max_rate_tries` = 3. Take the rates per frame (`ieee80211_get_tx_rates`), ignore the wanted tries, set the last-block bit in the last valid one, and leave the fixed-rate bit clear for data.
A change of block 0 starts a new aggregate (4.1), so do not change rates more often than mac80211 does. A rate-probe frame should be sent alone: without 0x0040, with a new epoch.
For each block also: PLCP, PHY control, rate word 0x0E, protection, power offset (`40-txpower-cal.md` 6.4).

**Report to mac80211:**

| Case | Fill in |
|---|---|
| single frame | `rates[i].count` = sent count of block i; `rates[i].idx` = -1 after the last block that was used; ACK flag from word 1 bit 15 |
| aggregate, first frame of the record | `IEEE80211_TX_STAT_AMPDU`; `ampdu_len` = n = MPDUs consumed; `ampdu_ack_len` = bits set in the bitmap; `rates[i].count` = sent count of block i / n, rounded up |
| aggregate, other frames of the record | ACK flag from the bitmap. Keep `IEEE80211_TX_CTL_AMPDU`, without `TX_STAT_AMPDU`: minstrel then ignores them |
| MPDU with 0x0040 that came back alone (n = 1) | like an aggregate with `ampdu_len` = 1, `ampdu_ack_len` from bitmap bit 0 |
| suppressed frame | no rates; `idx` = -1 in the first entry |

- The counts of an aggregate are numbers of MPDUs, collected in the header of the MPDU at the head of the FIFO over all its tries. They can contain MPDUs that are released only by the next record. So they need not agree with the bitmap of the same record; the sums over many records do [likely]. Each stops at 255.
- minstrel adds `count` * `ampdu_len` attempts to every block in the list, and `ampdu_ack_len` successes to the **last** one only [Linux 7.2.11, mac80211]. So the list must end at the last block that was really used (`idx` = -1 behind it), otherwise the success goes to a rate that was not sent. Set `max_report_rates` = 4, a smaller value cuts the list.
- With a record of fewer MPDUs than the aggregate had, sent / n can be far above the real number of tries. Limit `count` to 7 [our advice].
- Frames without ACK give no information about the rate.
- mac80211 needs `IEEE80211_HW_REPORTS_TX_ACK_STATUS`. `HAS_RATE_CONTROL` must not be set.

## 7. Receive header

### 7.1 Buffer layout
```
[40-byte header][2 pad bytes if RX status 1 bit 2][6-byte PLCP][802.11 frame][4-byte FCS]
```
This is the form of an unsplit frame. For A-MSDUs see 7.6.
With the pad present the 802.11 header is 4-byte aligned.

### 7.2 Header
| Off | Size | Field |
|---|---|---|
| 0x00 | 2 | number of bytes after the 40-byte header |
| 0x02 | 2 | pad |
| 0x04 | 2 | PHY status 0: bits 0-1 type (0 CCK, 1 OFDM, 2 HT, 3 VHT); bit 4 unsupported rate; bit 5 antenna; bit 7 short preamble [likely]; bits 8, 9 PLCP errors |
| 0x06 | 1 | PHY status 1 low byte, not needed |
| 0x07 | 1 | signal quality |
| 0x08 | 1 | PHY status 2 low byte, not needed |
| 0x09 | 1 | signed power chain 0, dBm |
| 0x0A | 1 | signed power chain 1, dBm |
| 0x0B | 1 | signed power chain 2, dBm |
| 0x0C | 2 | PHY status 4 [unknown] |
| 0x0E | 2 | PHY status 5: bits 0-1 frame bandwidth (0 = 20, 1 = 40, 2 = 80, 3 = 160 MHz), valid only for an RTS that announces its width and the CTS that answers it; random in other legacy frames [measured: evenly spread], bit 2 dynamic bandwidth [likely] |
| 0x10 | 2 | RX status 1, 7.3 |
| 0x12 | 2 | RX status 2, 7.3 |
| 0x14 | 2 | low 16 bits of the TSF at reception |
| 0x16 | 2 | channel specification: copy of SHM 0xA0, made by the microcode when the reception starts. The host must write SHM 0xA0 at every channel change; encoding and rule: `50-core-bringup.md` section 9.6 |
| 0x18 | 16 | not needed. The reference overwrites the first 11 bytes with its own results and never reads what hardware put there |

Frames with any of bits 4, 8, 9 (mask 0x0310) in PHY status 0 are dropped.

Power: 0x80 and 0 both mean "no value". Leave such a chain out when the chains are combined. Gain corrections from the PHY/calibration topic are added before use, and the result is limited to
-128..0 dBm. The combined value is the maximum, minimum or mean over the chains, by board setting.

Time stamp: read the 32-bit TSF low register 0x180 once per receive pass and extend the 16-bit value with it. The reference also
subtracts 4 us of PHY delay from the 16-bit value.

### 7.3 Status words
RX status 1:

| Bit | Meaning |
|---|---|
| 0 | FCS error |
| 1 | the MAC answered this frame (ACK, CTS or block ACK), see below |
| 2 | two pad bytes present |
| 3 | decryption attempted |
| 4 | decryption failed (valid with bit 3) |
| 5-10 | key slot (filled in by the microcode; not read by the reference) |
| 13 | power of chain 1 is not valid (chain 0 on some boards): ignore that chain. Cause: the antenna of that chain was in use for Bluetooth [likely] |
| 14, 15 | set by the microcode in special cases (14: beamforming sounding); not needed |

**Bit 1** has the mainline meaning on this core; read from the microcode for core rev 42. The word is cleared for every frame. The bit is set only for a frame with a good FCS
that needs an immediate answer and whose receiver address is in the address match table, and at the moment when the microcode starts that answer. For a member of an A-MPDU the block
ACK follows at the end of the aggregate. So:
- Set = the MAC decided to transmit and started it. No path was found that sets it without an answer. It does not say that the answer was sent to its end.
- Clear is **not** proof of silence: the frame that was answered may have been filtered out and never reach the host, for example an RTS. Use the transmit counters in SHM,
  `50-core-bringup.md` section 11.8.

RX status 2:

| Bit | Meaning |
|---|---|
| 0 | buffer belongs to an A-MSDU split by hardware |
| 1-2 | its position: 1 first, 0 middle, 2 last, 3 complete in one buffer |
| 3 | TKIP MIC checked |
| 4 | TKIP MIC failed (valid with bit 3) |
| 8 | PHY status valid |

**If bit 8 is clear, the power fields are not valid.** In an aggregate only the last MPDU has the bit, because the PHY reports its status at the end of the transmission
[microcode]. The value therefore comes after the frames it belongs to; the reference does not go back and treats the signal of the earlier MPDUs as "no value" [both].
Without bit 8 only bits 0-1 (type) of PHY status 0 are written for the frame, except for CCK. The other PHY status bits and words, 0x04 to 0x0E, can be left over from an earlier frame [microcode; likely].
The reference applies the error test with mask 0x0310 (7.2) to every frame. Our advice: apply it only when bit 8 is set or the type is CCK, otherwise an old error bit can drop a good MPDU.
Bits 3 and 4 are only trusted for unfragmented frames; the MIC of fragmented frames is checked by the host after reassembly.

### 7.4 Members of an aggregate
Judge by the type in PHY status 0 (always valid), PLCP bytes 0-2, the aggregation bit and "PHY status valid" (status 2 bit 8):

| Type | PLCP bytes 0-2 | Other | Meaning |
|---|---|---|---|
| HT | any | PLCP byte 3 bit 3 set | first MPDU of an A-MPDU |
| HT | all zero | | later MPDU, rate as in the first |
| VHT | non-zero | bit 8 clear | first MPDU, more follow |
| VHT | zero | bit 8 clear | middle MPDU |
| VHT | zero | bit 8 set | last MPDU |
| VHT | non-zero | bit 8 set | only MPDU |

Bit 8 set means for HT as well that no further MPDU of this transmission follows [microcode]. The table does not apply to the parts of a split A-MSDU one by one (7.6): only the
first part has a PLCP, and only the last part can have bit 8.

A later MPDU has no rate information of its own, so the driver must keep the rate of the first.

**First MPDU missing.** If the first MPDU has a bad FCS or is dropped by the filter, the microcode goes on with the next one on its own, and the host gets later MPDUs without ever seeing the
rate [microcode]. Nothing in the header says so. What the reference does [both]:
- **Delivery: always, like any other frame.** The MAC has already counted the MPDU in its block ACK, so the sender will not repeat it. Dropping it would lose data.
- Rate, normal reception: zero PLCP bytes are not entered in the rate statistics. Where a rate is needed for such a frame (air time), it uses the last rate received **from the same peer**.
- Rate, monitor mode: one stored value for the whole device, written by every first MPDU and never cleared. With a missing first MPDU it reports the rate of an earlier aggregate, possibly from
  another sender.
- Signal: "no value" unless bit 8 is set. Such frames do not enter the average.

What a driver should do [our advice]:
1. Keep one stored rate with its type and a valid flag for the receive ring. Set it from every first MPDU, **before** a frame is dropped for a bad FCS: the PLCP has its own check and
   is good even when the FCS is not.
2. For an HT or VHT frame with PLCP bytes 0-2 zero use the stored rate if it is valid and has the same type.
3. Clear the valid flag after each frame with bit 8 set, and at every receive reset and channel change. This finds a missing first MPDU, unless the last MPDU of the aggregate
   before it was lost too.
4. If there is no valid rate, still deliver the frame. Report the last rate of that peer, or if there is none the lowest rate of the type (MCS 0, one stream), and keep it out of
   statistics. Never decode the zero bytes as if they were a measured rate.
5. Without bit 8 mark the signal as not available. Do not report 0 dBm.

### 7.5 Rate decoding
| Type | Source |
|---|---|
| CCK | byte 0 = rate in 100 kbit/s |
| OFDM | byte 0 bits 0-2, index 0..7 = 48, 24, 12, 6, 54, 36, 18, 9 Mbit/s |
| HT | byte 0 bits 0-6 MCS, bit 7 40 MHz; byte 3 bits 4-5 STBC, bit 6 LDPC, bit 7 SGI |
| VHT | as 5.4; streams = (SIG-A1 bits 10-12) + 1, halved if STBC |

### 7.6 Split A-MSDU
Recognised by RX status 2 bit 0. Every subframe arrives in its own buffer:

| Position (status 2 bits 1-2) | Buffer content after the 40-byte header and optional pad |
|---|---|
| 1 first, 3 only | 6-byte PLCP, 802.11 header, IV if encrypted, first subframe |
| 0 middle | subframe only: no PLCP, no 802.11 header |
| 2 last | subframe, then ICV if encrypted, then FCS |

- A subframe is destination (6), source (6), length (2, big endian), then `length` bytes. Each except the last is padded to a multiple of 4.
  A buffer whose size is not exactly 14 + length (+ padding) marks the whole A-MSDU as bad.
- The subframe starts at an address that is 2 modulo 4, so the data behind its 14-byte header is 4-byte aligned.
- FCS error and "decryption failed" in status 1 are known only in the **last** part; the earlier parts are delivered before the check [microcode]. If the FCS is bad and bad frames are not kept, the
  last part never comes. So hold all parts until the last one has arrived, and drop them when a new first part arrives instead.
- The 4-byte FCS (and the ICV) is at the end of the **last** buffer only. For position 3 it is in the one buffer.
- Valid orders are 3 alone, or 1, any number of 0, then 2. On any other order drop the collected parts. Smallest sizes: middle 15, last 18 bytes.
- Check the first part for QoS data with the A-MSDU bit and a non-zero, non-group transmitter address.
- No separate enable was found besides SHM 0x0020 (1.6): the driver must expect split frames from the start. Hardware splits what it can
  parse, so an encrypted A-MSDU can only be split after hardware decryption [likely]. The reference drops an A-MSDU that hardware did not
  decrypt. With software encryption only, refuse A-MSDU in ADDBA responses (A-MSDU bit 0) and keep an unsplit path for A-MSDUs that fit one buffer.

### 7.7 Frames of other stations (monitor mode)
**Encrypted A-MSDUs for other stations are lost** [microcode; likely]. With MACCTL bit 24 (PROMISC) the microcode switches on the A-MSDU splitting of 7.6 for every frame with the A-MSDU bit, also
for other receivers. Without the key the subframe header is still ciphertext, so its length field is a random number.
- If this length is above the limit in SHM 0x20 (1920), which happens in about 97 of 100 cases, splitting stops. The frame is then checked and counted like any other, but thrown away before it is
  handed to the host. No error counter shows this loss: SHM 0x104 does not count it.
- Otherwise the host gets a wrong first part, and the rest is lost or cut at wrong places.
- Keeping bad frames (bit 23) does not help. Without bit 24 these frames are not split, but then the filter drops them.
- Neither driver has a remedy in the parts that were read; one of them has a monitor mode that joins split parts again and would lose the same frames.
- Unencrypted A-MSDUs are split correctly. MPDUs without the A-MSDU bit are not affected, whatever their length up to 1920 bytes.
- The loss hits frames with a good and with a bad FCS alike [microcode; likely].
- The data of an access point to a VHT client is often sent as encrypted A-MSDUs. A monitor can then see the block ACKs, and no data.
- Frames for our own station are not concerned: they are decrypted before they are split.

**What this card cannot receive in any case**, as a third party:

| Frame | Why |
|---|---|
| three or more spatial streams | two receive chains |
| VHT MU frames (group ID 1 to 62) | steered so that another receiver gets a mixture of all users. No MU reception was found in either driver, and the microcode does not use the group ID [likely] |
| 160 and 80+80 MHz | hardware is limited to 80 MHz |

Uncertain, but not a sign of a fault:
- **beamformed SU frames** (SIG-A2 bit 8). The training fields are steered too, so they can be decoded, but the streams are separated for the other receiver. With two streams they often fail here in spite of
  a strong signal [likely];
- STBC frames. Neither driver advertises their reception [both];
- **MCS 8 and 9** (256-QAM). They need a much cleaner receiver than MCS 7. Both drivers calibrate the receiver's I/Q mismatch for this (`40-txpower-cal.md` 8.3), with an additional filter at 80 MHz only. That calibration
  keeps the amplifiers off but plays a tone at the output of the chip, so it counts as a transmission (`40-txpower-cal.md` 8.1.1). Without it expect errors at these rates [likely].

**Nothing special for VHT** was found: no host flag, SHM word or PHY register is set for the reception of VHT as such [both]. Width and position of the primary channel come from
the channel change alone (`20-radio-2069.md` 6, `50-core-bringup.md` 9.5 and 9.6). The microcode takes the length of each MPDU from its delimiter and accepts up to 16368 bytes there; the limit
that matters is SHM 0x20 [microcode]. SHM 0xBA and 0x3C must be set for long aggregates (4.2).

**Trap: HE and EHT frames look like damaged legacy frames** of 6 Mbit/s. This PHY does not know these formats. They begin with a legacy header that says 6 Mbit/s, and everything after it is decoded wrongly, so the FCS is bad. An access point that announces HE or EHT sends its data to new clients
in these formats, and then a monitor sees no VHT frame at all. On the card 101 and 132 such frames came in 4.7 s, at 80 and at 20 MHz alike, and no VHT frame [measured]. In the next run 150 of 151 had the remainder 1 of the table below, nearly all with the length 34, so they are HE frames for a single user [measured].
The length in the legacy header (the length in the PLCP bytes of such a frame) helps to sort them (IEEE 802.11):

| Length modulo 3 | Format |
|---|---|
| 1 | HE for a single user, or triggered HE |
| 2 | HE for several users, or HE with extended range |
| 0 | HT, VHT **or EHT** |

- So 1 or 2 in nearly all of them proves HE, but 0 does not prove VHT. A correct VHT or HT header is reported as VHT or HT, so many bad frames of 6 Mbit/s with 0 are probably EHT [likely].
- True legacy frames can have any length. Judge the distribution of many bad frames, not a single one.
- These frames do not count as errors of the receiver, and they never raise SHM 0x11E.
- **For a test of VHT reception one of the two stations must not be newer than VHT**: an access point with HE and EHT switched off, or a client that knows only VHT and receives data. Its frames from the access point are then VHT.

**Telling the causes apart**, in a receive-only run with MACCTL bits 20, 22, 23 and 24. Count frames by type, FCS result and, for first MPDUs (7.4), by the PLCP fields of 5.4: LDPC, MCS, streams, width, group ID, beamformed, STBC.
The PLCP has its own check, so it is right even if the FCS is not. Read the SHM counters of `50-core-bringup.md` 11.8 before and after.

| Observation | Meaning |
|---|---|
| SHM 0x11E rises much faster than the number of good unicast data frames for others at the host | the PHY works; the frames are lost as described above |
| LDPC frames all bad, frames without LDPC good at the same MCS and width | LDPC reception: PHY 0x1B0 bit 6 |
| only MCS 8 and 9 bad | receiver quality, I/Q calibration |
| two streams bad, one stream good, not beamformed | second chain: PHY 0x160[2:0], 0x401[6:4], signal of both chains |
| only 80 MHz bad, VHT with 20 and 40 MHz good | 80 MHz path: see the list below |
| only beamformed frames, group ID 1 to 62, or three and more streams bad | no fault of ours |
| bad frames of 6 Mbit/s rise with the traffic, all other legacy frames good | HE or EHT frames, no fault of ours (see the trap above) |
| SHM 0x10C rises with the traffic | the PHY does not get as far as a valid PLCP |
| SHM 0x14E rises (not at 20 MHz, where it rises with every reception [measured]) | receptions that do not cover the primary channel: wrong primary position, or traffic of a neighbour |
| SHM 0x104 rises | MPDUs above the limit in SHM 0x20 |

- The good HT frames already settle part of this: if one of them has the LDPC bit (PLCP byte 3 bit 6) set, LDPC works.
- The block ACKs are good at 24 Mbit/s. The number of bits set in their bitmaps tells how many MPDUs the real receiver got; compare it with the increase of 0x11E and 0x10A.
- Registers to read at 80 MHz: PHY 0x1B0; PHY 0x076[2:0] = 3; 0x160[2:0]; 0x180 to 0x194, 0x1B5, 0x6EF, 0x8EF, 0x312, 0x313 (`data/20-bandwidth-phy.csv`); 0x30F[15:14] = position of the
  primary channel; 0x31C to 0x31F = 0x100; 0x6A0, 0x6A1, 0x8A0, 0x8A1 = 0; table 0x14 offsets 0x30 to 0x32; table 7 offsets 0x441 and 0x443 (0x440 and 0x442 always read 0).
- A test that avoids all doubts: an access point with an **open network**, A-MSDU, beamforming and MU switched off, one stream, fixed MCS 0 to 7. First 80 MHz without LDPC, then with LDPC, then two
  streams, then MCS 8 and 9. In addition small packets (below 100 bytes) to a client of an encrypted network, which are less often put into an A-MSDU.

## 8. Hardware encryption

### 8.1 Cipher codes (this core; differ from older cores)
| Code | Cipher | IV bytes | ICV bytes |
|---|---|---|---|
| 0 | none | 0 | 0 |
| 1 | WEP-40 | 4 | 4 |
| 2 | TKIP | 8 | 4 (+8 MIC) |
| 3 | WEP-104 | 4 | 4 |
| 4 | AES, older variant | 8 | 8 |
| 5 | AES-CCMP-128 | 8 | 8 |
| 7 | WAPI SMS4 | 18 | 16 |

b43 uses 3 for AES, 4 for WEP-104 and 5 for the AES variant. Those numbers are wrong here.

The field has three bits. **No longer cipher** (CCMP-256, GCMP-128/256) and no CMAC or GMAC has a code in either driver, and no sign of them was found [both]; a key slot has room for 16 bytes only. Code 6 is not used; its meaning is [unknown]. mac80211 must do these in software.

**What to do in hardware** [our advice]: CCMP-128, pairwise and group. Everything else in software: refuse the key in `set_key` with `-EOPNOTSUPP` (WEP, TKIP, CCMP-256, GCMP) and for the management group key (CMAC).
Software decryption always works, because a frame without a matching key arrives as cipher text (8.5). TKIP and WEP forbid HT and VHT rates, so software is fast enough; the hardware path of TKIP needs phase-1 keys, MIC keys and the fragment exception of 7.3.
Pure software crypto for all ciphers is a correct first version: write no key and no pairwise entry, and keep the cipher code of every TX header at 0.

### 8.2 Tables
| Table | Location | Entry |
|---|---|---|
| Key data | SHM byte address = 2 * (halfword at SHM 0x0056) | 16 bytes per slot |
| TKIP MIC keys | SHM byte address = 2 * (halfword at SHM 0x00B2) | 16 bytes per slot: 0-7 transmit, 8-15 receive MIC key |
| Key info | SHM 0x05E0 | 16 bits per entry |
| TKIP phase-1 keys | SHM 0x0318 | 14 bytes per peer: five words of phase-1 key, IV32 low word, IV32 high word |
| Address match | object memory selector 4 | 8 bytes per entry, 64 entries |

- At most 49 key slots. Slots 0-3 are default (group/WEP) keys selected by key ID. Slot k >= 4 is a pairwise key and belongs to address entry k-4,
  key-info entry k, and TKIP entry k-4. The key-info table has 68 entries (4 + 64).
- Key info: bits 0-2 cipher code, bit 3 for WAPI only, bits 4-9 key slot. It is read only by the receive path, to find key and cipher [microcode]; a transmitted frame names both in its own header.
  The higher bits are read only with HOSTF4 bit 11 set (group keys per peer). The reference fills bits 10-12 for additional station interfaces; write 0.
- The b43 location of this table (0x05D4) is not valid here.
- Hardware MIC keys are used for TKIP in slots 4-11 only (policy).
- The TKIP phase-1 table runs into the key-info table from peer entry 50 on, so TKIP must be kept to lower entries.

### 8.3 Address match entry
| Bits | Content |
|---|---|
| word 0 | address bytes 0-3, byte 0 lowest |
| word 1 bits 0-15 | address bytes 4-5 |
| word 1 bits 16-31 | attributes |

Attributes: 0x8000 valid, 0x0008 own address (match receiver), 0x0004 match transmitter (key lookup), 0x0002 match BSSID. Their effects: `50-core-bringup.md` 11.4.

| Entry | Content | Attributes |
|---|---|---|
| 63 | own MAC address | 0x8008 |
| 62 | BSSID | 0x8006 as station, 0x8002 as AP or IBSS |
| k-4 | peer of pairwise key k | 0x8004 |

- Access: reg32 0x160 = 0x00040000 | (entry*2 + word), data through 0x164.
- This replaces the match registers 0x420/0x422 of older cores. Without entry 63 the MAC does not acknowledge frames.
- When an entry is rewritten, old attributes are kept (ORed) if the new ones have "valid" set.
- **The reference clears all 64 entries (512 bytes of zeros) during every core initialisation, after the microcode has started.**
  Entries 63 (own address), 62 (BSSID) and every pairwise-key entry must therefore be written again after each core init or reset,
  and not before the clear. A driver that skips the clear would work with undefined table memory.
- The BSSID entry is written with attributes 0 while no BSSID is set (all-zero address).
- A write whose attributes do not contain "valid" stores attributes 0, whatever was passed.
- To stop the MAC from answering (scan, mute), entry 63 is zeroed.

### 8.4 Installing a pairwise key
1. Clear address entry k-4 (address 0, attributes 0).
2. Write key info k.
3. Write the 16 key bytes to slot k.
4. TKIP: write the MIC keys, then the five phase-1 words and IV32.
5. Write the address entry with 0x8004.

Removal: clear the address entry, key info = k << 4 (cipher 0), and overwrite the key data.

Key info of slot k is (k << 4) | cipher, so 0x45 for CCMP in slot 4. Take the first free slot from 4 up; the entry number follows from it. The MAC is not suspended for any of this [both]; the order above keeps the receive path from seeing half a key.

**How the microcode chooses the receive key** [microcode]. Only for data frames (and authentication frames, for WEP) with the protected bit:

| Receiver address | Key |
|---|---|
| own address | transmitter address matches entry e (not 62): key info e + 4. No match: not decrypted, or a default key if HOSTF1 bit 14 is set |
| group address | default slot 0-3 = key ID from the IV of the frame. As a station only if the transmitter address matches an entry with 0x0004, which entry 62 with 0x8006 provides |
| other individual address | not decrypted |

If the key info has cipher 0 the frame is not decrypted.

**Group key of a station** (CCMP): slot = key index (1 or 2), key info = (slot << 4) | 5, 16 key bytes. No address entry, and HOSTF1 bit 14 stays 0. Old and new group key can be valid at the same time. A station never transmits with it: its broadcast frames go to the access point with the pairwise key.

**Changing or deleting a key while frames are queued.** The key is read from the slot when the frame is transmitted [microcode]. So first let the frames that use the slot finish or flush them, then remove the key; for a new pairwise key use another free slot if frames can still be queued.
The reference does not wait inside its key code, but it fills an unused slot with **random** bytes, not with zeros, so that a late frame is never sent with a known key [both]. Do the same: with zeros such a frame could be read by anyone.

**After every core init** all of it is gone (match table, key data, key info): write key info and keys again. The reference first sets all slots to zero, all key info to (k << 4) and all entries to 0, then installs the keys it knows [both]. With mac80211, `ieee80211_restart_hw` and resume do this through `set_key`.

Default keys (slots 0-3): steps 2 and 3 only. SHM host-flags word 0x005E bit 14 (b43 `USEDEFKEYS`) allows default keys for unicast frames and
is set only when WEP-type default keys are in use. Group frames do not need it.

TKIP receive: the phase-1 key and IV32 must be rewritten whenever the peer's IV32 advances.

### 8.5 Frames
- Transmit: the host writes the IV/extended IV into the frame and sets 0x00, 0x08, 0x0A, 0x64, 0x65 of the header. Hardware encrypts and
  appends the ICV. The body must not contain space for the ICV, but the length field counts it.
- The **packet number** is the host's: the hardware sends the IV as it is in the frame and uses it for the nonce. In mac80211 set `IEEE80211_KEY_FLAG_GENERATE_IV`. Frames of an aggregate are sent with their own IV, and a retry keeps it.
  Bit 0x0010 of control high makes the microcode assign packet and sequence numbers from a counter in SHM. The drivers keep that counter only for wake on WLAN: write 0.
- Receive: nothing is removed. IV, MIC and ICV stay in the frame for the host to strip (split A-MSDU: see 7.6).
- Receive, by bits 3 and 4 of status 1 (protected frames) [both]:

| Bit 3 | Bit 4 | Meaning | mac80211 |
|---|---|---|---|
| 0 | any | no key found: the frame is still cipher text | no flag; software decrypts it or drops it |
| 1 | 0 | decrypted and MIC correct | `RX_FLAG_DECRYPTED`. Not `IV_STRIPPED`, not `MIC_STRIPPED`: both are still there |
| 1 | 1 | MIC wrong | the body has been changed: drop the frame |

- Bit 4 is taken from the cipher engine for every frame, so look at it only if bit 3 is set.
- Hardware has no per-key receive counter on this path. **Replay detection (per key and TID) is a host task**; with the flags above mac80211 does it from the IV (do not set `RX_FLAG_PN_VALIDATED`).
- Fragments are decrypted one by one, each with its own IV and MIC.
- With the frame already in the host as cipher text there is no way to have the hardware decrypt it later.

### 8.6 Protected management frames
- Transmit: encrypt in software, send with cipher code 0 and key slot 0.
- Receive: the microcode decrypts only data frames and authentication frames. Protected disassociation, deauthentication and action frames arrive as cipher text [microcode], and the reference decrypts them in software.
- So with a CCMP key in hardware set `IEEE80211_KEY_FLAG_SW_MGMT_TX`: mac80211 then encrypts management frames itself, with the same packet number counter. Receiving needs no flag.
- Group-addressed management frames carry a CMAC and are not encrypted: software on both sides. Announce `IEEE80211_HW_MFP_CAPABLE`.
- Whether the cipher engine would build the correct CCMP nonce for a management frame is [unknown]; not needed.

## 9. Minimum for a b43 port
1. Receive offset 40 and the header of section 7.
2. 4-byte prefix + 124-byte header; for a first version use the fixed-rate bit, one rate block, no aggregation.
3. Eight-word TX status.
4. Address match entries 62 and 63 instead of 0x420, written again after **every** core init (8.3).
5. New cipher codes and the new key-info location; software crypto works without any key set-up (8.1, 8.5).
6. FIFO memory through the buffer manager.
7. SHM 0x0020 = at most the receive buffer size - 40 (1.6) and, with HT, SHM 0x00BA / 0x003C (4.2), after every core init.
8. Handling of split A-MSDUs (7.6) before A-MSDU reception is advertised.
9. For a station: BSSID entry, basic-rate maps and slot time (`50-core-bringup.md` 11.9), and the PM bit of null frames (11.10).

## 10. Open questions
- Units of the burst, prefetch and outstanding-read codes.
- Whether rings on this chip need 4/8 KB or 16-byte alignment (the result of the probe; only hardware can tell).
- Transmit header byte 0x09 (always 0) and prefix bit 1 (always 1): constants without known meaning. Copy the values.
- Exact meaning of word 8 of TX status. Not needed.
- How many records the TX status queue holds (6.1). Not needed for the flush (2.4).
- Whether frames that were in the FIFO at a DMA suspend are fetched again after the resume (2.3). Avoided by the MAC suspend alone, or by a flush.
- Which peers get the limit of 16 MPDUs and the 0x9C0 duration.
- Meaning of cipher code 6 (8.1), and whether the cipher engine handles management frames (8.6). Not needed.
- Whether the sums of the transmission counts of aggregates agree with the bitmaps (6.4, 4.1.1 test 7). Affects only the quality of the rate selection.
- Confirmation on hardware of: the sign of the power offset, the length limit 0x6B for HT peers (4.1.1 test 3).
- Whether the hardware sets bits 1 and 3 of SIG-A2 (5.4) [likely]. The test with many lengths there shows it.
- Whether a 20 MHz frame in a wide channel waits for the secondary parts too (3.4.3) [likely]. Affects only throughput.
- Unit of SHM 0x18A4, the time in which the secondary channel must have been free before a CTS at full width (3.4.3). Keep the initial value.
- Whether splitting of received A-MSDUs can be turned off.
- Whether the receive engine continues or cuts a frame that is longer than one buffer while overflow-continue is off (1.4). Not needed when SHM 0x0020 is set as in 1.6. It can be measured: small
  buffers, SHM 0x0020 above their size, and a look at the current descriptor after one long frame.
