// SPDX-License-Identifier: GPL-2.0-only
/* Model for tests/etnaviv-power.py: one GPU core, its clocks and its users. */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef unsigned long long u64;	/* as in the kernel, on every machine */
typedef int32_t s32;
typedef u64 ktime_t;
typedef int irqreturn_t;
typedef int spinlock_t;
typedef int wait_queue_head_t;
typedef struct { int counter; } atomic_t;

static const char *test_case;
static unsigned int seed_now;
#define FAIL(...) do { fprintf(stderr, "%s, schedule %u: ", test_case, seed_now); fprintf(stderr, __VA_ARGS__); \
	fputc('\n', stderr); exit(1); } while (0)
#define CHECK(x) do { if (!(x)) FAIL("line %d: %s", __LINE__, #x); } while (0)

/* The threads of the model */
enum { WORKER, KILLER, IRQ, SYNC, PM, THERMAL, DEBUG, TIMEOUT, GPU, THREADS };
struct mutex { int owner; };	/* thread + 1 */
struct completion { int done; };
struct clk { bool on, prepared; };
struct device { int usage; };
struct list_head { int x; };
struct drm_gpu_scheduler { atomic_t credit_count; int job_list_lock; struct list_head pending_list; };
struct etnaviv_cmdbuf { u32 size, user_size; };
struct xarray { int x; };
struct work_struct { int x; };
struct drm_sched_job { int cleaned; struct drm_gpu_scheduler *sched; struct list_head list; };
enum drm_gpu_sched_stat { DRM_GPU_SCHED_STAT_NOMINAL };
struct seq_file { bool stuck; };
struct dma_fence { u64 seqno; struct etnaviv_gem_submit *submit; bool done; };
struct workqueue_struct;
struct thermal_cooling_device { void *devdata; };
struct drm_device;
struct etnaviv_iommu_context { int cmdbuf_mapping; };
struct etnaviv_gem_submit;
struct etnaviv_gpu;

