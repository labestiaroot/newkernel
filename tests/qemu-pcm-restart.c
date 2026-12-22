// SPDX-License-Identifier: GPL-2.0-only
/* Disposable QEMU init. A RUNNING PCM does not imply any DMA progress. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <sound/asound.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#if !defined(__arm__) || !defined(GUEST_TAG)
#error Build only through qemu-pcm-restart.py
#endif

enum { PERIOD = 64, STREAMS = 5 };
static int pcm[STREAMS];
static bool guest_verified;
static int current = -1, round_id = -1;

#define REQUIRE(condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "PCM_FAIL round=%d stream=%d line=%d %s (errno=%d)\n", \
			round_id, current, __LINE__, #condition, errno); \
		if (guest_verified) \
			reboot(RB_AUTOBOOT); \
		exit(1); \
	} \
} while (0)

static void guest_setup(void)
{
	char tag[sizeof(GUEST_TAG) + 1], cmdline[2048];
	cpu_set_t cpus;
	int fd;

	/* Do not open a device unless this is the matching temporary guest. */
	REQUIRE(getpid() == 1);
	REQUIRE(mount("proc", "/proc", "proc", 0, NULL) == 0);
	FILE *cmd = fopen("/proc/cmdline", "r");
	REQUIRE(cmd && fgets(cmdline, sizeof(cmdline), cmd));
	fclose(cmd);
	REQUIRE(strstr(cmdline, "rdinit=/pcm-restart") != NULL);
	REQUIRE(mount("sysfs", "/sys", "sysfs", 0, NULL) == 0);
	fd = open("/proc/device-tree/chosen/pcm-restart-tag", O_RDONLY);
	REQUIRE(fd >= 0 && read(fd, tag, sizeof(tag)) == sizeof(GUEST_TAG));
	REQUIRE(!memcmp(tag, GUEST_TAG, sizeof(GUEST_TAG)));
	close(fd);
	guest_verified = true;
	if (ICOUNT_SMOKE) {
		REQUIRE(sysconf(_SC_NPROCESSORS_ONLN) == 4);
		puts("PCM_CPUS 4");
	}

	REQUIRE(mount("devtmpfs", "/dev", "devtmpfs", 0, NULL) == 0);
	CPU_ZERO(&cpus);
	CPU_SET(CONTROL_CPU, &cpus);
	REQUIRE(sched_setaffinity(0, sizeof(cpus), &cpus) == 0);
	FILE *param = fopen("/sys/module/imx_sdma/parameters/ssi_ring_cache", "r");
	if (param) {
		int enabled = fgetc(param);

		REQUIRE(enabled == (RING_CACHE ? 'Y' : 'N'));
		printf("PCM_CACHE %c\n", enabled);
		fclose(param);
	} else {
		REQUIRE(errno == ENOENT);
		puts("PCM_CACHE absent");
		REQUIRE(!RING_CACHE);
	}
}

static void set_interval(struct snd_pcm_hw_params *hw, int key, unsigned int value)
{
	struct snd_interval *range = &hw->intervals[key - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

	range->integer = 1;
	range->min = range->max = value;
}

static void configure(int fd, bool main_out, unsigned int periods)
{
	const unsigned int ring = PERIOD * periods;
	struct snd_pcm_hw_params hw = { .rmask = UINT_MAX };
	struct snd_pcm_sw_params sw = { .period_step = 1, .avail_min = PERIOD,
					 .stop_threshold = ring, .start_threshold = ring };

	for (unsigned i = 0; i < sizeof(hw.intervals) / sizeof(hw.intervals[0]); i++)
		hw.intervals[i].max = UINT_MAX;
	hw.masks[SNDRV_PCM_HW_PARAM_ACCESS].bits[0] = 1u << SNDRV_PCM_ACCESS_RW_INTERLEAVED;
	hw.masks[SNDRV_PCM_HW_PARAM_FORMAT].bits[0] =
		1u << (main_out ? SNDRV_PCM_FORMAT_S16_LE : SNDRV_PCM_FORMAT_S24_LE);
	hw.masks[SNDRV_PCM_HW_PARAM_SUBFORMAT].bits[0] = 1u << SNDRV_PCM_SUBFORMAT_STD;
	set_interval(&hw, SNDRV_PCM_HW_PARAM_CHANNELS, main_out ? 16 : 2);
	set_interval(&hw, SNDRV_PCM_HW_PARAM_RATE, 44100);
	set_interval(&hw, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
	set_interval(&hw, SNDRV_PCM_HW_PARAM_PERIODS, periods);
	set_interval(&hw, SNDRV_PCM_HW_PARAM_BUFFER_SIZE, ring);
	REQUIRE(ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &hw) == 0);

	/* Match ALSA's boundary, preventing playback autostart while priming. */
	while (sw.start_threshold <= (LONG_MAX - ring) / 2)
		sw.start_threshold *= 2;
	REQUIRE(ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) == 0);
	REQUIRE(sw.boundary == sw.start_threshold);
}

