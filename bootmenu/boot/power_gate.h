// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 the EMBER16 authors
/* The POWER button in the menu. Its bit reads 1 all the time and 0 while pressed (the emulator reads 0 always), so the
 * level seen for the first second is "released" and only the other level, held 50 ms, is a press: a button that is
 * still down from switching the unit on, or a bit that never changes, does nothing. The same rule as the app's
 * sys::PowerButton (juce/app/SystemRules.h). Tested by tools/power_gate_test.c. */
#ifndef POWER_GATE_H
#define POWER_GATE_H
typedef struct { int idle, last, pressed; long since; } pg_t;
static inline void pg_start(pg_t *g) { g->idle = g->last = -1; g->pressed = 0; g->since = 0; }
static inline int pg_feed(pg_t *g, int bit, long now)        /* 1 = pressed now (once per press) */
{
    bit = bit != 0;
    if (bit != g->last) { g->last = bit; g->since = now; }
    if (g->idle < 0) { if (now - g->since >= 1000) g->idle = bit; return 0; }
    if (now - g->since < 50) return 0;
    if (bit == g->idle) { g->pressed = 0; return 0; }
    if (g->pressed) return 0;
    g->pressed = 1;
    return 1;
}
#endif
