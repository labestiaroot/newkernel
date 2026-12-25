/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [plat] stock backend of plat_panel.h: Pioneer's /dev/subucom_spi0.1 (panel) and /dev/cdc_spi2.0 (touch strip).
 * Moved unchanged from src/panel.c (same devices, ioctls, order, pacing and messages).
 * The driver runs the 3 ms cyclic exchange itself: the app configures it (bpw 32, endian 1, rx 128, interval 3, timer
 * on), reads one RX frame per tick and sends TX frames with IOC_MESSAGE_1.
 * [unitfix] RX pacing as stock: stock's panel_reader_thread 0x56d66c never calls read() blind; it sleeps in
 * epoll_wait(-1) on the panel fd, the touch-strip fd and a socketpair (EPOLLIN) and reads one frame per wake. On the
 * unit our plain read() did NOT block (run 2026-11-27: sp16-panel_rx and sp16-strip state R, ~100 % CPU each, the
 * FIFO 72 one starved panel_tx / strip / MIDI on core 2). Now both readers wait in poll() (100 ms timeout) and a
 * read that returns sooner than 1.5 ms after the previous one is paced to the 3 ms frame clock (clock_nanosleep), so
 * even a driver whose poll is always ready cannot make a reader spin. */
#ifndef SP16_PLAT_PANEL_STOCK_H
#define SP16_PLAT_PANEL_STOCK_H
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifndef PANEL_DEV                                       /* [unitfix] tools/panel_pace_test points these at /dev/zero */
#define PANEL_DEV "/dev/subucom_spi0.1"
#endif
#ifndef STRIP_DEV
#define STRIP_DEV "/dev/cdc_spi2.0"
#endif
#define PLAT_PANEL_DEV PANEL_DEV                        /* the device names, for the start-up check (PreTest.h) */
#define PLAT_STRIP_DEV STRIP_DEV
#define IOC_MESSAGE_1  0x40107000UL
#define IOC_WR_TIMER   0x40017001UL
#define IOC_WR_INTERVAL 0x40047002UL
#define IOC_WR_BPW     0x40027003UL
#define IOC_WR_RXBYTES 0x40047004UL
#define IOC_WR_ENDIAN  0x40017009UL

struct plat_spi_msg { uint8_t multi_id, reserved, part_id, part_num; uint32_t bytes; uint64_t tx_buf; };

static inline double plat_panel_mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }
static inline void plat_panel_sleep_until_s(double at)
{
    struct timespec t;
    t.tv_sec = (time_t)at; t.tv_nsec = (long)((at - (double)t.tv_sec) * 1e9);
    if (t.tv_nsec >= 1000000000L) { t.tv_sec++; t.tv_nsec -= 1000000000L; }
#ifdef __APPLE__                                                     /* Mac tests: no clock_nanosleep */
    { const double d = at - plat_panel_mono_s(); if (d > 0) usleep((useconds_t)(d * 1e6)); (void)t; }
#else
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {}
#endif
}
/* wait for one read on fd: poll (100 ms), read, then pace. Returns the read's result (-1 + errno, or bytes). */
static inline ssize_t plat_panel_paced_read(int fd, void *buf, size_t len, plat_rd_stats_t *st)
{
    struct pollfd pf;
    ssize_t n;
    int r;
    double now;
    pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
    r = poll(&pf, 1, 100);
    if (r == 0) { st->timeouts++; return 0; }
    if (r < 0) { if (errno != EINTR) { st->errors++; usleep(3000); } return -1; }
    n = read(fd, buf, len);
    st->reads++;
    now = plat_panel_mono_s();
    if (n <= 0) { st->errors++; usleep(3000); now = plat_panel_mono_s(); }          /* error / nothing: never spin */
    else if (now - st->last < 0.0015) { st->paced++; plat_panel_sleep_until_s(st->last + 0.003); now = plat_panel_mono_s(); }
    st->last = now;
    return n;
}

/* [unitfix] stock's config pattern (CdcImpl_open_cdc 0x384364, PanelMicon_open_subucom 0x384c00, cfg_4 / cfg_9):
 * read each setting (_IOR twin of the _IOW code) and write it only when it differs - the driver refuses writes with
 * EBUSY while its timer runs (the unit logged "strip bpw / rx bytes: Device or resource busy": the timer was still on
 * from the previous app). Returns 0 = as wanted. */
