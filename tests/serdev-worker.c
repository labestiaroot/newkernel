// SPDX-License-Identifier: GPL-2.0-only
/*
 * Two serial ports, one with a device behind it, are bound, used and unbound in
 * any order. The port with a device must be served by its own real-time thread,
 * and the other one by the workqueue. Nothing may touch a thread that is gone.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define likely(x) (x)
#define IS_ERR(p) ((uintptr_t)(p) > (uintptr_t)-4096)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define WARN_ON(x) ({ bool bad = (x); warnings += bad; bad; })
#define WARN_ON_ONCE(x) ((void)WARN_ON(x))
#define lockdep_assert_held(l) ((void)0)
#define trace_sched_kthread_work_queue_work(worker, work) ((void)0)
#define dev_info(dev, ...) ((void)(dev))

struct list_head { struct list_head *next, *prev; };
#define LIST_HEAD_INIT(l) { &(l), &(l) }
static void INIT_LIST_HEAD(struct list_head *l) { l->next = l->prev = l; }
static bool list_empty(const struct list_head *l) { return l->next == l; }
static void list_add_tail(struct list_head *n, struct list_head *l)
{
	n->next = l;
	n->prev = l->prev;
	l->prev->next = n;
	l->prev = n;
}
static void list_del_init(struct list_head *n)
{
	n->next->prev = n->prev;
	n->prev->next = n->next;
	INIT_LIST_HEAD(n);
}

struct task_struct { bool fifo; };
struct lock { bool gone, held; };
struct completion { bool done; };
#define COMPLETION_INITIALIZER_ONSTACK(c) { false }
#define complete(c) ((c)->done = true)
struct kthread_work;
struct kthread_worker {
	struct lock lock;
	struct list_head work_list, delayed_work_list;
	struct task_struct *task;
	struct kthread_work *current_work;
	struct task_struct thread;
};
struct kthread_work {
	struct list_head node;
	void (*func)(struct kthread_work *work);
	struct kthread_worker *worker;
	int canceling;
};
#define KTHREAD_WORK_INIT(work, fn) { .node = LIST_HEAD_INIT((work).node), .func = (fn) }
#define kthread_init_work(work, fn) \
	(memset(work, 0, sizeof(struct kthread_work)), INIT_LIST_HEAD(&(work)->node), (void)((work)->func = (fn)))
struct kthread_flush_work { struct kthread_work work; struct completion done; };
struct work_struct { void (*func)(struct work_struct *work); bool queued; };
#define INIT_WORK(work, fn) ((work)->func = (fn), (work)->queued = false)

struct tty_buffer { int unused; };
struct tty_bufhead {
	struct tty_buffer *head, *tail, sentinel;
	struct work_struct work;
	int lock, free, mem_used, priority, mem_limit;
	struct kthread_worker *worker;
	struct kthread_work kwork;
};
struct client { int unused; };
struct tty_port { struct tty_bufhead buf; const struct client *client_ops; void *client_data; };
#define TTYB_DEFAULT_MEM_LIMIT 65536
#define mutex_init(l) (*(l) = 0)
#define init_llist_head(l) (*(l) = 0)
#define atomic_set(p, v) (*(p) = (v))
#define tty_buffer_reset(b, size) ((void)(b))
#define tty_flip_buffer_commit(tail) ((void)(tail))
#define EXPORT_SYMBOL(x)

struct device { int unused; };
struct tty_driver { const char *name; };
struct serdev_controller { struct device dev; int nr; const struct client *ops; struct kthread_worker *worker; };
struct serport { struct tty_port *port; struct tty_driver *tty_drv; int tty_idx; };
static const struct client ctrl_ops, client_ops, tty_port_default_client_ops;

static int warnings, after_free, ordinary, wrong, lost, late;	/* faults */
static int live, binds, flushes;
static bool real_time;				/* this is the port's own thread */
static int in_workqueue;
static uint32_t seed = 3;
static uint32_t rnd(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}

/* Memory that has been given back stays readable here, but every use counts. */
static void lock(struct lock *l) { after_free += l->gone; warnings += l->held; l->held = true; }
static void unlock(struct lock *l) { l->held = false; }
#define raw_spin_lock_irqsave(l, f) ((f) = 0, lock(l))
#define raw_spin_unlock_irqrestore(l, f) ((void)(f), unlock(l))
#define raw_spin_lock_irq(l) lock(l)
#define raw_spin_unlock_irq(l) unlock(l)
#define wake_up_process(task) ((void)(task))
#define kthread_cancel_delayed_work_timer(work, flags) ((void)0)

static struct kthread_worker *worker_of(struct task_struct *task)
{
	return container_of(task, struct kthread_worker, thread);
}

static void run(struct kthread_worker *w)
{
	while (!list_empty(&w->work_list)) {
		struct kthread_work *work = container_of(w->work_list.next, struct kthread_work, node);

		list_del_init(&work->node);
		w->current_work = work;
		real_time = w->thread.fifo;
		work->func(work);
		real_time = false;
		w->current_work = NULL;
	}
}

static struct kthread_worker *current_worker[2];
static void wait_for_completion(struct completion *c)
{
	for (int i = 0; i < 2 && !c->done; i++)
		if (current_worker[i])
			run(current_worker[i]);
	if (!c->done) {
		printf("a wait does not end\n");
		exit(1);
	}
}

static struct { struct tty_port tty; bool started, bound, device; int waiting; } ports[2];
static int binding;				/* the port that is being bound */

static struct kthread_worker *kthread_create_worker(unsigned int flags, const char *name, int nr)
{
	struct kthread_worker *w;

