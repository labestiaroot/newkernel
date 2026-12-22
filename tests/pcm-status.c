// SPDX-License-Identifier: GPL-2.0-only
/* Host model of the ARM32 PCM ioctl boundary. No device access. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "PCM status case %d line %d: %s\n", cases, __LINE__, #expr); \
	exit(1); \
} } while (0)

typedef uint32_t u32, snd_pcm_uframes_t;
typedef int32_t snd_pcm_sframes_t;
enum { SNDRV_PCM_STREAM_PLAYBACK, CAPTURE };
enum { SNDRV_PCM_STATE_OPEN, PREPARED = 2, RUNNING, XRUN, DRAINING };
enum { SNDRV_PCM_AUDIO_TSTAMP_TYPE_COMPAT, SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT,
       SNDRV_PCM_AUDIO_TSTAMP_TYPE_LINK };
enum { SNDRV_PCM_INFO_HAS_WALL_CLOCK = 1, SNDRV_PCM_TSTAMP_ENABLE = 1 };

/* The wide intermediate and the reply differ in timestamp width and padding. */
#define STATUS_FIELDS(T) \
	T trigger_tstamp_sec, trigger_tstamp_nsec, tstamp_sec, tstamp_nsec; \
	u32 appl_ptr, hw_ptr; int32_t delay; \
	u32 avail, avail_max, overrange, suspended_state, audio_tstamp_data; \
	T audio_tstamp_sec, audio_tstamp_nsec, driver_tstamp_sec, driver_tstamp_nsec; \
	u32 audio_tstamp_accuracy
struct snd_pcm_status64 { u32 state, pad; STATUS_FIELDS(int64_t); uint8_t reserved[20]; };
struct snd_pcm_status32 { u32 state; STATUS_FIELDS(int32_t); uint8_t reserved[36]; };
_Static_assert(sizeof(struct snd_pcm_status32) == 108, "status32 width");
_Static_assert(sizeof(struct snd_pcm_status64) == 128, "status64 width");

struct timespec64 { int64_t tv_sec, tv_nsec; };
struct playback_status { u32 hw_ptr; struct timespec64 tstamp, audio_tstamp; };
struct control { u32 appl_ptr; };
struct snd_pcm_runtime {
	u32 state, suspended_state, tstamp_mode, buffer_size, boundary, avail_max, overrange;
	int32_t delay, buffer_accessing;
	struct { u32 info; } hw;
	struct { u32 type_requested; } audio_tstamp_config;
	struct { u32 valid; } audio_tstamp_report;
	struct timespec64 trigger_tstamp, driver_tstamp;
	struct playback_status *status;
	struct control *control;
};
struct snd_pcm_substream { struct snd_pcm_runtime *runtime; int stream; };

static int cases, samples, updates, copies, get_calls, sync_error;
static bool moving, xrun, get_fault, copy_fault;
static u32 next_hw;

#define __user
#define guard(name) (void)
#define scoped_guard(name, substream) if (1)
#define atomic_inc_unless_negative(p) (*(p) >= 0 && ++*(p))
#define atomic_dec(p) (--*(p))
#define snd_pcm_dma_buffer_sync(s, dir) ((void)(s))
#define snd_pcm_unpack_audio_tstamp_config(d, c) ((c)->type_requested = (d) & 15)
#define snd_pcm_pack_audio_tstamp_report(d, a, r) (*(d) |= 0x30000, *(a) = 61)
#define snd_pcm_gettime(r, t) (*(t) = (struct timespec64){ 23, 29 })
#define get_user(dst, src) (get_calls++, get_fault ? -EFAULT : ((dst) = *(src), 0))

static size_t copy_to_user(void *dst, const void *src, size_t size)
{
	size_t n = copy_fault ? 39 : size;

	CHECK(size == sizeof(struct snd_pcm_status32));
	copies++;
	memcpy(dst, src, n);
	return size - n;
}

static bool snd_pcm_running(struct snd_pcm_substream *s)
{
	return s->runtime->state == RUNNING ||
	       (s->runtime->state == DRAINING && s->stream == SNDRV_PCM_STREAM_PLAYBACK);
}

static int snd_pcm_update_hw_ptr(struct snd_pcm_substream *s)
{
	updates++;
	s->runtime->status->hw_ptr = next_hw;
	if (xrun) {
		s->runtime->state = XRUN;
		s->runtime->trigger_tstamp = (struct timespec64) { 71, 73 };
	}
	return xrun ? -EPIPE : 0;
}

static int do_pcm_hwsync(struct snd_pcm_substream *s)
{
	CHECK(s->runtime->buffer_accessing == 1);
	return sync_error ? sync_error : snd_pcm_update_hw_ptr(s);
}

/* Model a mapped control-page writer just after the availability sample. */
static u32 available(struct snd_pcm_runtime *r, bool playback)
{
	u32 n = r->status->hw_ptr + (playback ? r->buffer_size : 0);

	n = (n + r->boundary - r->control->appl_ptr) % r->boundary;
	samples++;
	if (moving)
		r->control->appl_ptr = (r->control->appl_ptr + 1) % r->boundary;
	return n;
}

#define snd_pcm_avail(s) available((s)->runtime, (s)->stream == SNDRV_PCM_STREAM_PLAYBACK)
#define snd_pcm_playback_hw_avail(r) ((r)->buffer_size - available(r, true))
#define snd_pcm_capture_avail(r) available(r, false)
#include <status-under-test.h>

