// SPDX-License-Identifier: GPL-2.0-only
/* Cyclic SDMA model with write-one-to-clear IRQs and a finite completion backlog. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "SDMA case %u, line %d: %s\n", cases, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
typedef uintptr_t dma_addr_t;
typedef int irqreturn_t;
enum dma_status { DMA_IN_PROGRESS, DMA_ERROR };
enum { IMX_DMATYPE_SSI_SP, IMX_DMATYPE_HDMI, OTHER };
enum { SDMA_H_INTR, SDMA_H_STATSTOP, SDMA_H_START };
enum { IMX_DMA_SG_LOOP = 1, IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2, BD_DONE = 1, BD_RROR = 16 };
struct virt_dma_desc { struct stream *tx; };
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
	u32 regs[3];
	u32 late_peers, deferred;
	bool direct_ssi;
	unsigned int cyclic_errors, cyclic_restarts;
};
struct stream {
	struct sdma_desc d;
	struct sdma_buffer_descriptor bd[4];
	unsigned int first, calls;
};
enum scenario {
	LATE, NEXT_LAP, INITIAL, CHANNEL_ZERO, NO_REASSERT, STOPPED, NON_SSI,
	STOP, REPLACE, SINGLE, STALE, STALE_ZERO, DUAL
};
enum { BACKLOG = 64 };
static struct sdma_engine engine;
static struct stream busy, peer;
static struct sdma_desc replacement;
static enum scenario test;
static unsigned int cases, completions, irq_reads, status_reads, acks, before_peer, rmb, wmb;
#define IRQ_BITS engine.regs[SDMA_H_INTR]
#define ACTIVE engine.regs[SDMA_H_STATSTOP]
#define BIT(n) (1UL << (n))
#define unlikely(x) (x)
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, value) (*(volatile __typeof__(x) *)&(x) = (value))
#define fls(x) (32 - __builtin_clz((u32)(x)))
#define __clear_bit(n, p) (*(p) &= ~BIT(n))
#define spin_lock(l) do { CHECK(!*(l)); *(l) = true; } while (0)
#define spin_unlock(l) do { CHECK(*(l)); *(l) = false; } while (0)
#define atomic_inc(p) (++*(p))
#define atomic_or(v, p) CHECK(false) /* sdma-direct.c covers the split */
#define dma_rmb() (++rmb)
#define dma_wmb() (++wmb)
#define dev_dbg_ratelimited(...)
#define dmaengine_desc_get_callback_invoke(t, r) complete(*(t))
#define vchan_cyclic_callback(d) CHECK(false)
#define mxc_sdma_handle_channel_normal(c) CHECK(false)
#define vchan_cookie_complete(d) CHECK(false)
#define sdma_start_desc(c) CHECK(false)

static u32 readl_relaxed(u32 *reg)
{
	CHECK(reg == &IRQ_BITS);
	irq_reads++;
	return *reg;
}

static void writel_relaxed(u32 bits, u32 *reg)
{
	CHECK(reg == &IRQ_BITS && bits == IRQ_BITS);
	acks++;
	IRQ_BITS &= ~bits;
}

static u32 readl(u32 *reg)
{
	CHECK(reg == &ACTIVE);
	status_reads++;
	return *reg;
}

static void writel(u32 bits, u32 *reg)
{
	CHECK(reg == engine.regs + SDMA_H_START && bits == BIT(busy.d.sdmac->channel));
	CHECK(!(ACTIVE & bits));
	ACTIVE |= bits;
}

static void arm(struct stream *s, unsigned int channel, unsigned int n, unsigned int first)
{
	struct sdma_channel *c = &engine.channel[channel];

	*s = (struct stream){ .first = first };
	s->d = (struct sdma_desc){ .vd.tx = s, .num_bd = n, .sdmac = c,
				   .bd = s->bd, .buf_tail = first, .period_len = 128 };
	*c = (struct sdma_channel){ .desc = &s->d, .sdma = &engine, .channel = channel,
				    .flags = IMX_DMA_SG_LOOP, .peripheral_type = IMX_DMATYPE_SSI_SP };
	for (unsigned int i = 0; i < n; i++)
		s->bd[i].mode = (struct sdma_mode_count){ .count = 128, .status = BD_DONE };
	ACTIVE |= BIT(channel);
}

