// SPDX-License-Identifier: GPL-2.0-only
/* Host-only fault injection for i.MX6Q temperature callbacks and probe cleanup. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "%s: line %d: %s\n", argv[1], __LINE__, #expr); \
		return 1; \
	} \
} while (0)

typedef uint32_t u32;
enum { IMX_TRIP_PASSIVE, IMX_TRIP_CRITICAL };
enum thermal_device_mode { THERMAL_DEVICE_DISABLED, THERMAL_DEVICE_ENABLED };
enum { TEMPMON_IMX6Q, TEMPMON_IMX7D };
enum { PASSIVE = 80000, CRITICAL = 90000, VALID = 1 };
struct thermal_trip { int temperature; };
static struct thermal_trip trips[] = { { PASSIVE }, { CRITICAL } };
struct device { int error, gets, puts, active, enabled, disabled, mode_gets, noidle; };
struct regmap { struct device *dev; int error, reads; u32 sample; };
struct thermal_soc_data {
	u32 version, temp_data, temp_valid_mask, temp_value_mask, temp_value_shift;
};
struct imx_thermal_data {
	struct thermal_zone_device *tz;
	struct device *dev;
	struct regmap *tempmon;
	const struct thermal_soc_data *socdata;
	u32 c1, c2;
	int alarm_temp, last_temp, irq;
	bool irq_enabled;
};
struct thermal_zone_device { struct imx_thermal_data *priv; };
#define thermal_zone_device_priv(tz) ((tz)->priv)
#define dev_dbg(...) ((void)0)

static int alarms, enables;

static int pm_runtime_resume_and_get(struct device *dev)
{
	dev->gets++;
	return dev->error;
}

static void pm_runtime_put(struct device *dev)
{
	dev->puts++;
}

static bool powered(struct device *dev)
{
	return !dev->error && dev->gets > dev->puts;
}

static int regmap_read(struct regmap *map, unsigned int reg, u32 *out)
{
	map->reads++;
	*out = map->sample; /* Deliberately plausible even on an I/O error. */
	return powered(map->dev) ? map->error : -EACCES;
}

static void imx_set_alarm_temp(struct imx_thermal_data *data, int temp)
{
	if (!powered(data->dev))
		return;
	alarms++;
	data->alarm_temp = temp;
}

static void enable_irq(int irq)
{
	enables++;
}

static struct {
	int enable_error, irq_error;
	int zone_enables, unregisters, irq_requests, irq_disables, clock_off, cooling_off;
} probe;

#define pm_runtime_get(dev) ((dev)->mode_gets++)
#define disable_irq(irq) probe.irq_disables++
#include <callbacks.h>

/* A ready 6.12 zone changes mode then samples once. Read errors do not
 * propagate through enable. Unregistration does not call change_mode. */
static int thermal_zone_device_enable(struct thermal_zone_device *zone)
{
	int temp, ret;

	probe.zone_enables++;
	if (probe.enable_error)
		return probe.enable_error;
	ret = imx_change_mode(zone, THERMAL_DEVICE_ENABLED);
	if (!ret)
		imx_get_temp(zone, &temp);
	return ret;
}

#define pm_runtime_set_active(dev) ((dev)->active++)
#define pm_runtime_enable(dev) ((dev)->enabled++)
#define pm_runtime_disable(dev) ((dev)->disabled++)
#define pm_runtime_put_noidle(dev) ((dev)->noidle++)
#define devm_request_threaded_irq(...) (probe.irq_requests++, probe.irq_error)
#define dev_err(...) ((void)0)
#define thermal_zone_device_unregister(tz) probe.unregisters++
#define clk_disable_unprepare(clk) probe.clock_off++
#define imx_thermal_unregister_legacy_cooling(data) probe.cooling_off++

static int probe_tail(struct imx_thermal_data *data)
{
	struct device *dev = data->dev;
	int ret;

#include <probe-tail.h>
}

