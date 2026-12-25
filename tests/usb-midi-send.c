// SPDX-License-Identifier: GPL-2.0-only
/*
 * A program writes MIDI, transfers end, a worker runs and the device goes away.
 * Each has its own stack and can go on at any step of the others. Who needs a
 * lock that is held waits for it.
 */
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define HZ 250
#define GFP_ATOMIC 0
#define EREMOTEIO 121
#undef __counted_by
#define __counted_by(x)
#define ARRAY_SIZE(x) (sizeof(x) / sizeof(*(x)))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define list_entry container_of
#define likely(x) (x)
#define unlikely(x) (x)
#define VDBG(...) ((void)0)
#define DBG(dev, ...) ((void)(dev))
#define ERROR(...) ((void)0)
#define MODULE_AUTHOR(x) struct snd_usb_midi
#define MODULE_DESCRIPTION(x) struct snd_usb_midi
#define MODULE_LICENSE(x) struct snd_usb_midi
#define MIDI_MAX_ENDPOINTS 2
#define MAX_PORTS 16
#define ERROR_DELAY_JIFFIES (HZ / 10)

enum who { PROGRAM, CONTROLLER, WORKER, UNPLUG, SIDES };
static const char *const faults[] = {
	"left for a worker", "stayed behind", "wrong", "used after it had gone", "left over then",
};
enum { LATER, BEHIND, WRONG, GONE, LEFT, FAULTS };
static long count[FAULTS], writes, transfers, unplugs;
static uint32_t seed = 1;

static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

static ucontext_t scheduler, stack[SIDES];
static bool running[SIDES];
static enum who now;

static void yield(void) { swapcontext(&stack[now], &scheduler); }

static void other_side(void)
{
	if (rnd() % 4 == 0)
		yield();
}

typedef struct { bool held; } spinlock_t;
static void lock(spinlock_t *l)
{
	other_side();
	while (l->held)
		yield();
	l->held = true;
}
static void unlock(spinlock_t *l) { l->held = false; other_side(); }
#define spin_lock_irqsave(l, f) ((f) = 0, lock(l))
#define spin_unlock_irqrestore(l, f) ((void)(f), unlock(l))
#define spin_lock_irq lock
#define spin_unlock_irq unlock

struct work_struct { int unused; };
static bool queued;
#define system_highpri_wq 0
#define queue_work(q, w) ((void)(w), queued = true)
#define cancel_work_sync(w) ((void)(w), wait_for(WORKER), queued = false)
static void wait_for(enum who side)
{
	while (running[side])
		yield();
}

struct list_head { struct list_head *next; };
struct rw_semaphore { int unused; };
struct mutex { int unused; };
struct timer_list { int unused; };
typedef struct { int unused; } wait_queue_head_t;
#define down_write(s) ((void)(s))
#define up_write(s) ((void)(s))
#define wake_up(w) ((void)(w))
#define timer_shutdown_sync(t) ((void)(t))
#define mod_timer(t, when) ((void)(t))
#define jiffies 0
#define EXPORT_SYMBOL(x) struct snd_usb_midi

/* What the program wrote, and how much of it the driver has taken and the other end has got */
static u8 output[4096];
static int written, taken, arrived;
struct snd_rawmidi_runtime { void *private_data; };
struct snd_rawmidi { void *private_data; };
struct snd_rawmidi_substream { struct snd_rawmidi *rmidi; struct snd_rawmidi_runtime *runtime; int number; };

static int snd_rawmidi_transmit(struct snd_rawmidi_substream *s, u8 *byte, int n)
{
	bool any = taken != written;

	if (any)
		*byte = output[taken++];
	other_side();
	return any;
}
static bool freed;		/* the card is being taken down */
static void snd_rawmidi_proceed(struct snd_rawmidi_substream *s)
{
	count[GONE] += freed;
	taken = written;
}
static void snd_rawmidi_drop_output(struct snd_rawmidi_substream *s) { taken = written; }

static bool unplugging;		/* transfers are lost from now on */
static bool gone;		/* the device may not be used any more */

/* The other end puts the packets of a transfer together again. */
static void receive(const u8 *data, int length)
{
	static const u8 size[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };

	for (int i = 0; i < length && !unplugging; i += 4) {
		int n = size[data[i] & 15];

		if (memcmp(output + arrived, data + i + 1, n) || arrived + n > taken)
			count[WRONG]++;
		arrived += n;
	}
	transfers++;
}

/* Transfers under way, in order */
#define ROOM 32
static void *under_way[ROOM];
static void *ended;		/* a transfer that the driver does not know has ended yet */
static int waiting;

static int submit(void *transfer)
{
	other_side();
	if (gone)
		count[GONE]++;
	for (int i = 0; i < waiting; i++)
		if (under_way[i] == transfer)
			count[WRONG]++;
	under_way[waiting++] = transfer;
	return 0;
}
static void *finished(void)
{
	void *first = under_way[0];

	memmove(under_way, under_way + 1, --waiting * sizeof(*under_way));
	return first;
}

