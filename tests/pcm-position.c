// SPDX-License-Identifier: GPL-2.0-only
/* Drive two equal streams, one of which skips position queries between periods. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
struct timespec64 { s64 tv_sec; long tv_nsec; };

#define BITS_PER_LONG (__SIZEOF_LONG__ * 8)
#define NSEC_PER_SEC 1000000000L
#define HZ 100
#define EPIPE 32
#define likely(x) (x)
#define unlikely(x) (x)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define do_div(n, base) ({ u32 r = (n) % (base); (n) /= (base); r; })
#define div_u64(n, base) ((n) / (base))
#define max(a, b) ((a) > (b) ? (a) : (b))
static int last_set(u32 x) { return x ? 32 - __builtin_clz(x) : 0; }
#define fls(x) last_set(x)
#include <reciprocal.h>

enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum { SNDRV_PCM_STATE_PREPARED, SNDRV_PCM_STATE_RUNNING, SNDRV_PCM_STATE_XRUN, SNDRV_PCM_STATE_DRAINING };
enum { SNDRV_PCM_TSTAMP_NONE, SNDRV_PCM_TSTAMP_ENABLE };
enum { SNDRV_PCM_AUDIO_TSTAMP_TYPE_COMPAT, SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT };
#define SNDRV_PCM_POS_XRUN ((snd_pcm_uframes_t)-1)
#define SNDRV_PCM_INFO_BATCH 0x10
#define XRUN_DEBUG_JIFFIESCHECK 4

struct config { u32 type_requested, report_delay; };
struct report { u32 actual_type; };
struct snd_pcm_mmap_status { snd_pcm_uframes_t hw_ptr; struct timespec64 tstamp, audio_tstamp; };
struct snd_pcm_mmap_control { snd_pcm_uframes_t appl_ptr, avail_min; };
struct snd_pcm_runtime {
	int state;
	snd_pcm_uframes_t avail_max, hw_ptr_base, hw_ptr_interrupt;
	unsigned long hw_ptr_jiffies, hw_ptr_buffer_jiffies;
	snd_pcm_sframes_t delay;
	u64 hw_ptr_wrap;
	unsigned int rate;
	snd_pcm_uframes_t period_size, buffer_size, min_align;
	unsigned int no_period_wakeup, hw_ptr_by_period;
	int tstamp_mode;
	snd_pcm_uframes_t stop_threshold, silence_size, boundary, twake;
	int sleep, tsleep;
	struct { unsigned int info; } hw;
	struct config audio_tstamp_config;
	struct report audio_tstamp_report;
	struct timespec64 driver_tstamp;
	struct snd_pcm_mmap_status *status;
	struct snd_pcm_mmap_control *control;
	snd_pcm_uframes_t irq_period_size;
	struct reciprocal_value irq_period_recip;
};
struct snd_pcm_substream;
struct snd_pcm_ops {
	snd_pcm_uframes_t (*pointer)(struct snd_pcm_substream *);
	int (*get_time_info)(struct snd_pcm_substream *, struct timespec64 *, struct timespec64 *,
			     struct config *, struct report *);
};
struct snd_pcm_substream {
	struct snd_pcm_runtime *runtime;
	const struct snd_pcm_ops *ops;
	void *pcm;
	int stream;
};

/* The device position is shared. Everything else exists once per stream. */
static unsigned long jiffies;
static snd_pcm_uframes_t position;
static struct side {
	struct snd_pcm_substream sub;
	struct snd_pcm_runtime rt;
	struct snd_pcm_mmap_status status;
	struct snd_pcm_mmap_control control;
	unsigned long queries, wakes, stops;
} side[2];
static unsigned long seed, step;

#define SIDE(s) ((s) == &side[1].sub ? &side[1] : &side[0])
#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "line %d seed %lu step %lu failed %s\n", __LINE__, seed, step, #expr); \
		exit(1); \
	} \
} while (0)