/* Deliver a sequence number as the completed BD's count. */
static void deliver(struct stream *s, unsigned int seq)
{
	unsigned int index = (s->first + seq - 1) % s->d.num_bd;

	CHECK(s->bd[index].mode.status & BD_DONE);
	s->bd[index].mode.count = seq;
	s->bd[index].mode.status = 0;
}

static void complete(struct stream *s)
{
	struct sdma_desc *d = &s->d;
	unsigned int index = (s->first + s->calls) % d->num_bd;

	CHECK(!d->sdmac->vc.lock && rmb == wmb + 1);
	CHECK(d->buf_ptail == index && d->buf_tail == (index + 1) % d->num_bd);
	CHECK(!(s->bd[index].mode.status & BD_DONE));
	s->calls++;
	CHECK(d->chn_real_count == s->calls);
	if (s == &peer && peer.calls == 1)
		before_peer = busy.calls;
	if (s == &peer && test != DUAL) {
		CHECK(peer.calls == 1);
		return;
	}
	if (test == STOP || test == REPLACE) {
		d->sdmac->desc = test == STOP ? NULL : &replacement;
		return;
	}
	if (test == SINGLE)
		return;
	if (s == &busy && test != INITIAL &&
	    s->calls == (test == NEXT_LAP ? d->num_bd + 1 : 1)) {
		if (test != CHANNEL_ZERO)
			for (unsigned int i = 1; i <= (test == DUAL ? peer.d.num_bd : 1); i++)
				deliver(&peer, i);
		IRQ_BITS |= BIT(test == CHANNEL_ZERO ? 0 : peer.d.sdmac->channel);
	}
	/* Once the CPU has published earlier BDs, the engine can lap it. */
	if (s->calls >= d->num_bd && s->calls < completions) {
		deliver(s, s->calls + 1);
		if (test != NO_REASSERT)
			IRQ_BITS |= BIT(d->sdmac->channel);
		if (test == STOPPED)
			ACTIVE &= ~BIT(d->sdmac->channel);
	}
}

#include <sdma-irq.h>

static void interrupt(void)
{
	unsigned int before = acks;

	CHECK(IRQ_BITS && acks < (test == DUAL ? BACKLOG : 5));
	CHECK(sdma_int_handler(0, &engine) == IRQ_HANDLED);
	CHECK(acks == before + 1 && !busy.d.sdmac->vc.lock && !peer.d.sdmac->vc.lock);
	if (test == DUAL) {
		/* Both rings must make progress every IRQ until each drains. */
		unsigned int done = acks * busy.d.num_bd;
		CHECK(busy.calls == (done < BACKLOG ? done : BACKLOG));
		done -= busy.d.num_bd;
		CHECK(peer.calls == (done < BACKLOG ? done : BACKLOG));
	}
}

