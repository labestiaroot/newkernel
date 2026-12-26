// SPDX-License-Identifier: GPL-2.0-only
/*
 * The driver, its chip, a program that sends, the computer at the other end, the
 * interrupt, the timers and whoever switches the port off. Each has its own stack
 * and can go on at any step of the others. Who needs a lock that is held waits.
 */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

/* What the kernel's headers provide */
typedef uint8_t u8, __u8;
typedef uint16_t u16, __u16, __le16;
typedef uint32_t u32, __u32, __le32;
typedef int64_t s64, ktime_t;
typedef unsigned int gfp_t, dma_addr_t;
typedef int irqreturn_t;
typedef struct { bool held; } spinlock_t;
typedef struct { int n; } atomic_t;
struct list_head { struct list_head *next, *prev; };
struct timer_list { void (*fn)(struct timer_list *); bool armed; };
struct device { int unused; };
struct device_attribute { int unused; };
struct platform_device { struct device dev; void *data; };
struct of_device_id { const char *compatible; };
struct platform_driver {
	int (*probe)(struct platform_device *);
	void (*remove_new)(struct platform_device *), (*shutdown)(struct platform_device *);
	struct { const char *name; const struct of_device_id *of_match_table; } driver;
};
struct gpio_desc;
#define __iomem
#define __bitwise
#define __packed __attribute__((packed))
#define __attribute_const__
#define __DECLARE_FLEX_ARRAY(type, name) struct { struct { } none_##name; type name[]; }
#define ATOMIC_INIT(x) { x }
#define atomic_read(a) ((a)->n)
#define atomic_set(a, x) ((a)->n = (x))
#define atomic_inc(a) ((a)->n++)
#define GFP_KERNEL 0
#define IRQ_NONE 0
#define IRQ_HANDLED 1
#define le16_to_cpu(x) (x)
#define cpu_to_le16(x) (x)
#define __le16_to_cpu(x) (x)
#define min(a, b) ({ __typeof__(a) a_ = (a); __typeof__(b) b_ = (b); a_ < b_ ? a_ : b_; })
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define list_entry container_of
#define list_empty(l) ((l)->next == (l))
#define list_is_first(l, head) ((head)->next == (l))
#define list_for_each_entry(p, head, member) \
	for (p = list_entry((head)->next, __typeof__(*p), member); &p->member != (head); \
	     p = list_entry(p->member.next, __typeof__(*p), member))
static void INIT_LIST_HEAD(struct list_head *l) { l->next = l->prev = l; }
static void list_add_tail(struct list_head *n, struct list_head *l)
{
	n->prev = l->prev;
	n->next = l;
	l->prev = l->prev->next = n;
}
static void list_del_init(struct list_head *n)
{
	n->prev->next = n->next;
	n->next->prev = n->prev;
	INIT_LIST_HEAD(n);
}
static unsigned long jiffies;
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define HZ 250
#define msecs_to_jiffies(x) (x)
#define ktime_get() ((ktime_t)0)
#define ktime_us_delta(a, b) ((s64)0)
#define mdelay(x) ((void)0)
#define udelay(x) ((void)0)
#define cpu_relax() yield()
#define usleep_range(a, b) sleeps()
static void sleeps(void);
#define READ_ONCE(x) (other_side(2), (x))
static void other_side(int);
#define timer_setup(t, f, flags) ((t)->fn = (f))
#define mod_timer(t, when) ((t)->armed = true)
#define timer_delete(t) ((t)->armed = false)
#define timer_delete_sync(t) ((t)->armed = false)
#define from_timer(var, t, member) container_of(t, __typeof__(*var), member)
#define spin_lock_init(l) ((l)->held = false)
#define spin_lock_irqsave(l, f) ((f) = irqs_off(), spin_lock(l))
#define spin_unlock_irqrestore(l, f) (spin_unlock(l), irqs_back(f))
static unsigned long irqs_off(void);
static void irqs_back(unsigned long);
#define pr_err(...) ((void)0)
#define dev_err(...) ((void)0)
#define dev_warn(...) ((void)0)
#define dev_info(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define dev_warn_ratelimited(...) ((void)0)
#define dev_err_probe(d, e, ...) (e)
#define IS_ERR(p) false
#define PTR_ERR(p) 0
#define DEVICE_ATTR_RW(x) struct device_attribute dev_attr_##x
#define sysfs_emit(buf, ...) sprintf(buf, __VA_ARGS__)
#define device_create_file(d, a) 0
#define device_remove_file(d, a) ((void)0)
#define device_property_read_bool(d, n) false
#define device_property_read_u32(d, n, v) 0
#define devm_kzalloc(d, n, f) calloc(1, n)
#define devm_platform_ioremap_resource(p, n) ((void *)chip)
#define devm_gpiod_get_optional(d, n, f) NULL
#define gpiod_set_value_cansleep(g, v) ((void)0)
#define platform_get_irq(p, n) 1
#define platform_set_drvdata(p, d) ((p)->data = (d))
#define platform_get_drvdata(p) ((p)->data)
#define devm_request_irq(d, irq, f, flags, name, arg) (handler = (f), 0)
#define usb_add_gadget_udc(d, g) 0
#define usb_del_gadget_udc(g) ((void)0)
#define usb_gadget_set_state(g, s) ((g)->state = (s))
#define usb_gadget_udc_reset(g, d) (d)->disconnect(g)
#define MODULE_DEVICE_TABLE(a, b) struct device
#define MODULE_AUTHOR(x) struct device
#define MODULE_DESCRIPTION(x) struct device
#define MODULE_LICENSE(x) struct device
#define MODULE_ALIAS(x) struct device
#define module_platform_driver(d) static struct platform_driver *driver = &d
#define EXPORT_SYMBOL_GPL(x) struct device

static void spin_lock(spinlock_t *), spin_unlock(spinlock_t *), yield(void);
static u16 readw_relaxed(const void *);
static void writew_relaxed(u16, void *);
static void *kzalloc(size_t, gfp_t);
static void kfree(const void *);
static char chip[0x300];
static irqreturn_t (*handler)(int, void *);

