// SPDX-License-Identifier: GPL-2.0-only
/* Host model of clocks, posted writes, termination and device teardown. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sdma-limits.h>

#ifndef FOUR_PERIOD
#define FOUR_PERIOD 0
#endif

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "release line %d: %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
#define BIT(n) (1UL << (n))
#define __clear_bit(n, ptr) (*(ptr) &= ~BIT(n))
enum { DMA_PRIO_HIGH, DMA_PRIO_MEDIUM, DMA_PRIO_LOW };
enum { IMX_DMATYPE_MEMORY, IMX_DMATYPE_SSI_SP };
struct imx_dma_data { int priority, peripheral_type, dma_request, dma_request2; };
struct clk { int refs; bool fail, prepared; };
struct dma_chan { struct sdma_channel *owner; void *private; };
struct ring { struct { int node; } vd; };
struct workqueue_struct { int unused; };
struct sdma_channel {
	struct sdma_engine *sdma;
	int channel, peripheral_type, event_id0, event_id1;
	bool cache_ssi, resources_allocated;
	struct ring *ssi_ring, *ssi_ring_four;
	int terminated, terminate_worker;
	struct { struct dma_chan chan; bool lock, task; } vc;
};
struct sdma_engine {
	struct sdma_channel channel[MAX_DMA_CHANNELS];
	void *regs;
	bool routing_lock;
	struct clk *clk_ipg, *clk_ahb;
	struct workqueue_struct *terminate_wq, *ssi_terminate_wq;
	int irq, dma_device, script_addrs;
};
struct platform_device {
	struct { void *of_node; } dev;
	struct sdma_engine *data;
};

enum { PRI = SDMA_CHNPRI_0 / 4, EVENT_A = 10, EVENT_B = 24, PEER = 6 };
static u32 bank[PRI + MAX_DMA_CHANNELS];
static struct clk ipg, ahb;
static struct sdma_engine engine;
static struct ring ring, four;
static struct workqueue_struct normal, ssi_queue;
static unsigned pending;
static bool ssi_ring_cache;
static int releases, stale, invalid, readbacks, drains;
static struct sdma_channel *closing;
static enum { IDLE, STOPPED, SYNCED, LINKED, QUEUED, DRAINED, POSTED, FLUSHED } phase;
static int events_left;
static bool removing, controller, irq, registered, scripts;

#define dev_dbg(...) ((void)0)
#define of_machine_is_compatible(name) (!strcmp(name, "pioneer,toraiz-sp16"))
#define sdma_get_pc(sdmac, type) 0
#define to_sdma_chan(chan) ((chan)->owner)
#define spin_lock_irqsave(lock, flags) do { CHECK(!*(lock)); *(lock) = true; (flags) = 1; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { CHECK(*(lock) && (flags)); *(lock) = false; } while (0)
#define chnenbl_ofs(sdma, event) (4 * (event))

static int clk_enable(struct clk *clk)
{
	CHECK(clk->prepared);
	if (clk->fail)
		return -EIO;
	clk->refs++;
	return 0;
}

static void clk_disable(struct clk *clk)
{
	if (closing) {
		CHECK(!events_left && !closing->event_id0 && !closing->event_id1);
		CHECK(BASELINE ? phase == DRAINED : phase == FLUSHED);
		if (clk == &ahb) {
			if (closing->channel && bank[PRI + closing->channel])
				stale++;
			closing = NULL;
			phase = IDLE;
		}
	}
	/* Signed call balance counts excess disables during the old remove path. */
	CHECK((BASELINE && removing) || (clk->refs > 0 && clk->prepared));
	clk->refs--;
}

static void clk_unprepare(struct clk *clk)
{
	CHECK(clk->prepared && (BASELINE || !clk->refs));
	clk->prepared = false;
}

static int sdma_terminate_all(struct dma_chan *chan)
{
	CHECK(!closing && phase == IDLE);
	closing = chan->owner;
	if (!closing->channel || !bank[PRI + closing->channel]) {
		CHECK(BASELINE && removing);
		invalid++;
	} else {
		releases++;
	}
	events_left = 1 + !!closing->event_id1;
	phase = STOPPED;
	return 0;
}

static void sdma_channel_synchronize(struct dma_chan *chan)
{
	CHECK(closing == chan->owner && phase == STOPPED);
	pending = (closing->ssi_ring ? 1u : 0u) | (closing->ssi_ring_four ? 2u : 0u);
	phase = pending ? SYNCED : DRAINED;
}

