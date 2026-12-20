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
#define GENPD_FLAG_ALWAYS_ON BIT(0)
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
	int (*power_off)(struct generic_pm_domain *);
	unsigned int flags;
};
struct device_node {
	bool stock, no_stats;
	int count, bad_index, lookup_error, supply_error, enable_error, provider_error;
};
struct device { struct device_node *of_node; void *platform_data; };
struct platform_device { struct device dev; };
struct regulator { int error; };
struct clk { int refs, enabled, pulses; };
struct dentry { const void *owner; };

static u64 now;
static struct regulator supply;
static struct clk clocks[8]; /* Include one beyond the driver limit. */
static struct {
	int lookups, enables, init, registrations, providers, files, links;
	int injected, unpaired, bad_remove, regulator_refs, poll;
	int gets, puts, sibling, writes, polls, init_calls, off_calls;
	int disables, disable_error;
	struct dentry entry;
	u32 request;
	bool early_file, shutting_down, off_timeout;
} seen;

/* Synthetic register identifiers. No hardware access or elapsed-time model. */
struct regmap;
enum { GPC_CNTR, GPC_PGC_CTRL_OFFS, GPC_PGC_PDNSCR_OFFS };
enum { OTHER_REQUESTS = BIT(2) | BIT(9) };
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
	seen.writes++;
	if (reg == GPC_PGC_CTRL_OFFS)
		return fault == GATE ? inject(-EIO) : 0;
	assert(reg == GPC_CNTR && mask == (seen.shutting_down ? BIT(0) : BIT(1)));
	if (fault == REQUEST)
		return inject(-EIO);
	seen.request = value;
	return 0;
}

/* Observe the actual request predicate over busy and cleared samples. */
#define regmap_read_poll_timeout(map, reg, val, cond, delay, timeout) ({ \
	assert((reg) == GPC_CNTR); \
	seen.polls++; \
	(val) = seen.request | OTHER_REQUESTS; \
	if (fault == READ_ERROR) \
		seen.poll = inject(-EIO); \
	else { \
		if (!(cond) && fault != TIMEOUT) \
			(val) = OTHER_REQUESTS; \
		seen.poll = (cond) ? 0 : inject(-ETIMEDOUT); \
		if (!seen.poll) \
			seen.request = 0; \
	} \
	seen.poll; \
})

static bool of_property_read_bool(struct device_node *node, const char *key)
{
	assert(!strcmp(key, "pioneer,stock-gating"));
	return node->stock;
}

static struct regulator *get_supply(struct device *dev, const char *name, bool managed)
{
	struct device_node *node = dev->of_node;

	assert(!strcmp(name, "power"));
	if (CHECK_LATE)
		assert(managed != node->stock);
	if (!managed && !node->supply_error) {
		assert(seen.gets == seen.puts);
		seen.gets++;
	}
	supply.error = node->enable_error;
	return node->supply_error ? ERR_PTR(node->supply_error) : &supply;
}

#define devm_regulator_get_optional(dev, name) get_supply(dev, name, true)
#define regulator_get_optional(dev, name) get_supply(dev, name, false)
#define regulator_put(reg) do { \
	assert((reg) == &supply && seen.gets == seen.puts + 1); \
	assert(seen.regulator_refs == seen.sibling); \
	seen.puts++; \
} while (0)

static int regulator_enable(struct regulator *reg)
{
	assert(reg == &supply);
	seen.enables++;
	if (!reg->error)
		seen.regulator_refs++;
	return reg->error;
}

#if CHECK_LATE
#define pr_err_ratelimited(...) ((void)0)
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define udelay(delay) assert((delay) == 1)

static int regmap_read(struct regmap *map, u32 reg, u32 *value)
{
	(void)map;
	assert(reg == GPC_PGC_PDNSCR_OFFS && !seen.request && !seen.shutting_down);
	if (fault != NONE)
		assert(!seen.providers && !seen.init);
	seen.shutting_down = true;
	seen.off_calls++;
	*value = 4;
	return 0;
}

/* Leave just PDN stuck on timeout. PUP already cleared before rollback. */
#define regmap_read_poll_timeout_atomic(map, reg, val, cond, delay, timeout) ({ \
	assert((reg) == GPC_CNTR && seen.request == BIT(0)); \
	(val) = seen.request | OTHER_REQUESTS; \
	assert(!(cond)); \
	if (!seen.off_timeout) \
		seen.request = 0; \
	(val) = seen.request | OTHER_REQUESTS; \
	seen.shutting_down = false; \
	(cond) ? 0 : -ETIMEDOUT; \
})