#include "ch9-under-test.h"
struct usb_ep_ops;
struct usb_ss_ep_comp_descriptor;
struct scatterlist;
#include "gadget-under-test.h"
static void usb_gadget_giveback_request(struct usb_ep *, struct usb_request *);
#define usb_ep_set_maxpacket_limit(e, n) ((e)->maxpacket = (e)->maxpacket_limit = (n))
struct usb_ep_ops {
	int (*enable)(struct usb_ep *, const struct usb_endpoint_descriptor *), (*disable)(struct usb_ep *);
	struct usb_request *(*alloc_request)(struct usb_ep *, gfp_t);
	void (*free_request)(struct usb_ep *, struct usb_request *);
	int (*queue)(struct usb_ep *, struct usb_request *, gfp_t), (*dequeue)(struct usb_ep *, struct usb_request *);
	int (*set_halt)(struct usb_ep *, int), (*fifo_status)(struct usb_ep *);
	void (*fifo_flush)(struct usb_ep *);
};
struct usb_gadget;
struct usb_gadget_driver {
	void (*disconnect)(struct usb_gadget *), (*suspend)(struct usb_gadget *), (*resume)(struct usb_gadget *);
	int (*setup)(struct usb_gadget *, const struct usb_ctrlrequest *);
};
struct usb_gadget_ops {
	int (*get_frame)(struct usb_gadget *), (*wakeup)(struct usb_gadget *), (*pullup)(struct usb_gadget *, int);
	int (*udc_start)(struct usb_gadget *, struct usb_gadget_driver *), (*udc_stop)(struct usb_gadget *);
};
struct usb_gadget {
	const struct usb_gadget_ops *ops;
	const char *name;
	struct usb_ep *ep0;
	struct list_head ep_list;
	enum usb_device_speed speed, max_speed;
	enum usb_device_state state;
};
#include "s1r72v27_udc.c"

enum who { PROGRAM, IRQ, TIMER, COMPUTER, SWITCH, SIDES };
enum { CRASHED, FREED, NO_REQUEST, TWO, WRONG, STUCK, LATE, ORDER, LEFT, DEAD, SEEN, WAITED, HURRY, FAULTS };
static const char *const faults[] = {
	"crashed", "used a request that was freed", "took something else for a request",
	"selected two FIFOs at once", "sent or delivered wrong bytes",
	"stood still", "gave a request back while the next one was not in the chip yet",
	"served an endpoint before audio, or twice without a look at the cable, the bus and other interrupts",
	"left something behind", "did not connect to the computer",
	"was still connected, or did not let the chip sleep", "held a processor until the chip was awake",
	"told the chip to sleep or wake up before it had finished the last order",
};
static long count[FAULTS], requests, bytes, offs, cancels;
static uint32_t seed = 1;

static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

static ucontext_t scheduler, side[SIDES];
static sigjmp_buf round_ends;
static bool running[SIDES];
static enum who now = SIDES;

static void yield(void) { swapcontext(&side[now], &scheduler); }
static void other_side(int one_in)
{
	if (now != SIDES && rnd() % one_in == 0)
		yield();
}
static void fault(int kind)
{
	count[kind]++;
	siglongjmp(round_ends, 1);
}
static void on_signal(int signal) { fault(CRASHED); }

static void look_at_endpoints(spinlock_t *, bool);
static int waited;	/* how often the holder of the lock has looked at a chip that wakes up */
static void spin_lock(spinlock_t *l)
{
	other_side(4);
	while (l->held)
		yield();
	l->held = true;
	look_at_endpoints(l, false);
	waited = 0;
}
static void spin_unlock(spinlock_t *l)
{
	look_at_endpoints(l, true);
	l->held = false;
	other_side(4);
}

/* Freed memory keeps its content, and nobody gets it again. */
static struct block { S1R72XXX_USBC_REQ req; bool freed; enum who completes; u8 data[2048]; } block[64];
static int blocks;
static struct block *known(struct usb_request *req)
{
	for (int i = 0; i < blocks; i++)
		if (req == &block[i].req.req)
			return &block[i];
	fault(NO_REQUEST);
	return NULL;
}
static void *kzalloc(size_t size, gfp_t flags)
{
	if (size != sizeof(S1R72XXX_USBC_REQ) || blocks == 64)
		abort();
	memset(&block[blocks], 0, sizeof(*block));
	block[blocks].completes = SIDES;
	return &block[blocks++].req;
}
static void kfree(const void *p)
{
	struct block *b = known(&((S1R72XXX_USBC_REQ *)p)->req);

	/* While its completion runs, only that one may free it. */
	if (b->freed || (b->completes != SIDES && b->completes != now))
		fault(FREED);
	b->freed = true;
}

/* The endpoints of the gadget */
enum { TO = 1, FROM = 2, AUDIO = 3, FILES = 4, REQUESTS = 3 };

/* The chip: one FIFO for each endpoint, and the registers that do something */
static u8 reg[0x140];
static struct { u8 data[1024]; int count; } fifo[S1R72_MAX_ENDPOINT];
#define CONTROL(n) reg[rcD_S1R72_EPxControl((n) - 1)]
#define CONFIG(n) reg[rcD_S1R72_EPxConfig((n) - 1)]
/* The endpoint whose packet is on its way to the computer, and a ForceNAK that waits for its end */
static int on_its_way;
static bool nak_waits;
/* The computer has paused the bus, and the chip then sleeps until it goes on. */
static bool paused;
/* The port is going off the bus. */
static bool leaves;
static long pauses;
static bool asleep(void) { return reg[rcPM_Control_0] == SLEEP; }
/* Falling asleep and waking up take a while. PM_State shows the old state until then. */
static int changing;
static u8 next_state;
static bool loses;	/* the next report of the end */
static bool connected(void) { return (reg[rcD_S1R72_XcvrControl] & 3) != S1R72_OpMode_NonDriving; }
static void time_passes(void)
{
	static int steps;

	jiffies += !(++steps % 8);
	if (changing && !--changing) {
		reg[rcPM_Control_0] = next_state;
		/* Off the bus, the line does not rest either. */
		if (next_state == SLEEP && !connected())
			reg[rcD_S1R72_SIE_IntStat] |= S1R72_NonJ;
		if (!loses)
			reg[rcMainIntStat] |= FinishedPM;
		loses = false;
	}
}
/* In CPU_Cut the first access only wakes up the chip's side of the bus. */
static bool cut;
static bool deaf(void) { return asleep() || (changing && next_state == SLEEP); }
/* The chip's manual, 2.3: a sleeping chip reads and writes only these bits. It keeps the others. */
static u8 works(int at)
{
	if (!deaf())
		return 0xff;
	switch (at) {
	case rcMainIntStat: case rcMainIntEnb: return DevInt | FinishedPM;
	case rcDeviceIntStat: case rcDeviceIntEnb: return D_VBUS_Changed | D_SIE_IntStat;
	case rcD_S1R72_SIE_IntStat: case rcD_S1R72_SIE_IntEnb: return S1R72_NonJ;
	case rcD_USB_Status: return S1R72_VBUS | S1R72_LineState;
	case rcPM_Control_0: case rcRevisionNum: case rcChipReset: case rcCPUConfig: return 0xff;
	}
	return 0;
}
/* How often the interrupt has served each endpoint since it last looked at the cable and the bus */
static int turns[S1R72_MAX_ENDPOINT];
static u8 waiting;	/* which ones it has seen waiting */
static bool audio_came;	/* during the last turn */
static int held[S1R72_MAX_ENDPOINT];	/* turns since interrupts were on */
static bool irqs_are_off[SIDES + 1];
static unsigned long irqs_off(void)
{
	bool were = irqs_are_off[now];
	irqs_are_off[now] = true;
	return were;
}
static void irqs_back(unsigned long were)
{
	irqs_are_off[now] = were;
	if (!were && now == IRQ)
		memset(held, 0, sizeof(held));
}
static int gives_back;	/* it runs a completion, which can cancel others */
#define SENDS (rcD_S1R72_EPaIntStat - 1)
#define ENABLES (rcD_S1R72_EPaIntEnb - 1)

