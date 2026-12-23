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
enum { WORKER, KILLER, IRQ, SYNC, PM, THERMAL, DEBUG, GPU, THREADS };
struct mutex { int owner; };	/* thread + 1 */
struct completion { int done; };
struct clk { bool on; };
struct device { int usage; };
struct drm_gpu_scheduler { atomic_t credit_count; };
struct etnaviv_cmdbuf { u32 size, user_size; };
struct xarray { int x; };
struct work_struct { int x; };
struct drm_sched_job { int cleaned; };
struct seq_file { bool stuck; };
struct dma_fence { u64 seqno; struct etnaviv_gem_submit *submit; };
struct workqueue_struct;
struct thermal_cooling_device { void *devdata; };
struct drm_device;
struct etnaviv_iommu_context;
struct etnaviv_gem_submit;
struct etnaviv_gpu;

#define __iomem
#define BIT(n) (1u << (n))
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
#define dev_warn(dev, fmt, ...) FAIL("driver warning: " fmt, __VA_ARGS__)
#define dev_warn_ratelimited(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define DRM_ERROR(...) ((void)0)
#define WARN_ON(x) CHECK(!(x))
#define lockdep_assert_held(l) CHECK((l)->owner == running + 1)

static int running = -1;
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
	bool put;
	struct dma_fence fence;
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
static int pm_error;
static u64 last_busy, idle_delay;
static unsigned int resumes, suspends;

/* The GPU itself */
/* A job, or with none a sync point: an event after which the front end stops */
static struct { struct etnaviv_gem_submit *submit; int event; } ring[64];
static unsigned int ring_in, ring_out;
static bool front_end, at_sync_point, end_seen, job_running;
static bool sync_work, fence_fails, seen_stopped;
static void (*while_watched)(struct etnaviv_gpu *);
static u32 scale;
static u32 intr, busy_tail;
static u64 cycles, idle_time;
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

static u32 fscale(void)
{
	return scale;	/* what was loaded, not what the register says */
}

static void pass(u64 ns)
{
	now += ns;
	if (!clocked())
		return;
	cycles += ns * 528 / 1000 * fscale() / 64;
	if (fscale() == 1)
		idle_time += ns;
}

/* The GPU does a little of what it is there to do */
static void gpu_step(void)
{
	if (!clocked()) {
		if (front_end)
			FAIL("the clock or the power went while the front end ran");
		return;
	}
	if (busy_tail)
		busy_tail--;
	if (!front_end)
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
		if (fscale() == 1)
			FAIL("a job runs at the idle clock");
		if (!gpu.lock.owner && registers[VIVS_PM_MODULE_CONTROLS / 4] != GATING)
			FAIL("a job runs with the module clock gating at 0x%x", registers[VIVS_PM_MODULE_CONTROLS / 4]);
		if (!gpu.lock.owner && (clock & VIVS_HI_CLOCK_CONTROL_FSCALE_CMD_LOAD || (clock & OTHER_BITS) != OTHER_BITS))
			FAIL("a job runs with the clock control at 0x%x", clock);
		job_running = true;
		submit->work -= fscale();
		if (submit->work > 0)
			return;
		job_running = false;
		busy_tail = rnd(8) ? 0 : 1 + rnd(20);
		ring_out++;
		jobs_done++;
		intr |= BIT(submit->event);
	} else if (end_seen) {
		if (fscale() == 1)
			FAIL("the front end was stopped at the idle clock");
		front_end = end_seen = false;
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
		CHECK(at_sync_point && !front_end);
		at_sync_point = false;
		front_end = true;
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
		return value;
	case VIVS_HI_INTR_ACKNOWLEDGE:
		value = intr;
		intr = 0;
		return value;
	case VIVS_FE_DMA_ADDRESS:
	case VIVS_FE_DMA_DEBUG_STATE:
		seen_stopped |= !front_end;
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

static int clk_prepare_enable(struct clk *clk)
{
	step();
	CHECK(powered && !clk->on);
	clk->on = true;
	return 0;
}

static void clk_disable_unprepare(struct clk *clk)
{
	CHECK(clk->on);
	clk->on = false;
	step();
}

#define clk_set_rate(clk, rate) FAIL("this GPU scales its own clock")

static ktime_t ktime_get(void) { return now; }
static u64 ktime_get_ns(void) { return now; }
static u64 div_u64(u64 a, u32 b) { return a / b; }

static int etnaviv_gpu_rpm_suspend(struct device *dev);
static int etnaviv_gpu_rpm_resume(struct device *dev);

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
	powered = true;
	/* what the reset left behind */
	scale = 64;
	registers[VIVS_HI_CLOCK_CONTROL / 4] = VIVS_HI_CLOCK_CONTROL_FSCALE_VAL(64) | OTHER_BITS;
	registers[VIVS_PM_MODULE_CONTROLS / 4] = 0;
	CHECK(!etnaviv_gpu_rpm_resume(&dev));
	status = ACTIVE;
	last_busy = now;
	resumes++;
	return 0;
}

