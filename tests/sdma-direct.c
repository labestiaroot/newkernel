// SPDX-License-Identifier: GPL-2.0-only
/* Which context serves each SDMA completion with ssi_direct_irq on and off. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "SDMA case %s, line %d: %s\n", name, __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
typedef uintptr_t dma_addr_t;
typedef int irqreturn_t;
enum dma_status { DMA_IN_PROGRESS, DMA_COMPLETE, DMA_ERROR };
enum { IMX_DMATYPE_SSI_SP, IMX_DMATYPE_HDMI, IMX_DMATYPE_UART, IMX_DMATYPE_CSPI };
enum { SDMA_H_INTR, SDMA_H_STATSTOP, SDMA_H_START };
enum { IMX_DMA_SG_LOOP = 1, BD_DONE = 1, BD_RROR = 16, MAX_DMA_CHANNELS = 32 };
enum { IRQ_HANDLED = 1, IRQ_WAKE_THREAD = 2, EIO = 5 };
struct virt_dma_desc { unsigned int tx; };
#include <sdma-types.h>

struct sdma_channel {
	struct { bool lock; } vc;
	struct sdma_desc *desc;
	struct sdma_engine *sdma;
	enum dma_status status;
	unsigned int channel, flags, peripheral_type;
};
struct sdma_engine {
	struct sdma_channel channel[MAX_DMA_CHANNELS];
	u32 regs[3];
	u32 late_peers, deferred;
	bool direct_ssi;
	unsigned int cyclic_errors, cyclic_restarts;
};

enum { SPI = 3, UART = 9, SSI_LOW = 4, SSI_HIGH = 20 };
static const char *name = "setup";
static struct sdma_engine engine;
static struct sdma_desc descs[MAX_DMA_CHANNELS], fresh;
static struct sdma_buffer_descriptor bds[MAX_DMA_CHANNELS][2], fresh_bd;
static bool hard, irqs_off, bh_off, tasklet;
static unsigned int periods[MAX_DMA_CHANNELS], finished[MAX_DMA_CHANNELS], tasklets, order[8], served;
static unsigned int raise_during_thread;
static bool stop_during_thread;

#define BIT(n) (1UL << (n))
#define unlikely(x) (x)
#define READ_ONCE(x) (*(const volatile __typeof__(x) *)&(x))
#define WRITE_ONCE(x, value) (*(volatile __typeof__(x) *)&(x) = (value))
#define fls(x) (32 - __builtin_clz((u32)(x)))
#define __clear_bit(n, p) (*(p) &= ~BIT(n))
#define spin_lock(l) do { CHECK(!*(l) && irqs_off); *(l) = true; } while (0)
#define spin_unlock(l) do { CHECK(*(l)); *(l) = false; } while (0)
#define atomic_inc(p) (++*(p))
#define atomic_read(p) snapshot(p)
#define atomic_or(v, p) (*(p) |= (v))
#define atomic_andnot(v, p) (*(p) &= ~(v))
#define dma_rmb() ((void)0)
#define dma_wmb() ((void)0)
#define dev_dbg_ratelimited(...)
#define vchan_cyclic_callback(d) CHECK(false)
#define dmaengine_desc_get_callback_invoke(t, r) period(*(t))
#define vchan_cookie_complete(vd) finish((vd)->tx)
#define sdma_start_desc(c) ((c)->desc = NULL)

static u32 atomic_fetch_andnot(u32 bits, u32 *value)
{
	u32 old = *value;

	*value &= ~bits;
	return old;
}

static void raise_irq(unsigned int c);
static irqreturn_t interrupt(void);

static void replace_spi(void);

/* Lets an interrupt or a stop land just after the thread has read its work. */
static u32 snapshot(u32 *value)
{
	u32 old = *value;

	if (raise_during_thread) {
		raise_irq(raise_during_thread);
		raise_during_thread = 0;
		CHECK(interrupt() == IRQ_WAKE_THREAD);
	}
	if (stop_during_thread)
		replace_spi();
	stop_during_thread = false;
	return old;
}

static void local_bh_disable(void) { CHECK(!hard && !bh_off); bh_off = true; }
static void local_irq_disable(void) { CHECK(!irqs_off); irqs_off = true; }

static void local_irq_enable(void) { CHECK(irqs_off); irqs_off = false; }

static void local_bh_enable(void)
{
	CHECK(bh_off && !irqs_off);
	bh_off = false;
	tasklets += tasklet;
	tasklet = false;
}

static u32 readl_relaxed(u32 *reg) { return *reg; }
static u32 readl(u32 *reg) { return *reg; }
static void writel_relaxed(u32 bits, u32 *reg) { *reg &= ~bits; }

/* Only a stopped channel may start, under its lock and with interrupts off. */
static void writel(u32 bits, u32 *reg)
{
	CHECK(reg == &engine.regs[SDMA_H_START] && bits == BIT(UART) && irqs_off);
	CHECK(engine.channel[UART].vc.lock && !(engine.regs[SDMA_H_STATSTOP] & bits));
	engine.regs[SDMA_H_STATSTOP] |= bits;
}

static void period(unsigned int channel)
{
	CHECK(irqs_off && !engine.channel[channel].vc.lock);
	if (engine.direct_ssi)
		CHECK(hard == (engine.channel[channel].peripheral_type == IMX_DMATYPE_SSI_SP));
	periods[channel]++;
	order[served++] = channel;
}

/* A tasklet raised here runs when the forced thread enables bottom halves. */
static void finish(unsigned int channel)
{
	CHECK(irqs_off && engine.channel[channel].vc.lock);
	if (engine.direct_ssi)
		CHECK(!hard && bh_off);
	finished[channel]++;
	order[served++] = channel;
	tasklet = true;
}

#include <sdma-irq.h>