static void status(void)
{
	u8 ep = 0;

	for (int n = 1; n < S1R72_MAX_ENDPOINT; n++)
		ep |= !!(reg[SENDS + n] & reg[ENABLES + n]) << (n - 1);
	reg[rcD_S1R72_EPrIntStat] = ep;
	reg[rcDeviceIntStat] &= ~(D_EPrIntStat | D_EP0IntStat | D_SIE_IntStat);
	reg[rcDeviceIntStat] |= reg[rcD_S1R72_SIE_IntStat] & reg[rcD_S1R72_SIE_IntEnb] ? D_SIE_IntStat : 0;
	reg[rcDeviceIntStat] |= ep & reg[rcD_S1R72_EPrIntEnb] ? D_EPrIntStat : 0;
	reg[rcMainIntStat] &= ~DevInt;
	reg[rcMainIntStat] |= reg[rcDeviceIntStat] & reg[rcDeviceIntEnb] ? DevInt : 0;
}

/* The chip's manual: the CPU may be joined to only one FIFO at any given time. */
static int joined(u8 way)
{
	int found = -1;

	for (int n = 0; n < S1R72_MAX_ENDPOINT; n++) {
		if (!(reg[rcAREA0Join_0 + 2 * n] & (S1R72_JoinCPU_Rd | S1R72_JoinCPU_Wr)))
			continue;
		if (found >= 0)
			fault(TWO);
		found = n;
	}
	return found >= 0 && reg[rcAREA0Join_0 + 2 * found] & way ? found : -1;
}

static u8 pop(int n)
{
	u8 first;

	if (n < 0 || !fifo[n].count)
		fault(WRONG);
	first = fifo[n].data[0];
	memmove(fifo[n].data, fifo[n].data + 1, --fifo[n].count);
	return first;
}

static void push(int n, u8 byte)
{
	if (n < 0 || fifo[n].count == epx_max_packet_tbl[n])
		fault(WRONG);
	fifo[n].data[fifo[n].count++] = byte;
}

static bool lock_held(void);
static u16 readw_relaxed(const void *p)
{
	int at = ((const char *)p - chip) / 2, n;

	other_side(leaves ? 3 : 16);
	if (changing && next_state == ACTIVE && lock_held() && ++waited > 60)
		fault(WAITED);
	time_passes();
	if (at < 0 || at >= (int)sizeof(reg))
		fault(CRASHED);
	status();
	if (cut || (at == rcPM_Control_0 && changing)) {
		cut = false;
		return rnd();
	}
	if (at == rcMainIntStat && now == IRQ)
		memset(turns, 0, sizeof(turns)), audio_came = false;
	if (at == rcD_S1R72_EPrIntStat && now == IRQ)
		waiting = works(at) ? reg[at] : 0;
	switch (works(at) ? at : -1) {
	case rsFIFO_Rd:
		n = joined(S1R72_JoinCPU_Rd);
		at = pop(n);
		return at | pop(n) << 8;
	case rcFIFO_ByteRd:
		return pop(joined(S1R72_JoinCPU_Rd));
	case rsFIFO_RdRemain:
		n = joined(S1R72_JoinCPU_Rd);
		return RdRemainValid | (n < 0 ? 0 : fifo[n].count);
	case rsFIFO_WrRemain:
		n = joined(S1R72_JoinCPU_Wr);
		return n < 0 ? 0 : epx_max_packet_tbl[n] - fifo[n].count;
	}
	return (reg[at] & works(at)) | (reg[at + 1] & works(at + 1)) << 8;
}