static int regulator_disable(struct regulator *reg)
{
	assert(reg == &supply && seen.regulator_refs > seen.sibling);
	assert(!seen.request && !seen.shutting_down);
	seen.disables++;
	if (seen.disable_error != -EBUSY)
		seen.regulator_refs--;
	return seen.disable_error;
}
#endif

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

static struct dentry *create_stats(const char *name, const void *owner, const void *stats)
{
	assert(!strcmp(name, "pioneer_PU_stats") && stats && !seen.files);
	seen.files++;
	seen.entry.owner = owner;
	seen.early_file = !seen.providers;
	return &seen.entry;
}

#define debugfs_create_file(name, mode, parent, domain, ops) \
	create_stats(name, domain, (domain)->stats)
#define debugfs_remove(file) do { \
	struct dentry *removed = (file); \
	if (removed && !IS_ERR(removed)) { \
		assert(removed == &seen.entry && seen.files == 1); \
		seen.files--; \
	} \
} while (0)

static int pm_genpd_init(struct generic_pm_domain *pd, void *gov, bool off)
{
	assert(pd && !gov && !off && !seen.init);
	seen.init_calls++;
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
		assert(!CHECK_LATE || !seen.files);
	}
	assert(!seen.init && !seen.providers && !seen.bad_remove);
	if (CHECK_LATE && dt->stock)
		assert(seen.gets - seen.puts == seen.regulator_refs);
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
	struct imx_pm_domain pd = { .base = { .name = "PU", .power_on = imx6_pm_domain_power_on } };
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
	struct imx_pm_domain pd = { .base = { .name = "PU", .power_on = imx6_pm_domain_power_on } };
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

#if CHECK_LATE
enum cleanup { ISOLATE, OFF_TIMEOUT, ALWAYS_ON, NO_OFF, DISABLE_BEFORE, DISABLE_AFTER };

static void check_released(int prefix)
{
	assert(!seen.unpaired && !seen.bad_remove && !seen.init && !seen.providers);
	for (int i = 0; i < 8; i++) {
		assert(!clocks[i].refs && !clocks[i].enabled);
		assert(clocks[i].pulses == (i < prefix));
	}
}

static void check_blocked(struct platform_device *pdev)
{
	struct imx_pm_domain *pd = pdev->dev.platform_data;
	struct device_node *dt = pdev->dev.of_node;
	int error = seen.disable_error;
	int refs = seen.regulator_refs;

	/* The regulator might have dropped our vote before reporting the error. */
	assert(seen.disables == 1 && pd->supply_error == error);
	assert(refs == seen.sibling + (error == -EBUSY));
	fault = NONE;
	seen.disable_error = 0;
	assert(pd->base.power_on(&pd->base) == error);
	dt->lookup_error = -EPROBE_DEFER;
	assert(imx_pgc_power_domain_probe(pdev) == error);
	dt->lookup_error = 0;
	assert(imx_pgc_power_domain_probe(pdev) == error);
	assert(pd->supply_held && pd->supply_error == error && pd->supply == &supply);
	assert(seen.gets == 1 && !seen.puts && seen.enables == 1 && seen.disables == 1);
	assert(seen.regulator_refs == refs && seen.lookups == 6 && seen.off_calls == 1);
	assert(seen.polls == 1 && seen.writes == 4 && !seen.files && !seen.links);
	check_released(6);
}

