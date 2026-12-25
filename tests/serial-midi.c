// SPDX-License-Identifier: GPL-2.0-only
/*
 * A program opens, uses and closes both sides of the MIDI port, while bytes come
 * in and the UART asks for more. Each may happen in the middle of the other.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
#define HZ 250
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define dev_dbg(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) ((void)(dev))
#define dev_WARN_ONCE(dev, bad, ...) ((void)(dev), lengths += (bad))

struct list_head { struct list_head *next; };
#define list_first_entry(head, type, member) container_of((head)->next, type, member)
#define list_for_each_entry(p, head, member) \
	for (p = list_first_entry(head, __typeof__(*p), member); &p->member != (head); \
	     p = list_first_entry(&p->member, __typeof__(*p), member))

struct work_struct { bool queued; };
struct kthread_work { bool queued; };
struct kthread_worker { int unused; };
struct serdev_controller { int nr, dev; struct kthread_worker *worker; };
struct serdev_device { struct serdev_controller *ctrl; void *data; };
struct tty_struct;
struct tty_driver;
struct tty_port { struct serdev_controller *client_data; };
struct serdev_device_ops {
	size_t (*receive_buf)(struct serdev_device *serdev, const u8 *buf, size_t count);
	void (*write_wakeup)(struct serdev_device *serdev);
};
struct snd_card { void *private_data, *dev; char driver[16], shortname[32]; };
struct snd_rawmidi;
struct snd_rawmidi_substream {
	struct list_head list;
	struct snd_rawmidi *rmidi;
	int number;
	char name[32];
	bool opened;
};
struct snd_rawmidi_ops {
	int (*open)(struct snd_rawmidi_substream *substream);
	int (*close)(struct snd_rawmidi_substream *substream);
	void (*trigger)(struct snd_rawmidi_substream *substream, int up);
	void (*drain)(struct snd_rawmidi_substream *substream);
};
struct snd_rawmidi_str { struct list_head substreams; };
struct snd_rawmidi {
	struct snd_card *card;
	struct snd_rawmidi_str streams[2];
	unsigned int info_flags;
	char name[80];
};
enum { SNDRV_RAWMIDI_STREAM_OUTPUT, SNDRV_RAWMIDI_STREAM_INPUT };
#define SNDRV_RAWMIDI_INFO_OUTPUT 1
#define SNDRV_RAWMIDI_INFO_INPUT 2
#define SNDRV_RAWMIDI_INFO_DUPLEX 4

static struct snd_rawmidi midi;
static struct snd_rawmidi_substream sides[2];
static const struct snd_rawmidi_ops *ops[2];
static uint32_t seed = 1;
static bool power;				/* the serial port is open */
static void power_changed(void);
static long nulls, lengths, old, gaps, lost, slow, stalls, leftover, during;	/* faults */
static long received, sent, opens;

static void other_side(void);

static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

/* Each access that another processor can see is a place where it may act. */
static void set_bit(int bit, unsigned long *p) { other_side(); *p |= 1UL << bit; other_side(); }
static void clear_bit(int bit, unsigned long *p) { other_side(); *p &= ~(1UL << bit); other_side(); }

static bool test_bit(int bit, const unsigned long *p)
{
	bool set = *p >> bit & 1;

	other_side();
	return set;
}

static bool test_and_set_bit(int bit, unsigned long *p)
{
	bool set = *p >> bit & 1;

	*p |= 1UL << bit;
	other_side();
	return set;
}

/* The work runs later. Cancelling it waits until it has ended. */
static bool queued, working, waiting;
static bool writing, wanted;		/* inside a write; the UART will ask for more */
#define schedule_work(w) ((void)(w), slow++, queued = true)
#define kthread_queue_work(k, w) ((void)(w), nulls += !(k), queued = true)
#define cancel_work_sync(w) ((void)(w), queued = false, waiting |= working)
#define kthread_cancel_work_sync cancel_work_sync

/* What the program wrote, and how much of it ALSA and the UART have taken */
static u8 output[1 << 16];
static int written, taken, uart;

static int serdev_device_open(struct serdev_device *s)
{
	power = true;
	other_side();	/* the UART receives already */
	power_changed();
	return 0;
}
static void serdev_device_close(struct serdev_device *s)
{
	during += writing && !waiting;	/* the port would go in the middle of a write */
	other_side();	/* the UART still asks for more */
	power = wanted = false;
	power_changed();
}
static unsigned int serdev_device_set_baudrate(struct serdev_device *s, unsigned int baud)
{
	other_side();
	return baud;
}
static void *serdev_device_get_drvdata(struct serdev_device *s) { return s->data; }
static __attribute__((unused)) void serdev_device_write_flush(struct serdev_device *s) { lost += uart; uart = 0; }
static __attribute__((unused)) void serdev_device_wait_until_sent(struct serdev_device *s, long timeout)
{
	long sends = timeout * 3125 / HZ;	/* at 31,250 baud */

	other_side();
	uart -= uart < sends ? uart : sends;
}