/* What is under way when the port goes off may be lost. */
static bool on, off, plugged, over, wait_for_all, quiet;
static void write_reg(int at, u8 value)
{
	if (!works(at))
		return;
	/* The chip's manual: during a packet this bit is not set until the packet's end. */
	if (on_its_way && at == rcD_S1R72_EPxControl(on_its_way - 1) && value & ~reg[at] & S1R72_ForceNAK) {
		nak_waits = true;
		value &= ~S1R72_ForceNAK;
	}
	switch (at) {
	case rcMainIntStat: case rcDeviceIntStat: case rcD_S1R72_SIE_IntStat: case rcD_S1R72_BulkIntStat:
	case rcD_S1R72_EP0IntStat: case rcD_S1R72_EPaIntStat ... rcD_S1R72_EPeIntStat:
		if (at > SENDS && now == IRQ && !gives_back && !off && reg[at] & value & (S1R72_IN_TranACK | S1R72_OUT_TranACK)
		    && (++turns[at - SENDS] > 1 || ++held[at - SENDS] > 1
			|| (!turns[AUDIO] && at != SENDS + AUDIO && (audio_came || waiting >> (AUDIO - 1) & 1))))
			fault(ORDER);
		reg[at] &= ~value;	/* a one clears */
		if (at > SENDS && now == IRQ && value & (S1R72_IN_TranACK | S1R72_OUT_TranACK)) {
			status();
			audio_came = reg[rcD_S1R72_EPrIntStat] >> (AUDIO - 1) & 1;
		}
		return;
	case rcAREAnFIFO_clr:
		for (int n = 0; n < S1R72_MAX_ENDPOINT; n++)
			if (value >> n & 1) {
				if (n == on_its_way && fifo[n].count && !off)
					fault(WRONG);
				fifo[n].count = 0;
			}
		return;
	case rcClrAREAnJoin_0:
		for (int n = 0; n < S1R72_MAX_ENDPOINT; n++)
			reg[rcAREA0Join_0 + 2 * n] &= ~value;
		return;
	case rcPM_Control_0:
		if (value & GoCPU_Cut) {
			if (!asleep() || changing)
				fault(HURRY);
			cut = true;
		} else if (value & (GoSleep | GoActive)) {
			if (changing)
				fault(HURRY);
			next_state = value & GoActive ? ACTIVE : SLEEP;
			changing = 1 + rnd() % (value & GoActive ? 300 : 80);
		}
		return;
	case rcFIFO_ByteWr:
		push(joined(S1R72_JoinCPU_Wr), value);
		return;
	case rcFIFO_ByteWr + 1: case rcD_S1R72_EPrIntStat: case rcRevisionNum:
		return;
	case rcD_USB_Status:
		reg[at] = (reg[at] & ~S1R72_FSxHS) | (value & S1R72_FSxHS);
		return;
	}
	reg[at] = (reg[at] & ~works(at)) | (value & works(at));
}

static void writew_relaxed(u16 value, void *p)
{
	int at = ((char *)p - chip) / 2;

	other_side(leaves ? 3 : 16);
	time_passes();
	if (at < 0 || at >= (int)sizeof(reg))
		fault(CRASHED);
	if (cut) {
		cut = false;
		return;
	}
	if (at == rsFIFO_Wr && !deaf()) {
		int n = joined(S1R72_JoinCPU_Wr);

		push(n, value);
		push(n, value >> 8);
	} else {
		write_reg(at, value);
		write_reg(at + 1, value >> 8);
	}
	status();
}

/* The USB core: whether an endpoint is on is looked up without a lock. */
static int usb_ep_enable(struct usb_ep *ep)
{
	int ret = ep->enabled ? 0 : ep->ops->enable(ep, ep->desc);

	other_side(2);
	ep->enabled |= !ret;
	return ret;
}
static void usb_ep_disable(struct usb_ep *ep)
{
	if (ep->enabled && !ep->ops->disable(ep)) {
		other_side(2);
		ep->enabled = false;
	}
}
static int usb_ep_queue(struct usb_ep *ep, struct usb_request *req)
{
	bool on = ep->enabled;

	other_side(2);
	return on ? ep->ops->queue(ep, req, 0) : -ESHUTDOWN;
}
static S1R72XXX_USBC_DEV *dev;
static bool lock_held(void) { return dev && dev->lock.held; }
/* The first request of this endpoint is one to send, and the chip has nothing of it. */
static bool waits(struct usb_ep *ep)
{
	struct list_head *queue = &container_of(ep, S1R72XXX_USBC_EP, ep)->queue;
	struct usb_request *req = &list_entry(queue->next, S1R72XXX_USBC_REQ, queue)->req;

	return ep->desc && ep->desc->bEndpointAddress & USB_DIR_IN && !list_empty(queue)
	    && req->length && !req->actual;
}
/* No packet and no interrupt is left that could make the driver go on, nor one under way. */
static bool stands(int n)
{
	return !asleep() && !changing && !(reg[rcMainIntStat] & FinishedPM) && dev->completing < 2
	    && !fifo[n].count && !(reg[SENDS + n] & S1R72_IN_TranACK);
}
static void usb_gadget_giveback_request(struct usb_ep *ep, struct usb_request *req)
{
	struct block *b = known(req);

	other_side(2);
	if (b->freed)
		fault(FREED);
	/* Whoever has the lock may be putting it there. */
	if (!off && !dev->lock.held && req->status != -ESHUTDOWN) {
		S1R72XXX_USBC_EP *epx = container_of(ep, S1R72XXX_USBC_EP, ep);

		if (waits(ep) && stands(epx->ep_subname))
			fault(LATE);
		/* An endpoint that receives refuses more while a packet waits. */
		if (list_empty(&epx->queue) && ep->desc && ep->desc->bEndpointAddress & USB_DIR_IN
		    && CONTROL(epx->ep_subname) & S1R72_ForceNAK)
			fault(LEFT);
	}
	requests++;
	b->completes = now;
	other_side(2);
	gives_back += now == IRQ;
	/* This processor can be slow while others go on. */
	for (int steps = leaves && now != SIDES && rnd() % 8 == 0 ? rnd() % 300 : 0; steps; steps--)
		yield();
	req->complete(ep, req);
	gives_back -= now == IRQ;
	other_side(2);
	b->completes = SIDES;
	other_side(2);
}

/*
 * The gadget: MIDI to the computer (as in f_midi.c), MIDI from it, and two streams to it
 * whose requests are also cancelled: audio packets (as in u_audio.c), and bulk data of no
 * to three packets
 */
#define EP(n) (&dev->usbc_ep[n].ep)
static struct usb_endpoint_descriptor desc[] = {
	[TO] = { 7, USB_DT_ENDPOINT, USB_DIR_IN | TO, USB_ENDPOINT_XFER_BULK, 512 },
	[FROM] = { 7, USB_DT_ENDPOINT, USB_DIR_OUT | FROM, USB_ENDPOINT_XFER_BULK, 512 },
	[AUDIO] = { 9, USB_DT_ENDPOINT, USB_DIR_IN | AUDIO, USB_ENDPOINT_XFER_ISOC, 1024 },
	[FILES] = { 7, USB_DT_ENDPOINT, USB_DIR_IN | FILES, USB_ENDPOINT_XFER_BULK, 512 },
};
static spinlock_t transmit_lock;
static struct usb_request *to[REQUESTS];
static int next, written, sent, arrived, posted, delivered;
static struct stream {
	struct usb_request *req[REQUESTS];
	struct usb_request *cancelling;
	spinlock_t lock, order;
	/*
	 * A packet of no bytes is a request of no bytes, or it ends one whose last packet was
	 * full (closing). A round has only one of the two, so the computer can tell.
	 */
	bool on, empty_ones, closing;
	int either;	/* empty packets that may be of a cancelled request or of a later one */
	uint32_t ids, id, at, expected;
	struct { uint32_t length; bool zero, cancelled; } sent[1024];
} stream[FILES + 1];
static u8 pattern(uint32_t i) { return (i * 2654435761u) >> 23; }

