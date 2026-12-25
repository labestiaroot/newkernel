/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [plat] Display (sp16_hal_display.h): the framebuffer devices, whether a GPU driver is there, the LCD backlight.
 * The GL surface itself has its own interface, src/gpufb.h; src/gpufb.c is its stock implementation (Vivante fb GL,
 * dlopened, fb1 overlay through the i.MX mxcfb ioctls) and B5 adds the mainline one (GBM + etnaviv) beside it. The
 * software path is JUCE's X11 peer on the stock Xfbdev server (DISPLAY from the environment): nothing to move here.
 * Handles are ints (-1 = none). See src/plat/plat.h for the backend switch. */
#ifndef SP16_PLAT_DISPLAY_H
#define SP16_PLAT_DISPLAY_H
#include "plat.h"

/* open framebuffer N (0 = main plane, 1 = overlay plane) with open(2) flags; fd or -1 (errno) */
static inline int plat_display_fb_open(int fb, int mode);

/* backlight: open (handle or -1), set one raw level (0 = done, else failed), close */
static inline int plat_display_backlight_open(void);
static inline int plat_display_backlight_set(int h, int raw);
static inline void plat_display_backlight_close(int h);

/* [ember16-612] software present (no X server): the app paints into memory and copies the changed rectangles to the
 * screen itself (juce/app/FbView.h). PLAT_DISPLAY_SW_PRESENT 1 = this backend has it (mainline: /dev/fb0 of the DRM
 * fbdev emulation); 0 = stock, where the software path is JUCE's X11 window on Xfbdev (PLAT_DISPLAY_X11 1). */
#include <stddef.h>
#include <stdint.h>
typedef struct {
    int fd, tty, w, h, bpp, stride;                     /* tty: the console put in graphics mode (-1 = none) */
    unsigned roff, rlen, goff, glen, boff, blen;
    uint8_t *mem; size_t len;
    char desc[128];
#if !SP16_PLAT_STOCK
    /* [display-612] page flipping (mainline only, so the stock build stays byte-identical). mem = the page being drawn;
     * nbuf 1 = mem is the picture on the LCD (single buffer), 2 = mem is the hidden page and plat_display_sw_present()
     * shows it at the next vertical blank. kind: PLAT_SW_KMS (DRM dumb buffers + page flip), PLAT_SW_PAN (fb0 two
     * pages tall, FBIOPAN_DISPLAY), PLAT_SW_SINGLE (fb0, one page). stale[i]: the box (x0, y0, x1, y1; empty when
     * x1 <= x0) page i still lacks.
     * [fb612] stale[i] is a short list of boxes (PLAT_SW_STALE_N), not one: far-apart changes (the HOME meter at the right
     * edge + the dock at the bottom) no longer make one box over most of the screen. */
    int kind, nbuf, back, pending, shown;
    uint8_t *page[2];
    int stale[2][8][4];
    int drm;
    uint32_t crtc, conn, kfb[2], khandle[2];
    size_t klen[2];
    unsigned char kmode[68];                             /* struct drm_mode_modeinfo of the mode on the LCD */
    int kmodeset;                                        /* 1 = the first present sets the mode (CRTC was off) */
    unsigned long flips, busy;                           /* pages shown; ticks that found a flip still pending */
    unsigned long lost;                                  /* flips whose event never came (taken as done after 100 ms) */
    long long flip_ms;                                   /* when the pending flip was asked for (CLOCK_MONOTONIC) */
#endif
} plat_sw_screen_t;
static inline int plat_display_sw_open(plat_sw_screen_t *s, char *err, size_t len);    /* 0 = ok */
/* copy w x h pixels (0xAARRGGBB, src_stride in pixels) to the screen at x, y (clipped) */
static inline void plat_display_sw_put(plat_sw_screen_t *s, const uint32_t *argb, int src_stride, int x, int y, int w, int h);
static inline void plat_display_sw_close(plat_sw_screen_t *s);
#if !SP16_PLAT_STOCK
static inline int plat_display_sw_ready(plat_sw_screen_t *s);      /* 1 = s->mem may be drawn (no flip pending) */
static inline int plat_display_sw_present(plat_sw_screen_t *s);    /* show the page drawn (nbuf 2); 0 = ok */
#endif

/* PLAT_DISPLAY_GPU_BACKEND: 1 = gpufb.c can drive this kernel's GPU; PLAT_GPU_DEV: the GPU driver's device (its
 * presence = GPU GRAPHICS may be tried); PLAT_GPU_POOL_PARAM: the driver's reserved memory pool (diagnostics, may be
 * absent); PLAT_BACKLIGHT_DEV: named in the log */
#if SP16_PLAT_STOCK
#include "stock/plat_display_stock.h"
#else
#include "mainline/plat_display_mainline.h"
#endif
#endif
