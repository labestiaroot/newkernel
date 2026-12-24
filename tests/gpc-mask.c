// SPDX-License-Identifier: GPL-2.0-only
/* Host-only check of the i.MX6 GPC interrupt masks: the whole driver runs against a model of its registers. */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
#define __iomem
#define __init
#define __maybe_unused __attribute__((unused))
#define CONFIG_SMP 1
#define pr_err(...) ((void)0)
#define pr_warn(...) ((void)0)
#define WARN_ON(x) (x)

/* The GPC: 0x2b0 bytes of registers. */
static u32 regs[0x2b0 / 4];
static int reads;

/* What another core does while this one waits for the slow bus, unless this one holds the lock. */
static void (*other_core)(void);
static _Thread_local bool locked;

static void let_other_core_run(void)
{
	void (*run)(void) = other_core;

	if (!run || locked)
		return;
	other_core = NULL;
	run();
}

static u32 readl_relaxed(const void *a)
{
	u32 v = regs[((const char *)a - (const char *)regs) / 4];

	reads++;
	let_other_core_run();
	return v;
}

static void writel_relaxed(u32 v, void *a)
{
	let_other_core_run();
	regs[((char *)a - (char *)regs) / 4] = v;
}

typedef atomic_flag raw_spinlock_t;
#define DEFINE_RAW_SPINLOCK(x) raw_spinlock_t x = ATOMIC_FLAG_INIT
#define raw_spin_lock_irqsave(l, f) do { (f) = 0; while (atomic_flag_test_and_set(l)) ; locked = true; } while (0)
#define raw_spin_unlock_irqrestore(l, f) do { (void)(f); locked = false; atomic_flag_clear(l); } while (0)

typedef unsigned long irq_hw_number_t;
struct irq_data { unsigned long hwirq; };
struct cpumask;
struct irq_chip {
	const char *name;
	void (*irq_eoi)(struct irq_data *);
	void (*irq_mask)(struct irq_data *);
	void (*irq_unmask)(struct irq_data *);
	int (*irq_retrigger)(struct irq_data *);
	int (*irq_set_wake)(struct irq_data *, unsigned int);
	int (*irq_set_type)(struct irq_data *, unsigned int);
	int (*irq_set_affinity)(struct irq_data *, const struct cpumask *, bool);
};
static void irq_chip_eoi_parent(struct irq_data *d) { (void)d; }
static void irq_chip_mask_parent(struct irq_data *d) { (void)d; }
static void irq_chip_unmask_parent(struct irq_data *d) { (void)d; }
static int irq_chip_retrigger_hierarchy(struct irq_data *d) { (void)d; return 0; }
static int irq_chip_set_type_parent(struct irq_data *d, unsigned int t) { (void)d; (void)t; return 0; }
static int irq_chip_set_affinity_parent(struct irq_data *d, const struct cpumask *m, bool f) { (void)d; (void)m; (void)f; return 0; }

struct device_node { bool old; };
struct fwnode_handle;
struct irq_fwspec { struct fwnode_handle *fwnode; int param_count; u32 param[3]; };
struct irq_domain { struct irq_domain *parent; struct fwnode_handle *fwnode; };
struct irq_domain_ops {
	int (*translate)(struct irq_domain *, struct irq_fwspec *, unsigned long *, unsigned int *);
	int (*alloc)(struct irq_domain *, unsigned int, unsigned int, void *);
	void (*free)(struct irq_domain *, unsigned int, unsigned int);
};
static struct irq_domain gic, gpc;
static struct device_node node;
static bool is_of_node(struct fwnode_handle *f) { (void)f; return true; }
static void irq_domain_set_hwirq_and_chip(struct irq_domain *d, unsigned int v, irq_hw_number_t h, const struct irq_chip *c, void *x)
{ (void)d; (void)v; (void)h; (void)c; (void)x; }
static int irq_domain_alloc_irqs_parent(struct irq_domain *d, unsigned int v, unsigned int n, void *a)
{ (void)d; (void)v; (void)n; (void)a; return 0; }
static void irq_domain_free_irqs_common(struct irq_domain *d, unsigned int v, unsigned int n) { (void)d; (void)v; (void)n; }
static struct irq_domain *irq_find_host(struct device_node *n) { (void)n; return &gic; }
static void *of_iomap(struct device_node *n, int i) { (void)n; (void)i; return regs; }
static void iounmap(void *p) { (void)p; }
static struct irq_domain *irq_domain_add_hierarchy(struct irq_domain *p, unsigned int f, unsigned int s, struct device_node *n,
						   const struct irq_domain_ops *o, void *h)
{ (void)p; (void)f; (void)s; (void)n; (void)o; (void)h; return &gpc; }
#define OF_POPULATED 0
static void of_node_clear_flag(struct device_node *n, int f) { (void)n; (void)f; }
static struct device_node *of_find_compatible_node(void *a, void *b, const char *c) { (void)a; (void)b; (void)c; return &node; }
static bool of_property_read_bool(struct device_node *n, const char *p) { (void)p; return !n->old; }
static void of_node_put(struct device_node *n) { (void)n; }
#define IRQCHIP_DECLARE(a, b, c)

