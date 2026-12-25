// SPDX-License-Identifier: GPL-2.0-only
/*
 * Guided hardware check for a unit running Linux 6.12. Shows each step on the
 * screen, asks what only a person can see or hear, and saves every result to
 * the report before the next step starts. Every step ends by itself.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

#include "../../initramfs/djs_panel.h"
#include "font.h"

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define PANEL_BUTTONS 46
#define PANEL_PADS 16
#define ANSWER_YES 0
#define ANSWER_NO 1
#define PAD_HELD 59
#define PERIOD 64
#define RATE 44100

static FILE *report;

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void pause_ms(unsigned int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

/* ---- screen ------------------------------------------------------------- */

static struct {
	uint8_t *mem;
	size_t bytes;
	struct fb_var_screeninfo var;
	unsigned int stride;
	unsigned int row;
} screen;

static uint32_t rgb(unsigned int r, unsigned int g, unsigned int b)
{
	const struct fb_var_screeninfo *v = &screen.var;

	return (r >> (8 - v->red.length)) << v->red.offset |
	       (g >> (8 - v->green.length)) << v->green.offset |
	       (b >> (8 - v->blue.length)) << v->blue.offset;
}

static void box(unsigned int x, unsigned int y, unsigned int w, unsigned int h,
		uint32_t color)
{
	unsigned int i, j;

	if (!screen.mem)
		return;
	for (j = y; j < y + h && j < screen.var.yres; j++) {
		uint8_t *line = screen.mem + j * screen.stride;

		for (i = x; i < x + w && i < screen.var.xres; i++) {
			if (screen.var.bits_per_pixel == 16)
				((uint16_t *)line)[i] = color;
			else
				((uint32_t *)line)[i] = color;
		}
	}
}

static void screen_open(void)
{
	struct fb_fix_screeninfo fix;
	int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);

	if (fd < 0)
		return;
	if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) == 0 &&
	    ioctl(fd, FBIOGET_VSCREENINFO, &screen.var) == 0 &&
	    (screen.var.bits_per_pixel == 16 || screen.var.bits_per_pixel == 32) &&
	    screen.var.red.length <= 8 && screen.var.green.length <= 8 &&
	    screen.var.blue.length <= 8) {
		screen.stride = fix.line_length;
		screen.bytes = (size_t)fix.line_length * screen.var.yres;
		screen.mem = mmap(NULL, screen.bytes, PROT_READ | PROT_WRITE,
				  MAP_SHARED, fd, 0);
		if (screen.mem == MAP_FAILED)
			screen.mem = NULL;
	}
	close(fd);
}

/* 16x16 letters from the 8x8 font. */
static void text(unsigned int x, unsigned int y, const char *s, uint32_t color)
{
	unsigned int r, c;

	for (; *s; s++, x += 16) {
		const uint8_t *glyph = hw_check_font[(*s < ' ' || *s > '~') ? 0 : *s - ' '];

		for (r = 0; r < 8; r++)
			for (c = 0; c < 8; c++)
				box(x + 2 * c, y + 2 * r, 2, 2,
				    glyph[r] & (0x80 >> c) ? color : rgb(0, 0, 0));
	}
}

static void title(const char *s)
{
	box(0, 0, screen.var.xres, screen.var.yres, rgb(0, 0, 0));
	text(16, 16, s, rgb(255, 200, 0));
	screen.row = 0;
	if (report) {
		fprintf(report, "\n== %s\n", s);
		fflush(report);
		fsync(fileno(report));
	}
}

static void show(const char *format, ...)
{
	char line[64];
	va_list args;

	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	if (screen.row < 17)
		text(16, 56 + 24 * screen.row++, line, rgb(255, 255, 255));
}

/* Write one result. The stick has it before the next step can hang. */
static void result(const char *format, ...)
{
	char line[256];
	va_list args;

	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	printf("%s\n", line);
	fflush(stdout);
	if (report) {
		fprintf(report, "%s\n", line);
		fflush(report);
		fsync(fileno(report));
	}
	show("%s", line);
}

/* ---- front panel -------------------------------------------------------- */

static struct {
	pthread_mutex_t lock;
	uint8_t reply[128];
	uint8_t lamps[96];	/* 32 lamps, three bytes each */
	int unmute;
	int stop;
	int running;
	unsigned long good, bad, silent;
} panel = { .lock = PTHREAD_MUTEX_INITIALIZER };

