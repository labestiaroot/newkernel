/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The DJS-1000 front panel's link: 128-byte frames with a CRC-16/X-25, sent as
 * 32-bit MSB-first SPI words. Never request standby or updater access.
 */
#ifndef DJS_PANEL_H
#define DJS_PANEL_H

#include <fcntl.h>
#include <linux/gpio.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static uint16_t djs_panel_crc(const uint8_t *bytes, size_t len)
{
	uint16_t crc = 0xffff;
	size_t i;
	unsigned int bit;

	for (i = 0; i < len; i++) {
		crc ^= bytes[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
	}
	return crc ^ 0xffff;
}

static void djs_panel_seal(uint8_t frame[128])
{
	uint16_t crc = djs_panel_crc(frame, 124);

	frame[124] = crc & 0xff;
	frame[125] = crc >> 8;
}

static int djs_panel_reply_ok(const uint8_t reply[128])
{
	return reply[0] == 0x01 && djs_panel_crc(reply, 124) ==
	       (uint16_t)(reply[124] | (reply[125] << 8));
}

static void djs_panel_words(uint32_t words[32], const uint8_t frame[128])
{
	unsigned int i;

	for (i = 0; i < 32; i++)
		words[i] = ((uint32_t)frame[4 * i] << 24) |
			   ((uint32_t)frame[4 * i + 1] << 16) |
			   ((uint32_t)frame[4 * i + 2] << 8) |
			   frame[4 * i + 3];
}

static void djs_panel_bytes(uint8_t frame[128], const uint32_t words[32])
{
	unsigned int i;

	for (i = 0; i < 32; i++) {
		frame[4 * i] = words[i] >> 24;
		frame[4 * i + 1] = words[i] >> 16;
		frame[4 * i + 2] = words[i] >> 8;
		frame[4 * i + 3] = words[i];
	}
}

/* Request the panel's ready line, GPIO5_IO31, as an input. */
static int djs_panel_ready_open(void)
{
	struct gpiochip_info info;
	struct gpio_v2_line_request request;
	char path[32];
	unsigned int i;
	int chip;

	for (i = 0; i < 16; i++) {
		(void)snprintf(path, sizeof(path), "/dev/gpiochip%u", i);
		chip = open(path, O_RDWR | O_CLOEXEC);
		if (chip < 0)
			continue;
		memset(&info, 0, sizeof(info));
		if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
		    strcmp(info.label, "20ac000.gpio") == 0) {
			memset(&request, 0, sizeof(request));
			request.offsets[0] = 31;
			request.num_lines = 1;
			request.config.flags = GPIO_V2_LINE_FLAG_INPUT;
			(void)strcpy(request.consumer, "panel-ready");
			if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &request) < 0)
				request.fd = -1;
			close(chip);
			return request.fd;
		}
		close(chip);
	}
	return -1;
}

/*
 * The panel toggles the line when it is ready for the next exchange. Return 1
 * once the level differs from *last, 0 if it does not within about 1 ms and
 * -1 on an error.
 */
static int djs_panel_ready(int line, unsigned int *last)
{
	const struct timespec delay = { 0, 100000L };
	struct gpio_v2_line_values values;
	unsigned int level, tries;

	for (tries = 0; ; tries++) {
		values.bits = 0;
		values.mask = 1;
		if (ioctl(line, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
			return -1;
		level = values.bits & 1;
		if (level != *last) {
			*last = level;
			return 1;
		}
		if (tries == 11)
			return 0;
		if (nanosleep(&delay, NULL))
			return -1;
	}
}

#endif