/* The gadget */
struct usb_request { void *buf; unsigned int length, actual; int status; };
struct usb_ep { void *driver_data; bool enabled; const char *name; };
struct usb_composite_dev { int unused; };
struct usb_configuration { struct usb_composite_dev *cdev; };
struct usb_function { struct usb_configuration *config; };
struct usb_gadget;
struct snd_card;
struct usb_function_instance;
struct fifo { struct usb_request *r[ROOM]; unsigned int in, out; };
#define DECLARE_KFIFO_PTR(name, type) struct fifo name
#define kfifo_peek(f, r_) ((f)->in == (f)->out ? 0 : (*(r_) = (f)->r[(f)->out % ROOM], 1))
#define kfifo_skip(f) ((void)(f)->out++)
#define kfifo_put(f, r_) ((void)((f)->r[(f)->in++ % ROOM] = (r_)))
static int usb_ep_queue(struct usb_ep *ep, struct usb_request *req, int flags);
static void usb_ep_set_halt(struct usb_ep *ep) { }
static void free_ep_req(struct usb_ep *ep, struct usb_request *req) { }
struct f_midi;
static void f_midi_transmit(struct f_midi *midi);
static void f_midi_handle_out_data(struct usb_ep *ep, struct usb_request *req) { }
#include "gadget-under-test.h"

static int usb_ep_queue(struct usb_ep *ep, struct usb_request *req, int flags)
{
	/* Some controllers end a transfer at once, while the driver still holds its lock. */
	if (waiting || ended || rnd() % 4)
		return submit(req);
	receive(req->buf, req->length);
	f_midi_complete(ep, req);
	return 0;
}

/* The driver for a device */
struct device { int unused; };
struct usb_device { struct device dev; };
struct urb { void *context, *transfer_buffer; int transfer_buffer_length, status; struct usb_device *dev; };
struct snd_usb_midi_in_endpoint { struct urb *urbs[7]; };
static int snd_usbmidi_submit_urb(struct urb *urb, int flags)
{
	urb->status = -EINPROGRESS;
	return submit(urb);
}
/* No transfer fails here in an unusual way, so the driver has read the state of a newer one. */
#define dev_err(...) (count[WRONG]++)
#define dump_urb(type, data, length) ((void)0)
static void snd_usbmidi_in_endpoint_delete(struct snd_usb_midi_in_endpoint *ep) { }
struct snd_usb_midi_out_endpoint;
/* The end of the transfers: their memory is freed */
static void snd_usbmidi_out_endpoint_clear(struct snd_usb_midi_out_endpoint *ep) { gone = true; }
static void snd_usbmidi_do_output(struct snd_usb_midi_out_endpoint *ep);
static void usb_kill_urb(struct urb *urb);
#define mutex_destroy(m) ((void)(m))
#define kfree(p) ((void)(p))
#include "device-under-test.h"

static struct snd_rawmidi rmidi;
static struct snd_rawmidi_runtime runtime;
static struct snd_rawmidi_substream substream = { &rmidi, &runtime, 0 };
static struct usb_protocol_ops protocol;
static struct urb urbs[OUTPUT_URBS];
static struct usb_request requests[ROOM];
static struct usb_device usb;
static struct snd_usb_midi device;
static struct snd_usb_midi_out_endpoint out;
static struct f_midi *gadget;
static struct usb_ep in_ep = { .enabled = true }, out_ep;
static struct usb_composite_dev composite;
static struct usb_configuration configuration = { &composite };
static bool is_gadget;

static void usb_kill_urb(struct urb *urb)
{
	wait_for(CONTROLLER);
	for (int i = 0; i < waiting; i++) {
		if (under_way[i] == urb) {
			memmove(under_way + i, under_way + i + 1, (--waiting - i) * sizeof(*under_way));
			urb->status = -ENOENT;
			snd_usbmidi_out_urb_complete(urb);
		}
	}
}

static bool triggers;		/* the program has written and is telling the driver */
static bool stops;		/* and writes nothing more */
static int gap;		/* how long it waits between two writes */

static void program(void)
{
	static bool idle;
	static const u8 status[] = { 0x90, 0x80, 0xb0, 0xe0, 0xc0, 0xf8 };

	if (!triggers) {
		if (stops || rnd() % gap || written + 40 > (int)sizeof(output))
			return;
		for (int n = 1 + rnd() % 3; n; n--) {
			u8 s = status[rnd() % 6];

			output[written++] = s;
			for (int i = s == 0xf8 ? 0 : s == 0xc0 ? 1 : 2; i; i--)
				output[written++] = rnd() & 127;
		}
		writes++;
		triggers = true;
	}
	idle = !waiting && !ended;
	if (is_gadget)
		f_midi_in_trigger(&substream, 1);
	else
		snd_usbmidi_output_trigger(&substream, 1);
	triggers = false;
	/* Nothing was under way, so the bytes should be now */
	count[LATER] += idle && taken != written && !unplugging;
}

