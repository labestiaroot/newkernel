// SPDX-License-Identifier: GPL-2.0-only
/* QEMU PID 1. Exercise PCM wakeups using only the built-in ALSA dummy card. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sound/asound.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <unistd.h>

#if !defined(__arm__) || !defined(GUEST_TAG)
#error Build via qemu-pcm-wake.py
#endif

enum { RATE = 8000, PERIOD = RATE / 10, RING = 40 * PERIOD };
static int verified;
static sigset_t sigio;

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "WAKE_FAIL line=%d %s errno=%d\n", __LINE__, #expr, errno); \
		if (verified) \
			reboot(RB_AUTOBOOT); \
		exit(1); \
	} \
} while (0)

static void timeout(int sig)
{
	static const char msg[] = "WAKE_TIMEOUT\n";

	(void)sig;
	write(STDERR_FILENO, msg, sizeof(msg) - 1);
	reboot(RB_AUTOBOOT);
	_exit(1);
}

static int open_dummy(void)
{
	char tag[sizeof(GUEST_TAG) + 1], link[32], path[64], extra;
	int fd, card;
	ssize_t n;

	CHECK(getpid() == 1);
	CHECK(mount("proc", "/proc", "proc", 0, NULL) == 0);
	CHECK(mount("sysfs", "/sys", "sysfs", 0, NULL) == 0);
	fd = open("/proc/device-tree/chosen/pcm-wake-tag", O_RDONLY);
	CHECK(fd >= 0 && read(fd, tag, sizeof(tag)) == sizeof(GUEST_TAG));
	CHECK(!memcmp(tag, GUEST_TAG, sizeof(GUEST_TAG)));
	close(fd);
	verified = 1;
	CHECK(mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) == 0);
	n = readlink("/proc/asound/Dummy", link, sizeof(link) - 1);
	if (n <= 0)
		fputs("WAKE_FAIL missing Dummy card (requires CONFIG_SND_DUMMY=y)\n", stderr);
	CHECK(n > 0);
	link[n] = '\0';
	CHECK(sscanf(link, "card%d%c", &card, &extra) == 1 && card >= 0);
	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD0c", card);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	CHECK(fd >= 0);
	return fd;
}

static void configure(int fd)
{
	struct snd_pcm_hw_params hw = { .rmask = UINT_MAX };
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
}

static unsigned long available(int fd, snd_pcm_state_t state)
{
	struct snd_pcm_status status = { 0 };

	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_STATUS, &status) == 0);
	CHECK(status.state == state && status.avail <= RING);
	return status.avail;
}

static long sleeps(void)
{
	struct rusage usage;

	CHECK(getrusage(RUSAGE_SELF, &usage) == 0);
	return usage.ru_nvcsw;
}

static void async_cycle(int fd, unsigned int *signals)
{
	struct timespec now = { 0 };
	siginfo_t info;
	int flags = fcntl(fd, F_GETFL);
	unsigned long before;

	CHECK(flags >= 0 && !(flags & O_ASYNC));
	CHECK(sigtimedwait(&sigio, NULL, &now) == -1 && errno == EAGAIN);
	CHECK(fcntl(fd, F_SETFL, flags | O_ASYNC) == 0);
	for (int n = 0; n < 2; n++) {
		CHECK(sigwaitinfo(&sigio, &info) == SIGIO);
		CHECK(info.si_fd == fd && info.si_code == POLL_IN);
		(*signals)++;
	}
	CHECK(fcntl(fd, F_SETFL, flags) == 0);
	/* Discard a signal already queued before F_SETFL returned. */
	int pending = sigtimedwait(&sigio, NULL, &now);
	CHECK(pending == SIGIO || (pending == -1 && errno == EAGAIN));
	before = available(fd, SNDRV_PCM_STATE_RUNNING);
	CHECK(usleep(300000) == 0);
	CHECK(available(fd, SNDRV_PCM_STATE_RUNNING) >= before + 2 * PERIOD);
	CHECK(sigtimedwait(&sigio, NULL, &now) == -1 && errno == EAGAIN);
}

static void exercise(int fd, unsigned int threshold)
{
	struct snd_pcm_sw_params sw = {
		.period_step = 1, .avail_min = threshold, .start_threshold = 1, .stop_threshold = RING,
	};
	static int16_t buffer[RING];
	struct pollfd p = { .fd = fd, .events = POLLIN };
	unsigned long frames;
	unsigned int signals = 0;
	long before;

	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) == 0);
	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) == 0);
	CHECK(available(fd, SNDRV_PCM_STATE_PREPARED) == 0);
	/* The first blocking read auto-starts capture and waits on tsleep. */
	puts("WAKE blocking read");
	alarm(6);
	before = sleeps();
	CHECK(read(fd, buffer, threshold * sizeof(*buffer)) == (ssize_t)(threshold * sizeof(*buffer)));
	CHECK(sleeps() > before);
	alarm(0);

	/* Leave the running stream without a waiter past avail_min, then consume
	 * all but one period. That must take the fd back below the threshold. */
	CHECK(usleep((threshold / PERIOD + 2) * 100000) == 0);
	frames = available(fd, SNDRV_PCM_STATE_RUNNING);
	CHECK(frames >= threshold && poll(&p, 1, 0) == 1 && (p.revents & POLLIN));
	size_t bytes = (frames - PERIOD) * sizeof(*buffer);
	CHECK(read(fd, buffer, bytes) == (ssize_t)bytes);
	CHECK(poll(&p, 1, 0) == 0);

	/* A finite poll timeout could recheck readiness and hide a lost wakeup.
	 * Use only the PCM fd, with a separate alarm that always fails the test. */
	puts("WAKE poll");
	alarm(6);
	before = sleeps();
	CHECK(poll(&p, 1, -1) == 1 && (p.revents & POLLIN) && !(p.revents & (POLLERR | POLLHUP)));
	CHECK(sleeps() > before);
	alarm(0);
	frames = available(fd, SNDRV_PCM_STATE_RUNNING);
	CHECK(frames >= threshold);

	puts("WAKE SIGIO");
	alarm(8);
	async_cycle(fd, &signals);
	async_cycle(fd, &signals);
	alarm(0);
	CHECK(ioctl(fd, SNDRV_PCM_IOCTL_DROP) == 0);
	available(fd, SNDRV_PCM_STATE_SETUP);
	printf("WAKE_OK avail_min=%u poll_frames=%lu sigio=%u\n", threshold, frames, signals);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	CHECK(argc == 1 && strcmp(argv[0], "/pcm-wake") == 0);
	int fd = open_dummy();

	configure(fd);
	CHECK(signal(SIGALRM, timeout) != SIG_ERR);
	sigemptyset(&sigio);
	sigaddset(&sigio, SIGIO);
	CHECK(sigprocmask(SIG_BLOCK, &sigio, NULL) == 0);
	CHECK(fcntl(fd, F_SETOWN, getpid()) == 0);
	CHECK(fcntl(fd, F_SETSIG, SIGIO) == 0);
	exercise(fd, 4 * PERIOD);
	exercise(fd, 6 * PERIOD);
	CHECK(close(fd) == 0);
	puts("WAKE_PASS " GUEST_TAG);
	reboot(RB_AUTOBOOT);
	return 1;
}