static void check_retry(enum fault site, int index, enum cleanup cleanup, bool no_stats)
{
	struct device_node dt = { .stock = true, .count = 6, .no_stats = no_stats };
	struct imx_pm_domain pd = { .base = {
		.name = "PU", .power_on = imx6_pm_domain_power_on,
		.power_off = cleanup == NO_OFF ? NULL : imx6_pm_domain_power_off,
		.flags = cleanup == ALWAYS_ON ? GENPD_FLAG_ALWAYS_ON : 0,
	}, .ipg_rate_mhz = 4 };
	struct platform_device pdev = { .dev = { &dt, &pd } };
	bool powered = site == GENPD || site == PROVIDER;
	bool held = !powered || cleanup != ISOLATE;
	int prefix = site == RESET_CLK ? index : 6;
	int rc, polls;

	memset(&seen, 0, sizeof(seen));
	memset(&stats, 0, sizeof(stats));
	memset(clocks, 0, sizeof(clocks));
	seen.regulator_refs = seen.sibling = 1; /* Another consumer keeps its own vote. */
	fault = site;
	bad_clock = index;
	seen.off_timeout = cleanup == OFF_TIMEOUT;
	if (cleanup == DISABLE_BEFORE || cleanup == DISABLE_AFTER)
		seen.disable_error = cleanup == DISABLE_BEFORE ? -EBUSY : -EIO;
	rc = imx_pgc_power_domain_probe(&pdev);
	assert(seen.injected && rc == seen.injected);
	assert(seen.init_calls == powered && seen.registrations == (site == PROVIDER));
	assert(!seen.files && !seen.links && !pd.stats);
	assert(stats.on_count == (powered && !no_stats));
	assert(seen.off_calls == (powered && cleanup != ALWAYS_ON && cleanup != NO_OFF));
	assert(seen.writes == (site == RESET_CLK ? 0 : site == GATE ? 1 : 2) + 2 * seen.off_calls);
	assert(seen.polls == (site >= TIMEOUT));
	assert(seen.gets == 1 && seen.puts == !held && seen.enables == 1);
	assert(pd.supply_held == held && pd.supply == (held ? &supply : NULL));
	check_released(prefix);
	if (seen.disable_error) {
		assert(!stats.on && stats.off_count == !no_stats);
		check_blocked(&pdev);
		return;
	}
	assert(!pd.supply_error && seen.regulator_refs == seen.sibling + held);

	if (held) {
		int writes = seen.writes;

		/* Neither a deferred lookup nor a failed recheck may drop a live vote. */
		fault = NONE;
		dt.lookup_error = -EPROBE_DEFER;
		dt.bad_index = 3;
		assert(imx_pgc_power_domain_probe(&pdev) == -EPROBE_DEFER);
		dt.lookup_error = 0;
		seen.injected = 0;
		fault = seen.request ? TIMEOUT : READ_ERROR;
		rc = imx_pgc_power_domain_probe(&pdev);
		assert(seen.injected && rc == seen.injected && seen.writes == writes);
		if (cleanup == OFF_TIMEOUT)
			assert(rc == -ETIMEDOUT && seen.request == BIT(pd.cntr_pdn_bit));
		assert(pd.supply_held && pd.supply == &supply && !pd.stats);
		assert(seen.gets == 1 && !seen.puts && seen.enables == 1);
		assert(seen.regulator_refs == seen.sibling + 1 && !seen.files && !seen.links);
		check_released(prefix);
	}

	/* Recover on the very same platform data. Only an isolated PU needs a new vote. */
	polls = seen.polls;
	seen.injected = 0;
	fault = NONE;
	memset(&stats, 0, sizeof(stats));
	assert(!imx_pgc_power_domain_probe(&pdev));
	assert(seen.polls == polls + held + 1 && seen.providers == 1 && seen.init == 1);
	assert(seen.files == !no_stats && seen.links == 1 && stats.on_count == !no_stats);
	assert(!seen.early_file && (no_stats || seen.entry.owner == &pd));
	assert(pd.supply_held && pd.supply == &supply && seen.regulator_refs == seen.sibling + 1);
	assert(seen.enables == 1 + !held && seen.gets == seen.enables);
	for (int i = 0; i < 6; i++) {
		assert(clocks[i].refs == 1 && !clocks[i].enabled);
		assert(clocks[i].pulses == 1 + (i < prefix));
	}
	/* Removal can put an isolated supply, but must preserve an active one. */
	if (cleanup == ISOLATE)
		assert(!pd.base.power_off(&pd.base));
	imx_pgc_power_domain_remove(&pdev);
	assert(!seen.files);
	assert(pd.supply_held == (cleanup != ISOLATE));
	assert(seen.gets == seen.puts + pd.supply_held);
	assert(seen.regulator_refs == seen.sibling + pd.supply_held);
	assert(!seen.init && !seen.providers && !seen.bad_remove);
	for (int i = 0; i < 6; i++)
		assert(!clocks[i].refs);
	if (cleanup == ISOLATE && !no_stats) {
		/* A rebind without stats must not remove the previous file twice. */
		dt.no_stats = true;
		assert(!imx_pgc_power_domain_probe(&pdev) && !seen.files);
		assert(!pd.base.power_off(&pd.base));
		imx_pgc_power_domain_remove(&pdev);
		assert(!seen.files && !seen.providers && !seen.init);
		assert(seen.gets == seen.puts && seen.regulator_refs == seen.sibling);
	}
}

static void check_late(void)
{
	int count = 0;

	for (int no_stats = 0; no_stats <= 1; no_stats++) {
		for (int i = 0; i < 6; i++) {
			check_retry(RESET_CLK, i, ISOLATE, no_stats);
			count++;
		}
		for (enum fault site = GATE; site <= PROVIDER; site++) {
			enum cleanup last = site >= GENPD ? DISABLE_AFTER : ISOLATE;

			for (enum cleanup mode = ISOLATE; mode <= last; mode++) {
				check_retry(site, -1, mode, no_stats);
				count++;
			}
		}
	}
	printf("PU late probe: %d failure, recovery and blocked retry cases passed\n", count);
}
#endif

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
#if CHECK_LATE
	check_late();
#endif
	return 0;
}
