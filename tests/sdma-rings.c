// SPDX-License-Identifier: GPL-2.0-only
/* Host-only virt-dma boundary. Inject early wakeups and probe reuse at IRQ synchronization. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "SDMA line %d: %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
typedef uintptr_t dma_addr_t;
typedef int64_t ktime_t;
enum hrtimer_mode { HRTIMER_MODE_ABS, HRTIMER_MODE_ABS_PINNED };
enum dma_transfer_direction { DMA_MEM_TO_MEM, DMA_MEM_TO_DEV };
enum dma_slave_buswidth { WIDTH };
enum sdma_peripheral_type { IMX_DMATYPE_MEMORY, IMX_DMATYPE_SSI_SP };
enum dma_status { DMA_IN_PROGRESS };
enum { IMX_DMA_SG_LOOP = 1, DMA_PRIO_LOW, DMA_PRIO_MEDIUM, DMA_PRIO_HIGH };
struct sdma_peripheral_config {
	unsigned int n_fifos_src, n_fifos_dst, stride_fifos_src, stride_fifos_dst, words_per_fifo;
	bool sw_done;
};
struct dma_slave_config { void *peripheral_config; size_t peripheral_size; };
struct sdma_driver_data { unsigned int num_events; };
struct imx_dma_data { int priority, peripheral_type, dma_request, dma_request2; };
struct dma_chan { struct imx_dma_data *private; };
struct work_struct { bool pending; };
struct workqueue_struct { int unused; };
struct sdma_engine {
	void *dev;
	struct sdma_driver_data *drvdata;
	int clk_ipg, clk_ahb, irq;
	bool fw_loaded;
	struct workqueue_struct *terminate_wq, *ssi_terminate_wq;
	unsigned char *regs;
	unsigned long deferred;
};
struct list_head { struct sdma_desc *item[2]; unsigned int n; };
struct virt_dma_desc {
	struct list_head node;
	struct { bool reuse; int cookie; void *callback; } tx;
};
struct virt_dma_chan {
	struct dma_chan chan;
	bool lock, cyclic;
	struct list_head desc_allocated, desc_issued, desc_submitted, desc_completed, desc_terminated;
};
#define BIT(n) (1UL << (n))
#define atomic_andnot(v, p) (*(p) &= ~(v))
/* As in the kernel, a parameter keeps the address of its variable. */
#define module_param(name, type, mode) \
	static void *param_##name __attribute__((unused)) = &name
#define MODULE_PARM_DESC(name, desc)
#include <ring-types.h>

static struct workqueue_struct normal, ssi_queue;
static struct sdma_driver_data driver_data = { .num_events = 2 };
static unsigned char regs[SDMA_CHNPRI_0 + 2 * sizeof(u32)];
static struct sdma_engine engine = {
	.drvdata = &driver_data,
	.clk_ipg = 1, .clk_ahb = 2, .irq = 3, .regs = regs,
	.terminate_wq = &normal, .ssi_terminate_wq = &ssi_queue,
};
static struct sdma_channel ch = { .sdma = &engine, .channel = 1 };
static struct dma_chan *chan = &ch.vc.chan;
static bool board = true, enabled, draining;
static bool posted;
static unsigned int allocated, freed, irqs, clocks;
static unsigned int attempts, live, events;
enum fault { NORMAL, FAIL_DESC, FAIL_BD, RACE_SLOT, RACE_ACTIVE, RACE_DRAIN };
static enum fault injection;
static struct sdma_desc peer;
static ktime_t now = 1;