static int card_id(const char *alias)
{
	char link[32], extra;
	int id;
	ssize_t size = readlink(alias, link, sizeof(link) - 1);

	REQUIRE(size > 0);
	link[size] = '\0';
	REQUIRE(sscanf(link, "card%d%c", &id, &extra) == 1 && id >= 0);
	return id;
}

static void open_streams(unsigned int periods)
{
	int main_card = card_id("/proc/asound/ak4458audio");
	int io_card = card_id("/proc/asound/ak4452audio");

	REQUIRE(main_card != io_card);
	/* Master output, headphone output/input, send/return. */
	for (int i = 0; i < STREAMS; i++) {
		char path[64];

		current = i;
		snprintf(path, sizeof(path), "/dev/snd/pcmC%dD%d%c",
			 i ? io_card : main_card, i >= 3, i == 2 || i == 4 ? 'c' : 'p');
		pcm[i] = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
		REQUIRE(pcm[i] >= 0);
	}
	for (int i = 0; i < STREAMS; i++) {
		current = i;
		configure(pcm[i], i == 0, periods);
	}
}

static uint64_t clock_ns(clockid_t clock)
{
	struct timespec now;

	REQUIRE(clock_gettime(clock, &now) == 0);
	return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static uint64_t timestamp(void)
{
	return clock_ns(CLOCK_MONOTONIC);
}

static void expect_stream(int index, snd_pcm_state_t state)
{
	struct snd_pcm_status status = { 0 };

	current = index;
	REQUIRE(ioctl(pcm[index], SNDRV_PCM_IOCTL_STATUS, &status) == 0);
	REQUIRE(status.state == state);
}

static void expect_state(snd_pcm_state_t state)
{
	for (int i = 0; i < STREAMS; i++)
		expect_stream(i, state);
}

static void drop_all(void)
{
	/* SSI3 consumes SSI2's clock. Shut down both slave streams first. */
	for (int i = STREAMS - 1; i >= 0; i--) {
		current = i;
		REQUIRE(ioctl(pcm[i], SNDRV_PCM_IOCTL_DROP) == 0);
	}
}

static void cycle(uint64_t elapsed[5], unsigned int periods)
{
	static const int order[] = { 0, 1, 3, 2, 4 };
	static unsigned char zeros[PERIOD * 16 * 2];
	uint64_t t = timestamp();

	if (round_id)
		drop_all();
	elapsed[0] = timestamp() - t;
	t = timestamp();
	for (int i = 0; i < STREAMS; i++) {
		current = order[i];
		REQUIRE(ioctl(pcm[current], SNDRV_PCM_IOCTL_PREPARE) == 0);
	}
	elapsed[1] = timestamp() - t;
	t = timestamp();
	for (int i = 0; i < 3; i++) {
		current = order[i];
		for (unsigned int n = 0; n < periods; n++) {
			struct snd_xferi xfer = { .buf = zeros, .frames = PERIOD };

			REQUIRE(ioctl(pcm[current], SNDRV_PCM_IOCTL_WRITEI_FRAMES, &xfer) == 0);
			REQUIRE(xfer.result == PERIOD);
		}
	}
	elapsed[2] = timestamp() - t;
	expect_state(SNDRV_PCM_STATE_PREPARED);
	t = timestamp();
	for (int i = 0; i < STREAMS; i++) {
		current = order[i];
		REQUIRE(ioctl(pcm[current], SNDRV_PCM_IOCTL_START) == 0);
	}
	elapsed[3] = timestamp() - t;
	t = timestamp();
	expect_state(SNDRV_PCM_STATE_RUNNING);
	elapsed[4] = timestamp() - t;
	REQUIRE(sched_getcpu() == CONTROL_CPU);
}

static void trace_set(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY | O_TRUNC);

	REQUIRE(fd >= 0 && write(fd, value, strlen(value)) == (ssize_t)strlen(value));
	REQUIRE(close(fd) == 0);
}

