// SPDX-License-Identifier: GPL-2.0-only
/* Host check of spi-imx PIO transfers against a model of the i.MX6 eCSPI and its interrupt. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

struct completion { unsigned int done; };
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
static bool held, hung, in_thread;	/* held: the controller stopped in the middle of a word */
static int words_left = -1;		/* it stops after so many words */
static int irqs, irq_reads, polls;	/* polls: looks for data in vain */
static int64_t poll_start, longest_poll;
static const char *fault;

static void start_word(int64_t at)
{
	if (!ntx || word_end || stuck)
		return;
	if (!burst)
		burst = (ctrl >> MX51_ECSPI_CTRL_BL_OFFSET & 0xfff) + 1;
	bits = burst % 32 ? burst % 32 : 32;	/* only the first word of a burst can be shorter */
	burst -= bits;
	word = txf[0];
	memmove(txf, txf + 1, --ntx * 4);
	if (!words_left) {
		stuck = held = hung = true;
		return;
	}
	words_left -= words_left > 0;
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

static u32 read_register(const void *a)
{
	unsigned int r = (const char *)a - regs;
	u32 v;

	run_until(now + 150);
	if (r == MX51_ECSPI_STAT) {
		if (!in_irq && !in_thread) {
			polls += !nrx;
			poll_start = nrx ? 0 : poll_start ? poll_start : now;
			if (poll_start && now - poll_start > longest_poll)
				longest_poll = now - poll_start;
			if (longest_poll > 1000000000) {
				fprintf(stderr, "SPI_FAIL the caller polls without end\n");
				exit(1);
			}
		}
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

static void write_register(u32 v, void *a)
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
		if (v & MX51_ECSPI_CTRL_XCH)
			start_word(now);
	} else if (r == MX51_ECSPI_INT) {
		intr = v;
	}
}

/* In the mixed run, an interrupt can come before and after each access. */
static void maybe_interrupt(void);
static u32 readl(const void *a)
{
	u32 v;

	maybe_interrupt();
	v = read_register(a);
	maybe_interrupt();
	return v;
}

static void writel(u32 v, void *a)
{
	maybe_interrupt();
	write_register(v, a);
	maybe_interrupt();
}
#define readl_relaxed readl
#define writel_relaxed writel

static ktime_t ktime_get(void) { run_until(now + 200); return now; }
#define ktime_add_us(t, us) ((t) + (us) * 1000LL)
#define ktime_after(a, b) ((a) > (b))
static unsigned int polling_limit_us = 30;
static int64_t wake_ns;

static void complete(struct completion *c)
{
	if (intr)
		fault = "the caller is woken before the interrupt is off";
	c->done++;
}
static void reinit_completion(struct completion *c) { c->done = 0; }
static struct spi_imx_data d;
static bool mixed, thread_due, transferring, revives;

static uint32_t random_state = 1;
static uint32_t rnd(uint32_t n)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return random_state % n;
}

/* Take the interrupt, or run its thread. now_or_later: not at once in the mixed run. */
static bool serve(bool now_or_later);

static unsigned long wait_for_completion_timeout(struct completion *c, unsigned long jiffies)
{
	poll_start = 0;
	for (int i = 0; i < 100000; i++) {
		if (c->done) {
			c->done--;
			run_until(now + wake_ns);
			return 1;
		}
		if (serve(false))
			continue;
		if (word_end) {
			run_until(word_end);
			continue;
		}
		if (stuck && revives && !d.count) {
			/* The answer comes just after the driver has given up. Only with
			 * all words handed over: a late thread sends the rest of a longer
			 * transfer, as it did before.
			 */
			stuck = false;
			words_left = -1;
			word_end = held ? now : 0;
			held = false;
			start_word(now);
			while (word_end)
				run_until(word_end);
		}
		return 0;
	}
	fault = "an interrupt storm";
	return 0;
}

#include "spi-under-test.h"

static bool serve(bool now_or_later)
{
	if (in_irq || in_thread)
		return false;
	if (thread_due) {
		/* After a timeout the thread runs at once. The driver does not keep a
		 * late one away while it empties the FIFO, neither before nor now.
		 */
		if (now_or_later && !hung && rnd(3))
			return false;
		if (mixed && !transferring)
			fault = "the interrupt thread runs after the transfer";
		thread_due = false;
		run_until(now + wake_ns);
		in_thread = true;
		in_irq = !mixed;	/* its reads count as those of the interrupt */
		spi_imx_isr(0, &d);
		in_irq = in_thread = false;
		return true;
	}
	if (!(status() & intr) && !(early && intr & MX51_ECSPI_INT_TEEN))
		return false;
	if (now_or_later && rnd(3))
		return false;
	early = false;
	irqs++;
	in_irq = true;
	run_until(now + 1000);
#if HARDIRQ
	thread_due = spi_imx_hardirq(0, &d) == IRQ_WAKE_THREAD;
#else
	thread_due = true;
#endif
	in_irq = false;
	return true;
}

