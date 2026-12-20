// SPDX-License-Identifier: GPL-2.0-only
/* Host boundary for SSI DMA triggers. No AC97 or physical register access. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t u32;
#define IS_ENABLED(option) 1
#define BIT(n) (1U << (n))
#define max(a, b) ((a) > (b) ? (a) : (b))
#include <fsl_ssi.h>
#include <ssi-values.h>

struct regmap {
	u32 reg[REG_SSI_SACCDIS + 1];
	unsigned int updates, empty, reads, ready, fail_update, fail_read;
	bool persistent, expect_fast;
};
struct fsl_ssi {
	struct regmap *regs;
	unsigned char *prefill_base;
	struct fsl_ssi_regvals regvals[2];
	struct soc_data { bool offline_config; } *soc;
	u32 streams, stop_retries, stop_errors;
	u32 prefill_attempts, prefill_timeouts, prefill_errors, prefill_max_reads;
	bool trigger_lock, use_dma, use_dual_fifo;
};
struct snd_soc_dai;
struct snd_soc_pcm_runtime { struct fsl_ssi *ssi; };
struct snd_pcm_substream { int stream; struct snd_soc_pcm_runtime *rtd; };
enum { SNDRV_PCM_STREAM_PLAYBACK, SNDRV_PCM_STREAM_CAPTURE };
enum {
	SNDRV_PCM_TRIGGER_START, SNDRV_PCM_TRIGGER_RESUME, SNDRV_PCM_TRIGGER_PAUSE_RELEASE,
	SNDRV_PCM_TRIGGER_STOP, SNDRV_PCM_TRIGGER_SUSPEND, SNDRV_PCM_TRIGGER_PAUSE_PUSH
};
static struct regmap map;
static unsigned char mmio[REG_SSI_SACCDIS + 1];
static struct soc_data soc;
static struct fsl_ssi ssi = { .regs = &map, .soc = &soc, .use_dma = true };
static struct snd_soc_pcm_runtime pcm = { &ssi };
static struct snd_pcm_substream streams[] = {
	[TX] = { SNDRV_PCM_STREAM_PLAYBACK, &pcm },
	[RX] = { SNDRV_PCM_STREAM_CAPTURE, &pcm },
};
static bool require_tx_prefill;
static unsigned int cases;

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "case=%u line=%d %s\n", cases, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)
#define snd_soc_substream_to_rtd(s) ((s)->rtd)
#define snd_soc_rtd_to_cpu(r, i) ((r)->ssi)
#define snd_soc_dai_get_drvdata(d) (d)
#define fsl_ssi_is_ac97(s) false
#define fsl_ssi_tx_ac97_saccst_setup(s) CHECK(false)
#define spin_lock_irqsave(lock, flags) do { CHECK(!*(lock)); *(lock) = true; (flags) = 1; } while (0)
#define spin_unlock_irqrestore(lock, flags) do { CHECK(*(lock) && (flags)); *(lock) = false; } while (0)

static int regmap_update_bits(struct regmap *m, unsigned int reg, u32 bits, u32 val)
{
	CHECK(ssi.trigger_lock && reg <= REG_SSI_SACCDIS);
	if (!bits) {
		m->empty++;
		return 0;
	}
	if (++m->updates == m->fail_update)
		return -EIO;
	if (reg == REG_SSI_SOR) {
		CHECK(val == bits && (bits == SSI_SOR_TX_CLR || bits == SSI_SOR_RX_CLR));
		return 0;
	}
	m->reg[reg] = (m->reg[reg] & ~bits) | (val & bits);
	return 0;
}

static int regmap_write_bits(struct regmap *m, unsigned int reg, u32 bits, u32 val)
{
	CHECK(m->updates == m->fail_update);
	return m->persistent ? -EIO : regmap_update_bits(m, reg, bits, val);
}

static u32 sample_fifo(struct regmap *m, const void *address)
{
	CHECK(ssi.trigger_lock && m == &map);
	CHECK(m->reg[REG_SSI_SIER] & SSI_SIER_TDMAE);
	CHECK(m->reg[REG_SSI_SCR] & SSI_SCR_SSIEN);
	CHECK(!(m->reg[REG_SSI_SCR] & SSI_SCR_TE));
	m->reads++;
	/* Assert the route of every sample, including first and final reads. */
	bool direct = m->expect_fast && m->reads > 1 && m->reads < 100;
	CHECK(address == (direct ? mmio + REG_SSI_SFCSR : NULL));
	return m->reads >= m->ready ? BIT(SSI_SFCSR_TFCNT0_SHIFT) : 0;
}

#define readl(addr) sample_fifo(&map, (addr))

static int regmap_read(struct regmap *m, unsigned int reg, u32 *value)
{
	CHECK(reg == REG_SSI_SFCSR);
	*value = sample_fifo(m, NULL);
	return m->reads == m->fail_read ? -EIO : 0;
}

#include <ssi-trigger.h>

#define start(dir) fsl_ssi_trigger(&streams[dir], SNDRV_PCM_TRIGGER_START, NULL)
#define stop(dir) fsl_ssi_trigger(&streams[dir], SNDRV_PCM_TRIGGER_STOP, NULL)

