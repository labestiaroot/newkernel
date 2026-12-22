// SPDX-License-Identifier: GPL-2.0-only
/* Model the hardware parameters and the interrupt cursor at both ALSA widths. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
#if BITS_PER_LONG == 32
typedef u32 snd_pcm_uframes_t;
typedef int32_t snd_pcm_sframes_t;
#define fls(n) ((n) ? 32 - __builtin_clz(n) : 0)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define do_div(n, d) ((n) /= (d))
#include <reciprocal.h>
#else
typedef u64 snd_pcm_uframes_t;
typedef int64_t snd_pcm_sframes_t;
#endif

struct snd_pcm_runtime {
	snd_pcm_uframes_t period_size, periods, buffer_size, hw_ptr_interrupt, boundary;
#if BITS_PER_LONG == 32
	snd_pcm_uframes_t irq_period_size, xfer_buffer_size;
	struct reciprocal_value irq_period_recip, xfer_recip;
#endif
};

#define params_period_size(p) (p)
#define params_periods(p) 4
#define params_buffer_size(p) ((p) * 4)

static void configure(struct snd_pcm_runtime *runtime, snd_pcm_uframes_t params)
{
#include <configure.h>
}

static unsigned cases, divisions;
#define likely(x) (x)
#define reciprocal_divide(a, r) (divisions++, reciprocal_divide(a, r))
#include <rounding.h>

static void advance(struct snd_pcm_runtime *runtime, snd_pcm_uframes_t new_hw_ptr, bool in_interrupt)
{
	snd_pcm_sframes_t delta;
#include <interrupt.h>
}

static void check(u32 period, u32 prepared, u64 start, u64 elapsed, u64 boundary, bool irq)
{
	struct snd_pcm_runtime rt = { .boundary = boundary, .hw_ptr_interrupt = start };
	u64 whole = elapsed / period * period;
	u64 want = irq ? (start + whole) % boundary : start;
	bool fast = !BASELINE && BITS_PER_LONG == 32 && irq && prepared == period && elapsed != period;

	/* Simulate a geometry change after setup, without updating the cached divisors. */
	configure(&rt, prepared);
	if (prepared != period) {
		rt.period_size = period;
		rt.buffer_size = 4 * period;
	}
	divisions = 0;
	advance(&rt, (start + elapsed) % boundary, irq);
	cases++;
	if (rt.hw_ptr_interrupt != want || divisions != fast) {
		fprintf(stderr, "%u-bit period=%u configured=%u start=%" PRIu64 " elapsed=%" PRIu64
			" irq=%d got=%" PRIu64 " expected=%" PRIu64 " divisions=%u expected=%d\n",
			BITS_PER_LONG, period, prepared, start, elapsed, irq,
			(u64)rt.hw_ptr_interrupt, want, divisions, fast);
		exit(1);
	}
}

int main(void)
{
	const u32 periods[] = { 1, 2, 3, 7, 31, 32, 63, 64, 65, 96, 127, 128, 192, 441, 480, 1025, 4096 };

	for (size_t i = 0; i < sizeof(periods) / sizeof(periods[0]); i++) {
		u32 p = periods[i];
		u64 boundary = 4 * p;

		/* ALSA uses the largest repeated buffer doubling below LONG_MAX - buffer_size. */
		while (boundary * 2 <= (BITS_PER_LONG == 32 ? INT32_MAX : INT64_MAX) - 4 * p)
			boundary *= 2;
		u64 deltas[] = { 0, 1, p - 1, p, p + 1, 2 * p - 1, 2 * p, 3 * p + 1,
				 boundary / 2 - 1, boundary / 2, boundary - 1 };
		for (size_t j = 0; j < sizeof(deltas) / sizeof(deltas[0]); j++) {
			u64 d = deltas[j];

			check(p, p, 0, d, boundary, true);
			check(p, p, boundary - 2 * p, d, boundary, true);
			check(p, p + 1, boundary - p, d, boundary, true);
			check(p, 0, 0, d, boundary, true);
			check(p, p, boundary - p, d, boundary, false);
		}
	}
	printf("PCM period %u-bit passed %u cases\n", BITS_PER_LONG, cases);
	return 0;
}
