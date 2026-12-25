/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* Front panel: one 128-byte RX frame per 3 ms tick, TX frames on change. [plat] The device side (stock: open +
 * configure /dev/subucom_spi0.1 and /dev/cdc_spi2.0, the [unitfix] poll + 3 ms paced reads, the TX ioctl, timers off)
 * is src/plat/plat_panel.h; this file builds, checks and decodes the frames. Counters: panel_stats_line().
 * Field map = the emulator's measured 1.60 profile (sp16-emulator/emulator/profiles/sp16-1.60.json, panel_map.py).
 * Hardware notes still to confirm on the unit: button polarity and whether encoder words are counters or deltas. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                                      /* [panelstab] PTHREAD_PRIO_INHERIT (eglibc 2.13 sysroot) */
#endif
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "sp16.h"
#include "encaccel.h"                           /* [tidy3] */
#include "padsense.h"
#include "crc16x25.h"
#include "panelprobe.h"                                  /* [dsfprobe] opt-in RX byte probe */
#include "potfilt.h"                                     /* [phonesknob] output-volume pot, stock input filter */
#include "threads.h"                                     /* [pretest] thread roles */
#include "plat/plat_panel.h"                             /* [plat] the device side: open / read / send / stop */

/* button id -> (byte, bit); ids are ours, names below */
static const struct { const char *name; uint8_t byte, bit; } BTN[] = {
    {"selector", 1, 1}, {"back", 1, 2}, {"home", 1, 3}, {"track", 1, 4}, {"mute", 1, 5}, {"slice", 1, 6}, {"scale", 1, 7},
    {"shift", 2, 0}, {"rec", 2, 1}, {"stop", 2, 2}, {"play", 2, 3}, {"hold", 2, 4}, {"mode", 2, 5}, {"scene", 2, 6},
    {"pattern", 2, 7},
    {"step1", 3, 0}, {"step2", 3, 1}, {"step3", 3, 2}, {"step4", 3, 3}, {"step5", 3, 4}, {"step6", 3, 5}, {"step7", 3, 6},
    {"step8", 3, 7}, {"step9", 4, 0}, {"step10", 4, 1}, {"step11", 4, 2}, {"step12", 4, 3}, {"step13", 4, 4},
    {"step14", 4, 5}, {"step15", 4, 6}, {"step16", 4, 7},
    {"bar1", 5, 0}, {"bar2", 5, 1}, {"bar3", 5, 2}, {"bar4", 5, 3}, {"power", 5, 4}, {"active", 5, 5}, {"usb_stop", 5, 6},
};
#define NBTN ((int)(sizeof BTN / sizeof BTN[0]))

/* mono lamp channel -> (byte, bit) */
static const uint8_t MONO[35][2] = {
    {99, 4}, {99, 1}, {99, 2}, {99, 3}, {99, 7}, {99, 6}, {99, 5}, {100, 4}, {100, 6}, {100, 5}, {99, 0}, {100, 1},
    {100, 0}, {100, 2}, {100, 3}, {0x62, 0}, {0x62, 1}, {0x62, 2}, {0x62, 3}, {0x62, 4}, {0x62, 5}, {0x62, 6},
    {0x62, 7}, {0x65, 3}, {0x65, 2}, {0x65, 0}, {0x61, 4}, {0x61, 5}, {0x61, 6}, {0x61, 7}, {0x61, 0}, {0x61, 1},
    {0x61, 2}, {0x61, 3}, {0x65, 1}};

static int g_fd = -1, g_run;
static pthread_t g_thr, g_txthr;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static panel_state_t g_st;
static uint8_t g_tx[128];
static int g_tx_dirty;
static uint8_t g_level = 4;                              /* [system] PAD/BUTTON BRIGHTNESS 1..4 (TX 0x6e) */
static int16_t g_enc_last[7];
static encaccel_t g_accel[7];                    /* [tidy3] stock knob acceleration */
static int g_enc_have;
/* [tracktypes] touch strip: /dev/cdc_spi2.0, 4-byte frames (stock CdcImpl_open_cdc 0x384364: bpw 32, rx 4, interval 3,
 * timer on; ui_touch_strip_decode 0x3848c8: value = (0x7f - b0) | b1 << 8, position = value & 0x7f bottom 0 .. top 127,
 * contact = bit 15). The driver delivers a frame on change only; the RX thread below keeps the newest value. */
