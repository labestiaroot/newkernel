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
#define jiffies 0
#define HZ 250
#define msecs_to_jiffies(x) (x)
#define ktime_get() ((ktime_t)0)
#define ktime_us_delta(a, b) ((s64)0)
#define mdelay(x) ((void)0)
#define udelay(x) ((void)0)
#define cpu_relax() yield()
#define timer_setup(t, f, flags) ((t)->fn = (f))
#define mod_timer(t, when) ((t)->armed = true)
#define timer_delete(t) ((t)->armed = false)
#define timer_delete_sync(t) ((t)->armed = false)
#define from_timer(var, t, member) container_of(t, __typeof__(*var), member)
#define spin_lock_init(l) ((l)->held = false)
#define spin_lock_irqsave(l, f) ((f) = 0, spin_lock(l))
#define spin_unlock_irqrestore(l, f) ((void)(f), spin_unlock(l))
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
static void writesl(void *, const void *, int);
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
enum { CRASHED, FREED, NO_REQUEST, TWO, WRONG, STUCK, LATE, LEFT, FAULTS };
static const char *const faults[] = {
	"crashed", "used a request that was freed", "took something else for a request",
	"selected two FIFOs at once", "sent or delivered wrong bytes",
	"stood still", "gave a request back while the next one was not in the chip yet",
	"left something behind",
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

static void spin_lock(spinlock_t *l)
{
	other_side(4);
	while (l->held)
		yield();
	l->held = true;
}
static void spin_unlock(spinlock_t *l) { l->held = false; other_side(4); }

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

/* The chip: one FIFO for each endpoint, and the registers that do something */
static u8 reg[0x140];
static struct { u8 data[1024]; int count; } fifo[S1R72_MAX_ENDPOINT];
#define CONTROL(n) reg[rcD_S1R72_EPxControl((n) - 1)]
#define CONFIG(n) reg[rcD_S1R72_EPxConfig((n) - 1)]
/* The endpoint whose packet is on its way to the computer, and a ForceNAK that waits for its end */
static int on_its_way;
static bool nak_waits;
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

static u16 readw_relaxed(const void *p)
{
	int at = ((const char *)p - chip) / 2, n;

	other_side(16);
	if (at < 0 || at >= (int)sizeof(reg))
		fault(CRASHED);
	status();
	switch (at) {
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
	return reg[at] | reg[at + 1] << 8;
}

/* What is under way when the port goes off may be lost. */
static bool on, off, plugged, over, wait_for_all;
static void write_reg(int at, u8 value)
{
	/* The chip's manual: during a packet this bit is not set until the packet's end. */
	if (on_its_way && at == rcD_S1R72_EPxControl(on_its_way - 1) && value & ~reg[at] & S1R72_ForceNAK) {
		nak_waits = true;
		value &= ~S1R72_ForceNAK;
	}
	switch (at) {
	case rcMainIntStat: case rcDeviceIntStat: case rcD_S1R72_SIE_IntStat: case rcD_S1R72_BulkIntStat:
	case rcD_S1R72_EP0IntStat: case rcD_S1R72_EPaIntStat ... rcD_S1R72_EPeIntStat:
		reg[at] &= ~value;	/* a one clears */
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
		if (value & (GoSleep | GoActive)) {
			reg[at] = value & GoActive ? ACTIVE : SLEEP;
			reg[rcMainIntStat] |= FinishedPM;
		}
		return;
	case rcFIFO_ByteWr:
		push(joined(S1R72_JoinCPU_Wr), value);
		return;
	case rcFIFO_ByteWr + 1: case rcD_S1R72_EPrIntStat: case rcRevisionNum:
		return;
	}
	reg[at] = value;
}

static void writew_relaxed(u16 value, void *p)
{
	int at = ((char *)p - chip) / 2;

	other_side(16);
	if (at < 0 || at >= (int)sizeof(reg))
		fault(CRASHED);
	if (at == rsFIFO_Wr) {
		int n = joined(S1R72_JoinCPU_Wr);

		push(n, value);
		push(n, value >> 8);
	} else {
		write_reg(at, value);
		write_reg(at + 1, value >> 8);
	}
	status();
}
/* The bus makes two cycles of each word, and the chip isn't connected to address bit 1. */
static void writesl(void *p, const void *from, int words)
{
	for (const u8 *b = from; words--; b += 4) {
		writew_relaxed(b[0] | b[1] << 8, p);
		writew_relaxed(b[2] | b[3] << 8, p);
	}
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
/* The first request of this endpoint is one to send, and the chip has nothing of it. */
static bool waits(struct usb_ep *ep)
{
	struct list_head *queue = &container_of(ep, S1R72XXX_USBC_EP, ep)->queue;
	struct usb_request *req = &list_entry(queue->next, S1R72XXX_USBC_REQ, queue)->req;

	return ep->desc && ep->desc->bEndpointAddress & USB_DIR_IN && !list_empty(queue)
	    && req->length && !req->actual;
}
static void usb_gadget_giveback_request(struct usb_ep *ep, struct usb_request *req)
{
	struct block *b = known(req);

	other_side(2);
	if (b->freed)
		fault(FREED);
	/* Whoever has the lock may be putting it there. */
	if (req->status != -ESHUTDOWN && !off && !container_of(ep, S1R72XXX_USBC_EP, ep)->usbc_dev->lock.held && waits(ep))
		fault(LATE);
	requests++;
	b->completes = now;
	other_side(2);
	req->complete(ep, req);
	other_side(2);
	b->completes = SIDES;
	other_side(2);
}

/*
 * The gadget: MIDI to the computer (as in f_midi.c), MIDI from it, and a stream of
 * audio packets to it (as in u_audio.c)
 */
enum { TO = 1, FROM = 2, AUDIO = 3, REQUESTS = 3 };
static S1R72XXX_USBC_DEV *dev;
#define EP(n) (&dev->usbc_ep[n].ep)
static struct usb_endpoint_descriptor desc[] = {
	[TO] = { 7, USB_DT_ENDPOINT, USB_DIR_IN | TO, USB_ENDPOINT_XFER_BULK, 512 },
	[FROM] = { 7, USB_DT_ENDPOINT, USB_DIR_OUT | FROM, USB_ENDPOINT_XFER_BULK, 512 },
	[AUDIO] = { 9, USB_DT_ENDPOINT, USB_DIR_IN | AUDIO, USB_ENDPOINT_XFER_ISOC, 1024 },
};
static spinlock_t transmit_lock, audio_lock, stream_lock;
static struct usb_request *to[REQUESTS], *audio[REQUESTS];
static int next, written, sent, arrived, posted, delivered;
static uint32_t stream, stream_at, stream_left, expected, missed, cancelled;
static bool audio_on;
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

static void from_complete(struct usb_ep *ep, struct usb_request *req)
{
	for (unsigned int i = 0; i < req->actual; i++)
		if (((u8 *)req->buf)[i] != pattern(~delivered++) && !off)
			fault(WRONG);
	if (req->status || usb_ep_queue(ep, req) < 0)
		ep->ops->free_request(ep, req);
}

static void next_packet(struct usb_request *req)
{
	req->length = 8 + rnd() % 1017;
	memcpy(req->buf, &stream, 4);
	memcpy(req->buf + 4, &req->length, 4);
	for (unsigned int i = 8; i < req->length; i++)
		((u8 *)req->buf)[i] = pattern(stream + i);
	stream++;
}
static void audio_complete(struct usb_ep *ep, struct usb_request *req)
{
	if (!audio_on) {
		ep->ops->free_request(ep, req);
		return;
	}
	if (req->status == -ESHUTDOWN)
		return;
	spin_lock(&stream_lock);
	next_packet(req);
	usb_ep_queue(ep, req);
	spin_unlock(&stream_lock);
}

static void turn_on(void)
{
	for (int n = TO; n <= AUDIO; n++) {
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
	audio_on = true;
	for (int i = 0; i < REQUESTS; i++) {
		next_packet(audio[i] = request(EP(AUDIO), audio_complete));
		usb_ep_queue(EP(AUDIO), audio[i]);
	}
}

static void turn_off(struct usb_gadget *gadget)
{
	usb_ep_disable(EP(TO));
	usb_ep_disable(EP(FROM));
	spin_lock(&transmit_lock);
	for (int i = 0; i < REQUESTS; i++) {
		if (to[i])
			EP(TO)->ops->free_request(EP(TO), to[i]);
		to[i] = NULL;
	}
	spin_unlock(&transmit_lock);
	spin_lock(&audio_lock);
	for (int i = 0; i < REQUESTS; i++) {
		if (audio[i] && EP(AUDIO)->ops->dequeue(EP(AUDIO), audio[i]))
			EP(AUDIO)->ops->free_request(EP(AUDIO), audio[i]);
		audio[i] = NULL;
	}
	audio_on = false;
	spin_unlock(&audio_lock);
	usb_ep_disable(EP(AUDIO));
}
/* Takes one packet back. Its completion queues it again with the newest audio. */
static void cancel(int i)
{
	spin_lock(&audio_lock);
	cancelled++;
	if (audio_on && audio[i])
		cancels += !EP(AUDIO)->ops->dequeue(EP(AUDIO), audio[i]);
	spin_unlock(&audio_lock);
}
static struct usb_gadget_driver gadget_driver = { .disconnect = turn_off };

/* The sides */
static int total;

static void program(void)
{
	while (!on)
		yield();
	while (written < total && !over) {
		for (int i = rnd() % 8 ? 0 : rnd() % 500; i && !over; i--)
			yield();
		written += min(total - written, 1 + (int)(rnd() % 300));
		transmit();
		if (rnd() % 8 == 0)
			cancel(rnd() % REQUESTS);
		yield();
	}
}

static void irq(void)
{
	while (!over) {
		status();
		if (reg[rcMainIntStat] & reg[rcMainIntEnb])
			handler(1, dev);
		yield();
	}
}

static void timers(void)
{
	while (!over) {
		struct timer_list *t = &dev->vbus_timer;

		if (t->armed) {
			t->armed = false;
			t->fn(t);
		}
		yield();
	}
}

/* The computer asks an endpoint for a packet. */
static void read_packet(int n)
{
	static u8 head[8];
	static uint32_t id;
	int max = desc[n].wMaxPacketSize, size = fifo[n].count;
	bool is_short = size < max;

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
		u8 byte = pop(n);

		if (n == TO) {
			if (byte != pattern(arrived++) && !off)
				fault(WRONG);
			bytes++;
			continue;
		}
		if (stream_at < 8) {
			head[stream_at++] = byte;
			if (stream_at == 8) {
				memcpy(&id, head, 4);
				memcpy(&stream_left, head + 4, 4);
				missed += id - expected;
				if (stream_left < 8 || stream_left > 1024 || id >= stream
				    || (!off && (i != 7 || id < expected || missed > cancelled)))
					fault(WRONG);
				expected = id + 1;
			}
		} else if (byte != pattern(id + stream_at++)) {
			fault(WRONG);
		}
		if (stream_at >= 8 && stream_at == stream_left)
			stream_at = 0;
	}
	/* Each audio request is one packet. */
	if (n == AUDIO && stream_at && !off)
		fault(WRONG);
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

static void computer(void)
{
	while (!on)
		yield();
	while (plugged && (reg[rcD_S1R72_XcvrControl] & 3) != S1R72_OpMode_NonDriving) {
		switch (rnd() % 3) {
		case 0: read_packet(TO); break;
		case 1: read_packet(AUDIO); break;
		case 2: write_packet(); break;
		}
		status();
		yield();
	}
}

static void switches(void)
{
	turn_on();
	on = true;
	if (wait_for_all) {
		for (long steps = 0; arrived < total; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		/* The audio goes on, whatever was cancelled. */
		uint32_t later = expected + 2 * REQUESTS;

		for (long steps = 0; expected < later; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
	} else {
		for (int steps = rnd() % 600; steps; steps--)
			yield();
	}
	offs++;
	off = true;
	switch (rnd() % 3) {
	case 0:	/* the computer resets the bus, */
		reg[rcD_S1R72_SIE_IntStat] |= S1R72_DetectRESET;
		for (long steps = 0; dev->gadget.state != USB_STATE_DEFAULT; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
		/* fall through */
	case 1:	/* a program switches the port off, */
		dev->gadget.ops->pullup(&dev->gadget, 0);
		other_side(2);
		gadget_driver.disconnect(&dev->gadget);
		break;
	case 2:	/* or the cable is pulled. With only its 5 V gone, the computer goes on. */
		plugged = rnd() % 2;
		reg[rcD_USB_Status] = 0;
		reg[rcDeviceIntStat] |= D_VBUS_Changed;
		for (long steps = 0; dev->gadget.state != USB_STATE_NOTATTACHED || dev->lock.held; steps++, yield())
			if (steps > 200000)
				fault(STUCK);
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

static void play_round(void)
{
	static char stacks[SIDES][1 << 17] __attribute__((aligned(16)));

	for (int n = 1; n < S1R72_MAX_ENDPOINT; n++)
		fifo[n].count = 0;
	blocks = next = written = sent = arrived = posted = delivered = 0;
	stream = stream_at = expected = missed = cancelled = 0;
	over = on = off = false;
	plugged = true;
	wait_for_all = rnd() % 4 == 0;
	total = 1 + rnd() % 6000;
	/* As after the computer has set the port up */
	dev->gadget.ops->udc_start(&dev->gadget, &gadget_driver);
	dev->state = S1R72_GD_RUN;
	dev->gadget.speed = USB_SPEED_HIGH;
	dev->gadget.state = USB_STATE_CONFIGURED;
	dev->vbus_state = reg[rcD_USB_Status] = S1R72_VBUS;
	dev->softconnect = 1;
	reg[rcPM_Control_0] = ACTIVE;
	reg[rcMainIntStat] = reg[rcD_S1R72_XcvrControl] = 0;
	reg[rcD_S1R72_SIE_IntEnb] = S1R72_EnDetectRESET;
	now = SIDES;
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
		if (running[now])
			swapcontext(&scheduler, &side[now]);
	}
	now = SIDES;
	for (int n = 1; n < S1R72_MAX_ENDPOINT; n++)
		if (!list_empty(&dev->usbc_ep[n].queue) || dev->usbc_ep[n].ep_state != S1R72_GD_EP_INIT
		    || dev->usbc_ep[n].ep_desc)
			fault(LEFT);
}

int main(int argc, char **argv)
{
	static struct platform_device pdev;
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
			transmit_lock.held = audio_lock.held = stream_lock.held = false;
			on_its_way = 0;
			nak_waits = false;
			if (driver->probe(&pdev))
				return printf("the driver did not start\n"), 1;
			dev = pdev.data;
		}
		usable = !sigsetjmp(round_ends, 1);
		if (usable)
			play_round();
		now = SIDES;
	}
	printf("switched off %ld times, %ld requests, %ld of them cancelled, %ld bytes of MIDI\n",
	       offs, requests, cancels, bytes);
	for (int i = 0; i < FAULTS; i++) {
		bad += count[i];
		if (count[i])
			printf("%s: %ld times\n", faults[i], count[i]);
	}
	return bad != 0;
}