static void check_streams(u32 active)
{
	/* Offline controllers program both FIFO configurations on first start. */
	u32 configured = soc.offline_config && active ? BIT(TX) | BIT(RX) : active;
	struct fsl_ssi_regvals *tx = &ssi.regvals[TX], *rx = &ssi.regvals[RX];

	CHECK(!ssi.trigger_lock && ssi.streams == active);
	CHECK(map.reg[REG_SSI_SCR] == (((active & BIT(TX)) ? tx->scr : 0) |
					((active & BIT(RX)) ? rx->scr : 0)));
	CHECK(map.reg[REG_SSI_SIER] == (((configured & BIT(TX)) ? tx->sier : 0) |
					 ((configured & BIT(RX)) ? rx->sier : 0)));
	CHECK(map.reg[REG_SSI_STCR] == ((configured & BIT(TX)) ? tx->stcr : 0));
	CHECK(map.reg[REG_SSI_SRCR] == ((configured & BIT(RX)) ? rx->srcr : 0));
}

static void check_start(int dir, bool peer)
{
	/* Clear FIFO, configure FIFO(s) and interrupts, arm DMA TX, then enable. */
	unsigned int setup = soc.offline_config ? (peer ? 0 : 3) : 2;
	unsigned int updates = 2 + setup + (dir == TX);
	u32 active = peer ? BIT(!dir) : 0;

	for (unsigned int fail = 0; fail <= updates; fail++) {
		cases++;
		map = (struct regmap){ .ready = 1 };
		if (peer)
			CHECK(!start(!dir));
		check_streams(active);
		map.updates = map.reads = map.empty = 0;
		map.fail_update = fail;
		CHECK(start(dir) == (fail ? -EIO : 0));
		check_streams(active | (fail ? 0 : BIT(dir)));
		if (!fail) {
			CHECK(map.updates == updates);
			CHECK(map.empty == (BASELINE && !soc.offline_config));
			CHECK(map.reads == (dir == TX));
			CHECK(!stop(dir));
			check_streams(active);
		}
		if (peer)
			CHECK(!stop(!dir));
		check_streams(0);
	}
}

static void check_prefill(bool peer, int cmd, bool require, unsigned int ready, bool read_error)
{
	bool strict = require && cmd == SNDRV_PCM_TRIGGER_START;
	bool timeout = ready > 100 && !read_error;
	int expected = read_error ? -EIO : (strict && timeout ? -EPIPE : 0);
	u32 active = peer ? BIT(RX) : 0;

	cases++;
	map = (struct regmap){ .ready = ready, .fail_read = read_error ? ready : 0 };
	if (peer)
		CHECK(!start(RX));
	require_tx_prefill = require;
	map.expect_fast = strict && ssi.prefill_base;
	ssi.prefill_attempts = ssi.prefill_max_reads = ssi.prefill_errors = ssi.prefill_timeouts = 0;
	CHECK(fsl_ssi_trigger(&streams[TX], cmd, NULL) == expected);
	CHECK(map.reads == (timeout ? 100 : ready));
	CHECK(ssi.prefill_attempts == 1 && ssi.prefill_max_reads == map.reads);
	CHECK(ssi.prefill_errors == read_error && ssi.prefill_timeouts == timeout);
	check_streams(active | (expected ? 0 : BIT(TX)));
	if (!expected)
		CHECK(!stop(TX));
	if (peer)
		CHECK(!stop(RX));
	check_streams(0);
}

static void prefill_matrix(bool peer, int cmd, bool require)
{
	bool direct = ssi.prefill_base && require && cmd == SNDRV_PCM_TRIGGER_START;

	for (unsigned int at = 1; at <= 100; at++) {
		check_prefill(peer, cmd, require, at, false);
		/* Only regmap accesses can return a read error. */
		if (!direct || at == 1 || at == 100)
			check_prefill(peer, cmd, require, at, true);
	}
	check_prefill(peer, cmd, require, 101, false);
}

static void check_stop(int dir, bool persistent)
{
	/* Online stop has four masked operations, each with one forced retry. */
	for (unsigned int fail = 1; fail <= 4; fail++) {
		cases++;
		map = (struct regmap){ .ready = 1 };
		CHECK(!start(!dir));
		CHECK(!start(dir));
		map.updates = 0;
		map.fail_update = fail;
		map.persistent = persistent;
		ssi.stop_retries = ssi.stop_errors = 0;
		CHECK(stop(dir) == (persistent ? -EIO : 0));
		CHECK(ssi.stop_retries == 1 && ssi.stop_errors == persistent);
		if (persistent) {
			map.fail_update = 0;
			CHECK(!stop(dir));
		}
		check_streams(BIT(!dir));
		CHECK(!stop(!dir));
		check_streams(0);
	}
}

int main(void)
{
	fsl_ssi_setup_regvals(&ssi);
	for (int dir = RX; dir <= TX; dir++) {
		check_stop(dir, false);
		check_stop(dir, true);
	}
	for (int offline = 0; offline <= 1; offline++) {
		soc.offline_config = offline;
		for (int peer = 0; peer <= 1; peer++) {
			check_start(RX, peer);
			check_start(TX, peer);
			for (int require = 0; require <= 1; require++) {
				prefill_matrix(peer, SNDRV_PCM_TRIGGER_START, require);
				if (FAST_PREFILL) {
					ssi.prefill_base = mmio;
					prefill_matrix(peer, SNDRV_PCM_TRIGGER_START, require);
					prefill_matrix(peer, SNDRV_PCM_TRIGGER_RESUME, require);
					prefill_matrix(peer, SNDRV_PCM_TRIGGER_PAUSE_RELEASE, require);
					ssi.prefill_base = NULL;
				}
			}
		}
	}
	printf("%u SSI trigger cases passed, %d empty updates per online start\n", cases, BASELINE);
	return 0;
}