static int g_cdc = -1;
static pthread_t g_cdcthr;
static volatile int g_strip_value = 0x40, g_strip_frames;
/* [dsfprobe] opt-in probe (stick flag file, juce/app/PanelProbe.h): the RX thread only records (under g_mx), the UI
 * thread copies + prints (panel_probe_take) */
static int g_probe_on;
static pprobe_t g_probe;
static padsense_t g_ps[16];                              /* [pads] per pad, RX thread */
static potfilt_t g_vf;                                   /* [phonesknob] pot 1 (bytes 40-41), RX thread */
static int g_vlevel = -1;
static void (*volatile g_vol_cb)(void *, int);
static void *volatile g_vol_ctx;
static potfilt_t g_hf;                                   /* [potfeel] pot 2 (bytes 42-43, HP CUTOFF), RX thread */
static void (*volatile g_hp_cb)(void *, int);
static void *volatile g_hp_ctx;
/* [potfeel] HP CUTOFF: every RX frame (3 ms, as stock's panel reader thread drives its glide + DAC write); same locking
 * contract as panel_set_vol_cb */
void panel_set_hp_cb(void (*fn)(void *, int), void *ctx)
{
    pthread_mutex_lock(&g_mx);
    g_hp_ctx = ctx; __atomic_store_n(&g_hp_cb, fn, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_mx);
}
/* under the RX lock: after this returns no old callback runs; the next frame reports its level even if unchanged */
void panel_set_vol_cb(void (*fn)(void *, int), void *ctx)
{
    pthread_mutex_lock(&g_mx);
    g_vol_ctx = ctx; __atomic_store_n(&g_vol_cb, fn, __ATOMIC_RELEASE); g_vlevel = -1;
    pthread_mutex_unlock(&g_mx);
}
static padsense_cfg_t g_pcfg[16] = {
    {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5},
    {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5}, {242, 0, 5, 5},
    {242, 0, 5, 5}, {242, 0, 5, 5}};

/* [dsfprobe] */
void panel_probe_enable(int on)
{
    pthread_mutex_lock(&g_mx);
    if (on && !g_probe_on) pp_init(&g_probe);
    g_probe_on = on ? 1 : 0;
    pthread_mutex_unlock(&g_mx);
}
int panel_probe_take(void *out, int reset)
{
    int have;
    pthread_mutex_lock(&g_mx);
    have = g_probe_on && g_probe.have;
    if (have) { memcpy(out, &g_probe, sizeof g_probe); if (reset) pp_window_reset(&g_probe); }
    pthread_mutex_unlock(&g_mx);
    return have;
}

const char *panel_button_name(int id) { return id >= 0 && id < NBTN ? BTN[id].name : "?"; }

static uint16_t crc16_x25(const uint8_t *b, size_t n) { return crc16x25(b, n); }   /* [netopt] by table (src/crc16x25.h) */

static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

/* [unitfix] reader counters (both readers; the pacing itself is the backend's read, src/plat/) */
typedef plat_rd_stats_t rd_stats_t;
static rd_stats_t g_rxs, g_cdcs;
static double mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }

static int g_wake_fd = -1, g_wake_on;                   /* [optui] see sp16.h */
void panel_set_wake_fd(int fd) { __atomic_store_n(&g_wake_fd, fd, __ATOMIC_RELEASE); }
void panel_wake_enable(int on) { __atomic_store_n(&g_wake_on, on, __ATOMIC_RELEASE); }
static void wake_ui(void)
{
    static const uint64_t one = 1;
    const int fd = __atomic_load_n(&g_wake_fd, __ATOMIC_ACQUIRE);
    if (fd >= 0 && __atomic_exchange_n(&g_wake_on, 0, __ATOMIC_ACQ_REL)) (void)!write(fd, &one, sizeof one);   /* once per quiet spell */
}

