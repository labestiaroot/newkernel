// SPDX-License-Identifier: GPL-2.0-only
/* Host-only GPC boundary. Register names index synthetic operations. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef uint64_t u64;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define pr_err(...) ((void)0)
#define pr_err_ratelimited(...) ((void)0)
enum { GPC_CNTR, BASE, GPC_PGC_PDNSCR_OFFS, GPC_PGC_CTRL_OFFS, REQUEST_BIT };
enum fault { OK, DELAY_READ, SET_GATE, REQUEST, POLL_READ, TIMEOUT,
	     DISABLE_BEFORE, DISABLE_AFTER, NO_VOTE };

struct generic_pm_domain { const char *name; };
struct regmap {
	enum fault fault;
	int reads, setup, requests, polls;
	bool confirmed;
};
struct regulator { struct regmap *map; int calls, refs; bool early; };
struct imx_pm_domain {
	struct generic_pm_domain base;
	struct regmap *regmap;
	struct regulator *supply;
	unsigned int reg_offs, cntr_pdn_bit, ipg_rate_mhz;
	bool stock_gating, supply_held;
	int supply_error;
	struct imx_pm_domain_stats *stats;
};
#define to_imx_pm_domain(domain) ((struct imx_pm_domain *)(domain))

static u64 ktime_get_ns(void)
{
	static u64 now;

	return now += 1000;
}

static void udelay(unsigned int delay)
{
	assert(delay == 3);
}

static int regmap_read(struct regmap *map, u32 reg, u32 *value)
{
	if (reg == BASE + GPC_PGC_PDNSCR_OFFS) {
		map->reads++;
		*value = 20 | (7 << 8);
		return map->fault == DELAY_READ ? -EIO : 0;
	}
	assert(reg == GPC_CNTR);
	map->polls++;
	*value = BIT(9); /* Another request is always pending. */
	if (map->polls == 1 || map->fault == TIMEOUT)
		*value |= BIT(REQUEST_BIT);
	else if (map->fault == POLL_READ)
		return -ENXIO;
	else
		/* A clear bit without a valid setup and request is not confirmation. */
		map->confirmed = (map->fault == OK || map->fault >= DISABLE_BEFORE) &&
				 map->requests == 1;
	return 0;
}

static int regmap_update_bits(struct regmap *map, u32 reg, u32 mask, u32 value)
{
	assert(mask == value);
	if (reg == BASE + GPC_PGC_CTRL_OFFS) {
		assert(mask == 1 && map->reads == 1);
		map->setup++;
		return map->fault == SET_GATE ? -EPERM : 0;
	}
	assert(reg == GPC_CNTR && mask == BIT(REQUEST_BIT) && map->setup == 1);
	map->requests++;
	return map->fault == REQUEST ? -EBUSY : 0;
}

/* Exercise the driver's poll condition over a bounded sequence of reads. */
#define regmap_read_poll_timeout_atomic(map, reg, val, cond, delay, timeout) ({ \
	int result = -ETIMEDOUT; \
	for (int attempt = 0; attempt < 3; attempt++) { \
		result = regmap_read(map, reg, &(val)); \
		if (result || (cond)) \
			break; \
		result = -ETIMEDOUT; \
	} \
	result; \
})

static int regulator_disable(struct regulator *supply)
{
	supply->calls++;
	supply->early |= !supply->map->confirmed;
	if (supply->map->fault == DISABLE_BEFORE)
		return -EBUSY;
	supply->refs--;
	return supply->map->fault == DISABLE_AFTER ? -EIO : 0;
}

#include <power-off.h>

static int cases, failures, premature, false_off;

static void exercise(enum fault fault, bool stock, bool collect)
{
	static const char *names[] = { "none", "delay-read", "setup", "request", "poll-read",
				       "timeout", "disable-before", "disable-after", "no-vote" };
	static const int errors[] = { 0, -EIO, -EPERM, -EBUSY, -ENXIO, -ETIMEDOUT, 0, 0, 0 };
	struct regmap map = { .fault = fault };
	struct regulator supply = { .map = &map, .refs = fault != NO_VOTE };
	struct imx_pm_domain_stats stats = {
		.on = true, .off_count = 7, .pdn_timeouts = 2, .off_since_ns = 4,
	};
	struct imx_pm_domain pd = {
		.base.name = "PU", .regmap = &map, .supply = &supply, .reg_offs = BASE,
		.cntr_pdn_bit = REQUEST_BIT, .ipg_rate_mhz = 10, .stock_gating = stock,
		.supply_held = stock && fault != NO_VOTE,
		.stats = collect ? &stats : NULL,
	};
	int rc = imx6_pm_domain_power_off(&pd.base);
	int disable_error = fault == DISABLE_BEFORE ? -EBUSY : fault == DISABLE_AFTER ? -EIO : 0;
	bool success = !errors[fault]; /* Isolation succeeds independently of the consumer count. */
	bool polled = stock && (success || fault == POLL_READ || fault == TIMEOUT);
	bool counted = success && collect;

	cases++;
	premature += stock && supply.early;
	false_off += !success && stats.off_count != 7;
	if (rc != errors[fault] || supply.calls != (success && fault != NO_VOTE) ||
	    (stock && supply.early) ||
	    supply.refs != (!success || fault == DISABLE_BEFORE) ||
	    pd.supply_error != disable_error ||
	    (CHECK_LATE && pd.supply_held != (stock && (!success || disable_error))) ||
	    map.reads != 1 || map.setup != (fault != DELAY_READ) ||
	    map.requests != (fault != DELAY_READ && fault != SET_GATE) ||
	    map.polls != (polled ? (fault == TIMEOUT ? 3 : 2) : 0) ||
	    stats.off_count != 7u + counted || stats.on == counted ||
	    (stats.off_since_ns != 4) != counted ||
	    stats.pdn_timeouts != 2u + (collect && fault == TIMEOUT)) {
		fprintf(stderr, "fault=%s tagged=%d stats=%d rc=%d poll=%d disable=%d held=%d off=%llu\n",
			names[fault], stock, collect, rc, map.polls, supply.calls, pd.supply_held,
			(unsigned long long)stats.off_count);
		failures++;
	}
	if (disable_error) {
		/* Even a later confirmed isolation cannot resolve the consumer count. */
		map = (struct regmap){ .fault = OK };
		assert(!imx6_pm_domain_power_off(&pd.base));
		assert(supply.calls == 1 && supply.refs == (fault == DISABLE_BEFORE));
		assert(pd.supply_held && pd.supply_error == disable_error);
	}
}

int main(void)
{
	for (int fault = OK; fault <= (CHECK_LATE ? NO_VOTE : TIMEOUT); fault++) {
		exercise(fault, true, true);
		exercise(fault, true, false);
	}
	exercise(OK, false, false); /* Legacy domains retain the delay-only path. */
	fprintf(failures ? stderr : stdout,
		"PU shutdown: %d cases, %d failures, %d premature disables, %d false off counts\n",
		cases, failures, premature, false_off);
	return failures != 0;
}
