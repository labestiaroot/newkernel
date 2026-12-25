// SPDX-License-Identifier: GPL-2.0-only
/*
 * Programs write MIDI data while a driver sends. Whenever the lock is free, also
 * in the middle of a copy, the driver takes what the buffer holds, or another
 * thread writes a note. Every byte must leave once, in order, and only after it
 * was copied, and the note must not land inside a message that had room.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __user
#define GFP_KERNEL 0
#define PAGE_SIZE 4096UL
#define min(a, b) ((a) < (b) ? (a) : (b))
#define min_t(type, a, b) min((type)(a), (type)(b))
#define snd_BUG_ON(x) ({ bool bug = (x); faults += bug; bug; })
#define rmidi_dbg(...) ((void)0)
#define wake_up(x) ((void)(x))
#define spin_lock_irqsave(l, f) ((f) = 0, take(l))
#define spin_unlock_irqrestore(l, f) ((void)(f), drop(l))
#define get_aligned_size(runtime, size) ((void)(runtime), (size))
#define kvfree(p) (live--, free(p))
#define snd_rawmidi_buffer_ref(runtime) ((void)(runtime))
#define snd_rawmidi_buffer_unref(runtime) ((void)(runtime))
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

static int live, faults, torn, checks, copies;
static bool triggered;
static void take(int *l) { if ((*l)++) faults++; }
static void drop(int *l);
static void driver(struct snd_rawmidi_substream *s);
static void *watched_memcpy(void *to, const void *from, size_t n);
static unsigned long copy_from_user(void *to, const void *from, unsigned long n);
static __attribute__((unused)) void *kvmalloc(size_t n, int gfp) { (void)gfp; live++; return malloc(n); }

#undef memcpy
#define memcpy watched_memcpy
#include "rawmidi-under-test.h"
#undef memcpy

static uint32_t seed = 7;
static uint32_t rnd(void) { seed = seed * 1103515245 + 12345; return seed >> 8; }
static struct snd_rawmidi_substream *writing;
static const unsigned char *bad;	/* the first address that cannot be read */
static unsigned char sent[1 << 16];
static size_t nsent;
static bool busy, stopped, acting;
static const unsigned char note[] = { 0xf1, 0xf2, 0xf3 };
static bool note_waits;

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

/* The lock is free: the driver and the other thread may run. */
static void others(void)
{
	if (acting || writing->lock)
		return;
	acting = true;
	driver(writing);
	if (note_waits && rnd() % 4 == 0) {
		note_waits = false;
		if (snd_rawmidi_user_write1(writing, note, sizeof(note)) != sizeof(note))
			faults++;
	}
	acting = false;
}

static void drop(int *l)
{
	if (--(*l))
		faults++;
	others();
}

static void *watched_memcpy(void *to, const void *from, size_t n)
{
	others();
	memcpy(to, from, n / 2);
	others();
	return memcpy((char *)to + n / 2, (const char *)from + n / 2, n - n / 2);
}

static unsigned long copy_from_user(void *to, const void *from, unsigned long n)
{
	if (writing->lock)
		faults++;	/* it may sleep */
	if (++copies > 10000) {
		printf("a write to a full buffer does not end\n");
		exit(1);
	}
	others();
	if (bad && (const unsigned char *)from + n > bad)
		return n;
	watched_memcpy(to, from, n);
	others();
	return 0;
}

/* Two threads share the port: one sends a long message, the other a note. */
static void two_threads(void)
{
	static unsigned char buffer[4096], data[4096];
	long n = 4 + rnd() % (sizeof(buffer) - sizeof(note) - 4);
	size_t start = rnd() % sizeof(buffer), at;
	struct snd_rawmidi_runtime r = { .buffer = buffer, .buffer_size = sizeof(buffer), .appl_ptr = start,
					 .hw_ptr = start, .avail = sizeof(buffer), .avail_min = 1 };
	struct snd_rawmidi_substream s = { .runtime = &r, .append = rnd() % 2 };

	for (long i = 0; i < n; i++)
		data[i] = rnd() % 0xee;
	writing = &s;
	nsent = copies = 0;
	bad = NULL;
	note_waits = true;
	stopped = rnd() % 2;
	busy = !stopped;
	if (snd_rawmidi_user_write1(&s, data, n) != n)
		faults++;
	if (note_waits) {
		note_waits = false;
		if (snd_rawmidi_user_write1(&s, note, sizeof(note)) != sizeof(note))
			faults++;
	}
	busy = stopped = false;
	driver(&s);
	at = sent[0] == note[0] ? 0 : n;
	if (nsent != n + sizeof(note) || memcmp(sent + at, note, sizeof(note)) ||
	    memcmp(sent + (at ? 0 : sizeof(note)), data, n))
		torn++;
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
	for (int i = 0; i < 20000; i++)
		two_threads();
	printf("MIDI writes: %d, %ld bytes, %d faults, %d of 20000 messages torn by a note\n",
	       checks, total, faults, torn);
	return faults || torn;
}
