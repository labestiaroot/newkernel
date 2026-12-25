/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [plat] Front panel MCU and touch strip: the transport only (sp16_hal_panel.h). What crosses this line is whole frames:
 * one 128-byte RX frame per 3 ms tick (byte 0 = 0x01, CRC-16/X-25 at 124-125), one 128-byte TX frame per send
 * (byte 0 = 0x02), and the strip's 4-byte frames. Building / checking / decoding frames stays in src/panel.c and is
 * the same on every backend. Handles are ints (-1 = none). Threads: open / stop on the caller's thread, *_read on the
 * reader thread only, plat_panel_send under the caller's TX lock. See src/plat/plat.h for the backend switch. */
#ifndef SP16_PLAT_PANEL_H
#define SP16_PLAT_PANEL_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "plat.h"

/* PLAT_PANEL_DEV / PLAT_STRIP_DEV: the device names (the start-up check, juce/app/PreTest.h) */

/* reader counters, kept by the backend's read (src/panel.c prints them: panel_stats_line) */
typedef struct { volatile long reads, frames, bad, timeouts, paced, errors; double last; } plat_rd_stats_t;

/* open the panel and start its 3 ms exchange (failures are reported on stderr); handle or -1 */
static inline int plat_panel_open(void);
/* wait for one RX frame (at most ~100 ms): bytes read, 0 = nothing yet, -1 = error (errno). Never spins. */
static inline ssize_t plat_panel_read(int h, uint8_t *buf, size_t len, plat_rd_stats_t *st);
/* send one 128-byte TX frame; < 0 = failed (errno) */
static inline int plat_panel_send(int h, uint8_t *frame);
/* [ember16-612] allow the standby bit (TX 0x67 bit 0: the MCU cuts the power) in the frames sent from now on; magic =
 * src/panel.c's STBY word. Stock: nothing to do (Pioneer's driver sends any frame). Mainline: the spidev module refuses
 * 0x67 unless armed. Called only by panel_request_standby. */
static inline void plat_panel_arm_standby(int h, unsigned magic);
/* stop the exchange so the next app finds the driver as after a fresh boot; the handle is not closed */
static inline void plat_panel_stop(int h);

/* touch strip: open + start (optional device: -1 = no strip), read one frame (as plat_panel_read), stop */
static inline int plat_strip_open(void);
static inline ssize_t plat_strip_read(int h, uint8_t *buf, size_t len, plat_rd_stats_t *st);
static inline void plat_strip_stop(int h);

#if SP16_PLAT_STOCK
#include "stock/plat_panel_stock.h"
#else
#include "mainline/plat_panel_mainline.h"
#endif
#endif