static int serdev_device_write_buf(struct serdev_device *s, const char *buf, size_t count)
{
	wanted |= power;
	writing = power;
	other_side();
	writing = false;
	if (count > 256) {
		lengths++;
		return 0;
	}
	if (!power || uart > 1000)
		return 0;
	if (rnd() % 64 == 0)
		return -EIO;
	if (rnd() % 2)
		count = rnd() % (count + 1);
	uart += count;
	return count;
}

static bool closed(const struct snd_rawmidi_substream *s)
{
	other_side();
	if (!s)
		nulls++;
	return !s || !s->opened;
}

static int snd_rawmidi_transmit_empty(struct snd_rawmidi_substream *s)
{
	return closed(s) || taken == written;
}

static int snd_rawmidi_transmit_peek(struct snd_rawmidi_substream *s, char *buf, int count)
{
	if (closed(s))
		return -EBADF;
	if (count > written - taken)
		count = written - taken;
	memcpy(buf, output + taken, count);
	return count;
}

static int snd_rawmidi_transmit_ack(struct snd_rawmidi_substream *s, int count)
{
	if (closed(s))
		return -EBADF;
	if (count < 0 || count > written - taken) {
		gaps++;		/* this is not what the program wrote */
		return 0;
	}
	if (memcmp(((char *)midi.card->private_data) + midi.info_flags, output + taken, count))
		gaps++;
	taken += count;
	sent += count;
	return count;
}

/*
 * Bytes that the serial port holds: how often the input had been opened when they
 * came, their number since then, in which delivery they came, and whether they had
 * to stay because the buffer of the program was full
 */
static u8 port[4096];
static struct { int time, number, delivery; bool full; } stamp[4096];
static size_t held;
static int times, arrived, expected, delivery;

static int snd_rawmidi_receive(struct snd_rawmidi_substream *s, const u8 *buf, int count)
{
	int at = buf - port;

	if (closed(s))
		return -EBADF;
	if (rnd() % 8 == 0) {	/* the program is slow, and the buffer gets full */
		int room = rnd() % (count + 1);

		while (count > room)
			stamp[at + --count].full = true;
	}
	for (int i = 0; i < count; i++) {
		if (stamp[at + i].time != times)	/* right now, while it opens, is fine */
			old += stamp[at + i].delivery != delivery && !stamp[at + i].full;
		else if (stamp[at + i].number != expected++)
			gaps++;
	}
	received += count;
	return count;
}

static int snd_rawmidi_new(struct snd_card *card, char *id, int device, int outs, int ins, struct snd_rawmidi **p)
{
	midi.card = card;
	for (int i = 0; i < 2; i++) {
		sides[i].rmidi = &midi;
		sides[i].list.next = &midi.streams[i].substreams;
		midi.streams[i].substreams.next = &sides[i].list;
	}
	*p = &midi;
	return 0;
}

static void snd_rawmidi_set_ops(struct snd_rawmidi *m, int stream, const struct snd_rawmidi_ops *o) { ops[stream] = o; }

#include "serial-under-test.h"

static struct snd_serial_generic driver;
static struct kthread_worker worker;
static struct serdev_controller controller = { .worker = &worker };
static struct serdev_device device = { .ctrl = &controller, .data = &driver };

/* The serial port between the UART and the driver, with its own receive function */
static void *serdev_controller_get_drvdata(struct serdev_controller *ctrl);
static size_t serdev_controller_receive_buf(struct serdev_controller *ctrl, const u8 *buf, size_t count)
{
	return snd_serial_generic_serdev_device_ops.receive_buf(&device, buf, count);
}
#include "ttyport-under-test.h"
static struct serport serport;
static struct tty_port tty_port = { .client_data = &controller };
static void *serdev_controller_get_drvdata(struct serdev_controller *ctrl) { return &serport; }

static void power_changed(void)
{
	if (power)
		serport.flags |= 1UL << SERPORT_ACTIVE;
	else
		serport.flags &= ~(1UL << SERPORT_ACTIVE);
}

static int depth;
static bool in_program, in_port, draining, drained;