static struct usb_request *request(struct usb_ep *ep, void (*complete)(struct usb_ep *, struct usb_request *))
{
	struct usb_request *req = ep->ops->alloc_request(ep, 0);

	req->buf = known(req)->data;
	req->complete = complete;
	return req;
}

static void transmit(void)
{
	struct usb_ep *ep = EP(TO);

	if (!ep->enabled)
		return;
	spin_lock(&transmit_lock);
	while (sent < written && to[next] && !to[next]->length) {
		struct usb_request *req = to[next];
		int n = min(written - sent, 1 + (int)(rnd() % 512));

		for (int i = 0; i < n; i++)
			((u8 *)req->buf)[i] = pattern(sent + i);
		req->length = n;
		req->zero = rnd() & 1;
		if (usb_ep_queue(ep, req) < 0) {
			req->length = 0;
			break;
		}
		sent += n;
		next = (next + 1) % REQUESTS;
	}
	spin_unlock(&transmit_lock);
}
static void to_complete(struct usb_ep *ep, struct usb_request *req)
{
	if (req->status)
		return;
	req->length = 0;
	transmit();
}

/* A slow program queues its requests for received data again only later, and may drop its answer. */
static void cancel(int n, int i);
static bool slow_program;
static struct usb_request *late[REQUESTS];
static int lates;
static void from_complete(struct usb_ep *ep, struct usb_request *req)
{
	for (unsigned int i = 0; i < req->actual; i++)
		if (((u8 *)req->buf)[i] != pattern(~delivered++) && !off)
			fault(WRONG);
	for (int steps = rnd() % 32 || now == SIDES ? 0 : rnd() % 1000; steps; steps--)
		yield();	/* The port can be switched off meanwhile. */
	if (slow_program && !req->status && !off) {
		late[lates++] = req;
		if (!quiet && rnd() & 1)
			cancel(rnd() & 1 ? AUDIO : FILES, rnd() % REQUESTS);
	} else if (req->status || usb_ep_queue(ep, req) < 0)
		ep->ops->free_request(ep, req);
}

/* A request starts with its number and its length, unless it is empty. */
static void next_request(struct usb_ep *ep, struct usb_request *req)
{
	int n = container_of(ep, S1R72XXX_USBC_EP, ep)->ep_subname;
	struct stream *s = &stream[n];
	uint32_t id;

	spin_lock(&s->order);
	id = s->ids++;
	req->context = (void *)(uintptr_t)id;
	switch (n == AUDIO ? 0 : 1 + rnd() % 4) {
	case 0: req->length = 8 + rnd() % 1017; break;
	case 1: req->length = 8 + rnd() % 505; break;
	case 2: req->length = 8 + rnd() % 1529; break;
	case 3: req->length = 512 * (1 + rnd() % 3); break;
	case 4: req->length = s->empty_ones ? 0 : 512; break;
	}
	req->zero = n == FILES && !s->empty_ones && rnd() & 1;
	s->sent[id % 1024].length = req->length;
	s->sent[id % 1024].zero = req->zero && req->length && req->length % 512 == 0;
	s->sent[id % 1024].cancelled = false;
	for (unsigned int i = 8; i < req->length; i++)
		((u8 *)req->buf)[i] = pattern(id + i);
	if (req->length) {
		memcpy(req->buf, &id, 4);
		memcpy(req->buf + 4, &req->length, 4);
	}
	usb_ep_queue(ep, req);
	spin_unlock(&s->order);
}
static void stream_complete(struct usb_ep *ep, struct usb_request *req)
{
	struct stream *s = &stream[container_of(ep, S1R72XXX_USBC_EP, ep)->ep_subname];

	if (!s->on) {
		ep->ops->free_request(ep, req);
		return;
	}
	if (req->status) {
		s->sent[(uintptr_t)req->context % 1024].cancelled = true;
		cancels++;
	}
	if (req->status == -ESHUTDOWN)
		return;
	next_request(ep, req);
}

static void turn_on(void)
{
	for (int n = TO; n <= FILES; n++) {
		EP(n)->desc = &desc[n];
		if (usb_ep_enable(EP(n)))
			fault(LEFT);
	}
	for (int i = 0; i < REQUESTS; i++) {
		struct usb_request *from = request(EP(FROM), from_complete);

		to[i] = request(EP(TO), to_complete);
		from->length = 512 << rnd() % 2;
		usb_ep_queue(EP(FROM), from);
	}
	for (int n = AUDIO; n <= FILES; n++) {
		stream[n].on = true;
		stream[n].empty_ones = rnd() & 1;
		for (int i = rnd() % REQUESTS; i < REQUESTS; i++)
			next_request(EP(n), stream[n].req[i] = request(EP(n), stream_complete));
	}
}

