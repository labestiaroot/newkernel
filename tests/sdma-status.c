// SPDX-License-Identifier: GPL-2.0-only
/* Deterministic DMAengine model. No hardware or timing dependencies. */
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "SDMA line %d: %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
typedef int dma_cookie_t;
enum dma_status { DMA_COMPLETE, DMA_IN_PROGRESS, DMA_PAUSED, DMA_ERROR };
enum { IMX_DMA_SG_LOOP = 1 };
struct dma_tx_state { dma_cookie_t last, used; u32 residue, in_flight_bytes; };
struct dma_chan { dma_cookie_t completed_cookie, cookie; };
struct virt_dma_desc { struct { dma_cookie_t cookie; } tx; };
struct virt_dma_chan { bool lock; struct virt_dma_desc *issued; };
struct sdma_desc {
	struct virt_dma_desc vd;
	u32 num_bd, buf_ptail, period_len, chn_count, chn_real_count;
};
struct sdma_channel {
	struct virt_dma_chan vc;
	struct sdma_desc *desc;
	enum dma_status status;
	unsigned long flags;
};

static struct dma_chan chan;
static struct sdma_channel sdma;
static struct sdma_desc active, next;
static bool handoff;
static int failures;

static void dma_set_tx_state(struct dma_tx_state *state, int last, int used, u32 bytes)
{
	state->last = last;
	state->used = used;
	state->residue = bytes;
}

static void dma_set_in_flight_bytes(struct dma_tx_state *state, u32 bytes)
{
	state->in_flight_bytes = bytes;
}

static enum dma_status dma_cookie_status(struct dma_chan *c, int id, struct dma_tx_state *state)
{
	/* Outstanding cookies occupy (completed, used] on a circular counter. */
	bool after = id > c->completed_cookie, issued = id <= c->cookie;
	bool wrapped = c->cookie < c->completed_cookie;

	if (state) {
		dma_set_tx_state(state, c->completed_cookie, c->cookie, 0);
		dma_set_in_flight_bytes(state, 0);
	}
	return (wrapped ? after || issued : after && issued) ? DMA_IN_PROGRESS : DMA_COMPLETE;
}

static struct virt_dma_desc *vchan_find_desc(struct virt_dma_chan *vc, int id)
{
	CHECK(vc == &sdma.vc && vc->lock);
	return vc->issued && vc->issued->tx.cookie == id ? vc->issued : NULL;
}

static unsigned long acquire(bool *lock)
{
	CHECK(lock == &sdma.vc.lock && !*lock);
	if (handoff) {
		/* Model an IRQ winning the lock after the caller entered status. */
		CHECK(sdma.desc == &active);
		chan.completed_cookie = active.vd.tx.cookie;
		chan.cookie = next.vd.tx.cookie;
		sdma.desc = &next;
		sdma.status = DMA_IN_PROGRESS;
		handoff = false;
	}
	*lock = true;
	return 1;
}

#define likely(x) __builtin_expect(!!(x), 1)
#define spin_lock_irqsave(lock, flags) ((flags) = acquire(lock))
#define spin_unlock_irqrestore(lock, flags) do { CHECK(*(lock) && (flags) == 1); *(lock) = false; } while (0)
#define to_sdma_chan(c) (&sdma)
/* vd and its tx are both the first member of their containing structures. */
#define to_sdma_desc(tx) ((struct sdma_desc *)(tx))
#include <sdma-under-test.h>

static void query(int id, enum dma_status expected, u32 residue)
{
	struct dma_tx_state state = { -1, -1, UINT_MAX, UINT_MAX };
	enum dma_status status = sdma_tx_status(&chan, id, &state);

	CHECK(!sdma.vc.lock && !handoff);
	CHECK(state.last == chan.completed_cookie && state.used == chan.cookie);
	CHECK(state.residue == residue && state.in_flight_bytes == 0);
	if (status != expected) {
		fprintf(stderr, "cookie %d last=%d used=%d: expected status %d, got %d\n",
			id, state.last, state.used, expected, status);
		failures++;
	}
}

static void complete_during_query(int id, int successor)
{
	chan = (struct dma_chan){ id - 1, id };
	active.vd.tx.cookie = id;
	next.vd.tx.cookie = successor;
	sdma.desc = &active;
	sdma.status = DMA_IN_PROGRESS;
	handoff = true;
	query(id, DMA_COMPLETE, 0);
	query(successor, DMA_IN_PROGRESS, next.chn_count);
	query(id, DMA_COMPLETE, 0);
	CHECK(sdma_tx_status(&chan, successor, NULL) == DMA_IN_PROGRESS);
	CHECK(sdma_tx_status(&chan, id, NULL) == DMA_COMPLETE);
	CHECK(!sdma.vc.lock);
}

int main(void)
{
	chan = (struct dma_chan){ 10, 13 };
	active.vd.tx.cookie = 11;
	active.num_bd = 3;
	active.period_len = 128;
	active.buf_ptail = 2;
	active.chn_real_count = 32;
	sdma.desc = &active;
	sdma.status = DMA_IN_PROGRESS;
	sdma.flags = IMX_DMA_SG_LOOP;
	query(11, DMA_IN_PROGRESS, 96);
	active.buf_ptail = active.chn_real_count = 0;
	query(11, DMA_IN_PROGRESS, 384);

	sdma.flags = 0;
	active.chn_count = 800;
	active.chn_real_count = 80;
	next.vd.tx.cookie = 12;
	next.chn_count = 640;
	sdma.vc.issued = &next.vd;
	query(11, DMA_IN_PROGRESS, 720);
	query(12, DMA_IN_PROGRESS, 640);
	query(13, DMA_IN_PROGRESS, 0);
	sdma.desc = NULL;
	query(12, DMA_IN_PROGRESS, 640);
	query(13, DMA_IN_PROGRESS, 0);
	sdma.desc = &active;
	sdma.status = DMA_PAUSED;
	query(11, DMA_PAUSED, 720);
	sdma.status = DMA_ERROR;
	query(11, DMA_ERROR, 720);
	query(10, DMA_COMPLETE, 0);
	CHECK(sdma_tx_status(&chan, 11, NULL) == DMA_IN_PROGRESS);
	CHECK(sdma_tx_status(&chan, 10, NULL) == DMA_COMPLETE);

	sdma.vc.issued = NULL;
	complete_during_query(11, 12);
	complete_during_query(INT_MAX, 1);
	if (failures)
		return 1;
	puts("SDMA status and completion handoffs passed");
	return 0;
}
