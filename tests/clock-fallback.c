// SPDX-License-Identifier: GPL-2.0-only
/*
 * Runs the start of the patched drivers/clocksource/arm_global_timer.c and its
 * command line option, extracted by test_clock_source.py, against a model of
 * the counter that runs, runs slowly or stands still. The rest of the kernel is
 * a list of the calls it got.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
#define __init
#define __initdata
#define notrace
#define __iomem
#define BIT(n) (1u << (n))
#define GENMASK(h, l) (((~0u) << (l)) & (~0u >> (31 - (h))))
#define FIELD_PREP(mask, value) (((u32)(value) << 8) & (mask))
#define CONFIG_ARM_GT_INITIAL_PRESCALER_VAL 1
#define CONFIG_CLKSRC_ARM_GLOBAL_TIMER_SCHED_CLOCK 1
#define GT_TIME_BITS 32
#define __percpu
#define pr_info(...) ((void)0)
#define pr_warn(...) ((void)0)
#define WARN(condition, ...) ((condition) ? (void)warnings++ : (void)0)
#define early_param(name, fn) static const char *const param_name = name; static int (*const param)(char *) = fn

static u32 regs[8];
static char *gt_base;
static unsigned int reads, every, sched_bits;
static unsigned long gt_target_rate = 498000000, sched_rate, source_rate;
struct clocksource { const char *name; };
static struct clocksource gt_clocksource = { "arm_global_timer" };

static unsigned int warnings;
static char calls[256];

static int called(const char *what, int result)
{
	strcat(strcat(calls, what), " ");
	return result;
}

/* What the driver asks of the rest of the kernel. */
struct device_node { int unused; };
struct clk { int unused; };
struct notifier_block { int (*notifier_call)(void); };
struct clock_event_device { int unused; };
static struct clk clock_line;
static struct clock_event_device events;
static struct notifier_block gt_clk_rate_change_nb;
static struct clock_event_device *gt_evt;
static int gt_ppi;
static int gt_clk_rate_change_cb(void) { return 0; }
static int gt_clockevent_interrupt(void) { return 0; }
static int gt_starting_cpu(void) { return 0; }
static int gt_dying_cpu(void) { return 0; }
#define ARM_CPU_PART_CORTEX_A9 0x4100c090
#define read_cpuid_part() 0x4100c090
#define read_cpuid_id() 0x412fc09a
#define IS_ERR(pointer) (!(pointer))
#define irq_of_parse_and_map(np, index) ((void)(np), 27)
#define of_iomap(np, index) (called("map", 0), (char *)regs)
#define iounmap(at) called("unmap", 0)
#define of_clk_get(np, index) (&clock_line)
#define clk_prepare_enable(clk) called("clock-on", 0)
#define clk_disable_unprepare(clk) called("clock-off", 0)
#define clk_get_rate(clk) 498000000ul
#define clk_notifier_register(clk, block) called("notifier", 0)
#define clk_notifier_unregister(clk, block) called("notifier-back", 0)
#define alloc_percpu(type) (called("alloc", 0), &events)
#define free_percpu(pointer) called("free", 0)
#define request_percpu_irq(irq, handler, name, data) ((void)(handler), called("irq", 0))
#define free_percpu_irq(irq, data) called("irq-back", 0)
#define CPUHP_AP_ARM_GLOBAL_TIMER_STARTING 0
#define cpuhp_setup_state(state, name, up, down) ((void)(up), (void)(down), called("cpus", 0))
#define gt_delay_timer_init() called("delay", 0)

static u32 readl_relaxed(const void *at)
{
	const u32 *reg = at;

	/* The counter only moves while the enable bit is set. */
	if (reg == &regs[0] && ++reads && every && (regs[2] & 1) && reads % every == 0)
		regs[0] += 100;
	return *reg;
}

static void writel(u32 value, void *at)
{
	*(u32 *)at = value;
}

static u64 gt_sched_clock_read(void)
{
	return readl_relaxed(gt_base);
}

static void sched_clock_register(u64 (*read)(void), int bits, unsigned long rate)
{
	(void)read;
	called("sched_clock", 0);
	sched_bits = bits;
	sched_rate = rate;
}

static int clocksource_register_hz(struct clocksource *cs, unsigned long rate)
{
	source_rate = cs == &gt_clocksource ? rate : 1;
	return called("clocksource", 0);
}

#include "clock-under-test.h"

static int failed;

static void check(bool ok, const char *what)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	failed |= !ok;
}

static int start(unsigned int step)
{
	struct device_node np = { 0 };

	memset(regs, 0xff, sizeof(regs));
	calls[0] = 0;
	warnings = reads = sched_bits = 0;
	sched_rate = source_rate = 0;
	every = step;
	return global_timer_of_register(&np);
}

int main(void)
{
	static const char all[] = "map clock-on notifier alloc irq sched_clock clocksource cpus delay ";
	char off[] = "off", on[] = "on", zero[] = "0", bad[] = "maybe";

	check(start(1) == 0 && !strcmp(calls, all) && !warnings, "a running counter becomes the time source");
	check(sched_bits == 32 && sched_rate == 498000000 && source_rate == 498000000 && regs[2] == 1,
	      "with its low word, at its rate");
	check(start(40) == 0 && !strcmp(calls, all), "a slow counter does too");
	check(start(0) == -ENODEV && warnings, "a standing counter is refused, with a warning");
	/* No notifier: taking one back would enable interrupts too early. */
	check(!strcmp(calls, "map clock-on clock-off unmap "), "nothing was registered, and the rest is given back");
	check(regs[2] == 0, "a standing counter is switched off again");
	check(reads > 100 && reads < 100000, "the wait for the first tick ends");

	check(!strcmp(param_name, "arm_global_timer") && gt_wanted, "the counter is wanted by default");
	check(param(NULL) == -EINVAL && gt_wanted, "an empty option changes nothing");
	check(param(bad) == -EINVAL && gt_wanted, "an unknown value changes nothing");
	check(param(off) == 0 && !gt_wanted, "off keeps the other timer");
	check(start(1) == 0 && !calls[0] && !reads && !warnings, "then the counter is not even mapped");
	check(param(on) == 0 && gt_wanted, "on brings the counter back");
	check(param(zero) == 0 && !gt_wanted, "0 means off");
	return failed;
}