static spinlock_t gadget_lock;	/* as in composite.c */
static bool returns;	/* the 5 V come back while the gadget is told that they are gone */
static void turn_off(struct usb_gadget *gadget)
{
	if (returns) {
		reg[rcD_USB_Status] = S1R72_VBUS | S1R72_LineState_J;
		reg[rcDeviceIntStat] |= D_VBUS_Changed;
	}
	returns = false;
	spin_lock(&gadget_lock);
	usb_ep_disable(EP(TO));
	usb_ep_disable(EP(FROM));
	spin_lock(&transmit_lock);
	for (int i = 0; i < REQUESTS; i++) {
		if (to[i])
			EP(TO)->ops->free_request(EP(TO), to[i]);
		to[i] = NULL;
	}
	spin_unlock(&transmit_lock);
	for (int n = AUDIO; n <= FILES; n++) {
		struct stream *s = &stream[n];

		spin_lock(&s->lock);
		for (int i = 0; i < REQUESTS; i++) {
			if (s->req[i] && EP(n)->ops->dequeue(EP(n), s->req[i]))
				EP(n)->ops->free_request(EP(n), s->req[i]);
			s->req[i] = NULL;
		}
		s->on = false;
		spin_unlock(&s->lock);
		usb_ep_disable(EP(n));
	}
	spin_unlock(&gadget_lock);
}
/* Takes one request back. Its completion queues it again as a new one, the last in line. */
static void cancel(int n, int i)
{
	struct stream *s = &stream[n];

	spin_lock(&s->lock);
	s->cancelling = s->on ? s->req[i] : NULL;
	if (s->cancelling)
		EP(n)->ops->dequeue(EP(n), s->cancelling);
	s->cancelling = NULL;
	spin_unlock(&s->lock);
}
/* Switches the endpoint of a stream off and on again, with new requests */
static void restart(int n)
{
	struct stream *s = &stream[n];

	spin_lock(&s->lock);
	if (s->on) {
		usb_ep_disable(EP(n));
		usb_ep_enable(EP(n));
		for (int i = 0; i < REQUESTS; i++)
			if (s->req[i])
				next_request(EP(n), s->req[i]);
	}
	spin_unlock(&s->lock);
}
static struct usb_gadget_driver gadget_driver = { .disconnect = turn_off };

/* The sides */
/* Only an awake computer has an endpoint switched on, so that never meets a wakeup. */
static bool restarting, waking;
static int total, pace;	/* pace: how slowly the computer asks */

static void program(void)
{
	while (!on)
		yield();
	while (!over) {
		for (int i = rnd() % 8 ? 0 : rnd() % 500; i && !over; i--)
			yield();
		if (written < total) {
			written += min(total - written, 1 + (int)(rnd() % 300));
			transmit();
		}
		if (rnd() % 8 == 0 && !off && !restarting && dev->state == S1R72_GD_USBSUSPD) {
			dev->remote_wakeup_enb = S1R72_RT_WAKEUP_ENB;
			waking = true;
			dev->gadget.ops->wakeup(&dev->gadget);
			waking = false;
		}
		if (rnd() % 8 == 0 && !quiet)
			cancel(rnd() & 1 ? AUDIO : FILES, rnd() % REQUESTS);
		if (lates && known(late[lates - 1])->completes == SIDES && rnd() % (asleep() ? 8 : 64) == 0) {
			struct usb_request *req = late[--lates];

			if (usb_ep_queue(EP(FROM), req) < 0)
				EP(FROM)->ops->free_request(EP(FROM), req);
		}
		yield();
	}
}

static void irq(void)
{
	while (!over) {
		status();
		if (reg[rcMainIntStat] & reg[rcMainIntEnb])
			handler(1, dev);
		/* Not in a program, because no completion of this endpoint may run now. */
		else if (asleep() && !changing && !waking && !off && !quiet && rnd() % 512 == 0)
			restarting = true, restart(rnd() & 1 ? AUDIO : FILES), restarting = false;
		yield();
	}
}

static void timers(void)
{
	while (!over) {
		struct timer_list *t = rnd() % 3 == 0 ? &dev->wait_j_timer : rnd() & 1 ? &dev->rm_wakeup_timer : &dev->vbus_timer;

		if (t->armed) {
			t->armed = false;
			t->fn(t);
		}
		yield();
	}
}

static bool is_cancelled(struct stream *s, uint32_t id)
{
	return s->sent[id % 1024].cancelled
	    || (s->cancelling && (uint32_t)(uintptr_t)s->cancelling->context == id);
}

/* The computer looks at a packet of a stream. */
static void look_at(int n, const u8 *p, int size)
{
	struct stream *s = &stream[n];
	uint32_t id = s->expected, length = 0;
	bool starts = s->empty_ones;

	if (off)
		return;
	if (size >= 8) {
		memcpy(&id, p, 4);
		memcpy(&length, p + 4, 4);
	} else if (!size && starts) {
		while (id != s->ids && s->sent[id % 1024].length)
			id++;
	}
	if (size)
		starts = size >= 8 && id - s->expected < s->ids - s->expected && length == s->sent[id % 1024].length;
	/* Only a cancelled request may end early. */
	if ((s->at || s->closing) && starts && is_cancelled(s, s->id))
		s->at = s->closing = 0;
	if (s->closing) {
		if (size)
			fault(WRONG);
		s->closing = false;
		return;
	}
	if (!s->at) {
		if (!starts || id == s->ids)
			fault(WRONG);
		for (; s->expected != id; s->expected++)
			if (!is_cancelled(s, s->expected) && (s->sent[s->expected % 1024].length || !s->either--))
				fault(WRONG);
		s->either = size ? 0 : s->either + is_cancelled(s, id);
		s->id = s->expected++;
	}
	length = s->sent[s->id % 1024].length;
	for (int i = s->at ? 0 : 8; i < size; i++)
		if (p[i] != pattern(s->id + s->at + i))
			fault(WRONG);
	s->at += size;
	if (s->at > length || (s->at < length && size < desc[n].wMaxPacketSize))
		fault(WRONG);
	if (s->at == length) {
		s->at = 0;
		s->closing = s->sent[s->id % 1024].zero;
	}
}

/* The computer asks an endpoint for a packet. */
static void read_packet(int n)
{
	int max = desc[n].wMaxPacketSize, size = fifo[n].count;
	bool is_short = size < max;
	u8 packet[1024];

	if (!CONFIG(n) || CONTROL(n) & (S1R72_ForceNAK | S1R72_ForceSTALL) || !reg[rcAREA0Join_1 + 2 * n])
		return;
	if (is_short && !(CONTROL(n) & S1R72_EnShortPkt))
		return;
	size = min(size, max);
	on_its_way = n;
	yield();
	on_its_way = 0;
	if (nak_waits)
		CONTROL(n) |= S1R72_ForceNAK;
	nak_waits = false;
	if (!CONFIG(n) || fifo[n].count < size)
		return;
	if (is_short)
		CONTROL(n) &= ~S1R72_EnShortPkt;
	for (int i = 0; i < size; i++) {
		packet[i] = pop(n);
		if (n == TO && packet[i] != pattern(arrived++) && !off)
			fault(WRONG);
	}
	if (n == TO)
		bytes += size;
	else
		look_at(n, packet, size);
	reg[SENDS + n] |= S1R72_IN_TranACK;
}