static void *rx_loop(void *arg)
{
    uint8_t f[128], held[PANEL_BUTTONS] = {0};
    int touched = 0;
    (void)arg;
    thread_role("panel_rx");                             /* [pretest] */
    while (g_run) {
        ssize_t n = plat_panel_read(g_fd, f, sizeof f, &g_rxs);   /* [unitfix] poll + pace (was: a blind read()) */
        int i;
        if (n != 128) { if (n > 0) g_rxs.bad++; continue; }
        if (f[0] != 0x01 || crc16_x25(f, 124) != (uint16_t)(f[124] | f[125] << 8)) { g_rxs.bad++; continue; }
        g_rxs.frames++;
        pthread_mutex_lock(&g_mx);
        g_st.ok++;
        if (g_probe_on) pp_frame(&g_probe, f);             /* [dsfprobe] */
        for (i = 0; i < NBTN; i++) g_st.buttons[i] = (f[BTN[i].byte] >> BTN[i].bit) & 1;
        for (i = 0; i < 16; i++) {
            int val;
            g_st.pad_pressure[i] = be16(f + 0x06 + 2 * i); g_st.pad_contact[i] = be16(f + 0x3f + 2 * i);
            if (padsense_frame(&g_ps[i], &g_pcfg[i], g_st.pad_pressure[i], g_st.pad_contact[i], &val)
                && g_st.n_pad_events < 32) {
                g_st.pad_events[g_st.n_pad_events].pad = (uint8_t)i;
                g_st.pad_events[g_st.n_pad_events].down = g_ps[i].on;
                g_st.pad_events[g_st.n_pad_events].value = (uint16_t)val;
                g_st.n_pad_events++;
            }
            g_st.pad_on[i] = g_ps[i].on;
            g_st.pad_value[i] = (uint16_t)val;
        }
        for (i = 0; i < 3; i++) g_st.pots[i] = be16(f + 38 + 2 * i);
        {   /* [phonesknob] every frame as stock (src/potfilt.h); a change goes straight to the engine (no UI-thread delay) */
            const int lv = potfilt_frame(&g_vf, g_st.pots[1]);
            void (*cb)(void *, int) = __atomic_load_n(&g_vol_cb, __ATOMIC_ACQUIRE);
            g_st.vol_level = lv;
            if (lv != g_vlevel && cb) { g_vlevel = lv; cb(g_vol_ctx, lv); }
        }
        {   /* [potfeel] HP CUTOFF: inverted (stock's panel_rx_frame_convert), stock's 5-tap mean, every frame to the glide */
            const int hv = potfilt_hp(&g_hf, 1023 - g_st.pots[2]);
            void (*hcb)(void *, int) = __atomic_load_n(&g_hp_cb, __ATOMIC_ACQUIRE);
            g_st.hp_level = hv;
            if (hcb) hcb(g_hp_ctx, hv);
        }
        if (g_st.n_touch < 16) {                         /* [system] raw touch, every frame */
            g_st.touch[g_st.n_touch].x = (uint16_t)be16(f + 0x2c);
            g_st.touch[g_st.n_touch].y = (uint16_t)be16(f + 0x2e);
            g_st.n_touch++;
        }
        for (i = 0; i < 7; i++) {                       /* int16 counters: report the change since the last frame */
            int16_t v = (int16_t)be16(f + 48 + 2 * i);
            const int d = g_enc_have ? (int16_t)(v - g_enc_last[i]) : 0;
            g_st.enc_delta[i] += d;
            {                                            /* [tidy3] stock's acceleration, every frame */
                const int a = encaccel_frame(&g_accel[i], d);
                g_st.enc_fast[i] += a;
                if (a != 0) g_st.enc_fast_n[i]++;        /* [knobfiles] events: GRID SNAP knobs move one point each */
            }
            g_enc_last[i] = v;
        }
        g_enc_have = 1;
        {
            /* a finger on the touch panel: an idle one reads a few counts on both axes, not 0 (unit: 3..6) */
            const int t = be16(f + 0x2c) > PANEL_TOUCH_IDLE && be16(f + 0x2e) > PANEL_TOUCH_IDLE;
            int any = g_st.n_pad_events > 0 || t || t != touched || memcmp(held, g_st.buttons, sizeof held) != 0;
            for (i = 0; i < 7; i++) any |= g_st.enc_delta[i];
            memcpy(held, g_st.buttons, sizeof held);
            touched = t;
            pthread_mutex_unlock(&g_mx);
            if (any) wake_ui();
        }
    }
    return NULL;
}