#define __iomem
#define BIT(n) (1u << (n))
#define likely(x) (x)
#define DECLARE_BITMAP(name, bits) unsigned long name[1]
#define READ_ONCE(x) (x)
#define ffs __builtin_ffs
#define GFP_KERNEL 0
#define IRQ_NONE 0
#define IRQ_HANDLED 1
#define NSEC_PER_MSEC 1000000
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define clamp(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define module_param_named(...)
#define MODULE_PARM_DESC(...)
#define dev_err(...) ((void)0)
#define dev_warn(dev, fmt, ...) do { if (!warning_wanted) FAIL("driver warning: " fmt, __VA_ARGS__); warnings++; } while (0)
#define dev_warn_ratelimited(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define DRM_ERROR(...) ((void)0)
#define WARN_ON(x) CHECK(!(x))
#define lockdep_assert_held(l) CHECK((l)->owner == running + 1)

static int running = -1;
static bool warning_wanted;
static unsigned int warnings;
static u64 now;
static void step(void);
static void writel(u32 value, void *address);
static u32 readl(void *address);

#include "common.xml.h"
#include "state.xml.h"
#include "state_hi.xml.h"
#include "types.h"

struct etnaviv_gem_submit {
	struct drm_sched_job sched_job;
	struct etnaviv_gpu *gpu;
	struct etnaviv_iommu_context *mmu_context, *prev_mmu_context;
	struct etnaviv_cmdbuf cmdbuf;
	u32 exec_state;
	unsigned int nr_pmrs;
	int event, work, refcount;
	bool put, event_given;
	struct dma_fence finished, *out_fence;
};

static struct etnaviv_gpu gpu;
static struct device dev;
static struct etnaviv_gpu *the_gpu(void) { return &gpu; }
static struct clk clks[4];
static u32 registers[0x2000 / 4];

/* Schedule */
static ucontext_t main_context, contexts[THREADS];
static char stacks[THREADS][256 * 1024];
static bool threaded, finish;
static bool alive[THREADS];
static u64 wake[THREADS];
static u32 lottery;
static unsigned int stay;

static u32 rnd(u32 n)
{
	lottery ^= lottery << 13;
	lottery ^= lottery >> 17;
	lottery ^= lottery << 5;
	return lottery % n;
}

/* Power and runtime PM */
enum { ACTIVE, SUSPENDING, SUSPENDED, RESUMING } status;
static bool powered, power_fails;
static bool power_shared;	/* another core keeps the power on */
static int pm_error;
static bool runtime_pm;	/* CONFIG_PM */
static bool sleep_asked;	/* the last reference was given back, and nobody has tried since */
static bool try_at_signal;	/* a suspend comes when the interrupt handler is about to signal a fence */
static u64 last_busy, idle_delay;
static unsigned int resumes, suspends, rested;

/* The GPU itself */
/* A job, or with none a sync point: an event after which the front end stops */
static struct { struct etnaviv_gem_submit *submit; int event; } ring[64];
static unsigned int ring_in, ring_out;
static bool front_end, at_sync_point, end_seen, job_running;
static bool ring_ready;		/* ends with a WAIT that more work can replace */
static bool deaf, reset_fails;	/* a front end that does not stop */
static u64 look_at;		/* the cycle in which the WAIT is over */
static u64 job_began, job_given;
static unsigned int late_watch;	/* the reader of the idle register has to give way */
static bool sync_work, fence_fails, clk_fails;
static void (*while_watched)(struct etnaviv_gpu *);
static unsigned int resets;
static bool at_sync_point_seen;
static u32 scale;
static u32 intr, busy_tail;
static bool plain;	/* no performance counters, no module that is busy after its job */
static u64 cycles, parts, rest_time;	/* parts: so that no short step is lost */
static int irq_depth;
static bool irq_at_once;	/* one that has waited comes as soon as it may */
static bool handling;
static unsigned int hw_resets;
static unsigned int jobs_done, scales_loaded;

/* The scheduler */
static struct etnaviv_gem_submit *freeing[64];
static unsigned int free_in, free_out, submitted, freed;

/* What etnaviv_gpu_enable_mlcg() leaves in a GC2000 5108, and what must be held off besides */
#define GATING		0x00038090
#define ALL_MODULES	0x00000bff
/* Set by the reset, not for the clock code to change */
#define OTHER_BITS	(VIVS_HI_CLOCK_CONTROL_DISABLE_RAM_CLK_GATING | VIVS_HI_CLOCK_CONTROL_DISABLE_DEBUG_REGISTERS)

static bool clocked(void)
{
	return powered && clks[0].on && clks[1].on && clks[2].on && clks[3].on;
}

/* Off inside the GPU: nothing but the clock register itself answers */
static bool inner_off(void)
{
	return registers[VIVS_HI_CLOCK_CONTROL / 4] & (VIVS_HI_CLOCK_CONTROL_CLK3D_DIS | VIVS_HI_CLOCK_CONTROL_CLK2D_DIS);
}

static u32 fscale(void)
{
	return scale;	/* what was loaded, not what the register says */
}

static void pass(u64 ns)
{
	now += ns;
	if (clocked())
		cycles = (parts += ns * 528 * fscale()) / 64000;
	else if (powered && status == ACTIVE)
		rest_time += ns;
}

/* The GPU does a little of what it is there to do */
static void gpu_step(void)
{
	if (!clocked()) {
		if (front_end)
			FAIL("the clock or the power went while the front end ran");
		return;
	}
	if (inner_off()) {
		if (front_end || busy_tail)
			FAIL("the clocks inside the GPU went while it was at work");
		return;
	}
	if (busy_tail)
		busy_tail--;
	/* An interrupt without an event. The thread that handles it may come late. */
	if (REST && threaded && !plain && front_end && !rnd(3000))
		intr |= VIVS_HI_INTR_ACKNOWLEDGE_AXI_BUS_ERROR;
	if (!front_end || (!job_running && cycles < look_at))
		return;
	if (job_running || ring_in != ring_out) {
		struct etnaviv_gem_submit *submit = ring[ring_out % ARRAY_SIZE(ring)].submit;
		u32 clock = registers[VIVS_HI_CLOCK_CONTROL / 4];

		if (!submit) {
			intr |= BIT(ring[ring_out++ % ARRAY_SIZE(ring)].event);
			front_end = false;
			at_sync_point = true;
			return;
		}
		if (!gpu.lock.owner && fscale() != 64u >> gpu.freq_scale)
			FAIL("a job runs at %u/64, not %u/64", fscale(), 64u >> gpu.freq_scale);
		if (!gpu.lock.owner && registers[VIVS_PM_MODULE_CONTROLS / 4] != GATING)
			FAIL("a job runs with the module clock gating at 0x%x", registers[VIVS_PM_MODULE_CONTROLS / 4]);
		if (!gpu.lock.owner && (clock & VIVS_HI_CLOCK_CONTROL_FSCALE_CMD_LOAD || (clock & OTHER_BITS) != OTHER_BITS))
			FAIL("a job runs with the clock control at 0x%x", clock);
		if (!job_running)
			job_began = now;
		job_running = true;
		submit->work -= fscale();
		if (submit->work > 0)
			return;
		job_running = false;
		/* With no delay a suspend can meet this and give up, before and after patch 0124 */
		busy_tail = plain || !idle_delay || rnd(8) ? 0 : 1 + rnd(20);
		ring_out++;
		jobs_done++;
		intr |= BIT(submit->event);
		look_at = cycles + gpu.fe_waitcycles;
	} else if (end_seen && !deaf) {
		front_end = end_seen = false;
	} else {
		look_at = cycles + gpu.fe_waitcycles;
	}
}

static void step(void)
{
	int self = running;

	pass(100 + rnd(400));
	if (!threaded) {
		gpu_step();
		return;
	}
	if (rnd(stay))
		return;
	swapcontext(&contexts[self], &main_context);
}

static void sleep_for(u64 ns)
{
	u64 until = now + ns;

	while (now < until && !finish) {
		if (threaded) {
			wake[running] = until;
			swapcontext(&contexts[running], &main_context);
		} else {
			step();
		}
	}
}

static void touch(const char *what, u32 reg)
{
	step();
	if (!clocked())
		FAIL("%s of register 0x%x with the GPU %s", what, reg, powered ? "not clocked" : "without power");
	if (reg != VIVS_HI_CLOCK_CONTROL && inner_off())
		FAIL("%s of register 0x%x with the clocks inside the GPU off", what, reg);
}

static void writel(u32 value, void *address)
{
	u32 reg = (char *)address - (char *)gpu.mmio;

	touch("write", reg);
	if (reg == VIVS_HI_CLOCK_CONTROL && value & VIVS_HI_CLOCK_CONTROL_FSCALE_CMD_LOAD) {
		scales_loaded++;
		scale = (value & VIVS_HI_CLOCK_CONTROL_FSCALE_VAL__MASK) >> VIVS_HI_CLOCK_CONTROL_FSCALE_VAL__SHIFT;
		if (front_end && ~registers[VIVS_PM_MODULE_CONTROLS / 4] & ALL_MODULES)
			FAIL("the clock changes while modules may gate theirs");
	}
	registers[reg / 4] = value;
	if (reg == VIVS_FE_COMMAND_CONTROL && value & VIVS_FE_COMMAND_CONTROL_ENABLE) {
		CHECK(ring_ready && !front_end);
		at_sync_point = false;
		front_end = true;
		/* It fetches at once. A WAIT is counted to the end before the next look. */
		look_at = cycles + (ring_in == ring_out ? gpu.fe_waitcycles : 0);
	}
}

static u32 readl(void *address)
{
	void (*other)(struct etnaviv_gpu *) = while_watched;
	u32 reg = (char *)address - (char *)gpu.mmio, value;

	touch("read", reg);
	switch (reg) {
	case VIVS_HI_IDLE_STATE:
		value = 0x7fffffff;
		if (front_end)
			value &= ~(VIVS_HI_IDLE_STATE_FE | (rnd(2) ? VIVS_HI_IDLE_STATE_MC : 0));
		if (job_running || busy_tail)
			value &= ~VIVS_HI_IDLE_STATE_PE;
		if (late_watch && value != 0x7fffffff) {
			u64 until = now + late_watch;

			late_watch = 0;
			while (now < until)
				step();
		}
		return value;
	case VIVS_HI_INTR_ACKNOWLEDGE:
		value = intr;
		intr = 0;
		return value;
	case VIVS_FE_DMA_ADDRESS:
	case VIVS_FE_DMA_DEBUG_STATE:
		/* Up to 1000 reads, and jobs need the lock */
		if (reg == VIVS_FE_DMA_DEBUG_STATE && gpu.lock.owner == running + 1)
			FAIL("the front end is watched under the lock");
		at_sync_point_seen |= at_sync_point;
		/* What another thread could do here if nobody held the lock */
		if (other && !gpu.lock.owner) {
			while_watched = NULL;
			other(&gpu);
		}
		/* WAIT, then LINK back to it */
		return front_end ? 0x1000 + (cycles / gpu.fe_waitcycles & 1) * 8 : 0;
	}
	return registers[reg / 4];
}

static void mutex_lock(struct mutex *lock)
{
	CHECK(lock->owner != running + 1);
	step();
	while (lock->owner) {
		CHECK(threaded);
		swapcontext(&contexts[running], &main_context);
	}
	lock->owner = running + 1;
}

static int mutex_lock_killable(struct mutex *lock)
{
	mutex_lock(lock);
	return 0;
}

static void mutex_unlock(struct mutex *lock)
{
	CHECK(lock->owner == running + 1);
	lock->owner = 0;
	step();
}

/* Not modelled: another thread may go on where the kernel would let it wait */
#define spin_lock(l) ((void)(l))
#define spin_unlock(l) ((void)(l))

static unsigned int find_first_zero_bit(const unsigned long *map, unsigned int bits)
{
	unsigned int i;

	for (i = 0; i < bits && map[0] >> i & 1; i++)
		;
	return i;
}

static void set_bit(unsigned int bit, unsigned long *map)
{
	if (bit >= ETNA_NR_EVENTS)
		FAIL("event %u of %u", bit, ETNA_NR_EVENTS);
	map[0] |= 1ul << bit;
}

static void clear_bit(unsigned int bit, unsigned long *map)
{
	map[0] &= ~(1ul << bit);
	step();
}

#define test_bit(bit, map) ((map)[0] >> (bit) & 1)
#define bitmap_empty(map, bits) (!(map)[0])
#define complete(c) ((c)->done++)
#define wait_for_completion_timeout(c, t) ((void)(t), wait_event_free(c))
#define msecs_to_jiffies(x) ((unsigned long)(x))
#define time_is_before_jiffies(t) (now / 1000000 > (t))
#define jiffies ((unsigned long)(now / 1000000))
#define udelay(us) sleep_for((us) * 1000)
#define atomic_read(a) ((a)->counter)

static unsigned long wait_event_free(struct completion *c)
{
	step();
	while (!c->done) {
		if (finish)
			return 0;
		sleep_for(1000);
	}
	c->done--;
	return 1000;
}

static bool interrupt(void);
static int clk_enable(struct clk *clk)
{
	step();
	CHECK(powered && clk->prepared && !clk->on);
	if (clk_fails && clk == &clks[2])
		return -EIO;
	clk->on = true;
	return 0;
}

static int clk_prepare_enable(struct clk *clk)
{
	CHECK(!clk->prepared);
	clk->prepared = true;
	return clk_enable(clk);
}

/* During a rest: the vendor driver turns the clocks off inside the GPU first */
static void clk_disable(struct clk *clk)
{
	CHECK(clk->on && (clk_fails || inner_off()));
	clk->on = false;
	step();
}

static void clk_unprepare(struct clk *clk)
{
	CHECK(clk->prepared && !clk->on);
	clk->prepared = false;
}

static void clk_disable_unprepare(struct clk *clk)
{
	CHECK(clk->on);
	clk->on = false;
	step();
	clk_unprepare(clk);
}

/* Waits for a handler that is under way, as the kernel does */
static void disable_irq(unsigned int irq)
{
	CHECK(running != IRQ || !threaded);
	irq_depth++;
	while (handling) {
		CHECK(threaded);
		swapcontext(&contexts[running], &main_context);
	}
}

static void enable_irq(unsigned int irq)
{
	if (!irq_depth)
		FAIL("the interrupt was not off");
	irq_depth--;
	if (irq_at_once && !irq_depth && intr) {
		irq_at_once = false;
		CHECK(interrupt());
	}
	step();
}

#define clk_set_rate(clk, rate) FAIL("this GPU scales its own clock")

static ktime_t ktime_get(void) { return now; }
static u64 ktime_get_ns(void) { return now; }
#define NSEC_PER_USEC 1000
#define cpu_relax() ((void)0)
typedef long long s64;
static u64 div_u64(u64 a, u32 b) { return a / b; }

static int etnaviv_gpu_rpm_suspend(struct device *dev);
static int etnaviv_gpu_rpm_resume(struct device *dev);

static void power_up(void)
{
	if (!powered) {
		/* what the reset left behind */
		scale = 64;
		registers[VIVS_HI_CLOCK_CONTROL / 4] = VIVS_HI_CLOCK_CONTROL_FSCALE_VAL(64) | OTHER_BITS;
		registers[VIVS_PM_MODULE_CONTROLS / 4] = 0;
		intr = 0;
	}
	powered = true;
	CHECK(!etnaviv_gpu_rpm_resume(&dev));
	status = ACTIVE;
}

static int resume(void)
{
	for (;;) {
		if (pm_error)
			return -EINVAL;
		if (status == ACTIVE)
			return 0;
		if (status == SUSPENDED)
			break;
		CHECK(threaded);
		swapcontext(&contexts[running], &main_context);
	}
	status = RESUMING;
	sleep_for(rnd(3) * 1000);
	if (power_fails) {
		status = SUSPENDED;
		pm_error = -ETIMEDOUT;
		return pm_error;
	}
	power_up();
	last_busy = now;
	resumes++;
	return 0;
}

static int pm_runtime_get_sync(struct device *d)
{
	if (!runtime_pm)
		return 1;
	d->usage++;
	step();
	return resume();
}

static int pm_runtime_resume_and_get(struct device *d)
{
	int ret = pm_runtime_get_sync(d);

	if (ret >= 0)
		return 0;
	d->usage--;
	return ret;
}

/* The last one asks for a suspend once the delay is over */
static void pm_runtime_put_autosuspend(struct device *d)
{
	if (!runtime_pm)
		return;
	if (d->usage <= 0)
		FAIL("a power reference too many was given back");
	sleep_asked |= !--d->usage;
	step();
}

static void pm_runtime_get_noresume(struct device *d)
{
	d->usage += runtime_pm;
}

static int pm_runtime_get_if_active(struct device *d)
{
	step();
	if (!runtime_pm)
		return -EINVAL;
	if (status != ACTIVE)
		return 0;
	d->usage++;
	return 1;
}

#define IS_ENABLED(option) runtime_pm
#define pm_runtime_mark_last_busy(d) ((void)(last_busy = now))
#define pm_runtime_suspended(d) (status == SUSPENDED)
#define dev_get_drvdata(d) the_gpu()
#define dev_name(d) "gpu"

/* False when the GPU is in use or was until just now. A try that comes to nothing is not repeated by itself. */
static bool try_suspend(void)
{
	bool at_rest = false;
	int ret;

	if (status != ACTIVE || !sleep_asked || now < last_busy + idle_delay)
		return false;
	sleep_asked = false;
	if (dev.usage)
		return false;
	status = SUSPENDING;
#if REST
	at_rest = gpu.resting;
#endif
	step();
	ret = etnaviv_gpu_rpm_suspend(&dev);
	if (ret) {
		CHECK(ret == -EBUSY);
		sleep_asked |= now < last_busy + idle_delay;
		status = ACTIVE;
		return false;
	}
	CHECK(!clks[0].on && !clks[1].on && !clks[2].on && !clks[3].on);
	CHECK(!clks[0].prepared && !clks[1].prepared && !clks[2].prepared && !clks[3].prepared);
	step();
	powered = power_shared || (threaded && !rnd(3));
	step();
	status = SUSPENDED;
	suspends++;
	rested += at_rest;
	return true;
}

/* What the tested functions call in the rest of the driver */
#define etnaviv_iommu_context_put(c) ((void)(c))
#define etnaviv_iommu_context_get(c) (c)
#define kref_get(r) ((*(r))++)
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define dump_mmu_fault(g) FAIL("MMU fault")
#define drm_sched_fault(s) FAIL("fault")
#define queue_work(wq, w) (sync_work = true)
#define seq_printf(m, ...) do { char line_[200]; snprintf(line_, sizeof(line_), __VA_ARGS__); seq_puts(m, line_); } while (0)
#define drm_sched_job_cleanup(j) ((j)->cleaned++)
#define to_etnaviv_submit(j) ((struct etnaviv_gem_submit *)(j))

static void enqueue(struct etnaviv_gem_submit *submit, int event)
{
	CHECK(ring_ready && !end_seen && ring_in - ring_out < ARRAY_SIZE(ring));
	ring[ring_in % ARRAY_SIZE(ring)].submit = submit;
	ring[ring_in++ % ARRAY_SIZE(ring)].event = event;
}

static void etnaviv_sync_point_queue(struct etnaviv_gpu *g, unsigned int event)
{
	lockdep_assert_held(&g->lock);
	enqueue(NULL, event);
}

static void sample(struct etnaviv_gpu *g)
{
	mutex_lock(&g->lock);
	if (fscale() != 64u >> g->freq_scale)
		FAIL("the performance counters are read at %u/64", fscale());
	gpu_read(g, VIVS_HI_CLOCK_CONTROL);
	mutex_unlock(&g->lock);
}

static void sync_point_perfmon_sample_pre(struct etnaviv_gpu *g, struct etnaviv_event *e) { sample(g); }
static void sync_point_perfmon_sample_post(struct etnaviv_gpu *g, struct etnaviv_event *e) { sample(g); }

static void seq_puts(struct seq_file *m, const char *text)
{
	m->stuck |= !!strstr(text, "stuck");
}

static bool fence_after(u32 a, u32 b) { return (s32)(a - b) > 0; }

static struct dma_fence *etnaviv_gpu_fence_alloc(struct etnaviv_gpu *g)
{
	static struct dma_fence fences[64];
	struct dma_fence *fence;

	lockdep_assert_held(&g->lock);
	if (fence_fails)
		return NULL;
	fence = &fences[++g->next_fence % ARRAY_SIZE(fences)];
	fence->seqno = g->next_fence;
	return fence;
}

static void job_done(struct etnaviv_gem_submit *submit)
{
	gpu.sched.credit_count.counter--;
	freeing[free_in++ % ARRAY_SIZE(freeing)] = submit;
}

static void dma_fence_signal_timestamp(struct dma_fence *fence, ktime_t t)
{
	step();
	if (try_at_signal)
		try_suspend();
	fence->submit->finished.done = true;
	job_done(fence->submit);
	step();
}

static bool dma_fence_is_signaled(struct dma_fence *fence)
{
	bool done = fence->done;

	step();
	return done;
}

/* The scheduler's side of a timeout, and what follows if the job is lost */
static struct etnaviv_gem_submit *late;
#define list_add(entry, list) ((void)(list), late = NULL)
#define drm_sched_stop(s, job) step()
#define drm_sched_increase_karma(job) ((void)(job))
#define etnaviv_core_dump(submit) ((void)gpu_read((submit)->gpu, VIVS_HI_AXI_STATUS))
#define drm_sched_resubmit_jobs(s) step()
static void (*work_after)(void);	/* what the scheduler's own thread does as soon as it may */
static void drm_sched_start(struct drm_gpu_scheduler *s)
{
	late = NULL;
	if (work_after)
		work_after();
}

static void etnaviv_gpu_recover_hang(struct etnaviv_gem_submit *submit)
{
	if (submit->finished.done && !front_end)
		FAIL("a GPU that had done its work was reset");
	gpu_read(submit->gpu, VIVS_HI_CLOCK_CONTROL);
	resets++;
}

static struct etnaviv_iommu_context mmu;

static void etnaviv_iommu_restore(struct etnaviv_gpu *g, struct etnaviv_iommu_context *c)
{
	lockdep_assert_held(&g->lock);
	gpu_write(g, VIVS_MC_MMU_FE_PAGE_TABLE, 0);
	g->mmu_context = &mmu;
}

/* Overwrites the ring: nobody may read it any more */
static u16 etnaviv_buffer_init(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	CHECK(!front_end && ring_in == ring_out);
	ring_ready = true;
	return 2;
}

#define etnaviv_cmdbuf_get_va(buffer, mapping) ((void)(mapping), 0x1000)

static void etnaviv_buffer_queue(struct etnaviv_gpu *g, u32 exec_state, struct etnaviv_iommu_context *c,
				 unsigned int event, struct etnaviv_cmdbuf *cmdbuf)
{
	struct etnaviv_gem_submit *submit = (void *)((char *)cmdbuf - offsetof(struct etnaviv_gem_submit, cmdbuf));

	lockdep_assert_held(&g->lock);
	submit->event = event;
	submit->event_given = true;
	g->event[event].fence->submit = submit;
	enqueue(submit, event);
	job_given = now;
}

static void etnaviv_buffer_end(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	CHECK(front_end && ring_in == ring_out);
	end_seen = true;
	ring_ready = false;
}

static int etnaviv_hw_reset(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	gpu_read(g, VIVS_HI_CLOCK_CONTROL);
	hw_resets++;
	if (reset_fails)
		return -EBUSY;
	front_end = end_seen = deaf = false;
	busy_tail = 0;
	registers[VIVS_PM_MODULE_CONTROLS / 4] = 0;
	g->state = ETNA_GPU_STATE_RESET;
	g->mmu_context = NULL;
	return 0;
}

static void etnaviv_gpu_hw_init(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	CHECK(g->state == ETNA_GPU_STATE_IDENTIFIED || g->state == ETNA_GPU_STATE_RESET);
	gpu_write(g, VIVS_HI_INTR_ENBL, ~0u);
	gpu_write_power_sync(g, VIVS_PM_MODULE_CONTROLS, GATING);
	g->state = ETNA_GPU_STATE_INITIALIZED;
}

static void etnaviv_submit_put(struct etnaviv_gem_submit *submit)
{
	if (--submit->refcount)
		return;
	CHECK(!submit->put && submit->sched_job.cleaned == 1);
	submit->put = true;
	freed++;
}

static bool etnaviv_idle_stop;	/* the module parameter */
#if REST
static int etnaviv_gpu_wake(struct etnaviv_gpu *g);
#endif
#include "driver.h"

/* Jobs */
static struct etnaviv_gem_submit submits[4096];
static unsigned int nr_submits;

static struct etnaviv_gem_submit *new_job(int work)
{
	struct etnaviv_gem_submit *submit = &submits[nr_submits++ % ARRAY_SIZE(submits)];

	CHECK(submit != late);
	*submit = (struct etnaviv_gem_submit){ .gpu = &gpu, .cmdbuf.size = 64, .work = work, .refcount = 1,
					       .out_fence = &submit->finished, .sched_job.sched = &gpu.sched };
	return submit;
}

static bool run_job(int work)
{
	struct etnaviv_gem_submit *submit = new_job(work);

	submit->nr_pmrs = threaded && !plain && !rnd(6);
	gpu.sched.credit_count.counter++;
	submitted++;
	if (etnaviv_gpu_submit(submit))
		return true;
	job_done(submit);
	return false;
}

static bool free_jobs(void)
{
	if (free_in == free_out)
		return false;
	etnaviv_sched_free_job(&freeing[free_out++ % ARRAY_SIZE(freeing)]->sched_job);
	return true;
}

static bool interrupt(void)
{
	if (!intr || irq_depth)
		return false;
	handling = true;
	CHECK(irq_handler(1, &gpu) == IRQ_HANDLED);
	handling = false;
	return true;
}

static void reset(unsigned int seed)
{
	seed_now = seed;
	lottery = seed * 2654435761u | 1;
	stay = 1 + rnd(12);
	memset(&gpu, 0, sizeof(gpu));
	memset(registers, 0, sizeof(registers));
	memset(clks, 0, sizeof(clks));
	dev.usage = 0;
	gpu.dev = &dev;
	gpu.mmio = registers;
	gpu.identity.model = 0x2000;
	gpu.identity.revision = 0x5108;
	gpu.idle_mask = ~VIVS_HI_IDLE_STATE_AXI_LP;
	gpu.clk_reg = &clks[0];
	gpu.clk_bus = &clks[1];
	gpu.clk_core = &clks[2];
	gpu.clk_shader = &clks[3];
	gpu.base_rate_core = 528000000;
	gpu.event_free.done = ETNA_NR_EVENTS;
	gpu.state = ETNA_GPU_STATE_IDENTIFIED;	/* probed, then left to go to sleep */
	status = SUSPENDED;
	powered = power_fails = front_end = at_sync_point = end_seen = job_running = threaded = finish = false;
	sync_work = fence_fails = clk_fails = ring_ready = deaf = reset_fails = handling = false;
	power_shared = warning_wanted = irq_at_once = sleep_asked = false;
	runtime_pm = true;
	try_at_signal = false;
	work_after = NULL;
	warnings = hw_resets = late_watch = 0;
	look_at = 0;
	resets = 0;
	irq_depth = REST;	/* asked for with IRQF_NO_AUTOEN */
#if REST
	gpu.irq_off = true;
#endif
	late = NULL;
	pm_error = 0;
	now = last_busy = cycles = parts = rest_time = 0;
	idle_delay = 200000;
	ring_in = ring_out = free_in = free_out = submitted = freed = 0;
	resumes = suspends = rested = jobs_done = scales_loaded = intr = busy_tail = 0;
	running = 0;
}

/* One thing after the other */
static void one_job(int work)
{
	CHECK(run_job(work));
	while (!interrupt())
		sleep_for(1000);
	busy_tail = 0;
	while (free_jobs())
		;
}

static void test_events(void)
{
	int i;

	reset(1);
	power_fails = true;
	for (i = 0; i < 100; i++) {
		CHECK(!run_job(1000));
		CHECK(free_jobs() && !dev.usage);
		CHECK(!gpu.event_bitmap[0] && gpu.event_free.done == ETNA_NR_EVENTS);
	}

	/* The power comes back, and one reference belongs to somebody else */
	power_fails = false;
	pm_error = 0;
	dev.usage = 1;
	one_job(1000);
	CHECK(dev.usage == 1 && jobs_done == 1);
	fence_fails = true;
	for (i = 0; i < 100; i++) {
		CHECK(!run_job(1000) && free_jobs() && dev.usage == 1);
		CHECK(!gpu.event_bitmap[0] && gpu.event_free.done == ETNA_NR_EVENTS);
	}
	fence_fails = false;
	pm_error = -EIO;
	CHECK(!run_job(1000) && dev.usage == 1);
	CHECK(!gpu.event_bitmap[0] && gpu.event_free.done == ETNA_NR_EVENTS);
}

static void test_awake(void)
{
	struct thermal_cooling_device cooling = { &gpu };
	int i;

	reset(1);
	/* Asleep: kept for later. */
	CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 2));
	CHECK(!scales_loaded);
	one_job(1000);
	CHECK(scales_loaded);
	/* On its way down or up the state says neither suspended nor active. */
	for (i = 0; i < 2; i++) {
		sleep_for(idle_delay);
		CHECK(try_suspend() && !powered);
		status = i ? RESUMING : SUSPENDING;
		CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 3 - i));
		status = SUSPENDED;
		one_job(1000);	/* checks the scale it runs at */
	}
	/* Awake: at once. */
	CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 0));
	CHECK(run_job(1000));
	CHECK(fscale() == 64);
}

