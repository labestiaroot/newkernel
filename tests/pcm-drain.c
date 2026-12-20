// SPDX-License-Identifier: GPL-2.0-only
/* Single PCM stream with injected trigger results and observable callbacks. */
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EBADFD
#define EBADFD 77
#endif
#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "line %d state=%d events=%s failed %s\n", \
			__LINE__, rt.state, events, #expr); \
		exit(1); \
	} \
} while (0)

typedef int snd_pcm_state_t;
enum {
	SNDRV_PCM_STATE_OPEN, SNDRV_PCM_STATE_SETUP, SNDRV_PCM_STATE_PREPARED,
	SNDRV_PCM_STATE_RUNNING, SNDRV_PCM_STATE_XRUN, SNDRV_PCM_STATE_DRAINING,
	SNDRV_PCM_STATE_SUSPENDED, SNDRV_PCM_STATE_DISCONNECTED
};
enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum { SNDRV_PCM_TRIGGER_START, SNDRV_PCM_TRIGGER_STOP, SNDRV_PCM_TRIGGER_DRAIN };
enum { SNDRV_TIMER_EVENT_MSTART, SNDRV_TIMER_EVENT_MSTOP };
enum { SNDRV_PCM_INFO_DRAIN_TRIGGER = 1, HZ = 1000, jiffies = 123 };

struct snd_pcm_runtime {
	snd_pcm_state_t state;
	struct snd_pcm_substream *trigger_master;
	struct { int info; } hw;
	bool stop_operating, trigger_tstamp_latched;
	int buffer_accessing, trigger_tstamp, sleep, tsleep;
	unsigned long hw_ptr_jiffies, hw_ptr_buffer_jiffies;
	unsigned long buffer_size, rate, silence_size, queued;
};
struct snd_pcm_ops {
	int (*trigger)(struct snd_pcm_substream *, int);
	int (*sync_stop)(struct snd_pcm_substream *);
};
struct snd_pcm_substream {
	int stream;
	struct snd_pcm_runtime *runtime;
	const struct snd_pcm_ops *ops;
	struct { struct { int sync_irq; } *card; } *pcm;
};

static struct snd_pcm_runtime rt;
static char events[32];
static int start_err, drain_err;

static void record(char event)
{
	size_t n = strlen(events);
	CHECK(n + 1 < sizeof(events));
	events[n] = event;
	events[n + 1] = '\0';
}

static int trigger(struct snd_pcm_substream *s, int command)
{
	CHECK(s->runtime == &rt);
	switch (command) {
	case SNDRV_PCM_TRIGGER_START:
		CHECK(rt.state == SNDRV_PCM_STATE_PREPARED);
		record('S');
		return start_err;
	case SNDRV_PCM_TRIGGER_STOP:
		record('T');
		return 0;
	case SNDRV_PCM_TRIGGER_DRAIN:
		CHECK(rt.state == SNDRV_PCM_STATE_DRAINING);
		record('D');
		return drain_err;
	default:
		abort();
	}
}

static int sync_stop(struct snd_pcm_substream *s)
{
	CHECK(!s->runtime->stop_operating);
	record('Y');
	return 0;
}

static const struct snd_pcm_ops ops = { .trigger = trigger, .sync_stop = sync_stop };
static struct snd_pcm_substream pcm = { .runtime = &rt, .ops = &ops };
#define atomic_read(p) (*(p))
#define snd_pcm_playback_data(s) ((s)->runtime->queued > 0)
#define snd_pcm_playback_empty(s) (!(s)->runtime->queued)
#define snd_pcm_capture_avail(r) ((r)->queued)
#define snd_pcm_running(s) ((s)->runtime->state == SNDRV_PCM_STATE_RUNNING)
#define __snd_pcm_set_state(r, value) ((r)->state = (value))
#define snd_pcm_gettime(r, ts) (*(ts) = 42)
#define snd_pcm_playback_silence(s, pos) record('L')
#define snd_pcm_timer_notify(s, event) record((event) == SNDRV_TIMER_EVENT_MSTART ? '+' : '-')
#define wake_up(queue) (++*(queue))
#define synchronize_irq(irq) abort()

#include <pcm-under-test.h>

static void reset(int stream, int state, unsigned long queued)
{
	pcm.stream = stream;
	rt = (struct snd_pcm_runtime) {
		.state = state, .queued = queued, .hw.info = SNDRV_PCM_INFO_DRAIN_TRIGGER,
		.rate = 48000, .buffer_size = 480, .silence_size = 1,
	};
	events[0] = '\0';
	start_err = drain_err = 0;
}