static void list_add_tail(int *node, int *list)
{
	unsigned slot = node == &ring.vd.node ? 1u : node == &four.vd.node ? 2u : 0u;

	CHECK(phase == SYNCED && closing->vc.lock && (pending & slot));
	CHECK(list == &closing->terminated);
	pending &= ~slot;
	if (!pending)
		phase = LINKED;
}

#define system_unbound_wq (&normal)
#define queue_work(wq, work) do { \
	CHECK((wq) == &normal || (wq) == &ssi_queue); \
	CHECK(phase == LINKED && (work) == &closing->terminate_worker); \
	CHECK(!closing->ssi_ring && !closing->ssi_ring_four && !closing->vc.lock); \
	phase = QUEUED; \
} while (0)
#define flush_work(work) do { \
	CHECK(phase == QUEUED && (work) == &closing->terminate_worker); \
	phase = DRAINED; \
	drains++; \
} while (0)

static bool powered(void)
{
	return ipg.prepared && ahb.prepared && ipg.refs > 0 && ahb.refs > 0;
}

static void writel_relaxed(u32 value, u32 *reg)
{
	CHECK(powered() && !closing && value >= 1 && value <= 7);
	CHECK(reg >= bank + PRI && reg < bank + PRI + MAX_DMA_CHANNELS);
	*reg = value;
}

static u32 readl_relaxed(u32 *reg)
{
	CHECK(phase == DRAINED && engine.routing_lock && reg >= bank && reg < bank + PRI);
	CHECK(powered() || (BASELINE && removing));
	return *reg;
}

static void writel(u32 value, u32 *reg)
{
	CHECK(phase == DRAINED && closing);
	if (engine.routing_lock) {
		CHECK(events_left > 0 && reg >= bank && reg < bank + PRI);
		CHECK(value == (*reg & ~BIT(closing->channel)));
		*reg = value;
		events_left--;
	} else {
		CHECK(powered() && !events_left && !value);
		CHECK(reg == bank + PRI + closing->channel && *reg);
		/* Hold the priority clear until a read drains the posted write. */
		phase = POSTED;
	}
}

#define readl(reg) do { \
	CHECK(powered() && phase == POSTED && (reg) == bank + PRI + closing->channel); \
	bank[PRI + closing->channel] = 0; \
	phase = FLUSHED; \
	readbacks++; \
} while (0)

#define platform_get_drvdata(pdev) ((pdev)->data)
#define platform_set_drvdata(pdev, ptr) ((pdev)->data = (ptr))
#define of_dma_controller_free(node) do { CHECK(controller && (node)); controller = false; } while (0)
#define devm_free_irq(dev, number, data) do { \
	CHECK(irq && (data) == &engine && (BASELINE || !controller)); \
	irq = false; \
} while (0)
#define dma_async_device_unregister(dev) do { CHECK(registered); registered = false; } while (0)
#define kfree(ptr) do { CHECK(scripts); scripts = false; } while (0)
#define tasklet_kill(task) do { CHECK(!*(task)); *(task) = true; } while (0)

#include <release.h>

static void setup(void)
{
	memset(bank, 0, sizeof(bank));
	ipg = ahb = (struct clk){ .prepared = true };
	engine = (struct sdma_engine){ .regs = bank, .clk_ipg = &ipg, .clk_ahb = &ahb,
		.terminate_wq = &normal, .ssi_terminate_wq = &ssi_queue };
	for (int i = 0; i < MAX_DMA_CHANNELS; i++) {
		struct sdma_channel *c = &engine.channel[i];

		c->sdma = &engine;
		c->channel = i;
		c->vc.chan.owner = c;
	}
	bank[PRI] = 7;
}