static void write_packet(void)
{
	int size = rnd() % 3 ? rnd() % 512 : 512;

	if (!CONFIG(FROM) || CONTROL(FROM) & (S1R72_ForceNAK | S1R72_ForceSTALL) || !reg[rcAREA0Join_1 + 2 * FROM]
	    || fifo[FROM].count || reg[SENDS + FROM])
		return;
	for (int i = 0; i < size; i++)
		push(FROM, pattern(~posted++));
	reg[SENDS + FROM] |= S1R72_OUT_TranACK | (size < 512 ? S1R72_OUT_ShortACK : 0);
}

/* The computer sleeps for a while. Nothing is lost by that, whoever sends or cancels meanwhile. */
static void pause_bus(void)
{
	if (rnd() & 1)
		write_packet();
	paused = true;
	pauses++;
	reg[rcD_S1R72_NegoControl] |= S1R72_InSUSPEND;
	reg[rcD_S1R72_SIE_IntStat] |= S1R72_DetectSUSPEND;
	while (plugged && !over && !asleep() && reg[rcD_S1R72_NegoControl] & S1R72_InSUSPEND)
		yield();
	for (int i = rnd() % 2000; i && plugged && !over; i--)
		yield();
	/* Until the driver has cleared this bit, the chip looks for nothing else on the bus. */
	while (plugged && !over && reg[rcD_S1R72_NegoControl] & S1R72_InSUSPEND) {
		if (reg[rcD_S1R72_SIE_IntEnb] & S1R72_NonJ && !restarting)
			reg[rcD_S1R72_SIE_IntStat] |= S1R72_NonJ;
		yield();
	}
	if (plugged && !over && !off && !asleep())
		reg[rcD_S1R72_SIE_IntStat] |= S1R72_RestoreCmp;
	/* The next pause is at least 3 ms away. */
	while (plugged && !over && !off && reg[rcD_S1R72_SIE_IntStat] & S1R72_RestoreCmp)
		yield();
	paused = false;
}

static void computer(void)
{
	while (!on)
		yield();
	while (plugged && (reg[rcD_S1R72_XcvrControl] & 3) != S1R72_OpMode_NonDriving) {
		switch (rnd() % 4 + rnd() % pace * 4) {
		case 0: read_packet(TO); break;
		case 1: read_packet(AUDIO); break;
		case 2: read_packet(FILES); break;
		case 3: write_packet(); break;
		}
		if (rnd() % (leaves ? 64 : 1024) == 0 && (leaves || !off))
			pause_bus();
		status();
		yield();
	}
}

