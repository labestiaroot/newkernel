// SPDX-License-Identifier: GPL-2.0-only
/* The real start, stop and sysctl code of the fair server against a model of four run queues. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef uint64_t u64;
typedef int64_t kernel_loff_t;
#define loff_t kernel_loff_t
#define CPUS 4
#define NSEC_PER_MSEC 1000000ull
#define EINVAL 22
#define EBUSY 16
#define ENQUEUE_WAKEUP 1
#define DEQUEUE_SLEEP 2
#define unlikely(x) (x)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d, step %u: %s\n", __LINE__, step, #x); exit(1); } } while (0)
#define WARN_ON_ONCE(x) ({ bool bad_ = (x); CHECK(!bad_ && "kernel warning"); bad_; })

struct rq;
struct sched_dl_entity {
	struct rq *rq;
	u64 dl_runtime, dl_period;
	unsigned int dl_server, dl_defer, dl_server_active, dl_defer_armed, dl_throttled, dl_defer_idle, dl_timer;
	bool queued;
};
struct sched_class { void (*update_curr)(struct rq *rq); };
struct task_struct { const struct sched_class *sched_class; int dl; };
struct rq {
	int cpu;
	bool locked, clock_new, online, resched;
	struct task_struct *curr;
	struct sched_dl_entity fair_server;
	struct { unsigned int h_nr_queued; } cfs;
};
struct ctl_table { int *data; };

static unsigned int step;
static struct rq rqs[CPUS];
static int sysctl_sched_rt_period = 1000000, sysctl_sched_rt_runtime = 950000;
static int validate_result, handler_locked, during_write, domains_rebuilt;

static void nothing(struct rq *rq) { CHECK(rq->locked && rq->clock_new); }
static const struct sched_class some_class = { nothing };
static struct task_struct some_task = { &some_class, 0 };

static struct rq *cpu_rq(int cpu) { return &rqs[cpu]; }
static int cpu_of(struct rq *rq) { return rq->cpu; }
static bool cpu_online(int cpu) { return rqs[cpu].online; }
#define for_each_possible_cpu(cpu) for ((cpu) = 0; (cpu) < CPUS; (cpu)++)

static void wake_a_fair_task(int cpu);
static __attribute__((unused)) void lock_rq(struct rq *rq)
{
	/* Another CPU can enqueue its first fair task up to this moment. */
	if (during_write && rand() % 3 == 0)
		wake_a_fair_task(rand() % CPUS);
	CHECK(!rq->locked);
	rq->locked = true;
	rq->clock_new = false;
}
static void unlock_rq(struct rq **rq) { CHECK((*rq)->locked); (*rq)->locked = false; }
#define guard(kind) struct rq *held_ __attribute__((cleanup(unlock_rq), unused)) = kind##_
#define rq_lock_irqsave_(rq) ({ lock_rq(rq); (rq); })
static __attribute__((unused)) void update_rq_clock(struct rq *rq) { CHECK(rq->locked); rq->clock_new = true; }
static void resched_curr(struct rq *rq) { CHECK(rq->locked); rq->resched = true; }

static bool dl_server(struct sched_dl_entity *se) { return se->dl_server; }
static int dl_task(struct task_struct *p) { (void)p; return 0; }
static bool dl_entity_preempt(struct sched_dl_entity *a, int *b) { (void)a; (void)b; return true; }
static int dl_server_apply_params(struct sched_dl_entity *se, u64 runtime, u64 period, bool init)
{
	CHECK(init);
	se->dl_runtime = runtime;
	se->dl_period = period;
	return 0;
}
static void setup_new_dl_entity(struct sched_dl_entity *se) { (void)se; }
static void enqueue_dl_entity(struct sched_dl_entity *se, int flags)
{
	CHECK(se->rq->locked && se->rq->clock_new && !se->queued && flags == ENQUEUE_WAKEUP);
	/* A deferred server waits with its timer armed. */
	se->queued = true;
	se->dl_timer = se->dl_defer_armed = se->dl_throttled = 1;
}
static void dequeue_dl_entity(struct sched_dl_entity *se, int flags)
{
	CHECK(se->rq->locked && se->rq->clock_new && se->queued && flags == DEQUEUE_SLEEP);
	se->queued = false;
}
static int hrtimer_try_to_cancel(unsigned int *timer) { *timer = 0; return 0; }

static int locked_mutex_;
#define DEFINE_MUTEX(name) int name
static void mutex_lock(int *m) { CHECK(!locked_mutex_); locked_mutex_ = 1; handler_locked = 1; (void)m; }
static void mutex_unlock(int *m) { CHECK(locked_mutex_); locked_mutex_ = 0; (void)m; }
static int proc_dointvec_minmax(const struct ctl_table *table, int write, void *buffer, size_t *lenp, loff_t *ppos)
{
	(void)lenp; (void)ppos;
	if (write)
		*table->data = *(int *)buffer;
	else
		*(int *)buffer = *table->data;
	during_write = write;
	return 0;
}
static int sched_rt_global_validate(void) { if (rand() % 2) wake_a_fair_task(rand() % CPUS); return validate_result == 1 ? -EINVAL : 0; }
static int sched_dl_global_validate(void) { if (rand() % 2) wake_a_fair_task(rand() % CPUS); return validate_result == 2 ? -EBUSY : 0; }
static int sched_rt_global_constraints(void) { return 0; }
static void sched_rt_do_global(void) { }
static void sched_dl_do_global(void) { }
static void rebuild_sched_domains(void) { CHECK(!locked_mutex_); domains_rebuilt++; }

