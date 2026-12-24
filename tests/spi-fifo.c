// SPDX-License-Identifier: GPL-2.0-only
/* Host check of spi-imx PIO transfers against a model of the i.MX6 eCSPI and its interrupt. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t ktime_t;
typedef int irqreturn_t;
enum { IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2 };
#define __iomem
#define BIT(n) (1u << (n))
#define DIV_ROUND_UP(a, b) (((a) + (b) - 1) / (b))
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif
#define MSEC_PER_SEC 1000L
#define USEC_PER_SEC 1000000L
#define SPI_CS_WORD BIT(12)
#define dev_err(...) ((void)0)
#define dev_dbg(...) ((void)0)
static void swab32s(u32 *v) { *v = __builtin_bswap32(*v); }
static void swahw32s(u32 *v) { *v = *v << 16 | *v >> 16; }
static unsigned long msecs_to_jiffies(unsigned long ms) { return ms / 4; }

struct completion { bool done; };
struct device { int unused; };
struct spi_controller { void *dummy_tx, *data; };
struct spi_device { struct spi_controller *controller; struct device dev; u32 mode, max_speed_hz; };
struct spi_transfer { const void *tx_buf; void *rx_buf; unsigned int len; u32 speed_hz; u8 bits_per_word; };
struct clk;
struct spi_imx_data;
struct spi_imx_devtype_data {
	void (*intctrl)(struct spi_imx_data *, int);
	int (*prepare_transfer)(struct spi_imx_data *, struct spi_device *);
	void (*trigger)(struct spi_imx_data *);
	int (*rx_available)(struct spi_imx_data *);
	void (*reset)(struct spi_imx_data *);
	unsigned int fifo_size;
	bool dynamic_burst;
};
#include "spi-types.h"
static struct spi_imx_data *spi_controller_get_devdata(struct spi_controller *c) { return c->data; }
static bool spi_imx_can_dma(struct spi_controller *c, struct spi_device *s, struct spi_transfer *t) { return false; }
static int is_imx53_ecspi(struct spi_imx_data *d) { return 0; }
static void mx53_ecspi_rx_target(struct spi_imx_data *d) { }
static void mx53_ecspi_tx_target(struct spi_imx_data *d) { }

/* The controller. Time is in ns. A word leaves the TX FIFO when it starts, and its answer arrives when it ends. */
static char regs[0x24];
static u32 ctrl, intr, txf[64], rxf[64], word;
static unsigned int ntx, nrx, bits, burst;	/* burst: bits still to come in this burst */
static int64_t now, word_end, gap;	/* gap: extra time that each word takes */
static u32 clock_hz;
static bool stuck, in_irq, early;	/* early: one "TX FIFO empty" interrupt that comes too soon */
static int irqs, irq_reads, polls;	/* polls: looks for data in vain */
static const char *fault;

static void start_word(int64_t at)
{
	if (!ntx || word_end)
		return;
	if (!burst)
		burst = (ctrl >> MX51_ECSPI_CTRL_BL_OFFSET & 0xfff) + 1;
	bits = burst % 32 ? burst % 32 : 32;	/* only the first word of a burst can be shorter */
	burst -= bits;
	word = txf[0];
	memmove(txf, txf + 1, --ntx * 4);
	word_end = at + bits * 1000000000LL / clock_hz + gap;
}

static void run_until(int64_t t)
{
	while (word_end && word_end <= t) {
		int64_t end = word_end;

		if (nrx == 64)
			fault = "the RX FIFO ran over";
		else
			rxf[nrx++] = ~word & (bits == 32 ? ~0u : (1u << bits) - 1);
		word_end = 0;
		start_word(end);
	}
	now = t > now ? t : now;
}

static u32 status(void) { return (!ntx ? MX51_ECSPI_INT_TEEN : 0) | (nrx ? MX51_ECSPI_STAT_RR : 0); }