static void setup_trace(void)
{
	/* A kernel without the worker symbol cannot provide a useful zero. */
	FILE *symbols = fopen("/proc/kallsyms", "r");
	char line[256];
	bool found = false;

	REQUIRE(symbols);
	while (fgets(line, sizeof(line), symbols)) {
		if (strstr(line, " sdma_channel_terminate_work")) {
			found = true;
			break;
		}
	}
	fclose(symbols);
	REQUIRE(found);
	REQUIRE(mount("tracefs", "/sys/kernel/tracing", "tracefs", 0, NULL) == 0);
	REQUIRE(chdir("/sys/kernel/tracing") == 0);
	trace_set("tracing_on", "0");
	trace_set("buffer_size_kb", "1024");
	trace_set("events/workqueue/workqueue_execute_start/enable", "1");
}

static void begin_trace(void)
{
	trace_set("trace", "\n");
	trace_set("tracing_on", "1");
	trace_set("trace_marker", "pcm-restart-begin");
}

static void end_trace(unsigned int periods)
{
	char line[512];
	unsigned int starts[4] = { 0 }, total = 0, begins = 0, ends = 0;
	FILE *stream;

	trace_set("trace_marker", "pcm-restart-end");
	trace_set("tracing_on", "0");
	for (int cpu = 0; cpu < 4; cpu++) {
		char path[64];
		int checked = 0;
		unsigned long count;

		snprintf(path, sizeof(path), "per_cpu/cpu%d/stats", cpu);
		stream = fopen(path, "r");
		REQUIRE(stream);
		while (fgets(line, sizeof(line), stream)) {
			if (sscanf(line, "overrun: %lu", &count) == 1 ||
			    sscanf(line, "commit overrun: %lu", &count) == 1 ||
			    sscanf(line, "dropped events: %lu", &count) == 1) {
				REQUIRE(count == 0);
				checked++;
			}
		}
		REQUIRE(feof(stream) && checked == 3);
		fclose(stream);
	}
	stream = fopen("trace", "r");
	REQUIRE(stream);
	while (fgets(line, sizeof(line), stream)) {
		/* A cache hit on every ring can legitimately leave the trace quiet. */
		if (strstr(line, "pcm-restart-begin"))
			begins++;
		if (strstr(line, "pcm-restart-end"))
			ends++;
		if (!strstr(line, "workqueue_execute_start:"))
			continue;
		total++;
		if (strstr(line, "sdma_channel_terminate_work")) {
			char *field = strchr(line, '[');
			unsigned int cpu;

			REQUIRE(field && sscanf(field, "[%u]", &cpu) == 1 && cpu < 4);
			starts[cpu]++;
		}
	}
	REQUIRE(feof(stream) && begins == 1 && ends == 1);
	fclose(stream);
	printf("PCM_WORK %u %u %u %u %u\n", total, starts[0], starts[1], starts[2], starts[3]);
	REQUIRE(!starts[3]);
	/* The four-period ring must exercise the uncached fallback. */
	REQUIRE((RING_CACHE && periods == 2) || starts[0] + starts[1] + starts[2] > 0);
}

struct elapsed {
	uint64_t wall, thread;
};

static struct elapsed measure(int fd, unsigned long request)
{
	uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID);
	uint64_t start = timestamp();

	if (request) {
		REQUIRE(ioctl(fd, request) == 0);
	} else {
		struct timespec delay = { .tv_nsec = 2100000 };

		REQUIRE(clock_nanosleep(CLOCK_MONOTONIC, 0, &delay, NULL) == 0);
	}
	uint64_t wall = timestamp() - start;
	return (struct elapsed){ wall, clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu };
}

struct counters {
	unsigned int events, retries, hangs;
};

/* Read only at trial boundaries, never between DROP and PREPARE. */
static struct counters timer_sample(void)
{
	struct counters result = { 0 };
	FILE *file = fopen("/proc/timer_list", "r");
	char line[256];
	int cpu = -1, fields = 0;

	REQUIRE(file);
	while (fgets(line, sizeof(line), file)) {
		if (sscanf(line, "cpu: %d", &cpu) == 1 || cpu != CONTROL_CPU)
			continue;
		if (sscanf(line, " .nr_events : %u", &result.events) == 1)
			fields |= 1;
		if (sscanf(line, " .nr_retries : %u", &result.retries) == 1)
			fields |= 2;
		if (sscanf(line, " .nr_hangs : %u", &result.hangs) == 1)
			fields |= 4;
	}
	REQUIRE(feof(file) && fields == 7);
	fclose(file);
	return result;
}