	if (rnd() % 16 == 0)
		return ERR_PTR(-ENOMEM);
	w = calloc(1, sizeof(*w));
	INIT_LIST_HEAD(&w->work_list);
	INIT_LIST_HEAD(&w->delayed_work_list);
	w->task = &w->thread;
	current_worker[binding] = w;
	live++;
	return w;
}
static __attribute__((unused)) void sched_set_fifo(struct task_struct *task) { task->fifo = true; }
static void kthread_stop(struct task_struct *task) { run(worker_of(task)); }
static void kfree(struct kthread_worker *w)
{
	w->lock.gone = true;
	for (int i = 0; i < 2; i++)
		if (current_worker[i] == w)
			current_worker[i] = NULL;
	live--;
}

#define system_unbound_wq 0
static bool queue_work(int wq, struct work_struct *work)
{
	bool was = work->queued;

	work->queued = true;
	return !was;
}
static bool cancel_work_sync(struct work_struct *work)
{
	bool was = work->queued;

	work->queued = false;
	return was;
}
static void run_workqueue(struct work_struct *work)
{
	if (!work->queued)
		return;
	work->queued = false;
	in_workqueue++;
	work->func(work);
	in_workqueue--;
}
static __attribute__((unused)) bool flush_work(struct work_struct *work)
{
	run_workqueue(work);
	return true;
}

/* The buffer hands over what it holds. Only the way to here is under test. */
static void __flush_to_ldisc(struct tty_port *port)
{
	int i = port == &ports[1].tty;

	flushes++;
	if (!ports[i].bound)
		late++;
	if (ports[i].device ? !real_time : !in_workqueue)
		ordinary++;
	ports[i].waiting = 0;
}

static struct serdev_controller *serdev_controller_alloc(struct device *host, struct device *parent, size_t size)
{
	struct serdev_controller *ctrl = calloc(1, sizeof(*ctrl) + size);

	ctrl->nr = binding;
	return ctrl;
}
static void *serdev_controller_get_drvdata(struct serdev_controller *ctrl) { return ctrl ? ctrl + 1 : NULL; }
static void serdev_controller_put(struct serdev_controller *ctrl) { free(ctrl); }
static int serdev_controller_add(struct serdev_controller *ctrl);
static void serdev_controller_remove(struct serdev_controller *ctrl);

#include "serdev-under-test.h"

/* The device's driver may open the port at once, and bytes may come. */
static int serdev_controller_add(struct serdev_controller *ctrl)
{
	if (!ports[binding].device)
		return -ENODEV;
	if (rnd() % 16 == 0)
		return -ENOMEM;
	if (rnd() % 2) {
		ports[binding].bound = true;
		ports[binding].waiting++;
		tty_flip_buffer_push(&ports[binding].tty);
	}
	return 0;
}

static void close_port(int i)
{
	tty_buffer_cancel_work(&ports[i].tty);
	ports[i].waiting = 0;
	if (ports[i].tty.buf.work.queued || !list_empty(&ports[i].tty.buf.kwork.node))
		wrong++;	/* it would run after the port has gone */
}

static void serdev_controller_remove(struct serdev_controller *ctrl)
{
	close_port(ctrl->nr);
	ports[ctrl->nr].bound = false;
}

static void bind(int i)
{
	static struct tty_driver uart = { "uart" };
	static struct device parent;
	struct device *dev;

	if (!ports[i].started) {	/* once for each UART driver, not for each bind */
		tty_buffer_init(&ports[i].tty);
		INIT_LIST_HEAD(&ports[i].tty.buf.kwork.node);
		ports[i].tty.client_ops = &tty_port_default_client_ops;
		ports[i].started = true;
	}
	binding = i;
	dev = serdev_tty_port_register(&ports[i].tty, &parent, &parent, &uart, i);
	/* Without a device, the kernel makes an ordinary port. */
	ports[i].bound = ports[i].device ? !IS_ERR(dev) : PTR_ERR(dev) == -ENODEV;
	if ((ports[i].tty.client_ops == &client_ops) != (ports[i].device && ports[i].bound))
		wrong++;
	binds += ports[i].bound;
}

static void unbind(int i)
{
	if (ports[i].device) {
		if (serdev_tty_port_unregister(&ports[i].tty))
			wrong++;
	} else {
		close_port(i);
		if (serdev_tty_port_unregister(&ports[i].tty) != -ENODEV)
			wrong++;
	}
	ports[i].bound = false;
	tty_buffer_cancel_work(&ports[i].tty);	/* as tty_port_destroy() does */
}

int main(void)
{
	ports[0].device = true;
	for (int step = 0; step < 2000000; step++) {
		int i = rnd() % 2;
		struct tty_port *port = &ports[i].tty;

		if (!ports[i].bound) {
			bind(i);
		} else switch (rnd() % 8) {
		case 0:
			unbind(i);
			break;
		case 1:
			close_port(i);
			break;
		case 2:
			tty_buffer_flush_work(port);
			if (ports[i].waiting)
				lost++;
			break;
		case 3:
			ports[i].waiting++;
			tty_buffer_restart_work(port);
			break;
		default:
			ports[i].waiting++;
			tty_flip_buffer_push(port);
		}
		if (rnd() % 2) {
			for (int k = 0; k < 2; k++) {
				if (current_worker[k])
					run(current_worker[k]);
				if (ports[k].started)
					run_workqueue(&ports[k].tty.buf.work);
				if (ports[k].waiting)
					lost++;
			}
		}
		if (live != ports[0].bound)
			wrong++;	/* a thread too many, or none */
	}
	printf("Serial port threads: %d binds, %d deliveries; faults: %d uses after free, %d warnings, "
	       "%d deliveries by the wrong thread, %d lost, %d late, %d other\n",
	       binds, flushes, after_free, warnings, ordinary, lost, late, wrong);
	return after_free || warnings || ordinary || lost || late || wrong || !binds || !flushes;
}