/* The scale changes with the GPU awake: at rest, and under way */
static void test_gating(void)
{
	struct thermal_cooling_device cooling = { &gpu };
	int i;

	reset(1);
	etnaviv_idle_stop = false;
	one_job(1000);
	for (i = 0; i < 7; i++) {
		CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, i));
		CHECK(registers[VIVS_PM_MODULE_CONTROLS / 4] == GATING && fscale() == 64u >> i);
	}
}

/* How long new work can wait for the front end to look, at every cooling level */
static void test_wait(void)
{
	struct thermal_cooling_device cooling = { &gpu };
	unsigned int level;

	reset(1);
	etnaviv_idle_stop = false;
	one_job(1000);
	for (level = 0; level <= 6; level++) {
		u64 ns;

		CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, level));
		ns = gpu.fe_waitcycles * 1000000000ull / (gpu.base_rate_core >> level);
		if (ns < 20000 || ns > 32000)
			FAIL("the front end waits %llu ns at cooling level %u", (unsigned long long)ns, level);
	}
}

static void test_rest(void)
{
#if REST
	struct thermal_cooling_device cooling = { &gpu };
	u64 slept;

	reset(1);
	etnaviv_idle_stop = true;
	one_job(1000);
	CHECK(gpu.resting && !gpu.awake && powered && !front_end && !dev.usage);
	CHECK(!clks[0].on && !clks[1].on && !clks[2].on && !clks[3].on);
	sleep_for(100000);
	/* The next job runs with neither a reset nor a wake-up of the power. */
	CHECK(run_job(100000));
	CHECK(!gpu.resting && gpu.awake && clocked() && front_end && fscale() == 64 && resumes == 1);

	/* Another job is under way: no rest. */
	CHECK(run_job(1000000));
	while (!interrupt())
		sleep_for(1000);
	busy_tail = 0;
	CHECK(free_jobs() && !free_jobs());
	CHECK(!gpu.resting && clocked());
	while (!interrupt())
		sleep_for(1000);
	/* Something is still busy: a rest, but not before it is done. */
	busy_tail = 200;
	CHECK(free_jobs() && gpu.resting && !busy_tail && gpu.rest_count == 2);

	/* Somebody reads registers: no rest until they are done. */
	CHECK(etnaviv_gpu_hold(&gpu) && dev.usage == 1);
	one_job(1000);
	CHECK(!gpu.resting && clocked());
	etnaviv_gpu_release(&gpu);
	one_job(1000);
	CHECK(gpu.resting && gpu.rest_count == 3);

	/* A new cooling level does not end the rest. The next job runs at it. */
	CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 2));
	CHECK(gpu.resting && !clocked());
	CHECK(run_job(1000) && fscale() == 16);
	while (!interrupt())
		sleep_for(1000);
	CHECK(free_jobs() && gpu.resting && gpu.rest_count == 4);

	/* A job that cannot start leaves the GPU ready to rest again. */
	fence_fails = true;
	CHECK(!run_job(1000) && !gpu.resting && free_jobs());
	CHECK(gpu.resting && gpu.rest_count == 5 && !dev.usage);
	fence_fails = false;
	clk_fails = true;
	CHECK(!run_job(1000) && gpu.resting && free_jobs());
	CHECK(gpu.resting && !dev.usage && !gpu.event_bitmap[0] && !clks[0].on && !clks[1].on);
	CHECK(!etnaviv_gpu_hold(&gpu) && gpu.resting && !gpu.holds && !dev.usage);
	clk_fails = false;

	/* This thread has to give way while the front end stops: no reason to give up. */
	one_job(1000);
	CHECK(run_job(1000));
	while (!interrupt())
		sleep_for(1000);
	busy_tail = 0;
	late_watch = 10000000;
	CHECK(free_jobs() && gpu.resting && !gpu.restless && !late_watch);

	/* An interrupt that nobody expects waits until the GPU is awake. */
	intr = VIVS_HI_INTR_ACKNOWLEDGE_AXI_BUS_ERROR;
	CHECK(!interrupt() && irq_depth == 1);
	irq_at_once = true;
	CHECK(run_job(1000000) && !irq_at_once && !intr && !free_jobs());
	while (!interrupt())
		sleep_for(1000);
	CHECK(free_jobs() && gpu.resting && !intr);

	/* It goes to sleep, but another core keeps the power on. */
	power_shared = true;
	sleep_for(idle_delay);
	CHECK(try_suspend() && powered && inner_off() && irq_depth == 1);
	one_job(1000);
	CHECK(gpu.resting && resumes == 2);
	power_shared = false;

	/* The power goes during a rest, without a register access. */
	sleep_for(idle_delay);
	slept = gpu.rest_ns + now - gpu.rest_since;
	CHECK(try_suspend() && !gpu.resting && !gpu.awake && !powered);
	CHECK(gpu.rest_ns < slept + 20000 && gpu.rest_ns > slept - 20000);
	CHECK(!etnaviv_gpu_hold(&gpu) && !dev.usage);
	/* A last job is cleaned up only now. */
	etnaviv_sched_free_job(&new_job(1)->sched_job);
	CHECK(!gpu.resting && !gpu.awake && !dev.usage);
	CHECK(run_job(1000) && gpu.awake && resumes == 3 && !irq_depth);