static int pm_runtime_get_sync(struct device *d)
{
	d->usage++;
	step();
	return resume();
}

static int pm_runtime_resume_and_get(struct device *d)
{
	int ret = pm_runtime_get_sync(d);

	if (ret)
		d->usage--;
	return ret;
}

static void pm_runtime_put_noidle(struct device *d)
{
	if (d->usage <= 0)
		FAIL("a power reference too many was given back");
	d->usage--;
}

#define pm_runtime_put_autosuspend(d) pm_runtime_put_noidle(d)
#define pm_runtime_mark_last_busy(d) ((void)(last_busy = now))
#define pm_runtime_suspended(d) (status == SUSPENDED)
#define dev_get_drvdata(d) the_gpu()
#define dev_name(d) "gpu"

/* False when the GPU is in use or was until just now */
static bool try_suspend(void)
{
	int ret;

	if (status != ACTIVE || dev.usage || now < last_busy + idle_delay)
		return false;
	status = SUSPENDING;
	step();
	ret = etnaviv_gpu_rpm_suspend(&dev);
	if (ret) {
		CHECK(ret == -EBUSY);
		last_busy = now;
		status = ACTIVE;
		return false;
	}
	CHECK(!clks[0].on && !clks[1].on && !clks[2].on && !clks[3].on);
	step();
	powered = false;
	step();
	status = SUSPENDED;
	suspends++;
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
	CHECK((front_end || at_sync_point) && !end_seen && ring_in - ring_out < ARRAY_SIZE(ring));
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
	job_done(fence->submit);
	step();
}

static void etnaviv_gpu_start_fe_idleloop(struct etnaviv_gpu *g, struct etnaviv_iommu_context *c)
{
	lockdep_assert_held(&g->lock);
	CHECK(!front_end);
	gpu_write(g, VIVS_FE_COMMAND_ADDRESS, 0x1000);
	front_end = true;
	g->state = ETNA_GPU_STATE_RUNNING;
}

static void etnaviv_buffer_queue(struct etnaviv_gpu *g, u32 exec_state, struct etnaviv_iommu_context *c,
				 unsigned int event, struct etnaviv_cmdbuf *cmdbuf)
{
	struct etnaviv_gem_submit *submit = (void *)((char *)cmdbuf - offsetof(struct etnaviv_gem_submit, cmdbuf));

	lockdep_assert_held(&g->lock);
	submit->event = event;
	g->event[event].fence->submit = submit;
	enqueue(submit, event);
}

static void etnaviv_buffer_end(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	CHECK(front_end && ring_in == ring_out);
	end_seen = true;
}

