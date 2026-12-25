/* Ember16 boot: the input rule of the 5 s countdown ("press any button for the menu"). Pure C, no panel access, so
 * the Mac test (tools/notice_gate_test.c) runs the same code as the unit.
 *
 * Why (unit logs 2026-12-18..20): every countdown ever run was cancelled ~23 ms after it began by "notice: touch: the
 * menu", with nobody touching the screen. The old check counted ANY non-zero raw touch value as a touch, and the
 * panel's idle frames are not 0,0 (about 4,3 on our unit: juce/app/TouchCal.h). The rule now:
 *   - the first NG_GRACE_MS: nothing counts; what comes in is only drained (stale knob turns and pad hits, a button or
 *     finger still down from before the countdown);
 *   - a touch counts only as a press: a raw reading inside 10..1000 on both axes (stock's own validity window, as
 *     TouchCal.h plausible()) for NG_TOUCH_RUN frames in a row, and only after the panel read untouched at least once
 *     since the countdown began and after the grace time (a finger held from before, or put down in the grace time,
 *     is not a new press until it is lifted);
 *   - buttons count on a down edge only (pressed now, not pressed before); knobs and pad hits after the grace time.
 */
#ifndef EMBER16_NOTICE_GATE_H
#define EMBER16_NOTICE_GATE_H

#define NG_GRACE_MS 300
#define NG_TOUCH_RUN 4

typedef struct {
    long t0;                 /* the countdown's start (ms) */
    int run;                 /* pressed touch frames in a row */
    int idle_seen;           /* an untouched frame since t0 */
    int first_x, first_y;    /* the first raw reading (logged: what "idle" reads on this unit) */
    int have_first;
    int last_x, last_y;      /* the last raw reading */
} ng_t;

static inline void ng_start(ng_t *g, long now_ms)
{
    g->t0 = now_ms; g->run = 0; g->idle_seen = 0; g->have_first = 0;
    g->first_x = g->first_y = g->last_x = g->last_y = 0;
}
static inline int ng_in_grace(const ng_t *g, long now_ms) { return now_ms - g->t0 < NG_GRACE_MS; }
static inline int ng_touch_pressed(int rx, int ry) { return rx >= 10 && rx <= 1000 && ry >= 10 && ry <= 1000; }

/* one raw touch frame; 1 = a real press (cancel the countdown) */
static inline int ng_touch(ng_t *g, long now_ms, int rx, int ry)
{
    if (!g->have_first) { g->first_x = rx; g->first_y = ry; g->have_first = 1; }
    g->last_x = rx; g->last_y = ry;
    if (!ng_touch_pressed(rx, ry)) { g->run = 0; g->idle_seen = 1; return 0; }
    if (ng_in_grace(g, now_ms)) { g->run = 0; g->idle_seen = 0; return 0; }   /* down in the grace time: as held */
    if (!g->idle_seen) { g->run = 0; return 0; }
    return ++g->run >= NG_TOUCH_RUN;
}

/* one button: 1 = a down edge after the grace time. *base = "held since before" (cleared once it reads up) */
static inline int ng_button(const ng_t *g, long now_ms, int down, unsigned char *base)
{
    if (!down) { *base = 0; return 0; }
    if (*base) return 0;
    if (ng_in_grace(g, now_ms)) { *base = 1; return 0; }    /* pressed during the grace time: treated as held */
    return 1;
}
#endif