#else
	FAIL("this tree does not stop an idle GPU");
#endif
}

/* A GPU that does not stop: its clocks stay on, and nobody waits for it twice */
static void test_restless(void)
{
#if REST
	u64 before;
	int i;

	for (i = 0; i < 2; i++) {
		reset(1 + i);
		etnaviv_idle_stop = true;
		one_job(1000);
		CHECK(gpu.resting);
		deaf = true;
		reset_fails = i;
		warning_wanted = true;
		before = now;
		one_job(1000);
		CHECK(!gpu.resting && gpu.awake && clocked() && !inner_off() && !irq_depth && !dev.usage);
		CHECK(gpu.restless && warnings == 1 && hw_resets == 1 && now - before < 10000000);
		if (i)	/* the scheduler's timeout has to deal with it */
			continue;
		CHECK(!front_end && gpu.state == ETNA_GPU_STATE_INITIALIZED);
		one_job(1000);
		one_job(1000);
		CHECK(!gpu.resting && front_end && warnings == 1 && hw_resets == 1 && gpu.rest_count == 1);
		/* It still goes to sleep, and wakes. */
		sleep_for(idle_delay);
		CHECK(try_suspend() && !powered && irq_depth == 1);
		one_job(1000);
		CHECK(!irq_depth && jobs_done == 5);
	}
#endif
}

