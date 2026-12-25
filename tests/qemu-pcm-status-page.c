// SPDX-License-Identifier: GPL-2.0-only
/* QEMU PID 1. Compare the PCM pages that a program with 32-bit time maps with
 * what the kernel answers, using only the built-in ALSA dummy card. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>

#if !defined(__arm__) || !defined(GUEST_TAG)
#error Build via qemu-pcm-status-page.py
#endif

enum { RATE = 8000, PERIOD = 80, RING = 1600, PAGE = 4096 };
#define STATUS_OLD 0x80000000u
#define CONTROL_OLD 0x81000000u
#define STATUS_NEW 0x82000000u
_Static_assert(sizeof(time_t) == 4 && sizeof(struct snd_pcm_mmap_status) == 32, "old layout");

struct stream {
	const char *name;
	int fd;
	const volatile struct snd_pcm_mmap_status *status;
	const volatile struct snd_pcm_mmap_control *control;
	const volatile unsigned long *status64;	/* 0 state, 2 hw_ptr, 4 time, 10 time of the audio */
};

static int verified, compared, moved, seen[16];

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "PAGE_FAIL line=%d %s errno=%d\n", __LINE__, #expr, errno); \
		if (verified) \
			reboot(RB_AUTOBOOT); \
		exit(1); \
	} \
} while (0)

static int64_t ns(struct timespec t)
{
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void map_pages(struct stream *s)
{
	int zero = open("/dev/zero", O_RDONLY | O_CLOEXEC);
	void *p;

	/* One page, read only, whatever the caller asks for. */
	CHECK(zero >= 0);
	CHECK(mmap64(NULL, 2 * PAGE, PROT_READ, MAP_SHARED, s->fd, STATUS_OLD) == MAP_FAILED);
	p = mmap64(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, STATUS_OLD);
	CHECK(p != MAP_FAILED && read(zero, p, 4) == -1 && errno == EFAULT && munmap(p, PAGE) == 0);
	p = mmap64(NULL, PAGE, PROT_READ, MAP_SHARED, s->fd, STATUS_OLD);
	CHECK(p != MAP_FAILED);
	CHECK(mprotect(p, PAGE, PROT_READ | PROT_WRITE) == -1 && errno == EACCES);
	s->status = p;
	p = mmap64(NULL, PAGE, PROT_READ, MAP_SHARED, s->fd, STATUS_NEW);
	CHECK(p != MAP_FAILED);
	s->status64 = p;
	p = mmap64(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, CONTROL_OLD);
	CHECK(p != MAP_FAILED);
	s->control = p;
	close(zero);
}

static struct stream open_stream(const char *name)
{
	struct stream s = { .name = name };
	char link[32], path[64], extra;
	ssize_t n = readlink("/proc/asound/Dummy", link, sizeof(link) - 1);
	int card;

	if (n <= 0)
		fputs("PAGE_FAIL missing Dummy card (requires CONFIG_SND_DUMMY=y)\n", stderr);
	CHECK(n > 0);
	link[n] = '\0';
	CHECK(sscanf(link, "card%d%c", &card, &extra) == 1 && card >= 0);
	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD0%s", card, name);
	s.fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	CHECK(s.fd >= 0);
	return s;
}

static void configure(int fd)
{
	struct snd_pcm_hw_params hw = { .rmask = UINT_MAX };
	struct snd_pcm_sw_params sw = {
		.tstamp_mode = SNDRV_PCM_TSTAMP_ENABLE, .period_step = 1, .avail_min = 3 * PERIOD,
		.start_threshold = INT_MAX, .stop_threshold = RING,
	};
	const unsigned int params[][2] = {
		{ SNDRV_PCM_HW_PARAM_CHANNELS, 1 }, { SNDRV_PCM_HW_PARAM_RATE, RATE },
		{ SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD }, { SNDRV_PCM_HW_PARAM_BUFFER_SIZE, RING },
	};

	for (unsigned i = 0; i < sizeof(hw.intervals) / sizeof(hw.intervals[0]); i++)
		hw.intervals[i].max = UINT_MAX;
	for (unsigned i = 0; i < sizeof(params) / sizeof(params[0]); i++) {
		struct snd_interval *v = &hw.intervals[params[i][0] - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

		v->integer = 1;
		v->min = v->max = params[i][1];
	}
	hw.masks[SNDRV_PCM_HW_PARAM_ACCESS].bits[0] = 1u << SNDRV_PCM_ACCESS_RW_INTERLEAVED;
	hw.masks[SNDRV_PCM_HW_PARAM_FORMAT].bits[0] = 1u << SNDRV_PCM_FORMAT_S16_LE;
	hw.masks[SNDRV_PCM_HW_PARAM_SUBFORMAT].bits[0] = 1u << SNDRV_PCM_SUBFORMAT_STD;
	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) == 0);
	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) == 0);
}

/* Page, kernel, page. The position and its time only move forward, so the
 * kernel's answer lies between the two looks at the page. */