static u32 readl(const void *a)
{
	unsigned int r = (const char *)a - regs;
	u32 v;

	run_until(now + 150);
	if (r == MX51_ECSPI_STAT) {
		polls += !in_irq && !nrx;
		return status();
	}
	if (r == MX51_ECSPI_CTRL)
		return ctrl;
	if (r != MXC_CSPIRXDATA)
		return 0;
	irq_reads += in_irq;
	if (!nrx) {
		fault = "a read of the empty RX FIFO";
		return 0;
	}
	v = rxf[0];
	memmove(rxf, rxf + 1, --nrx * 4);
	return v;
}

static void writel(u32 v, void *a)
{
	unsigned int r = (char *)a - regs;

	run_until(now + 100);
	if (r == MXC_CSPITXDATA) {
		if (ntx == 64)
			fault = "the TX FIFO ran over";
		else
			txf[ntx++] = v;
	} else if (r == MX51_ECSPI_CTRL) {
		ctrl = v & ~MX51_ECSPI_CTRL_XCH;
		if (v & MX51_ECSPI_CTRL_XCH && !stuck)
			start_word(now);
	} else if (r == MX51_ECSPI_INT) {
		intr = v;
	}
}
#define readl_relaxed readl
#define writel_relaxed writel

static ktime_t ktime_get(void) { run_until(now + 200); return now; }
#define ktime_add_us(t, us) ((t) + (us) * 1000LL)
#define ktime_after(a, b) ((a) > (b))
static unsigned int polling_limit_us = 30;
static int64_t wake_ns;

static void complete(struct completion *c) { c->done = true; }
static void reinit_completion(struct completion *c) { c->done = false; }
static irqreturn_t interrupt(struct spi_imx_data *d);
static struct spi_imx_data d;

static unsigned long wait_for_completion_timeout(struct completion *c, unsigned long jiffies)
{
	for (int i = 0; i < 100000; i++) {
		if (c->done) {
			c->done = false;
			run_until(now + wake_ns);
			return 1;
		}
		if (status() & intr || (early && intr & MX51_ECSPI_INT_TEEN)) {
			early = false;
			irqs++;
			in_irq = true;
			interrupt(&d);
			in_irq = false;
		} else if (word_end) {
			run_until(word_end);
		} else {
			return 0;
		}
	}
	fault = "an interrupt storm";
	return 0;
}

#include "spi-under-test.h"

static irqreturn_t interrupt(struct spi_imx_data *s)
{
	run_until(now + 1000);
#if HARDIRQ
	if (spi_imx_hardirq(0, s) != IRQ_WAKE_THREAD)
		return IRQ_HANDLED;
#endif
	run_until(now + wake_ns);
	return spi_imx_isr(0, s);
}

static int prepare_transfer(struct spi_imx_data *s, struct spi_device *spi)
{
	ctrl = MX51_ECSPI_CTRL_ENABLE | (s->bits_per_word - 1) << MX51_ECSPI_CTRL_BL_OFFSET;
	return 0;
}

static struct spi_imx_devtype_data imx51 = {
	.intctrl = mx51_ecspi_intctrl, .prepare_transfer = prepare_transfer, .trigger = mx51_ecspi_trigger,
	.rx_available = mx51_ecspi_rx_available, .reset = mx51_ecspi_reset, .fifo_size = 64, .dynamic_burst = true,
};

static int failed;

