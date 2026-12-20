// SPDX-License-Identifier: GPL-2.0-only
/* Exercise real GPC probe, initial power-on and removal with host boundaries. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
typedef uint32_t u32;
#define EPROBE_DEFER 517
#define BIT(n) (1u << (n))
#define PTR_ERR(p) ((intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define ERR_PTR(err) ((void *)(intptr_t)(err))
#define pr_err(...) ((void)0)
#define dev_err(...) ((void)0)
#define IS_ENABLED(option) 1
#define to_imx_pm_domain(base) ((struct imx_pm_domain *)(base))
#define usleep_range(...) ((void)0)
#define ktime_get_ns() (++now)

struct generic_pm_domain {
	const char *name;
	int (*power_on)(struct generic_pm_domain *);
};
struct device_node {
	bool stock, no_stats;
	int count, bad_index, lookup_error, supply_error, enable_error, provider_error;
};
struct device { struct device_node *of_node; void *platform_data; };
struct platform_device { struct device dev; };
struct regulator { int error; };
struct clk { int refs, enabled, pulses; };

static u64 now;
static struct regulator supply;
static struct clk clocks[8]; /* Include one beyond the driver limit. */
static struct {
	int lookups, enables, init, registrations, providers, files, links;
	int injected, unpaired, bad_remove, regulator_refs, poll;
	u32 request;
	bool early_file;
} seen;

/* Synthetic register identifiers. No hardware access or elapsed-time model. */
struct regmap;
enum { GPC_CNTR, GPC_PGC_CTRL_OFFS };
enum fault { NONE, RESET_CLK, GATE, REQUEST, TIMEOUT, READ_ERROR, GENPD, PROVIDER };
static enum fault fault;
static int bad_clock;

static int inject(int error)
{
	assert(!seen.injected);
	seen.injected = error;
	return error;
}

static int regmap_update_bits(struct regmap *map, u32 reg, u32 mask, u32 value)
{
	(void)map;
	assert(mask == value);
	if (reg == GPC_PGC_CTRL_OFFS)
		return fault == GATE ? inject(-EIO) : 0;
	assert(reg == GPC_CNTR);
	if (fault == REQUEST)
		return inject(-EIO);
	seen.request = value;
	return 0;
}

/* Observe the actual request predicate over busy and cleared samples. */
#define regmap_read_poll_timeout(map, reg, val, cond, delay, timeout) ({ \
	assert((reg) == GPC_CNTR); \
	(val) = seen.request; \
	if (fault == READ_ERROR) \
		seen.poll = inject(-EIO); \
	else { \
		if (!(cond) && fault != TIMEOUT) \
			(val) = 0; \
		seen.poll = (cond) ? 0 : inject(-ETIMEDOUT); \
	} \
	seen.poll; \
})

static bool of_property_read_bool(struct device_node *node, const char *key)
{
	assert(!strcmp(key, "pioneer,stock-gating"));
	return node->stock;
}

static struct regulator *devm_regulator_get_optional(struct device *dev, const char *name)
{
	struct device_node *node = dev->of_node;

	assert(!strcmp(name, "power"));
	supply.error = node->enable_error;
	return node->supply_error ? ERR_PTR(node->supply_error) : &supply;
}

static int regulator_enable(struct regulator *reg)
{
	assert(reg == &supply);
	seen.enables++;
	if (!reg->error)
		seen.regulator_refs++;
	return reg->error;
}

#define regulator_disable(reg) ({ assert((reg) == &supply); seen.regulator_refs--; 0; })

#define of_count_phandle_with_args(node, list, cells) \
	(assert(!strcmp(list, "clocks") && !strcmp(cells, "#clock-cells")), (node)->count)

static struct clk *of_clk_get(struct device_node *node, int i)
{
	seen.lookups++;
	if (node->lookup_error && i == node->bad_index)
		return ERR_PTR(node->lookup_error);
	if (i >= node->count)
		return ERR_PTR(-ENOENT);
	assert(i >= 0 && i < 8 && !clocks[i].refs);
	clocks[i].refs++;
	return &clocks[i];
}

static void clk_put(struct clk *clk)
{
	assert(clk->refs == 1 && !clk->enabled);
	clk->refs--;
}

static int clk_prepare_enable(struct clk *clk)
{
	assert(clk->refs == 1 && !clk->enabled);
	if (fault == RESET_CLK && clk == &clocks[bad_clock])
		return inject(-EIO);
	clk->enabled++;
	clk->pulses++;
	return 0;
}