static snd_pcm_uframes_t pointer(struct snd_pcm_substream *s)
{
	SIDE(s)->queries++;
	return position;
}
static const struct snd_pcm_ops ops = { .pointer = pointer };

static void snd_pcm_gettime(struct snd_pcm_runtime *rt, struct timespec64 *ts)
{
	*ts = (struct timespec64) { jiffies / HZ, jiffies % HZ * (NSEC_PER_SEC / HZ) };
}

static snd_pcm_uframes_t snd_pcm_avail(struct snd_pcm_substream *s)
{
	struct snd_pcm_runtime *rt = s->runtime;
	snd_pcm_sframes_t avail = rt->status->hw_ptr - rt->control->appl_ptr;

	if (s->stream == SNDRV_PCM_STREAM_PLAYBACK)
		avail += rt->buffer_size;
	if (avail < 0)
		avail += rt->boundary;
	else if (avail >= (snd_pcm_sframes_t)rt->boundary)
		avail -= rt->boundary;
	return avail;
}

static void __snd_pcm_xrun(struct snd_pcm_substream *s)
{
	s->runtime->state = SNDRV_PCM_STATE_XRUN;
	SIDE(s)->stops++;
}

static void wake_up(int *queue) { ++*queue; }
#define wq_has_sleeper(queue) true
#define snd_pcm_drain_done(s) __snd_pcm_xrun(s)
#define snd_pcm_playback_silence(s, ptr) abort()
#define snd_BUG_ON(x) CHECK(!(x))
#define snd_pcm_debug_name(s, name, len) ((void)(name))
#define printk_ratelimit() true
#define pcm_err(...) abort()
#define trace_hwptr(s, pos, irq) ((void)0)
#define trace_hw_ptr_error(s, reason) ((void)0)
#define xrun_debug(s, mask) 0
#define hw_ptr_error(s, irq, reason, fmt, ...) ((void)0)
#define snd_pcm_copy_old_status(runtime) ((void)0) /* no program maps a page here */

#include <pcm-under-test.h>

static unsigned long roll(unsigned long n)
{
	static u32 x = 2463534242u;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return x % n;
}

static void prepare(void)
{
	position = 0;
	for (int i = 0; i < 2; i++) {
		struct snd_pcm_runtime *rt = &side[i].rt;

		side[i].status = (struct snd_pcm_mmap_status) { 0 };
		side[i].control.appl_ptr = side[i].sub.stream ? 0 : rt->buffer_size;
		rt->hw_ptr_base = rt->hw_ptr_interrupt = rt->hw_ptr_wrap = 0;
		rt->hw_ptr_jiffies = jiffies;
		rt->state = SNDRV_PCM_STATE_RUNNING;
	}
}

static void compare(void)
{
	struct snd_pcm_runtime a = side[0].rt, b = side[1].rt;

	a.status = b.status = NULL;
	a.control = b.control = NULL;
	a.hw_ptr_by_period = b.hw_ptr_by_period = 0;
	CHECK(!memcmp(&a, &b, sizeof(a)));
	CHECK(!memcmp(&side[0].status, &side[1].status, sizeof(side[0].status)));
	CHECK(!memcmp(&side[0].control, &side[1].control, sizeof(side[0].control)));
	CHECK(side[0].wakes == side[1].wakes && side[0].stops == side[1].stops);
}

static void both(int (*update)(struct snd_pcm_substream *))
{
	int first;

	if (side[0].rt.state != SNDRV_PCM_STATE_RUNNING)
		return;
	first = update(&side[0].sub);
	CHECK(update(&side[1].sub) == first);
	compare();
}

static int period_interrupt(struct snd_pcm_substream *s)
{
	return snd_pcm_update_hw_ptr0(s, 1);
}

