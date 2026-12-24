// SPDX-License-Identifier: GPL-2.0-only
/*
 * Programs write MIDI data while a driver sends. The driver takes whatever the
 * buffer holds, also in the middle of a copy from the program. Every byte must
 * leave once, in order, and only after it was copied.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __user
#define GFP_KERNEL 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define snd_BUG_ON(x) ({ bool bug = (x); faults += bug; bug; })
#define rmidi_dbg(...) ((void)0)
#define wake_up(x) ((void)(x))
#define spin_lock_irqsave(l, f) ((f) = 0, take(l))
#define spin_unlock_irqrestore(l, f) ((void)(f), drop(l))
#define get_aligned_size(runtime, size) ((void)(runtime), (size))
#define kvfree(p) (live--, free(p))
#define snd_rawmidi_output_trigger(s, up) (triggered = true, driver(s))

struct snd_rawmidi_runtime {
	unsigned char *buffer;
	size_t buffer_size, appl_ptr, hw_ptr, avail_min, avail;
	int sleep;
	bool drain;
};
struct snd_rawmidi_substream {
	struct snd_rawmidi_runtime *runtime;
	size_t bytes;
	int lock;
	bool append;
};

static int live, faults, checks, copies;
static bool triggered;
static void take(int *l) { if ((*l)++) faults++; }
static void drop(int *l) { if (--(*l)) faults++; }
static void driver(struct snd_rawmidi_substream *s);
static unsigned long copy_from_user(void *to, const void *from, unsigned long n);
static __attribute__((unused)) void *kvmalloc(size_t n, int gfp) { (void)gfp; live++; return malloc(n); }

#include "rawmidi-under-test.h"

static uint32_t seed = 7;
static uint32_t rnd(void) { seed = seed * 1103515245 + 12345; return seed >> 8; }
static struct snd_rawmidi_substream *writing;
static const unsigned char *bad;	/* the first address that cannot be read */
static unsigned char sent[1 << 16];
static size_t nsent;
static bool busy, stopped;

/* Sends some or all of what the buffer holds. */
static void driver(struct snd_rawmidi_substream *s)
{
	unsigned char b[256];
	int n, count = 1 + rnd() % sizeof(b);

	if (stopped || (busy && rnd() % 4 == 0))
		return;
	take(&s->lock);
	while ((n = __snd_rawmidi_transmit_peek(s, b, count)) > 0) {
		if (__snd_rawmidi_transmit_ack(s, n) != n)
			faults++;
		memcpy(sent + nsent, b, n);
		nsent += n;
		if (busy && rnd() % 3 == 0)
			break;
	}
	drop(&s->lock);
}

static unsigned long copy_from_user(void *to, const void *from, unsigned long n)
{
	if (writing->lock)
		faults++;	/* it may sleep */
	if (++copies > 10000) {
		printf("a write to a full buffer does not end\n");
		exit(1);
	}
	driver(writing);
	if (bad && (const unsigned char *)from + n > bad)
		return n;
	memcpy(to, from, n);
	driver(writing);
	return 0;
}

int main(void)
{
	static unsigned char buffer[4096], data[9000];
	static const int sizes[] = { 1, 2, 3, 63, 64, 65, 300, 1023, 1024, 1025, 4095, 4096, 5000, 8999 };
	int rounds = 100000;
	long total = 0;

	for (int i = 0; i < rounds; i++) {
		size_t size = rnd() % 3 ? 4096 : 32 + rnd() % 1000, start = rnd() % size;
		struct snd_rawmidi_runtime r = { .buffer = buffer, .buffer_size = size, .appl_ptr = start,
						 .hw_ptr = start, .avail = size, .avail_min = 1 };
		struct snd_rawmidi_substream s = { .runtime = &r, .append = rnd() % 3 == 0 };
		size_t done = 0;

		writing = &s;
		nsent = 0;
		busy = rnd() % 2;
		stopped = rnd() % 8 == 0;
		memset(buffer, 0xee, sizeof(buffer));	/* old contents */
		for (int k = 1 + rnd() % 4; k; k--) {
			long n = rnd() % 2 ? 3 : sizes[rnd() % 14], ret, room = r.avail;

			if (done + n > sizeof(data) - 1)
				break;
			for (long j = 0; j < n; j++)
				data[done + j] = rnd() % 0xee;
			bad = rnd() % 8 ? NULL : data + done + rnd() % n;
			triggered = false;
			copies = 0;
			ret = snd_rawmidi_user_write1(&s, data + done, n);
			checks++;
			if (ret > n || !ret || (ret < 0 && ret != -EFAULT && ret != -EAGAIN))
				faults++;
			if (ret == -EFAULT && !bad)
				faults++;
			if (ret == -EAGAIN && (!s.append || room >= n))
				faults++;
			if (!bad && !s.append && ret < min(n, room))
				faults++;	/* there was room */
			if (s.append && !bad && ret > 0 && ret != n)
				faults++;	/* a message in pieces */
			if (ret > 0)
				done += ret;
			if (ret > 0 && r.avail < size && !triggered)
				faults++;	/* nobody told the driver */
			if (r.avail > size || r.appl_ptr >= size || r.hw_ptr >= size)
				faults++;
			if (r.avail == 0)
				break;
		}
		busy = stopped = false;
		driver(&s);
		if (nsent != done || memcmp(sent, data, done) || r.avail != size || s.lock || live)
			faults++;
		total += done;
	}
	printf("MIDI writes: %d, %ld bytes, %d faults\n", checks, total, faults);
	return faults != 0;
}
