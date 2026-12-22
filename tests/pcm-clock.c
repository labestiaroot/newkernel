// SPDX-License-Identifier: GPL-2.0-only
/* Model the clock and the PCM state already sampled by the pointer callback. */
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
typedef long snd_pcm_sframes_t;
typedef unsigned long snd_pcm_uframes_t;
enum { SNDRV_PCM_TSTAMP_ENABLE = 1, SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT = 1 };
enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
#define NSEC_PER_SEC 1000000000L
#define WRAP_FRAME (UINT64_MAX / NSEC_PER_SEC + 1)
#define BOUNDARY (1UL << 30)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

struct timespec64 { s64 tv_sec; long tv_nsec; };
struct snd_pcm_mmap_status {
	snd_pcm_uframes_t hw_ptr;
	struct timespec64 audio_tstamp, tstamp;
};
struct snd_pcm_runtime {
	int tstamp_mode;
	struct { bool report_delay; } audio_tstamp_config;
	struct { unsigned int actual_type; } audio_tstamp_report;
	u64 hw_ptr_wrap;
	snd_pcm_sframes_t delay;
	unsigned int rate;
	struct snd_pcm_mmap_status *status;
	struct timespec64 driver_tstamp;
};
struct snd_pcm_ops { void (*get_time_info)(void); };
struct snd_pcm_substream {
	int stream;
	struct snd_pcm_runtime *runtime;
	const struct snd_pcm_ops *ops;
};

static struct snd_pcm_mmap_status status;
static struct snd_pcm_runtime rt = {
	.status = &status, .tstamp_mode = SNDRV_PCM_TSTAMP_ENABLE, .rate = 48000,
};
static struct snd_pcm_ops ops;
static struct snd_pcm_substream pcm = { .runtime = &rt, .ops = &ops };
static long reads;
static unsigned long divisions;

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "line %d rate=%u frames=%" PRIu64 " delay=%ld failed %s\n", \
			__LINE__, rt.rate, rt.hw_ptr_wrap + status.hw_ptr, rt.delay, #expr); \
		exit(1); \
	} \
} while (0)

static void snd_pcm_gettime(struct snd_pcm_runtime *runtime, struct timespec64 *out)
{
	CHECK(runtime == &rt);
	*out = (struct timespec64) { 100, ++reads };
}

/* do_div updates the dividend in place and returns the remainder. */
u32 divide(u64 *n, u32 divisor)
{
	divisions++;
	u32 remainder = *n % divisor;
	*n /= divisor;
	return remainder;
}

#define do_div(n, d) divide(&(n), (d))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define div_u64(n, d) ((u64)(n) / (u32)(d))
#define ns_to_timespec64(ns) ((struct timespec64) { \
	(s64)(ns) / NSEC_PER_SEC, (s64)(ns) % NSEC_PER_SEC })

#include <pcm-under-test.h>