static volatile unsigned g_tx_sent;                     /* [grainpower] frames sent (standby waits for the mute frame) */
static volatile int g_standby;                           /* [grainpower] standby asked: a frame every tick until power-off */
static void tx_send_locked(void)
{
    uint16_t c;
    g_tx[0] = 0x02; g_tx[0x6e] = g_level; g_tx[0x77] = 0xaa;   /* [system] 0x6e = brightness */
    c = crc16_x25(g_tx, 124);
    g_tx[124] = (uint8_t)c; g_tx[125] = (uint8_t)(c >> 8);
    if (plat_panel_send(g_fd, g_tx) < 0) perror("[sp16-mod] app: panel tx");
    else g_tx_sent++;                                    /* [grainpower] */
    g_tx_dirty = 0;
}

static void *tx_loop(void *arg)                          /* send on change, and at least every 100 ms */
{
    int idle = 0;
    (void)arg;
    thread_role("panel_tx");                             /* [pretest] */
    while (g_run) {
        usleep(10000);
        pthread_mutex_lock(&g_mx);
        if (g_tx_dirty || ++idle >= 10 || g_standby) { tx_send_locked(); idle = 0; }   /* [grainpower] standby: every 10 ms */
        pthread_mutex_unlock(&g_mx);
    }
    return NULL;
}

static void *cdc_loop(void *arg)
{
    uint8_t b[4];
    (void)arg;
    thread_role("strip");                                /* [pretest] */
    while (g_run) {
        ssize_t n = plat_strip_read(g_cdc, b, sizeof b, &g_cdcs); /* [unitfix] poll + pace (stock: epoll on the same fd) */
        if (n < 2) { if (n > 0) g_cdcs.bad++; continue; }
        g_strip_value = ((0x7f - b[0]) & 0x7f) | b[1] << 8;
        g_strip_frames++;
        g_cdcs.frames++;
        if (b[1] & 0x80) wake_ui();                          /* [optui] a finger on the strip */
    }
    return NULL;
}

static void cdc_open(void)
{
    {   /* [menu612] SP16_PANEL_STRIP=off: panel only, the touch strip is left alone (the 6.12 boot menu needs no strip
         * and must not run its chip init or health checks; the app after it opens the strip as after a fresh boot) */
        const char *e = getenv("SP16_PANEL_STRIP");
        if (e && !strcmp(e, "off")) { g_cdc = -1; return; }
    }
    g_cdc = plat_strip_open();                           /* [plat] open + config (stock: bpw 32, rx 4, interval 3, timer) */
    if (g_cdc < 0) return;
    pthread_create(&g_cdcthr, NULL, cdc_loop, NULL);
}

/* [unitfix] one log line: reads / frames per reader since the last call (the 'alive' cadence) */
int panel_stats_line(char *buf, int len)
{
    static rd_stats_t prx, pcdc;
    static double pt;
    const double now = mono_s(), dt = pt > 0 ? now - pt : 0;
    rd_stats_t a = g_rxs, c = g_cdcs;
    int r;
    if (!buf || len <= 0) return 0;
    r = snprintf(buf, (size_t)len, "panel: rx %ld frames (%.0f/s) %ld bad %ld paced %ld timeouts %ld errors | strip %ld frames %ld paced %ld timeouts %ld errors%s",
                 a.frames - prx.frames, dt > 0 ? (a.frames - prx.frames) / dt : 0.0, a.bad - prx.bad, a.paced - prx.paced,
                 a.timeouts - prx.timeouts, a.errors - prx.errors, c.frames - pcdc.frames, c.paced - pcdc.paced,
                 c.timeouts - pcdc.timeouts, c.errors - pcdc.errors, g_cdc < 0 ? " (no strip)" : "");
#if !SP16_PLAT_STOCK
    if (r > 0 && r < len) r += plat_panel_diag(buf + r, len - r);   /* [panelstab] 6.12: RX by kind, blocks, timing */
#endif
    prx = a; pcdc = c; pt = now;
    return r;
}

int panel_open(void)
{
#if !SP16_PLAT_STOCK
    {   /* [panelstab] the 6.12 reader is SCHED_FIFO 90 (src/threads.h); g_mx is also taken by panel_tx (nice -5, cores 2-3
         * beside the FIFO audio threads) and the UI: priority inheritance, so a preempted holder cannot stall the 3 ms
         * exchange. Set up before any panel thread exists (nothing holds g_mx yet). */
        pthread_mutexattr_t a;
        pthread_mutexattr_init(&a);
        pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
        pthread_mutex_init(&g_mx, &a);
        pthread_mutexattr_destroy(&a);
    }
#endif
    g_fd = plat_panel_open();                            /* [plat] open + config + timer on (src/plat/) */
    if (g_fd < 0) return -1;
    memset(g_tx, 0, sizeof g_tx);
    g_tx_dirty = 1;
    g_run = 1;
    pthread_create(&g_thr, NULL, rx_loop, NULL);
    pthread_create(&g_txthr, NULL, tx_loop, NULL);
    cdc_open();                                          /* [tracktypes] touch strip (optional: the panel works without) */
    return 0;
}