static void etnaviv_gpu_hw_init(struct etnaviv_gpu *g)
{
	lockdep_assert_held(&g->lock);
	CHECK(g->state == ETNA_GPU_STATE_IDENTIFIED);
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

static bool etnaviv_idle_clock;	/* the module parameter */
#include "driver.h"

/* Jobs */
static struct etnaviv_gem_submit submits[4096];
static unsigned int nr_submits;

static struct etnaviv_gem_submit *new_job(int work)
{
	struct etnaviv_gem_submit *submit = &submits[nr_submits++ % ARRAY_SIZE(submits)];

	*submit = (struct etnaviv_gem_submit){ .gpu = &gpu, .cmdbuf.size = 64, .work = work, .refcount = 1 };
	return submit;
}

static bool run_job(int work)
{
	struct etnaviv_gem_submit *submit = new_job(work);

	submit->nr_pmrs = threaded && !rnd(6);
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
	if (!intr)
		return false;
	CHECK(irq_handler(1, &gpu) == IRQ_HANDLED);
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
	sync_work = fence_fails = false;
	pm_error = 0;
	now = last_busy = cycles = idle_time = 0;
	idle_delay = 200000;
	ring_in = ring_out = free_in = free_out = submitted = freed = 0;
	resumes = suspends = jobs_done = scales_loaded = intr = busy_tail = 0;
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
	etnaviv_idle_clock = false;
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
	etnaviv_idle_clock = false;
	one_job(1000);
	for (level = 0; level <= 6; level++) {
		u64 ns;

		CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, level));
		ns = gpu.fe_waitcycles * 1000000000ull / (gpu.base_rate_core >> level);
		if (ns < 20000 || ns > 32000)
			FAIL("the front end waits %llu ns at cooling level %u", (unsigned long long)ns, level);
	}
}

static void test_idle(void)
{
#if IDLE_CLOCK
	struct thermal_cooling_device cooling = { &gpu };
	unsigned int loaded;

	reset(1);
	etnaviv_idle_clock = true;
	one_job(1000);
	CHECK(gpu.idle_clock && fscale() == 1);
	sleep_for(100000);
	CHECK(run_job(100000));
	CHECK(!gpu.idle_clock && fscale() == 64);

	/* Another job is under way: no rest. */
	CHECK(run_job(1000000));
	while (!interrupt())
		sleep_for(1000);
	busy_tail = 0;
	CHECK(free_jobs() && !free_jobs());
	CHECK(!gpu.idle_clock && fscale() == 64);
	while (!interrupt())
		sleep_for(1000);
	/* Something is still busy: no rest. */
	busy_tail = 1000000;
	CHECK(free_jobs() && !gpu.idle_clock && fscale() == 64);

	/* Scaled down by the cooling device: back to that, not to 64/64. */
	busy_tail = 0;
	CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 2));
	CHECK(fscale() == 16);
	one_job(1000);
	CHECK(gpu.idle_clock && fscale() == 1);
	/* A new level does not end the rest. The next job runs at it. */
	CHECK(!etnaviv_gpu_cooling_set_cur_state(&cooling, 1));
	CHECK(gpu.idle_clock && fscale() == 1);
	one_job(1000);
	CHECK(gpu.idle_clock && gpu.idle_clock_count == 3);

	/* Off to sleep at the full clock, back at the full clock. */
	sleep_for(idle_delay);
	CHECK(try_suspend() && !gpu.idle_clock);
	/* A last job is cleaned up only now. */
	etnaviv_sched_free_job(&new_job(1)->sched_job);
	CHECK(!gpu.idle_clock);
	CHECK(run_job(1000) && !gpu.idle_clock);
	while (!interrupt())
		sleep_for(1000);
	while (free_jobs())
		;
	CHECK(gpu.idle_clock_ns <= idle_time && gpu.idle_clock_ns > idle_time - 20000);

	/* A GPU with clocks of its own to scale is left alone. */
	reset(1);
	gpu.identity.minor_features2 = chipMinorFeatures2_DYNAMIC_FREQUENCY_SCALING;
	powered = clks[0].on = clks[1].on = clks[2].on = clks[3].on = gpu.awake = front_end = true;
	gpu.state = ETNA_GPU_STATE_RUNNING;
	loaded = scales_loaded;
	etnaviv_gpu_idle_clock(&gpu);
	CHECK(!gpu.idle_clock && scales_loaded == loaded);
