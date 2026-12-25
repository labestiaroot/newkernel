/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [gpu] Our own loader for the unit's Vivante GC2000 framebuffer GL driver (stock 1.60 rootfs: /usr/lib/libGAL-fb.so,
 * libEGL-fb.so, libGLESv2-fb.so.2.0.0 - one driver flavour per process, never mixed), the fb set-up (fb0 main plane
 * or fb1 overlay plane, RGB565) and EGL 1.4 on it. No GL library is linked: everything is resolved with dlopen / dlsym.
 * All calls except gpufb_restore_screen / gpufb_fb_info / gpufb_temp_mc must stay on one thread (the GL thread). */
#ifndef SP16_GPUFB_H
#define SP16_GPUFB_H
#include <stdint.h>
#include "glapi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gpufb gpufb_t;

typedef struct {
    int fb;                    /* 0 = /dev/fb0 (main plane, X's), 1 = /dev/fb1 (overlay plane over it) */
    int multi;                 /* FB_MULTI_BUFFER given to the driver */
    int w, h;                  /* window surface size */
    int egl_major, egl_minor;
    int ext_buffer_age;        /* EGL_EXT_buffer_age */
    int preserved_config;      /* a config with EGL_SWAP_BEHAVIOR_PRESERVED_BIT exists */
    int swap_interval_ok;
    int r, g, b, a;            /* the chosen config's bits */
    char libs[160];            /* what was loaded */
    char egl_vendor[64], egl_version[64];
    char egl_ext[512];
    char fbvar[200];           /* the fb's var info after our set-up */
} gpufb_info_t;

int gpufb_open(gpufb_t **out, int fb, gpufb_info_t *info, gl_api_t *api, char *err, int errn);
int gpufb_swap(gpufb_t *f);                 /* 0 ok, else the EGL error */
int gpufb_age(gpufb_t *f);                  /* EGL_BUFFER_AGE_EXT of the back buffer, 0 = unknown */
void gpufb_close(gpufb_t *f);               /* EGL down, then the screen back as it was (gpufb_restore_screen) */

/* [gpu] TEST ONLY (the emulator, which has no GPU): a stand-in driver whose GL calls do nothing and whose swap waits
 * 16 ms, so the whole app path (builder, GL thread, damage, pacing, fallback) runs. mode: "ok", "error N" (glGetError
 * reports GL_OUT_OF_MEMORY from the N-th draw on), "hang N" (the N-th swap never returns). */
int gpufb_open_stub(gpufb_t **out, const char *mode, gpufb_info_t *info, gl_api_t *api);

/* [splash] without EGL: fb1 set up like the GPU path, shown, buffer 0 mapped (RGB565). -1 = no splash. Close leaves the
 * picture on screen (the GPU path draws over it; X mode: gpufb_restore_screen(1) hides it). */
int gpufb_splash_open(uint16_t **px, int *stride_px, int *buffers, char *err, int errn);   /* buffers: 1 or 2 mapped */
void gpufb_splash_close(int fd, uint16_t *px, int stride_px, int buffers);
/* [splash] called by gpufb_open once EGL is up (the driver clears the plane then; nothing is shown until the first
 * swap, ~1.7 s later after the atlas): the splash puts its last frame back. NULL = none. GL thread. */
extern void (*gpufb_after_open)(int fb);

/* without EGL (any thread / process): fb1 blanked (the X picture on fb0 shows again), fb0 panned back to buffer 0 */
int gpufb_restore_screen(int fb);
/* the 16-bit pixel the panel shows now at x, y of /dev/fbN (the buffer at the current pan offset); -1 = no access */
int gpufb_read_visible(int fb, int x, int y);
void gpufb_fb_info(int fb, char *out, int n);   /* "fb1 800x480 virt 800x960 16bpp off 0,480 line 1600 mem 1536000" */
int gpufb_temp_mc(void);                    /* the first /sys/class/thermal zone in milli-degrees C, -1 = none */

/* The probe (run in a fresh process: `app --gpu-probe N`): open fb N, draw two frames of known colours through the
 * real back end (gles.c), read the panel's buffer back after each swap, close. 0 = the GPU path shows pixels. */
int gpufb_probe(int fb, char *line, int n);

#ifdef __cplusplus
}
#endif
#endif
