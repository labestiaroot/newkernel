// SPDX-License-Identifier: GPL-2.0-only
/* Host-only fault injection for the i.MX6Q temperature callbacks. */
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
enum { TEMPMON_IMX6Q, TEMPMON_IMX7D };
enum { PASSIVE = 80000, CRITICAL = 90000, VALID = 1 };
struct thermal_trip { int temperature; };
static struct thermal_trip trips[] = { { PASSIVE }, { CRITICAL } };
struct device { int error, gets, puts; };
struct regmap { struct device *dev; int error, reads; u32 sample; };
struct thermal_soc_data {
	u32 version, temp_data, temp_valid_mask, temp_value_mask, temp_value_shift;
};
struct imx_thermal_data {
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

#include <callbacks.h>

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