#include "server-under-test.h"

static void wake_a_fair_task(int cpu)
{
	struct rq *rq = &rqs[cpu];

	if (rq->locked || !rq->online)
		return;
	rq->locked = rq->clock_new = true;
	if (!rq->cfs.h_nr_queued++)
		dl_server_start(&rq->fair_server);
	rq->locked = false;
}

static void check_all(void)
{
	for (int cpu = 0; cpu < CPUS; cpu++) {
		struct rq *rq = &rqs[cpu];
		struct sched_dl_entity *se = &rq->fair_server;

		CHECK(!rq->locked);
		CHECK(se->queued == se->dl_server_active);
		if (sysctl_sched_rt_runtime < 0)
			CHECK(!se->dl_server_active && !se->dl_timer && !se->dl_throttled);
		else if (rq->online && rq->cfs.h_nr_queued)
			CHECK(se->dl_server_active && se->dl_timer);
		if (!rq->online)
			CHECK(!se->dl_server_active);
	}
}

static int set_limit(int value, int result)
{
	struct ctl_table table = { &sysctl_sched_rt_runtime };
	size_t len = 1;
	loff_t pos = 0;
	int ret;

	validate_result = result;
	ret = sched_rt_handler(&table, 1, &value, &len, &pos);
	during_write = 0;
	return ret;
}

int main(void)
{
	unsigned int stopped = 0, started = 0, undone = 0, reads = 0;

	srand(1);
	for (int cpu = 0; cpu < CPUS; cpu++)
		rqs[cpu] = (struct rq){ .cpu = cpu, .online = true, .curr = &some_task, .fair_server.rq = &rqs[cpu] };

	for (step = 1; step <= 200000; step++) {
		struct rq *rq = &rqs[rand() % CPUS];
		bool was[CPUS];
		int old = sysctl_sched_rt_runtime, value, result, ret;

		for (int cpu = 0; cpu < CPUS; cpu++) {
			was[cpu] = rqs[cpu].fair_server.dl_server_active;
			rqs[cpu].resched = false;
		}
		switch (rand() % 8) {
		case 0: case 1: case 2:
			wake_a_fair_task(rq->cpu);
			break;
		case 3: case 4:
			/* The last fair task sleeps. The server stops later, or not at all. */
			rq->cfs.h_nr_queued = 0;
			if (rand() % 2 && rq->fair_server.dl_server_active) {
				rq->locked = rq->clock_new = true;
				dl_server_stop(&rq->fair_server);
				rq->locked = false;
			}
			break;
		case 5:
			/* A CPU leaves with its server stopped, as set_rq_offline() does, or comes back. */
			if (rq->online && rq->fair_server.dl_server_active) {
				rq->locked = rq->clock_new = true;
				dl_server_stop(&rq->fair_server);
				rq->locked = false;
			}
			rq->online = !rq->online;
			/* Tasks can still wait on a CPU that has just left. */
			rq->cfs.h_nr_queued = !rq->online && rand() % 2;
			break;
		case 6: {
			struct ctl_table table = { &sysctl_sched_rt_runtime };
			size_t len = 1;
			loff_t pos = 0;

			CHECK(!sched_rt_handler(&table, 0, &value, &len, &pos));
			CHECK(value == old && old == sysctl_sched_rt_runtime);
			for (int cpu = 0; cpu < CPUS; cpu++)
				CHECK(was[cpu] == rqs[cpu].fair_server.dl_server_active);
			reads++;
			break;
		}
		case 7:
			value = rand() % 2 ? -1 : 900000 + rand() % 50000;
			result = rand() % 4 ? 0 : 1 + rand() % 2;
			ret = set_limit(value, result);
			CHECK(!ret == !result);
			CHECK(sysctl_sched_rt_runtime == (result ? old : value));
			undone += !!result;
			for (int cpu = 0; cpu < CPUS; cpu++) {
				bool is = rqs[cpu].fair_server.dl_server_active;

				/* A task the server had put first must make room now. */
				if (was[cpu] && !is) {
					CHECK(rqs[cpu].resched);
					stopped++;
				}
				if (!was[cpu] && is) {
					CHECK(rqs[cpu].cfs.h_nr_queued);
					started++;
				}
			}
			break;
		}
		check_all();
	}
	CHECK(stopped > 1000 && started > 1000 && undone > 1000 && reads > 1000 && handler_locked && domains_rebuilt);
	printf("fair server: 200000 steps, %u stopped and %u started by the limit, %u refused writes: pass\n", stopped, started, undone);
	return 0;
}