#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define spin_lock_irqsave(l, f) do { CHECK(!*(l)); *(l) = true; (f) = 1; } while (0)
#define spin_unlock_irqrestore(l, f) do { CHECK(*(l) && (f)); *(l) = false; } while (0)
#define lockdep_assert_held(l) CHECK(*(l))
#define dmaengine_desc_test_reuse(t) ((t)->reuse)
#define is_sdma_channel_enabled(s, n) (enabled)
#define sdma_disable_channel(c) CHECK((c) == chan && ch.vc.lock)
#define vchan_synchronize(v) CHECK(!(v)->lock)
#define LIST_HEAD(name) struct list_head name = { 0 }
#define list_empty(h) (!(h)->n)
#define list_splice_tail_init(src, dst) do { *(dst) = *(src); (src)->n = 0; } while (0)
#define system_unbound_wq (&normal)
#define queue_work(q, w) do { \
	CHECK((q) == &normal || ((q) == &ssi_queue && ch.peripheral_type == IMX_DMATYPE_SSI_SP)); \
	CHECK((w) == &ch.terminate_worker); \
	(w)->pending = true; \
} while (0)
#define dev_dbg(...)
#define dev_err(dev, ...) ((void)(dev))
#define dev_warn_once(...)
#define sdma_get_pc(s, p) 0
#define of_machine_is_compatible(id) (board && !strcmp(id, "pioneer,toraiz-sp16"))
#define sdma_event_disable(c, id) ((void)(id))
#define sdma_event_enable(c, id) do { CHECK((c) == &ch && (id) < engine.drvdata->num_events); events++; } while (0)
#define clk_enable(clk) (clocks++, 0)
#define clk_disable(clk) do { (void)(clk); CHECK(freed == allocated && clocks && !posted); clocks--; } while (0)
/* The balanced release path flushes a priority clear while both clocks run. */
#define writel(value, reg) do { \
	CHECK(!posted && !(value) && clocks == 2 && freed == allocated); \
	CHECK((reg) == regs + SDMA_CHNPRI_0 + sizeof(u32)); \
	posted = true; \
} while (0)
#define readl(reg) do { \
	CHECK(posted && clocks == 2 && (reg) == regs + SDMA_CHNPRI_0 + sizeof(u32)); \
	posted = false; \
} while (0)
#define kzalloc(size, flags) alloc_desc(size)
#define kfree(p) do { CHECK(!ch.vc.lock && live); live--; free(p); } while (0)
#define sdma_free_bd(d) do { CHECK(!ch.vc.lock && (d)->bd); free((d)->bd); freed++; } while (0)
#define sdma_config_ownership(...) ((void)0)
#define sdma_load_context(s) 0
#define NSEC_PER_USEC 1000
#define ktime_get() now
#define ktime_add_us(t, us) ((t) + (us))
#define ktime_before(t, end) ((t) < (end))
#define __set_current_state(state)
#define usleep_range(min, max) (now += (min))

static int sdma_set_channel_priority(struct sdma_channel *c, int priority)
{
	CHECK(c == &ch && priority >= 0);
	return 0;
}

static void *alloc_desc(size_t size)
{
	CHECK(!ch.vc.lock && clocks == 2 && size == sizeof(struct sdma_desc));
	attempts++;
	if (injection == FAIL_DESC)
		return NULL;
	live++;
	return calloc(1, size);
}

static int sdma_alloc_bd(struct sdma_desc *d)
{
	CHECK(!ch.vc.lock && d->sdmac == &ch);
	if (injection == FAIL_BD)
		return -ENOMEM;
	d->bd = calloc(d->num_bd, sizeof(*d->bd));
	CHECK(d->bd);
	/* Include the allocation length so a wrong-sized take fails before access. */
	d->bd_phys = (++allocated << 8) | d->num_bd;
	/* Change ownership between the two critical sections of reservation. */
	if (injection == RACE_SLOT)
		ch.ssi_ring = &peer;
	if (injection == RACE_ACTIVE)
		ch.desc = &peer;
	if (injection == RACE_DRAIN)
		ch.ring_stopped = now;
	return 0;
}

static void list_add_tail(struct list_head *node, struct list_head *list)
{
	CHECK(ch.vc.lock && list->n < 2);
	list->item[list->n++] = container_of(node, struct sdma_desc, vd.node);
}

static void vchan_terminate_vdesc(struct virt_dma_desc *vd)
{
	list_add_tail(&vd->node, &ch.vc.desc_terminated);
}

#define vchan_get_all_descriptors(v, list) list_splice_tail_init(&(v)->desc_terminated, list)

static void vchan_dma_desc_free_list(struct virt_dma_chan *vc, struct list_head *list)
{
	CHECK(!vc->lock && clocks == 2 && irqs);
	for (unsigned int i = 0; i < list->n; i++) {
		struct sdma_desc *d = list->item[i];

		CHECK(d->sdmac == &ch && d->bd && d->bd_phys);
		sdma_free_bd(d);
		kfree(d);
	}
}

static void flush_work(struct work_struct *w);
static void synchronize_irq(int irq);
static int schedule_hrtimeout_range(ktime_t *end, int slack, enum hrtimer_mode mode);
#include <ring-functions.h>