static void add(unsigned int c, unsigned int type, unsigned int flags)
{
	descs[c] = (struct sdma_desc){ .vd.tx = c, .num_bd = flags ? 2 : 1,
				       .sdmac = &engine.channel[c], .bd = bds[c], .period_len = 64 };
	engine.channel[c] = (struct sdma_channel){ .desc = &descs[c], .sdma = &engine, .channel = c,
						   .flags = flags, .peripheral_type = type };
	bds[c][0].mode.status = bds[c][1].mode.status = BD_DONE;
	engine.regs[SDMA_H_STATSTOP] |= BIT(c);
}

static void raise_irq(unsigned int c)
{
	bds[c][descs[c].buf_tail].mode.status = 0;
	engine.regs[SDMA_H_INTR] |= BIT(c);
}

static irqreturn_t interrupt(void)
{
	bool was_off = irqs_off;
	irqreturn_t ret;

	hard = irqs_off = true;
	ret = sdma_int_handler(0, &engine);
	hard = false;
	irqs_off = was_off;
	CHECK(!engine.regs[SDMA_H_INTR]);
	return ret;
}

static void start(const char *test, bool direct)
{
	name = test;
	engine = (struct sdma_engine){ .direct_ssi = direct };
	tasklets = served = 0;
	for (unsigned int i = 0; i < MAX_DMA_CHANNELS; i++)
		periods[i] = finished[i] = 0;
	add(SSI_LOW, IMX_DMATYPE_SSI_SP, IMX_DMA_SG_LOOP);
	add(SSI_HIGH, IMX_DMATYPE_SSI_SP, IMX_DMA_SG_LOOP);
	add(UART, IMX_DMATYPE_UART, IMX_DMA_SG_LOOP);
	add(SPI, IMX_DMATYPE_CSPI, 0);
}

/* Stop SPI as sdma_terminate_all() does (tests/sdma-rings.c), then start a new transfer. */
static void replace_spi(void)
{
	atomic_andnot(BIT(SPI), &engine.deferred);
	fresh = (struct sdma_desc){ .vd.tx = SPI, .num_bd = 1, .bd = &fresh_bd };
	fresh_bd.mode.status = BD_DONE;
	engine.channel[SPI].desc = &fresh;
}

int main(void)
{
	start("audio only", true);
	raise_irq(SSI_LOW);
	raise_irq(SSI_HIGH);
	CHECK(interrupt() == IRQ_HANDLED && !engine.deferred);
	CHECK(periods[SSI_LOW] == 1 && periods[SSI_HIGH] == 1 && order[0] == SSI_HIGH);
	CHECK((bds[SSI_LOW][0].mode.status & BD_DONE) && (bds[SSI_HIGH][0].mode.status & BD_DONE));

	start("audio with panel and MIDI", true);
	raise_irq(SPI);
	raise_irq(SSI_LOW);
	raise_irq(UART);
	CHECK(interrupt() == IRQ_WAKE_THREAD && engine.deferred == (BIT(SPI) | BIT(UART)));
	CHECK(periods[SSI_LOW] == 1 && !periods[UART] && !finished[SPI] && !tasklet);
	CHECK(engine.channel[SPI].desc == &descs[SPI]);
	CHECK(sdma_deferred_handler(0, &engine) == IRQ_HANDLED && !engine.deferred && !irqs_off);
	CHECK(periods[UART] == 1 && finished[SPI] == 1 && tasklets == 1);
	CHECK(order[1] == UART && order[2] == SPI);
	CHECK(engine.channel[SPI].status == DMA_COMPLETE && !engine.channel[SPI].desc);
	CHECK(sdma_deferred_handler(0, &engine) == IRQ_HANDLED && finished[SPI] == 1);

	for (unsigned int during = 0; during < 2; during++) {
		start(during ? "stop during the thread" : "stop before the thread", true);
		raise_irq(SPI);
		raise_irq(UART);
		CHECK(interrupt() == IRQ_WAKE_THREAD);
		if (during)
			stop_during_thread = true;
		else
			replace_spi();
		sdma_deferred_handler(0, &engine);
		CHECK(engine.channel[SPI].desc == &fresh && !finished[SPI] && !tasklets);
		CHECK(periods[UART] == 1 && !engine.deferred);
	}

	start("stopped before the interrupt", true);
	raise_irq(SPI);
	engine.channel[SPI].desc = NULL;
	CHECK(interrupt() == IRQ_HANDLED && !engine.deferred);

	start("interrupt during the thread", true);
	raise_irq(UART);
	CHECK(interrupt() == IRQ_WAKE_THREAD);
	raise_during_thread = SPI;
	sdma_deferred_handler(0, &engine);
	CHECK(periods[UART] == 1 && !finished[SPI] && engine.deferred == BIT(SPI));
	sdma_deferred_handler(0, &engine);
	CHECK(finished[SPI] == 1 && !engine.deferred && tasklets == 1);

	start("MIDI ran dry before the thread", true);
	raise_irq(UART);
	CHECK(interrupt() == IRQ_WAKE_THREAD);
	engine.regs[SDMA_H_STATSTOP] &= ~BIT(UART);
	CHECK(sdma_deferred_handler(0, &engine) == IRQ_HANDLED && !irqs_off);
	CHECK(engine.cyclic_restarts == 1 && (engine.regs[SDMA_H_STATSTOP] & BIT(UART)));

	start("option off", false);
	raise_irq(SPI);
	raise_irq(SSI_LOW);
	raise_irq(UART);
	CHECK(interrupt() == IRQ_HANDLED && !engine.deferred);
	CHECK(periods[SSI_LOW] == 1 && periods[UART] == 1 && finished[SPI] == 1);

	puts("SDMA interrupt context cases passed");
	return 0;
}
