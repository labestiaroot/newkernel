// SPDX-License-Identifier: GPL-2.0-only
/* Deterministic workqueue and clock model for the FEC maintenance callback. */
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "FEC line %d: %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

struct workqueue_struct { int id; };
struct work_struct { void (*run)(struct work_struct *); };
struct delayed_work { struct work_struct work; bool pending; };
struct platform_device { struct { struct device_node *of_node; } dev; };
struct fec_enet_private {
	struct platform_device *pdev;
	struct delayed_work time_keep;
	struct workqueue_struct *time_keep_wq;
	int time_keep_cpu;
	struct {
		char name[16];
		int owner, max_adj, n_alarm, n_ext_ts, n_per_out, n_pins, pps;
		int adjfine, adjtime, gettime64, settime64, enable;
	} ptp_caps;
	struct { int function; } perout_timer;
	bool ptp_clk_mutex, ptp_clk_on, tmreg_lock, pps_enable;
	unsigned int pps_channel, cycle_speed, ptp_inc, tc;
	int *ptp_clock;
};
struct net_device { struct fec_enet_private priv; };

static struct net_device net;
static struct fec_enet_private *f = &net.priv;
static struct workqueue_struct bound, unbound;
static bool sp16, failed, timer_cancelled;
static int phc, error;
static unsigned int ticks, queued, reads, locks, unregisters;

#define system_percpu_wq (&bound)
#define system_unbound_wq (&unbound)
#define HZ ticks
#define NSEC_PER_SEC 1000000000
#define DEFAULT_PPS_CHANNEL 0
#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
#define INIT_DELAYED_WORK(d, fn) ((d)->work.run = (fn))
#define WORK_CPU_UNBOUND 4
#define of_machine_is_compatible(id) (sp16 && !strcmp(id, "pioneer,toraiz-sp16"))
#define platform_get_drvdata(p) ((void)(p), &net)
#define netdev_priv(n) (&(n)->priv)
#define strscpy(dst, src, len) snprintf(dst, len, "%s", src)
#define of_property_read_u32(np, key, out) ((void)(np))
#define clk_get_rate(clk) 50000000
#define fec_ptp_start_cyclecounter(n) ((void)(n))
#define platform_get_irq_byname_optional(p, name) (-1)
#define platform_get_irq_optional(p, idx) ((void)(idx), -1)
#define devm_request_irq(...) 0
#define dev_warn(...) ((void)0)
#define dev_err(...) ((void)0)
#define ptp_clock_register(caps, dev) (failed ? &error : &phc)
#define IS_ERR(ptr) ((ptr) == &error)
#define fec_ptp_enable_pps(dev, state) ((dev)->pps_enable = (state))
#define hrtimer_init(...) (timer_cancelled = false)
#define hrtimer_cancel(t) do { CHECK(!f->time_keep.pending); timer_cancelled = true; } while (0)
enum { THIS_MODULE, fec_ptp_adjfine, fec_ptp_adjtime, fec_ptp_gettime,
       fec_ptp_settime, fec_ptp_enable, fec_ptp_pps_perout_handler };

#define spin_lock_init(l) (*(l) = false)
#define mutex_lock(l) do { CHECK(!*(l)); *(l) = true; locks++; } while (0)
#define mutex_unlock(l) do { CHECK(*(l) && !f->tmreg_lock); *(l) = false; } while (0)
#define spin_lock_irqsave(l, s) do { CHECK(f->ptp_clk_mutex && !*(l)); *(l) = true; (s) = 1; } while (0)
#define spin_unlock_irqrestore(l, s) do { CHECK(*(l) && (s)); *(l) = false; } while (0)

static void timecounter_read(unsigned int *counter)
{
	CHECK(counter == &f->tc && f->ptp_clk_on && f->ptp_clk_mutex && f->tmreg_lock);
	reads++;
}

static void queue_delayed_work_on(int cpu, struct workqueue_struct *wq,
				  struct delayed_work *work, unsigned long delay)
{
	CHECK(work == &f->time_keep && work->work.run && !work->pending);
	CHECK(!f->ptp_clk_mutex && !f->tmreg_lock && delay == ticks);
	CHECK(wq == (sp16 ? &unbound : &bound));
	CHECK(cpu == (sp16 ? 0 : WORK_CPU_UNBOUND));
	work->pending = true;
	queued++;
}

static void cancel_delayed_work_sync(struct delayed_work *work)
{
	CHECK(work == &f->time_keep && work->pending && !f->pps_enable);
	CHECK(!f->ptp_clk_mutex && !f->tmreg_lock);
	work->pending = false;
}

static void ptp_clock_unregister(int *clock)
{
	CHECK(clock == &phc && timer_cancelled && !f->time_keep.pending);
	unregisters++;
}

#include <fec-under-test.h>

static void exercise(bool repeat)
{
	struct platform_device dev = { 0 };
	struct delayed_work *d = &f->time_keep;
	unsigned int expected = 0;

	*f = (struct fec_enet_private){ .pdev = &dev };
	queued = reads = locks = unregisters = 0;
	fec_ptp_init(&dev, 0);
	CHECK(queued == 1 && d->pending && d->work.run == fec_time_keep);
	for (unsigned int i = 0; repeat && i < 4; i++) {
		f->ptp_clk_on = i == 1 || i == 2;
		expected += f->ptp_clk_on;
		d->pending = false;
		d->work.run(&d->work);
		CHECK(d->pending && queued == i + 2 && reads == expected && locks == i + 1);
	}
	f->pps_enable = repeat;
	fec_ptp_stop(&dev);
	CHECK(!d->pending && timer_cancelled && unregisters == !failed);
}

int main(void)
{
	for (int mode = 0; mode < 8; mode++) {
		sp16 = mode & 1;
		failed = mode & 2;
		ticks = mode & 4 ? 1000 : 250;
		exercise(false);
		exercise(true);
	}
	puts("16 FEC PTP lifecycles passed, including 32 clock maintenance callbacks");
	return 0;
}