#else
	FAIL("no idle clock in this tree");
#endif
}

static void test_idle_off(void)
{
	reset(1);
	etnaviv_idle_clock = false;
	one_job(1000);
	CHECK(fscale() == 64);
	sleep_for(100000);
	one_job(1000);
	CHECK(fscale() == 64 && !idle_time);
}

static void test_stuck(void)
{
	struct seq_file m = { };

	reset(1);
	etnaviv_idle_clock = true;
	one_job(1000);
	CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
	CHECK(!m.stuck && !dev.usage);
#if IDLE_CLOCK
	/* The last job is cleaned up while the front end is watched */
	one_job(1000);
	while_watched = etnaviv_gpu_idle_clock;
	CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
	while_watched = NULL;
	CHECK(!m.stuck && !dev.usage);
#endif
}

/* All at once */
static unsigned int jobs_wanted;

static void body(int self)
{
	struct thermal_cooling_device cooling = { &gpu };
	struct seq_file m = { };

	switch (self) {
	case WORKER:	/* the ordered workqueue: one job is run or freed at a time */
		while (submitted < jobs_wanted || freed < nr_submits) {
			if (rnd(2) && free_jobs())
				continue;
			if (submitted < jobs_wanted && gpu.sched.credit_count.counter < 4 && !rnd(3)) {
				CHECK(run_job(64 * (1 + rnd(200))));
				sleep_for(rnd(4) ? rnd(3) * 1000 : rnd(500) * 1000);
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
				sleep_for(5000);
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
			CHECK(!etnaviv_gpu_debugfs(&gpu, &m));
			if (m.stuck && !seen_stopped)
				FAIL("debugfs calls a running front end stuck");
			m.stuck = seen_stopped = false;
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

static void test_threads(unsigned int runs, bool idle)
{
	unsigned int run, sleeps = 0, rests = 0;
	int i;

	for (run = 1; run <= runs; run++) {
		u64 deadline;

		reset(run);
		etnaviv_idle_clock = idle;
		idle_delay = 20000 + rnd(400) * 1000;
		nr_submits = 0;
		jobs_wanted = 40;
		threaded = true;
		for (i = 0; i < THREADS; i++)
			start(i);
		deadline = 1000000000ull;
		while (alive[WORKER] || alive[KILLER] || alive[THERMAL] || alive[DEBUG] ||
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
		CHECK(idle || !idle_time);
		sleeps += suspends;
#if IDLE_CLOCK
		CHECK(!gpu.awake && !gpu.idle_clock);
		rests += gpu.idle_clock_count;
#endif
	}
	printf("%s: %u schedules, %u jobs, %u sleeps, %u rests\n", test_case, runs, runs * jobs_wanted, sleeps, rests);
	CHECK(sleeps > runs);
	CHECK(!idle || rests > runs * 5);
}

int main(int argc, char **argv)
{
	unsigned int runs = argc > 2 ? atoi(argv[2]) : 400;

	test_case = argv[1];
	if (!strcmp(test_case, "events"))
		test_events();
	else if (!strcmp(test_case, "awake"))
		test_awake();
	else if (!strcmp(test_case, "gating"))
		test_gating();
	else if (!strcmp(test_case, "wait"))
		test_wait();
	else if (!strcmp(test_case, "idle"))
		test_idle();
	else if (!strcmp(test_case, "idle-off"))
		test_idle_off();
	else if (!strcmp(test_case, "stuck"))
		test_stuck();
	else if (!strcmp(test_case, "threads"))
		test_threads(runs, IDLE_CLOCK);
	else if (!strcmp(test_case, "threads-off"))
		test_threads(runs, false);
	else
		return 2;
	printf("%s: ok\n", test_case);
	return 0;
}