static void run(enum scenario scenario, unsigned int n, unsigned int first, bool higher)
{
	unsigned int active = higher ? 1 : 31, waiting = higher ? 31 : 1;
	bool stale = scenario == STALE || scenario == STALE_ZERO;
	bool late = scenario == LATE || scenario == NEXT_LAP || stale || scenario == DUAL;
	bool yields = (scenario == INITIAL && !higher) || (late && !BASELINE);
	unsigned int lap_end = scenario == NEXT_LAP ? 2 * n : n;

	cases++;
	engine = (struct sdma_engine){ 0 };
	irq_reads = status_reads = acks = before_peer = rmb = wmb = 0;
	test = scenario;
	/* A stopped channel has one last completion and cannot refill again. */
	completions = test == STOPPED ? n + 1 : BACKLOG;
	if (test == STALE)
		completions--; /* Reserve one completion for the final snapshot. */
	arm(&busy, active, n, first);
	arm(&peer, waiting, test == DUAL ? n : 2, test == DUAL ? first : 1);
	IRQ_BITS = BIT(active);
	deliver(&busy, 1);
	if (test == INITIAL) {
		deliver(&peer, 1);
		IRQ_BITS |= BIT(waiting);
	}
	if (test == NON_SSI)
		busy.d.sdmac->peripheral_type = OTHER;
	if (test != SINGLE && test != STOP && test != REPLACE)
		for (unsigned int i = 2; i <= n; i++)
			deliver(&busy, i);

	interrupt();
	CHECK(engine.late_peers == (PREFER_LATE && late ? BIT(waiting) : 0));
	if (test == STOP || test == REPLACE) {
		CHECK(busy.calls == 1 && rmb == 1 && !wmb && !IRQ_BITS);
		CHECK(!(busy.bd[first].mode.status & BD_DONE) && !status_reads);
		return;
	}
	if (test == SINGLE) {
		CHECK(busy.calls == 1 && !peer.calls && !IRQ_BITS && wmb == 1);
		CHECK(irq_reads == 1 && status_reads == 1);
		return;
	}

	CHECK(busy.calls == (yields ? lap_end : completions));
	CHECK(peer.calls == (test == INITIAL));
	CHECK(IRQ_BITS == ((test == NO_REASSERT ? 0 : BIT(active)) |
			   (test == INITIAL ? 0 : BIT(test == CHANNEL_ZERO ? 0 : waiting))));
	if (test == LATE && !first)
		printf("%u BDs, %s late peer: first IRQ %u busy callbacks, ",
		       n, higher ? "higher" : "lower", busy.calls);
	if (stale) {
		/* The hinted bit vanished. Leave its BD ready to expose a false callback. */
		IRQ_BITS = test == STALE_ZERO ? BIT(0) : BIT(active);
		interrupt();
		CHECK(!peer.calls && !engine.late_peers);
		CHECK(busy.calls == (test == STALE_ZERO ? n : completions));
		if (test == STALE)
			deliver(&busy, ++completions);
		IRQ_BITS = BIT(active) | BIT(waiting);
	}
	interrupt();
	if (test != CHANNEL_ZERO) {
		CHECK(peer.calls == (test == DUAL ? n : 1));
		if (late) {
			unsigned int expected = lap_end;

			if (BASELINE)
				expected = BACKLOG;
			else if (test == STALE)
				expected = higher ? BACKLOG - 1 : BACKLOG;
			else if ((!PREFER_LATE || stale) && !higher)
				expected += n;
			CHECK(before_peer == expected);
			if (test == LATE && !first)
				printf("%u before peer\n", before_peer);
		}
		if (test == INITIAL)
			CHECK(before_peer == (higher ? 0 : n));
	}
	while (IRQ_BITS)
		interrupt();
	CHECK(!engine.late_peers && busy.calls == completions);
	CHECK(peer.calls == (test == DUAL ? BACKLOG : test != CHANNEL_ZERO));
	CHECK(wmb == rmb && rmb == busy.calls + peer.calls);
	CHECK(engine.cyclic_restarts == (test == STOPPED) && (ACTIVE & BIT(active)));
	for (unsigned int i = 0; i < n; i++)
		CHECK((busy.bd[i].mode.status & BD_DONE) && busy.bd[i].mode.count == 128);
	for (unsigned int i = 0; i < peer.d.num_bd; i++)
		CHECK((peer.bd[i].mode.status & BD_DONE) && peer.bd[i].mode.count == 128);
}

int main(void)
{
	for (unsigned int n = 2; n <= 4; n += 2) {
		for (unsigned int first = 0; first < n; first++) {
			for (enum scenario s = LATE; s <= (PREFER_LATE ? DUAL : SINGLE); s++) {
				run(s, n, first, false);
				run(s, n, first, true);
			}
		}
	}
	printf("%u SDMA IRQ cases passed\n", cases);
	return 0;
}
