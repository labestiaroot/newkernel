// SPDX-License-Identifier: GPL-2.0-only
/* Model the two ARM32 timestamp layouts and a stop during the pointer refresh. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32, snd_pcm_uframes_t, snd_pcm_state_t;
enum { SNDRV_PCM_STREAM_PLAYBACK, CAPTURE };
enum { SNDRV_PCM_STATE_OPEN, SETUP, PREPARED, RUNNING, XRUN, DRAINING, PAUSED, SUSPENDED };
enum { SNDRV_PCM_AUDIO_TSTAMP_TYPE_COMPAT, SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT,
       SNDRV_PCM_AUDIO_TSTAMP_TYPE_LINK };
enum { SNDRV_PCM_INFO_HAS_WALL_CLOCK = 1, SNDRV_PCM_TSTAMP_ENABLE = 1 };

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
struct pcm_status { u32 hw_ptr; struct timespec64 tstamp, audio_tstamp; };
struct control { u32 appl_ptr; };
struct snd_pcm_runtime {
	u32 state, suspended_state, tstamp_mode, buffer_size, avail_max, overrange;
	int32_t delay;
	struct { u32 info; } hw;
	struct { u32 type_requested; } audio_tstamp_config;
	struct { u32 valid; } audio_tstamp_report;
	struct timespec64 trigger_tstamp, driver_tstamp;
	struct pcm_status *status;
	struct control *control;
};
struct snd_pcm_substream { struct snd_pcm_runtime *runtime; int stream; };

static unsigned cases, updates, fallback, get_calls;
static u32 next_hw, next_state;
static bool locked;

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "PCM status case %u line %d failed %s\n", cases, __LINE__, #expr); \
	exit(1); \
} } while (0)

static struct snd_pcm_substream *lock(struct snd_pcm_substream *s)
{
	CHECK(!locked);
	locked = true;
	return s;
}

static void unlock(struct snd_pcm_substream **s)
{
	CHECK(locked && *s);
	locked = false;
}

#define __user
#define guard(name) struct snd_pcm_substream *held __attribute__((cleanup(unlock))) = lock
#define snd_pcm_unpack_audio_tstamp_config(d, c) ((c)->type_requested = (d) & 15)
#define snd_pcm_pack_audio_tstamp_report(d, a, r) (*(d) |= 0x30000, *(a) = 61)
#define get_user(dst, src) (get_calls++, (dst) = *(src), 0)
#define copy_to_user(dst, src, len) (memcpy(dst, src, len), 0)

static void snd_pcm_gettime(struct snd_pcm_runtime *r, struct timespec64 *out)
{
	CHECK(locked && r->tstamp_mode);
	fallback++;
	*out = (struct timespec64) { 23, 29 };
}

static bool snd_pcm_running(struct snd_pcm_substream *s)
{
	return s->runtime->state == RUNNING ||
	       (s->runtime->state == DRAINING && s->stream == SNDRV_PCM_STREAM_PLAYBACK);
}

static int snd_pcm_update_hw_ptr(struct snd_pcm_substream *s)
{
	struct snd_pcm_runtime *r = s->runtime;
	CHECK(locked && snd_pcm_running(s));
	updates++;
	r->status->hw_ptr = next_hw;
	r->status->tstamp = (struct timespec64) { 31, 37 };
	r->status->audio_tstamp = (struct timespec64) { 41, 43 };
	r->driver_tstamp = (struct timespec64) { 47, 53 };
	r->avail_max = 137;
	r->overrange = 3;
	if (r->state != next_state) {
		r->state = next_state;
		r->trigger_tstamp = (struct timespec64) { 71, 73 };
	}
	/* snd_pcm_update_state also returns -EPIPE on drain completion. */
	return next_state == XRUN || next_state == SETUP ? -EPIPE : 0;
}

/* 128-frame ring, ALSA boundary at 1024. */
static u32 available(struct snd_pcm_runtime *r, bool playback)
{
	CHECK(locked);
	return (r->status->hw_ptr + (playback ? r->buffer_size : 0) + 1024 - r->control->appl_ptr) % 1024;
}

#define snd_pcm_avail(s) available((s)->runtime, (s)->stream == SNDRV_PCM_STREAM_PLAYBACK)
#define snd_pcm_playback_hw_avail(r) ((r)->buffer_size - available(r, true))
#define snd_pcm_capture_avail(r) available(r, false)
#include <status-under-test.h>

