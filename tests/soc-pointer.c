// SPDX-License-Identifier: GPL-2.0-only
/* Host-only ASoC boundary with two CPU and two codec DAIs. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
	fprintf(stderr, "ASoC case %d line %d: %s\n", cases, __LINE__, #expr); \
	exit(1); \
} } while (0)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

typedef uint32_t snd_pcm_uframes_t;
typedef int32_t snd_pcm_sframes_t;
#define SNDRV_PCM_POS_XRUN UINT32_MAX
struct device_node { const char *compatible; };
struct device { struct device_node *of_node; };
struct snd_soc_card { struct device *dev; };
struct snd_soc_dai_link { bool dynamic; int num_cpus, num_codecs; };
struct snd_pcm_runtime { snd_pcm_sframes_t delay; };
struct snd_pcm_substream {
	struct snd_pcm_runtime *runtime;
	struct snd_soc_pcm_runtime *rtd;
};
struct snd_soc_component;
struct snd_soc_component_driver {
	snd_pcm_uframes_t (*pointer)(struct snd_soc_component *, struct snd_pcm_substream *);
	snd_pcm_sframes_t (*delay)(struct snd_soc_component *, struct snd_pcm_substream *);
};
struct snd_soc_component { struct snd_soc_component_driver *driver; int id; };
struct snd_soc_dai;
struct snd_soc_dai_ops {
	snd_pcm_sframes_t (*delay)(struct snd_pcm_substream *, struct snd_soc_dai *);
};
struct snd_soc_dai_driver { const struct snd_soc_dai_ops *ops; };
struct snd_soc_dai { struct snd_soc_dai_driver *driver; struct snd_soc_component *component; };
struct snd_soc_pcm_runtime {
	struct snd_soc_card *card;
	struct snd_soc_dai_link *dai_link;
	struct snd_soc_dai *dais[4];
	struct snd_soc_component *components[4];
	int num_components;
	struct { snd_pcm_uframes_t (*pointer)(struct snd_pcm_substream *); } ops;
};

/* Count entry to each list walk separately from actual callback calls. */
static int component_walks, dai_walks;
#define snd_soc_substream_to_rtd(s) ((s)->rtd)
#define for_each_rtd_components(r, i, c) \
	for ((i) = 0, component_walks++; (i) < (r)->num_components && ((c) = (r)->components[i]); (i)++)
#define for_each_rtd_cpu_dais(r, i, d) \
	for ((i) = 0, dai_walks++; (i) < (r)->dai_link->num_cpus && ((d) = (r)->dais[i]); (i)++)
#define for_each_rtd_codec_dais(r, i, d) \
	for ((i) = 0, dai_walks++; (i) < (r)->dai_link->num_codecs && \
	     ((d) = (r)->dais[(r)->dai_link->num_cpus + (i)]); (i)++)
#define for_each_rtd_dais(r, i, d) \
	for ((i) = 0, dai_walks++; (i) < (r)->dai_link->num_cpus + (r)->dai_link->num_codecs && \
	     ((d) = (r)->dais[i]); (i)++)

static int cases, fast, calls, reads, delays;
static snd_pcm_uframes_t cursor;
static bool have_pointer;

/* The kernel max() evaluates each argument once, including callbacks. */
static int max(int a, int b) { return a > b ? a : b; }
#if !BASELINE
static bool of_device_is_compatible(struct device_node *node, const char *id)
{
	CHECK(node);
	return node->compatible && !strcmp(node->compatible, id);
}
#endif

#include <pointer-under-test.h>

static snd_pcm_uframes_t read_pointer(struct snd_soc_component *c, struct snd_pcm_substream *s)
{
	CHECK(c->id == 1 && !reads && !delays);
	CHECK(s->runtime->delay == -31);
	reads++;
	s->runtime->delay = 42;
	return cursor;
}

static const int frames[] = { 13, 7, 3, 11, 5, 17, 19, 2 };
static int read_delay(struct snd_pcm_substream *s, int index)
{
	CHECK(reads == have_pointer && s->runtime->delay == (have_pointer ? 42 : -31));
	/* CPU DAIs, codec DAIs, then components in registration order. */
	CHECK(delays < (1 << index));
	delays |= 1 << index;
	return frames[index];
}

