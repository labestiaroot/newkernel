# SSI ring allocation before START

The optional SP-16 ring cache normally gets its first allocation at START.
That leaves the first trigger dependent on a descriptor allocation and a
DMA buffer descriptor array under the PCM lock. The reserve option moves
that allocation attempt to successful slave configuration.

| Boot settings | Effect |
| --- | --- |
| Defaults or `imx_sdma.ssi_ring_prealloc=1` alone | No reserve |
| `imx_sdma.ssi_ring_cache=1` | Retain drained two-period rings |
| Add `imx_sdma.ssi_ring_prealloc=1` | Also reserve one two-period ring per configured SP-16 SSI DMA channel |
| Also add `imx_sdma.ssi_four_period_cache=1` | Reserve and retain a separate four-period ring on each such channel |

DMA configuration does not supply the period count. Enabling both sizes
can therefore keep an unused allocation until channel release. Closing
a PCM alone need not release the channel. No clock or power reference is
taken by the reserve helper. It issues no DMA commands. If a slot is
busy, a reserve fails or the geometry differs, the existing allocation
and error handling still apply. START still clears the storage, loads
the channel context and programs all descriptors. Stop, drain, IRQ
synchronization and [FIFO prefill](SSI-PREFILL.md) are unchanged.

Keep the option off until checking cold and repeated starts on the unit.
Compare the same kernel and cache settings with only preallocation
changed. Record time from open through configuration, first START,
first advancing frame on each stream, and first completed audio block.
Check memory retained after close, both ring sizes, failed opens, short
restarts and a loaded thermal run. Reject any data loss, clock failure,
increased FIFO faults, XRUN or tail regression. The
[audio window](AUDIO-WINDOW.md) checks stream progress between snapshots.
Use physical loopback and application counters as well.