static unsigned int le16(const uint8_t *p)
{
	return p[0] | p[1] << 8;
}

static int button(const uint8_t *reply, unsigned int n)
{
	return reply[1 + n / 8] >> (n % 8) & 1;
}

/* 16 words of how hard each pad was hit, then 16 of how hard it is held. */
static unsigned int pad_force(const uint8_t *reply, unsigned int n)
{
	return le16(reply + 0x16 + 2 * n);
}

static int pad(const uint8_t *reply, unsigned int n)
{
	return le16(reply + 0x36 + 2 * n) > PAD_HELD;
}

static void panel_read(uint8_t reply[128])
{
	pthread_mutex_lock(&panel.lock);
	memcpy(reply, panel.reply, 128);
	pthread_mutex_unlock(&panel.lock);
}

static void lamp(unsigned int n, uint8_t r, uint8_t g, uint8_t b)
{
	pthread_mutex_lock(&panel.lock);
	panel.lamps[3 * n] = r;
	panel.lamps[3 * n + 1] = g;
	panel.lamps[3 * n + 2] = b;
	pthread_mutex_unlock(&panel.lock);
}

static void lamps_all(uint8_t r, uint8_t g, uint8_t b)
{
	unsigned int i;

	for (i = 0; i < 32; i++)
		lamp(i, r, g, b);
}

/* OUTPUT 2 on the DJS-1000 has its own mute, GPIO4_IO31, and starts unmuted. */
static int out2_mute = -1;

/* Take the line, muted from this call on. */
static void out2_mute_open(void)
{
	struct gpiochip_info info;
	struct gpio_v2_line_request request;
	char path[32];
	unsigned int i;
	int chip;

	for (i = 0; i < 16 && out2_mute < 0; i++) {
		snprintf(path, sizeof(path), "/dev/gpiochip%u", i);
		chip = open(path, O_RDWR | O_CLOEXEC);
		if (chip < 0)
			continue;
		memset(&info, 0, sizeof(info));
		if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
		    strcmp(info.label, "20a8000.gpio") == 0) {
			memset(&request, 0, sizeof(request));
			request.offsets[0] = 31;
			request.num_lines = 1;
			request.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
			request.config.num_attrs = 1;
			request.config.attrs[0].mask = 1;
			request.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
			request.config.attrs[0].attr.values = 1;
			strcpy(request.consumer, "hw-check");
			if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &request) == 0)
				out2_mute = request.fd;
		}
		close(chip);
	}
}

/* The panel mutes OUTPUT 1 and PHONES, the line OUTPUT 2. */
static void outputs_unmute(int on)
{
	struct gpio_v2_line_values values = { .bits = !on, .mask = 1 };

	if (ioctl(out2_mute, GPIO_V2_LINE_SET_VALUES_IOCTL, &values) < 0)
		result("audio: OUTPUT 2 mute: %s", strerror(errno));
	pthread_mutex_lock(&panel.lock);
	panel.unmute = on;
	pthread_mutex_unlock(&panel.lock);
	pause_ms(50);
}

static void *panel_thread(void *unused)
{
	const struct timespec delay = { 0, 2000000L };
	struct spi_ioc_transfer transfer = { 0 };
	uint32_t tx[32], rx[32], mode = SPI_MODE_1 | SPI_CS_WORD;
	uint8_t frame[128], reply[128], bits = 32;
	unsigned int last = 2, waited = 0;
	int fd = open("/dev/spidev0.1", O_RDWR | O_CLOEXEC);
	int line = fd < 0 ? -1 : djs_panel_ready_open();
	int startup = 1, ready, stopping = 0;

	(void)unused;
	if (line < 0 || ioctl(fd, SPI_IOC_WR_MODE32, &mode) < 0 ||
	    ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
	    djs_panel_ready(line, &last) < 0)
		goto out;
	transfer.tx_buf = (uintptr_t)tx;
	transfer.rx_buf = (uintptr_t)rx;
	transfer.len = sizeof(tx);
	transfer.speed_hz = 1500000;
	transfer.bits_per_word = bits;

	while (stopping < 25) {
		ready = djs_panel_ready(line, &last);
		if (ready < 0)
			break;
		/* As in the boot check, a silent link gets a try now and then. */
		if (!ready && waited++ % 50) {
			nanosleep(&delay, NULL);
			stopping += panel.stop;
			continue;
		}
		if (ready)
			waited = 1;
		memset(frame, 0, sizeof(frame));
		frame[0] = 0x02;
		pthread_mutex_lock(&panel.lock);
		memcpy(frame + 1, panel.lamps, sizeof(panel.lamps));
		frame[0x6c] = (panel.unmute && !panel.stop ? 0 : 0x01) | (startup ? 0x04 : 0);
		stopping += panel.stop;
		pthread_mutex_unlock(&panel.lock);
		frame[0x6d] = 4;
		djs_panel_seal(frame);
		djs_panel_words(tx, frame);
		if (ioctl(fd, SPI_IOC_MESSAGE(1), &transfer) != (int)sizeof(tx))
			break;
		djs_panel_bytes(reply, rx);
		pthread_mutex_lock(&panel.lock);
		if (!ready) {
			panel.silent++;
		} else if (djs_panel_reply_ok(reply)) {
			memcpy(panel.reply, reply, sizeof(reply));
			panel.good++;
			startup = 0;
		} else {
			panel.bad++;
		}
		pthread_mutex_unlock(&panel.lock);
		nanosleep(&delay, NULL);
	}
out:
	if (line >= 0)
		close(line);
	if (fd >= 0)
		close(fd);
	panel.running = 0;
	return NULL;
}