static void configure(bool capture, bool wakeup, bool tstamp)
{
	static const unsigned int periods[] = { 32, 64, 96, 441, 1024 };
	snd_pcm_uframes_t period = periods[roll(5)], buffer = period * (2 + roll(7));
	snd_pcm_uframes_t boundary = buffer;

	/*
	 * A short boundary makes the counters wrap in one run. Without interrupts
	 * the core advances by the elapsed time, which must not wrap them twice.
	 */
	while (boundary < 40 * buffer || (!wakeup && boundary < 44100))
		boundary *= 2;
	memset(side, 0, sizeof(side));
	for (int i = 0; i < 2; i++) {
		side[i].control.avail_min = period;
		side[i].sub = (struct snd_pcm_substream) { &side[i].rt, &ops, NULL, capture };
		side[i].rt = (struct snd_pcm_runtime) {
			.rate = 44100, .period_size = period, .buffer_size = buffer, .min_align = 1,
			.hw_ptr_buffer_jiffies = buffer * HZ / 44100 + 1,
			.no_period_wakeup = !wakeup, .hw_ptr_by_period = i,
			.tstamp_mode = tstamp ? SNDRV_PCM_TSTAMP_ENABLE : SNDRV_PCM_TSTAMP_NONE,
			.audio_tstamp_report.actual_type = SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT,
			.stop_threshold = buffer, .boundary = boundary,
			.hw.info = SNDRV_PCM_INFO_BATCH, .status = &side[i].status, .control = &side[i].control,
			.irq_period_size = period, .irq_period_recip = reciprocal_value(period),
		};
	}
	prepare();
}

static void transfer(void)
{
	snd_pcm_uframes_t avail, frames, twake = roll(2) ? roll(side[0].rt.period_size) + 1 : 0;

	for (int i = 0; i < 2; i++)
		side[i].rt.twake = twake;
	both(snd_pcm_update_hw_ptr);
	avail = snd_pcm_avail(&side[0].sub);
	frames = roll(4) ? min(avail, side[0].rt.period_size) : 0;
	for (int i = 0; i < 2; i++) {
		side[i].rt.twake = 0;
		side[i].control.appl_ptr = (side[i].control.appl_ptr + frames) % side[i].rt.boundary;
	}
}

static void run(bool capture, bool wakeup, bool tstamp)
{
	unsigned long transfers = 0, first, second;

	configure(capture, wakeup, tstamp);
	for (step = 0; step < 4000; step++) {
		jiffies += roll(50) ? roll(2) : roll(40);
		if (side[0].rt.state != SNDRV_PCM_STATE_RUNNING)
			prepare();
		switch (roll(16)) {
		case 0:	/* Resuming after a pause invalidates the time of the last look. */
			for (int i = 0; wakeup && i < 2; i++)
				side[i].rt.hw_ptr_jiffies = jiffies - HZ * 1000;
			break;
		case 1:	/* An interrupt that brings no new period. */
			if (wakeup)
				both(period_interrupt);
			break;
		case 2 ... 7:	/* One period, or several after a late interrupt. */
			for (unsigned long n = roll(20) ? 1 : 1 + roll(3); n; n--) {
				position = (position + side[0].rt.period_size) % side[0].rt.buffer_size;
				if (wakeup)
					both(period_interrupt);
			}
			break;
		default:
			first = side[0].queries;
			second = side[1].queries;
			transfer();
			if (side[0].queries == first)
				break;
			transfers++;
			/* Only periods with an interrupt and without timestamps are skipped. */
			CHECK(side[1].queries - second == !(wakeup && !tstamp));
		}
	}
	CHECK(transfers > 1000);
}

/* Without the promise, a transfer must see a position between two periods. */
static void fine_grained(void)
{
	configure(true, true, false);
	position = 7;
	CHECK(!snd_pcm_update_hw_ptr(&side[0].sub) && side[0].status.hw_ptr == 7);
	CHECK(side[0].queries == 1);
}

int main(void)
{
	for (seed = 0; seed < 400; seed++)
		run(seed & 1, seed & 2, seed & 4);
	fine_grained();
	printf("400 streams: same state with and without position queries between periods\n");
	return 0;
}
