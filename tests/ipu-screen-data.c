// SPDX-License-Identifier: GPL-2.0-only
/* Model for tests/ipu-screen-data.py: the display FIFO's registers and the two errors of a late memory. */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef struct { int counter; } atomic_t;
typedef struct { int64_t counter; } atomic64_t;

static const char *test_case;
static unsigned int seed_now;
#define FAIL(...) do { fprintf(stderr, "%s, sequence %u: ", test_case, seed_now); fprintf(stderr, __VA_ARGS__); \
	fputc('\n', stderr); exit(1); } while (0)
#define CHECK(x) do { if (!(x)) FAIL("line %d: %s", __LINE__, #x); } while (0)

#define __iomem
#define EXPORT_SYMBOL_GPL(x) struct exported_##x
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define GFP_KERNEL 0
#define PAGE_SIZE 4096
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IPU_NUM_IRQS 480
#include "numbers.h"

/* The FIFO */
struct device { int unused; };
struct clk;
struct mutex { bool held; };
struct ipu_dmfc_priv;
struct ipu_soc { struct ipu_dmfc_priv *dmfc_priv; };
static void mutex_init(struct mutex *m) { m->held = false; }
static void mutex_lock(struct mutex *m) { CHECK(!m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { CHECK(m->held); m->held = false; }
static u32 fifo[PAGE_SIZE / 4];
static bool fifo_on;
static u32 readl(void *address) { return *(u32 *)address; }
static void writel(u32 value, void *address)
{
	unsigned int reg = (char *)address - (char *)fifo;

	CHECK(!fifo_on || (reg != 4 && reg != 0xc));	/* never shared out while it is in use */
	*(u32 *)address = value;
}
static void *devm_kzalloc(struct device *d, size_t size, int flags)
{
	static char pool[4096] __attribute__((aligned(16)));

	CHECK(size <= sizeof(pool));
	return memset(pool, 0, size);
}
#define devm_ioremap(dev, base, size) ((void *)fifo)
#define IPU_CONF_DMFC_EN 0
#define ipu_module_enable(ipu, bit) ((void)(ipu), fifo_on = true)
#define ipu_module_disable(ipu, bit) ((void)(ipu), fifo_on = false)
struct dmfc_channel;
int ipu_dmfc_enable_channel(struct dmfc_channel *dmfc);
void ipu_dmfc_disable_channel(struct dmfc_channel *dmfc);
void ipu_dmfc_config_wait4eot(struct dmfc_channel *dmfc, int width);
struct dmfc_channel *ipu_dmfc_get(struct ipu_soc *ipu, int channel);
void ipu_dmfc_put(struct dmfc_channel *dmfc);
int ipu_dmfc_init(struct ipu_soc *ipu, struct device *dev, unsigned long base, struct clk *ipu_clk);
void ipu_dmfc_exit(struct ipu_soc *ipu);
#include "fifo.h"

/* One plane's part: burst in bits 7:6, size in 5:3 as a power of two below 2048 pixels, start in 2:0 */
static int part(int channel, int *start)
{
	u32 value = channel == 28 ? fifo[1] & 0xff : fifo[3] >> (channel == 27 ? 8 : 0) & 0xff;

	*start = (value & 7) * 256;
	return value ? 2048 >> (value >> 3 & 7) : 0;
}

static void split(void)
{
	static const int orders[][4] = { { 23 }, { 23, 27 }, { 27, 23 }, { 23, 27, 28 }, { 28, 23, 27 }, { 23, 28, 27 },
					 { 28 } };
	static const int all[] = { 23, 27, 28 }, turn_bit[] = { 20, 21, 16 }, lines[] = { 3, 2, 2 };

	for (int o = 0; o < ARRAY_SIZE(orders); o++) {
		struct dmfc_channel *channels[3] = { 0 };
		struct ipu_soc ipu = { 0 };
		struct device dev;
		bool second = false, taken[2048] = { false };

		memset(fifo, 0xff, sizeof(fifo));
		CHECK(!ipu_dmfc_init(&ipu, &dev, 0, NULL));
		for (int i = 0; i < 4 && orders[o][i]; i++) {
			int k = orders[o][i] == 23 ? 0 : orders[o][i] == 27 ? 1 : 2;

			channels[k] = ipu_dmfc_get(&ipu, orders[o][i]);
			CHECK(channels[k] && channels[k]->data->ipu_channel == orders[o][i]);
			second |= k == 2;
		}
		CHECK(!(fifo[1] & ~0xffu) && !(fifo[3] & ~0xffffu));	/* the other users have no part */
		for (int k = 0; k < 3; k++) {
			int start, size = part(all[k], &start);

			if (size != (second ? 512 : k == 2 ? 0 : 1024))
				FAIL("order %d: channel %d has %d pixels", o, all[k], size);
			CHECK(!size || (k == 2 ? fifo[1] : fifo[3] >> k * 8 & 0xff) >> 6 == 1);	/* bursts of 64 pixels */
			CHECK(start + size <= 2048);
			for (int i = start; i < start + size; i++) {
				CHECK(!taken[i]);
				taken[i] = true;
			}
			for (int width = 1; channels[k] && width <= 1920; width++) {
				ipu_dmfc_config_wait4eot(channels[k], width);
				if ((fifo[5] >> turn_bit[k] & 1) != (size / width > lines[k]))
					FAIL("order %d: channel %d waits wrongly at a width of %d", o, all[k], width);
			}
		}
		for (int round = 0; round < 2; round++) {
			for (int k = 0; k < 3; k++)
				if (channels[k])
					CHECK(!ipu_dmfc_enable_channel(channels[k]) && fifo_on);
			for (int k = 0; k < 3; k++)
				if (channels[k])
					ipu_dmfc_disable_channel(channels[k]);
			CHECK(!fifo_on);
		}
	}
}

/* The two errors are events that the IPU has, and that its error interrupt looks at */
static void numbers(void)
{
	const int errors[] = { IPU_IRQ_DI0_SYNC_DISP_ERR, IPU_IRQ_DI1_SYNC_DISP_ERR,
			       IPU_IRQ_NFB4EOF + IPUV3_CHANNEL_MEM_BG_SYNC, IPU_IRQ_NFB4EOF + IPUV3_CHANNEL_MEM_DC_SYNC };

	/* IPU_INT_STAT_10, DI0_SYNC_DISP_ERR and DI1_SYNC_DISP_ERR */
	CHECK(IPU_IRQ_DI0_SYNC_DISP_ERR == (10 - 1) * 32 + 19 && IPU_IRQ_DI1_SYNC_DISP_ERR == (10 - 1) * 32 + 20);
	for (int i = 0; i < ARRAY_SIZE(errors); i++) {
		bool looked_at = false;

		CHECK(!(unused[errors[i] / 32] >> errors[i] % 32 & 1));
		for (int k = 0; k < ARRAY_SIZE(int_reg); k++)
			looked_at |= int_reg[k] == errors[i] / 32;
		CHECK(looked_at);
	}
}

/* Three threads, of which one runs at a time. Any call into the kernel can hand over to another. */
enum { PROGRAM, WORKER, INTERRUPT, THREADS };
static pthread_mutex_t baton = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake[THREADS] = { PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER, PTHREAD_COND_INITIALIZER };
static int turn;
static bool (*until[THREADS])(void);
static bool over;
static __thread int me;
static long now;

static u32 lottery;
static u32 rnd(u32 n)
{
	lottery ^= lottery << 13;
	lottery ^= lottery >> 17;
	lottery ^= lottery << 5;
	return lottery % n;
}

/* The errors. A bit stays set until it is cleared, and an interrupt that was switched off is masked when it comes. */
enum { HZ = 100 };
static struct { bool status, masked; int depth; } line[2];
static int in_handler;		/* the line, or -1 */
static int faulty;		/* which errors the memory causes */
static bool clean, on, leaving, cancelled;
static long started;
static unsigned int accepted, warned;
static long accepted_at;

static void hardware(void)
{
	/* switching on or off causes both, whatever the memory does */
	int errors = !on || leaving || now < started + HZ * 9 / 10 ? 3 : clean ? 0 : faulty;

	for (int i = 0; i < 2; i++)
		if (errors >> i & 1 && !rnd(3))
			line[i].status = true;
}

static void pass(void)
{
	int ready[THREADS], n = 0;

	if (over)	/* the threads end one by one */
		return;
	hardware();
	if (!rnd(8))
		now += rnd(3);
	if (cancelled && !rnd(40))	/* another program holds up the end */
		now += 2 * HZ;
	for (int idle = 0; ; idle++) {
		for (int i = 0; i < THREADS; i++)
			if (!until[i] || until[i]())
				ready[n++] = i;
		if (n)
			break;
		CHECK(idle < 100000);
		now++;
		hardware();
	}
	turn = ready[rnd(n)];
	if (turn == me)
		return;
	pthread_cond_signal(&wake[turn]);
	while (turn != me)
		pthread_cond_wait(&wake[me], &baton);
}

static void wait_until(bool (*condition)(void))
{
	until[me] = condition;
	pass();
	until[me] = NULL;
}

/* What the driver uses of the kernel */
struct work_struct { int unused; };
struct delayed_work { struct work_struct work; };
struct drm_crtc { int unused; };
struct ipu_plane; struct ipu_dc; struct ipu_di; struct drm_pending_vblank_event;
typedef int irqreturn_t;
#define IRQ_HANDLED 1
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
static bool is_power_of_2(unsigned long n) { return n && !(n & (n - 1)); }
#define READ_ONCE(x) ({ pass(); (x); })
#define WRITE_ONCE(x, v) do { pass(); (x) = (v); pass(); } while (0)
#define xchg(p, v) ({ pass(); __typeof__(*(p)) old_ = *(p); *(p) = (v); pass(); old_; })
static int system_unbound_wq;
static bool queued, working;
static int cancelling;
static long due;

static bool queue_delayed_work(int queue, struct delayed_work *work, long delay)
{
	pass();
	if (me == INTERRUPT) {
		CHECK(!accepted || now >= accepted_at + HZ);	/* one a second */
		CHECK(now >= started + HZ);			/* and none that came from switching on */
		accepted++;
		accepted_at = now;
	}
	if (queued || cancelling)	/* as Linux 6.12 does while cancel_delayed_work_sync() runs */
		return false;
	queued = true;
	due = now + delay;
	return true;
}
static bool work_done(void) { return !working; }
static void cancel_delayed_work_sync(struct delayed_work *work)
{
	pass();
	cancelling++;
	queued = false;
	cancelled = true;
	wait_until(work_done);
	cancelling--;
	pass();
}
static void enable_irq(int irq)
{
	pass();
	CHECK(line[irq].depth > 0);
	if (!--line[irq].depth)
		line[irq].status = line[irq].masked = false;	/* see ipu_irq_enable() */
	pass();
}
static void disable_irq_nosync(int irq)
{
	pass();
	line[irq].depth++;
	pass();
}
static int awaited;
static bool handler_done(void) { return in_handler != awaited; }
static void synchronize_irq(int irq)
{
	awaited = irq;
	wait_until(handler_done);
}
static void warn(const char *what, unsigned int count);
#define dev_warn(dev, text, what, count) ((void)(dev), warn(what, count))
#include "report.h"

static struct ipu_crtc crtc;
static void warn(const char *what, unsigned int count)
{
	CHECK(me == WORKER && is_power_of_2(count) && count == 1u << warned);
	CHECK(!strcmp(what, "pixel") || !strcmp(what, "frame"));
	CHECK(!clean && (faulty == 3 || !strcmp(what, faulty == 1 ? "pixel" : "frame")));
	warned++;
	pass();
}

static bool work_due(void) { return over || (queued && now >= due); }
static void *worker(void *unused)
{
	me = WORKER;
	pthread_mutex_lock(&baton);
	while (turn != me)
		pthread_cond_wait(&wake[me], &baton);
	for (;;) {
		wait_until(work_due);
		if (over)
			break;
		if (!work_due())	/* cancelled */
			continue;
		queued = false;
		working = true;
		ipu_late_work(&crtc.late_work.work);
		working = false;
	}
	until[me] = NULL;
	turn = PROGRAM;
	pthread_cond_signal(&wake[PROGRAM]);
	pthread_mutex_unlock(&baton);
	return NULL;
}

static bool error_waits(void)
{
	return over || (line[0].status && !line[0].masked) || (line[1].status && !line[1].masked);
}
static void *interrupt(void *unused)
{
	me = INTERRUPT;
	pthread_mutex_lock(&baton);
	while (turn != me)
		pthread_cond_wait(&wake[me], &baton);
	for (;;) {
		wait_until(error_waits);
		if (over)
			break;
		for (int i = 0; i < 2; i++) {
			if (!line[i].status || line[i].masked)
				continue;
			line[i].masked = true;
			line[i].status = false;
			if (line[i].depth)
				continue;
			in_handler = i;
			CHECK(on);
			CHECK(ipu_late_irq_handler(i, &crtc) == IRQ_HANDLED);
			in_handler = -1;
			if (!line[i].depth)
				line[i].masked = false;
		}
	}
	turn = PROGRAM;
	pthread_cond_signal(&wake[PROGRAM]);
	pthread_mutex_unlock(&baton);
	return NULL;
}

static long alarm_at;
static bool rested(void) { return now >= alarm_at; }
static void rest(long time)
{
	alarm_at = now + time;
	wait_until(rested);
}

/* What comes just before the end is dropped, and that is one error at most */
static void check_count(unsigned int errors, unsigned int count_before)
{
	unsigned int count = crtc.late_count;

	CHECK(!crtc.late_seen);
	if (count - count_before > errors || errors - (count - count_before) > 1)
		FAIL("%u errors, but the count went from %u to %u", errors, count_before, count);
	CHECK(!clean || count == count_before);
	CHECK(warned == (count ? 32 - __builtin_clz(count) : 0));
}

static void report(void)
{
	pthread_t threads[2];

	memset(&crtc, 0, sizeof(crtc));
	memset(until, 0, sizeof(until));
	crtc.late_irq[0] = 0;
	crtc.late_irq[1] = 1;
	for (int i = 0; i < 2; i++) {	/* requested, but not switched on */
		line[i].status = false;
		line[i].masked = true;
		line[i].depth = 1;
	}
	over = on = leaving = cancelled = queued = working = false;
	cancelling = 0;
	in_handler = -1;
	accepted = warned = 0;
	now = started = accepted_at = 0;
	faulty = 1 + rnd(3);
	me = turn = PROGRAM;
	pthread_mutex_lock(&baton);
	until[WORKER] = work_due;	/* until they wait for it themselves */
	until[INTERRUPT] = error_waits;
	CHECK(!pthread_create(&threads[0], NULL, worker, NULL));
	CHECK(!pthread_create(&threads[1], NULL, interrupt, NULL));
	for (int i = 0; i < 6; i++) {
		unsigned int before = accepted, count_before = crtc.late_count;
		long time = rnd(3) ? rnd(3 * HZ) : rnd(20 * HZ);

		clean = rnd(2);
		on = true;
		started = now;
		ipu_late_start(&crtc);
		rest(time);
		if (clean)
			CHECK(accepted == before);
		else if (time > 3 * HZ)
			CHECK(accepted > before);
		if (!clean && accepted - before < time / HZ / 2 - 1 && time > 3 * HZ)
			FAIL("%u seconds with an error in %ld", accepted - before, time / HZ);
		leaving = true;		/* the clocks change first */
		for (int k = rnd(6); k--;)
			pass();
		ipu_late_stop(&crtc);
		leaving = cancelled = false;
		CHECK(!queued && !working && in_handler < 0 && !crtc.late_armed);
		CHECK(line[0].depth == 1 && line[1].depth == 1);
		check_count(accepted - before, count_before);
		on = false;
		if (rnd(2))
			rest(rnd(3 * HZ));
		CHECK(!queued && !crtc.late_armed && line[0].depth == 1 && line[1].depth == 1);
	}
	over = true;
	for (int i = 0; i < 2; i++) {
		turn = WORKER + i;
		pthread_cond_signal(&wake[turn]);
		while (turn != me)
			pthread_cond_wait(&wake[me], &baton);
	}
	pthread_mutex_unlock(&baton);
	CHECK(!pthread_join(threads[0], NULL) && !pthread_join(threads[1], NULL));
}

int main(int argc, char **argv)
{
	unsigned int runs, seen = 0;

	CHECK(argc == 3);
	test_case = argv[1];
	runs = strtoul(argv[2], NULL, 0);
	if (!strcmp(test_case, "split")) {
		split();
	} else if (!strcmp(test_case, "numbers")) {
		numbers();
	} else {
		CHECK(!strcmp(test_case, "report"));
		for (seed_now = 1; seed_now <= runs; seed_now++) {
			lottery = seed_now * 2654435761u;
			report();
			seen += accepted;
		}
		printf("report: ok, %u sequences, %u errors\n", runs, seen);
		return 0;
	}
	printf("%s: ok\n", test_case);
	return 0;
}
