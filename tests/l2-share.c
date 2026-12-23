// SPDX-License-Identifier: GPL-2.0-only
/*
 * Measure how much an ordinary task on another CPU slows down a real-time task
 * through the shared L2 cache. Run on a unit, with no audio application:
 *
 *   l2-share [KB] [seconds] [copying CPU]
 *
 * Every 1.45 ms a FIFO task on CPU 1 reads KB (default 192) of its own data
 * once, in a fixed random order, as an audio period reads its voices and
 * tables. It does so alone, and then while an ordinary task on another CPU
 * (default 0) copies 768 KB pictures without a pause. If CPU 1 copies, CPU 2
 * reads.
 *
 * Reading more than about 256 KB from memory takes longer than the 1.45 ms.
 * The line then says how many passes were late. Compare only the medians.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LINE 32
#define PERIOD_NS 1451247
#define PICTURE (768 * 1024)
#define MAX_PERIODS 60000

static unsigned int took[MAX_PERIODS];

static long long now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void pin(int cpu)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	if (sched_setaffinity(0, sizeof(set), &set)) {
		perror("sched_setaffinity");
		exit(1);
	}
}

static void *memory(size_t bytes)
{
	void *p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);

	if (p == MAP_FAILED) {
		perror("mmap");
		exit(1);
	}
	memset(p, 1, bytes);
	return p;
}

/* One closed walk over every line, so that no prefetcher can follow it. */
static void **walk(size_t lines)
{
	char *data = memory(lines * LINE);
	unsigned int *order = memory(lines * sizeof(*order)), seed = 12345;

	for (size_t i = 0; i < lines; i++)
		order[i] = i;
	for (size_t i = lines - 1; i > 0; i--) {
		unsigned int j, t = order[i];

		seed = seed * 1103515245u + 12345u;
		j = (seed >> 8) % (i + 1);
		order[i] = order[j];
		order[j] = t;
	}
	for (size_t i = 0; i < lines; i++)
		*(void **)(data + order[i] * LINE) = data + order[(i + 1) % lines] * LINE;
	return (void **)(data + order[0] * LINE);
}

static int compare(const void *a, const void *b)
{
	unsigned int x = *(const unsigned int *)a, y = *(const unsigned int *)b;

	return (x > y) - (x < y);
}

static void measure(const char *name, void **at, size_t lines, unsigned int periods)
{
	unsigned int late = 0;
	long long next = now();

	for (unsigned int i = 0; i < periods; i++) {
		struct timespec t;
		long long start;

		next += PERIOD_NS;
		t.tv_sec = next / 1000000000;
		t.tv_nsec = next % 1000000000;
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR)
			;
		start = now();
		for (size_t n = 0; n < lines; n++)
			at = *(void ** volatile *)at;
		took[i] = now() - start;
		late += took[i] > PERIOD_NS;
	}
	qsort(took, periods, sizeof(took[0]), compare);
	printf("%-8s median %7.1f  p99 %7.1f  worst %7.1f us, %5.1f ns a read, %u late\n", name,
	       took[periods / 2] / 1e3, took[periods * 99ULL / 100] / 1e3, took[periods - 1] / 1e3,
	       (double)took[periods / 2] / lines, late);
}

static pid_t copy_pictures(int cpu)
{
	pid_t parent = getpid(), child = fork();
	char *from, *to;

	if (child)
		return child;
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (getppid() != parent)
		_exit(1);
	pin(cpu);
	from = memory(PICTURE);
	to = memory(PICTURE);
	for (;;) {
		memcpy(to, from, PICTURE);
		__asm__ volatile("" : : "r"(to) : "memory");
	}
}

int main(int argc, char **argv)
{
	unsigned int kb = argc > 1 ? strtoul(argv[1], NULL, 0) : 192;
	unsigned int seconds = argc > 2 ? strtoul(argv[2], NULL, 0) : 10;
	unsigned int copier = argc > 3 ? strtoul(argv[3], NULL, 0) : 0;
	unsigned int reader = copier == 1 ? 2 : 1;
	unsigned int periods = seconds * (1000000000LL / PERIOD_NS);
	struct sched_param fifo = { .sched_priority = 80 };
	size_t lines = kb * 1024UL / LINE;
	pid_t other;
	void **at;

	if (kb < 1 || kb > 4096 || !periods || periods > MAX_PERIODS || copier > 3) {
		fprintf(stderr, "usage: l2-share [KB, 1-4096] [seconds, 1-%lld] [copying CPU, 0-3]\n",
			MAX_PERIODS / (1000000000LL / PERIOD_NS));
		return 2;
	}
	other = copy_pictures(copier);
	if (other < 0) {
		perror("fork");
		return 1;
	}
	kill(other, SIGSTOP);
	pin(reader);
	at = walk(lines);
	if (mlockall(MCL_CURRENT))
		perror("mlockall");
	if (sched_setscheduler(0, SCHED_FIFO, &fifo)) {
		perror("sched_setscheduler");
		kill(other, SIGKILL);
		return 1;
	}
	printf("%u KB every 1.45 ms on CPU %u, copying on CPU %u\n", kb, reader, copier);
	measure("alone", at, lines, periods);
	kill(other, SIGCONT);
	usleep(200000);
	measure("copying", at, lines, periods);
	kill(other, SIGKILL);
	waitpid(other, NULL, 0);
	return 0;
}
