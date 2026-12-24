# Serve audio periods in the DMA interrupt

`threadirqs` turns the SDMA handler into a FIFO 50 kernel thread. At each
period the interrupt would wake that thread, and the thread the audio
thread. The handler runs with interrupts disabled there too, because that is
how forced interrupt threads work, so the extra step does not make the kernel
more preemptible.

On the SP-16, the SSI channels are therefore served in the interrupt itself.
`imx_sdma.ssi_direct_irq=0` on the command line brings the thread back.
On the SP-16 nothing else uses this controller: panel SPI and serial MIDI work
without DMA. If another peripheral gets a channel later, its completions stay
on the interrupt thread, in the context they have today.

The thread waits for whatever holds its CPU at the same or a higher real-time
priority, for example the panel reader. The interrupt does not. It still waits
for code that runs with interrupts disabled, and that includes every other
forced interrupt handler. `sp16-rt-tune --apply` raises the thread's priority
instead, which also helps against threads below it but keeps the extra step.

**This is the default since patch `0157`. It has not run on a unit.**

**What changes for other threads.** The interrupt thread had priority FIFO 50, so
a thread above that on the same processor could hold it up. Now the handler
interrupts such a thread too, for about 5,000 instructions per period. Softirqs
that are pending at that moment ran in the interrupt thread. Now they run in
`ksoftirqd`, at normal priority.

## Counted in QEMU

QEMU has no sound DMA. A test-only timer finished the periods of the five
streams, so that the real driver, ASoC and ALSA served them. An audio program
like DriftOS ran on CPU 3. Everyday work (reading and writing a USB stick,
starting programs, filling memory, network) was bound to CPU 0, which takes the
interrupt. The kernel also had patches `0154` to `0156`. About 30 runs each,
each with a slightly different period.

| Instructions CPU 0 runs between the interrupt and the handler | thread | interrupt |
|---|---|---|
| Interrupts | 197,919 | 205,262 |
| Mean | 2,732 | 489 |
| 99 % stay below | 5,000 | 1,000 |
| 99 % stay below, only while the everyday work runs | 7,000 | 3,000 |
| More than 5,000 | 981 | 14 |
| Longest, without reads of `/proc/zoneinfo` | 10,683 | 5,918 |

Reading `/proc/zoneinfo`, a diagnostic file, disables interrupts for up to about
63,000 instructions. Do not read it while audio plays.

The handler's whole work on CPU 0, without other work beside it, three runs:

| Per period, median | thread | interrupt |
|---|---|---|
| Instructions | 12,429 to 13,732 | 5,079 |
| Kernel code touched, lines of 32 bytes | 999 to 1,082 | 393 |
| Kernel data touched, lines of 32 bytes | 441 to 477 | 278 |

The difference is larger than the thread itself. Waking it ends the idle state,
so the clock tick runs again: the tick or other deferred work ran in 89 % of the
periods with the thread, in 1 to 3 % without it. All five streams finished their
period in one interrupt here. On a unit they may not, and then each interrupt
saves a thread wake-up.

## Two boots of the same image

1. Leave the first boot unchanged. On the second, add
   `imx_sdma.ssi_direct_irq=0` to the existing command line. `SP16_CMDLINE`
   replaces the command line of the device tree, so give the launcher the
   complete one: copy `/proc/cmdline` from the first boot and add the option.
   Check `/sys/module/imx_sdma/parameters/ssi_direct_irq`. Keep `threadirqs`,
   the interrupt affinity and the project the same.
2. Trace `irq_handler_entry`, `sched_wakeup` and `sched_switch` for a few
   seconds with five running streams. With the option at 0, `irq/N-20ec000.`
   runs between the interrupt and the audio thread at every period. In the
   first boot that thread should not run. Compare the time from the interrupt
   to the audio thread: median, p99.9 and worst.
3. Repeat without tracing, in both orders. Record time per block, late
   blocks, XRUNs, the `cyclic_errors` and `cyclic_restarts` counters, and pad
   and MIDI latency under load. Start and stop the streams a few times. Use
   the [audio window](AUDIO-WINDOW.md) to confirm that every stream advances.
4. Test the audio interrupt route of `sp16_audio_irqs=1` as a separate step.
   With the interrupt on the audio core, the thread can only run while the
   audio thread sleeps. The direct handler does not wait for it.

The time with interrupts disabled should stay the same, because the same
handler runs in both cases. Check it with `timerlat` on the CPU that takes the
interrupt. Compare the panel reader as well, because the handler now interrupts
it. Go back to the thread if the worst case, pad scanning or MIDI is worse
without it.
