/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [pads] Stock pad sensing, per pad per RX frame (3 ms): calibration, PAD THRESHOLD / SENSITIVITY / CURVE window and
 * the press state machine. Port of the behaviour of stock UIPad::update 0x55b730 (constants and tables read from the
 * running stock app, docs/PADS_AUDIT.md A1). Plain C, shared by src/panel.c (RX thread) and the Mac tests. */
#ifndef PADSENSE_H
#define PADSENSE_H
#include <math.h>
#include <stdint.h>

/* tables at 0x931410 (+0x28 / +0x68 / +0xa8) */
static const int16_t PADSENSE_THR[16] = {133, 114, 95, 76, 57, 38, 19, 0, -19, -38, -57, -76, -95, -114, -133, -152};
static const int16_t PADSENSE_SENS[16] = {112, 84, 56, 28, 0, -28, -56, -84, -112, -140, -168, -196, -224, -252, -280, -308};
static const double PADSENSE_CURVE[6] = {1.59, 1.26, 1.0, 0.79, 0.63, 0.5};    /* curve -2..3; -3 (Hard 3) = 2.0 */

typedef struct {
    uint16_t vhist, chist;     /* value / contact history bits (newest = bit 0) */
    uint32_t ohist;            /* on history */
    uint16_t first;            /* value of the first nonzero frame */
    uint16_t value;            /* last reported value 0..1023 */
    uint16_t hold_on, hold_off;
    uint8_t on;
} padsense_t;

typedef struct { int calib; int curve, threshold, sensitivity; } padsense_cfg_t;   /* calib = CALIB_VALUE_PADn */

/* 1. calibrated level (knee calib -> 242, 874 -> 874) */
static inline int padsense_level(int p, int k)
{
    if (k < 0) k = 0;
    if (p < k) return k > 0 ? 242 * p / k : 0;
    return 242 + (int)(((unsigned)(p - k) * 632u + (unsigned)((874 - k) >> 1)) / (unsigned)(k < 874 ? 874 - k : 516));
}

/* window bottom / top for the settings (and the release level) */
static inline void padsense_window(int thr, int sens, int *lo_out, int *hi_out)
{
    int ti = 16 - thr, si = sens - 1, lo, hi, hi2;
    ti = ti < 0 ? 0 : ti > 15 ? 15 : ti;
    si = si < 0 ? 0 : si > 15 ? 15 : si;
    lo = 242 + PADSENSE_THR[ti];
    hi = 758 + PADSENSE_SENS[si];
    if (lo > 1006) { lo = 1007; hi2 = 1023; }
    else if (lo < 62) { lo = 61; hi2 = 77; }
    else hi2 = lo + 16;
    if (hi < hi2) hi = hi2;
    if (hi > 1022) hi = 1023;
    if (hi < lo) lo = hi;
    *lo_out = lo; *hi_out = hi;
}

/* 2. shaped value 0..1023 for a calibrated level */
static inline int padsense_shape(int v, int lo, int hi, int curve)
{
    int w = hi - lo, c, u;
    double a, s, e;
    float r;
    if (w <= 0) return 0;
    c = v < lo ? lo : v > hi ? hi : v;
    u = ((c - lo) * 1023 + (w >> 1)) / w;
    a = ((double)(u & 0xffff) / 1023.0 + 1.0) * 0.5;
    s = (a * a * a * a * a - 0.03125) * (32.0 / 31.0);
    e = (unsigned)(curve + 2) <= 5u ? PADSENSE_CURVE[curve + 2] : 2.0;
    r = powf((float)s, (float)e);
    return (int)((double)r * 1023.0 + 0.5) & 0xffff;
}

/* velocity 1..127 of a press value (FUN_001e6778) */
static inline int padsense_velocity(int value) { return (value * 127 + 1016) / 1023; }

/* 3. one RX frame (the press state machine of 0x55b730, branch for branch). p = pressure word, contact = contact word.
 * Returns 1 when the on/off state changed (s->on; *value_out is then the press value); *value_out = the value now
 * (0..1023, the pressure stock reports while held). */
static inline int padsense_frame(padsense_t *s, const padsense_cfg_t *cfg, int p, int contact, int *value_out)
{
    int lo, hi, v = padsense_level(p, cfg->calib), val, cur, r12 = 0, r0, on, changed = 0;
    unsigned h;
    padsense_window(cfg->threshold, cfg->sensitivity, &lo, &hi);
    val = padsense_shape(v, lo, hi, cfg->curve);
    s->chist = (uint16_t)(s->chist << 1 | ((uint16_t)(contact - 60) <= 0xffc2u ? 1u : 0u));
    s->vhist = (uint16_t)(s->vhist << 1 | (val != 0 ? 1u : 0u));
    if (s->on) {
        if (s->vhist & 1) cur = 1;
        else {
            int rel = (lo * 77 + 50) / 100;
            if (rel < 60) rel = 60;
            cur = v >= rel;
            val = cur;                                  /* held by the release level: value 1 */
        }
    } else {
        h = s->vhist & 3;
        if (h == 1) { s->first = (uint16_t)val; cur = 0; }
        else cur = h != 0 && (s->chist & 3) != 0;
    }
    s->ohist = s->ohist << 1 | (unsigned)cur;
    if ((s->ohist & 3) == 1) { s->hold_on = 4; r12 = 1; s->ohist |= 1; }
    else if (s->hold_on) { s->hold_on--; r12 = s->hold_on != 0; s->ohist |= 1; }
    h = s->ohist & 3;
    if (h == 2) { s->hold_off = 2; r0 = 1; }
    else if (s->hold_off) { s->hold_off--; r0 = s->hold_off != 0; }
    else r0 = 0;
    on = (int)(s->ohist & 1) | r12 | r0;
    if (!on) val = 0;
    else if (val == 0) val = 1;
    if (on != s->on) {
        if (on && val < s->first) val = s->first;
        s->on = (uint8_t)on;
        changed = 1;
    }
    s->value = (uint16_t)val;
    *value_out = val;
    return changed;
}
#endif