static int drain(void)
{
	return snd_pcm_action_single(&snd_pcm_action_drain_init, &pcm, 0);
}

static void check_started(void)
{
	CHECK(rt.state == SNDRV_PCM_STATE_DRAINING && !rt.stop_operating);
	CHECK(rt.trigger_tstamp == 42 && !rt.trigger_master);
	CHECK(rt.hw_ptr_jiffies == jiffies && rt.hw_ptr_buffer_jiffies == 10);
}

static void failed_start(int error)
{
	int expected = error == -EPIPE ? SNDRV_PCM_STATE_XRUN : SNDRV_PCM_STATE_PREPARED;

	/* The ordinary START action already rolls the failed trigger back. */
	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_PREPARED, 1);
	start_err = error;
	CHECK(snd_pcm_action_single(&snd_pcm_action_start, &pcm, SNDRV_PCM_STATE_RUNNING) == error);
	CHECK(rt.state == expected && rt.stop_operating && !strcmp(events, "ST"));

	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_PREPARED, 1);
	start_err = error;
	int ret = drain();
	printf("START %d -> drain init %d, state=%d, events=%s, sync pending=%d\n",
	       error, ret, rt.state, events, rt.stop_operating);
	if (BASELINE) {
		CHECK(ret == 0 && !strcmp(events, "SL+"));
		check_started();
		return;
	}
	CHECK(ret == error && rt.state == expected);
	CHECK(!strcmp(events, "ST") && rt.stop_operating);
	CHECK(!rt.trigger_tstamp && !rt.hw_ptr_jiffies && !rt.hw_ptr_buffer_jiffies);

	/* PREPARE synchronizes once before the same stream can be queued again. */
	snd_pcm_sync_stop(&pcm, true);
	snd_pcm_sync_stop(&pcm, true);
	CHECK(!strcmp(events, "STY") && !rt.stop_operating);
	rt.state = SNDRV_PCM_STATE_PREPARED;
	start_err = 0;
	CHECK(drain() == 0 && !strcmp(events, "STYSL+"));
	check_started();
}

static void controls(void)
{
	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_PREPARED, 1);
	CHECK(drain() == 0 && !strcmp(events, "SL+"));
	check_started();

	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_PREPARED, 0);
	CHECK(drain() == 0 && !*events && rt.state == SNDRV_PCM_STATE_SETUP);
	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_XRUN, 1);
	CHECK(drain() == 0 && !*events && rt.state == SNDRV_PCM_STATE_SETUP);
	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_RUNNING, 1);
	rt.hw.info = 0;
	CHECK(drain() == 0 && !*events && rt.state == SNDRV_PCM_STATE_DRAINING);
	reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_RUNNING, 1);
	CHECK(drain() == 0 && !strcmp(events, "D") && rt.state == SNDRV_PCM_STATE_DRAINING);

	reset(SNDRV_PCM_STREAM_CAPTURE, SNDRV_PCM_STATE_PREPARED, 1);
	CHECK(drain() == 0 && !*events && rt.state == SNDRV_PCM_STATE_PREPARED);
	for (int queued = 0; queued <= 1; queued++) {
		reset(SNDRV_PCM_STREAM_CAPTURE, SNDRV_PCM_STATE_RUNNING, queued);
		CHECK(drain() == 0 && !strcmp(events, "T-"));
		CHECK(rt.state == (queued ? SNDRV_PCM_STATE_DRAINING : SNDRV_PCM_STATE_SETUP));
		CHECK(rt.stop_operating && rt.sleep == 1 && rt.tsleep == 1);
	}
	puts("PCM drain controls passed");
}

int main(int argc, char **argv)
{
	CHECK(argc == 2);
	if (!strcmp(argv[1], "xrun"))
		failed_start(-EPIPE);
	else if (!strcmp(argv[1], "io"))
		failed_start(-EIO);
	else if (!strcmp(argv[1], "drain-error")) {
		reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_RUNNING, 1);
		drain_err = -EBUSY;
		CHECK(drain() == -EBUSY && !strcmp(events, "D"));
		CHECK(rt.state == SNDRV_PCM_STATE_DRAINING && !rt.stop_operating);
	} else if (!strcmp(argv[1], "invalid")) {
		reset(SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STATE_SUSPENDED, 1);
		CHECK(drain() == -EBADFD && !*events && rt.state == SNDRV_PCM_STATE_SUSPENDED);
	} else if (!strcmp(argv[1], "controls"))
		controls();
	else
		return 2;
	return 0;
}