static snd_pcm_sframes_t dai_delay(struct snd_pcm_substream *s, struct snd_soc_dai *d)
{
	return read_delay(s, d->component->id);
}

static snd_pcm_sframes_t component_delay(struct snd_soc_component *c, struct snd_pcm_substream *s)
{
	return read_delay(s, 4 + c->id);
}

static void exercise(const char *id, bool sp16, bool dynamic, int mask, bool pointer)
{
	struct device_node node = { id };
	struct device dev = { id ? &node : NULL };
	struct snd_soc_card card = { &dev };
	struct snd_soc_dai_link link = { dynamic, 2, 2 };
	struct snd_soc_pcm_runtime rtd = { .card = &card, .dai_link = &link, .num_components = 4 };
	struct snd_pcm_runtime runtime;
	struct snd_pcm_substream stream = { &runtime, &rtd };
	struct snd_soc_component_driver drivers[4] = { 0 };
	struct snd_soc_component components[4];
	struct snd_soc_dai_driver dai_drivers[4];
	struct snd_soc_dai dais[4];
	const struct snd_soc_dai_ops empty = { 0 }, provider = { dai_delay };
	const snd_pcm_uframes_t offsets[] = { 63, 127, 0, SNDRV_PCM_POS_XRUN, 7 };
	int expected[2] = { 0, 0 };
	bool eligible = !BASELINE && sp16 && !dynamic && !mask;

	cases++;
	have_pointer = pointer;
	for (int i = 0; i < 4; i++) {
		/* Both missing ops and present ops with no delay are valid. */
		dai_drivers[i].ops = (mask & (1 << i)) ? &provider : (i & 1) ? &empty : NULL;
		if (mask & (1 << (4 + i)))
			drivers[i].delay = component_delay;
		components[i] = (struct snd_soc_component){ &drivers[i], i };
		dais[i] = (struct snd_soc_dai){ &dai_drivers[i], &components[i] };
		rtd.components[i] = &components[i];
		rtd.dais[i] = &dais[i];
	}
	if (pointer)
		drivers[1].pointer = drivers[3].pointer = read_pointer;
	/* Each side takes the largest of its DAI and component delays. */
	for (int i = 0; i < 8; i++) {
		int side = (i % 4) / 2;
		if (mask & (1 << i))
			expected[side] = max(expected[side], frames[i]);
	}
#if BASELINE
	rtd.ops.pointer = soc_pcm_pointer;
#else
	soc_pcm_set_pointer(&rtd);
	CHECK(rtd.ops.pointer == (eligible ? soc_pcm_pointer_no_delay : soc_pcm_pointer));
#endif
	fast += eligible;
	for (size_t n = 0; n < COUNT(offsets); n++) {
		cursor = offsets[n];
		reads = delays = 0;
		component_walks = dai_walks = 0;
		runtime.delay = -31;
		CHECK(rtd.ops.pointer(&stream) == (pointer ? cursor : 0));
		CHECK(reads == pointer && delays == mask);
		CHECK(runtime.delay == expected[0] + expected[1]);
		CHECK(component_walks == (eligible ? 1 : 2));
		CHECK(eligible ? !dai_walks : dai_walks >= 2);
		calls++;
	}
}

int main(void)
{
	const char *ids[] = { "pioneer,toraiz-sp16-main-audio", "pioneer,toraiz-sp16-io-audio",
			      "pioneer,toraiz-sp16", "pioneer,toraiz-sp16-io-audio-extra", NULL };

	for (size_t i = 0; i < COUNT(ids); i++)
		for (int flags = 0; flags < 4; flags++)
			for (int mask = 0; mask < 256; mask++)
				exercise(ids[i], i < 2, flags & 1, mask, flags & 2);
	printf("ASoC pointer: %d configurations, %d fast paths, %d queries\n", cases, fast, calls);
	return 0;
}