static struct platform_device pdev;
static bool ended;	/* The kernel ends. */
static void switches(void)
{
	turn_on();
	on = true;
	if (wait_for_all) {
		for (long steps = 0; arrived < total; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		/* All goes on, whatever was cancelled. Another cancel could hide that a stream stands. */
		quiet = true;
		int enough = delivered + 600;

		for (long steps = 0; delivered < enough; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		for (int n = AUDIO; n <= FILES; n++) {
			uint32_t later = stream[n].expected + 2 * REQUESTS;

			for (long steps = 0; stream[n].expected < later; steps++, yield())
				if (steps > 200000)
					fault(STUCK);
		}
	} else {
		for (int steps = rnd() % 600; steps; steps--)
			yield();
	}
	offs++;
	off = true;
	switch (rnd() % 4) {
	case 0:	/* the computer resets the bus, */
		for (long steps = 0; paused; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		reg[rcD_S1R72_SIE_IntStat] |= S1R72_DetectRESET;
		for (long steps = 0; dev->gadget.state != USB_STATE_DEFAULT; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		/* fall through */
	case 1:	/* a program switches the port off, */
		leaves = true;
		dev->gadget.ops->pullup(&dev->gadget, 0);
		other_side(2);
		gadget_driver.disconnect(&dev->gadget);
		break;
	case 2:	/* or the cable is pulled. With only its 5 V gone, the computer goes on. */
		plugged = rnd() % 2;
		leaves = true;
		reg[rcD_USB_Status] = 0;
		reg[rcDeviceIntStat] |= D_VBUS_Changed;
		if (rnd() & 1) {	/* A program switches the port off too. */
			for (int steps = rnd() % (rnd() & 1 ? 30 : 600); steps; steps--)
				yield();
			dev->gadget.ops->pullup(&dev->gadget, 0);
			other_side(2);
			gadget_driver.disconnect(&dev->gadget);
		}
		for (long steps = 0; dev->gadget.state != USB_STATE_NOTATTACHED || dev->lock.held || !asleep(); steps++, yield())
			if (steps > 200000)
				fault(SEEN);
		break;
	case 3:	/* The kernel ends, often just while the chip falls asleep. */
		leaves = ended = true;
		for (int steps = rnd() & 1 ? 4000 : 0; steps && !changing; steps--)
			yield();
		driver->shutdown(&pdev);
		for (int steps = 400; steps; steps--)
			yield();
		if (connected() || !asleep())
			fault(SEEN);
		plugged = false;
		over = true;
		return;
	}
	plugged = false;
	for (int i = 0; i < 300; i++)
		yield();
	/* What an endpoint still lists is given back now. */
	dev->gadget.ops->udc_stop(&dev->gadget);
	over = true;
}

static void (*const sides[])(void) = { program, irq, timers, computer, switches };
static void start(void)
{
	sides[now]();
	running[now] = false;
	for (;;)
		yield();
}

static void run_timer(struct timer_list *t)
{
	if (t->armed) {
		t->armed = false;
		t->fn(t);
	}
}
/* Nobody else does anything now. Let the interrupt and the timers do what is left. */
static void settle(int steps)
{
	for (int i = 0; i < steps; i++, time_passes()) {
		status();
		if (reg[rcMainIntStat] & reg[rcMainIntEnb])
			handler(1, dev);
		if (i % 100 == 99) {
			run_timer(&dev->wait_j_timer);
			run_timer(&dev->rm_wakeup_timer);
			run_timer(&dev->vbus_timer);
		}
	}
}
static void sleeps(void)
{
	if (now == SIDES)
		settle(20);
	else
		for (int i = rnd() % 20; i >= 0; i--)
			yield();
}
static void cable(bool in)
{
	reg[rcD_USB_Status] = in ? S1R72_VBUS | S1R72_LineState_J : 0;
	reg[rcDeviceIntStat] |= D_VBUS_Changed;
	for (int i = rnd() % 3 + 1; i; i--)
		settle(600);
}

/* The computer sets the port up. */
static void set_up(void)
{
	settle(600);
	settle(600);
	if (!connected() || asleep())
		fault(DEAD);
	reg[rcD_USB_Status] = S1R72_VBUS;
	reg[rcD_S1R72_SIE_IntStat] |= S1R72_ChirpCmp;
	settle(600);
	reg[rcD_S1R72_SIE_IntStat] |= S1R72_SetAddressCmp;
	settle(600);
	if (dev->state != S1R72_GD_RUN || dev->gadget.speed != USB_SPEED_HIGH)
		fault(DEAD);
}

static bool restarts(void)
{
	if (rnd() % 16)
		return false;
	driver->shutdown(&pdev);
	settle(600);
	if (connected() || !asleep())
		fault(SEEN);
	return ended = true;
}

static void play_round(void)
{
	static char stacks[SIDES][1 << 17] __attribute__((aligned(16)));

	for (int n = 1; n < S1R72_MAX_ENDPOINT; n++)
		fifo[n].count = 0;
	blocks = next = written = sent = arrived = posted = delivered = lates = changing = 0;
	memset(stream, 0, sizeof(stream));
	gives_back = 0;
	memset(irqs_are_off, 0, sizeof(irqs_are_off));
	memset(held, 0, sizeof(held));
	over = on = off = quiet = paused = leaves = restarting = waking = false;
	plugged = true;
	wait_for_all = rnd() % 4 == 0;
	total = 1 + rnd() % 6000;
	pace = 1 << rnd() % 8;
	slow_program = rnd() % 4 == 0;
	/* The cable goes in and out before the gadget is there, and then it is in. */
	now = SIDES;
	for (int i = rnd() % 4; i; i--)
		cable(i & 1);
	cable(true);
	dev->gadget.ops->udc_start(&dev->gadget, &gadget_driver);
	loses = rnd() % 8 == 0;
	dev->gadget.ops->pullup(&dev->gadget, 1);
	if (loses) {	/* The chip never says that it is awake. With the cable out and in it must work. */
		settle(600);
		cable(false);
		cable(true);
	}
	if (rnd() & 1) {	/* A program changes its mind, now or while the chip wakes up. */
		settle(rnd() % 1200);
		dev->gadget.ops->pullup(&dev->gadget, 0);
		if (rnd() & 1) {
			settle(600);
			if (connected() || !asleep())
				fault(SEEN);
		}
		dev->gadget.ops->pullup(&dev->gadget, 1);
	}
	settle(rnd() % 1200);
	if (restarts())
		return;
	set_up();
	if (rnd() % 8 == 0) {
		returns = true;
		cable(false);
		settle(600);
		set_up();
	}
	if (rnd() & 1) {	/* The computer sleeps. */
		reg[rcD_S1R72_SIE_IntStat] |= S1R72_DetectSUSPEND;
		settle(rnd() % 600);
		if (restarts())
			return;
		settle(600);
		reg[rcD_S1R72_SIE_IntStat] |= S1R72_NonJ;
		settle(600);
	}
	if (restarts())
		return;
	dev->gadget.state = USB_STATE_CONFIGURED;
	for (int i = 0; i < SIDES; i++) {
		getcontext(&side[i]);
		side[i].uc_stack.ss_sp = stacks[i];
		side[i].uc_stack.ss_size = sizeof(stacks[i]);
		makecontext(&side[i], start, 0);
		running[i] = true;
	}
	for (bool any = true; any; ) {
		any = false;
		for (int i = 0; i < SIDES; i++)
			any |= running[i];
		now = rnd() % SIDES;
		time_passes();
		if (running[now])
			swapcontext(&scheduler, &side[now]);
	}
	now = SIDES;
	for (int n = 1; n < S1R72_MAX_ENDPOINT && !ended; n++)
		if (!list_empty(&dev->usbc_ep[n].queue) || dev->usbc_ep[n].ep_state != S1R72_GD_EP_INIT
		    || dev->usbc_ep[n].ep_desc)
			fault(LEFT);
	settle(600);
	if (connected() || !asleep())
		fault(SEEN);
}

/* Nobody goes on with an endpoint that was switched off while the lock was open. */
static void look_at_endpoints(spinlock_t *l, bool leaves)
{
	static int before[S1R72_MAX_ENDPOINT];
	for (int n = 1; dev && l == &dev->lock && n < S1R72_MAX_ENDPOINT; n++) {
		int state = dev->usbc_ep[n].ep_state;
		if (!leaves)
			before[n] = state;
		else if (!dev->usbc_ep[n].ep_desc && state != before[n] && state != S1R72_GD_EP_INIT)
			fault(LEFT);
	}
}

int main(int argc, char **argv)
{
	bool usable = false;
	long bad = 0;

	signal(SIGSEGV, on_signal);
	signal(SIGBUS, on_signal);
	signal(SIGILL, on_signal);
	for (int i = 0; i < atoi(argv[1]); i++) {
		if (!usable) {
			memset(reg, 0, sizeof(reg));
			reg[rcRevisionNum] = RevisionNum;
			reg[rcCPUConfig] = LITTLE_ENDIAN | BE_MODE;
			reg[rcD_S1R72_XcvrControl] = S1R72_OpMode_NonDriving;
			changing = 0;
			cut = loses = returns = false;
			memset(to, 0, sizeof(to));
			dev = NULL;
			transmit_lock.held = gadget_lock.held = false;
			on_its_way = 0;
			nak_waits = false;
			if (driver->probe(&pdev))
				return printf("the driver did not start\n"), 1;
			dev = pdev.data;
		}
		ended = false;
		usable = !sigsetjmp(round_ends, 1);
		if (usable)
			play_round();
		usable = usable && !ended;
		now = SIDES;
	}
	printf("switched off %ld times, %ld pauses, %ld requests, %ld of them cancelled, %ld bytes of MIDI\n",
	       offs, pauses, requests, cancels, bytes);
	for (int i = 0; i < FAULTS; i++) {
		bad += count[i];
		if (count[i])
			printf("%s: %ld times\n", faults[i], count[i]);
	}
	return bad != 0;
}
