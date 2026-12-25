/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [dsfprobe] Opt-in panel RX probe: which bytes of the sub-MCU's 128-byte RX frame (/dev/subucom_spi0.1) move when a
 * control we do not decode is turned (question: do LP CUTOFF / RESONANCE reach software at all?).
 * Pure C, no I/O: the RX thread calls pp_frame() per good frame (under panel.c's mutex, no printing there), the UI
 * thread takes a copy once a second and formats it (pp_report). tools/panelprobe_test.c drives it with fake frames.
 *
 * Field map (stock 1.60 behaviour, Ghidra; our src/panel.c decodes the same):
 *  - input_frame_dispatch 0x55767c: byte 0 id (0x01); bytes 1-5 the 37 buttons (byte 1 bits 1..7, bytes 2-4 all bits,
 *    byte 5 bits 0..6; byte 1 bit 0 and byte 5 bit 7 unused); 6-37 pad pressure (16 BE words); 38 / 40 / 42 the three
 *    analog words (UIInputManager has exactly three analog objects, constructImpl 0x556a38); 44 / 46 touch x / y;
 *    48-59 knob 1-6 counters, 60 the selector counter; 62 bit 0 a one-bit input (object +0xfcc, purpose not decoded);
 *    63-94 pad contact (16 BE words).
 *  - panel_rx_frame_convert 0x56d1xx: 38 and 42 are inverted (0x3ff - x), 40 is not; it also moves bytes 0x78-0x79 to
 *    0x7a-0x7b (role not decoded); 124-125 = CRC-16/X25 of 0..123.
 * Watched (reported when they change): byte 1 bit 0, byte 5 bit 7, byte 62, bytes 95-123, 126-127. The three analog words
 * are reported on their own (min / max / now per window). */
#ifndef PANELPROBE_H
#define PANELPROBE_H
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t watch[128];            /* bit mask of the watched (undecoded) bits per byte */
    uint8_t prev[128], base[128];  /* last frame seen, the first frame (baseline) */
    uint8_t lo[128], hi[128];      /* window min / max of the watched bits */
    uint32_t changes[128];         /* window: frames in which a watched bit of the byte changed */
    uint32_t total[128];           /* since start */
    uint16_t pot[3], plo[3], phi[3];   /* raw analog words (as on the wire, not inverted): now, window min / max */
    uint32_t frames, wframes;      /* frames since start / in this window */
    int have;                      /* a first frame was seen */
} pprobe_t;

