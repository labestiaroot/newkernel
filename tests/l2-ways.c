// SPDX-License-Identifier: GPL-2.0-only
/* Which ways each CPU may fill as real-time, ordinary and idle tasks run. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
#define CPUS 4
#define __iomem
#define __init
#define BIT(n) (1U << (n))
#define GENMASK(high, low) ((~0U >> (31 - (high))) & (~0U << (low)))
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, value) ((v) = (value))
#define DEFINE_PER_CPU(type, name) type name[CPUS]
#define per_cpu(name, cpu) (name)[cpu]
#define __this_cpu_read(name) (name)[this_cpu]
#define smp_processor_id() this_cpu
#define for_each_possible_cpu(cpu) for ((cpu) = 0; (cpu) < CPUS; (cpu)++)
#define pr_info(...) ((void)0)
#define pr_warn(...) (warnings++)

#define L2X0_CACHE_TYPE 0x004
#define L2X0_LOCKDOWN_WAY_D_BASE 0x900
#define L2X0_LOCKDOWN_WAY_I_BASE 0x904
#define L2X0_LOCKDOWN_STRIDE 0x08
#define L2X0_CACHE_ID_PART_MASK (0xf << 6)
#define L2X0_CACHE_ID_PART_L310 (3 << 6)
#define L2X0_CACHE_ID_PART_L220 (2 << 6)
#define L310_CACHE_TYPE_LOCKDOWN_BY_MASTER BIT(26)

enum { THREAD_NOTIFY_FLUSH, THREAD_NOTIFY_EXIT, THREAD_NOTIFY_SWITCH, THREAD_NOTIFY_COPY };
enum { NOTIFY_DONE, NOTIFY_OK };
enum { SYSTEM_BOOTING, SYSTEM_RUNNING };
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
struct thread_info { int unused; };
struct task_struct { struct thread_info info; bool rt, idle; };
struct kernel_param { void *arg; };
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
#define module_param_cb(name, ops, arg, mode) static const struct kernel_param_ops *param = ops
#define MODULE_PARM_DESC(name, text) _Static_assert(sizeof(text) > 1, "description")

static unsigned int this_cpu, writes, warnings;
static int system_state = SYSTEM_BOOTING;
static struct notifier_block *notifier;
static unsigned char regs[0x1000];

static u32 readl_relaxed(const void *at) { u32 v; memcpy(&v, at, sizeof(v)); return v; }
static void writel_relaxed(u32 v, void *at) { memcpy(at, &v, sizeof(v)); writes++; }
static struct task_struct *thread_task(struct thread_info *t) { return (struct task_struct *)t; }
static bool is_idle_task(const struct task_struct *t) { return t->idle; }
static bool rt_or_dl_task(const struct task_struct *t) { return t->rt; }
static void thread_register_notifier(struct notifier_block *n) { assert(!notifier); notifier = n; }
static void thread_unregister_notifier(struct notifier_block *n) { assert(notifier == n); notifier = NULL; }
static int param_get_uint(char *out, const struct kernel_param *kp) { (void)out; (void)kp; return 0; }
static int kstrtouint(const char *text, unsigned int base, unsigned int *out)
{
	char *end;
	unsigned long v = strtoul(text, &end, base);

	if (end == text || (*end && *end != '\n'))
		return -EINVAL;
	*out = v;
	return 0;
}

#include "driver.h"

static struct task_struct audio = { .rt = true }, screen, idle = { .idle = true };

static void run(unsigned int cpu, struct task_struct *next)
{
	this_cpu = cpu;
	if (notifier)
		notifier->notifier_call(notifier, THREAD_NOTIFY_SWITCH, &next->info);
}

static void expect(u32 cpu0, u32 cpu1, u32 cpu2, u32 cpu3)
{
	const u32 want[CPUS] = { cpu0, cpu1, cpu2, cpu3 };

	for (int i = 0; i < CPUS; i++) {
		assert(readl_relaxed(regs + 0x900 + 8 * i) == want[i]);
		assert(readl_relaxed(regs + 0x904 + 8 * i) == want[i]);
	}
}

static void find_cache(u32 part, u32 type, unsigned int ways)
{
	memcpy(regs + L2X0_CACHE_TYPE, &type, sizeof(type));
	l2x0_ways_register(regs, part, ways);
	system_state = SYSTEM_RUNNING;
}

int main(int argc, char **argv)
{
	const u32 l310 = 0x410000c7, by_master = 0x9e340340;
	const char *name = argc > 1 ? argv[1] : "";

	if (!strcmp(name, "default")) {
		find_cache(l310, by_master, 16);
		assert(!notifier && !writes);
		/* Turned on later, it needs no restart. */
		assert(!param->set("8\n", NULL) && notifier && !writes);
		run(0, &screen);
		expect(0xff00, 0, 0, 0);
	} else if (!strcmp(name, "tasks")) {
		assert(!param->set("8", NULL) && !notifier);
		find_cache(l310, by_master, 16);
		for (int period = 0; period < 100; period++) {
			run(1, &audio);
			run(1, &idle);
		}
		assert(!writes);
		run(0, &screen);
		expect(0xff00, 0, 0, 0);
		run(0, &idle);
		run(0, &screen);
		assert(writes == 2);
		/* The screen moves to a helper's CPU, and the helper preempts it. */
		run(2, &screen);
		expect(0xff00, 0, 0xff00, 0);
		run(2, &audio);
		expect(0xff00, 0, 0, 0);
		run(2, &screen);
		expect(0xff00, 0, 0xff00, 0);
		this_cpu = 3;
		for (unsigned long cmd = 0; cmd <= THREAD_NOTIFY_COPY; cmd++)
			if (cmd != THREAD_NOTIFY_SWITCH)
				notifier->notifier_call(notifier, cmd, &screen.info);
		expect(0xff00, 0, 0xff00, 0);
	} else if (!strcmp(name, "change")) {
		assert(!param->set("8", NULL));
		find_cache(l310, by_master, 16);
		run(0, &screen);
		run(3, &screen);
		assert(!param->set("4", NULL));
		run(0, &screen);
		expect(0xfff0, 0, 0, 0xff00);
		assert(param->set("16", NULL) == -EINVAL && param->set("x", NULL) == -EINVAL);
		run(0, &screen);
		expect(0xfff0, 0, 0, 0xff00);
		/* Off reopens every CPU at once, also one that is offline. */
		assert(!param->set("0", NULL) && !notifier);
		expect(0, 0, 0, 0);
		assert(!param->set("4", NULL));
		run(3, &screen);
		expect(0, 0, 0, 0xfff0);
	} else if (!strcmp(name, "limits")) {
		assert(param->set("x", NULL) == -EINVAL);
		assert(!param->set("16", NULL));
		find_cache(l310, by_master, 16);
		assert(warnings == 1 && !notifier && !writes);
		assert(!param->set("15", NULL));
		run(0, &screen);
		expect(0x8000, 0, 0, 0);
	} else if (!strcmp(name, "eight-ways")) {
		assert(!param->set("4", NULL));
		find_cache(l310, by_master, 8);
		run(0, &screen);
		expect(0xf0, 0, 0, 0);
	} else if (!strcmp(name, "one-register") || !strcmp(name, "other-cache")) {
		bool one = !strcmp(name, "one-register");

		assert(!param->set("8", NULL));
		find_cache(one ? l310 : L2X0_CACHE_ID_PART_L220, one ? by_master & ~BIT(26) : by_master, 16);
		assert(!notifier && !writes && !shared_ways);
		assert(param->set("8", NULL) == -ENODEV && !notifier && !shared_ways);
	} else {
		return 2;
	}
	return 0;
}