static snd_pcm_state_t compare(struct stream *s)
{
	for (;;) {
		struct snd_pcm_status k = { 0 };
		snd_pcm_state_t state = s->status->state;
		unsigned long pos = s->status->hw_ptr, pos2;
		struct timespec t = s->status->tstamp, t2;

		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_STATUS, &k) == 0);
		pos2 = s->status->hw_ptr;
		t2 = s->status->tstamp;
		if (s->status->state != state)
			continue;
		if (k.state != state || pos > k.hw_ptr || k.hw_ptr > pos2 || k.appl_ptr != s->control->appl_ptr)
			fprintf(stderr, "PAGE %s: page state %d position %lu to %lu written %lu, kernel %d %lu %lu\n",
				s->name, state, pos, pos2, s->control->appl_ptr, k.state, k.hw_ptr, k.appl_ptr);
		CHECK(k.state == state && pos <= k.hw_ptr && k.hw_ptr <= pos2);
		CHECK(k.appl_ptr == s->control->appl_ptr);
		/* A period interrupt between the two times would make the first one newer. */
		if (state == SNDRV_PCM_STATE_RUNNING && pos == pos2)
			CHECK(ns(t2) > 0 && ns(t) <= ns(k.tstamp) && ns(k.tstamp) <= ns(t2));
		if (state != SNDRV_PCM_STATE_RUNNING && state != SNDRV_PCM_STATE_DRAINING)
			CHECK((snd_pcm_state_t)s->status64[0] == state && s->status64[2] == pos2 &&
			      (long)s->status64[4] == s->status->tstamp.tv_sec &&
			      (long)s->status64[6] == s->status->tstamp.tv_nsec &&
			      (long)s->status64[10] == s->status->audio_tstamp.tv_sec &&
			      (long)s->status64[12] == s->status->audio_tstamp.tv_nsec);
		moved += pos != pos2;
		seen[state]++;
		compared++;
		return state;
	}
}

static void transfer(struct stream *s, int play)
{
	static int16_t buffer[RING];
	struct snd_xferi x = { .buf = buffer, .frames = PERIOD };
	int ret = ioctl(s->fd, play ? SNDRV_PCM_IOCTL_WRITEI_FRAMES : SNDRV_PCM_IOCTL_READI_FRAMES, &x);

	if (ret && errno == EPIPE) {
		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_PREPARE) == 0);
		compare(s);
		CHECK(!play || ioctl(s->fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) == 0);
		ret = ioctl(s->fd, SNDRV_PCM_IOCTL_START);
	}
	CHECK(ret == 0 || errno == EAGAIN);
}

static void exercise(struct stream *s, int play, int late)
{
	/* A page that is mapped late has to start with the present state. */
	if (!late) {
		map_pages(s);
		CHECK(s->status->state == SNDRV_PCM_STATE_OPEN);
	}
	configure(s->fd);
	if (late)
		map_pages(s);
	CHECK(compare(s) == SNDRV_PCM_STATE_SETUP);
	CHECK(s->control->avail_min == 3 * PERIOD);
	CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_PREPARE) == 0);
	CHECK(compare(s) == SNDRV_PCM_STATE_PREPARED);
	for (int i = 0; play && i < 4; i++)
		transfer(s, play);
	CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_START) == 0);

	/* Long enough for the position to pass the end of the ring several times. */
	for (int i = 0; i < 1500; i++) {
		transfer(s, play);
		compare(s);
		usleep(500);
	}

	/* Starting over sets the position back to its place in the ring. An old
	 * position would look like more sound than the ring holds. */
	if (!play) {
		CHECK(s->status->hw_ptr > RING);
		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_RESET) == 0);
		CHECK(s->status->hw_ptr - s->control->appl_ptr < RING / 2);
		compare(s);
	}

	usleep(300000);			/* longer than the ring */
	CHECK(compare(s) == SNDRV_PCM_STATE_XRUN);
	CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_PREPARE) == 0);
	if (play) {
		transfer(s, play);
		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_DRAIN) == -1 && errno == EAGAIN);
		compare(s);
		usleep(100000);
	} else {
		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_START) == 0);
		CHECK(ioctl(s->fd, SNDRV_PCM_IOCTL_DROP) == 0);
	}
	CHECK(compare(s) == SNDRV_PCM_STATE_SETUP);
	/* The pages live as long as their mappings. */
	CHECK(close(s->fd) == 0);
	CHECK(s->status->state == SNDRV_PCM_STATE_SETUP);
	CHECK(munmap((void *)s->status, PAGE) == 0 && munmap((void *)s->control, PAGE) == 0);
	CHECK(munmap((void *)s->status64, PAGE) == 0);
}

int main(int argc, char **argv)
{
	char tag[sizeof(GUEST_TAG) + 1];
	int fd;

	setvbuf(stdout, NULL, _IONBF, 0);
	CHECK(argc == 1 && strcmp(argv[0], "/pcm-status-page") == 0 && getpid() == 1);
	CHECK(mount("proc", "/proc", "proc", 0, NULL) == 0);
	CHECK(mount("sysfs", "/sys", "sysfs", 0, NULL) == 0);
	fd = open("/proc/device-tree/chosen/pcm-status-page-tag", O_RDONLY);
	CHECK(fd >= 0 && read(fd, tag, sizeof(tag)) == sizeof(GUEST_TAG));
	CHECK(!memcmp(tag, GUEST_TAG, sizeof(GUEST_TAG)));
	close(fd);
	verified = 1;
	CHECK(mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) == 0);

	for (int round = 0; round < 3; round++) {
		struct stream play = open_stream("p"), capture = open_stream("c");

		exercise(&play, 1, round == 1);
		exercise(&capture, 0, round == 1);
	}
	printf("PAGE_OK compared=%d moved=%d prepared=%d running=%d xrun=%d\n", compared, moved,
	       seen[SNDRV_PCM_STATE_PREPARED], seen[SNDRV_PCM_STATE_RUNNING], seen[SNDRV_PCM_STATE_XRUN]);
	puts("PAGE_PASS " GUEST_TAG);
	reboot(RB_AUTOBOOT);
	return 1;
}