static inline int plat_panel_cfg_get_set(int fd, unsigned long wr, uint32_t want, int size, const char *what)
{
    const unsigned long rd = (wr & ~0xc0000000UL) | 0x80000000UL;
    uint32_t cur = 0;
    union { uint8_t b; uint16_t h; uint32_t w; } v;
    if (ioctl(fd, rd, &cur) == 0) {
        const uint32_t c = size == 1 ? (cur & 0xff) : size == 2 ? (cur & 0xffff) : cur;
        if (c == want) return 0;
    }
    memset(&v, 0, sizeof v);
    if (size == 1) v.b = (uint8_t)want; else if (size == 2) v.h = (uint16_t)want; else v.w = want;
    if (ioctl(fd, wr, &v) < 0) { fprintf(stderr, "[sp16-mod] app: %s: %s\n", what, strerror(errno)); return -1; }
    return 0;
}

static inline int plat_panel_open(void)
{
    uint8_t off = 0, on = 1, endian = 1;
    uint16_t bpw = 32;
    uint32_t rx = 128, interval = 3;
    const int fd = open(PANEL_DEV, O_RDWR);
    if (fd < 0) { perror("[sp16-mod] app: open panel"); return -1; }
    ioctl(fd, IOC_WR_TIMER, &off);                       /* config ioctls fail with EBUSY while the timer runs */
    if (ioctl(fd, IOC_WR_BPW, &bpw) < 0) perror("[sp16-mod] app: panel bpw");
    ioctl(fd, IOC_WR_ENDIAN, &endian);
    if (ioctl(fd, IOC_WR_RXBYTES, &rx) < 0) perror("[sp16-mod] app: panel rx bytes");
    if (ioctl(fd, IOC_WR_INTERVAL, &interval) < 0) perror("[sp16-mod] app: panel interval");
    ioctl(fd, IOC_WR_TIMER, &on);                        /* timer first: starting it clears the TX buffers */
    return fd;
}

static inline ssize_t plat_panel_read(int h, uint8_t *buf, size_t len, plat_rd_stats_t *st) { return plat_panel_paced_read(h, buf, len, st); }

static inline int plat_panel_send(int h, uint8_t *frame)
{
    struct plat_spi_msg m;
    memset(&m, 0, sizeof m);
    m.part_num = 1; m.bytes = 128; m.tx_buf = (uint64_t)(uintptr_t)frame;
    return ioctl(h, IOC_MESSAGE_1, &m);
}

static inline void plat_panel_stop(int h) { uint8_t off = 0; ioctl(h, IOC_WR_TIMER, &off); }

static inline void plat_panel_arm_standby(int h, unsigned magic) { (void)h; (void)magic; }   /* nothing on stock */

/* [tracktypes] touch strip: /dev/cdc_spi2.0, 4-byte frames (stock CdcImpl_open_cdc 0x384364: bpw 32, rx 4, interval 3,
 * timer on). The driver delivers a frame on change only. */
static inline int plat_strip_open(void)
{
    int fd = open(STRIP_DEV, O_RDWR);
    if (fd < 0) { perror("[sp16-mod] app: open touch strip"); return -1; }
    plat_panel_cfg_get_set(fd, IOC_WR_BPW, 32, 2, "strip bpw");
    plat_panel_cfg_get_set(fd, IOC_WR_RXBYTES, 4, 4, "strip rx bytes");
    plat_panel_cfg_get_set(fd, IOC_WR_INTERVAL, 3, 4, "strip interval");
    if (plat_panel_cfg_get_set(fd, IOC_WR_TIMER, 1, 1, "strip timer") < 0) { close(fd); return -1; }
    return fd;
}

static inline ssize_t plat_strip_read(int h, uint8_t *buf, size_t len, plat_rd_stats_t *st) { return plat_panel_paced_read(h, buf, len, st); }

static inline void plat_strip_stop(int h) { uint8_t off = 0; ioctl(h, IOC_WR_TIMER, &off); }

#endif
