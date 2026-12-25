// SPDX-License-Identifier: GPL-2.0-only
/* Model ASoC update_bits: unchanged, changed, or a failed bus operation. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
#define BIT(n) (1u << (n))
#define GENMASK(h, l) ((BIT((h) + 1) - 1) & ~(BIT(l) - 1))
#include <ak4458.h>

enum { AK4458, AK4497, AK4452 };
enum { SND_SOC_DAIFMT_I2S, SND_SOC_DAIFMT_LEFT_J, SND_SOC_DAIFMT_RIGHT_J,
       SND_SOC_DAIFMT_DSP_B, SND_SOC_DAIFMT_PDM };
#define SND_SOC_DAIFMT_FORMAT_MASK 0x000f
#define SND_SOC_DAIFMT_CLOCK_PROVIDER_MASK 0xf000
#define SND_SOC_DAIFMT_CBP_CFP 0x1000
#define SND_SOC_DAIFMT_CBC_CFP 0x2000
#define SND_SOC_DAIFMT_CBP_CFC 0x3000
#define SND_SOC_DAIFMT_CBC_CFC 0x4000
enum { SNDRV_PCM_FORMAT_S16_LE, SNDRV_PCM_FORMAT_S20_3LE, SNDRV_PCM_FORMAT_S24_LE,
       SNDRV_PCM_FORMAT_S32_LE, SNDRV_PCM_FORMAT_DSD_U8, SNDRV_PCM_FORMAT_DSD_U16_LE,
       SNDRV_PCM_FORMAT_DSD_U16_BE, SNDRV_PCM_FORMAT_DSD_U32_LE, SNDRV_PCM_FORMAT_DSD_U32_BE };
struct ak4458_drvdata { int type; };
struct ak4458_priv {
	const struct ak4458_drvdata *drvdata;
	int slots, slot_width, fmt, fs, dsd_path;
	bool stock_setup, swap_outputs;
};
struct snd_soc_component { struct ak4458_priv *priv; };
struct snd_soc_dai_driver { struct { int channels_max; } playback; };
struct snd_soc_dai { struct snd_soc_component *component; struct snd_soc_dai_driver *driver; };
struct snd_pcm_substream;
struct snd_pcm_hw_params { int format, width, physical, channels; };
#define snd_soc_component_get_drvdata(c) ((c)->priv)
#define params_format(p) ((p)->format)
#define params_width(p) ((p)->width)
#define params_physical_width(p) ((p)->physical)
#define params_channels(p) ((p)->channels)
#define params_rate(p) 44100
#define max(x, y) ((x) > (y) ? (x) : (y))
#define dev_err(...) ((void)0)

struct update { u8 reg, mask, bits; };
static struct {
	u8 regs[0x11];
	u8 values[8];
	struct update calls[8];
	int count, writes, fail_at;
} bus;
static int cases, ignored, propagated;

static int snd_soc_component_update_bits(struct snd_soc_component *component,
					 unsigned int reg, unsigned int mask, unsigned int value)
{
	assert(component->priv && reg < sizeof(bus.regs) && mask <= 0xff && bus.count < 8);
	bus.calls[bus.count++] = (struct update){ reg, mask, value & mask };
	if (bus.count == bus.fail_at)
		return reg == 0 ? -EIO : -ETIMEDOUT;
	u8 next = (bus.regs[reg] & ~mask) | (value & mask);
	if (next == bus.regs[reg])
		return 0;
	bus.regs[reg] = next;
	bus.values[bus.writes++] = next;
	return 1;
}

#include <setup.h>

struct mode {
	bool stock;
	int codec, dai, format, width, physical, dif;
};

static int exercise(struct mode mode, u8 control1, u8 control5, u8 control7, int fail_at)
{
	bool tdm = mode.dai == SND_SOC_DAIFMT_DSP_B;
	bool merged = !BASELINE && mode.stock && mode.codec == AK4452 &&
		      mode.dai == SND_SOC_DAIFMT_I2S && mode.format == SNDRV_PCM_FORMAT_S24_LE;
	struct ak4458_drvdata data = { mode.codec };
	struct ak4458_priv priv = {
		.drvdata = &data, .fmt = mode.dai, .slots = tdm ? 4 : 2,
		.slot_width = 32, .stock_setup = mode.stock,
	};
	struct snd_soc_component component = { &priv };
	struct snd_soc_dai_driver driver = { .playback.channels_max = 2 };
	struct snd_soc_dai dai = { &component, &driver };
	struct snd_pcm_hw_params params = { mode.format, mode.width, mode.physical, tdm ? 4 : 2 };
	struct update want[6];
	int n = 0;

	if (merged) {
		want[n++] = (struct update){ 0, 0x8e, 0x86 };
	} else {
		want[n++] = (struct update){ 0, 0x80, 0x80 };
		want[n++] = (struct update){ 0, 0x0e, mode.dif };
	}
	want[n++] = (struct update){ 11, 2, tdm ? 2 : 0 };
	if (mode.stock)
		want[n++] = (struct update){ 7, 1, 0 };
	want[n++] = (struct update){ 0, 1, 0 };
	want[n++] = (struct update){ 0, 1, 1 };

	memset(&bus, 0, sizeof(bus));
	bus.regs[0] = control1;
	bus.regs[7] = control5;
	bus.regs[11] = control7;
	bus.fail_at = fail_at;
	u8 expected[sizeof(bus.regs)];
	memcpy(expected, bus.regs, sizeof(expected));
	int rc = ak4458_hw_params(NULL, &params, &dai);
	bool stop = fail_at && (merged || fail_at > n - 2);

	int error = stop && want[fail_at - 1].reg ? -ETIMEDOUT : -EIO;
	assert(priv.fs == 44100 && rc == (stop ? error : 0));
	assert(bus.count == (stop ? fail_at : n));
	for (int i = 0; i < bus.count; i++) {
		struct update op = want[i];

		assert(bus.calls[i].reg == op.reg && bus.calls[i].mask == op.mask);
		assert(bus.calls[i].bits == op.bits);
		if (i + 1 != fail_at)
			expected[op.reg] = (expected[op.reg] & ~op.mask) | op.bits;
	}
	assert(!memcmp(expected, bus.regs, sizeof(expected)));
	cases++;
	ignored += fail_at && !stop;
	propagated += stop;
	return bus.writes;
}

/* The output swap is set with the format, before the reset cycle latches it. */
static void exercise_swap(bool swap, u8 control3, int fail_at)
{
	const struct ak4458_drvdata data = { AK4452 };
	struct ak4458_priv priv = { .drvdata = &data, .swap_outputs = swap };
	struct snd_soc_component component = { &priv };
	struct snd_soc_dai dai = { &component, NULL };
	struct update want[4];
	int n = 0;

	want[n++] = (struct update){ 2, 0x80, 0 };
	if (swap)
		want[n++] = (struct update){ 2, 2, 2 };
	want[n++] = (struct update){ 0, 1, 0 };
	want[n++] = (struct update){ 0, 1, 1 };

	memset(&bus, 0, sizeof(bus));
	bus.regs[0] = 0x0d;
	bus.regs[2] = control3;
	bus.fail_at = fail_at;
	int rc = ak4458_set_dai_fmt(&dai, SND_SOC_DAIFMT_CBC_CFC | SND_SOC_DAIFMT_I2S);
	/* The DSD mode write's result is not checked. */
	bool stop = fail_at > 1;

	assert(rc == (stop ? (want[fail_at - 1].reg ? -ETIMEDOUT : -EIO) : 0));
	assert(bus.count == (stop ? fail_at : n));
	for (int i = 0; i < bus.count; i++) {
		assert(bus.calls[i].reg == want[i].reg && bus.calls[i].mask == want[i].mask);
		assert(bus.calls[i].bits == want[i].bits);
	}
	u8 moved = swap && fail_at != 2 ? 2 : 0;

	/* DP was already clear in both starting values. */
	assert(bus.regs[2] == (control3 | moved));
}