static inline void pp_init(pprobe_t *p)
{
    int i;
    memset(p, 0, sizeof *p);
    p->watch[1] = 0x01; p->watch[5] = 0x80; p->watch[62] = 0xff;
    for (i = 95; i <= 123; i++) p->watch[i] = 0xff;
    p->watch[126] = p->watch[127] = 0xff;
}
static inline int pp_be16(const uint8_t *b) { return b[0] << 8 | b[1]; }
/* append, never past the end (snprintf returns the untruncated length) */
static inline int pp_cat(char *buf, int len, int n, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static inline int pp_cat(char *buf, int len, int n, const char *fmt, ...)
{
    va_list ap;
    int r;
    if (n < 0) n = 0;
    if (n >= len - 1) return len - 1;
    va_start(ap, fmt);
    r = vsnprintf(buf + n, (size_t)(len - n), fmt, ap);
    va_end(ap);
    if (r < 0) return n;
    return n + r >= len ? len - 1 : n + r;
}
static inline void pp_window_reset(pprobe_t *p)
{
    int i;
    for (i = 0; i < 128; i++) { p->lo[i] = p->hi[i] = (uint8_t)(p->prev[i] & p->watch[i]); p->changes[i] = 0; }
    for (i = 0; i < 3; i++) p->plo[i] = p->phi[i] = p->pot[i];
    p->wframes = 0;
}
/* one good frame (id + CRC already checked) */
static inline void pp_frame(pprobe_t *p, const uint8_t f[128])
{
    int i;
    if (!p->have) {
        memcpy(p->prev, f, 128); memcpy(p->base, f, 128);
        for (i = 0; i < 3; i++) p->pot[i] = (uint16_t)pp_be16(f + 38 + 2 * i);
        p->have = 1;
        pp_window_reset(p);
    }
    for (i = 0; i < 128; i++) {
        const uint8_t w = p->watch[i];
        if (!w) continue;
        if ((f[i] ^ p->prev[i]) & w) { p->changes[i]++; p->total[i]++; }
        {
            const uint8_t v = (uint8_t)(f[i] & w);
            if (v < p->lo[i]) p->lo[i] = v;
            if (v > p->hi[i]) p->hi[i] = v;
        }
    }
    for (i = 0; i < 3; i++) {
        const uint16_t v = (uint16_t)pp_be16(f + 38 + 2 * i);
        p->pot[i] = v;
        if (v < p->plo[i]) p->plo[i] = v;
        if (v > p->phi[i]) p->phi[i] = v;
    }
    memcpy(p->prev, f, 128);
    p->frames++; p->wframes++;
}
/* the boot / enable line: known vs watched ranges */
static inline int pp_ranges_line(char *buf, int len)
{
    return pp_cat(buf, len, 0, "panelprobe: ON. known: 0 id, 1-5 buttons (but 1.0 / 5.7), 6-37 pad pressure, "
                    "38-43 analog words (38 DRIVE inv, 40 PHONES/VOLUME, 42 HP CUTOFF inv), 44-47 touch, 48-61 knob counters, "
                    "63-94 pad contact, 124-125 CRC. WATCHED: bit 1.0, bit 5.7, 62 (stock reads bit 0), 95-123 "
                    "(120-123 touched by stock's convert), 126-127");
}
/* the baseline (first frame) of the watched bytes, hex */
static inline int pp_baseline_line(const pprobe_t *p, char *buf, int len)
{
    int i, n = pp_cat(buf, len, 0, "panelprobe: baseline b62=%02x b95-123=", p->base[62]);
    for (i = 95; i <= 123 && n < len - 4; i++) n = pp_cat(buf, len, n, "%02x", p->base[i]);
    if (n < len - 16) n = pp_cat(buf, len, n, " b126-127=%02x%02x b1=%02x b5=%02x", p->base[126], p->base[127], p->base[1], p->base[5]);
    return n;
}
/* the window report (copy taken by the caller): up to two lines into buf separated by '\n'. Line 1 = the three analog
 * words when one moved by more than `jitter` in the window or since the last reported value (*lastPot, updated);
 * line 2 = every watched byte that changed (count, window min..max of its watched bits, now). t = seconds since the
 * probe started. Returns the length, 0 = nothing to say. */
static inline int pp_report(const pprobe_t *p, double t, int jitter, int lastPot[3], char *buf, int len)
{
    int i, n = 0, potMoved = 0, any = 0;
    if (!p->have || len < 64) { if (len > 0) buf[0] = 0; return 0; }
    buf[0] = 0;
    for (i = 0; i < 3; i++) {
        const int d = lastPot[i] < 0 ? 1 << 20 : (int)p->pot[i] - lastPot[i];
        if (p->phi[i] - p->plo[i] > jitter || d > jitter || d < -jitter) potMoved = 1;
    }
    if (potMoved) {
        static const char *nm[3] = { "38 DRIVE", "40 PHONES/VOL", "42 HP" };
        n = pp_cat(buf, len, n, "panelprobe t=%.2f pots raw (wire value, 0..1023):", t);
        for (i = 0; i < 3 && n < len; i++) {
            n = pp_cat(buf, len, n, " %s %d..%d now %d%s", nm[i], p->plo[i], p->phi[i], p->pot[i], i < 2 ? " |" : "");
            lastPot[i] = p->pot[i];
        }
    }
    for (i = 0; i < 128; i++) if (p->changes[i]) { any = 1; break; }
    if (any && n < len - 64) {
        int shown = 0, more = 0;
        if (n) n = pp_cat(buf, len, n, "\n");
        n = pp_cat(buf, len, n, "panelprobe t=%.2f watched bytes changed (%u frames):", t, (unsigned)p->wframes);
        for (i = 0; i < 128; i++) {
            if (!p->changes[i]) continue;
            if (n > len - 40) { more++; continue; }
            n = pp_cat(buf, len, n, " b%d x%u %02x..%02x now %02x", i, (unsigned)p->changes[i], p->lo[i], p->hi[i],
                          (unsigned)(p->prev[i] & p->watch[i]));
            shown++;
        }
        if (more) n = pp_cat(buf, len, n, " +%d more", more);
        (void)shown;
    }
    return n;
}
#endif
