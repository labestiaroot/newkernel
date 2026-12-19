// SPDX-License-Identifier: GPL-2.0-only
/* Host-only PCM and DMAengine boundary for the supplied Linux definitions. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "bits=%u ring=%lu period=%lu line=%d %s\n", \
			rt.frame_bits, rt.buffer_size, rt.period_size, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef int dma_cookie_t;
typedef unsigned long snd_pcm_uframes_t;
enum dma_status { DMA_COMPLETE, DMA_IN_PROGRESS, DMA_PAUSED, DMA_ERROR };
enum dma_transfer_direction { DMA_MEM_TO_DEV, DMA_DEV_TO_MEM };
enum { DMA_PREP_INTERRUPT = 1, DMA_CTRL_ACK = 2 };
struct dma_tx_state { unsigned int residue, in_flight_bytes; };
struct dma_chan { enum dma_status status; struct dma_tx_state state; };
struct dma_async_tx_descriptor { void (*callback)(void *); void *callback_param; };
struct snd_pcm_runtime {
	void *private_data;
	unsigned int frame_bits;
	snd_pcm_uframes_t buffer_size, period_size;
	long delay;
	uintptr_t dma_addr;
	bool no_period_wakeup;
};
struct snd_pcm_substream {
	struct snd_pcm_runtime *runtime;
	enum dma_transfer_direction direction;
};

static struct snd_pcm_runtime rt;
static struct snd_pcm_substream pcm = { .runtime = &rt };
static struct dma_chan channel;
static struct dma_async_tx_descriptor tx;
static int cookie, prepared, submitted, queries, elapsed, callbacks;
static bool reject;

#define is_power_of_2(n) ((n) && !((n) & ((n) - 1)))
#define __ffs(n) __builtin_ctzl(n)
#define likely(n) __builtin_expect(!!(n), 1)
#define snd_pcm_substream_to_dma_direction(s) ((s)->direction)
#define snd_pcm_lib_period_bytes(s) ((s)->runtime->period_size * (s)->runtime->frame_bits / 8)
#define snd_pcm_lib_buffer_bytes(s) ((s)->runtime->buffer_size * (s)->runtime->frame_bits / 8)
#define bytes_to_frames(r, n) ((unsigned long)(n) * 8 / (r)->frame_bits)
#define dma_submit_error(c) ((c) < 0 ? (c) : 0)

static struct dma_async_tx_descriptor *dmaengine_prep_dma_cyclic(
	struct dma_chan *chan, uintptr_t addr, size_t bytes, size_t period,
	enum dma_transfer_direction dir, unsigned long flags)
{
	prepared++;
	CHECK(chan == &channel && dir == pcm.direction && addr == rt.dma_addr);
	CHECK(bytes * 8 == rt.buffer_size * rt.frame_bits);
	CHECK(period * 8 == rt.period_size * rt.frame_bits);
	CHECK(flags == (DMA_CTRL_ACK | (rt.no_period_wakeup ? 0 : DMA_PREP_INTERRUPT)));
	tx = (struct dma_async_tx_descriptor){ 0 };
	return reject ? NULL : &tx;
}

static dma_cookie_t dmaengine_submit(struct dma_async_tx_descriptor *desc)
{
	CHECK(desc == &tx && tx.callback && tx.callback_param == &pcm);
	submitted++;
	return cookie;
}

static enum dma_status dmaengine_tx_status(struct dma_chan *chan, dma_cookie_t id,
					   struct dma_tx_state *state)
{
	CHECK(chan == &channel && id == cookie);
	queries++;
	*state = chan->state;
	return chan->status;
}

static void snd_pcm_period_elapsed(struct snd_pcm_substream *stream);
#include <pcm-under-test.h>

static struct dmaengine_pcm_runtime_data dma = { .dma_chan = &channel };

static void snd_pcm_period_elapsed(struct snd_pcm_substream *stream)
{
	/* The new position must be visible inside the callback, including at wrap. */
	CHECK(stream == &pcm);
	callbacks++;
	elapsed++;
	unsigned long frame = elapsed * rt.period_size % rt.buffer_size;
	CHECK(dma.pos * 8 == frame * rt.frame_bits);
	CHECK(snd_dmaengine_pcm_pointer_no_residue(stream) == frame);
}