void panel_take(panel_state_t *out)
{
    pthread_mutex_lock(&g_mx);
    *out = g_st;
    out->strip_value = g_strip_value;                    /* [tracktypes] */
    out->strip_frames = g_strip_frames;
    out->strip_ok = g_cdc >= 0;
    memset(g_st.enc_delta, 0, sizeof g_st.enc_delta);
    memset(g_st.enc_fast, 0, sizeof g_st.enc_fast);        /* [tidy3] */
    memset(g_st.enc_fast_n, 0, sizeof g_st.enc_fast_n);    /* [knobfiles] */
    g_st.n_pad_events = 0;
    g_st.n_touch = 0;                                    /* [system] */
    pthread_mutex_unlock(&g_mx);
}

void panel_set_pad_sense(int curve, int threshold, int sensitivity, const int calib[16])
{
    int i;
    pthread_mutex_lock(&g_mx);
    for (i = 0; i < 16; i++) {
        g_pcfg[i].curve = curve; g_pcfg[i].threshold = threshold; g_pcfg[i].sensitivity = sensitivity;
        g_pcfg[i].calib = calib ? calib[i] : 242;
    }
    pthread_mutex_unlock(&g_mx);
}

void panel_set_rgb(int ch, int r, int g, int b)
{
    int o;
    if (ch < 0 || ch > 31) return;
    /* [review] panel bytes are 0..74 (stock's full level, sp16.h); callers that compute colours can go past it */
    r = r < 0 ? 0 : r > 74 ? 74 : r;
    g = g < 0 ? 0 : g > 74 ? 74 : g;
    b = b < 0 ? 0 : b > 74 ? 74 : b;
    o = ch >= 16 ? 1 + 3 * (ch - 16) : 0x31 + 3 * ch;   /* pads 16..31 at 1.., steps 0..15 at 0x31.. */
    pthread_mutex_lock(&g_mx);
    if (g_tx[o] != r || g_tx[o + 1] != g || g_tx[o + 2] != b) {
        g_tx[o] = (uint8_t)r; g_tx[o + 1] = (uint8_t)g; g_tx[o + 2] = (uint8_t)b; g_tx_dirty = 1;
    }
    pthread_mutex_unlock(&g_mx);
}

static void set_mono_locked(int ch, int on)               /* [panelstab] under g_mx */
{
    uint8_t *b = &g_tx[MONO[ch][0]], bit = (uint8_t)(1 << MONO[ch][1]);
    if (!!(*b & bit) != !!on) { *b = on ? (uint8_t)(*b | bit) : (uint8_t)(*b & ~bit); g_tx_dirty = 1; }
}

void panel_set_mono(int ch, int on)
{
    if (ch < 0 || ch > 34) return;
    pthread_mutex_lock(&g_mx);
    set_mono_locked(ch, on);
    pthread_mutex_unlock(&g_mx);
}

/* [pads] mono lamp with the stock dim flag (panel_map.py E7: a second flag byte per lamp group, same bit;
 * flag set = dim, clear = full). level 0 off, 1 dim, 2 full. Lamps without a flag byte: dim = on.
 * [panelstab] lamp bit and dim flag change under ONE lock: the TX snapshot can no longer catch "on, not yet dim" (a
 * one-frame full-brightness flash when a lamp goes off -> dim). */
void panel_set_mono_level(int ch, int level)
{
    static const uint8_t FLAG[35] = {0x6a, 0x6a, 0x6a, 0x6a, 0, 0x6a, 0x6a, 0x6b, 0x6b, 0x6b, 0x6a, 0, 0, 0, 0,
                                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x69, 0x69, 0x69, 0x69, 0x69, 0x69, 0x69, 0x69, 0};
    uint8_t bit, *f;
    if (ch < 0 || ch > 34) return;
    pthread_mutex_lock(&g_mx);
    set_mono_locked(ch, level > 0);
    if (FLAG[ch]) {
        f = &g_tx[FLAG[ch]]; bit = (uint8_t)(1 << MONO[ch][1]);
        if (!!(*f & bit) != (level == 1)) { *f = level == 1 ? (uint8_t)(*f | bit) : (uint8_t)(*f & ~bit); g_tx_dirty = 1; }
    }
    pthread_mutex_unlock(&g_mx);
}

