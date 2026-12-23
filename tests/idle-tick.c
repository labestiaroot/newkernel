// SPDX-License-Identifier: GPL-2.0-only
/* When one idle period stops the tick, for each nohz_idle_ticks. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __read_mostly
#define __cpuidle
#define core_param(name, var, type, perm)
#define READ_ONCE(x) (x)
#define unlikely(x) (x)
#define WARN_ON_ONCE(x) (x)
#define U64_MAX (~0ULL)
typedef unsigned long long u64;
struct cpuidle_driver { int state_count; };
struct cpuidle_device { u64 forced_idle_latency_limit_ns; };

/* One sleep per letter: t tick, i other interrupt, w wakeup, x tick that wakes. */
static const char *script;
static bool resched, stopped, got_tick, cpu_idle_force_poll;
static unsigned int stops, retained_stopped, sleeps;
static int stopped_at;

static bool need_resched(void) { return resched; }
static bool tick_nohz_tick_stopped(void) { return stopped; }
static bool tick_nohz_idle_got_tick(void)
{
	bool ret = got_tick;

	got_tick = false;
	return ret;
}
static void tick_nohz_idle_stop_tick(void)
{
	if (!stopped) {
		stopped = true;
		stops++;
		stopped_at = (int)sleeps;
	}
}
static void tick_nohz_idle_retain_tick(void) { retained_stopped += stopped; }
static void tick_nohz_idle_enter(void) { got_tick = false; }
static void tick_nohz_idle_exit(void) { stopped = false; }
static void default_idle_call(void)
{
	char c = *script ? *script++ : 'w';

	sleeps++;
	if (c == 't' || c == 'x')
		got_tick = true;
	if (c == 'w' || c == 'x')
		resched = true;
}

static struct cpuidle_device *cpuidle_get_device(void) { return NULL; }
static struct cpuidle_driver *cpuidle_get_cpu_driver(struct cpuidle_device *d) { (void)d; return NULL; }
static bool cpuidle_not_available(struct cpuidle_driver *r, struct cpuidle_device *d) { (void)r; (void)d; return true; }
static bool idle_should_enter_s2idle(void) { return false; }
static int call_cpuidle_s2idle(struct cpuidle_driver *r, struct cpuidle_device *d) { (void)r; (void)d; return 0; }
static int cpuidle_find_deepest_state(struct cpuidle_driver *r, struct cpuidle_device *d, u64 n) { (void)r; (void)d; (void)n; return 0; }
static int call_cpuidle(struct cpuidle_driver *r, struct cpuidle_device *d, int n) { (void)r; (void)d; (void)n; return 0; }
static int cpuidle_select(struct cpuidle_driver *r, struct cpuidle_device *d, bool *s) { (void)r; (void)d; (void)s; return 0; }
static void cpuidle_reflect(struct cpuidle_device *d, int n) { (void)d; (void)n; }
static int smp_processor_id(void) { return 1; }
static bool cpu_is_offline(int cpu) { (void)cpu; return false; }
static bool tick_check_broadcast_expired(void) { return false; }
static bool irqs_disabled(void) { return false; }
#define NOP(name) static void name(void) { }
NOP(rmb) NOP(local_irq_enable) NOP(local_irq_disable) NOP(cpuhp_report_idle_dead) NOP(arch_cpu_idle_dead)
NOP(arch_cpu_idle_enter) NOP(arch_cpu_idle_exit) NOP(rcu_nocb_flush_deferred_wakeup) NOP(tick_nohz_idle_restart_tick)
NOP(cpu_idle_poll) NOP(preempt_set_need_resched) NOP(__current_set_polling) NOP(__current_clr_polling)
NOP(smp_mb__after_atomic) NOP(flush_smp_call_function_queue) NOP(schedule_idle)
static void nohz_run_idle_balance(int cpu) { (void)cpu; }
#define klp_patch_pending(t) false
#define klp_update_patch_state(t) do { } while (0)

#include <idle-loop.h>

/* The sleep that found the tick stopped, counted from 0; -1 for never. */
static void check(unsigned int ticks, const char *sleep, int expected)
{
	/* Twice: a sleep must not inherit the ticks of the one before it. */
	for (int pass = 0; pass < 2; pass++) {
		nohz_idle_ticks = ticks;
		script = sleep;
		resched = false;
		stops = sleeps = retained_stopped = 0;
		stopped_at = -1;
		do_idle();
		if (stopped_at != expected || stops > 1 || retained_stopped || sleeps != strlen(sleep)) {
			fprintf(stderr, "nohz_idle_ticks=%u, sleep \"%s\", pass %d: stopped at %d, expected %d\n",
				ticks, sleep, pass, stopped_at, expected);
			exit(1);
		}
	}
}

int main(void)
{
	if (nohz_idle_ticks != 1) {
		fprintf(stderr, "the default is not the present behaviour\n");
		return 1;
	}
	/* 0 and 1: the sleep after a tick stops it, as in Linux 6.12.120. */
	for (unsigned int n = 0; n < 2; n++) {
		check(n, "w", -1);
		check(n, "iiiw", -1);
		check(n, "x", -1);
		check(n, "tw", 1);
		check(n, "itw", 2);
		check(n, "tiiw", 1);
		check(n, "tttw", 1);
	}
	/* 2: a sleep that sees one tick keeps it, whatever else interrupts. */
	check(2, "w", -1);
	check(2, "tw", -1);
	check(2, "tx", -1);
	check(2, "itiiiw", -1);
	check(2, "ttw", 2);
	check(2, "ttiiw", 2);
	check(2, "tiitiw", 4);
	check(3, "ttw", -1);
	check(3, "tttw", 3);
	check(~0u, "ttttttttw", -1);
	puts("idle tick: PASS");
	return 0;
}