/* From a job in the ring to its start: a few register accesses after a rest, up to one WAIT if the GPU polls */
static void test_pick_up(void)
{
#if REST
	unsigned int idle, run;

	for (idle = 0; idle < 2; idle++) {
		u64 worst = 0, sum = 0, waited;

		reset(1);
		etnaviv_idle_stop = idle;
		for (run = 0; run < 500; run++) {
			CHECK(run_job(100));
			while (!interrupt())
				sleep_for(100);
			busy_tail = 0;
			waited = job_began - job_given;
			sum += waited;
			worst = waited > worst ? waited : worst;
			while (free_jobs())
				;
			sleep_for(rnd(100000));
		}
		printf("pick-up: %s: %llu ns on average, %llu at worst\n", idle ? "after a rest" : "polling",
		       (unsigned long long)sum / run, (unsigned long long)worst);
		if (worst > (idle ? 2000 : 33000))
			FAIL("a job waited %llu ns", (unsigned long long)worst);
	}
#endif
}

static void test_rest_off(void)
{
	reset(1);
	etnaviv_idle_stop = false;
	one_job(1000);
	CHECK(clocked() && front_end);
	sleep_for(100000);
	one_job(1000);
	CHECK(clocked() && front_end && fscale() == 64 && !rest_time);

	/* No delay, and a suspend that comes just before the job is done: it must not be the last try */
	idle_delay = 0;
	try_at_signal = true;
	one_job(1000);
	try_at_signal = false;
	CHECK(!dev.usage && try_suspend() && !powered);
}