static void check_status(int stream, u32 initial, u32 final, u32 frames,
			 bool stamps, bool wide, bool ext, bool wall)
{
	bool playback = stream == SNDRV_PCM_STREAM_PLAYBACK;
	bool refresh = initial == RUNNING || (initial == DRAINING && playback);
	bool stopped = initial != final;
	bool open = initial == SNDRV_PCM_STATE_OPEN;
	u32 first = 1010, last = (first + frames) % 1024;
	struct control ctl = { playback ? last : first };
	struct pcm_status status = { .tstamp = { 7, 11 } };
	struct snd_pcm_runtime rt = {
		.status = &status, .control = &ctl, .state = initial, .suspended_state = PREPARED,
		.buffer_size = 128,
		.delay = frames & 1 ? -9 : 7, .avail_max = 91, .overrange = 2,
		.trigger_tstamp = { 17, 19 }, .tstamp_mode = stamps, .hw.info = wall,
	};
	struct snd_pcm_substream pcm = { &rt, stream };
	struct snd_pcm_status32 narrow;
	struct snd_pcm_status64 full;
	static const uint8_t zero[36];

	cases++;
	updates = fallback = get_calls = 0;
	next_state = final;
	next_hw = playback ? first : last;
	status.hw_ptr = refresh ? 999 : next_hw;
	memset(&narrow, 0xa5, sizeof(narrow));
	memset(&full, 0xa5, sizeof(full));
	narrow.audio_tstamp_data = full.audio_tstamp_data = 1;
	int ret = wide ? snd_pcm_status_user64(&pcm, &full, ext) :
			 snd_pcm_status_user32(&pcm, &narrow, ext);
#define FIELD(f) (wide ? full.f : narrow.f)
	if (stopped && wide && ext && stamps && !wall)
		printf("%s state %u -> %u reported %u, trigger %lld, timestamp %lld, ret %d\n",
		       playback ? "playback" : "capture", initial, final, FIELD(state),
		       (long long)FIELD(trigger_tstamp_sec), (long long)FIELD(tstamp_sec), ret);
	CHECK(ret == 0 && !locked && rt.state == final);
	CHECK(updates == refresh && get_calls == ext);
	CHECK(fallback == (stamps && !refresh && !open));
	CHECK(rt.audio_tstamp_config.type_requested == (!ext && wall ?
	      SNDRV_PCM_AUDIO_TSTAMP_TYPE_LINK : SNDRV_PCM_AUDIO_TSTAMP_TYPE_DEFAULT));
	CHECK(rt.audio_tstamp_report.valid == ext);
	CHECK(FIELD(state) == (BASELINE ? initial : final));
	CHECK(FIELD(suspended_state) == PREPARED);
	CHECK(FIELD(trigger_tstamp_sec) == (open ? 0 : stopped && !BASELINE ? 71 : 17));
	CHECK(FIELD(trigger_tstamp_nsec) == (open ? 0 : stopped && !BASELINE ? 73 : 19));
	CHECK(FIELD(tstamp_sec) == (!stamps || open ? 0 : refresh ? 31 : 23));
	CHECK(FIELD(tstamp_nsec) == (!stamps || open ? 0 : refresh ? 37 : 29));
	CHECK(FIELD(audio_tstamp_sec) == (stamps && refresh ? 41 : 0));
	CHECK(FIELD(audio_tstamp_nsec) == (stamps && refresh ? 43 : 0));
	CHECK(FIELD(driver_tstamp_sec) == (stamps && refresh ? 47 : 0));
	CHECK(FIELD(driver_tstamp_nsec) == (stamps && refresh ? 53 : 0));
	CHECK(FIELD(audio_tstamp_data) == (!ext ? 0u : stamps && refresh ? 0x30001u : 1u));
	CHECK(FIELD(audio_tstamp_accuracy) == (ext && stamps && refresh ? 61u : 0u));
	CHECK(FIELD(hw_ptr) == (open ? 0 : next_hw));
	CHECK(FIELD(appl_ptr) == (open ? 0 : ctl.appl_ptr));
	CHECK(FIELD(avail) == (open ? 0 : playback ? 128 - frames : frames));
	CHECK(FIELD(delay) == (refresh && !stopped ? (int32_t)frames + rt.delay : 0));
	CHECK(FIELD(avail_max) == (open ? 0u : refresh ? 137u : 91u));
	CHECK(FIELD(overrange) == (open ? 0u : refresh ? 3u : 2u));
	CHECK(rt.avail_max == (open ? 91u : 0u) && rt.overrange == (open ? 2u : 0u));
	CHECK(wide ? !full.pad && !memcmp(full.reserved, zero, sizeof(full.reserved)) :
		     !memcmp(narrow.reserved, zero, sizeof(narrow.reserved)));
#undef FIELD
}

int main(void)
{
	for (unsigned flags = 0; flags < 16; flags++) {
		bool stamps = flags & 1, wide = flags & 2, ext = flags & 4, wall = flags & 8;
		for (int s = SNDRV_PCM_STREAM_PLAYBACK; s <= CAPTURE; s++) {
			check_status(s, RUNNING, XRUN, 73, stamps, wide, ext, wall);
			for (u32 state = SNDRV_PCM_STATE_OPEN; state <= SUSPENDED; state++)
				for (u32 f = 0; f <= 128; f++)
					check_status(s, state, state, f, stamps, wide, ext, wall);
		}
		check_status(SNDRV_PCM_STREAM_PLAYBACK, DRAINING, SETUP, 0, stamps, wide, ext, wall);
	}
	printf("PCM status passed %u cases\n", cases);
	return 0;
}