static void flush_work(struct work_struct *w)
{
	CHECK(!ch.vc.lock);
	if (w->pending) {
		w->pending = false;
		sdma_channel_terminate_work(w);
	}
}

static void no_take(void)
{
	CHECK(!sdma_take_ring(&ch, 2) && !sdma_take_ring(&ch, 4));
}

static int schedule_hrtimeout_range(ktime_t *end, int slack, enum hrtimer_mode mode)
{
	CHECK(!ch.vc.lock && slack == 0);
	CHECK(mode == (draining && ssi_local_timer ? HRTIMER_MODE_ABS_PINNED : HRTIMER_MODE_ABS));
	CHECK(*end == ch.ssi_stopped + 1000 && now < *end);
	if (draining)
		no_take();
	/* Force an early wakeup one microsecond before the deadline. */
	now = now + 1 < *end ? *end - 1 : *end;
	return now < *end ? -1 : 0;
}

static void synchronize_irq(int irq)
{
	CHECK(!ch.vc.lock && irq == engine.irq && now >= ch.ssi_stopped + 1000);
	if (draining)
		no_take();
	irqs++;
}

static void open_channel(bool on_board, bool ssi)
{
	static struct imx_dma_data data;

	board = on_board;
	data.peripheral_type = ssi ? IMX_DMATYPE_SSI_SP : IMX_DMATYPE_MEMORY;
	chan->private = &data;
	CHECK(!sdma_alloc_chan_resources(chan) && clocks == 2);
	CHECK(ch.cache_ssi == (on_board && ssi && ssi_ring_cache));
}

static void release(void)
{
	sdma_free_chan_resources(chan);
	CHECK(!ch.desc && !ch.ssi_ring && !ch.ssi_ring_four && !ch.ring_stopped);
	CHECK(!ch.terminate_worker.pending && list_empty(&ch.terminated));
	CHECK(!clocks && !live && allocated == freed);
}

static struct sdma_desc *start(u32 bds, bool cyclic)
{
	struct sdma_desc *d = sdma_transfer_init(&ch, DMA_MEM_TO_DEV, bds, cyclic);

	CHECK(d && d->sdmac == &ch && d->num_bd == bds && d->bd && d->bd_phys);
	CHECK((d->bd_phys & 0xff) == bds);
	CHECK(!d->vd.tx.cookie && !d->vd.tx.callback && !d->period_len);
	CHECK(!d->buf_tail && !d->buf_ptail && !d->chn_count && !d->chn_real_count);
	for (size_t i = 0; i < bds * sizeof(*d->bd); i++)
		CHECK(!((unsigned char *)d->bd)[i]);

	/* Mark every BD and transient field before handing ownership to DMA. */
	memset(d->bd, 0x5a, bds * sizeof(*d->bd));
	d->vd.tx.cookie = 7;
	d->vd.tx.callback = &ch;
	d->period_len = d->chn_count = d->chn_real_count = 64;
	d->buf_tail = d->buf_ptail = 1;
	ch.desc = d;
	ch.flags = cyclic ? IMX_DMA_SG_LOOP : 0;
	return d;
}

static void stop(bool retain)
{
	unsigned int before = irqs;
	ktime_t stopped = now;

	engine.deferred = ~0UL;
	CHECK(!sdma_terminate_all(chan) && !ch.desc && !ch.vc.lock);
	/* The IRQ thread must not complete what replaces this descriptor. */
	CHECK(engine.deferred == ~BIT(ch.channel));
	CHECK(ch.terminate_worker.pending == !retain);
	CHECK(ch.ring_stopped == (retain ? stopped : 0));
	if (retain)
		no_take();
	draining = retain;
	sdma_channel_synchronize(chan);
	draining = false;
	CHECK(irqs == before + 1 && now >= stopped + 1000);
	CHECK(!ch.ring_stopped && !ch.vc.lock);
}

