// SPDX-License-Identifier: GPL-2.0-only
/* Five cyclic channels finish a period together. Count what one interrupt reads. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "%s, line %d: %s\n", name, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
typedef uintptr_t dma_addr_t;
typedef int irqreturn_t;
enum dma_status { DMA_IN_PROGRESS, DMA_ERROR, DMA_COMPLETE };
enum { IMX_DMATYPE_SSI_SP, IMX_DMATYPE_HDMI };
enum { SDMA_H_INTR, SDMA_H_STATSTOP, SDMA_H_START };
enum { IMX_DMA_SG_LOOP = 1, IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2 };
enum { BD_DONE = 1, BD_WRAP = 2, BD_CONT = 4, BD_INTR = 8, BD_RROR = 16, BD_EXTD = 128 };
enum { STREAMS = 5, PERIOD = 512, FLAGS = BD_CONT | BD_INTR | BD_EXTD };
struct virt_dma_desc { unsigned int tx; };
#include <sdma-types.h>

struct sdma_channel {
	struct { bool lock; } vc;
	struct sdma_desc *desc;
	struct sdma_engine *sdma;
	enum dma_status status;
	unsigned int channel, flags, peripheral_type;
};
struct sdma_engine {
	struct sdma_channel channel[32];
	u32 regs[3], late_peers, deferred;
	bool direct_ssi;
	unsigned int cyclic_errors, cyclic_restarts;
};

static const unsigned int streams[STREAMS] = { 1, 2, 3, 7, 31 };
static struct sdma_engine engine;
static struct sdma_desc rings[32];
static struct sdma_buffer_descriptor bds[32][4];
static unsigned int periods[32], started, reads, writes, handed_back, checks;
static const char *name;
static void (*in_callback)(unsigned int), (*after_check)(void);
static struct { struct sdma_mode_count *at, mode; } spoiled;
static bool fenced;

#define BIT(n) (1UL << (n))
#define unlikely(x) (x)
#define fls(x) (32 - __builtin_clz((u32)(x)))
#define __clear_bit(n, p) (*(p) &= ~BIT(n))
#define spin_lock(l) do { CHECK(!*(l)); *(l) = true; } while (0)
#define spin_unlock(l) do { CHECK(*(l)); restore(); *(l) = false; } while (0)
#define READ_ONCE(x) read_mode(&(x))
#define WRITE_ONCE(x, value) write_mode(&(x), value)
#define atomic_inc(p) (++*(p))
#define atomic_read(p) (*(p))
#define atomic_or(v, p) (*(p) |= (v))
#define atomic_fetch_andnot(v, p) (*(p) & (v) ? (*(p) &= ~(v), (v)) : 0)
#define local_bh_disable() ((void)0)
#define local_bh_enable() ((void)0)
#define local_irq_disable() ((void)0)
#define local_irq_enable() ((void)0)
#define dma_rmb() ((void)0)
#define dma_wmb() (fenced = true)
#define dev_dbg_ratelimited(...)
#define dmaengine_desc_get_callback_invoke(t, r) period(*(t))
#define vchan_cyclic_callback(d) ((void)(d))
#define vchan_cookie_complete(d) CHECK(false)
#define sdma_start_desc(c) CHECK(false)

/* Spoil what was read, so that a second look at the descriptor goes wrong. */
static struct sdma_mode_count read_mode(struct sdma_mode_count *at)
{
	struct sdma_mode_count mode = *at;

	reads++;
	if (mode.status & BD_DONE) {
		spoiled.at = at;
		spoiled.mode = mode;
	}
	*at = (struct sdma_mode_count){ .count = 0xdead, .status = ~mode.status, .command = 1 };
	return mode;
}

/* SDMA still owns a descriptor that was not finished. */
static void restore(void)
{
	if (spoiled.at)
		*spoiled.at = spoiled.mode;
	spoiled.at = NULL;
}

static void write_mode(struct sdma_mode_count *at, struct sdma_mode_count mode)
{
	CHECK(fenced && (mode.status & BD_DONE));
	fenced = false;
	writes++;
	*at = mode;
}