static bool equal(struct timespec64 a, struct timespec64 b)
{
	return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

/* The application sees a new clock pair only when the audio time changes. */
static struct timespec64 sample(u64 frames, struct timespec64 audio)
{
	struct timespec64 old = status.audio_tstamp, old_time = status.tstamp;
	struct timespec64 current = { 99, reads + 1 };
	long next = reads + 1;

	rt.hw_ptr_wrap = frames - frames % BOUNDARY;
	status.hw_ptr = frames % BOUNDARY;
	update_audio_tstamp(&pcm, &current, &audio);
	CHECK(equal(status.audio_tstamp, audio));
	CHECK(equal(status.tstamp, equal(old, audio) ? old_time : current));
	CHECK(reads == next && rt.driver_tstamp.tv_sec == 100 && rt.driver_tstamp.tv_nsec == next);
	return audio;
}

static struct timespec64 from_pointer(u64 frames)
{
	return sample(frames, (struct timespec64) { -1, 0 });
}

static void check_time(u64 raw, u64 adjusted)
{
	struct timespec64 expected = {
		.tv_sec = adjusted / rt.rate,
		.tv_nsec = adjusted % rt.rate * NSEC_PER_SEC / rt.rate,
	};
	struct timespec64 got = from_pointer(raw);
	CHECK(equal(got, expected));
}

static void boundaries(void)
{
	check_time(WRAP_FRAME - 1, WRAP_FRAME - 1);
	struct timespec64 before = status.audio_tstamp;
	struct timespec64 after = from_pointer(WRAP_FRAME);
	printf("frame %" PRIu64 " at %u Hz, %" PRId64 ".%09ld -> %" PRId64 ".%09ld\n",
	       WRAP_FRAME, rt.rate, before.tv_sec, before.tv_nsec, after.tv_sec, after.tv_nsec);
	if (BASELINE)
		CHECK(after.tv_sec == 0 && after.tv_nsec == 6051);
	else
		check_time(WRAP_FRAME, WRAP_FRAME);

	rt.audio_tstamp_config.report_delay = true;
	rt.delay = 5;
	struct timespec64 early = from_pointer(4);
	printf("playback frame 4 with delay 5, %" PRId64 ".%09ld\n", early.tv_sec, early.tv_nsec);
	if (BASELINE)
		CHECK(early.tv_sec == 384307 && early.tv_nsec == 168181448);
	else
		CHECK(!early.tv_sec && !early.tv_nsec);
	rt.audio_tstamp_config.report_delay = false;
	rt.delay = 0;
}

/* Sweep all fractional remainders in each width, in playback order. */
static void frame_width(void)
{
	const u64 first_wide = (u64)UINT32_MAX + 1;
	unsigned long before = divisions;
	for (u64 f = first_wide - rt.rate; f < first_wide; f++)
		check_time(f, f);
	unsigned long split = divisions;
	for (u64 f = first_wide; f < first_wide + rt.rate; f++)
		check_time(f, f);
	printf("%u Hz, do_div calls in one second below 2^32 frames = %lu, above = %lu\n",
	       rt.rate, split - before, divisions - split);
}

static void conversion(void)
{
	static const u32 rates[] = { 44100, 48000, 8000, 96000, 192000, 44117 };
	for (size_t i = 0; i < COUNT(rates); i++) {
		rt.rate = rates[i];
		/* Sweep every fractional frame at startup and beyond 32-bit seconds. */
		u64 late = (UINT64_C(1) << 32) * rt.rate;
		for (u32 rem = 0; rem < rt.rate; rem++) {
			check_time(rem, rem);
			check_time(late + rem, late + rem);
		}
		if (rt.rate == 44100 || rt.rate == 48000)
			frame_width();
		const u64 edges[] = { rt.rate, BOUNDARY, UINT32_MAX, WRAP_FRAME, UINT64_C(1) << 63 };
		for (size_t j = 0; j < COUNT(edges); j++) {
			check_time(edges[j] - 1, edges[j] - 1);
			check_time(edges[j], edges[j]);
			check_time(edges[j] + 1, edges[j] + 1);
		}
		check_time(UINT64_MAX, UINT64_MAX);
	}
}

static void delays(u32 rate)
{
	const u64 magnitude = (u64)LONG_MAX + 1;
	const u64 last = UINT32_MAX;
	const struct {
		u64 pointer;
		long delay;
		u64 playback, capture;
	} cases[] = {
		{ 4, 5, 0, 9 }, { 4, -5, 9, 0 },
		{ 5, 5, 0, 10 }, { 5, -5, 10, 0 }, { 6, 0, 6, 6 },
		{ 44100, 1, 44099, 44101 }, { 44100, -1, 44101, 44099 },
		{ last, 1, last - 1, last + 1 }, { last, -1, last + 1, last - 1 },
		{ last + 1, 1, last, last + 2 }, { last + 1, -1, last + 2, last },
		{ WRAP_FRAME, 2, WRAP_FRAME - 2, WRAP_FRAME + 2 },
		{ BOUNDARY, -2, BOUNDARY + 2, BOUNDARY - 2 },
		{ 1, LONG_MIN, magnitude + 1, 0 }, { 1, LONG_MAX, 0, magnitude },
		{ UINT64_MAX, 0, UINT64_MAX, UINT64_MAX },
	};
	rt.rate = rate;
	for (size_t i = 0; i < COUNT(cases); i++) {
		rt.delay = cases[i].delay;
		for (int capture = 0; capture <= 1; capture++) {
			pcm.stream = capture ? SNDRV_PCM_STREAM_CAPTURE : SNDRV_PCM_STREAM_PLAYBACK;
			rt.audio_tstamp_config.report_delay = false;
			check_time(cases[i].pointer, cases[i].pointer);
			rt.audio_tstamp_config.report_delay = true;
			check_time(cases[i].pointer, capture ? cases[i].capture : cases[i].playback);
		}
	}
}

static void sources(void)
{
	/* Cross an ALSA boundary, repeat a pointer, then change only tv_sec. */
	check_time(BOUNDARY - 1, BOUNDARY - 1);
	check_time(BOUNDARY, BOUNDARY);
	check_time(BOUNDARY, BOUNDARY);
	check_time(BOUNDARY + rt.rate, BOUNDARY + rt.rate);
	rt.audio_tstamp_report.actual_type = 2;
	check_time(7, 7); /* no hardware callback */

	/* Hardware already supplied the audio time. A second call would abort. */
	ops.get_time_info = abort;
	struct timespec64 supplied = { 300, 12 };
	CHECK(equal(sample(7, supplied), supplied));
	CHECK(equal(sample(8, supplied), supplied));
	rt.audio_tstamp_report.actual_type = SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT;
	check_time(8, 8); /* hardware demoted to the pointer clock */

	rt.tstamp_mode = 0;
	struct timespec64 audio = supplied, current = { 1, 2 };
	struct timespec64 previous = status.audio_tstamp, paired = status.tstamp;
	struct timespec64 driver = rt.driver_tstamp;
	long count = reads;
	status.hw_ptr++;
	update_audio_tstamp(&pcm, &current, &audio);
	CHECK(equal(audio, supplied) && equal(status.audio_tstamp, previous));
	CHECK(equal(status.tstamp, paired) && equal(rt.driver_tstamp, driver) && reads == count);
	rt.tstamp_mode = SNDRV_PCM_TSTAMP_ENABLE;
	ops.get_time_info = NULL;
}

int main(void)
{
	boundaries();
	sources();
	if (!BASELINE) {
		conversion();
		delays(44100);
		delays(48000);
	}
	printf("PCM timestamp checks passed (%ld clock reads)\n", reads);
	return 0;
}