static void check_status(int stream, u32 state, u32 frames, int extra, bool stamps, bool ext)
{
	const bool playback = stream == SNDRV_PCM_STREAM_PLAYBACK;
	const bool running = state == RUNNING || (state == DRAINING && playback);
	const bool open = state == SNDRV_PCM_STATE_OPEN;
	/* The application is ahead for playback and behind for capture. */
	const u32 first = 1010, last = (first + frames) % 1024;
	struct control control = { playback ? last : first };
	struct playback_status status = { .tstamp = { 31, 37 }, .audio_tstamp = { 41, 43 } };
	struct snd_pcm_runtime rt = {
		.status = &status, .control = &control, .state = state, .suspended_state = PREPARED,
		.buffer_size = 128, .boundary = 1024, .delay = extra, .avail_max = 137, .overrange = 3,
		.trigger_tstamp = { INT64_C(0x100000011), 19 }, .driver_tstamp = { 47, 53 },
		.tstamp_mode = stamps,
	};
	struct snd_pcm_substream pcm = { &rt, stream };
	struct snd_pcm_status32 reply, want = { .state = state, .suspended_state = PREPARED,
					      .audio_tstamp_data = ext ? 1 : 0 };

	cases++;
	updates = samples = copies = get_calls = 0;
	next_hw = playback ? first : last;
	status.hw_ptr = running ? 999 : next_hw;
	if (!open) {
		want.trigger_tstamp_sec = 17;
		want.trigger_tstamp_nsec = 19;
#if POST_REFRESH
		/* A stop detected during the refresh changes the trigger epoch. */
		if (xrun) {
			want.state = XRUN;
			want.trigger_tstamp_sec = 71;
			want.trigger_tstamp_nsec = 73;
		}
#endif
		want.appl_ptr = control.appl_ptr;
		want.hw_ptr = next_hw;
		want.avail = playback ? 128 - frames : frames;
		want.delay = running && !xrun ? (int32_t)frames + extra : 0;
		want.avail_max = 137;
		want.overrange = 3;
		if (stamps) {
			want.tstamp_sec = running ? 31 : 23;
			want.tstamp_nsec = running ? 37 : 29;
			if (running) {
				want.audio_tstamp_sec = 41;
				want.audio_tstamp_nsec = 43;
				want.driver_tstamp_sec = 47;
				want.driver_tstamp_nsec = 53;
				if (ext) {
					want.audio_tstamp_data |= 0x30000;
					want.audio_tstamp_accuracy = 61;
				}
			}
		}
	}
	memset(&reply, 0xa5, sizeof(reply));
	reply.audio_tstamp_data = 1;
	/* A partial copy must leave the rest of the original user buffer intact. */
	size_t written = get_fault ? 0 : copy_fault ? 39 : sizeof(reply);
	memcpy((uint8_t *)&want + written, (uint8_t *)&reply + written, sizeof(reply) - written);
	CHECK(snd_pcm_status_user32(&pcm, &reply, ext) == (get_fault || copy_fault ? -EFAULT : 0));
	CHECK(get_calls == ext && copies == !get_fault);
	CHECK(updates == (running && !get_fault));
	CHECK(!memcmp(&reply, &want, sizeof(reply)));
	CHECK(rt.state == (xrun ? XRUN : state));
	CHECK(rt.avail_max == (open || get_fault ? 137u : 0u));
	CHECK(rt.overrange == (open || get_fault ? 3u : 0u));
	if (moving)
		CHECK(samples == !open);
}

static void check_delay(int stream, int error)
{
	struct control control = { 10 };
	struct playback_status status = { .hw_ptr = 90 };
	struct snd_pcm_runtime rt = { .control = &control, .status = &status,
		.buffer_size = 128, .boundary = 1024, .delay = 7 };
	struct snd_pcm_substream pcm = { &rt, stream };
	int32_t delay = -99;

	cases++;
	rt.buffer_accessing = error == -EBUSY ? -1 : 0;
	sync_error = error == -EPIPE ? error : 0;
	next_hw = stream == CAPTURE ? 40 : 1000;
	samples = updates = 0;
	CHECK(snd_pcm_delay(&pcm, &delay) == error);
	CHECK(delay == (error ? -99 : stream == CAPTURE ? 37 : 41));
	CHECK(rt.buffer_accessing == (error == -EBUSY ? -1 : 0));
	CHECK(updates == !error && samples == !error);
}

int main(int argc, char **argv)
{
	const u32 states[] = { SNDRV_PCM_STATE_OPEN, PREPARED, RUNNING, DRAINING, XRUN };

	CHECK(argc == 2);
	moving = !strcmp(argv[1], "moving");
	get_fault = !strcmp(argv[1], "get-fault");
	copy_fault = !strcmp(argv[1], "copy-fault");
	for (int s = SNDRV_PCM_STREAM_PLAYBACK; s <= CAPTURE; s++) {
		if (get_fault || copy_fault) {
			check_status(s, RUNNING, 64, 7, true, true);
		} else if (!strcmp(argv[1], "busy") || !strcmp(argv[1], "sync-fault")) {
			check_delay(s, !strcmp(argv[1], "busy") ? -EBUSY : -EPIPE);
		} else {
			CHECK(moving || !strcmp(argv[1], "stable"));
			check_delay(s, 0);
			for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++)
				for (u32 f = 0; f <= 128; f++)
					for (int flags = 0; flags < 4; flags++)
						check_status(s, states[i], f, f & 1 ? -9 : 7,
							     flags & 1, flags & 2);
			xrun = true;
			check_status(s, RUNNING, 73, 11, true, true);
			xrun = false;
		}
	}
	printf("PCM status %s: %d checks passed\n", argv[1], cases);
	return 0;
}
