/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [tidy3] Stock encoder acceleration (EP085_Main_R input_rotary_update 0x55c354, state from input_rotary_ctor 0x55c0a0,
 * table 0x55c920; called by input_frame_dispatch 0x55767c once per panel RX frame for the selector and the six
 * knobs, every frame, also with no movement). Our own code; the rule:
 *  - idle: the first detent passes through as it is and starts a burst;
 *  - in a burst (same direction): four windows of 32 / 24 / 16 / 8 frames sum the movement; each full window adds
 *    (N / 4) x its sum to a speed accumulator; each full 8-frame window emits its sum, multiplied when the sum is
 *    2 (x2), 3 (x4..x21) or more (x6..x61) by the speed level of the accumulator (>= 1000 / 300 / 200 / 100 / 60 / 0);
 *  - every 48 frames the accumulator halves (under 32: cleared, burst over); a turn the other way ends the burst
 *    (that detent passes through and starts a new one).
 * Stock delivers the result to every page's didChangeEncoderValue (observer vtable slot 0x10, e.g. 0x888190). */
#ifndef ENCACCEL_H
#define ENCACCEL_H
#include <math.h>
typedef struct { int active, frames, acc, cnt[4], sum[4]; } encaccel_t;

static inline int encaccel_frame(encaccel_t *e, int d)
{
    static const int N[4] = {32, 24, 16, 8};
    static const int T[6] = {1000, 300, 200, 100, 60, 0}, M3[6] = {21, 13, 11, 8, 6, 4}, M4[6] = {61, 21, 13, 10, 8, 6};
    int out = 0, w, s = 0, full = 0, a, lv;
    if (e->active) {
        if (e->acc * d >= 0) {
            for (w = 0; w < 4; w++) {
                if (e->cnt[w] < N[w]) { e->cnt[w]++; e->sum[w] += d; }
                if (e->cnt[w] == N[w]) {
                    const int add = N[w] / 4 * e->sum[w];
                    if (w == 3) { s = e->sum[w]; full = 1; }
                    e->acc += add ? add : e->sum[w];
                    e->cnt[w] = e->sum[w] = 0;
                }
            }
            a = e->acc < 0 ? -e->acc : e->acc;
            for (lv = 0; lv < 5 && a < T[lv]; lv++) {}
            if (full) {
                const int m = s < 0 ? -s : s;
                out = m == 2 ? 2 * s : m == 3 ? M3[lv] * s : m > 3 ? M4[lv] * s : s;
            }
            if (++e->frames == 48) {
                e->frames = 0;
                if (a < 32) { e->acc = 0; e->active = 0; }
                else if ((e->acc >>= 1) == 0) e->active = 0;
            }
            return out;
        }
        e->active = 0;
    }
    if (d != 0) {
        int k;
        e->frames = 0; e->acc = 0; e->active = 1;
        for (k = 0; k < 4; k++) e->cnt[k] = e->sum[k] = 0;
        out = d;
    }
    return out;
}
/* [knobfiles] stock's frame-position knob step: one unit of the accelerated value above moves
 * round(5 x shown frames / w) frames (5 pixels of the shown waveform; the span in whole frames first; to nearest, as
 * stock's 1.5 x 2^52 trick); SHIFT (fine) = 1 frame. w = 581 PLAYBACK (EP085_Main_R 0x2b7788 / 0x2b7768), 541 SAMPLING
 * (0x2b7fe0 / 0x2b7fc0), 580 SET SLICE (0x2b8278). */
static inline long long encaccel_pos_step(double shown_frames, double w, int fine)
{
    long long st;
    if (fine) return 1;
    st = (long long)nearbyint(5.0 * (double)llround(shown_frames) / w);
    return st < 1 ? 1 : st;
}
#endif
