// SPDX-License-Identifier: GPL-2.0-only
/* Host-only PCM iterator, sample geometry and driver boundaries. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef unsigned long snd_pcm_uframes_t;
#define __force
#define __user
#ifndef __always_inline
#define __always_inline inline __attribute__((__always_inline__))
#endif
#define unlikely(x) __builtin_expect(!!(x), 0)
enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum { ITER_SOURCE, ITER_DEST };
enum scenario { COPY, OMIT_PLANE, SILENCE, SHORT_COPY, BAD_USER,
		DRIVER_COPY, DRIVER_ERROR, DRIVER_SILENCE, SILENCE_ERROR };

struct snd_pcm_runtime {
	unsigned char *dma_area;
	size_t dma_bytes;
	unsigned int channels, format; /* format models physical sample width in bytes */
};
struct snd_pcm_substream;
struct snd_pcm_ops {
	int (*fill_silence)(struct snd_pcm_substream *, int, unsigned long, unsigned long);
};
struct snd_pcm_substream {
	int stream;
	struct snd_pcm_runtime *runtime;
	struct snd_pcm_ops *ops;
};
struct kvec { void *base; size_t len; };
struct iov_iter { void *base; size_t len; int type; };

#define samples_to_bytes(rt, n) ((n) * (rt)->format)
#define frames_to_bytes(rt, n) (samples_to_bytes(rt, n) * (rt)->channels)
#define bytes_to_samples(rt, n) ((n) / (rt)->format)

static struct {
	enum scenario kind;
	bool kernel;
	int fault_at, imports, calls;
	size_t offset, length;
} step;

static void iov_iter_kvec(struct iov_iter *it, int type, struct kvec *v, int n, size_t len)
{
	assert(step.kernel && n == 1 && len == v->len);
	step.imports++;
	*it = (struct iov_iter){ v->base, len, type };
}

static int import_ubuf(int type, void *buf, size_t len, struct iov_iter *it)
{
	assert(!step.kernel);
	if (step.imports++ == step.fault_at && step.kind == BAD_USER)
		return -EINVAL;
	*it = (struct iov_iter){ buf, len, type };
	return 0;
}

static size_t copy_iter(void *dma, size_t len, struct iov_iter *it, int type)
{
	assert(it->type == type && len == it->len);
	if (step.calls++ == step.fault_at && step.kind == SHORT_COPY)
		len--;
	if (type == ITER_SOURCE)
		memcpy(dma, it->base, len);
	else
		memcpy(it->base, dma, len);
	return len;
}

#define copy_from_iter(dma, len, it) copy_iter(dma, len, it, ITER_SOURCE)
#define copy_to_iter(dma, len, it) copy_iter(dma, len, it, ITER_DEST)

static void snd_pcm_format_set_silence(unsigned int width, void *dma, size_t samples)
{
	step.calls++;
	memset(dma, width == 1 ? 0x80 : 0, samples * width);
}

#include <pcm-under-test.h>

static int driver_copy(struct snd_pcm_substream *pcm, int c, unsigned long off,
		       struct iov_iter *it, unsigned long bytes)
{
	assert(step.kind == DRIVER_COPY || step.kind == DRIVER_ERROR);
	assert(c == step.calls && off == step.offset && bytes == step.length);
	assert(it->type == (pcm->stream == SNDRV_PCM_STREAM_PLAYBACK ? ITER_SOURCE : ITER_DEST));
	assert(bytes == it->len);
	step.calls++;
	return step.kind == DRIVER_ERROR && c == step.fault_at ? -EIO : 0;
}

static int driver_silence(struct snd_pcm_substream *pcm, int c, unsigned long off,
			  unsigned long bytes)
{
	assert(pcm->stream == SNDRV_PCM_STREAM_PLAYBACK);
	assert(c == step.calls && off == step.offset && bytes == step.length);
	step.calls++;
	return step.kind == SILENCE_ERROR && c == step.fault_at ? -EIO : 0;
}

enum { MAX_CHANNELS = 32, RING = 64, GUARD = 16, USER_STEP = 8 * 4 };
static struct buffers {
	unsigned char dma[2 * GUARD + MAX_CHANNELS * (RING + 2) * 4];
	unsigned char user[2 * GUARD + MAX_CHANNELS * USER_STEP];
} actual, expected;

static int spans, faults;

