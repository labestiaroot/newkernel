// SPDX-License-Identifier: GPL-2.0-only
/*
 * SP16_MUTE_TOOL helper for launch-kernel.sh:
 *
 *   panel-mute DEVICE < request
 *
 * Sends one 128-byte request to the front panel and succeeds once the panel
 * answers. The launcher builds the request for its board. The program is
 * static, since the stock userland has an older libc.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int64_t now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int fail(const char *what)
{
	fprintf(stderr, "panel-mute: %s: %s\n", what, strerror(errno));
	return 1;
}

/* The stock panel driver's settings and its one transfer request. */
#define PANEL_MESSAGE		_IOW('p', 0, struct panel_transfer)
#define PANEL_SET_TIMER		_IOW('p', 1, uint8_t)
#define PANEL_GET_TIMER		_IOR('p', 1, uint8_t)
#define PANEL_SET_INTERVAL	_IOW('p', 2, uint32_t)
#define PANEL_GET_INTERVAL	_IOR('p', 2, uint32_t)
#define PANEL_SET_BITS		_IOW('p', 3, uint16_t)
#define PANEL_GET_BITS		_IOR('p', 3, uint16_t)
#define PANEL_SET_BYTES		_IOW('p', 4, uint32_t)
#define PANEL_GET_BYTES		_IOR('p', 4, uint32_t)
#define PANEL_SET_ENDIAN	_IOW('p', 9, uint8_t)

#define FRAME_BYTES 128
#define FRAME_CRC 124

struct panel_transfer {
	uint8_t multi_id, reserved, part_id, part_num;
	uint32_t bytes;
	uint64_t tx_buf;
};

/* CRC-16/X-25 */
static uint16_t frame_crc(const uint8_t *frame)
{
	uint16_t crc = 0xffff;
	int i, bit;

	for (i = 0; i < FRAME_CRC; i++) {
		crc ^= frame[i];
		for (bit = 0; bit < 8; bit++)
			crc = crc >> 1 ^ (crc & 1 ? 0x8408 : 0);
	}
	return crc ^ 0xffff;
}

/* A link the stock software left running as wanted is not set up again. */
static int panel_link_runs(int fd)
{
	uint8_t timer = 0;
	uint16_t bits = 0;
	uint32_t bytes = 0, interval = 0;

	return !ioctl(fd, PANEL_GET_TIMER, &timer) && timer &&
	       !ioctl(fd, PANEL_GET_BITS, &bits) && bits == 32 &&
	       !ioctl(fd, PANEL_GET_BYTES, &bytes) && bytes == FRAME_BYTES &&
	       !ioctl(fd, PANEL_GET_INTERVAL, &interval) && interval == 2;
}

static int frame_valid(const uint8_t *frame)
{
	return (frame[FRAME_CRC] | frame[FRAME_CRC + 1] << 8) == frame_crc(frame);
}

/*
 * Read a frame that arrived since the last read. While the link runs, a plain
 * read returns the last frame again and again, even from a panel that stopped.
 * Only poll tells whether a transfer has completed since.
 */
static int new_frame(int fd, uint8_t *frame)
{
	struct pollfd ready = { .fd = fd, .events = POLLIN };

	return poll(&ready, 1, 0) == 1 && (ready.revents & POLLIN) &&
	       read(fd, frame, FRAME_BYTES) == FRAME_BYTES;
}

/*
 * The driver repeats the request until the new kernel resets it, so the link
 * stays on when this program ends. Sending only stores the request, so new
 * frames from the panel must show that the link really runs.
 */
static int mute(const char *path, const uint8_t *frame)
{
	struct panel_transfer transfer = {
		.part_num = 1,
		.bytes = FRAME_BYTES,
		.tx_buf = (uintptr_t)frame,
	};
	uint8_t on = 1, off = 0, endian = 1, reply[FRAME_BYTES];
	uint16_t bits = 32;
	uint32_t bytes = FRAME_BYTES, interval = 2;
	const struct timespec pause = { .tv_nsec = 2 * 1000 * 1000 };
	int64_t end;
	int fd, runs, frames = 0, valid = 0;

	fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return fail(path);
	runs = panel_link_runs(fd);
	if (!runs && (ioctl(fd, PANEL_SET_TIMER, &off) ||
		      ioctl(fd, PANEL_SET_BITS, &bits) ||
		      ioctl(fd, PANEL_SET_BYTES, &bytes) ||
		      ioctl(fd, PANEL_SET_INTERVAL, &interval)))
		return fail("panel link");
	if (ioctl(fd, PANEL_SET_ENDIAN, &endian) ||
	    ioctl(fd, PANEL_MESSAGE, &transfer) < 0 ||
	    (!runs && ioctl(fd, PANEL_SET_TIMER, &on)))
		return fail("panel link");

	/*
	 * A frame from before the request proves nothing. Neither does the next
	 * one, whose transfer may already have been under way.
	 */
	new_frame(fd, reply);
	for (end = now_ms() + 1000; now_ms() < end; nanosleep(&pause, NULL)) {
		if (!new_frame(fd, reply) || frames++ == 0)
			continue;
		if (reply[0] == 0x01 && frame_valid(reply) && ++valid == 3)
			return 0;
	}
	fprintf(stderr, "panel-mute: the panel does not answer\n");
	return 1;
}

int main(int argc, char **argv)
{
	uint8_t frame[FRAME_BYTES + 1];

	if (argc != 2) {
		fprintf(stderr, "usage: panel-mute DEVICE < request\n");
		return 2;
	}
	if (fread(frame, 1, sizeof(frame), stdin) != FRAME_BYTES ||
	    !frame_valid(frame)) {
		fprintf(stderr, "panel-mute: incomplete or damaged request\n");
		return 2;
	}
	return mute(argv[1], frame);
}