/* Ask for the lit pads. Without a panel or an answer the check goes on. */
static void ask(const char *question)
{
	const char *answer = "no answer";
	uint8_t reply[128];
	double end = now() + 20;

	show("%s", "");
	show("%s", question);
	show("GREEN pad = yes, RED pad = no");
	lamps_all(0, 0, 0);
	lamp(ANSWER_YES, 0, 0x40, 0);
	lamp(ANSWER_NO, 0x40, 0, 0);
	while (panel.running && now() < end) {
		panel_read(reply);
		if (pad(reply, ANSWER_YES) || pad(reply, ANSWER_NO)) {
			answer = pad(reply, ANSWER_YES) ? "yes" : "no";
			break;
		}
		pause_ms(20);
	}
	/* Wait for the release, so one press answers one question. */
	end = now() + 2;
	while (panel.running && now() < end) {
		panel_read(reply);
		if (!pad(reply, ANSWER_YES) && !pad(reply, ANSWER_NO))
			break;
		pause_ms(20);
	}
	lamps_all(0, 0, 0);
	result("%s %s", question, panel.running ? answer : "no panel to answer");
}

/* ---- steps -------------------------------------------------------------- */

static void check_screen(void)
{
	static const uint8_t bars[8][3] = {
		{ 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
		{ 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 },
	};
	unsigned int i, w = screen.var.xres, h = screen.var.yres;

	title("SCREEN");
	if (!screen.mem) {
		result("screen: no usable /dev/fb0");
		return;
	}
	result("screen: %ux%u %u bpp", w, h, screen.var.bits_per_pixel);
	for (i = 0; i < 8; i++)
		box(i * w / 8, 0, w / 8, h / 2, rgb(bars[i][0], bars[i][1], bars[i][2]));
	for (i = 0; i < 64; i++)
		box(i * w / 64, h / 2, w / 64 + 1, h / 2, rgb(i * 4, i * 4, i * 4));
	/* One pixel around the edge shows a shifted or cropped picture. */
	box(0, 0, w, 1, rgb(255, 0, 0));
	box(0, h - 1, w, 1, rgb(255, 0, 0));
	box(0, 0, 1, h, rgb(255, 0, 0));
	box(w - 1, 0, 1, h, rgb(255, 0, 0));
	pause_ms(10000);
	box(0, 0, w, h, rgb(0, 0, 0));
	screen.row = 0;
	show("You saw eight color bars, a grey ramp");
	show("and a thin red line on all four edges.");
	ask("Was the picture complete and steady?");
	ask("Were the colors right (white bar left)?");
	ask("Is the screen as bright as usual?");
}

static void check_lamps(void)
{
	title("PANEL LAMPS");
	pause_ms(1000);
	result("panel: %lu good, %lu bad, %lu silent exchanges",
	       panel.good, panel.bad, panel.silent);
	if (!panel.good) {
		result("panel: no valid reply");
		return;
	}
	show("All pads and step keys: red, green, blue.");
	lamps_all(0x40, 0, 0);
	pause_ms(2000);
	lamps_all(0, 0x40, 0);
	pause_ms(2000);
	lamps_all(0, 0, 0x40);
	pause_ms(2000);
	ask("Did all 32 light red, green, blue?");
}

struct range {
	const char *name;
	unsigned int offset, low, high;
};

static void check_controls(void)
{
	struct range ranges[] = {
		{ "encoder 1", 0x08, 0, 0 },
		{ "encoder 2", 0x0a, 0, 0 },
		{ "encoder 3", 0x0c, 0, 0 },
		{ "encoder 4", 0x0e, 0, 0 },
		{ "encoder 5", 0x10, 0, 0 },
		{ "encoder 6", 0x12, 0, 0 },
		{ "selector", 0x14, 0, 0 },
		{ "tempo ref", 0x56, 0, 0 },
		{ "tempo", 0x58, 0, 0 },
		{ "fx level", 0x5a, 0, 0 },
		{ "phones", 0x5c, 0, 0 },
		{ "touch x", 0x5e, 0, 0 },
		{ "touch y", 0x60, 0, 0 },
	};
	uint8_t reply[128], seen[PANEL_BUTTONS] = { 0 }, start[PANEL_BUTTONS];
	unsigned int force[PANEL_PADS] = { 0 }, touched[PANEL_PADS] = { 0 };
	unsigned int i, x, y, buttons = 0, pads = 0;
	unsigned long good;
	double begin, end;
	char line[64];

	if (!panel.good)
		return;
	title("CONTROLS");
	show("Within 2 minutes, use everything once:");
	show("all 16 pads, all 16 step keys, all knobs,");
	show("all other buttons, the tempo slider and the");
	show("four screen corners. Do not press POWER.");
	panel_read(reply);
	for (i = 0; i < PANEL_BUTTONS; i++)
		start[i] = button(reply, i);
	for (i = 0; i < ARRAY_LEN(ranges); i++)
		ranges[i].low = ranges[i].high = le16(reply + ranges[i].offset);
	good = panel.good;
	begin = now();
	end = begin + 120;
	while (now() < end && panel.running) {
		panel_read(reply);
		for (i = 0; i < PANEL_BUTTONS; i++)
			if (button(reply, i) != start[i] && !seen[i]) {
				seen[i] = 1;
				buttons++;
			}
		for (i = 0; i < PANEL_PADS; i++) {
			unsigned int value = pad_force(reply, i);

			if (value > force[i])
				force[i] = value;
			if (pad(reply, i) && !touched[i]) {
				touched[i] = 1;
				pads++;
				lamp(i, 0, 0x40, 0);
			}
		}
		for (i = 0; i < ARRAY_LEN(ranges); i++) {
			unsigned int value = le16(reply + ranges[i].offset);

			if (value < ranges[i].low)
				ranges[i].low = value;
			if (value > ranges[i].high)
				ranges[i].high = value;
		}
		x = le16(reply + 0x5e);
		y = le16(reply + 0x60);
		snprintf(line, sizeof(line), "%2u buttons  %2u pads  %3d s left   ",
			 buttons, pads, (int)(end - now()));
		text(16, 160, line, rgb(255, 255, 255));
		snprintf(line, sizeof(line), "touch %4u %4u   selector %5u   ", x, y,
			 le16(reply + 0x14));
		text(16, 184, line, rgb(255, 255, 255));
		for (i = 0; i < PANEL_BUTTONS; i++)
			box(16 + 32 * (i % 23), 224 + 32 * (i / 23), 24, 24,
			    seen[i] ? rgb(0, 200, 0) : rgb(60, 60, 60));
		pause_ms(10);
	}
	lamps_all(0, 0, 0);
	screen.row = 0;
	title("CONTROLS RESULT");
	result("panel rate: %.0f good exchanges a second",
	       (panel.good - good) / (now() - begin));
	result("buttons seen: %u of %u, pads: %u of %u", buttons, PANEL_BUTTONS,
	       pads, PANEL_PADS);
	for (i = 0; i < PANEL_BUTTONS; i++)
		if (!seen[i])
			result("not seen: byte %u bit %u", 1 + i / 8, i % 8);
	for (i = 0; i < PANEL_PADS; i++)
		result("pad %u: force up to %u%s", i, force[i], touched[i] ? "" : ", never held");
	for (i = 0; i < ARRAY_LEN(ranges); i++)
		result("%s: %u to %u", ranges[i].name, ranges[i].low, ranges[i].high);
}

/* AD7147, one register for each 32-bit word. */
static int strip_read(int fd, unsigned int reg)
{
	uint32_t tx = (0xe400u | reg) << 16, rx = 0;
	struct spi_ioc_transfer transfer = {
		.tx_buf = (uintptr_t)&tx, .rx_buf = (uintptr_t)&rx, .len = 4,
		.speed_hz = 1500000, .bits_per_word = 32,
	};

	return ioctl(fd, SPI_IOC_MESSAGE(1), &transfer) == 4 ? (int)(rx & 0xffff) : -1;
}

static void check_strip(void)
{
	uint32_t mode = SPI_MODE_3;
	int fd = open("/dev/spidev2.0", O_RDWR | O_CLOEXEC);
	int low[12], high[12], value;
	unsigned int i;
	double end;

	title("TOUCH STRIP");
	if (fd < 0 || ioctl(fd, SPI_IOC_WR_MODE32, &mode) < 0) {
		result("strip: cannot open /dev/spidev2.0");
		if (fd >= 0)
			close(fd);
		return;
	}
	/*
	 * The power line stays as stock left it. An id of 0x0000 or 0xffff
	 * means no answer.
	 */
	value = strip_read(fd, 0x17);
	result("strip id: 0x%04x (expected 0x1471)", value);
	result("strip power control: 0x%04x", strip_read(fd, 0x00));
	show("Slide a finger along the strip, 10 s.");
	for (i = 0; i < 12; i++)
		low[i] = high[i] = strip_read(fd, 0x0b + i);
	for (end = now() + 10; now() < end; pause_ms(5))
		for (i = 0; i < 12; i++) {
			value = strip_read(fd, 0x0b + i);
			if (value < low[i])
				low[i] = value;
			if (value > high[i])
				high[i] = value;
		}
	for (i = 0; i < 12; i++)
		result("strip stage %u: %d to %d", i, low[i], high[i]);
	close(fd);
}

/* ---- audio -------------------------------------------------------------- */

static int pcm_open(int card, int device, int capture)
{
	struct snd_pcm_hw_params hw;
	struct snd_pcm_sw_params sw;
	static const struct { unsigned int param, value; } wanted[] = {
		{ SNDRV_PCM_HW_PARAM_CHANNELS, 2 },
		{ SNDRV_PCM_HW_PARAM_RATE, RATE },
		{ SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD },
		{ SNDRV_PCM_HW_PARAM_PERIODS, 2 },
	};
	char path[40];
	unsigned int i;
	int fd;

	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD%d%c", card, device,
		 capture ? 'c' : 'p');
	fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		result("%s: %s", path, strerror(errno));
		return -1;
	}
	fcntl(fd, F_SETFL, O_RDWR);
	memset(&hw, 0, sizeof(hw));
	memset(hw.masks, 0xff, sizeof(hw.masks));
	for (i = 0; i < ARRAY_LEN(hw.intervals); i++)
		hw.intervals[i].max = ~0u;
	hw.rmask = ~0u;
	hw.info = ~0u;
	memset(&hw.masks[0], 0, 2 * sizeof(hw.masks[0]));
	hw.masks[0].bits[0] = 1u << (unsigned int)SNDRV_PCM_ACCESS_RW_INTERLEAVED;
	hw.masks[1].bits[0] = 1u << (unsigned int)SNDRV_PCM_FORMAT_S24_LE;
	for (i = 0; i < ARRAY_LEN(wanted); i++) {
		struct snd_interval *interval =
			&hw.intervals[wanted[i].param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

		interval->min = interval->max = wanted[i].value;
		interval->integer = 1;
	}
	memset(&sw, 0, sizeof(sw));
	sw.period_step = 1;
	sw.avail_min = PERIOD;
	sw.start_threshold = 2 * PERIOD;
	sw.stop_threshold = 2 * PERIOD;
	sw.boundary = 2 * PERIOD << 20;
	if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) < 0 ||
	    ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
		result("%s: setup refused: %s", path, strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

struct audio {
	int phones, master, input;
	double seconds;
	unsigned int tone[2][2];	/* phones and master, left and right, Hz */
	/* results */
	double rate, peak[2], input_hz[2];
	unsigned int xruns;
	int error, realtime;
};

/* Start in the order the hardware needs: PCM 0 drives the clocks of PCM 1. */
static int audio_start(struct audio *a)
{
	static const int32_t silence[2 * PERIOD * 2];
	struct snd_xferi xfer = { .buf = (void *)silence, .frames = 2 * PERIOD };
	int fds[] = { a->input, a->master, a->phones };
	unsigned int i;

	for (i = 0; i < ARRAY_LEN(fds); i++)
		if (fds[i] >= 0)
			ioctl(fds[i], SNDRV_PCM_IOCTL_DROP);
	for (i = ARRAY_LEN(fds); i-- > 0;)
		if (fds[i] >= 0 && ioctl(fds[i], SNDRV_PCM_IOCTL_PREPARE) < 0)
			return -1;
	if (ioctl(a->phones, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &xfer) < 0)
		return -1;
	if (a->master >= 0 && ioctl(a->master, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &xfer) < 0)
		return -1;
	return a->input >= 0 ? ioctl(a->input, SNDRV_PCM_IOCTL_START) : 0;
}

/* One second of a 1 Hz sine at about -20 dBFS, stepped through at the pitch. */
static int32_t sine[RATE];

static void *audio_thread(void *data)
{
	struct sched_param priority = { .sched_priority = 80 };
	struct audio *a = data;
	int32_t out[2][2 * PERIOD], in[2 * PERIOD];
	int32_t previous[2] = { 0, 0 };
	unsigned long crossings[2] = { 0, 0 };
	double begin, end, gain = 0;
	unsigned long frames = 0, i, c, d;
	unsigned int position = 0;
	cpu_set_t cpu;

	CPU_ZERO(&cpu);
	CPU_SET(3, &cpu);
	a->realtime = pthread_setaffinity_np(pthread_self(), sizeof(cpu), &cpu) == 0 &&
		      pthread_setschedparam(pthread_self(), SCHED_FIFO, &priority) == 0;
	if (audio_start(a) < 0)
		goto fail;
	begin = now();
	end = begin + a->seconds;
	while (now() < end) {
		struct snd_xferi play[2] = {
			{ .buf = out[0], .frames = PERIOD }, { .buf = out[1], .frames = PERIOD } };
		struct snd_xferi record = { .buf = in, .frames = PERIOD };
		int bad, fade = now() > end - 0.05;

		for (i = 0; i < PERIOD; i++) {
			/* Fade over 20 ms against clicks. */
			if (fade)
				gain = gain > 0.001 ? gain - 0.00113 : 0;
			else if (gain < 1)
				gain += 0.00113;
			for (d = 0; d < 2; d++)
				for (c = 0; c < 2; c++)
					out[d][2 * i + c] = (int32_t)(gain *
						sine[position * a->tone[d][c] % RATE]);
			position = (position + 1) % RATE;
		}
		bad = ioctl(a->phones, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &play[0]) < 0;
		if (!bad && a->master >= 0)
			bad = ioctl(a->master, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &play[1]) < 0;
		if (!bad && a->input >= 0)
			bad = ioctl(a->input, SNDRV_PCM_IOCTL_READI_FRAMES, &record) < 0;
		if (bad) {
			if (errno != EPIPE || audio_start(a) < 0)
				goto fail;
			a->xruns++;
			continue;
		}
		frames += PERIOD;
		for (i = 0; a->input >= 0 && i < 2 * PERIOD; i++) {
			int32_t sample = (int32_t)((uint32_t)in[i] << 8) >> 8;
			double level = fabs(sample / 8388608.0);

			c = i % 2;
			if (level > a->peak[c])
				a->peak[c] = level;
			crossings[c] += previous[c] < 0 && sample >= 0;
			previous[c] = sample;
		}
	}
	a->rate = frames / (now() - begin);
	for (c = 0; c < 2; c++)
		a->input_hz[c] = crossings[c] / (now() - begin);
	goto out;
fail:
	a->error = errno ? errno : EIO;
out:
	if (a->input >= 0)
		ioctl(a->input, SNDRV_PCM_IOCTL_DROP);
	if (a->master >= 0)
		ioctl(a->master, SNDRV_PCM_IOCTL_DROP);
	ioctl(a->phones, SNDRV_PCM_IOCTL_DROP);
	return NULL;
}

static void audio_run(struct audio *a, const char *name)
{
	pthread_t thread;

	a->rate = a->peak[0] = a->peak[1] = 0;
	a->xruns = 0;
	a->error = 0;
	if (pthread_create(&thread, NULL, audio_thread, a) != 0) {
		result("%s: no thread", name);
		return;
	}
	pthread_join(thread, NULL);
	if (a->error)
		result("%s: stopped: %s", name, strerror(a->error));
	else
		result("%s: %.0f Hz, %u xruns%s", name, a->rate, a->xruns,
		       a->realtime ? "" : ", not realtime");
}

/* Tones only follow a run at the right rate and without a dropout. */
static int audio_good(const struct audio *a)
{
	return !a->error && a->xruns == 0 && fabs(a->rate / RATE - 1) <= 0.01;
}

static double decibels(double level)
{
	return level > 0 ? 20 * log10(level) : -144;
}

/* Tones need the panel and the OUTPUT 2 mute, to let sound out and stop it. */
static void check_audio(int with_rate, int with_tones, int with_stability)
{
	static const struct { const char *what; unsigned int tone[2][2]; } tones[] = {
		{ "PHONES left", { { 440, 0 }, { 0, 0 } } },
		{ "PHONES right", { { 0, 440 }, { 0, 0 } } },
		{ "MASTER left", { { 0, 0 }, { 440, 0 } } },
		{ "MASTER right", { { 0, 0 }, { 0, 440 } } },
	};
	struct audio a = { .phones = -1, .master = -1, .input = -1 };
	char link[32] = "", question[64];
	unsigned int i;
	int card;

	title("AUDIO");
	if (readlink("/proc/asound/ak4452audio", link, sizeof(link) - 1) < 0 ||
	    sscanf(link, "card%d", &card) != 1) {
		result("audio: no ak4452audio card");
		return;
	}
	a.phones = pcm_open(card, 0, 0);
	if (a.phones < 0)
		return;
	a.master = pcm_open(card, 1, 0);
	for (i = 0; i < RATE; i++)
		sine[i] = (int32_t)(sin(2 * M_PI * i / RATE) * 838860);
	a.input = pcm_open(card, 0, 1);

	if (!with_rate)
		goto stability;
	show("Measuring the sample rate, still muted.");
	a.seconds = 10;
	audio_run(&a, "rate, muted");
	if (a.error)
		goto out;
	if (!with_tones)
		goto stability;
	if (out2_mute < 0) {
		result("audio: no control of the OUTPUT 2 mute, so no tones");
		goto stability;
	}
	if (!audio_good(&a)) {
		result("audio: the muted run was not clean, so no tones");
		goto stability;
	}

	title("AUDIO TONES");
	show("Turn the volume down, then connect");
	show("headphones, and speakers to OUTPUT 1 or 2.");
	show("Quiet tones start in 20 seconds.");
	pause_ms(20000);
	a.seconds = 3;
	for (i = 0; i < ARRAY_LEN(tones); i++) {
		title(tones[i].what);
		if (i >= 2 && a.master < 0)
			break;
		show("Tone, 440 Hz");
		memcpy(a.tone, tones[i].tone, sizeof(a.tone));
		outputs_unmute(1);
		audio_run(&a, tones[i].what);
		outputs_unmute(0);
		if (!audio_good(&a)) {
			result("audio: that tone was not clean, so no more sound");
			goto stability;
		}
		snprintf(question, sizeof(question), "Heard it, only %s?", tones[i].what);
		ask(question);
	}
	ask("Any loud pop or crackle?");

	title("INPUT");
	memset(a.tone, 0, sizeof(a.tone));
	if (a.input >= 0) {
		show("Play music into INPUT, or a cable from");
		show("OUTPUT 1 to INPUT. 10 seconds.");
		a.tone[1][0] = 440;
		a.tone[1][1] = 660;
		a.seconds = 10;
		outputs_unmute(1);
		audio_run(&a, "input");
		outputs_unmute(0);
		for (i = 0; i < 2; i++)
			result("input %s: peak %.1f dBFS, about %.0f Hz",
			       i ? "right" : "left", decibels(a.peak[i]), a.input_hz[i]);
	}

stability:
	if (!with_stability)
		goto out;
	title("AUDIO STABILITY");
	show("One minute, 64-frame periods. Silent.");
	memset(a.tone, 0, sizeof(a.tone));
	a.seconds = 60;
	audio_run(&a, "stability");
out:
	if (a.input >= 0)
		close(a.input);
	if (a.master >= 0)
		close(a.master);
	close(a.phones);
}

/* ---- DIN MIDI ----------------------------------------------------------- */

static void check_midi(const char *path)
{
	static const uint8_t notes[] = { 0x90, 60, 64, 0x80, 60, 0 };
	uint8_t in[64];
	unsigned int sent = 0, received = 0, matched = 0, i;
	int fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	double end = now() + 20;

	title("DIN MIDI");
	if (fd < 0) {
		result("midi: %s: %s", path, strerror(errno));
		return;
	}
	show("Sending notes for 20 seconds. Play into");
	show("MIDI IN, or connect MIDI OUT to IN.");
	while (now() < end) {
		struct pollfd ready = { .fd = fd, .events = POLLIN };
		ssize_t n;

		if (write(fd, notes, sizeof(notes)) == (ssize_t)sizeof(notes))
			sent += sizeof(notes);
		if (poll(&ready, 1, 200) > 0 && (n = read(fd, in, sizeof(in))) > 0)
			for (i = 0; i < (unsigned int)n; i++) {
				matched += in[i] == notes[received % sizeof(notes)];
				received++;
			}
		pause_ms(200);
	}
	result("midi: %u bytes sent, %u received, %u as sent", sent, received, matched);
	close(fd);
}

/* ---- tests to run -------------------------------------------------------- */

/* run.sh does the last three, and asks for them with the same names. */
static const char *const tests[] = {
	"lamps", "screen", "controls", "strip", "audio", "stability", "midi",
	"stick", "network", "usb-b",
};
static unsigned int chosen;

/* No name, or --all, means every test. */
static int choose_tests(char **names, int count)
{
	unsigned int i;

	chosen = count ? 0 : ~0u;
	for (; count > 0; count--, names++) {
		if (strcmp(*names, "--all") == 0) {
			chosen = ~0u;
			continue;
		}
		for (i = 0; i < ARRAY_LEN(tests) && strcmp(*names, tests[i]) != 0; i++)
			;
		if (i == ARRAY_LEN(tests)) {
			fprintf(stderr, "No test named %s\n", *names);
			return -1;
		}
		chosen |= 1u << i;
	}
	return 0;
}

static int wanted(const char *name)
{
	unsigned int i;

	for (i = 0; i < ARRAY_LEN(tests); i++)
		if (strcmp(name, tests[i]) == 0)
			return chosen >> i & 1;
	return 0;
}

int main(int argc, char **argv)
{
	pthread_t thread;
	char *name;
	int with_panel;

	if (argc < 4 || choose_tests(argv + 4, argc - 4) < 0) {
		fprintf(stderr, "Usage: %s sp16|djs1000 REPORT MIDI_DEVICE [--all | TEST...]\n",
			argv[0]);
		return 2;
	}
	report = fopen(argv[2], "a");
	if (!report) {
		perror(argv[2]);
		return 1;
	}
	/* Whatever hangs, the unit goes back to stock. */
	alarm(20 * 60);
	screen_open();
	/* Only the DJS panel's frame is known here. */
	with_panel = strcmp(argv[1], "djs1000") == 0;
	if (with_panel) {
		out2_mute_open();
		panel.running = 1;
		if (pthread_create(&thread, NULL, panel_thread, NULL) != 0)
			with_panel = panel.running = 0;
	} else {
		result("panel: no check for this unit yet");
	}
	if (with_panel && wanted("lamps"))
		check_lamps();
	if (wanted("screen"))
		check_screen();
	if (with_panel && wanted("controls"))
		check_controls();
	if (wanted("strip"))
		check_strip();
	if (wanted("audio") || wanted("stability"))
		check_audio(wanted("audio"), with_panel, wanted("stability"));
	if (wanted("midi"))
		check_midi(argv[3]);
	/* run.sh tests the network and USB-B while this page stays up. */
	name = strrchr(argv[2], '/');
	if (name)
		*name = '\0';
	name = strrchr(argv[2], '/');
	title("LAST CHECKS");
	if (wanted("usb-b"))
		show("Connect a computer to USB-B now.");
	show("The unit restarts in about a minute.");
	show("Do not cut the power before that.");
	show("Results: %s", name ? name + 1 : argv[2]);
	if (with_panel) {
		lamps_all(0, 0, 0);
		pthread_mutex_lock(&panel.lock);
		panel.stop = 1;
		pthread_mutex_unlock(&panel.lock);
		pthread_join(thread, NULL);
	}
	fclose(report);
	return 0;
}