static void controller(void)
{
	if (!waiting)
		return;
	ended = finished();
	if (is_gadget) {
		struct usb_request *req = ended;

		receive(req->buf, req->length);
		f_midi_complete(&in_ep, req);
	} else {
		struct urb *urb = ended;

		receive(urb->transfer_buffer, urb->transfer_buffer_length);
		urb->status = 0;
		snd_usbmidi_out_urb_complete(urb);
	}
	ended = NULL;
}

static void worker(void)
{
	if (!queued)
		return;
	queued = false;
	if (is_gadget)
		f_midi_in_work(&gadget->work);
#ifdef HAS_WORK
	else
		snd_usbmidi_out_work(&out.work);
#endif
}

static void unplug(void)
{
	if (freed && !gone) {
		snd_usbmidi_free(&device);
		return;
	}
	if (is_gadget || gone || rnd() % 64)
		return;
	unplugging = true;
	snd_usbmidi_disconnect(&device.list);
	unplugs++;
}

static void live(int side)
{
	static void (*const act[SIDES])(void) = { program, controller, worker, unplug };

	for (;;) {
		running[side] = true;
		act[side]();
		running[side] = false;
		yield();
	}
}

static bool busy(void)
{
	for (int i = 0; i < SIDES; i++)
		if (running[i])
			return true;
	return triggers || waiting || queued;
}

static void go_on(void)
{
	now = rnd() % SIDES;
	swapcontext(&scheduler, &stack[now]);
	/* Nobody does anything any more, but bytes are left. Only another write would send them. */
	if (!busy() && taken != written && !unplugging) {
		count[BEHIND]++;
		triggers = true;
	}
}

static void plug_in(void)
{
	static u8 data[ROOM][512];

	written = taken = arrived = waiting = 0;
	triggers = stops = queued = unplugging = gone = freed = false;
	ended = NULL;
	if (is_gadget) {
		free(gadget);
		gadget = calloc(1, sizeof(*gadget) + sizeof(struct gmidi_in_port));
		gadget->func.config = &configuration;
		gadget->in_ep = &in_ep;
		gadget->out_ep = &out_ep;
		gadget->in_ports = 1;
		gadget->buflen = 16;
		gadget->in_ports_array[0].substream = &substream;
		in_ep.driver_data = gadget;
		rmidi.private_data = gadget;
		for (int i = 0; i < 4; i++) {
			requests[i] = (struct usb_request) { .buf = data[i] };
			kfifo_put(&gadget->in_req_fifo, &requests[i]);
		}
		return;
	}
	memset(&device, 0, sizeof(device));
	memset(&out, 0, sizeof(out));
	protocol.output = snd_usbmidi_standard_output;
	protocol.output_packet = snd_usbmidi_output_standard_packet;
	device.usb_protocol_ops = &protocol;
	device.dev = &usb;
	device.opened[0] = 1;
	device.endpoints[0].out = &out;
	out.umidi = &device;
	out.max_transfer = 16;
	for (int i = 0; i < OUTPUT_URBS; i++) {
		urbs[i] = (struct urb) { .context = &out.urbs[i], .transfer_buffer = data[i] };
		out.urbs[i].urb = &urbs[i];
		out.urbs[i].ep = &out;
	}
	out.ports[0].ep = &out;
	out.ports[0].substream = &substream;
	runtime.private_data = &out.ports[0];
}

static int check(const char *name)
{
	int bad = 0;

	memset(count, 0, sizeof(count));
	writes = transfers = unplugs = 0;
	for (int round = 0; round < 20000; round++) {
		int steps = 0;

		plug_in();
		gap = round % 2 ? 4 : 1;	/* transfers run out, or the port gets idle */
		for (int i = 0; i < 300; i++)
			go_on();
		/* The program stops. What it wrote has to arrive without another write. */
		stops = true;
		while (busy() && ++steps < 1000000)
			go_on();
		if (busy()) {
			printf("%s: it never ends\n", name);
			exit(1);
		}
		if (!gone && arrived != written)
			count[WRONG]++;
		/* Nothing sends them any more. The program would wait for them when it closes the port. */
		if (gone && taken != written)
			count[LEFT]++;
		/* Nobody has the port open any more, and the card is freed while the device is still there. */
		if (!is_gadget && !gone) {
			device.opened[0] = 0;
			unplugging = freed = true;
			while (!gone || busy())
				go_on();
		}
	}
	printf("%s: %ld writes, %ld transfers, %ld times unplugged; faults:", name, writes, transfers, unplugs);
	for (int i = 0; i < FAULTS; i++) {
		printf(" %ld %s%s", count[i], faults[i], i < FAULTS - 1 ? "," : "\n");
		bad |= count[i] != 0;
	}
	return bad || !writes || !transfers;
}

int main(void)
{
	static char room[SIDES][1 << 16];
	int bad;

	for (int i = 0; i < SIDES; i++) {
		getcontext(&stack[i]);
		stack[i].uc_stack.ss_sp = room[i];
		stack[i].uc_stack.ss_size = sizeof(room[i]);
		makecontext(&stack[i], (void (*)(void))live, 1, i);
	}
	bad = check("USB MIDI device");

	is_gadget = true;
	return check("USB MIDI gadget") | bad;
}