void panel_close(void)
{
    if (g_fd < 0) return;
    if (g_standby) { fprintf(stderr, "[sp16-mod] app: panel: close skipped (standby asked: frames go on until the power goes)\n"); return; }   /* [grainpower] */
    pthread_mutex_lock(&g_mx);
    memset(g_tx, 0, sizeof g_tx);                        /* all lamps off */
    tx_send_locked();
    pthread_mutex_unlock(&g_mx);
    usleep(10000);                                       /* let the 3 ms tick clock it out */
    g_run = 0;
    /* [review] timers off, so the next app or launcher finds the drivers as a fresh boot does (a running timer made
     * config writes fail with EBUSY; ours and stock's open cope, others may not). Not in standby (above). The threads
     * are not joined: a reader blocked in a read could hold up the exit, and the process ends right after this. */
    usleep(10000);                                       /* the loops see g_run = 0 */
    if (g_cdc >= 0) plat_strip_stop(g_cdc);
    plat_panel_stop(g_fd);
}

/* [system] UTILITY > SCREEN > PAD/BUTTON BRIGHTNESS: the sub-MCU dims every pad and button lamp itself; stock sends the level
 * 1..4 (DIMMED 3 .. NORMAL) in TX byte 0x6e (UIOutputManager::buildTxFrame 0x55fec8). */
void panel_set_brightness(int level)
{
    if (level < 1 || level > 4) level = 4;
    pthread_mutex_lock(&g_mx);
    if (g_level != (uint8_t)level) { g_level = (uint8_t)level; g_tx_dirty = 1; }
    pthread_mutex_unlock(&g_mx);
}

/* [system] the standby hand-off: TX byte 0x67 bit 0 = "go to standby", after which the sub-MCU cuts the power
 * (stock: UIOutputManager::buildTxFrame 0x55fec8, "transition Standby!"). This is the ONLY writer of that bit; it takes a
 * fixed confirmation word so no stray call can set it. Nothing clears it again (the power goes). */
#define PANEL_STANDBY_MAGIC 0x53544259   /* "STBY" */
/* [grainpower] HARD MUTE: TX byte 0x66 bit 0 (stock buildTxFrame 0x55fec8 fills it from its hard-mute provider, and
 * sets it when there is none; sp16-atlas, OBSERVED on a unit: stock asserts it before the standby bit). Only bit 0 is
 * touched; set once at standby and never cleared (the power goes). Same confirmation word as the standby request. */
void panel_request_hard_mute(unsigned magic)
{
    if (magic != PANEL_STANDBY_MAGIC || g_fd < 0) return;
    pthread_mutex_lock(&g_mx);
    g_tx[0x66] |= 1;
    g_tx_dirty = 1;
    pthread_mutex_unlock(&g_mx);
    fprintf(stderr, "[sp16-mod] app: panel: hard mute (TX 0x66 bit 0)\n");
}
unsigned panel_tx_frames(void) { return __atomic_load_n(&g_tx_sent, __ATOMIC_ACQUIRE); }
int panel_rx_ok(void) { int n; pthread_mutex_lock(&g_mx); n = g_st.ok; pthread_mutex_unlock(&g_mx); return n; }   /* [menu612] good-CRC RX frames so far */
void panel_request_standby(unsigned magic)
{
    if (magic != PANEL_STANDBY_MAGIC || g_fd < 0) return;
    plat_panel_arm_standby(g_fd, magic);                 /* [ember16-612] the 6.12 module refuses 0x67 unless armed */
    pthread_mutex_lock(&g_mx);
    g_tx[0x67] |= 1;
    g_tx_dirty = 1;
    g_standby = 1;                                       /* [grainpower] keep frames going (>= 8 ms; stock's timer runs on) */
    pthread_mutex_unlock(&g_mx);
    fprintf(stderr, "[sp16-mod] app: panel: standby requested (TX 0x67 bit 0)\n");
}