static void eligibility(u32 bds)
{
	struct sdma_desc d = { .num_bd = bds };
	struct sdma_desc **slot = bds == 2 ? &ch.ssi_ring : &ch.ssi_ring_four;
	struct virt_dma_chan *vc = &ch.vc;
	struct list_head *queues[] = {
		&ch.terminated, &vc->desc_allocated, &vc->desc_issued,
		&vc->desc_submitted, &vc->desc_completed, &vc->desc_terminated,
	};

	ch.desc = &d;
	vc->lock = true;
	ch.ssi_stopped = now;
	CHECK(sdma_can_cache_ring(&ch));
	*slot = &d;
	CHECK(!sdma_can_cache_ring(&ch));
	*slot = NULL;
	for (size_t i = 0; i < sizeof(queues) / sizeof(*queues); i++) {
		queues[i]->n = 1;
		CHECK(!sdma_can_cache_ring(&ch));
		queues[i]->n = 0;
	}
	d.vd.tx.reuse = true;
	CHECK(!sdma_can_cache_ring(&ch));
	d.vd.tx.reuse = false;
	vc->cyclic = true;
	CHECK(!sdma_can_cache_ring(&ch));
	vc->cyclic = false;
	ch.ring_stopped = now;
	CHECK(!sdma_can_cache_ring(&ch));
	ch.ring_stopped = 0;
	ch.ssi_stopped = 0;
	CHECK(!sdma_can_cache_ring(&ch));
	vc->lock = false;
	ch.desc = NULL;
}

static void check_clear(u32 bds)
{
	struct sdma_desc *d = start(bds, true);
	struct sdma_buffer_descriptor *bd = d->bd;
	dma_addr_t phys = d->bd_phys;

	stop(true);
	CHECK(sdma_take_ring(&ch, bds) == d);
	CHECK(d->bd == bd && d->bd_phys == phys);
	CHECK(!d->num_bd && !d->sdmac && !d->vd.tx.cookie && !d->vd.tx.callback);
	CHECK(!d->buf_tail && !d->buf_ptail && !d->period_len);
	CHECK(!d->chn_count && !d->chn_real_count);
	for (size_t i = 0; i < bds * sizeof(*bd); i++)
		CHECK(!((unsigned char *)bd)[i]);
	no_take();
	sdma_free_bd(d);
	kfree(d);
}

static void alternate(void)
{
	unsigned int before = allocated;
	struct sdma_desc *two = start(2, true);
	struct sdma_buffer_descriptor *bd2 = two->bd;
	dma_addr_t addr2 = two->bd_phys;

	stop(true);
	CHECK(ch.ssi_ring == two && !ch.ssi_ring_four);
	struct sdma_desc *four = start(4, true);
	struct sdma_buffer_descriptor *bd4 = four->bd;
	dma_addr_t addr4 = four->bd_phys;

	CHECK(two != four && addr2 != addr4 && bd2 != bd4);
	stop(true);
	CHECK(ch.ssi_ring == two && ch.ssi_ring_four == four);
	CHECK(!sdma_take_ring(&ch, 3));
	CHECK(start(2, true) == two && two->bd == bd2 && two->bd_phys == addr2);
	stop(true);
	CHECK(start(4, true) == four && four->bd == bd4 && four->bd_phys == addr4);
	CHECK(allocated == before + 2);
	stop(true);
	/* An unrelated noncyclic transfer must leave both slots alone. */
	start(4, false);
	stop(false);
	CHECK(ch.ssi_ring == two && ch.ssi_ring_four == four);
	release();
}

static void configuration(void)
{
	struct dma_slave_config config = { 0 };

#if !BASELINE
	CHECK(!ssi_ring_prealloc);
#endif
	for (unsigned int mask = 0; mask < (BASELINE ? 16u : 32u); mask++) {
		unsigned int before = attempts;
		bool on_board = mask & 1, ssi = mask & 2, cache = mask & 4;
		bool four = mask & 8, prealloc = mask & 16;
		bool reserve = on_board && ssi && cache && prealloc;
		unsigned int count = reserve ? 1 + four : 0;

		ssi_ring_cache = cache;
		ssi_four_period_cache = four;
#if !BASELINE
		ssi_ring_prealloc = prealloc;
#endif
		open_channel(on_board, ssi);
		events = 0;
		ch.event_id0 = driver_data.num_events;
		CHECK(sdma_config(chan, &config) == -EINVAL && !events && attempts == before);
		ch.event_id0 = 0;
		ch.event_id1 = driver_data.num_events;
		CHECK(sdma_config(chan, &config) == -EINVAL && attempts == before);
		events = 0;
		ch.event_id1 = 1;
		CHECK(!sdma_config(chan, &config) && events == 2);
		CHECK(!!ch.ssi_ring == reserve && !!ch.ssi_ring_four == (reserve && four));
		CHECK(!sdma_config(chan, &config) && events == 4);
		CHECK(attempts == before + count && !ch.desc && !ch.ring_stopped);
		release(); /* No START. Both unused allocations must be released. */
	}
}