static u32 readl_relaxed(u32 *reg)
{
	CHECK(reg == &engine.regs[SDMA_H_INTR]);
	return *reg;
}

static void writel_relaxed(u32 bits, u32 *reg)
{
	CHECK(reg == &engine.regs[SDMA_H_INTR]);
	*reg &= ~bits;
}

static u32 readl(u32 *reg)
{
	u32 value = *reg;

	CHECK(reg == &engine.regs[SDMA_H_STATSTOP]);
	/* Something can happen between the first look and the lock. */
	if (++checks == 1 && after_check)
		after_check();
	return value;
}

static void writel(u32 bits, u32 *reg)
{
	unsigned int c = fls(bits) - 1;

	CHECK(reg == &engine.regs[SDMA_H_START] && bits == BIT(c));
	CHECK(engine.channel[c].vc.lock && !(engine.regs[SDMA_H_STATSTOP] & bits));
	CHECK(bds[c][rings[c].buf_tail].mode.status & BD_DONE);
	engine.regs[SDMA_H_STATSTOP] |= bits;
	started |= bits;
}

static unsigned int flags(unsigned int c, unsigned int i)
{
	return FLAGS | (i + 1 == rings[c].num_bd ? BD_WRAP : 0);
}

/* The client knows the count, and SDMA does not own the descriptor yet. */
static void period(unsigned int c)
{
	struct sdma_desc *d = &rings[c];

	CHECK(!engine.channel[c].vc.lock && writes == handed_back);
	fenced = false;
	CHECK(d->chn_real_count == 100 + c);
	periods[c]++;
	handed_back++;
	if (in_callback)
		in_callback(c);
}

#include <sdma-irq.h>

static void finish(unsigned int c, unsigned int i, unsigned int status)
{
	bds[c][i].mode.count = 100 + c;
	bds[c][i].mode.status = flags(c, i) | status;
	engine.regs[SDMA_H_INTR] |= BIT(c);
}

static void setup(const char *test, unsigned int num_bd)
{
	name = test;
	memset(&engine, 0, sizeof(engine));
	memset(periods, 0, sizeof(periods));
	started = reads = writes = handed_back = checks = 0;
	spoiled.at = NULL;
	in_callback = NULL;
	after_check = NULL;
	for (unsigned int s = 0; s < STREAMS; s++) {
		unsigned int c = streams[s];

		rings[c] = (struct sdma_desc){ .vd.tx = c, .num_bd = num_bd, .bd = bds[c],
					       .sdmac = &engine.channel[c], .period_len = PERIOD };
		engine.channel[c] = (struct sdma_channel){ .desc = &rings[c], .sdma = &engine,
			.channel = c, .flags = IMX_DMA_SG_LOOP,
			.peripheral_type = IMX_DMATYPE_SSI_SP };
		for (unsigned int i = 0; i < num_bd; i++)
			bds[c][i].mode = (struct sdma_mode_count){
				.count = PERIOD, .status = flags(c, i) | BD_DONE, .command = 2 };
		engine.regs[SDMA_H_STATSTOP] |= BIT(c);
		finish(c, 0, 0);
	}
}

/* Every served channel has one period done and all its descriptors back. */
static void served(unsigned int num_bd)
{
	for (unsigned int s = 0; s < STREAMS; s++) {
		unsigned int c = streams[s];

		CHECK(!engine.channel[c].vc.lock && periods[c] == 1 && rings[c].buf_tail == 1);
		CHECK(engine.channel[c].status == DMA_IN_PROGRESS);
		for (unsigned int i = 0; i < num_bd; i++) {
			struct sdma_mode_count mode = bds[c][i].mode;

			CHECK(mode.count == PERIOD && mode.command == 2);
			CHECK(mode.status == (flags(c, i) | BD_DONE));
		}
	}
}