static void exercise(int channels, int width, bool planar, bool playback,
		     bool kernel, bool padded, enum scenario kind)
{
	/* Padding makes the plane stride longer than the ring. The final
	 * channels-1 bytes are a remainder and must never enter the stride. */
	size_t stride = (RING + padded) * width;
	size_t unit = planar ? width : width * channels;
	int planes = planar ? channels : 1;
	bool silence = kind == SILENCE || kind == DRIVER_SILENCE || kind == SILENCE_ERROR;
	struct snd_pcm_runtime rt = {
		.dma_area = actual.dma + GUARD, .channels = channels, .format = width,
		.dma_bytes = stride * channels + (padded ? channels - 1 : 0),
	};
	struct snd_pcm_ops ops = {
		.fill_silence = kind == DRIVER_SILENCE || kind == SILENCE_ERROR ? driver_silence : NULL,
	};
	struct snd_pcm_substream pcm = {
		playback ? SNDRV_PCM_STREAM_PLAYBACK : SNDRV_PCM_STREAM_CAPTURE, &rt, &ops,
	};
	pcm_copy_f writer = planar ? noninterleaved_copy : interleaved_copy;
	pcm_transfer_f copy = playback ? default_write_copy : default_read_copy;
	void *bufs[MAX_CHANNELS];

	step.kind = kind;
	step.kernel = kernel;
	step.fault_at = planes > 1 ? 1 : 0;
	if (kind == DRIVER_COPY || kind == DRIVER_ERROR)
		copy = driver_copy;
	for (int c = 0; c < planes; c++)
		bufs[c] = silence || (kind == OMIT_PLANE && c == step.fault_at) ?
			NULL : actual.user + GUARD + c * USER_STEP;

	for (size_t i = 0; i < sizeof(actual.dma); i++)
		actual.dma[i] = (i * 17 + i / 256) & 0x7f;
	for (size_t i = 0; i < sizeof(actual.user); i++)
		actual.user[i] = 0x80 | ((i * 23 + i / 256) & 0x7f);
	expected = actual;

	/* The caller splits a five-frame transfer into two contiguous spans. */
	for (int leg = 0; leg < 2; leg++) {
		size_t hw = leg ? 0 : RING - 3, off = leg ? 4 : 1, frames = leg ? 2 : 3;
		int calls = 0, imports = 0, error = 0;

		step.offset = hw * unit;
		step.length = frames * unit;
		step.calls = step.imports = 0;
		for (int c = 0; c < planes && !error; c++) {
			unsigned char *dma = expected.dma + GUARD + c * stride + hw * unit;
			unsigned char *user = expected.user + GUARD + c * USER_STEP + off * unit;
			size_t bytes = frames * unit;
			bool fault = c == step.fault_at;

			if (!bufs[c]) {
				if (!playback)
					continue;
				calls++;
				if (kind == SILENCE_ERROR && fault)
					error = -EIO;
				if (!ops.fill_silence)
					memset(dma, width == 1 ? 0x80 : 0, bytes);
				continue;
			}
			imports++;
			if (kind == BAD_USER && fault) {
				error = -EINVAL;
				break;
			}
			calls++;
			if (kind == DRIVER_COPY || kind == DRIVER_ERROR) {
				if (kind == DRIVER_ERROR && fault)
					error = -EIO;
				continue;
			}
			if (kind == SHORT_COPY && fault) {
				bytes--;
				error = -EFAULT;
			}
			if (playback)
				memcpy(dma, user, bytes);
			else
				memcpy(user, dma, bytes);
		}
		int rc = writer(&pcm, hw, planar ? (void *)bufs : bufs[0], off, frames, copy, kernel);

		assert(rc == error && step.imports == imports && step.calls == calls);
		assert(!memcmp(&actual, &expected, sizeof(actual)));
		spans++;
		if (rc) {
			faults++;
			break;
		}
	}
}

int main(void)
{
	const int counts[] = { 1, 2, 3, 8, 32 };

	for (size_t i = 0; i < sizeof(counts) / sizeof(counts[0]); i++) {
		for (int width = 1; width <= 4; width++) {
			for (int mask = 0; mask < 16; mask++) {
				bool planar = mask & 1, playback = mask & 2, kernel = mask & 4;

				for (int kind = COPY; kind <= SILENCE_ERROR; kind++) {
					if ((kind == BAD_USER && kernel) || (kind == OMIT_PLANE && !planar))
						continue;
					if (!playback && (kind == SILENCE || kind >= DRIVER_SILENCE))
						continue;
					exercise(counts[i], width, planar, playback, kernel, mask & 8, kind);
				}
			}
		}
	}
	printf("PCM plane: %d byte-exact spans, %d injected errors\n", spans, faults);
	return 0;
}