static void clk_disable_unprepare(struct clk *clk)
{
	if (fault != NONE && !clk->enabled) {
		seen.unpaired++;
		return;
	}
	assert(clk->enabled == 1);
	clk->enabled--;
}

#define devm_kzalloc(dev, size, flags) ((dev)->of_node->no_stats ? NULL : &stats)
#define of_genpd_del_provider(...) (--seen.providers)
#define device_link_add(...) (++seen.links)
#define debugfs_create_file(name, mode, parent, domain, ops) do { \
	assert(!strcmp(name, "pioneer_PU_stats") && (domain)->stats); \
	seen.files++; \
	seen.early_file = !seen.providers; \
} while (0)

static int pm_genpd_init(struct generic_pm_domain *pd, void *gov, bool off)
{
	assert(pd && !gov && !off && !seen.init);
	/* Synthetic API failure. PU already provides its own default state. */
	if (fault == GENPD)
		return inject(-ENOMEM);
	seen.init++;
	return 0;
}

static int pm_genpd_remove(struct generic_pm_domain *pd)
{
	assert(pd && !seen.providers);
	if (!seen.init) {
		seen.bad_remove++;
		return -EINVAL;
	}
	seen.init--;
	return 0;
}

static int of_genpd_add_provider_simple(struct device_node *node, struct generic_pm_domain *pd)
{
	assert((fault != NONE || seen.init == 1) && !strcmp(pd->name, "PU"));
	seen.registrations++;
	/* Linux rejects a domain missing from the initialized domain list. */
	if (!seen.init)
		return -EINVAL;
	if (fault == PROVIDER)
		return inject(-EBUSY);
	if (node->provider_error)
		return node->provider_error;
	seen.providers++;
	return 0;
}

extern struct imx_pm_domain_stats stats;
#include <probe.h>
struct imx_pm_domain_stats stats;

static int cases, retries, published_faults, leaked_clocks;

static void attempt(struct platform_device *pdev, int expected, int active_clocks)
{
	struct imx_pm_domain *pd = pdev->dev.platform_data;
	struct device_node *dt = pdev->dev.of_node;
	bool enabled = !expected || dt->enable_error || dt->provider_error;
	bool powered = enabled && !dt->enable_error;
	bool provider_attempt = !expected || dt->provider_error;
	bool file = dt->stock && !dt->no_stats && (!expected || (BASELINE && dt->provider_error));
	int rc, leaked = 0;

	cases++;
	memset(&seen, 0, sizeof(seen));
	memset(&stats, 0, sizeof(stats));
	rc = imx_pgc_power_domain_probe(pdev);
	if (rc != expected) {
		fprintf(stderr, "probe %d: got %d expected %d, providers=%d files=%d\n",
			cases, rc, expected, seen.providers, seen.files);
		exit(1);
	}
	assert(seen.enables == (enabled && !dt->supply_error));
	assert(seen.registrations == provider_attempt);
	assert(seen.init == !rc && seen.providers == !rc && seen.links == !rc);
	assert(seen.files == file && seen.early_file == (BASELINE && file));
	if (dt->stock && !BASELINE) {
		int expected_gets = dt->lookup_error ? dt->bad_index + 1 : dt->count;

		if (dt->supply_error || dt->count <= 0 || dt->count > GPC_CLK_MAX)
			expected_gets = 0;
		assert(seen.lookups == expected_gets);
	}
	if (!rc) {
		assert(pd->stock_gating == dt->stock && pd->num_clks == active_clocks);
		assert(stats.on_count == (file && powered));
		if (dt->stock && (dt->count <= 0 || dt->lookup_error ||
				  dt->supply_error || dt->enable_error))
			published_faults++;
		imx_pgc_power_domain_remove(pdev);
	}
	assert(!seen.init && !seen.providers && !seen.bad_remove);
	for (int i = 0; i < 8; i++) {
		assert(!clocks[i].enabled);
		assert(clocks[i].pulses == (powered && i < active_clocks));
		leaked += clocks[i].refs;
	}
	assert(leaked == (BASELINE && dt->count > GPC_CLK_MAX));
	leaked_clocks += leaked;
	memset(clocks, 0, sizeof(clocks));
}