static void stop(unsigned int c) { engine.regs[SDMA_H_STATSTOP] &= ~BIT(c); }
static void starve(unsigned int c) { if (c == 2 || c == 31) stop(c); }
static void client_stop(void) { engine.channel[2].desc = NULL; }
static void client_restart(void) { engine.regs[SDMA_H_STATSTOP] |= BIT(2); }
static void client_changes_mode(void) { engine.channel[2].flags = 0; }

/* SDMA runs dry on the first channel while the last one is served. */
static void starve_first_late(unsigned int c)
{
	if (c == 1)
		stop(31);
}

/* SDMA finishes the whole ring again and runs dry before the handler ends. */
static void lap_first(unsigned int c)
{
	if (c != 1)
		return;
	for (unsigned int i = 0; i < rings[31].num_bd; i++)
		finish(31, i, 0);
	stop(31);
}

static void stop_ring(unsigned int c)
{
	if (c == 3) {
		handed_back--;
		stop(c);
		engine.channel[c].desc = NULL;
	}
}

int main(void)
{
	for (unsigned int num_bd = 2; num_bd <= 4; num_bd += 2) {
		setup("five streams", num_bd);
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
		served(num_bd);
		CHECK(reads == 2 * STREAMS && writes == STREAMS && checks == 1);
		CHECK(!started && !engine.cyclic_restarts && !engine.cyclic_errors);

		setup("two streams ran dry", num_bd);
		in_callback = starve;
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
		served(num_bd);
		CHECK(started == (BIT(2) | BIT(31)) && engine.cyclic_restarts == 2);

		setup("a served stream runs dry later", num_bd);
		in_callback = starve_first_late;
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
		served(num_bd);
		CHECK(started == BIT(31) && engine.cyclic_restarts == 1);

		setup("a whole ring is finished again", num_bd);
		in_callback = lap_first;
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED && !started);
		CHECK(engine.regs[SDMA_H_INTR] == BIT(31) && !engine.cyclic_restarts);
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED && periods[31] == num_bd + 1);
		CHECK(started == BIT(31) && engine.cyclic_restarts == 1);

		void (*const changes[])(void) = { client_stop, client_restart, client_changes_mode };
		for (unsigned int i = 0; i < 3; i++) {
			setup("the client was faster", num_bd);
			stop(2);
			after_check = changes[i];
			CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
			CHECK(!started && !engine.cyclic_restarts && !engine.channel[2].vc.lock);
		}

		setup("the callback stops a ring", num_bd);
		in_callback = stop_ring;
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
		CHECK(!started && writes == STREAMS - 1);

		setup("SDMA reports an error", num_bd);
		finish(7, 0, BD_RROR);
		CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
		served(num_bd);
		CHECK(engine.cyclic_errors == 1 && !started);
	}

	/* Without a cyclic channel there is nothing to check. */
	setup("no active ring", 2);
	for (unsigned int s = 0; s < STREAMS; s++)
		engine.channel[streams[s]].desc = NULL;
	CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED && !checks && !reads);

	/* An HDMI channel restarts itself. */
	setup("stopped HDMI channel", 2);
	engine.channel[7].peripheral_type = IMX_DMATYPE_HDMI;
	bds[7][0].mode.status |= BD_DONE;
	stop(7);
	CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED && !started && !periods[7]);

	/* A cyclic channel that is not an SSI goes to the thread with ssi_direct_irq. */
	setup("two deferred channels ran dry", 2);
	engine.direct_ssi = true;
	engine.channel[3].peripheral_type = engine.channel[7].peripheral_type = 9;
	CHECK(sdma_int_handler(0, &engine) == IRQ_WAKE_THREAD && checks == 1 && !periods[3] && !periods[7]);
	stop(3);
	stop(7);
	checks = 0;
	CHECK(sdma_deferred_handler(0, &engine) == IRQ_HANDLED);
	served(2);
	CHECK(started == (BIT(3) | BIT(7)) && engine.cyclic_restarts == 2);
	printf("SDMA read counts and restarts passed\n");
	return 0;
}
