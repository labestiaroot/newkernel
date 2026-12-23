# Serve audio periods in the DMA interrupt

`threadirqs` turns the SDMA handler into a FIFO 50 kernel thread. At each
period the interrupt wakes that thread, and the thread wakes the audio
thread. The handler still runs with interrupts disabled, because that is how
forced interrupt threads work, so the extra step does not make the kernel
more preemptible.

`imx_sdma.ssi_direct_irq=1` serves the SSI channels in the interrupt itself.
On the SP-16 nothing else uses this controller: panel SPI and serial MIDI work
without DMA. If another peripheral gets a channel later, its completions stay
on the interrupt thread, in the context they have today.

The thread waits for whatever holds its CPU at the same or a higher real-time
priority, for example the panel reader. The interrupt does not. It still waits
for code that runs with interrupts disabled, and that includes every other
forced interrupt handler. `sp16-rt-tune --apply` raises the thread's priority
instead, which also helps against threads below it but keeps the extra step.

**The option is off by default and has not run on a unit.**

## Two boots of the same image

1. Leave the first boot unchanged. On the second, add
   `imx_sdma.ssi_direct_irq=1` to the existing command line. `SP16_CMDLINE`
   replaces the command line of the device tree, so give the launcher the
   complete one: copy `/proc/cmdline` from the first boot and add the option.
   Check `/sys/module/imx_sdma/parameters/ssi_direct_irq`. Keep `threadirqs`,
   the interrupt affinity and the project the same.
2. Trace `irq_handler_entry`, `sched_wakeup` and `sched_switch` for a few
   seconds with five running streams. Without the option, `irq/N-20ec000.`
   runs between the interrupt and the audio thread at every period. With it,
   that thread should not run. Compare the time from the interrupt to the
   audio thread: median, p99.9 and worst.
3. Repeat without tracing, in both orders. Record time per block, late
   blocks, XRUNs, the `cyclic_errors` and `cyclic_restarts` counters, and pad
   and MIDI latency under load. Start and stop the streams a few times. Use
   the [audio window](AUDIO-WINDOW.md) to confirm that every stream advances.
4. Test the audio interrupt route of `sp16_audio_irqs=1` as a separate step.
   With the interrupt on the audio core, the thread can only run while the
   audio thread sleeps. The direct handler does not wait for it.

The time with interrupts disabled should stay the same, because the same
handler runs in both cases. Check it with `timerlat` on the CPU that takes the
interrupt. Keep the option off if the worst case, pad scanning or MIDI gets
worse.
