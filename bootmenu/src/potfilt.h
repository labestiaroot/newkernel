/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [phonesknob] The output-volume pot (panel RX bytes 40-41, our pots[1], NOT inverted) and [potfeel] the HP CUTOFF pot's
 * input filter (bytes 42-43, inverted), as stock 1.60 reads them, plus our deliberate fixes at the volume's bottom stop.
 * Stock (Ghidra, behaviour only): UIInputManager analog controls (input_frame_dispatch 0x55767c -> 0x55ef10, once per
 * RX frame = every 3 ms): raw word clamped 0..1023 -> input filter 0x553f20 (set up in 0x559d8c: 4 history words,
 * factor 1/5; threshold 3 for controls 0 / 1, 0 for control 2) -> calibration table (0x55effc+0x30, flag 1 for controls
 * 0 / 1, 0 for control 2) -> the listeners when the result changed.
 *  - filter: a new value within `threshold` counts of the previous accepted one is replaced by it (jitter hold); the
 *    output is the truncated mean of that value and the 4 accepted values before it (5 taps). The held value is pushed
 *    into the history, so the mean converges in 4 frames - onto the last ACCEPTED reading, up to 3 counts off the knob.
 *  - calibration: round((v - 3) * 1023 / 1017) clamped 0..1023 (all 1024 stock entries match): 0..3 -> 0, the top
 *    4 counts -> 1023. 0 = the "mute all" level of mix/OutVol.h.
 * [potfeel] Why ours differs (unit 2026-12-02, "headphones still coming out at zero"): the bottom stop rests at raw 1..3
 * and the last accepted reading on the way down can be 4..6 (the final approach is slow, steps <= 3 are held), so the
 * level stays 1..2 (-44 dB on PHONES, MAIN not gated) for as long as the knob sits there - our log caught "raw 3 level 1"
 * and "raw 3 level 2" steady. Stock's filter is identical (decode above) and has the same flaw - emulator 2026-12-02,
 * stock 1.60, mastress pad hits, `event main_out value N`: 40 -> 6 -> 3 = MAIN keeps playing at 3 (held at 6 = level 3),
 * 40 -> 7 -> 3 = MAIN silent; ours: 6 and 3 both silent (MAIN + PHONES exactly 0). Ours:
 *  - BOTTOM SNAP: raw <= POT_LO (8) = level 0 at once (no mean, no hold); leaving needs raw >= POT_HI (14): the gap is
 *    wider than the pot's rest jitter (logs: at most 4 counts peak to peak), so the MAIN gate never chatters. A pot
 *    whose stop only reaches raw 4..8 still mutes. Levels 1..10 (-44 .. -42.6 dB) are given up for it.
 *  - RE-CENTRE: at rest (the last POT_RC (8) readings, 24 ms, all inside the hold band) when their mean is 2+ counts
 *    away from the held value, the held value
 *    becomes that mean (an unbiased estimate: at rest with the unit's +-2 jitter it sits within ~0.5 count of the knob,
 *    so it never fires there, and when it fires it moves the hold TOWARDS the centre). The level then lands on the
 *    knob's real position ~30 ms after it stops instead of staying up to 3 counts off.
 *  - start: stock's history starts at zeros (the level climbs over 5 frames from 0, MAIN + PHONES muted until the first
 *    frame); ours seeds the history with the first frame (no dip) and is x1 until then.
 * Plain C, no state outside the struct: tools/mixbus_test.cpp checks it. */
#ifndef SP16_POTFILT_H
#define SP16_POTFILT_H

#define POT_LO 8         /* [potfeel] raw at / below = level 0 (MAIN + PHONES muted) */
#define POT_HI 14        /* [potfeel] raw at / above leaves the mute */
#define POT_RC 8         /* [potfeel] re-centre window: the mean of the last 8 raw readings (24 ms) */

typedef struct { int n; int hist[4]; int mute, rc[POT_RC], rc_i, rc_sum, rc_held; } potfilt_t;   /* n = 0: no frame yet */

static inline int potfilt_cal(int v)
{
    int c;
    if (v < 0) v = 0;
    if (v > 1023) v = 1023;
    c = ((v - 3) * 2046 + 1017) / 2034;            /* round((v - 3) * 1023 / 1017), v >= 3 */
    if (v < 3) c = 0;
    return c < 0 ? 0 : c > 1023 ? 1023 : c;
}

static inline void potfilt_seed(potfilt_t *f, int raw)
{
    int i;
    for (i = 0; i < 4; i++) f->hist[i] = raw;
    for (i = 0; i < POT_RC; i++) f->rc[i] = raw;
    f->n = 1; f->rc_i = 0; f->rc_sum = raw * POT_RC; f->rc_held = 0;
}

/* stock's 5-tap mean with a jitter hold of `thr` counts (0 = none) + our re-centre; returns the mean, uncalibrated */
static inline int potfilt_mean(potfilt_t *f, int raw, int thr)
{
    int i, sum, d;
    if (f->n == 0) potfilt_seed(f, raw);
    f->rc_sum += raw - f->rc[f->rc_i];                        /* [potfeel] the last POT_RC raw readings */
    f->rc[f->rc_i] = raw;
    f->rc_i = (f->rc_i + 1) % POT_RC;
    d = raw - f->hist[3];
    if (thr > 0 && d >= -thr && d <= thr) {
        const int off = f->rc_sum - f->hist[3] * POT_RC;      /* [potfeel] re-centre: at rest (the whole window */
        if (++f->rc_held >= POT_RC && (off >= 2 * POT_RC || off <= -2 * POT_RC)) {   /* held) and their mean 2+ off */
            raw = (2 * f->rc_sum + POT_RC) / (2 * POT_RC);    /* round(mean) */
            f->rc_held = 0;
        }
        else raw = f->hist[3];
    }
    else f->rc_held = 0;
    sum = raw;
    for (i = 0; i < 4; i++) sum += f->hist[i];
    for (i = 0; i < 3; i++) f->hist[i] = f->hist[i + 1];
    f->hist[3] = raw;
    return sum / 5;
}

/* one RX frame's raw word (output-volume pot) -> the calibrated level 0..1023 */
static inline int potfilt_frame(potfilt_t *f, int raw)
{
    if (raw < 0) raw = 0;
    if (raw > 1023) raw = 1023;
    if (f->n == 0) { potfilt_seed(f, raw); f->mute = raw <= POT_LO; }
    if (f->mute) {                                            /* [potfeel] bottom snap, hysteresis */
        if (raw < POT_HI) return 0;
        f->mute = 0;
        potfilt_seed(f, raw);                                 /* leave at the knob's level, no climb from 0 */
    }
    else if (raw <= POT_LO) { f->mute = 1; return 0; }
    return potfilt_cal(potfilt_mean(f, raw, 3));
}

/* [potfeel] HP CUTOFF (control 2): the already-inverted word -> stock's plain 5-tap mean (threshold 0, no calibration);
 * seeded with the first frame like the volume */
static inline int potfilt_hp(potfilt_t *f, int v)
{
    if (v < 0) v = 0;
    if (v > 1023) v = 1023;
    return potfilt_mean(f, v, 0);
}
#endif