/* Use the pre-cache formula and the current runtime, never descriptor fields. */
static unsigned long expected_frames(unsigned int bytes)
{
	unsigned int bits = rt.frame_bits;

	if ((bits & (bits - 1)) == 0)
		return ((unsigned long)bytes << 3) >> __builtin_ctz(bits);
	return (unsigned long)bytes * 8 / bits;
}

static void check_pointer(void)
{
	unsigned int ring = rt.buffer_size * rt.frame_bits / 8;
	unsigned int values[] = { 0, 1, 5, ring / 2, ring - 1, ring, ring + 1 };
	enum dma_status states[] = { DMA_IN_PROGRESS, DMA_PAUSED, DMA_COMPLETE, DMA_ERROR };

	for (size_t s = 0; s < COUNT(states); s++) {
		channel.status = states[s];
		bool active = states[s] == DMA_IN_PROGRESS || states[s] == DMA_PAUSED;
		for (size_t i = 0; i < COUNT(values); i++) {
			for (size_t j = 0; j < COUNT(values); j++) {
				unsigned int left = values[i], flight = values[j];
				unsigned int pos = active && left && left <= ring ? ring - left : 0;
				long delay = active ? (long)expected_frames(flight) : -1;
				int before = queries;

				channel.state = (struct dma_tx_state){ left, flight };
				rt.delay = -1;
				CHECK(snd_dmaengine_pcm_pointer(&pcm) == expected_frames(pos));
				CHECK(queries == before + 1 && rt.delay == delay);
			}
		}
	}
}

static void start(bool quiet)
{
	int preps = prepared, submits = submitted;

	rt.no_period_wakeup = quiet;
	elapsed = 0;
	cookie++;
	CHECK(dmaengine_pcm_prepare_and_submit(&pcm) == 0);
	CHECK(prepared == preps + 1 && submitted == submits + 1);
	CHECK(dma.cookie == cookie && dma.pos == 0 && elapsed == 0);
	check_pointer();
	if (!quiet) {
		int periods = rt.buffer_size / rt.period_size;

		/* Leave a non-zero offset for the next submission. */
		for (int i = 1; i <= 2 * periods + 1; i++) {
			tx.callback(tx.callback_param);
			CHECK(elapsed == i);
		}
	}
}

int main(void)
{
	/* First vary only buffer frames, then only frame width on the same stream.
	 * The 64-to-32-bit change preserves total bytes but changes frame units. */
	const struct { unsigned int bits, frames, periods; } cases[] = {
		{ 256, 64, 2 }, { 256, 64, 4 }, { 48, 64, 4 }, { 64, 64, 4 },
		{ 32, 64, 8 }, { 48, 37, 3 }, { 64, 64, 4 }, { 24, 31, 5 },
		{ 8, 33, 7 }, { 20, 50, 3 }, { 32, 256, 8 }, { 72, 127, 3 },
		{ 16, 128, 2 }, { 1, 128, 2 }, { 256, 64, 2 },
	};

	rt.private_data = &dma;
	for (size_t i = 0; i < COUNT(cases); i++) {
		rt.frame_bits = cases[i].bits;
		rt.period_size = cases[i].frames;
		rt.buffer_size = rt.period_size * cases[i].periods;
		rt.dma_addr = (uintptr_t)&cases[i < 5 ? 0 : i];
		pcm.direction = i < 5 ? DMA_MEM_TO_DEV : DMA_DEV_TO_MEM;
		/* Before START, the cookie can be zero or belong to a prior setup.
		 * Inject all four returned statuses even for a stale cookie. */
		check_pointer();
		if (!i) {
			reject = true;
			CHECK(dmaengine_pcm_prepare_and_submit(&pcm) == -ENOMEM && submitted == 0);
			reject = false;
			cookie = -EIO;
			CHECK(dmaengine_pcm_prepare_and_submit(&pcm) == -EIO && submitted == 1);
			cookie = 0;
		}
		start(false);
		start(true);
		start(false);
	}
	printf("%zu DMA cases, %d submit attempts, %d callbacks, %d pointer checks passed\n",
	       COUNT(cases), submitted, callbacks, queries);
	return 0;
}
