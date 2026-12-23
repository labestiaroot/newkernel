// SPDX-License-Identifier: GPL-2.0-only
/*
 * Runs gt_clocksource_init() and the command line option of the patched
 * drivers/clocksource/arm_global_timer.c, extracted by test_clock_source.py,
 * against a model of the counter that runs, runs slowly or stands still.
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
#define early_param(name, fn) static const char *const param_name = name; static int (*const param)(char *) = fn

static u32 regs[8];
static u32 *gt_base_words = regs;
#define gt_base ((char *)gt_base_words)
static unsigned int reads, every, sched_bits;
static unsigned long gt_target_rate = 498000000, sched_rate, source_rate;
struct clocksource { const char *name; };
static struct clocksource gt_clocksource = { "arm_global_timer" };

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
	sched_bits = bits;
	sched_rate = rate;
}

static int clocksource_register_hz(struct clocksource *cs, unsigned long rate)
{
	source_rate = cs == &gt_clocksource ? rate : 1;
	return 0;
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
	memset(regs, 0xff, sizeof(regs));
	reads = sched_bits = 0;
	sched_rate = source_rate = 0;
	every = step;
	return gt_clocksource_init();
}

int main(void)
{
	char off[] = "off", on[] = "on", zero[] = "0", bad[] = "maybe";

	check(start(1) == 0 && sched_bits == 32 && sched_rate == 498000000 && source_rate == 498000000 && regs[2] == 1,
	      "a running counter becomes the time source");
	check(start(40) == 0 && sched_rate && source_rate, "a slow counter does too");
	check(start(0) == -ENODEV, "a standing counter is refused");
	check(!sched_rate && !source_rate, "nothing uses a standing counter");
	check(regs[2] == 0, "a standing counter is switched off again");
	check(reads > 100 && reads < 100000, "the wait for the first tick ends");

	check(!strcmp(param_name, "arm_global_timer") && gt_wanted, "the counter is wanted by default");
	check(param(NULL) == -EINVAL && gt_wanted, "an empty option changes nothing");
	check(param(bad) == -EINVAL && gt_wanted, "an unknown value changes nothing");
	check(param(off) == 0 && !gt_wanted, "off keeps the other timer");
	check(param(on) == 0 && gt_wanted, "on brings the counter back");
	check(param(zero) == 0 && !gt_wanted, "0 means off");
	return failed;
}