/* One transfer. want: 1 one interrupt that reads nothing, 0 the interrupt reads, -1 either. */
static void check(unsigned int len, unsigned int width, bool cs_word, u32 hz, int want)
{
	static u8 tx[1100], rx[1100];
	struct spi_controller c = { .data = &d };
	struct spi_device spi = { .controller = &c, .mode = cs_word ? SPI_CS_WORD : 0 };
	struct spi_transfer t = { .tx_buf = tx, .rx_buf = rx, .len = len, .speed_hz = hz, .bits_per_word = width };
	unsigned int words = cs_word ? len / (width / 8) : DIV_ROUND_UP(len, 4);
	const char *why = NULL;
	int ret;

	for (unsigned int i = 0; i < sizeof(tx); i++)
		tx[i] = i * 167 + len;
	memset(rx, 0x5a, sizeof(rx));
	d = (struct spi_imx_data){ .controller = &c, .base = regs, .devtype_data = &imx51 };
	ntx = nrx = intr = irqs = irq_reads = polls = burst = 0;
	word_end = 0;
	fault = NULL;
	clock_hz = hz;
	spi_imx_setupxfer(&spi, &t);
	ret = spi_imx_pio_transfer(&spi, &t);

	if (stuck)
		why = ret == -ETIMEDOUT ? NULL : "a dead controller was not reported";
	else if (ret)
		why = "the transfer failed";
	for (unsigned int i = 0; !stuck && !why && i < len; i++)
		if (rx[i] != (u8)~tx[i])
			why = "wrong data";
	if (!why && rx[len] != 0x5a)
		why = "data after the end";
	if (!why && !stuck && (ntx || nrx || intr || burst))
		why = "the controller is not idle afterwards";
	if (!why && want == 1 && (irqs != 1 || irq_reads))
		why = "more than one interrupt, or data read in it";
	if (!why && want == 1 && words == 1 && polls)
		why = "the caller polled for a single word";
	if (!why && want == 0 && !irq_reads)
		why = "the caller waited actively";
	if (fault)
		why = fault;
	if (why && failed++ < 8)
		fprintf(stderr, "SPI_FAIL %u bytes, %u bits%s, %u Hz, wake %lld ns, gap %lld ns, limit %u us: %s (%d interrupts)\n",
			len, width, cs_word ? " with CS_WORD" : "", hz, (long long)wake_ns, (long long)gap, polling_limit_us, why, irqs);
}

int main(void)
{
	static const unsigned int lens[] = { 1, 2, 3, 4, 5, 8, 31, 32, 33, 64, 100, 128, 200, 252, 255, 256, 257, 300, 512, 513, 1000 };
	static const unsigned int widths[] = { 8, 16, 32 };
	static const u32 speeds[] = { 100000, 400000, 1500000, 20000000 };
	static const int64_t wakes[] = { 0, 5000, 50000 }, gaps[] = { 0, 2000, 60000 };
	static const unsigned int limits[] = { 30, 0 };
	int n = 0;

	for (unsigned int i = 0; i < 21 * 3 * 2 * 4 * 3 * 3 * 2; i++) {
		unsigned int k = i, len = lens[k % 21], width = widths[(k /= 21) % 3];
		bool cs_word = (k /= 3) % 2;
		u32 hz = speeds[(k /= 2) % 4];
		unsigned int words = cs_word ? len / (width / 8) : DIV_ROUND_UP(len, 4);
		int want = -1;

		wake_ns = wakes[(k /= 4) % 3];
		gap = gaps[(k /= 3) % 3];
		polling_limit_us = limits[(k /= 3) % 2];
		if (len % (width / 8))
			continue;
		if (words == 1 || (words <= 64 && hz >= 1500000 && polling_limit_us && gap <= 2000))
			want = 1;
		else if (hz < 1000000 || !polling_limit_us || words > 64)
			want = 0;
		check(len, width, cs_word, hz, want);
		n++;
	}
	polling_limit_us = 30;
	gap = 0;
	for (unsigned int i = 0; i < 21 * 3; i++) {
		if (lens[i % 21] % 4)
			continue;
		early = true;
		check(lens[i % 21], 32, true, speeds[1 + i / 21], -1), n++;
	}
	stuck = true;
	for (polling_limit_us = 0; polling_limit_us <= 30; polling_limit_us += 30)
		check(128, 32, true, 1500000, -1), n++;
	printf("SPI_%s %d transfers, %d wrong\n", failed ? "FAIL" : "OK", n, failed);
	return failed != 0;
}
