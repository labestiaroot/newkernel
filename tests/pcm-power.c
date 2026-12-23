// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the ALSA power check with a card that sleeps, resumes or goes away. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SNDRV_CTL_POWER_D0 0x0000
#define SNDRV_CTL_POWER_D2 0x0200
#define SNDRV_CTL_POWER_D3hot 0x0300
#define SNDRV_CTL_POWER_D3cold 0x0301
#define READ_ONCE(value) (*(volatile __typeof__(value) *)&(value))

typedef struct { int counter; } atomic_t;
typedef struct { int wakes; } wait_queue_head_t;
struct snd_card {
	int shutdown;
	unsigned int power_state;
	atomic_t power_ref;
	wait_queue_head_t power_sleep, power_ref_sleep;
};

static struct snd_card board;
static struct { int updates, sleeps, lowest, asleep_with; } seen;
static void (*events[2])(void);

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "line %d failed %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

static int add(atomic_t *value, int step)
{
	seen.updates++;
	value->counter += step;
	if (value->counter < seen.lowest)
		seen.lowest = value->counter;
	return value->counter;
}
#define atomic_inc(value) ((void)add(value, 1))
#define atomic_dec_and_test(value) (!add(value, -1))
#define smp_mb__after_atomic() __sync_synchronize()
#define wake_up(queue) ((void)(queue)->wakes++)

/* One event happens in each sleep. A sleep without an event would never end. */
#define wait_event_cmd(queue, condition, before, after) do { \
	(void)(queue); \
	while (!(condition)) { \
		before; \
		seen.asleep_with = board.power_ref.counter; \
		CHECK(seen.sleeps < 2 && events[seen.sleeps]); \
		events[seen.sleeps++](); \
		after; \
	} \
} while (0)

#include "power-under-test.h"

static void reset(unsigned int state, int shutdown, void (*first)(void), void (*second)(void))
{
	memset(&board, 0, sizeof(board));
	memset(&seen, 0, sizeof(seen));
	board.power_state = state;
	board.shutdown = shutdown;
	events[0] = first;
	events[1] = second;
}

static void start_resume(void) { board.power_state = SNDRV_CTL_POWER_D2; }
static void resume(void) { board.power_state = SNDRV_CTL_POWER_D0; }
static void disconnect(void) { board.shutdown = 1; }

static void balanced(void)
{
	CHECK(board.power_ref.counter == 0 && seen.lowest == 0);
	CHECK(board.power_sleep.wakes == 0);
}

int main(void)
{
	/* A powered card: nothing to wait for and nobody to wake. */
	reset(SNDRV_CTL_POWER_D0, 0, NULL, NULL);
	for (int i = 0; i < 5; i++)
		CHECK(snd_power_wait(&board) == 0);
	balanced();
	CHECK(seen.updates == (BASELINE ? 10 : 0));
	CHECK(board.power_ref_sleep.wakes == (BASELINE ? 5 : 0));

	/* A card that is going away, powered or not. */
	reset(SNDRV_CTL_POWER_D0, 1, NULL, NULL);
	CHECK(snd_power_wait(&board) == -ENODEV);
	balanced();
	reset(SNDRV_CTL_POWER_D3hot, 1, NULL, NULL);
	CHECK(snd_power_wait(&board) == -ENODEV);
	balanced();

	/* Any other state holds the caller, without a reference, until the card is powered or goes away. */
	static const unsigned int asleep[] = { SNDRV_CTL_POWER_D2, SNDRV_CTL_POWER_D3hot, SNDRV_CTL_POWER_D3cold };
	for (size_t i = 0; i < sizeof(asleep) / sizeof(*asleep); i++) {
		reset(asleep[i], 0, resume, NULL);
		CHECK(snd_power_wait(&board) == 0);
		CHECK(seen.sleeps == 1 && seen.asleep_with == 0);
		balanced();
		reset(asleep[i], 0, disconnect, NULL);
		CHECK(snd_power_wait(&board) == -ENODEV);
		CHECK(seen.sleeps == 1 && seen.asleep_with == 0);
		balanced();
	}

	/* ASoC wakes the caller in D2, while the codecs still resume. That is too early. */
	reset(SNDRV_CTL_POWER_D3hot, 0, start_resume, resume);
	CHECK(snd_power_wait(&board) == 0);
	CHECK(seen.sleeps == 2 && seen.asleep_with == 0);
	balanced();

	/* Control reads and writes still hold a reference, and wake a disconnect that waits for it. */
	reset(SNDRV_CTL_POWER_D0, 0, NULL, NULL);
	CHECK(snd_power_ref_and_wait(&board) == 0);
	CHECK(board.power_ref.counter == 1 && board.power_ref_sleep.wakes == 0);
	snd_power_unref(&board);
	CHECK(board.power_ref_sleep.wakes == 1);
	balanced();
	return 0;
}
