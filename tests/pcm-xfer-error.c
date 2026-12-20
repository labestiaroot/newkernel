// SPDX-License-Identifier: GPL-2.0-only
/* Exercise interleaved transfers with deterministic pointer and wakeup results. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef EBADFD
#define EBADFD 77
#endif
#ifndef ESTRPIPE
#define ESTRPIPE 86
#endif
#define ERESTARTSYS 512

typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;
enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum { SNDRV_PCM_ACCESS_RW_INTERLEAVED, SNDRV_PCM_ACCESS_RW_NONINTERLEAVED };
enum { SNDRV_DMA_SYNC_CPU, SNDRV_DMA_SYNC_DEVICE };
enum {
	SNDRV_PCM_STATE_OPEN, SNDRV_PCM_STATE_SETUP, SNDRV_PCM_STATE_PREPARED,
	SNDRV_PCM_STATE_RUNNING, SNDRV_PCM_STATE_XRUN, SNDRV_PCM_STATE_DRAINING,
	SNDRV_PCM_STATE_PAUSED, SNDRV_PCM_STATE_SUSPENDED, SNDRV_PCM_STATE_DISCONNECTED
};
struct snd_pcm_runtime {
	int access, channels, state, buffer_accessing, tsleep;
	unsigned int rate;
	bool no_period_wakeup;
	unsigned long buffer_size, boundary, twake, start_threshold;
	struct control { unsigned long appl_ptr, avail_min; } *control;
	void *dma_area;
};
typedef void (*pcm_transfer_f)(void);
struct snd_pcm_ops { pcm_transfer_f copy; };
struct snd_pcm_substream {
	struct snd_pcm_runtime *runtime;
	const struct snd_pcm_ops *ops;
	int stream, f_flags;
	long wait_time;
};
typedef int (*pcm_copy_f)(struct snd_pcm_substream *, unsigned long, void *,
			  unsigned long, unsigned long, pcm_transfer_f, bool);

static struct snd_pcm_runtime rt;
static struct control ctl;
static const struct snd_pcm_ops ops;
static struct snd_pcm_substream pcm = { .runtime = &rt, .ops = &ops };
static struct {
	bool locked;
	int locks, refreshes, pins, copies, syncs, sleeps, commits, starts, updates;
	int error;
	unsigned long avail, copied;
} seen;
static unsigned char dma[8], app[4];

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "line %d stream=%d error=%d avail=%lu failed %s\n", \
			__LINE__, pcm.stream, seen.error, seen.avail, #expr); \
		exit(1); \
	} \
} while (0)

static void reset(unsigned long avail, bool nonblock)
{
	memset(&seen, 0, sizeof(seen));
	seen.avail = avail;
	memcpy(dma, "01234567", sizeof(dma));
	memcpy(app, "abcd", sizeof(app));
	ctl = (struct control) { .avail_min = 2 };
	rt = (struct snd_pcm_runtime) {
		.state = SNDRV_PCM_STATE_RUNNING, .access = SNDRV_PCM_ACCESS_RW_INTERLEAVED,
		.channels = 2, .rate = 44100, .control = &ctl, .start_threshold = sizeof(app),
		.buffer_size = sizeof(dma), .boundary = 32, .dma_area = dma,
	};
	pcm.f_flags = nonblock ? O_NONBLOCK : 0;
}

static void snd_pcm_stream_lock_irq(struct snd_pcm_substream *s)
{
	CHECK(s == &pcm && !seen.locked);
	seen.locked = true;
	seen.locks++;
}

static void snd_pcm_stream_unlock_irq(struct snd_pcm_substream *s)
{
	CHECK(s == &pcm && seen.locked);
	seen.locked = false;
}

static int snd_pcm_update_hw_ptr(struct snd_pcm_substream *s)
{
	CHECK(s == &pcm && seen.locked && rt.state == SNDRV_PCM_STATE_RUNNING);
	CHECK(rt.twake == (ctl.avail_min ? ctl.avail_min : 1));
	seen.refreshes++;
	if (seen.error == -EPIPE)
		rt.state = SNDRV_PCM_STATE_XRUN;
	return seen.error;
}

static bool atomic_inc_unless_negative(int *counter)
{
	CHECK(seen.locked && *counter == 0);
	(*counter)++;
	seen.pins++;
	return true;
}

static void atomic_dec(int *counter)
{
	CHECK(seen.locked && *counter == 1);
	(*counter)--;
}

static void snd_pcm_dma_buffer_sync(struct snd_pcm_substream *s, int direction)
{
	CHECK(s == &pcm && !seen.locked && rt.buffer_accessing == 1);
	if (pcm.stream == SNDRV_PCM_STREAM_PLAYBACK)
		CHECK(direction == SNDRV_DMA_SYNC_DEVICE && seen.copies == seen.syncs + 1);
	else
		CHECK(direction == SNDRV_DMA_SYNC_CPU && seen.copies == seen.syncs);
	seen.syncs++;
}

/* Each frame is represented by one byte at the writer boundary. */
static int copy_frames(struct snd_pcm_substream *s, unsigned long pos, void *data,
		       unsigned long offset, unsigned long frames, pcm_transfer_f transfer,
		       bool in_kernel)
{
	CHECK(!seen.locked && rt.buffer_accessing == 1 && s == &pcm);
	CHECK(data == app && !in_kernel && transfer && offset == seen.copied);
	CHECK(pos == ctl.appl_ptr % sizeof(dma) && pos + frames <= sizeof(dma));
	CHECK(offset + frames <= sizeof(app));
	if (pcm.stream == SNDRV_PCM_STREAM_PLAYBACK)
		memcpy(dma + pos, app + offset, frames);
	else
		memcpy(app + offset, dma + pos, frames);
	seen.copies++;
	seen.copied += frames;
	return 0;
}