/* The first job after probe and bind. The interrupt is not on before the clocks are. */
static void test_start(void)
{
	for (int fails = 1; fails >= 0; fails--) {
		reset(1);
		gpu.state = ETNA_GPU_STATE_UNKNOWN;
		CHECK(!pm_runtime_resume_and_get(gpu.dev) && powered);
#if REST
		CHECK(irq_depth == 1 && !gpu.awake);
#endif
		if (!fails) {
			gpu.state = ETNA_GPU_STATE_IDENTIFIED;
			etnaviv_gpu_init_end(&gpu);
		}
		pm_runtime_mark_last_busy(gpu.dev);
		pm_runtime_put_autosuspend(gpu.dev);
		CHECK(!dev.usage);
		if (fails) {
			sleep_for(idle_delay);
			CHECK(try_suspend() && !powered && irq_depth == REST);
		}
	}
	CHECK(!irq_depth);
#if REST
	CHECK(gpu.awake);
#endif
	one_job(1000);
	sleep_for(idle_delay);
	CHECK(try_suspend() && !powered);
	one_job(1000);
	CHECK(!irq_depth && jobs_done == 2);
}

static void test_stuck(void)
{
	struct seq_file m = { };

	reset(1);
	etnaviv_idle_stop = true;
	one_job(1000);
	CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
	CHECK(!m.stuck && !dev.usage);
	CHECK(run_job(1000000));
	CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
	CHECK(!m.stuck && dev.usage == 1);
#if REST
	/* The last job is cleaned up while the front end is watched */
	reset(1);
	one_job(1000);
	CHECK(run_job(1000));
	while_watched = etnaviv_gpu_rest;
	CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
	while_watched = NULL;
	CHECK(!m.stuck && dev.usage == 1);
#endif
}