static int check_probe(char **argv, struct imx_thermal_data *data)
{
	struct device *pm = data->dev;
	int expected;

	if (!strcmp(argv[1], "probe-resume"))
		expected = pm->error = -EIO;
	else if (!strcmp(argv[1], "probe-enable"))
		expected = probe.enable_error = -ENODEV;
	else if (!strcmp(argv[1], "probe-irq"))
		expected = probe.irq_error = -EBUSY;
	else if (!strcmp(argv[1], "probe-success"))
		expected = 0;
	else
		return 2;

	bool failed = expected != 0;
	bool sampled = !pm->error && !probe.enable_error;

	CHECK(probe_tail(data) == expected);
	CHECK(pm->active == 1 && pm->enabled == 1 && pm->disabled == failed);
	CHECK(probe.zone_enables == !pm->error && probe.irq_requests == sampled);
	CHECK(probe.unregisters == failed && probe.clock_off == failed && probe.cooling_off == failed);
	CHECK(data->tempmon->reads == sampled && pm->mode_gets == sampled);
	/* Count explicit driver calls. Failed resume returns without a reference.
	 * A ready zone's first sample adds one balanced get/put pair. */
	CHECK(pm->gets == 1 + sampled && pm->puts == sampled + !failed);
	if (probe.enable_error)
		CHECK(pm->noidle == 1);
	else if (probe.irq_error)
		CHECK(pm->noidle == 2);
	else
		CHECK(pm->noidle == 0);
	CHECK(enables == 0 && probe.irq_disables == 0);
	if (!failed) {
		CHECK(data->irq_enabled);
		CHECK(imx_change_mode(data->tz, THERMAL_DEVICE_DISABLED) == 0);
		CHECK(!data->irq_enabled && probe.irq_disables == 1 && pm->puts == 3);
	}
	return 0;
}

int main(int argc, char **argv)
{
	/* Synthetic sensor with 1 degree per count and a separate valid bit. */
	const struct thermal_soc_data soc = { TEMPMON_IMX6Q, 0, VALID, 0xff00, 8 };
	struct device pm = { 0 };
	struct regmap map = { .dev = &pm, .sample = VALID | (10 << 8) };
	struct imx_thermal_data data = {
		.dev = &pm, .tempmon = &map, .socdata = &soc, .c1 = 1000, .c2 = 100000,
		.alarm_temp = PASSIVE, .last_temp = 40000,
	};
	struct thermal_zone_device tz = { &data };
	struct thermal_trip *passive = &trips[IMX_TRIP_PASSIVE];
	int temp = -1;

	if (argc != 2)
		return 2;
	if (!strncmp(argv[1], "probe-", 6)) {
		map.sample = VALID | (60 << 8);
		data.tz = &tz;
		return check_probe(argv, &data);
	}
	if (!strcmp(argv[1], "unfinished")) {
		for (int i = 0; i < 64; i++) {
			map.sample = i % 2 ? 0 : (10 << 8);
			CHECK(imx_get_temp(&tz, &temp) == -EAGAIN);
		}
		CHECK(map.reads == 64 && pm.gets == 64 && pm.puts == 64);
	} else if (!strcmp(argv[1], "read-error")) {
		map.error = -EIO;
		CHECK(imx_get_temp(&tz, &temp) == -EIO);
		CHECK(map.reads == 1 && pm.gets == 1 && pm.puts == 1);
	} else if (!strcmp(argv[1], "invalid-trip")) {
		CHECK(imx_set_trip_temp(&tz, passive, -1) == -EINVAL);
		CHECK(imx_set_trip_temp(&tz, passive, CRITICAL + 1) == -EINVAL);
		CHECK(pm.gets == 0 && pm.puts == 0);
	} else if (!strcmp(argv[1], "resume-error")) {
		pm.error = -EBUSY;
		CHECK(imx_get_temp(&tz, &temp) == -EBUSY);
		CHECK(imx_set_trip_temp(&tz, passive, 75000) == -EBUSY);
		CHECK(pm.gets == 2 && pm.puts == 0 && map.reads == 0);
	} else if (!strcmp(argv[1], "thresholds")) {
		map.sample = VALID | (20 << 8);
		CHECK(imx_get_temp(&tz, &temp) == 0 && temp == PASSIVE);
		CHECK(data.alarm_temp == CRITICAL && data.irq_enabled && enables == 1);
		data.irq_enabled = false; /* Simulate the next alarm firing. */
		map.sample = VALID | (10 << 8);
		CHECK(imx_get_temp(&tz, &temp) == 0 && temp == CRITICAL);
		CHECK(!data.irq_enabled && alarms == 1);
		map.sample = VALID | (21 << 8);
		CHECK(imx_get_temp(&tz, &temp) == 0 && temp == 79000);
		CHECK(data.last_temp == temp && data.alarm_temp == PASSIVE && alarms == 2);
		CHECK(data.irq_enabled && enables == 2);
		CHECK(imx_set_trip_temp(&tz, passive, 75000) == 0);
		CHECK(passive->temperature == 75000 && data.alarm_temp == 75000 && alarms == 3);
		CHECK(map.reads == 3 && pm.gets == 4 && pm.puts == 4);
		return 0;
	} else {
		return 2;
	}
	CHECK(temp == -1 && data.last_temp == 40000 && !data.irq_enabled);
	CHECK(passive->temperature == PASSIVE && data.alarm_temp == PASSIVE);
	CHECK(alarms == 0 && enables == 0);
	return 0;
}