#include "gpc-under-test.h"

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "%s: line %d: %s\n", argv[1], __LINE__, #expr); \
		return 1; \
	} \
} while (0)

static u32 imr(int i) { return regs[2 + i]; }
static void set(unsigned int irq, bool on)
{
	struct irq_data d = { .hwirq = irq };

	(on ? imx_gpc_chip.irq_unmask : imx_gpc_chip.irq_mask)(&d);
}

static void close_33(void) { set(33, false); }
static void open_33(void) { set(33, true); }

/* A driver that lets its interrupt wake the system, and takes it back. Without a lock this fails in nearly every run. */
static void *wake(void *hwirq)
{
	struct irq_data d = { .hwirq = *(unsigned int *)hwirq };

	for (int i = 0; i < 300000; i++) {
		imx_gpc_chip.irq_set_wake(&d, 1);
		if (!(((volatile u32 *)gpc_wake_irqs)[d.hwirq / 32] >> d.hwirq % 32 & 1))
			return "a wake-up interrupt was lost";
		imx_gpc_chip.irq_set_wake(&d, 0);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	if (!strcmp(argv[1], "old-tree")) {
		/* A device tree without the interrupt controller: the boot loader's masks stay. */
		node.old = true;
		for (int i = 0; i < 4; i++)
			regs[2 + i] = 0x1000u + i;
		imx_gpc_check_dt();
		imx_gpc_hwirq_unmask(0);
		imx_gpc_hwirq_mask(0);
		CHECK(imr(0) == 0x1001 && imr(1) == 0x1001 && imr(2) == 0x1002 && imr(3) == 0x1003);
		return 0;
	}
	for (int i = 0; i < 4; i++)
		regs[2 + i] = 0x5a5a5a5a;
	CHECK(!imx_gpc_init(&node, &node));
	for (int i = 0; i < 4; i++)
		CHECK(imr(i) == ~0u);
	if (!strcmp(argv[1], "each")) {
		u32 want[4] = { ~0u, ~0u, ~0u, ~0u };

		for (unsigned int k = 0; k < 4 * 128; k++) {
			unsigned int irq = k * 37 % 128;
			bool on = k / 128 % 2 == 0;

			set(irq, on);
			want[irq / 32] = on ? want[irq / 32] & ~(1u << irq % 32) : want[irq / 32] | 1u << irq % 32;
			for (int i = 0; i < 4; i++)
				CHECK(imr(i) == want[i]);
		}
	} else if (!strcmp(argv[1], "no-read")) {
		reads = 0;
		set(2, true);
		set(2, false);
		CHECK(reads == 0);
	} else if (!strcmp(argv[1], "two-cores")) {
		/* Core 1 changes interrupt 33 in the middle of core 0's change of interrupt 32, in the same register. */
		for (int k = 0; k < 4; k++) {
			bool on = k & 1, other = k & 2;

			set(32, !on);
			set(33, !other);
			other_core = other ? open_33 : close_33;
			set(32, on);
			let_other_core_run();	/* if it had to wait for the lock */
			CHECK(!other_core);
			CHECK(imr(1) == ~((u32)on | (u32)other << 1));
		}
	} else if (!strcmp(argv[1], "wakes")) {
		static unsigned int irq[4] = { 32, 40, 48, 56 };
		pthread_t t[4];
		void *r[4];

		for (int i = 0; i < 4; i++)
			CHECK(!pthread_create(&t[i], NULL, wake, &irq[i]));
		for (int i = 0; i < 4; i++)
			CHECK(!pthread_join(t[i], &r[i]));
		for (int i = 0; i < 4; i++)
			if (r[i])
				fprintf(stderr, "wakes: %s\n", (char *)r[i]);
		CHECK(!r[0] && !r[1] && !r[2] && !r[3]);
	} else if (!strcmp(argv[1], "suspend")) {
		struct irq_data wake = { .hwirq = 40 };

		set(3, true);
		set(40, true);
		set(127, true);
		CHECK(!imx_gpc_chip.irq_set_wake(&wake, 1));
		for (int round = 0; round < 2; round++) {
			/* The order of imx6q_pm_enter() when the suspend code cannot run from on-chip RAM. */
			imx_gpc_hwirq_unmask(0);
			imx_gpc_hwirq_mask(0);
			imx_gpc_mask_all();
			for (int i = 0; i < 4; i++)
				CHECK(imr(i) == ~0u);
			imx_gpc_restore_all();
			CHECK(imr(0) == ~(1u << 3) && imr(1) == ~(1u << 8) && imr(2) == ~0u && imr(3) == ~(1u << 31));
			imx_gpc_pre_suspend(true);
			CHECK(imr(0) == ~0u && imr(1) == ~(1u << 8) && imr(2) == ~0u && imr(3) == ~0u);
			CHECK(regs[0x2a0 / 4] == 1);
			imx_gpc_post_resume();
			CHECK(regs[0x2a0 / 4] == 0);
			CHECK(imr(0) == ~(1u << 3) && imr(1) == ~(1u << 8) && imr(2) == ~0u && imr(3) == ~(1u << 31));
		}
	} else {
		return 2;
	}
	return 0;
}