static void exercise(struct device_node dt, int error, int active_clocks)
{
	struct imx_pm_domain pd = { .base = { "PU", imx6_pm_domain_power_on } };
	struct platform_device pdev = { .dev = { &dt, &pd } };

	attempt(&pdev, error, active_clocks);
	if (error && dt.stock && !dt.provider_error) {
		/* Retry on the same platform data after the dependency recovers. */
		dt = (struct device_node){ .stock = true, .count = 6 };
		attempt(&pdev, 0, 6);
		retries++;
	}
}

static void diagnose(enum fault site, int index)
{
	static const char *names[] = { "control", "reset-clk", "gate", "request",
				       "timeout", "poll-read", "genpd-init", "provider" };
	struct device_node dt = { .stock = true, .count = 6 };
	struct imx_pm_domain pd = { .base = { "PU", imx6_pm_domain_power_on } };
	struct platform_device pdev = { .dev = { &dt, &pd } };

	memset(&seen, 0, sizeof(seen));
	memset(&stats, 0, sizeof(stats));
	memset(clocks, 0, sizeof(clocks));
	fault = site;
	bad_clock = index;
	int rc = imx_pgc_power_domain_probe(&pdev);
	assert(!!seen.injected == (site != NONE));
	/* Snapshot at probe return. A live provider normally owns one enable. */
	printf("late=%s clk=%d injected=%d rc=%d poll=%d provider_attempts=%d published=%d "
	       "stats_on=%d files=%d unpaired_disable=%d bad_remove=%d regulator_refs=%d\n",
	       names[site], index, seen.injected, rc, seen.poll, seen.registrations, seen.providers,
	       stats.on, seen.files, seen.unpaired, seen.bad_remove, seen.regulator_refs);
}

int main(int argc, char **argv)
{
	const int errors[] = { -EPROBE_DEFER, -ENOENT, -EIO };

	for (int i = 0; i < 6; i++) {
		for (size_t e = 0; e < sizeof(errors) / sizeof(errors[0]); e++)
			exercise((struct device_node){ .stock = true, .count = 6,
				 .bad_index = i, .lookup_error = errors[e] },
				 BASELINE ? 0 : errors[e], BASELINE ? i : 0);
	}
	exercise((struct device_node){ .stock = true, .count = 6 }, 0, 6);
	exercise((struct device_node){ .stock = true, .count = 6, .no_stats = true }, 0, 6);
	exercise((struct device_node){ .stock = true, .count = -ENOENT }, BASELINE ? 0 : -ENOENT, 0);
	exercise((struct device_node){ .stock = true, .count = -EINVAL }, BASELINE ? 0 : -EINVAL, 0);
	exercise((struct device_node){ .stock = true, .count = 0 }, BASELINE ? 0 : -EINVAL, 0);
	exercise((struct device_node){ .stock = true, .count = 8 }, -EINVAL, 0);
	exercise((struct device_node){ .stock = true, .count = 6,
		  .supply_error = -ENODEV }, BASELINE ? 0 : -ENODEV, BASELINE ? 6 : 0);
	exercise((struct device_node){ .stock = true, .count = 6,
		  .supply_error = -EPROBE_DEFER }, -EPROBE_DEFER, 0);
	for (int i = 0; i < 2; i++)
		exercise((struct device_node){ .stock = true, .count = 6, .no_stats = i,
			  .enable_error = -EIO }, BASELINE ? 0 : -EIO, 6);
	exercise((struct device_node){ .stock = true, .count = 6,
		  .provider_error = -EBUSY }, -EBUSY, 6);

	/* Other boards retain optional supply and end-of-list behavior. */
	exercise((struct device_node){ .supply_error = -ENODEV }, 0, 0);
	exercise((struct device_node){ .count = 6, .bad_index = 2,
		  .lookup_error = -EPROBE_DEFER }, 0, 2);
	exercise((struct device_node){ .count = 6, .enable_error = -EIO }, 0, 6);
	exercise((struct device_node){ .count = 8 }, -EINVAL, 0);
	printf("PU probe: cases=%d retries=%d faulty_stock_providers=%d leaked_clocks=%d\n",
	       cases, retries, published_faults, leaked_clocks);
	if (argc == 2 && !strcmp(argv[1], "--diagnose-late")) {
		diagnose(NONE, -1);
		for (int i = 0; i < 6; i++)
			diagnose(RESET_CLK, i);
		for (enum fault site = GATE; site <= PROVIDER; site++)
			diagnose(site, -1);
	}
	return 0;
}
