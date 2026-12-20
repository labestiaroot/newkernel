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
#define regmap_update_bits(...) ((void)0)
#define regmap_read_poll_timeout(map, reg, val, cond, delay, timeout) \
	((val) = 0, (cond) ? 0 : -ETIMEDOUT)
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
	bool early_file;
} seen;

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
	return reg->error;
}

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

static void clk_prepare_enable(struct clk *clk)
{
	assert(clk->refs == 1 && !clk->enabled);
	clk->enabled++;
	clk->pulses++;
}

static void clk_disable_unprepare(struct clk *clk)
{
	assert(clk->enabled == 1);
	clk->enabled--;
}

#define devm_kzalloc(dev, size, flags) ((dev)->of_node->no_stats ? NULL : &stats)
#define pm_genpd_init(...) (++seen.init)
#define pm_genpd_remove(...) (--seen.init)
#define of_genpd_del_provider(...) (--seen.providers)
#define device_link_add(...) (++seen.links)
#define debugfs_create_file(name, mode, parent, domain, ops) do { \
	assert(!strcmp(name, "pioneer_PU_stats") && (domain)->stats); \
	seen.files++; \
	seen.early_file = !seen.providers; \
} while (0)

static int of_genpd_add_provider_simple(struct device_node *node, struct generic_pm_domain *pd)
{
	assert(seen.init == 1 && !strcmp(pd->name, "PU"));
	seen.registrations++;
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
	assert(!seen.init && !seen.providers);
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

int main(void)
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
	return 0;
}