int main(void)
{
	const u8 cold_values[] = { 0x8d, 0x87, 0x02, 0x86, 0x87 };
	const struct mode stock = { true, AK4452, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S24_LE, 24, 32, 6 };
	const struct mode others[] = {
		{ false, AK4452, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S24_LE, 24, 32, 6 },
		{ true, AK4458, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S24_LE, 24, 32, 14 },
		{ true, AK4452, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S16_LE, 16, 16, 6 },
		{ true, AK4452, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S20_3LE, 20, 24, 6 },
		{ true, AK4452, SND_SOC_DAIFMT_I2S, SNDRV_PCM_FORMAT_S32_LE, 32, 32, 14 },
		{ true, AK4452, SND_SOC_DAIFMT_LEFT_J, SNDRV_PCM_FORMAT_S24_LE, 24, 32, 12 },
		{ true, AK4452, SND_SOC_DAIFMT_DSP_B, SNDRV_PCM_FORMAT_S24_LE, 24, 32, 12 },
	};
	int cold = exercise(stock, 0x0d, 3, 0x0c, 0);
	assert(cold == (BASELINE ? 5 : 4) && bus.regs[0] == 0x87 && bus.regs[7] == 2);
	assert(!memcmp(bus.values, cold_values + !BASELINE, cold));
	int warm = exercise(stock, bus.regs[0], bus.regs[7], bus.regs[11], 0);
	assert(warm == 2 && bus.values[0] == 0x86 && bus.values[1] == 0x87);

	/* Include positive DCHAIN changes, unchanged fields and unrelated bits. */
	for (int initial = 0; initial <= 255; initial++)
		exercise(stock, initial, 0xff, 0xfe, 0);
	for (int fault = 1; fault <= (BASELINE ? 6 : 5); fault++)
		exercise(stock, 0x0d, 3, 0x0e, fault);
	printf("AK4452 setup: cold=%d warm=%d ignored=%d propagated=%d\n",
	       cold, warm, ignored, propagated);

	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++)
		for (int fault = 0; fault <= (others[i].stock ? 6 : 5); fault++)
			exercise(others[i], 0x0d, 3, 0x0c, fault);
	printf("AK4452 setup: %d cases including seven other modes\n", cases);

	if (!BASELINE) {
		for (int swap = 0; swap <= 1; swap++)
			for (int fault = 0; fault <= 3 + swap; fault++) {
				exercise_swap(swap, 0x00, fault);
				exercise_swap(swap, 0x49, fault);
			}
		printf("AK4452 setup: output swap checked\n");
	}
	return 0;
}