static void maybe_interrupt(void)
{
	if (!mixed || in_irq)
		return;
	if (!in_thread && !rnd(40)) {
		int64_t before = now;

		/* Something else runs in place of the caller. */
		run_until(now + rnd(100000));
		poll_start += poll_start ? now - before : 0;
	}
	while (serve(true))
		;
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

/* Transfers one after the other on the same state, as the SPI core sends them. */
static void one_of_many(void)
{
	static const unsigned int lens[] = { 1, 2, 4, 5, 8, 33, 64, 100, 128, 252, 256, 257, 300, 512, 1000 };
	static const u32 speeds[] = { 100000, 400000, 1500000, 20000000 };
	static u8 sent[1100], answer[1100];
	static struct spi_controller c = { .data = &d };
	static struct spi_device spi = { .controller = &c };
	unsigned int width = 8 << rnd(3), len = lens[rnd(15)] & ~(width / 8 - 1), null = rnd(5);
	struct spi_transfer t = { .tx_buf = null == 1 ? NULL : sent, .rx_buf = null == 2 ? NULL : answer, .len = len,
				  .speed_hz = speeds[rnd(4)], .bits_per_word = width };
	bool dead = !rnd(20);
	const char *why = NULL;
	int64_t start;
	int ret;

	if (!len)
		return;
	for (unsigned int i = 0; i < sizeof(sent); i++)
		sent[i] = rnd(256);
	memset(answer, 0x5a, sizeof(answer));
	spi.mode = rnd(2) ? SPI_CS_WORD : 0;
	clock_hz = t.speed_hz;
	polling_limit_us = rnd(4) ? 30 : 0;
	gap = rnd(4) ? 0 : rnd(2) ? 2000 : 60000;
	wake_ns = rnd(3) * 7000;
	fault = NULL;
	longest_poll = poll_start = 0;
	spi_imx_setupxfer(&spi, &t);
	while (mx51_ecspi_rx_available(&d))
		readl(d.base + MXC_CSPIRXDATA);
	/* A dead controller stops at once or after some words, and may answer too late. */
	words_left = dead ? (int)rnd(40) : -1;
	stuck = held = hung = false;
	revives = rnd(2);
	transferring = true;
	start = now;
	ret = spi_imx_pio_transfer(&spi, &t);
	transferring = false;
	if (ret && ret != -ETIMEDOUT)
		why = "an unknown error";
	else if (ret && !hung)
		why = "the transfer failed";
	else if (!ret && hung)
		why = "a dead controller was not reported";
	for (unsigned int i = 0; !ret && !why && null != 2 && i < len; i++) {
		u8 word_part = null == 1 ? 0 : sent[i];

		if (answer[i] != (u8)~word_part)
			why = "wrong data";
	}
	if (!why && (answer[len] != 0x5a || (null == 2 && answer[0] != 0x5a)))
		why = "data where none belongs";
	if (!why && (nrx || intr))
		why = "words in the RX FIFO, or an interrupt still enabled";
	if (!why && longest_poll > polling_limit_us * 1000LL + 2000)
		why = "the caller polled for too long";
	if (fault)
		why = fault;
	if (ret) {	/* the SPI core disables the controller between messages */
		ntx = burst = 0;
		word_end = 0;
	}
	stuck = held = thread_due = false;
	words_left = -1;
	if (why && failed++ < 8)
		fprintf(stderr, "SPI_FAIL mixed: %u bytes, %u bits%s, %u Hz, buffers %u, %lld ns: %s\n", len, width,
			spi.mode ? " with CS_WORD" : "", clock_hz, null, (long long)(now - start), why);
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
	stuck = false;
	mixed = true;
	d = (struct spi_imx_data){ .base = regs, .devtype_data = &imx51 };
	ntx = nrx = intr = burst = 0;
	word_end = 0;
	for (unsigned int i = 0; i < 200000; i++)
		one_of_many(), n++;
	printf("SPI_%s %d transfers, %d wrong\n", failed ? "FAIL" : "OK", n, failed);
	return failed != 0;
}