static int pcm_lib_apply_appl_ptr(struct snd_pcm_substream *s, unsigned long ptr)
{
	CHECK(s == &pcm && seen.locked && !rt.buffer_accessing && ptr < rt.boundary);
	ctl.appl_ptr = ptr;
	seen.commits++;
	return 0;
}

static int snd_pcm_start(struct snd_pcm_substream *s)
{
	CHECK(s == &pcm && seen.locked && rt.state == SNDRV_PCM_STATE_PREPARED);
	CHECK(seen.copied == (pcm.stream == SNDRV_PCM_STREAM_PLAYBACK ? sizeof(app) : 0));
	rt.state = SNDRV_PCM_STATE_RUNNING;
	seen.starts++;
	return 0;
}

/* A blocking read/write can wake with data, or observe the existing XRUN. */
typedef int wait_queue_entry_t;
#define init_waitqueue_entry(w, task) (*(w) = 1)
#define set_current_state(state) ((void)0)
#define add_wait_queue(q, w) (*(q) += *(w))
#define remove_wait_queue(q, w) (*(q) -= *(w))
#define MAX_SCHEDULE_TIMEOUT LONG_MAX
#define signal_pending(task) false
#define max(a, b) ((a) > (b) ? (a) : (b))
#define msecs_to_jiffies(ms) (ms)
#define pcm_dbg(...) ((void)0)
static long schedule_timeout(long timeout)
{
	CHECK(!seen.locked && rt.tsleep == 1 && rt.twake == 2 && timeout > 0);
	seen.sleeps++;
	CHECK(seen.sleeps == 1);
	if (rt.state != SNDRV_PCM_STATE_XRUN)
		seen.avail = sizeof(app);
	return 1;
}

#define PCM_RUNTIME_CHECK(s) (!(s)->runtime)
#define snd_BUG_ON(x) (x)
#define interleaved_copy copy_frames
#define noninterleaved_copy copy_frames
#define fill_silence abort
#define default_write_copy abort
#define default_read_copy abort
#define snd_pcm_avail(s) (seen.avail)
#define snd_pcm_stop(s, state) abort()
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define READ_ONCE(x) (x)
#define pcm_appl_offset(r, ptr) ((ptr) % (r)->buffer_size)
#define snd_pcm_playback_hw_avail(r) ((long)seen.copied)
#define snd_pcm_update_state(s, r) (++seen.updates)

