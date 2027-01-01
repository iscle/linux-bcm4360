# BCM4360 Linux driver: design

Target: BCM4360 rev 3, PCI 14e4:43a0 (subsystem 106b:0117), MacBookAir7,1, kernel 7.2.11.

Status: design only. Unmodified b43 and brcmsmac build from mainline v7.2.11. No new driver code exists.

## Goal
Everything the hardware and this laptop's antennas support, as a client:
- 2.4 and 5 GHz; 20/40/80 MHz; 802.11n and 802.11ac rates, all fitted antenna chains
- A-MPDU and A-MSDU, both directions
- WPA2, PSK-SHA256, WPA3-SAE and protected management frames (PMF)
- Hardware encryption, power save, suspend/resume, rfkill, regulatory limits
Later: AP and monitor mode.

## Base: a new mac80211 driver assembled from mainline parts
| Needed | b43 | brcmsmac |
|---|---|---|
| Recognises this core (rev 42) and its microcode | yes | no (17, 23, 24) |
| AC-PHY / 2069 radio | 88-line stub | none |
| 802.11n rates, A-MPDU | no | yes |
| 802.11ac rates, 80 MHz | no | no |
| Hardware encryption | yes | no |

Neither is a full base. Plan:
- `bcma` for the bus (mainline, unchanged if possible)
- from b43: rev 42 bring-up, firmware loading, DMA, key handling
- from brcmsmac: aggregation logic, where it applies to this core
- new: AC-PHY, 2069 radio, calibration, 802.11ac TX/RX descriptors, TX power
Keep each file's original licence and copyright header on reused code.

## Sources
Allowed: mainline Linux; public standards; our own specs in `spec/`; our own register traces.
Not allowed: the third-party BCM4360 ports (code or specs); leaked Broadcom source.
Microcode cannot be rewritten here. It is extracted locally from a vendor driver and never distributed.

## Clean-room rules
1. Analysts may read vendor binaries. They write only `spec/`: registers, values, order, timing, formulas.
   No code, decompiler output or vendor function names.
2. Implementers see `spec/`, mainline and standards. They never see vendor binaries or analyst notes.
3. A reviewer checks each spec for copied expression before implementers get it.
4. Questions go through `spec/questions.md`, in writing.
5. The coordinating session read one function of Broadcom's `wl` source (key management selection)
   and the symbol list of its binary. It therefore writes no driver code.
Limit: AI agents may have seen related code in training, so this is process separation, not proof.

## Code requirements
- Builds as a loadable module, out of tree, against the installed kernel headers (`make -C /lib/modules/$(uname -r)/build M=...`);
  Kconfig and Makefile laid out so the same directory can be dropped into `drivers/net/wireless/`.
- Follows `Documentation/process/coding-style.rst`; SPDX header in every file; kernel-doc on shared functions.
- Current APIs only: mac80211 ops with `wiphy_lock`/`wiphy_work`, TXQs (`wake_tx_queue`), NAPI receive, `dma_alloc_coherent` and
  streaming DMA with `dma_mapping_error`, threaded IRQ or NAPI split, `devm_*` where lifetimes allow, `request_firmware`,
  `read_poll_timeout` instead of hand-written polling loops, `FIELD_GET`/`FIELD_PREP`/`GENMASK`, `dev_err_probe`.
- Hardware structures are `__le16`/`__le32` and `__packed`, with `static_assert` on their sizes.
- No `BUG_ON`, no busy waits over 10 us in atomic context, no module parameters for normal operation, clean unload at any time.
- No `MODULE_DEVICE_TABLE` until milestone 6, so it cannot load by itself.
- Every milestone passes: `checkpatch.pl --strict`, `W=1` and `sparse` (`C=2`, endian checks) without new warnings,
  plus KUnit tests for pure logic (rate encoding, descriptor packing, tuning lookup, fixed-point power maths).

## Commits
- Only finished work is committed: no debug output, test hooks, commented-out code, `TODO`/`FIXME`/`HACK` markers, magic delays or
  workarounds for problems that are not understood. Debug aids used during bring-up stay outside the tree.
- Required hardware errata are allowed if the specification documents them. The code states what the hardware needs and why.
- A value whose meaning is unknown gets a named constant and a comment that says so.
- One logical change per commit. Every commit builds without new warnings and passes the checks listed above.
- Messages follow `Documentation/process/submitting-patches.rst`: imperative subject with a `bcm4360:` prefix, a body that explains
  the problem and the reason, wrapped at 75 columns. They say what was tested, and on what.
- AI-written commits carry `Assisted-by:` and never `Signed-off-by:`, as `Documentation/process/coding-assistants.rst` requires.
- Driver code is committed once its milestone test has passed on the card. Until then it stays on the development machine.

## Test safety
- Run the card in a VM through VFIO. A driver crash then normally stays in the VM.
  Needs `intel_iommu=on` and a reboot; the IOMMU group is still to be checked.
- No automatic loading until milestone 6. The USB adapter stays the host's connection.
- The driver transmits on air only with closed-loop power control and under all conditions of `spec/40-txpower-cal.md` 6.5.
  A fixed gain index has no power limit. Use it only into a dummy load or a shielded set-up, or with a power meter.

## Milestones
| # | Result | Passes when |
|---|---|---|
| 0 | VM harness | vendor driver works in the VM and its register accesses are logged |
| 1 | Core bring-up | microcode runs and reports its version; board data is read and its CRC is valid |
| 2 | Receive | beacons decoded on 2.4 and 5 GHz; same access points as the USB adapter |
| 3 | Transmit | joins WPA2 at basic rates; 10 min ping with < 1 % loss |
| 4 | 802.11n | 40 MHz and A-MPDU both ways |
| 5 | 802.11ac | 80 MHz, all chains; iperf3 compared with the vendor driver in the same spot |
| 6 | Complete | PMF, WPA3, power save, suspend; 24 h soak; no kernel warnings with KASAN and lockdep |

Hardest: 2 and 5 (radio tuning, gain control, calibration).