/* The scheduler gives up on a job that was done after all */
static void test_timeout(void)
{
	struct etnaviv_gem_submit *submit;

	reset(1);
	etnaviv_idle_stop = true;
	one_job(1000);
	submit = &submits[(nr_submits - 1) % ARRAY_SIZE(submits)];
	late = submit;
	etnaviv_sched_timedout_job(&submit->sched_job);
	CHECK(!late && !resets && !dev.usage);
	sleep_for(idle_delay);
	CHECK(try_suspend());
	late = submit;
	etnaviv_sched_timedout_job(&submit->sched_job);
	CHECK(!late && !resets && !powered);
}

static void finish_job(void)
{
	while (!interrupt())
		sleep_for(1000);
	busy_tail = 0;
	while (free_jobs())
		;
}

/* A job that does not get on. Its last work may be done before the handler of the timeout is. */
static void test_hang(void)
{
	struct etnaviv_gem_submit *submit;
	int i;

	for (i = 0; i < 2; i++) {
		reset(1);
		etnaviv_idle_stop = true;
		runtime_pm = !i;
		if (i)	/* on once and for all */
			power_up();
		one_job(1000);
		CHECK(run_job(100000000));
		submit = &submits[(nr_submits - 1) % ARRAY_SIZE(submits)];
		gpu.hangcheck_fence = gpu.completed_fence;
		late = submit;
		work_after = finish_job;
		submit->work = 1000;
		gpu.hangcheck_dma_addr = 0x1000;
		etnaviv_sched_timedout_job(&submit->sched_job);
		CHECK(resets == 1 && submit->put && !gpu.sched.credit_count.counter && !dev.usage);
#if REST
		CHECK(!gpu.holds && gpu.resting == !i);	/* nothing could end a rest without runtime PM */
#endif
	}
}

/* A sync point is reached, but before its worker runs, a reset takes its event away and the GPU goes to sleep */
static void test_sync(void)
{
#if REST
	struct etnaviv_gem_submit *submit;
	int i, references;

	reset(1);
	etnaviv_idle_stop = true;
	one_job(1000);
	submit = new_job(1000);
	submit->nr_pmrs = 1;
	gpu.sched.credit_count.counter++;
	CHECK(etnaviv_gpu_submit(submit));
	while (!sync_work)
		if (!interrupt())
			sleep_for(1000);
	mutex_lock(&gpu.lock);
	CHECK(!etnaviv_hw_reset(&gpu));
	for (i = 0; i < ETNA_NR_EVENTS; i++)
		if (test_bit(i, gpu.event_bitmap))
			event_free(&gpu, i);
	etnaviv_gpu_hw_init(&gpu);
	mutex_unlock(&gpu.lock);
	gpu.sched.credit_count.counter--;
	sleep_for(idle_delay);
	CHECK(try_suspend() && !powered);
	references = submit->refcount;
	sync_point_worker(&gpu.sync_point_work);
	CHECK(submit->refcount == references - 1 && !dev.usage && !powered && !gpu.holds);
#endif
}

/* All at once */
static unsigned int jobs_wanted;