#include <pcm-under-test.h>

static long run(void)
{
	long ret = __snd_pcm_lib_xfer(&pcm, app, true, sizeof(app), false);
	CHECK(!rt.twake && !seen.locked && !rt.buffer_accessing && !rt.tsleep);
	CHECK(seen.locks == 1 + seen.copies + seen.sleeps);
	CHECK(seen.pins == seen.copies && seen.syncs == seen.copies);
	return ret;
}

static void xrun(bool nonblock, unsigned long avail)
{
	reset(avail, nonblock);
	seen.error = -EPIPE;
	long ret = run();
	printf("%s %s avail=%lu XRUN returned %ld, sleeps=%d copies=%d syncs=%d\n",
	       pcm.stream ? "capture" : "playback", nonblock ? "nonblocking" : "blocking",
	       avail, ret, seen.sleeps, seen.copies, seen.syncs);
	CHECK(seen.refreshes == 1 && rt.state == SNDRV_PCM_STATE_XRUN);
	CHECK(!seen.commits && !ctl.appl_ptr && !seen.starts && !seen.updates);
	CHECK(ret == (BASELINE && nonblock && !avail ? -EAGAIN : -EPIPE));
	CHECK(seen.sleeps == (BASELINE && !nonblock && !avail));
	CHECK(seen.copies == (BASELINE && avail > 0));
	if (!seen.copies)
		CHECK(!memcmp(dma, "01234567", 8) && !memcmp(app, "abcd", 4));
}

static void controls(void)
{
	bool playback = pcm.stream == SNDRV_PCM_STREAM_PLAYBACK;

	/* A prepared capture starts before waiting, playback after filling. */
	reset(playback ? sizeof(dma) : 0, false);
	rt.state = SNDRV_PCM_STATE_PREPARED;
	CHECK(run() == 4 && seen.starts == 1 && !seen.refreshes);
	CHECK(seen.sleeps == !playback && ctl.appl_ptr == 4 && seen.updates == 1);
	CHECK(rt.state == SNDRV_PCM_STATE_RUNNING && seen.copies == 1);

	reset(0, true);
	CHECK(run() == -EAGAIN && seen.refreshes == 1);
	CHECK(!seen.copies && !seen.sleeps && !ctl.appl_ptr);

	reset(2, true);
	CHECK(run() == 2 && seen.commits == 1 && ctl.appl_ptr == 2);
	CHECK(seen.copied == 2 && !seen.sleeps);
	CHECK(playback ? !memcmp(dma, "ab234567", 8) : !memcmp(app, "01cd", 4));

	/* Split the copy at the ring end and wrap the application pointer. */
	reset(4, false);
	ctl.appl_ptr = rt.boundary - 2;
	ctl.avail_min = 0;
	CHECK(run() == 4 && seen.refreshes == 1 && seen.updates == 1);
	CHECK(seen.copies == 2 && seen.commits == 2 && ctl.appl_ptr == 2);
	CHECK(playback ? !memcmp(dma, "cd2345ab", 8) : !memcmp(app, "6701", 4));

	reset(4, true);
	rt.state = SNDRV_PCM_STATE_XRUN;
	CHECK(run() == -EPIPE && !seen.refreshes && !seen.copies);

	/* An injected error without a state change must also survive intact. */
	reset(4, false);
	seen.error = -EIO;
	CHECK(run() == (BASELINE ? 4 : -EIO));
	CHECK(seen.refreshes == 1 && seen.copies == BASELINE && !seen.sleeps);
	CHECK(ctl.appl_ptr == (BASELINE ? 4u : 0u));
}

int main(int argc, char **argv)
{
	CHECK(argc == 3);
	pcm.stream = !strcmp(argv[1], "capture") ? SNDRV_PCM_STREAM_CAPTURE : SNDRV_PCM_STREAM_PLAYBACK;
	if (!strcmp(argv[2], "controls"))
		controls();
	else {
		bool nonblock = !strcmp(argv[2], "nonblocking");
		xrun(nonblock, 0);
		xrun(nonblock, sizeof(app));
	}
	return 0;
}
