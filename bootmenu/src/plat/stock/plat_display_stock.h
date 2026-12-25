/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [plat] stock backend of plat_display.h: /dev/fbN (i.MX IPU, fb1 = overlay), Vivante galcore, Pioneer's
 * /dev/backlight (ioctl 0x40047000 with the raw level; stock backlight_set_level 0x562be8). Moved unchanged from
 * src/gpufb.c, juce/app/Main.cpp, juce/app/SceneLoader.h and juce/app/System.h. */
#ifndef SP16_PLAT_DISPLAY_STOCK_H
#define SP16_PLAT_DISPLAY_STOCK_H
#include <fcntl.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define PLAT_DISPLAY_GPU_BACKEND 1
#define PLAT_GPU_DEV "/dev/galcore"
#define PLAT_GPU_POOL_PARAM "/sys/module/galcore/parameters/contiguousSize"
#define PLAT_BACKLIGHT_DEV "/dev/backlight"
#define PLAT_BACKLIGHT_IOC_SET 0x40047000UL

static inline int plat_display_fb_open(int fb, int mode)
{
    char path[32];
    snprintf(path, sizeof path, "/dev/fb%d", fb);
    return open(path, mode);
}

static inline int plat_display_backlight_open(void) { return open(PLAT_BACKLIGHT_DEV, O_RDWR); }
static inline int plat_display_backlight_set(int h, int raw) { return ioctl(h, PLAT_BACKLIGHT_IOC_SET, &raw); }
static inline void plat_display_backlight_close(int h) { close(h); }

/* [ember16-612] no software present on stock: the CPU path is JUCE's X11 window on Xfbdev */
#define PLAT_DISPLAY_SW_PRESENT 0
#define PLAT_DISPLAY_X11 1
static inline int plat_display_sw_open(plat_sw_screen_t *s, char *err, size_t len) { (void)s; if (len) snprintf(err, len, "stock: X11"); return -1; }
static inline void plat_display_sw_put(plat_sw_screen_t *s, const uint32_t *argb, int src_stride, int x, int y, int w, int h)
{ (void)s; (void)argb; (void)src_stride; (void)x; (void)y; (void)w; (void)h; }
static inline void plat_display_sw_close(plat_sw_screen_t *s) { (void)s; }

#endif