static void allocate(int id, int level, bool dual, bool cache)
{
	struct sdma_channel *c = &engine.channel[id];
	struct imx_dma_data data = {
		.priority = level, .peripheral_type = IMX_DMATYPE_SSI_SP,
		.dma_request = EVENT_A, .dma_request2 = dual ? EVENT_B : 0,
	};

	ssi_ring_cache = cache;
	c->vc.chan.private = &data;
	CHECK(!sdma_alloc_chan_resources(&c->vc.chan));
	c->vc.chan.private = NULL;
	CHECK(c->cache_ssi == cache && c->event_id0 == EVENT_A && c->event_id1 == data.dma_request2);
	CHECK(bank[PRI + id] == (u32)(level == DMA_PRIO_HIGH ? 3 : level == DMA_PRIO_MEDIUM ? 2 : 1));
	/* Alternate four-period-only and dual-slot release in the extended model. */
	if (cache && (!FOUR_PERIOD || dual))
		c->ssi_ring = &ring;
	if (cache && FOUR_PERIOD)
		c->ssi_ring_four = &four;
	bank[EVENT_A] |= BIT(id);
	if (dual)
		bank[EVENT_B] |= BIT(id);
}

static void lifecycle(void)
{
	struct sdma_channel *c = &engine.channel[31];
	struct dma_chan *chan = &c->vc.chan;

	setup();
	if (!BASELINE)
		sdma_free_chan_resources(chan);
	for (int i = 0; i < 2; i++) {
		struct clk *bad = i ? &ahb : &ipg;

		bad->fail = true;
		CHECK(sdma_alloc_chan_resources(chan) == -EIO);
		if (!BASELINE)
			sdma_free_chan_resources(chan);
		CHECK(!ipg.refs && !ahb.refs && !bank[PRI + 31]);
		bad->fail = false;
	}
	allocate(PEER, DMA_PRIO_MEDIUM, true, false);
	for (int i = 1; i <= 7; i++) {
		int before = drains;

		allocate(31, i % 3, i & 1, i & 2);
		CHECK(ipg.refs == 2 && ahb.refs == 2);
		CHECK(!sdma_set_channel_priority(c, i));
		CHECK(sdma_set_channel_priority(c, 0) == -EINVAL);
		CHECK(sdma_set_channel_priority(c, 8) == -EINVAL);
		CHECK(bank[PRI + 31] == (u32)i);
		sdma_free_chan_resources(chan);
		if (!BASELINE)
			sdma_free_chan_resources(chan);
		CHECK(bank[PRI + 31] == (u32)(BASELINE ? i : 0));
		CHECK(drains == before + !!(i & 2) && !c->ssi_ring && !c->ssi_ring_four);
		CHECK(bank[PRI + PEER] == 2 && bank[PRI] == 7);
		CHECK(bank[EVENT_A] == BIT(PEER) && bank[EVENT_B] == BIT(PEER));
		CHECK(ipg.refs == 1 && ahb.refs == 1);
	}
	sdma_free_chan_resources(&engine.channel[PEER].vc.chan);
	CHECK(!ipg.refs && !ahb.refs && !bank[EVENT_A] && !bank[EVENT_B]);
}

static void teardown(bool dt)
{
	struct platform_device dev = { .dev.of_node = dt ? &engine : NULL, .data = &engine };

	setup();
	controller = dt;
	irq = registered = scripts = removing = true;
	allocate(1, DMA_PRIO_HIGH, true, true);
	allocate(PEER, DMA_PRIO_MEDIUM, false, false);
	sdma_remove(&dev);
	CHECK(!dev.data && !irq && !registered && !scripts && controller == (BASELINE && dt));
	CHECK(!ipg.prepared && !ahb.prepared && !closing);
	CHECK(ipg.refs == (BASELINE ? 2 - MAX_DMA_CHANNELS : 0) && ipg.refs == ahb.refs);
	CHECK(bank[PRI] == 7 && bank[PRI + 1] == (BASELINE ? 3 : 0));
	CHECK(bank[PRI + PEER] == (BASELINE ? 2 : 0));
	CHECK(!bank[EVENT_A] && !bank[EVENT_B]);
	for (int i = 0; i < MAX_DMA_CHANNELS; i++)
		CHECK(engine.channel[i].vc.task == (BASELINE || i > 0));
	removing = false;
}

int main(void)
{
	lifecycle();
	teardown(true);
	teardown(false);
	CHECK(releases == 12 && drains == 6);
	CHECK(invalid == (BASELINE ? 60 : 0));
	CHECK(stale == (BASELINE ? releases : 0));
	CHECK(readbacks == (BASELINE ? 0 : releases));
	printf("SDMA release: releases=%d stale=%d readbacks=%d unused_frees=%d cached=%d\n",
	       releases, stale, readbacks, invalid, drains);
	return 0;
}