static void capture_gap(void)
{
	enum { IMMEDIATE, DELAYED, SLEEP_ONLY, TRIALS, RETURN_CAPTURE = 4 };
	static struct sample {
		struct elapsed start, drop, gap, prepare;
	} samples[TRIALS][RESTARTS];
	struct counters timer[TRIALS + 1];
	int fd = pcm[RETURN_CAPTURE];

	/* After the group run, leave four peers open and prepared throughout. */
	for (int i = 0; i < STREAMS; i++) {
		current = i;
		REQUIRE(ioctl(pcm[i], SNDRV_PCM_IOCTL_PREPARE) == 0);
	}
	expect_state(SNDRV_PCM_STATE_PREPARED);
	timer[0] = timer_sample();
	for (int trial = 0; trial < TRIALS; trial++) {
		for (round_id = 1; round_id <= RESTARTS; round_id++) {
			struct sample *s = &samples[trial][round_id - 1];

			if (trial != SLEEP_ONLY) {
				s->start = measure(fd, SNDRV_PCM_IOCTL_START);
				expect_stream(RETURN_CAPTURE, SNDRV_PCM_STATE_RUNNING);
				s->drop = measure(fd, SNDRV_PCM_IOCTL_DROP);
			}
			if (trial != IMMEDIATE)
				s->gap = measure(fd, 0);
			if (trial != SLEEP_ONLY)
				s->prepare = measure(fd, SNDRV_PCM_IOCTL_PREPARE);
			REQUIRE(sched_getcpu() == CONTROL_CPU);
		}
		timer[trial + 1] = timer_sample();
		expect_state(SNDRV_PCM_STATE_PREPARED);
	}

	/* Keep the console out of all three windows. */
	for (int trial = 0; trial < TRIALS; trial++) {
		struct counters a = timer[trial], b = timer[trial + 1];

		REQUIRE(b.events >= a.events && b.retries >= a.retries && b.hangs >= a.hangs);
		printf("PCM_TIMERS %d %u %u %u END\n", trial, b.events - a.events,
		       b.retries - a.retries, b.hangs - a.hangs);
		for (int i = 0; i < RESTARTS; i++) {
			struct sample *s = &samples[trial][i];

			printf("PCM_GAP %d %d %llu %llu %llu %llu %llu %llu %llu %llu END\n",
			       trial, i + 1, s->start.wall, s->start.thread, s->drop.wall,
			       s->drop.thread, s->gap.wall, s->gap.thread, s->prepare.wall,
			       s->prepare.thread);
		}
	}
}

static void run_stage(unsigned int periods)
{
	static uint64_t times[RESTARTS + 1][5];

	round_id = 0;
	open_streams(periods);
	cycle(times[0], periods);
	if (CHECK_WORK)
		begin_trace();
	for (round_id = 1; round_id <= RESTARTS; round_id++)
		cycle(times[round_id], periods);
	if (CHECK_WORK)
		end_trace(periods);
	drop_all();
	if (CAPTURE_GAP)
		capture_gap();
	for (int i = STREAMS - 1; i >= 0; i--) {
		current = i;
		REQUIRE(close(pcm[i]) == 0);
	}
	for (int i = 1; i <= RESTARTS; i++)
		printf("PCM_NS %d %llu %llu %llu %llu %llu\n", i, times[i][0],
		       times[i][1], times[i][2], times[i][3], times[i][4]);
	printf("PCM_PASS streams=5 restarts=%d cache=%d cpu=%d periods=%u\n",
	       RESTARTS, RING_CACHE, CONTROL_CPU, periods);
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	guest_setup();
	if (CHECK_WORK)
		setup_trace();
	if (REOPEN) {
		static const unsigned int plan[] = { 2, 4, 2 };

		for (unsigned int i = 0; i < sizeof(plan) / sizeof(plan[0]); i++) {
			printf("PCM_STAGE %u periods=%u\n", i + 1, plan[i]);
			run_stage(plan[i]);
		}
		puts("PCM_REOPEN_PASS");
	} else {
		run_stage(PERIODS);
	}
	reboot(RB_AUTOBOOT);
	return 1;
}