/* The serial port hands over what it holds. What the driver refuses stays. */
static void port_acts(void)
{
	in_port = true;
	if (rnd() % 2 && power && !waiting) {
		int n = 1 + rnd() % 8;

		delivery++;

		for (int i = 0; i < n && held < sizeof(port); i++, held++) {
			stamp[held].time = times;
			stamp[held].number = arrived++;
			stamp[held].delivery = delivery;
			stamp[held].full = false;
		}
		while (held) {
			size_t count = ttyport_receive_buf(&tty_port, port, NULL, held);

			if (count > held) {
				lengths++;
				count = held;
			}
			if (!count)
				break;
			memmove(stamp, stamp + count, (held - count) * sizeof(*stamp));
			held -= count;
		}
	} else if (power && !waiting) {
		uart -= rnd() % (uart + 1);
		if (wanted) {	/* only after a write */
			wanted = false;
			snd_serial_generic_serdev_device_ops.write_wakeup(&device);
		}
	}
	if (queued && !working && rnd() % 4) {	/* or a little later */
		queued = false;
		working = true;
		snd_serial_generic_tx_work(&driver.tx_work);
		working = false;
	}
	in_port = false;
	if (!power)
		held = 0;
	waiting = false;
}

/* One step of the program, in the order of ALSA's core */
static void program_acts(void)
{
	int side = rnd() % 2;
	struct snd_rawmidi_substream *s = &sides[side];

	in_program = true;
	if (!s->opened) {
		if (ops[side]->open(s))
			abort();
		if (side == SNDRV_RAWMIDI_STREAM_INPUT) {
			times++;	/* bytes from before are old */
			arrived = expected = 0;
		} else {
			written = taken = 0;
			draining = drained = false;
		}
		s->opened = true;
		opens++;
	} else if (side == SNDRV_RAWMIDI_STREAM_OUTPUT && !drained && rnd() % (draining ? 4096 : 16) == 0) {
		ops[side]->trigger(s, 0);	/* the program was killed */
		drained = true;
	} else if (side == SNDRV_RAWMIDI_STREAM_OUTPUT && !drained && !draining && rnd() % 4) {
		int n = 1 + rnd() % 600;

		if (written + n <= (int)sizeof(output)) {
			for (int i = 0; i < n; i++)
				output[written++] = rnd();
			ops[side]->trigger(s, 1);
		}
	} else if (side == SNDRV_RAWMIDI_STREAM_OUTPUT && !drained) {
		draining = true;	/* writes nothing more */
		if (!working && taken == written) {	/* waits for the work */
			ops[side]->drain(s);
			lost += uart;	/* the port may close now */
			drained = true;
		}
	} else if (side == SNDRV_RAWMIDI_STREAM_OUTPUT || rnd() % 4 == 0) {
		s->opened = false;
		other_side();
		ops[side]->close(s);
		if (!sides[0].opened && !sides[1].opened)	/* the driver may go now */
			leftover += power || queued;
		waiting |= !power;	/* until the serial port has emptied itself */
	}
	in_program = false;
}

static void other_side(void)
{
	if (depth > 1 || rnd() % 4)
		return;
	depth++;
	if (!in_port)
		port_acts();
	else if (!in_program && !waiting)
		program_acts();
	depth--;
}

int main(void)
{
	struct snd_card card = { .private_data = &driver, .driver = "SerialMIDI", .shortname = "SerialMIDI-0" };
	unsigned int flags;

	driver.serdev = &device;
	driver.card = &card;
	driver.baudrate = 31250;
	if (snd_serial_generic_rmidi(&driver, 1, 1, &driver.rmidi))
		return 1;
	flags = midi.info_flags;
	midi.info_flags = offsetof(struct snd_serial_generic, tx_buf);
	for (int i = 0, still = 0, before = 0; i < 4000000; i++) {
		depth = 1;
		if (rnd() % 2 && !waiting)
			program_acts();
		else
			port_acts();
		/* Bytes wait, and nothing moves although the UART asks for more */
		if (!sides[SNDRV_RAWMIDI_STREAM_OUTPUT].opened || drained || taken == written || taken != before)
			still = 0;
		else if (++still == 1000)
			stalls++;
		before = taken;
	}
	printf("Serial MIDI: %ld opens, %ld bytes received, %ld sent; faults: %ld NULL, %ld bad lengths, "
	       "%ld old bytes, %ld wrong, %ld lost, %ld on an ordinary worker, %ld stalls, "
	       "%ld left after the close, %ld closed during a write\n",
	       opens, received, sent, nulls, lengths, old, gaps, lost, slow, stalls, leftover, during);
	return flags != 7 || nulls || lengths || old || gaps || lost || slow || stalls || leftover || during ||
	       !opens || !received || !sent;
}