#if !BASELINE
static void reserve_checks(void)
{
	struct dma_slave_config config = { 0 };
	unsigned int before;

	ssi_ring_cache = ssi_ring_prealloc = true;
	ssi_four_period_cache = false;
	for (enum fault failure = FAIL_DESC; failure <= FAIL_BD; failure++) {
		open_channel(true, true);
		before = attempts;
		injection = failure;
		CHECK(!sdma_config(chan, &config) && attempts == before + 1);
		CHECK(!ch.ssi_ring && !ch.ssi_ring_four && !live);
		/* The ordinary START allocation must still recover. */
		injection = NORMAL;
		struct sdma_desc *d = start(2, true);
		stop(true);
		CHECK(start(2, true) == d && attempts == before + 2);
		stop(true);
		release();
	}

	open_channel(true, true);
	for (enum fault race = RACE_SLOT; race <= RACE_DRAIN; race++) {
		injection = race;
		before = attempts;
		sdma_reserve_ssi_ring(&ch, 2);
		CHECK(!ch.vc.lock && !live && allocated == freed && attempts == before + 1);
		CHECK(ch.ssi_ring == (injection == RACE_SLOT ? &peer : NULL));
		CHECK(ch.desc == (injection == RACE_ACTIVE ? &peer : NULL));
		CHECK(ch.ring_stopped == (injection == RACE_DRAIN ? now : 0));
		/* The same state observed before allocation should skip the request. */
		sdma_reserve_ssi_ring(&ch, 2);
		CHECK(attempts == before + 1);
		ch.desc = ch.ssi_ring = NULL;
		ch.ring_stopped = 0;
	}
	injection = NORMAL;
	before = attempts;
	sdma_reserve_ssi_ring(&ch, 3);
	CHECK(attempts == before);
	CHECK(!sdma_config(chan, &config) && ch.ssi_ring && !ch.ssi_ring_four);
	struct sdma_desc *two = ch.ssi_ring;
	start(3, true);
	stop(false);
	CHECK(ch.ssi_ring == two && attempts == before + 2);
	CHECK(start(2, true) == two && attempts == before + 2);
	stop(true);
	release();

	ssi_four_period_cache = true;
	open_channel(true, true);
	before = attempts;
	CHECK(!sdma_config(chan, &config));
	two = ch.ssi_ring;
	struct sdma_desc *four = ch.ssi_ring_four;
	CHECK(two && four && two != four);
	CHECK(start(4, true) == four);
	stop(true);
	CHECK(start(2, true) == two);
	stop(true);
	CHECK(start(4, true) == four && attempts == before + 2);
	stop(true);
	release();
}
#endif

int main(void)
{
	CHECK(!ssi_ring_cache && !ssi_four_period_cache);
	for (int mask = 0; mask < 4; mask++) {
		ssi_ring_cache = mask & 1;
		ssi_four_period_cache = mask & 2;
		open_channel(true, true);
		for (u32 n = 1; n <= 5; n++) {
			start(n, true);
			stop(ssi_ring_cache && (n == 2 || (n == 4 && ssi_four_period_cache)));
		}
		release();
	}

	open_channel(false, true);
	start(4, true);
	stop(false);
	release();
	open_channel(true, false);
	start(4, true);
	stop(false);
	release();
	open_channel(true, true);
	eligibility(2);
	eligibility(4);
	check_clear(2);
	check_clear(4);
	enabled = true;
	start(4, true);
	stop(false);
	enabled = false;
	start(4, true);
	/* Freeing an active cacheable ring also performs a synchronous drain. */
	draining = true;
	release();
	draining = false;
	for (int pinned = 0; pinned <= 1; pinned++) {
		ssi_local_timer = pinned;
		open_channel(true, true);
		alternate();
	}
	ssi_local_timer = false;
	configuration();
#if !BASELINE
	reserve_checks();
#endif
	printf("SDMA ring checks passed, %u allocations, %u releases, %u IRQ barriers\n",
	       allocated, freed, irqs);
	return 0;
}
