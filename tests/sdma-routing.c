// SPDX-License-Identifier: GPL-2.0-only
/* Register indices are private array slots, never physical addresses. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "routing line %d: %s\n", __LINE__, #expr); \
		exit(1); \
	} \
} while (0)

typedef uint32_t u32;
#define BIT(n) (1UL << (n))
#define __set_bit(n, ptr) (*(ptr) |= BIT(n))
#define __clear_bit(n, ptr) (*(ptr) &= ~BIT(n))
#define SDMA_DONE0_CONFIG_DONE_SEL BIT(7)
#define SDMA_DONE0_CONFIG_DONE_DIS BIT(6)
enum { SDMA_H_EVTOVR, SDMA_H_HOSTOVR, SDMA_H_DSPOVR, SDMA_DONE0_CONFIG, EVENTS };
enum { A = 5, B = 31, EVENT = 17, OTHER = BIT(9) };
struct sdma_engine { u32 regs[EVENTS + 32]; bool routing_lock; };
struct sdma_channel { struct sdma_engine *sdma; int channel; bool sw_done; };

static struct sdma_engine engine;
static struct sdma_channel a = { &engine, A, false }, b = { &engine, B, false };
static int reads, writes, failures;
static u32 *interrupt_at;
static bool pending;
static void run_peer(void);

static u32 chnenbl_ofs(struct sdma_engine *sdma, unsigned int event)
{
	CHECK(sdma == &engine && event < 32);
	return EVENTS + event;
}

static u32 readl_relaxed(const u32 *address)
{
	u32 value = *address;

	reads++;
	if (address == interrupt_at) {
		/* One shot. B runs now unless A still owns the shared lock. */
		interrupt_at = NULL;
		if (engine.routing_lock)
			pending = true;
		else
			run_peer();
	}
	return value;
}

static void writel_relaxed(u32 value, u32 *address)
{
	writes++;
	*address = value;
}

#define writel writel_relaxed
static inline unsigned long acquire(bool *lock)
{
	CHECK(lock == &engine.routing_lock && !*lock);
	*lock = true;
	return 1;
}

static inline void release(bool *lock, unsigned long flags)
{
	CHECK(lock == &engine.routing_lock && *lock && flags == 1);
	*lock = false;
	if (pending) {
		pending = false;
		run_peer();
	}
}

#define spin_lock_irqsave(lock, flags) ((flags) = acquire(lock))
#define spin_unlock_irqrestore(lock, flags) release(lock, flags)
#include <routing.h>

static enum { OWN, ENABLE, DISABLE } peer_action;

static void run_peer(void)
{
	if (peer_action == OWN)
		CHECK(sdma_config_ownership(&b, false, false, false) == 0);
	else if (peer_action == ENABLE)
		sdma_event_enable(&b, EVENT);
	else
		sdma_event_disable(&b, EVENT);
}

static void expect_mask(const char *name, u32 actual, u32 expected)
{
	CHECK(!interrupt_at && !pending && !engine.routing_lock);
	if (actual != expected) {
		fprintf(stderr, "%s: got %08x, expected %08x\n", name, actual, expected);
		failures++;
	}
}

static void check_ownership(void)
{
	static const char *names[] = { "EVTOVR", "HOSTOVR", "DSPOVR" };
	u32 *regs = engine.regs;

	/* Start each bit opposite its target. True means clear the bit. */
	for (unsigned mode = 0; mode < 8; mode++) {
		for (int i = 0; i < 3; i++)
			regs[i] = OTHER | ((mode & BIT(i)) ? BIT(A) : 0);
		reads = writes = 0;
		int ret = sdma_config_ownership(&a, mode & 1, mode & 2, mode & 4);
		if (mode == 7) {
			CHECK(ret == -EINVAL && !reads && !writes && !engine.routing_lock);
		} else {
			CHECK(ret == 0);
			for (int i = 0; i < 3; i++)
				CHECK(regs[i] == (OTHER | ((mode & BIT(i)) ? 0 : BIT(A))));
		}
	}

	peer_action = OWN;
	for (int i = 0; i < 3; i++) {
		regs[0] = regs[1] = regs[2] = OTHER;
		interrupt_at = &regs[i];
		CHECK(sdma_config_ownership(&a, false, false, false) == 0);
		expect_mask(names[i], regs[i], OTHER | BIT(A) | BIT(B));
	}
	reads = writes = 0;
	CHECK(sdma_config_ownership(&a, false, false, false) == 0);
	if (reads != 3 || writes != 0) {
		fprintf(stderr, "unchanged ownership: %d reads, %d writes\n", reads, writes);
		failures++;
	}
}

static void check_events(void)
{
	u32 *mask = &engine.regs[EVENTS + EVENT];
	u32 *done = &engine.regs[SDMA_DONE0_CONFIG];

	*done = OTHER | SDMA_DONE0_CONFIG_DONE_DIS;
	*mask = OTHER;
	peer_action = ENABLE;
	interrupt_at = mask;
	sdma_event_enable(&a, EVENT);
	expect_mask("CHNENBL enable", *mask, OTHER | BIT(A) | BIT(B));

	*mask = OTHER | BIT(A) | BIT(B);
	peer_action = DISABLE;
	interrupt_at = mask;
	sdma_event_disable(&a, EVENT);
	expect_mask("CHNENBL disable", *mask, OTHER);
	CHECK(*done == (OTHER | SDMA_DONE0_CONFIG_DONE_DIS));

	a.sw_done = true;
	sdma_event_enable(&a, 31);
	CHECK(engine.regs[EVENTS + 31] == BIT(A));
	CHECK(*done == (OTHER | SDMA_DONE0_CONFIG_DONE_SEL));
	sdma_event_disable(&a, 31);
	CHECK(engine.regs[EVENTS + 31] == 0 && *done == (OTHER | SDMA_DONE0_CONFIG_DONE_SEL));
}

int main(void)
{
	check_ownership();
	check_events();
	CHECK(!engine.routing_lock && !pending && !interrupt_at);
	if (failures)
		return 1;
	puts("SDMA ownership, event masks and software completion passed");
	return 0;
}