static void body(int self)
{
	struct thermal_cooling_device cooling = { &gpu };
	struct seq_file m = { };
	u64 next_job = 0;
	unsigned int i;

	switch (self) {
	case WORKER:	/* the ordered workqueue: one job is run or freed at a time */
		while (submitted < jobs_wanted || freed < nr_submits) {
			if (rnd(2) && free_jobs())
				continue;
			if (submitted < jobs_wanted && now >= next_job && gpu.sched.credit_count.counter < 4 && !rnd(3)) {
				CHECK(run_job(64 * (1 + rnd(200))));
				next_job = now + (rnd(4) ? rnd(3) * 1000 : rnd(500) * 1000);
			} else {
				sleep_for(1000);
			}
		}
		break;
	case KILLER:	/* a program ends: jobs that never ran are freed elsewhere */
		while (submitted < jobs_wanted) {
			sleep_for(rnd(400) * 1000);
			etnaviv_sched_free_job(&new_job(1)->sched_job);
		}
		break;
	case IRQ:
		while (!finish)
			if (!interrupt())
				sleep_for(1);
		break;
	case SYNC:
		while (!finish) {
			if (!sync_work) {
				sleep_for(1);
				continue;
			}
			sync_work = false;
			sync_point_worker(&gpu.sync_point_work);
		}
		break;
	case PM:
		while (!finish)
			if (!try_suspend())
				sleep_for(idle_delay ? 5000 : 1);
		break;
	case THERMAL:
		while (submitted < jobs_wanted) {
			sleep_for(rnd(300) * 1000);
			etnaviv_gpu_cooling_set_cur_state(&cooling, rnd(4));
		}
		break;
	case DEBUG:
		while (submitted < jobs_wanted) {
			sleep_for(rnd(3000) * 1000);
			at_sync_point_seen = false;
			CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
			if (m.stuck && !at_sync_point_seen)
				FAIL("debugfs calls a front end stuck that is not");
			m.stuck = false;
		}
		break;
	case TIMEOUT:	/* far too early, so that it meets everything else */
		while (submitted < jobs_wanted) {
			sleep_for(rnd(300) * 1000);
			for (i = 1; i <= nr_submits && i < 8 && !late; i++)
				if (submits[nr_submits - i].event_given && !submits[nr_submits - i].sched_job.cleaned)
					late = &submits[nr_submits - i];
			if (late)
				etnaviv_sched_timedout_job(&late->sched_job);
		}
		break;
	case GPU:
		while (!finish) {
			gpu_step();
			sleep_for(1);
		}
		break;
	}
}

static void enter(int self)
{
	body(self);
	alive[self] = false;
	for (;;)
		swapcontext(&contexts[self], &main_context);
}

/* On its own: getcontext() makes compilers wary of every variable beside it. */
static void start(int thread)
{
	ucontext_t *context = &contexts[thread];

	if (getcontext(context))
		FAIL("no thread %d", thread);
	context->uc_stack.ss_sp = stacks[thread];
	context->uc_stack.ss_size = sizeof(stacks[thread]);
	context->uc_link = NULL;
	makecontext(context, (void (*)(void))enter, 1, thread);
	alive[thread] = true;
	wake[thread] = 0;
}

/* Plain jobs and nobody else at the registers: the last job before a sleep always leaves the GPU at rest */
static void test_threads(unsigned int runs, bool idle, bool alone)
{
	unsigned int run, sleeps = 0, rests = 0, from_rest = 0;
	int i;

	for (run = 1; run <= runs; run++) {
		u64 deadline;

		reset(run);
		etnaviv_idle_stop = idle;
		/* sysfs allows for a delay of 0 */
		idle_delay = !alone && !rnd(4) ? 0 : 20000 + rnd(400) * 1000;
		nr_submits = 0;
		jobs_wanted = 40;
		threaded = true;
		plain = alone;
		for (i = 0; i < THREADS; i++)
			if (!alone || (i != DEBUG && i != TIMEOUT && i != KILLER))
				start(i);
		deadline = 1000000000ull;
		while (alive[WORKER] || alive[KILLER] || alive[THERMAL] || alive[DEBUG] || alive[TIMEOUT] ||
		       status != SUSPENDED || dev.usage) {
			if (now > deadline)
				FAIL("still %u of %u jobs after a second, power state %d", jobs_done, jobs_wanted, status);
			pass(10);
			running = rnd(THREADS);
			if (alive[running] && now >= wake[running])
				swapcontext(&main_context, &contexts[running]);
		}
		finish = true;
		for (i = 0; i < THREADS; i++)
			while (alive[i]) {
				running = i;
				swapcontext(&main_context, &contexts[i]);
			}
		CHECK(jobs_done == jobs_wanted && freed == nr_submits && !gpu.event_bitmap[0]);
		CHECK(gpu.event_free.done == ETNA_NR_EVENTS && !gpu.sched.credit_count.counter);
		CHECK(idle || !rest_time);
		sleeps += suspends;
		from_rest += rested;
#if REST
		CHECK(!gpu.awake && !gpu.resting && !gpu.holds && irq_depth == 1);
		rests += gpu.rest_count;
#endif
	}
	printf("%s: %u schedules, %u jobs, %u sleeps, %u rests\n", test_case, runs, runs * jobs_wanted, sleeps, rests);
	CHECK(sleeps > runs);
	CHECK(!idle || rests > runs * 5);
	CHECK(!alone || from_rest == sleeps);
}

int main(int argc, char **argv)
{
	unsigned int runs = argc > 2 ? atoi(argv[2]) : 400;

	test_case = argv[1];
	if (!strcmp(test_case, "start"))
		test_start();
	else if (!strcmp(test_case, "events"))
		test_events();
	else if (!strcmp(test_case, "awake"))
		test_awake();
	else if (!strcmp(test_case, "gating"))
		test_gating();
	else if (!strcmp(test_case, "wait"))
		test_wait();
	else if (!strcmp(test_case, "rest"))
		test_rest();
	else if (!strcmp(test_case, "rest-off"))
		test_rest_off();
	else if (!strcmp(test_case, "restless"))
		test_restless();
	else if (!strcmp(test_case, "pick-up"))
		test_pick_up();
	else if (!strcmp(test_case, "stuck"))
		test_stuck();
	else if (!strcmp(test_case, "timeout"))
		test_timeout();
	else if (!strcmp(test_case, "hang"))
		test_hang();
	else if (!strcmp(test_case, "sync"))
		test_sync();
	else if (!strcmp(test_case, "threads"))
		test_threads(runs, REST, false);
	else if (!strcmp(test_case, "threads-alone"))
		test_threads(runs, REST, REST);
	else if (!strcmp(test_case, "threads-off"))
		test_threads(runs, false, false);
	else
		return 2;
	printf("%s: ok\n", test_case);
	return 0;
}
