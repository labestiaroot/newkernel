/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [plat] EMBER16's hardware boundary (the 6.12 port plan, part B, stage B3). Every device the app touches is reached
 * through one header per area in src/plat/, and each header picks its backend at compile time:
 *
 *   SP16_PLAT=stock     (default) the stock 3.0.101 kernel: Pioneer's chardevs, today's code moved here unchanged
 *   SP16_PLAT=mainline  Linux 6.12 (newkernel), stage B4 (docs/EMBER16_612.md): panel (spidev), filter DAC (spidev),
 *                       board lines (gpio-cdev, output only), audio (stock card ids), display (CPU drawing to /dev/fb0,
 *                       backlight sysfs), MIDI (raw MIDI DIN: no sequencer on 6.12), storage (links in the RAM root),
 *                       quit request (/run/sp16-next). Still stubs: touch strip, USB-B, DIN THRU, GPU.
 *
 * build: juce/build_app.sh passes -DSP16_PLAT=$SP16_PLAT (default stock); the Mac tests pass nothing = stock.
 *
 * Backends are header-only (static inline), so the C sources and the header-only C++ app (juce/app/) use them without
 * new link units, and the per-frame paths (panel RX every 3 ms, DAC write per frame) stay direct calls: no function
 * table, no runtime dispatch.
 *
 * One module per area, each matching one header of the newkernel project's proposed sp16-hal (its
 * docs/DEV-GROUP-ROADMAP.md §2):
 *
 *   plat_panel.h    sp16_hal_panel.h    panel MCU SPI transport + the touch strip (the strip has no sp16-hal header of
 *                                       its own: assumed panel); frame format, CRC, field map stay in src/panel.c
 *   plat_display.h  sp16_hal_display.h  framebuffer device open, GPU driver presence + pool parameter, backlight. NOT
 *                                       moved: the GL surface (interface src/gpufb.h; its stock implementation gpufb.c
 *                                       keeps the Vivante library names, the fb ioctls and the i.MX overlay ioctls) and
 *                                       the X11 software path (JUCE's peer, DISPLAY, PreTest's X socket check)
 *   plat_audio.h    sp16_hal_audio.h    ALSA PCM device names + card ids; the open / teardown order is written down
 *                                       there but still done by src/audio.c (ALSA is the API on both backends)
 *   plat_dsf.h      sp16_hal_dsf.h      analog filter DAC (DAC7811) + the board lines it uses (SEL 133, limiter 134)
 *   plat_gpio.h     sp16_hal_gpio.h     output-only GPIO line writes + which lines the app may drive
 *   plat_midi.h     sp16_hal_midi.h     seq client numbers of the DIN / USB-B ports, DIN hardware THRU, USB-B gadget
 *   plat_power.h    sp16_hal_power.h    what standby makes read-only before the power goes (the standby / hard-mute
 *                                       bits themselves are panel frame bits: src/panel.c)
 *   plat_storage.h  sp16_hal_storage.h  data folder, internal storage, USB stick, removable-media prefix (the boot
 *                                       contract's BOOTMENU_* names stay in juce/app/BootMenu.h: kernel-independent)
 *   plat_board.h    sp16_hal_board.h    the unit marker (sys::onUnit), firmware release file
 *
 * Nothing moved (yet) for sp16_hal_touch.h (screen touch arrives inside the panel frame; calibration files are
 * storage paths), sp16_hal_rt.h (thread roles / cores: src/threads.c, generic Linux) and sp16_hal_network.h (plain
 * BSD sockets). */
#ifndef SP16_PLAT_H
#define SP16_PLAT_H

#define SP16_PLAT_ID_stock 1
#define SP16_PLAT_ID_mainline 2
#ifndef SP16_PLAT
#define SP16_PLAT stock
#endif
#define SP16_PLAT_CAT_(a, b) a##b
#define SP16_PLAT_CAT(a, b) SP16_PLAT_CAT_(a, b)
#define SP16_PLAT_ID SP16_PLAT_CAT(SP16_PLAT_ID_, SP16_PLAT)

#if SP16_PLAT_ID == SP16_PLAT_ID_stock
#define SP16_PLAT_STOCK 1
#define SP16_PLAT_NAME "stock"
#elif SP16_PLAT_ID == SP16_PLAT_ID_mainline
#define SP16_PLAT_MAINLINE 1
#define SP16_PLAT_NAME "mainline"
#else
#error "SP16_PLAT must be stock or mainline"
#endif

#endif
