// SPDX-License-Identifier: GPL-2.0-only
/* Model for tests/ipu-planes.py: one screen, its two planes and their users. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __user
#include <drm_fourcc.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
typedef int64_t ktime_t;
typedef int irqreturn_t;
typedef int wait_queue_head_t;
typedef struct { int counter; } atomic_t;
typedef struct { u64 counter; } atomic64_t;
typedef struct { bool held; } spinlock_t;
typedef struct { unsigned int sequence; } seqlock_t;
struct mutex { bool held; };

static const char *test_case;
static unsigned int seed_now;
#define FAIL(...) do { fprintf(stderr, "%s, sequence %u: ", test_case, seed_now); fprintf(stderr, __VA_ARGS__); \
	fputc('\n', stderr); exit(1); } while (0)
#define CHECK(x) do { if (!(x)) FAIL("line %d: %s", __LINE__, #x); } while (0)

/* What the driver and the frame counter use of the kernel */
#define __iomem
#define __printf(a, b)
#define EXPORT_SYMBOL_GPL(x) struct exported_##x
#define fallthrough __attribute__((fallthrough))
#define BIT(n) (1u << (n))
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))
#define round_up ALIGN
#define IS_ALIGNED(x, a) ((x) % (a) == 0)
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define container_of(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define swap(a, b) do { __typeof__(a) t_ = (a); (a) = (b); (b) = t_; } while (0)
#define unlikely(x) (x)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define BUG_ON(x) CHECK(!(x))
#define WARN_ON(x) ({ bool warn_ = (x); if (warn_) FAIL("driver line %d warns: %s", __LINE__, #x); warn_; })
#define WARN_ON_ONCE WARN_ON
#define drm_WARN_ON(dev, x) WARN_ON(x)
#define drm_WARN_ON_ONCE(dev, x) WARN_ON(x)
#define drm_dbg_core(...) ((void)0)
#define drm_dbg_vbl(...) ((void)0)
#define DRM_DEBUG_KMS(...) ((void)0)
#define DRM_ERROR(...) FAIL("driver line %d reports an error", __LINE__)
#define dev_dbg(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) do { (void)(dev); FAIL(__VA_ARGS__); } while (0)
#define dev_err dev_warn
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define GFP_KERNEL 0
#define DRM_FORMAT_MAX_PLANES 4u
#define PAGE_SIZE 4096
#define IRQ_HANDLED 1
#define IRQ_WAKE_THREAD 2
#define HZ 100
#define max(a, b) ((a) > (b) ? (a) : (b))
#define div_s64(a, b) ((a) / (b))
#define DRM_TIMESTAMP_MAXRETRIES 3
#define DRIVER_MODESET 1
#define DRIVER_ATOMIC 2
#define DIV_ROUND_CLOSEST_ULL(a, b) (((a) + (b) / 2) / (b))

static ktime_t time_now;	/* ns */
#define jiffies ((unsigned long)(time_now / 10000000))
#define ktime_get() (time_now)
#define ktime_to_ns(t) (t)
#define ktime_sub(a, b) ((a) - (b))
struct timespec64 { int64_t tv_sec; long tv_nsec; };
static struct timespec64 ktime_to_timespec64(ktime_t t)
{
	return (struct timespec64){ t / 1000000000, t % 1000000000 };
}

static int locks;	/* interrupts are off while one is held */
static void interrupts(void);
static void spin_lock(spinlock_t *l) { CHECK(!l->held); l->held = true; locks++; }
static void spin_unlock(spinlock_t *l)
{
	CHECK(l->held);
	l->held = false;
	if (!--locks)
		interrupts();
}
#define raw_spin_lock spin_lock
#define raw_spin_unlock spin_unlock
#define spin_lock_irq spin_lock
#define spin_unlock_irq spin_unlock
#define spin_lock_irqsave(l, f) do { (f) = 1; spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, f) do { CHECK((f) == 1); spin_unlock(l); } while (0)
#define assert_spin_locked(l) CHECK((l)->held)
static void mutex_init(struct mutex *m) { m->held = false; }
static void mutex_lock(struct mutex *m) { CHECK(!m->held); m->held = true; }
static void mutex_unlock(struct mutex *m) { CHECK(m->held); m->held = false; }
#define write_seqlock(l) ((l)->sequence++)
#define write_sequnlock(l) ((l)->sequence++)
#define read_seqbegin(l) ((l)->sequence)
#define read_seqretry(l, s) ((l)->sequence != (s))
#define atomic_read(a) ((a)->counter)
#define atomic_inc(a) ((a)->counter++)
#define atomic_dec(a) ((a)->counter--)
#define atomic_add_return(n, a) ((a)->counter += (n))
#define atomic_dec_and_test(a) (--(a)->counter == 0)
#define atomic64_read(a) ((a)->counter)
#define atomic64_set(a, n) ((a)->counter = (n))
#define atomic64_add(n, a) ((a)->counter += (n))
#define wake_up(q) ((void)(q))

struct list_head { struct list_head *next, *prev; };
static void INIT_LIST_HEAD(struct list_head *l) { l->next = l->prev = l; }
static bool list_empty(const struct list_head *l) { return l->next == l; }
static void list_del(struct list_head *e) { e->next->prev = e->prev; e->prev->next = e->next; }
static void list_add_tail(struct list_head *e, struct list_head *l)
{
	e->next = l;
	e->prev = l->prev;
	l->prev->next = e;
	l->prev = e;
}
#define list_for_each_entry_safe(e, n, l, m) \
	for (e = container_of((l)->next, __typeof__(*e), m), n = container_of(e->m.next, __typeof__(*e), m); \
	     &e->m != (l); e = n, n = container_of(n->m.next, __typeof__(*e), m))

struct timer_list { unsigned long expires; bool armed; };
#define from_timer(v, t, field) container_of(t, __typeof__(*(v)), field)
static void mod_timer(struct timer_list *t, unsigned long expires) { t->expires = expires; t->armed = true; }
struct kthread_worker;

/* The display objects */
struct device { struct device *parent; void *data, *of_node; };
static void *dev_get_drvdata(struct device *d) { return d->data; }
struct drm_display_mode { int crtc_clock; };
struct drm_file;
struct drm_pending_event { struct drm_event *event; struct drm_file *file_priv; struct list_head link; };
struct drm_rect { int x1, y1, x2, y2; };
#define drm_rect_width(r) ((r)->x2 - (r)->x1)
#define drm_rect_height(r) ((r)->y2 - (r)->y1)
enum drm_color_encoding { DRM_COLOR_YCBCR_BT601, DRM_COLOR_YCBCR_BT709, DRM_COLOR_YCBCR_BT2020 };
enum drm_color_range { DRM_COLOR_YCBCR_LIMITED_RANGE, DRM_COLOR_YCBCR_FULL_RANGE };
enum drm_plane_type { DRM_PLANE_TYPE_OVERLAY, DRM_PLANE_TYPE_PRIMARY, DRM_PLANE_TYPE_CURSOR };
struct drm_device;
struct drm_crtc;
struct drm_format_info;
#include "types.h"

struct drm_device {
	struct device *dev;
	spinlock_t event_lock, vbl_lock, vblank_time_lock;
	struct drm_vblank_crtc *vblank;
	struct list_head vblank_event_list;
	unsigned int num_crtcs;
	u32 max_vblank_count;
	bool vblank_disable_immediate;
	struct { int num_total_plane; } mode_config;
};
struct drm_gem_dma_object { u32 dma_addr; };
struct drm_framebuffer {
	const struct drm_format_info *format;
	unsigned int pitches[4], offsets[4], width, height;
	u64 modifier;
	struct drm_gem_dma_object obj[3];
};
#define drm_fb_dma_get_gem_obj(fb, plane) (&(fb)->obj[plane])
struct drm_crtc_state {
	struct drm_crtc *crtc;
	bool enable, active, mode_changed, active_changed, connectors_changed;
	u32 plane_mask;
	struct drm_pending_vblank_event *event;
};
struct drm_crtc_funcs {
	u32 (*get_vblank_counter)(struct drm_crtc *crtc);
	int (*enable_vblank)(struct drm_crtc *crtc);
	void (*disable_vblank)(struct drm_crtc *crtc);
	bool (*get_vblank_timestamp)(struct drm_crtc *crtc, int *max_error, ktime_t *time, bool in_irq);
};
struct drm_plane;
struct drm_crtc {
	struct drm_device *dev;
	struct drm_plane *primary;
	struct drm_crtc_state *state;
	const struct drm_crtc_funcs *funcs;
};
struct drm_plane_state {
	struct drm_crtc *crtc;
	struct drm_framebuffer *fb;
	struct drm_rect src, dst;
	unsigned int normalized_zpos;
	enum drm_color_encoding color_encoding;
	enum drm_color_range color_range;
};
struct drm_plane {
	struct { u32 id; } base;
	struct drm_device *dev;
	struct drm_plane_state *state;
	enum drm_plane_type type;
};
struct drm_atomic_state {
	struct drm_device *dev;
	struct { struct drm_plane *ptr; struct drm_plane_state *old_state, *new_state; } planes[2];
	struct drm_crtc_state *old_crtc_state, *new_crtc_state;
};

static struct drm_crtc *the_crtc;
#define drm_core_check_feature(dev, feature) ((void)(dev), true)
#define drm_dev_has_vblank(dev) ((dev)->num_crtcs != 0)
#define drm_crtc_index(crtc) ((void)(crtc), 0u)
#define drm_crtc_from_index(dev, pipe) ((void)(dev), (void)(pipe), the_crtc)
#define drm_plane_mask(plane) BIT((plane)->base.id)
#define drm_atomic_get_old_plane_state(s, p) ((s)->planes[(p)->base.id].old_state)
#define drm_atomic_get_new_plane_state(s, p) ((s)->planes[(p)->base.id].new_state)
#define drm_atomic_get_old_crtc_state(s, c) ((s)->old_crtc_state)
#define drm_atomic_get_new_crtc_state(s, c) ((s)->new_crtc_state)
#define drm_atomic_get_existing_crtc_state drm_atomic_get_new_crtc_state
#define for_each_oldnew_plane_in_state(s, plane, o, n, i) for (i = 0; i < 2; i++) \
	if (((plane) = (s)->planes[i].ptr, (o) = (s)->planes[i].old_state, (n) = (s)->planes[i].new_state, (plane)))
#define for_each_old_plane_in_state(s, plane, o, i) for (i = 0; i < 2; i++) \
	if (((plane) = (s)->planes[i].ptr, (o) = (s)->planes[i].old_state, (plane)))
#define drm_atomic_crtc_state_for_each_plane(plane, state) \
	for (int p_ = 0; p_ < 2; p_++) if ((state)->plane_mask & BIT(p_) && ((plane) = &planes[p_].base))
static bool drm_atomic_crtc_needs_modeset(const struct drm_crtc_state *s)
{
	return s->mode_changed || s->active_changed || s->connectors_changed;
}
static bool drm_atomic_plane_disabling(struct drm_plane_state *old, struct drm_plane_state *new)
{
	return old->crtc && !new->crtc;
}
#define DRM_PLANE_NO_SCALING (1 << 16)
#define drm_atomic_helper_check_plane_state(new, crtc, min, max, position, update) ((void)(position), 0)
#define trace_drm_vblank_event_delivered(...) ((void)0)
#define trace_drm_vblank_event(pipe, seq, time, precise) ((void)(precise))
#define drm_handle_vblank_works(v) ((void)(v))
#define drm_vblank_cancel_pending_works(v) ((void)(v))
#define drm_vblank_flush_worker(v) ((void)(v))
static void drm_send_event_timestamp_locked(struct drm_device *dev, struct drm_pending_event *e, ktime_t time);

/* The display controller: a channel reads a picture, the blender puts one over the other */
struct irq_domain { int unused; };
struct ipu_soc {
	struct ipu_dp_priv *dp_priv; struct device *dev; struct irq_domain *domain; void *cm_reg;
	struct irq_chip_generic *irq_chip[15];
};
struct ipu_dc; struct ipu_di; struct ipu_dp;
struct dmfc_channel { bool on; };
struct ipuv3_channel;
#include "plane.h"
struct ipuv3_channel {
	struct ipu_soc *ipu;
	int num;
	bool enabled, separate, idle;
	u32 buffer[2];
	int current;
	bool ready[2], fresh[2];
	unsigned int width, height, stride, bits;
	unsigned int nfields;
	struct { u32 field, value; } fields[32];
};
enum { IPUV3_CHANNEL_MEM_BG_SYNC = 23, IPUV3_CHANNEL_MEM_FG_SYNC = 27, IPUV3_CHANNEL_MEM_DC_SYNC = 28 };
enum { IPU_DP_FLOW_SYNC_BG = 0, IPU_DP_FLOW_SYNC_FG = 1 };
static struct ipu_soc ipu;
static u32 dp_registers[0x200];
static bool controller, screen, blender;
static bool dp_open;		/* written, and not yet handed over to the next frame */
static bool dp_asked;		/* the next frame takes the registers over, as they are then */
static void check_within_commit(void);

static u32 readl(void *address) { return *(u32 *)address; }
static void writel(u32 value, void *address)
{
	*(u32 *)address = value;
	dp_open = true;
	check_within_commit();
}
static void *devm_kzalloc(struct device *d, size_t size, int flags)
{
	static char pool[4096] __attribute__((aligned(16)));

	CHECK(size <= sizeof(pool));
	return memset(pool, 0, size);
}
#define devm_ioremap(dev, base, size) ((void *)dp_registers)
static void ipu_srm_dp_update(struct ipu_soc *ipu, bool sync);
#define IPU_CONF_DP_EN 0
#define ipu_module_enable(ipu, bit) ((void)(blender = true))
#define ipu_module_disable(ipu, bit) ((void)(blender = false))
#define ipu_prg_present(ipu) false
#define ipu_prg_enable(ipu) ((void)0)
#define ipu_prg_disable(ipu) ((void)0)
#define ipu_prg_channel_disable(ch) ((void)0)
#define ipu_prg_channel_configure(...) ((void)0)
#define ipu_prg_channel_configure_pending(ch) ((void)(ch), false)
#define ipu_dmfc_enable_channel(d) ((void)((d)->on = true))
#define ipu_dmfc_disable_channel(d) ((void)((d)->on = false))
#define ipu_dmfc_config_wait4eot(d, w) ((void)0)
static void ipu_dc_enable(struct ipu_soc *i) { controller = true; }
static void ipu_dc_disable(struct ipu_soc *i) { controller = false; }
#define ipu_dc_enable_channel(dc) CHECK(controller)
#define ipu_dc_disable_channel(dc) CHECK(controller)
static void ipu_di_enable(struct ipu_di *di) { CHECK(controller); screen = true; }
static void ipu_di_disable(struct ipu_di *di) { screen = false; }

/* The end-of-frame interrupt: a status bit that every frame sets, and Linux's handling of it */
#define IPU_CM_REG(offset) (offset)
#define IPU_NUM_IRQS 480
#define END_OF_FRAME 23
struct irq_desc;
struct irq_data { u32 mask; bool disabled, masked; struct irq_chip *chip; struct irq_chip_generic *generic; };
struct irq_chip {
	void (*irq_ack)(struct irq_data *d), (*irq_mask)(struct irq_data *d), (*irq_mask_ack)(struct irq_data *d);
	void (*irq_unmask)(struct irq_data *d), (*irq_enable)(struct irq_data *d), (*irq_disable)(struct irq_data *d);
};
struct irq_chip_type { struct irq_chip chip; struct { unsigned long mask, ack; } regs; u32 *mask_cache; };
struct irq_chip_generic {
	spinlock_t lock;
	void *reg_base;
	unsigned long unused;
	u32 mask_cache;
	struct irq_chip_type chip_types[1];
};
struct irq_desc {
	spinlock_t lock;
	struct irq_data irq_data;
	unsigned int istate, depth, flags;
	unsigned long threads_oneshot;
	bool action, resend;
};
enum { IRQS_REPLAY = 1, IRQS_WAITING = 2, IRQS_PENDING = 4 };
enum { IRQ_LEVEL = 1 << 8, IRQ_DISABLE_UNLAZY = 1 << 19 };
#define OTHERS BIT(27)	/* another event of the same register, which nobody has switched on */
static u32 cm_registers[0x400];
static struct irq_domain domain;
static struct irq_chip_generic chips[IPU_NUM_IRQS / 32];
static struct irq_desc end_of_frame;

static void handle_irq_event(struct irq_desc *desc);
static int irq_sw_resend(struct irq_desc *desc) { desc->resend = true; return 0; }
#define irq_data_get_irq_chip_data(d) ((d)->generic)
#define irq_data_get_chip_type(d) container_of((d)->chip, struct irq_chip_type, chip)
#define irq_gc_lock(gc) spin_lock(&(gc)->lock)
#define irq_gc_unlock(gc) spin_unlock(&(gc)->lock)
#define irq_reg_writel(gc, value, reg) ipu_cm_write(&ipu, value, reg)
#define irqd_irq_disabled(d) ((d)->disabled)
#define irqd_irq_masked(d) ((d)->masked)
#define irq_state_set_disabled(desc) ((void)((desc)->irq_data.disabled = true))
#define irq_state_clr_disabled(desc) ((void)((desc)->irq_data.disabled = false))
#define irq_state_set_masked(desc) ((void)((desc)->irq_data.masked = true))
#define irq_state_clr_masked(desc) ((void)((desc)->irq_data.masked = false))
#define irq_settings_disable_unlazy(desc) (!!((desc)->flags & IRQ_DISABLE_UNLAZY))
#define irq_settings_is_level(desc) (!!((desc)->flags & IRQ_LEVEL))
#define irq_may_run(desc) ((void)(desc), true)
#define kstat_incr_irqs_this_cpu(desc) ((void)(desc))
#define try_retrigger(desc) ((void)(desc), 0)
#define irq_domain_add_linear(node, size, ops, data) ((void)(node), &domain)
#define irq_alloc_domain_generic_chips(d, per_chip, types, name, handler, clear, set, gc_flags) \
	((void)(handler), end_of_frame.flags = (set), 0)
#define irq_domain_remove(d) ((void)(d))
#define irq_get_domain_generic_chip(d, irq) ((void)(d), &chips[(irq) / 32])
#define irq_set_chained_handler_and_data(...) ((void)0)
static unsigned int irqs;
static int source;		/* the only interrupt that is switched on */
#define generic_handle_domain_irq(d, irq) do { \
	unsigned int before = irqs; \
	CHECK((irq) == source); \
	if (source != END_OF_FRAME) { \
		irqs++; \
		break; \
	} \
	handle_level_irq(&end_of_frame); \
	if (irqs == before) \
		FAIL("an interrupt that nobody waits for"); \
} while (0)
#define irq_set_status_flags(irq, some) ((void)(irq), (void)(end_of_frame.flags |= (some)))
#define for_each_set_bit(bit, bits, size) for (bit = 0; bit < (size); bit++) if (*(bits) & BIT(bit))
#include "irq.h"

static u32 ipu_cm_read(struct ipu_soc *ipu, unsigned int reg)
{
	/* A register is slow, and each interrupt pays for it */
	CHECK(reg == IPU_INT_STAT(source / 32) || reg < IPU_INT_STAT(0) || reg > IPU_INT_STAT(14));
	CHECK(reg < IPU_INT_CTRL(0) || reg > IPU_INT_CTRL(14));
	return cm_registers[reg / 4];
}
static void ipu_cm_write(struct ipu_soc *ipu, u32 value, unsigned int reg)
{
	if (reg >= IPU_INT_STAT(0) && reg < IPU_INT_STAT(IPU_NUM_IRQS / 32))
		cm_registers[reg / 4] &= ~value;
	else
		cm_registers[reg / 4] = value;
}
#include "chip.h"

/* Whatever waits, as soon as the processor takes interrupts */
static bool elsewhere;		/* another processor takes the interrupt, whatever this one has locked */
static bool held_off;		/* by the other processor */
static void (*switched_on)(void);	/* on another processor, before DRM knows that it is on */
static const int groups[] = { 0, 1, 2, 3, 10, 11, 12, 13, 14 };	/* see ipu_irq_handler() */
static void interrupts(void)
{
	static bool busy;

	if (busy || held_off || (locks && !elsewhere))
		return;
	busy = true;
	while (cm_registers[IPU_INT_STAT(0) / 4] & cm_registers[IPU_INT_CTRL(0) / 4] || end_of_frame.resend) {
		if (cm_registers[IPU_INT_STAT(0) / 4] & cm_registers[IPU_INT_CTRL(0) / 4]) {
			ipu_irq_handle(&ipu, groups, ARRAY_SIZE(groups));
		} else {
			end_of_frame.resend = false;
			handle_level_irq(&end_of_frame);
		}
	}
	busy = false;
}

/* What __enable_irq() and __disable_irq() come to for this interrupt */
static void enable_irq(int irq)
{
	raw_spin_lock(&end_of_frame.lock);
	CHECK(end_of_frame.depth);
	if (!--end_of_frame.depth) {
		u32 others = cm_registers[IPU_INT_STAT(0) / 4] & OTHERS;

		irq_enable(&end_of_frame);
		check_irq_resend(&end_of_frame, false);
		CHECK((cm_registers[IPU_INT_STAT(0) / 4] & OTHERS) == others);
	}
	raw_spin_unlock(&end_of_frame.lock);
	if (switched_on) {
		void (*what)(void) = switched_on;

		switched_on = NULL;
		what();
	}
}

static void irq_thread(void);
static bool synchronize_hardirq(int irq);
static void disable_irq_nosync(int irq)
{
	raw_spin_lock(&end_of_frame.lock);
	if (!end_of_frame.depth++)
		irq_disable(&end_of_frame);
	raw_spin_unlock(&end_of_frame.lock);
}

static void ipu_cpmem_zero(struct ipuv3_channel *ch)
{
	if (!ch)
		FAIL("a separate alpha on a plane without a channel for it");
	CHECK(!ch->enabled);
	*ch = (struct ipuv3_channel){ .ipu = &ipu, .num = ch->num };
}
static void ipu_ch_param_write_field(struct ipuv3_channel *ch, u32 field, u32 value)
{
	CHECK(ch->nfields < ARRAY_SIZE(ch->fields));
	ch->fields[ch->nfields].field = field;
	ch->fields[ch->nfields++].value = value;
}
static void ipu_cpmem_set_buffer(struct ipuv3_channel *ch, int n, u32 address)
{
	CHECK(!ch->enabled || n != ch->current);	/* never the picture on the panel */
	CHECK(!(address & 7));
	ch->buffer[n] = address;
	ch->fresh[n] = true;
}
static void step(void);
static int ipu_idmac_get_current_buffer(struct ipuv3_channel *ch) { return ch->current; }
static void ipu_idmac_select_buffer(struct ipuv3_channel *ch, int n)
{
	CHECK(ch->fresh[n]);
	ch->fresh[n] = false;
	ch->ready[n] = true;
	step();
}
static void ipu_idmac_enable_channel(struct ipuv3_channel *ch)
{
	ch->enabled = true;
	ch->fresh[0] = ch->fresh[1] = false;
}
static struct ipu_plane planes[2];
static bool overlay_seen;	/* in the frame that is on the panel */
static void ipu_idmac_disable_channel(struct ipuv3_channel *ch)
{
	if (screen && overlay_seen && ch == planes[1].ipu_ch)
		FAIL("the overlay is switched off before a frame without it has started");
	if (screen && !ch->idle && (ch == planes[0].ipu_ch || ch == planes[1].ipu_ch))
		FAIL("channel %d is switched off in the middle of a frame", ch->num);
	ch->enabled = ch->idle = false;
}
static int ipu_idmac_wait_busy(struct ipuv3_channel *ch, int ms)
{
	ch->idle = true;	/* until the next frame */
	return 0;
}
#define ipu_idmac_enable_watermark(ch, on) ((void)0)
#define ipu_idmac_set_double_buffer(ch, on) ((void)0)
#define ipu_idmac_lock_enable(ch, n) ((void)(n))
#define ipu_cpmem_set_resolution(ch, w, h) ((void)((ch)->width = (w), (ch)->height = (h)))
#define ipu_cpmem_set_burstsize(ch, n) ((void)(n))
#define ipu_cpmem_set_high_priority(ch) ((void)0)
#define ipu_cpmem_set_stride(ch, n) ((void)((ch)->stride = (n)))
#define ipu_cpmem_set_axi_id(ch, id) ((void)(id))
#define ipu_cpmem_set_format_passthrough(ch, bpp) ((void)((ch)->bits = (bpp)))
#define ipu_cpmem_set_separate_alpha(ch) ((ch)->separate = true)

#define DRM_PLANE_COMMIT_ACTIVE_ONLY 1
#define DRM_PLANE_COMMIT_NO_DISABLE_AFTER_MODESET 2
static void drm_atomic_helper_commit_modeset_disables(struct drm_device *dev, struct drm_atomic_state *state);
static void drm_atomic_helper_commit_planes(struct drm_device *dev, struct drm_atomic_state *state, int flags);
static void drm_atomic_helper_commit_modeset_enables(struct drm_device *dev, struct drm_atomic_state *state);
static void drm_atomic_helper_wait_for_flip_done(struct drm_device *dev, struct drm_atomic_state *state);
#define drm_atomic_helper_commit_hw_done(state) ((void)0)

static int drm_timestamp_precision = 20, drm_vblank_offdelay = 5000;
#include "layer.h"

static int set_format(struct ipuv3_channel *ch, u32 format)
{
	int ret = ipu_cpmem_set_fmt(ch, format);

	if (ret)	/* the driver doesn't look */
		FAIL("no set-up for the offered format %.4s", (char *)&format);
	return ret;
}
#define ipu_cpmem_set_fmt set_format
/* Other things can happen in these places of the driver */
static bool handle_vblank_then(struct drm_crtc *);
static int step_vblank_get(struct drm_crtc *);
#define drm_crtc_handle_vblank handle_vblank_then
#define drm_crtc_vblank_get step_vblank_get
#include "driver.h"
#undef drm_crtc_handle_vblank
#undef drm_crtc_vblank_get

static struct drm_vblank_crtc vblank;
static struct dmfc_channel fifos[2];
static struct device parent = { .data = &ipu }, dev = { .parent = &parent };
static struct drm_device drm = { .dev = &dev, .vblank = &vblank, .num_crtcs = 1, .mode_config.num_total_plane = 2 };
static const struct drm_crtc_funcs funcs = {
	.enable_vblank = ipu_enable_vblank,
	.disable_vblank = ipu_disable_vblank,
	.get_vblank_timestamp = ipu_get_vblank_timestamp,
};
static struct ipu_crtc crtc = { .dev = &dev, .base = { .dev = &drm, .primary = &planes[0].base, .funcs = &funcs },
				.plane = { &planes[0], &planes[1] } };
static struct ipuv3_channel channels[4] = { { &ipu, 23 }, { &ipu, 27 }, { &ipu, 51 }, { &ipu, 31 } };
static struct ipu_plane_state plane_states[2][2];
static struct drm_crtc_state crtc_states[2];
static struct drm_framebuffer pictures[2][2];
static unsigned int commits, next_address;

static u32 lottery;
static u32 rnd(u32 n)
{
	lottery ^= lottery << 13;
	lottery ^= lottery >> 17;
	lottery ^= lottery << 5;
	return lottery % n;
}

/* The users */
static struct drm_pending_vblank_event flip, asked;
static bool flip_done, waiting;
static bool told_late;		/* only with the frame after the next */
static u64 flushed;		/* the frames up to the flip */
static u64 asked_for;
static ktime_t last_frame;	/* its end, true to the ns */
static u64 frames;		/* what the frame counter has to say */
static bool new_mode;		/* no interrupt since the screen came on */
static ktime_t turned_on;	/* the screen */
#define FRAME 16800000		/* ns, by the panel's timing */
static int frame_ns, next_length;	/* of this mode, and of the next one */
static bool stays;		/* somebody waits, also over a mode set */
static bool unknown_length;	/* the mode has no clock */
static ktime_t drift;		/* ns that a frame really takes longer */
static ktime_t irq_delay, thread_delay;	/* ns */
static ktime_t late;		/* that the counter's time may be */
static unsigned int rest;	/* frames since the last interrupt */
static bool behind;		/* asked right after a frame that the counter had not seen */

/* Whoever asks is told how many frames there have been, and when the last one ended */
static void counted(void)
{
	ktime_t time, since = time_now - last_frame;
	u64 count = drm_vblank_count_and_time(&drm, 0, &time);
	ktime_t off = late + rest * (drift < 0 ? -drift : drift);

	/* Around the end of a frame, the old and the new number are both right */
	if (count != frames && !(count == frames - 1 && since <= off) && !(count == frames + 1 && frame_ns - since <= off))
		FAIL("after %llu frames the counter is at %llu", (unsigned long long)frames, (unsigned long long)count);
	if (new_mode)
		CHECK(time == (unknown_length ? 0 : turned_on - frame_ns / 2));
	else if (!unknown_length && count == frames && (time < last_frame - off || time > last_frame + off))
		FAIL("the last frame ended at %lld, the counter says %lld", (long long)last_frame, (long long)time);
	if (time > time_now)
		FAIL("the counter knows of a frame that is to come");
}

static void drm_send_event_timestamp_locked(struct drm_device *d, struct drm_pending_event *e, ktime_t time)
{
	assert_spin_locked(&d->event_lock);
	if (e == &flip.base) {
		CHECK(!flip_done);
		flip_done = true;
	} else {
		CHECK(e == &asked.base && waiting);
		waiting = false;
		if (screen && vblank.enabled && asked.event.vbl.sequence != asked_for + behind)
			FAIL("asked for frame %llu, told at %u", (unsigned long long)asked_for, asked.event.vbl.sequence);
	}
}

/* Ask for an event after some frames, as drm_queue_vblank_event() does */
static void ask(unsigned int later)
{
	if (waiting || !crtc.base.state->active)
		return;
	CHECK(!drm_crtc_vblank_get(&crtc.base));
	counted();
	asked = (struct drm_pending_vblank_event){ .event.base.type = DRM_EVENT_VBLANK };
	asked_for = asked.sequence = vblank.count.counter + later;
	behind = vblank.count.counter + 1 == frames;
	waiting = true;
	list_add_tail(&asked.base.link, &drm.vblank_event_list);
}

/* Read the counter, as drm_crtc_get_sequence_ioctl() does */
static void peek(void)
{
	if (!crtc.base.state->active)
		return;
	CHECK(!drm_crtc_vblank_get(&crtc.base));
	counted();
	drm_crtc_vblank_put(&crtc.base);
}

static u32 field(struct ipuv3_channel *ch, u32 which)
{
	for (unsigned int i = ch->nfields; i--;)
		if (ch->fields[i].field == which)
			return ch->fields[i].value;
	FAIL("field %#x was not set", which);
}

/* Where each colour is in a pixel: offset and length of R, G, B and A */
static const struct { u32 format; u8 bits, place[4][2]; } layouts[] = {
	{ DRM_FORMAT_ARGB1555, 16, { { 10, 5 }, { 5, 5 }, { 0, 5 }, { 15, 1 } } },
	{ DRM_FORMAT_XRGB1555, 16, { { 10, 5 }, { 5, 5 }, { 0, 5 } } },
	{ DRM_FORMAT_ABGR1555, 16, { { 0, 5 }, { 5, 5 }, { 10, 5 }, { 15, 1 } } },
	{ DRM_FORMAT_XBGR1555, 16, { { 0, 5 }, { 5, 5 }, { 10, 5 } } },
	{ DRM_FORMAT_RGBA5551, 16, { { 11, 5 }, { 6, 5 }, { 1, 5 }, { 0, 1 } } },
	{ DRM_FORMAT_BGRA5551, 16, { { 1, 5 }, { 6, 5 }, { 11, 5 }, { 0, 1 } } },
	{ DRM_FORMAT_ARGB4444, 16, { { 8, 4 }, { 4, 4 }, { 0, 4 }, { 12, 4 } } },
	{ DRM_FORMAT_ARGB8888, 32, { { 16, 8 }, { 8, 8 }, { 0, 8 }, { 24, 8 } } },
	{ DRM_FORMAT_XRGB8888, 32, { { 16, 8 }, { 8, 8 }, { 0, 8 } } },
	{ DRM_FORMAT_ABGR8888, 32, { { 0, 8 }, { 8, 8 }, { 16, 8 }, { 24, 8 } } },
	{ DRM_FORMAT_XBGR8888, 32, { { 0, 8 }, { 8, 8 }, { 16, 8 } } },
	{ DRM_FORMAT_RGBA8888, 32, { { 24, 8 }, { 16, 8 }, { 8, 8 }, { 0, 8 } } },
	{ DRM_FORMAT_RGBX8888, 32, { { 24, 8 }, { 16, 8 }, { 8, 8 } } },
	{ DRM_FORMAT_BGRA8888, 32, { { 8, 8 }, { 16, 8 }, { 24, 8 }, { 0, 8 } } },
	{ DRM_FORMAT_BGRX8888, 32, { { 8, 8 }, { 16, 8 }, { 24, 8 } } },
	{ DRM_FORMAT_RGB565, 16, { { 11, 5 }, { 5, 6 }, { 0, 5 } } },
	{ DRM_FORMAT_RGB565_A8, 16, { { 11, 5 }, { 5, 6 }, { 0, 5 } } },
	{ DRM_FORMAT_BGR565_A8, 16, { { 0, 5 }, { 5, 6 }, { 11, 5 } } },
	{ DRM_FORMAT_RGB888_A8, 24, { { 16, 8 }, { 8, 8 }, { 0, 8 } } },
	{ DRM_FORMAT_BGR888_A8, 24, { { 0, 8 }, { 8, 8 }, { 16, 8 } } },
	{ DRM_FORMAT_RGBX8888_A8, 32, { { 24, 8 }, { 16, 8 }, { 8, 8 } } },
	{ DRM_FORMAT_BGRX8888_A8, 32, { { 8, 8 }, { 16, 8 }, { 24, 8 } } },
};

static const struct { u32 format; u8 set_up; } videos[] = {
	{ DRM_FORMAT_YUV444, 0 }, { DRM_FORMAT_YVU444, 0 }, { DRM_FORMAT_YUV422, 1 }, { DRM_FORMAT_YVU422, 1 },
	{ DRM_FORMAT_YUV420, 2 }, { DRM_FORMAT_YVU420, 2 }, { DRM_FORMAT_NV16, 3 }, { DRM_FORMAT_NV12, 4 },
	{ DRM_FORMAT_YUYV, 8 }, { DRM_FORMAT_UYVY, 10 },
};

/* Where a plane's part of the picture starts in memory */
static u32 start_of(const struct drm_plane_state *state, int part)
{
	const struct drm_framebuffer *fb = state->fb;
	int across = part && fb->format->is_yuv ? fb->format->hsub : 1;
	int down = part && fb->format->is_yuv ? fb->format->vsub : 1;

	return fb->obj[part].dma_addr + (state->src.y1 >> 16) / down * fb->pitches[part] +
	       (state->src.x1 >> 16) / across * fb->format->cpp[part];
}

static void check_pixels(struct ipuv3_channel *ch, const struct drm_plane_state *state)
{
	static const u32 width[] = { IPU_FIELD_WID0, IPU_FIELD_WID1, IPU_FIELD_WID2, IPU_FIELD_WID3 };
	static const u32 offset[] = { IPU_FIELD_OFS0, IPU_FIELD_OFS1, IPU_FIELD_OFS2, IPU_FIELD_OFS3 };
	const struct drm_framebuffer *fb = state->fb;
	const struct drm_format_info *format = fb->format;
	u32 shown = ch->buffer[ch->current];

	CHECK(shown == start_of(state, 0));
	CHECK(ch->stride == fb->pitches[0]);
	CHECK(ch->width == drm_rect_width(&state->dst) && ch->height == drm_rect_height(&state->dst));
	for (unsigned int i = 0; format->is_yuv && i < ARRAY_SIZE(videos); i++) {
		bool swapped = format->format == DRM_FORMAT_YVU420 || format->format == DRM_FORMAT_YVU422 ||
			       format->format == DRM_FORMAT_YVU444;

		if (videos[i].format != format->format)
			continue;
		CHECK(field(ch, IPU_FIELD_PFS) == videos[i].set_up);
		if (format->num_planes == 1)
			return;
		CHECK(field(ch, IPU_FIELD_SLUV) == fb->pitches[1] - 1);
		CHECK(shown + field(ch, IPU_FIELD_UBO) * 8 == start_of(state, swapped ? 2 : 1));
		CHECK(shown + field(ch, IPU_FIELD_VBO) * 8 == start_of(state, format->num_planes == 2 || swapped ? 1 : 2));
		return;
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(layouts); i++) {
		if (layouts[i].format != format->format)
			continue;
		CHECK(field(ch, IPU_FIELD_PFS) == 7);
		for (int c = 0; c < 4; c++) {
			int bit = layouts[i].place[c][0], length = layouts[i].place[c][1];

			if (!length)
				continue;
			CHECK(field(ch, width[c]) == length - 1);
			CHECK(field(ch, offset[c]) == layouts[i].bits - length - bit);
		}
		return;
	}
	FAIL("no layout for the offered format %.4s", (char *)&format->format);
}

/* The nine factors that turn Y, U and V into R, G and B, in 128ths, and what is added to each colour, in halves */
static void check_matrix(enum drm_color_encoding encoding)
{
	static const double wanted[2][9] = {
		{ 1.164, 0, 1.596, 1.164, -0.391, -0.813, 1.164, 2.018, 0 },
		{ 1.164, 0, 1.793, 1.164, -0.213, -0.533, 1.164, 2.112, 0 },
	};

	for (int i = 0; i < 9; i++) {
		u32 pair = dp_registers[(i < 8 ? DP_CSC_A_0 + i / 2 * 4 : DP_CSC_0) / 4];
		int value = pair >> (i & 1 && i < 8 ? 16 : 0) & 0x3ff;
		double factor = (value & 0x200 ? value - 0x400 : value) / 128.0;

		if (factor < wanted[encoding][i] - 0.03 || factor > wanted[encoding][i] + 0.03)
			FAIL("video in %s uses %.3f for factor %d", encoding ? "BT.709" : "BT.601", factor, i);
	}
	for (int i = 0; i < 3; i++) {
		u32 half = dp_registers[(i ? DP_CSC_1 : DP_CSC_0) / 4] >> (i == 1 ? 0 : 16);
		const double *w = &wanted[encoding][i * 3];
		double sum = ((half & 0x2000) ? (int)(half & 0x3fff) - 0x4000 : (int)(half & 0x3fff)) / 2.0;
		double sum_wanted = -16 * w[0] - 128 * (w[1] + w[2]);

		if (sum < sum_wanted - 4 || sum > sum_wanted + 4 || (half >> 14 & 3) != 1)
			FAIL("video in %s adds %.1f to colour %d, scale %u", encoding ? "BT.709" : "BT.601", sum, i,
			     half >> 14 & 3);
	}
}

/* The blender takes its alpha from the picture in front, or a fixed one */
static const char *check_blend(const struct drm_format_info *front, bool below)
{
	u32 conf = dp_registers[DP_COM_CONF / 4], alpha = dp_registers[DP_GRAPH_WIND_CTRL / 4] >> 24;
	bool overlay_leads = conf & DP_COM_CONF_GWSEL, fixed = conf & DP_COM_CONF_GWAM;

	if (front->has_alpha)
		return fixed || overlay_leads == below ? "the picture in front is opaque" : NULL;
	return !fixed || alpha != (overlay_leads == below ? 0 : 255) ? "the picture in front lets the other through" : NULL;
}

/*
 * The blender's registers go to the panel at the start of the next frame, and
 * that can be within a commit. It then has to show the old or the new order.
 */
static struct { const struct drm_format_info *front; bool below; } order[2];
static bool in_commit;
static void check_within_commit(void)
{
	const char *fault = NULL;

	if (!in_commit || !screen || !dp_asked || !(dp_registers[DP_COM_CONF / 4] & DP_COM_CONF_FG_EN))
		return;
	for (int k = 0; k < 2; k++) {
		if (!order[k].front)
			continue;
		fault = check_blend(order[k].front, order[k].below);
		if (!fault)
			return;
	}
	FAIL("if a frame starts within the commit, %s", fault ?: "an overlay comes from nowhere");
}
static void ipu_srm_dp_update(struct ipu_soc *i, bool sync)
{
	CHECK(sync || !in_commit || !screen);
	dp_open = false;
	dp_asked = true;
	check_within_commit();
}

/* What the panel gets from now on, against what the last commit asked for */
static void look(void)
{
	u32 conf = dp_registers[DP_COM_CONF / 4], place = conf & DP_COM_CONF_CSC_DEF_MASK;
	const struct drm_plane_state *base = planes[0].base.state, *overlay = planes[1].base.state;
	bool video[2] = { base->fb && base->fb->format->is_yuv, overlay->fb && overlay->fb->format->is_yuv };
	const char *fault;

	for (int i = 0; i < 2; i++) {
		const struct drm_plane_state *state = planes[i].base.state;
		struct ipuv3_channel *ch = &channels[i], *alpha = &channels[i + 2];
		const struct drm_framebuffer *fb = state->fb;

		/* a plane that goes away leaves the panel first and stops reading a frame later */
		CHECK(ch->enabled == (fb || planes[i].disabling));
		CHECK(ch->enabled == fifos[i].on);
		CHECK(alpha->enabled == (ch->enabled && ch->separate));
		if (!fb)
			continue;
		check_pixels(ch, state);
		CHECK(ch->separate == (fb->format->num_planes == 2 && !fb->format->is_yuv));
		if (ch->separate) {
			CHECK(alpha->stride == fb->pitches[1] && alpha->bits == 8);
			CHECK(alpha->width == ch->width && alpha->height == ch->height);
			CHECK(field(ch, IPU_FIELD_WID3) == 7);
			if (alpha->buffer[alpha->current] != start_of(state, 1))
				FAIL("the alpha comes from %#x, not %#x", alpha->buffer[alpha->current],
				     start_of(state, 1));
		}
	}
	if (!planes[0].dp)
		return;

	CHECK(blender && !dp_open);
	CHECK(!!(conf & DP_COM_CONF_FG_EN) == !!overlay->fb);
	if (overlay->fb)
		CHECK(dp_registers[DP_FG_POS / 4] == (overlay->dst.x1 << 16 | overlay->dst.y1));
	/* There is one converter. Two videos share it, with the encoding of the primary plane. */
	CHECK(place == (video[0] && video[1] ? DP_COM_CONF_CSC_DEF_BOTH : video[0] ? DP_COM_CONF_CSC_DEF_BG :
			video[1] ? DP_COM_CONF_CSC_DEF_FG : 0));
	if (place)
		check_matrix(video[0] ? base->color_encoding : overlay->color_encoding);
	/* Without an overlay nothing is blended */
	fault = !overlay->fb ? NULL :
		check_blend(base->normalized_zpos ? base->fb->format : overlay->fb->format, base->normalized_zpos);
	if (fault)
		FAIL("%s", fault);
}

static bool starved;	/* the thread gets no processor time */
static bool run_thread;	/* once more */
static bool begun;
static void (*before_told)(void);	/* so early in the interrupt, on another processor */
static bool synchronize_hardirq(int irq)
{
	if (begun) {
		begun = false;
		CHECK(ipu_irq_time(0, &crtc) == IRQ_WAKE_THREAD);
	}
	return true;
}

static void handle_irq_event(struct irq_desc *desc)
{
	void (*what)(void) = before_told;

	desc->istate &= ~IRQS_PENDING;
	raw_spin_unlock(&desc->lock);
	begun = true;
	before_told = NULL;
	if (what)
		what();
	synchronize_hardirq(0);
	irqs++;
	raw_spin_lock(&desc->lock);
	desc->threads_oneshot = 1;
	run_thread = true;
}

/* The second half of the interrupt, and what irq_finalize_oneshot() does after it */
static void irq_thread(void)
{
	while (run_thread) {
		run_thread = false;
		CHECK(ipu_irq_handler(0, &crtc) == IRQ_HANDLED);
		raw_spin_lock(&end_of_frame.lock);
		if (!run_thread) {
			end_of_frame.threads_oneshot = 0;
			if (!irqd_irq_disabled(&end_of_frame.irq_data) && irqd_irq_masked(&end_of_frame.irq_data))
				unmask_irq(&end_of_frame);
		}
		raw_spin_unlock(&end_of_frame.lock);
	}
}

static void turn(void)
{
	for (int i = 0; i < 4; i++) {
		struct ipuv3_channel *ch = &channels[i];

		if (ch->enabled && ch->ready[!ch->current]) {
			ch->current = !ch->current;
			ch->ready[ch->current] = false;
		}
		ch->idle = false;
	}
}

/* The end of a frame while a commit or the thread is at work */
static void frame_ends_now(void)
{
	last_frame += frame_ns;
	time_now = last_frame;
	cm_registers[IPU_INT_STAT(0) / 4] |= BIT(END_OF_FRAME) | OTHERS;
	frames++;
	turn();
	elsewhere = true;
	interrupts();
	elsewhere = false;
}

static int end_in;		/* so many steps */
static void step(void)
{
	if (end_in && !--end_in) {
		frame_ends_now();
		if (!locks)	/* the thread has to wait for them */
			irq_thread();
	}
}

static int step_vblank_get(struct drm_crtc *c)
{
	int ret;

	step();
	ret = drm_crtc_vblank_get(c);
	step();
	return ret;
}

static void (*meanwhile)(void);	/* on another processor */
static bool handle_vblank_then(struct drm_crtc *c)
{
	bool ret = drm_crtc_handle_vblank(c);
	void (*what)(void) = meanwhile;

	meanwhile = NULL;
	if (what)
		what();
	return ret;
}

/* One frame: the end of the old picture, then the start of the next */
static void frame(void)
{
	bool waits = screen && vblank.refcount.counter;
	unsigned int before = irqs;
	u64 count = vblank.count.counter;

	last_frame += frame_ns + drift;
	rest++;
	CHECK(time_now < last_frame);
	time_now = last_frame + irq_delay;
	if (screen) {
		cm_registers[IPU_INT_STAT(0) / 4] |= BIT(END_OF_FRAME) | OTHERS;
		frames++;
	}
	interrupts();
	if (!starved) {
		time_now += thread_delay;
		irq_thread();
		if (waits && new_mode && vblank.count.counter != count) {	/* it may take more than a frame to come on */
			CHECK(vblank.count.counter >= frames && vblank.count.counter <= frames + 3);
			frames = vblank.count.counter;
			new_mode = false;
		}
		if (vblank.count.counter != count) {	/* or the counter knew of this frame, and keeps its time */
			late = irq_delay;
			rest = 0;
		}
		if (irqs - before != waits)
			FAIL("%u interrupts for a frame that %s waits for", irqs - before, waits ? "someone" : "nobody");
		if (waits && vblank.count.counter != frames)
			FAIL("the counter is at %llu after %llu frames", (unsigned long long)vblank.count.counter,
			     (unsigned long long)frames);
	}
	if (screen) {
		turn();
		dp_asked = false;
		overlay_seen = planes[1].base.state->fb;
		look();
	}
	CHECK(!vblank.disable_timer.armed);
}

static void drm_atomic_helper_commit_modeset_disables(struct drm_device *d, struct drm_atomic_state *state)
{
	if (!drm_atomic_crtc_needs_modeset(state->new_crtc_state))
		return;
	if (state->old_crtc_state->active) {
		ipu_crtc_atomic_disable(&crtc.base, state);
		if (vblank.count.counter > frames + 1 || vblank.count.counter + 1 < frames)
			FAIL("after %llu frames the screen goes off with the counter at %llu", (unsigned long long)frames,
			     (unsigned long long)vblank.count.counter);
		frames = vblank.count.counter;
	}
	frame_ns = next_length;		/* drm_atomic_helper_calc_timestamping_constants() */
	vblank.framedur_ns = unknown_length ? 0 : frame_ns;
	while (time_now >= last_frame + frame_ns)
		last_frame += frame_ns;
}

static void drm_atomic_helper_commit_planes(struct drm_device *d, struct drm_atomic_state *state, int flags)
{
	bool modeset = drm_atomic_crtc_needs_modeset(state->new_crtc_state);

	CHECK(flags == (DRM_PLANE_COMMIT_ACTIVE_ONLY | DRM_PLANE_COMMIT_NO_DISABLE_AFTER_MODESET));
	if (!state->new_crtc_state->active)
		return;
	if (modeset) {	/* counts as a frame */
		frames++;
		new_mode = true;
		turned_on = time_now;
	}
	ipu_crtc_atomic_begin(&crtc.base, state);
	for (int i = 0; i < 2; i++) {
		struct drm_plane *plane = state->planes[i].ptr;

		if (!plane)
			continue;
		if (state->planes[i].new_state->crtc)
			ipu_plane_atomic_update(plane, state);
		else if (state->planes[i].old_state->crtc && !modeset)
			ipu_plane_atomic_disable(plane, state);
	}
	flushed = frames;
	ipu_crtc_atomic_flush(&crtc.base, state);
	step();
	held_off = false;
	interrupts();
}

static void drm_atomic_helper_commit_modeset_enables(struct drm_device *d, struct drm_atomic_state *state)
{
	if (state->new_crtc_state->active && drm_atomic_crtc_needs_modeset(state->new_crtc_state))
		ipu_crtc_atomic_enable(&crtc.base, state);
	if (starved) {
		starved = false;
		irq_thread();
	}
}

static void drm_atomic_helper_wait_for_flip_done(struct drm_device *d, struct drm_atomic_state *state)
{
	irq_thread();
	/* What an app reads between its flip and the next frame */
	if (state->new_crtc_state->active)
		counted();
	if (state->new_crtc_state->active && flip_done && channels[0].ready[!channels[0].current])
		FAIL("the app hears of its picture before it is on the panel");
	if (state->new_crtc_state->active && flip_done && frames == flushed)
		FAIL("the app hears of its picture without a new frame");
	told_late = !flip_done;
	if (!flip_done)
		frame();
	CHECK(flip_done);
}

static struct drm_framebuffer *picture(int plane, u32 format)
{
	struct drm_framebuffer *fb = &pictures[plane][commits & 1];

	*fb = (struct drm_framebuffer){ .format = __drm_format_info(format),
					.width = plane ? 352 : 832, .height = plane ? 242 : 482 };
	CHECK(fb->format);
	if (next_address > 0x7000000)
		next_address = 0;
	for (int i = 0; i < fb->format->num_planes; i++) {
		fb->pitches[i] = ALIGN(fb->width / (i ? fb->format->hsub : 1) * fb->format->cpp[i], 8);
		fb->obj[i].dma_addr = 0x10000000 + next_address;
		next_address += fb->pitches[i] * fb->height;
	}
	return fb;
}

enum { SAME = 0, OFF = 1 };	/* or a format */
static enum drm_color_encoding encoding[2];
static bool mode_change, connector_change;
static bool under;	/* the next commit puts the overlay under the primary plane */
static int from_x, from_y, to_x, to_y;	/* the part of the next picture, and the overlay's place */

/* One commit, as drm_atomic_commit() with the driver's own checks and tail */
static void commit(bool active, u32 primary, u32 overlay)
{
	struct drm_atomic_state state = { .dev = &drm };
	struct drm_crtc_state *old = crtc.base.state, *new = &crtc_states[++commits & 1];
	u32 wanted[2] = { primary, overlay };
	bool all = false, both;

	*new = (struct drm_crtc_state){ .crtc = &crtc.base, .enable = true, .active = active };
	new->mode_changed = mode_change || !old->enable;
	new->connectors_changed = connector_change;
	new->active_changed = old->active != active;
	state.old_crtc_state = old;
	state.new_crtc_state = new;
	for (int i = 0; i < 2; i++) {
		struct drm_plane_state *from = planes[i].base.state, *to = &plane_states[i][commits & 1].base;

		*to = *from;
		if (wanted[i] == OFF) {
			to->crtc = NULL;
			to->fb = NULL;
		} else if (wanted[i] != SAME || from->fb) {
			to->crtc = &crtc.base;
			if (wanted[i] == SAME) {	/* keep the picture: its memory is reused by the next commit */
				pictures[i][commits & 1] = *from->fb;
				to->fb = &pictures[i][commits & 1];
			} else {
				int width = i ? 320 : 800, height = i ? 240 : 480, x = i ? to_x : 0, y = i ? to_y : 0;

				to->fb = picture(i, wanted[i]);
				to->dst = (struct drm_rect){ x, y, x + width, y + height };
				to->src = (struct drm_rect){ from_x << 16, from_y << 16, (from_x + width) << 16,
							     (from_y + height) << 16 };
			}
			to->color_encoding = encoding[i];
		}
		if (to->fb)
			new->plane_mask |= BIT(i);
		state.planes[i].old_state = from;
		state.planes[i].new_state = to;
	}
	both = new->plane_mask != old->plane_mask;	/* see drm_atomic_normalize_zpos() */
	for (int i = 0; i < 2; i++) {
		struct drm_plane_state *to = state.planes[i].new_state;

		to->normalized_zpos = new->plane_mask == 3 ? i ^ under : 0;
		both |= to->normalized_zpos != state.planes[i].old_state->normalized_zpos;
	}
	for (int i = 0; i < 2; i++) {
		CHECK(!ipu_plane_atomic_check(&planes[i].base, &state));
		all |= drm_atomic_crtc_needs_modeset(new);
	}
	CHECK(!ipu_crtc_atomic_check(&crtc.base, &state));
	for (int i = 0; i < 2; i++) {
		/* the driver adds every plane that was shown: see ipu_planes_assign_pre() */
		if (all || both || wanted[i] != SAME || old->plane_mask & BIT(i))
			state.planes[i].ptr = &planes[i].base;
		planes[i].base.state = state.planes[i].new_state;
	}
	flip = (struct drm_pending_vblank_event){ .event.base.type = DRM_EVENT_FLIP_COMPLETE };
	flip_done = !active && !old->active;
	new->event = flip_done ? NULL : &flip;
	crtc.base.state = new;
	for (int k = 0; k < 2; k++) {
		struct drm_plane_state *base = k ? state.planes[0].new_state : state.planes[0].old_state;
		struct drm_plane_state *over = k ? state.planes[1].new_state : state.planes[1].old_state;

		order[k].below = base->normalized_zpos;
		order[k].front = !over->fb ? NULL : order[k].below ? base->fb->format : over->fb->format;
	}
	in_commit = !all;
	imx_drm_atomic_commit_tail(&state);
	in_commit = false;
	mode_change = connector_change = false;
	CHECK(!new->event && !crtc.event);
	CHECK(vblank.refcount.counter == waiting + stays + vblank.inmodeset);
	CHECK(vblank.enabled == (active && (waiting || stays)));
	if (active)
		CHECK(flip.event.vbl.sequence == frames && vblank.count.counter == frames);
}

static void start(void)
{
	memset(dp_registers, 0, sizeof(dp_registers));
	memset(plane_states, 0, sizeof(plane_states));
	memset(crtc_states, 0, sizeof(crtc_states));
	vblank = (struct drm_vblank_crtc){ .dev = &drm };
	INIT_LIST_HEAD(&vblank.pending_work);
	INIT_LIST_HEAD(&drm.vblank_event_list);
	time_now = last_frame = 5000000000;
	vblank.framedur_ns = frame_ns = next_length = FRAME;
	stays = unknown_length = false;
	drift = irq_delay = thread_delay = late = 0;
	frames = 0;
	new_mode = true;
	starved = run_thread = false;
	rest = 0;
	commits = next_address = from_x = from_y = 0;
	to_x = 40;
	to_y = 60;
	controller = screen = waiting = mode_change = connector_change = under = dp_open = dp_asked = overlay_seen = false;
	encoding[0] = encoding[1] = DRM_COLOR_YCBCR_BT601;
	ipu.dev = &dev;
	CHECK(!ipu_dp_init(&ipu, &dev, 0));
	memset(cm_registers, 0, sizeof(cm_registers));
	memset(chips, 0, sizeof(chips));
	end_of_frame = (struct irq_desc){ .action = true, .depth = 1 };	/* requested, but not switched on */
	CHECK(!ipu_irq_init(&ipu));
	{
		struct ipu_crtc *ipu_crtc = &crtc;
#include "request.h"
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(chips); i++)
		chips[i].chip_types[0].mask_cache = &chips[i].mask_cache;
	source = END_OF_FRAME;
	end_of_frame.irq_data = (struct irq_data){ .mask = BIT(END_OF_FRAME), .disabled = true, .masked = true,
						   .chip = &chips[0].chip_types[0].chip, .generic = &chips[0] };
	for (int i = 0; i < 2; i++) {
		planes[i] = (struct ipu_plane){ .ipu = &ipu, .ipu_ch = &channels[i], .alpha_ch = &channels[i + 2],
						.dp_flow = i, .dp = ipu_dp_get(&ipu, i), .dmfc = &fifos[i] };
		fifos[i].on = false;
		planes[i].base.base.id = i;
		planes[i].base.dev = &drm;
		planes[i].base.type = i ? DRM_PLANE_TYPE_OVERLAY : DRM_PLANE_TYPE_PRIMARY;
		planes[i].base.state = &plane_states[i][0].base;
	}
	for (int i = 0; i < 4; i++)
		channels[i] = (struct ipuv3_channel){ .ipu = &ipu, .num = channels[i].num };
	the_crtc = &crtc.base;
	crtc.event = NULL;
	crtc.frame_time.counter = 0;
	crtc.ended.counter = 0x7ffffffa;	/* it may wrap at any time */
	crtc.base.state = &crtc_states[0];
	drm_crtc_vblank_reset(&crtc.base);
}

/* Each interrupt that the driver can pass on, while events of all others come too */
static void sources(void)
{
	for (unsigned int i = 0; i < ARRAY_SIZE(groups); i++) {
		struct irq_chip_generic *gc = &chips[groups[i]];

		for (int bit = 0; bit < 32; bit++) {
			struct irq_data data = { .mask = BIT(bit), .chip = &gc->chip_types[0].chip, .generic = gc };
			unsigned int before = irqs;

			source = groups[i] * 32 + bit;
			if (source == END_OF_FRAME)	/* all other cases */
				continue;
			data.chip->irq_enable(&data);
			memset(&cm_registers[IPU_INT_STAT(0) / 4], 0xff, 15 * 4);
			ipu_irq_handle(&ipu, groups, ARRAY_SIZE(groups));
			CHECK(irqs == before + 1);
			data.chip->irq_mask(&data);
			ipu_irq_handle(&ipu, groups, ARRAY_SIZE(groups));
			CHECK(irqs == before + 1);
		}
	}
}

static void flips(void)
{
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 300; i++) {
		unsigned int before = irqs;

		commit(true, DRM_FORMAT_RGB565, SAME);
		if (i % 7 == 0)
			frame();
		CHECK(irqs == before + 1);
	}
}

static void asks(void)
{
	commit(true, DRM_FORMAT_XRGB8888, OFF);
	for (int i = 0; i < 100; i++) {
		ask(1 + i % 4);
		for (int k = 0; k < 4; k++)
			if (i & 1)
				commit(true, DRM_FORMAT_XRGB8888, SAME);
			else
				frame();
		CHECK(!waiting);
	}
}

/* Off and on, a new mode, a new connector and a new format */
static void restarts(void)
{
	commit(true, DRM_FORMAT_XRGB8888, DRM_FORMAT_RGB565);
	for (int i = 0; i < 40; i++) {
		commit(true, DRM_FORMAT_XRGB8888, SAME);
		if (i % 4 == 0)
			commit(false, SAME, SAME);
		if (i % 4 == 1)
			mode_change = true;
		if (i % 4 == 2)
			connector_change = true;
		if (i % 4 == 3)
			commit(true, DRM_FORMAT_RGB565, SAME);
		commit(true, SAME, DRM_FORMAT_RGB565);
	}
}

/* Rests, short and long, and the next flip at any moment of a frame */
static void rests(void)
{
	static const int lengths[] = { 0, 1, 2, 5, 60, 700 };
	static const ktime_t moments[] = { 0, 1000, 5000000, 16000000 };

	for (int i = 0; i < 6 * 4 * 4 * 3; i++) {
		drift = i / 96 == 1 ? 50 : i / 96 == 2 ? -50 : 0;
		irq_delay = i / 96 * 20000;
		commit(true, DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888);
		for (int k = 0; k < lengths[i % 6]; k++)
			frame();
		time_now += moments[i / 4 % 4];
		if (i % 5 == 0)
			peek();
		if (i % 10 == 0) {
			frame();
			time_now += moments[i / 4 % 4];
		}
		if (i % 4 == 0)
			commit(true, DRM_FORMAT_XRGB8888, SAME);
		if (i % 4 == 1)
			commit(true, SAME, OFF);
		if (i % 4 == 2)
			ask(1);
		if (i % 4 == 3)
			commit(false, SAME, SAME);
	}
}

/* The interrupt's thread comes late, by less than a frame or by several */
/* Modes with other frame lengths, with and without somebody who waits all along */
static void modes(void)
{
	static const int lengths[] = { FRAME, 33333333, 8000000, 20000000 };

	for (int i = 0; i < 48; i++) {
		commit(true, DRM_FORMAT_RGB565, SAME);
		if (i / 4 & 1) {
			CHECK(!drm_crtc_vblank_get(&crtc.base));
			stays = true;
		}
		for (int k = 0; k < i % 7; k++)
			frame();
		peek();
		next_length = lengths[i % 4];
		if (i & 8) {
			mode_change = true;
		} else {
			commit(false, SAME, SAME);
			time_now += i * 1000000;
		}
		commit(true, DRM_FORMAT_RGB565, SAME);
		for (int k = 0; k < 3; k++) {
			u32 before = flip.event.vbl.sequence;

			commit(true, DRM_FORMAT_RGB565, SAME);
			CHECK(flip.event.vbl.sequence == before + 1);
			counted();
		}
		for (int k = 0; k < i % 5; k++)
			frame();
		peek();
		if (stays) {
			stays = false;
			drm_crtc_vblank_put(&crtc.base);
		}
	}
	/* Nothing is known of the time: each interrupt counts as one frame */
	unknown_length = true;
	for (int i = 0; i < 4; i++) {
		commit(false, SAME, SAME);
		for (int k = 0; k < 5; k++)
			commit(true, DRM_FORMAT_RGB565, SAME);
	}
}

static void late_threads(void)
{
	for (int i = 0; i < 200; i++) {
		irq_delay = i % 3 * 50000;
		thread_delay = i % 9 * 1000000;
		commit(true, DRM_FORMAT_RGB565, SAME);
		if (i % 5 == 0)
			frame();
	}
	/* The first frame's thread can be more than half a frame late */
	for (int i = 0; i < 14; i++) {
		commit(false, SAME, SAME);
		thread_delay = i * 1000000;
		commit(true, DRM_FORMAT_RGB565, SAME);
		counted();
		if (i & 1)
			thread_delay = 0;
		for (int k = 0; k < 3; k++) {
			u32 before = flip.event.vbl.sequence;

			commit(true, DRM_FORMAT_RGB565, SAME);
			CHECK(flip.event.vbl.sequence == before + 1);
			counted();
		}
	}
	thread_delay = 0;
	commit(false, SAME, SAME);
	commit(true, SAME, SAME);
	/* A new mode or a flip, before the thread has got to the last frame */
	for (int i = 0; i < 12; i++) {
		ask(5);
		starved = true;
		frame();
		mode_change = i % 3 == 0;
		connector_change = i % 3 == 1;
		commit(true, SAME, SAME);
	}
	commit(false, SAME, SAME);
	for (int i = 0; i < 40; i++) {
		commit(true, DRM_FORMAT_RGB565, SAME);
		ask(20);
		frame();
		starved = true;
		for (int k = 0; k <= i % 5; k++)
			frame();
		time_now += i % 8 * 2000000;
		starved = false;
		irq_thread();
		interrupts();	/* the frames that ended meanwhile, as one */
		irq_thread();
		frame();
		CHECK(waiting);
		for (int k = 0; k < 20; k++)
			frame();
		CHECK(!waiting);
	}
	/* The thread is more than a frame late, and meanwhile the last user goes and the next one comes */
	for (int i = 0; i < 10; i++) {
		while (waiting)
			frame();
		CHECK(!drm_crtc_vblank_get(&crtc.base));
		starved = true;
		frame();
		frame();
		drm_crtc_vblank_put(&crtc.base);
		CHECK(!drm_crtc_vblank_get(&crtc.base));
		starved = false;
		irq_thread();
		interrupts();
		irq_thread();
		frame();
		counted();
		drm_crtc_vblank_put(&crtc.base);
		commit(true, SAME, SAME);
	}
}

/* Two processors: one reads the clock while the other notes the end of a frame */
static void races(void)
{
	irq_delay = 5000;
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 100; i++) {
		commit(true, DRM_FORMAT_RGB565, SAME);
		for (int k = 0; k < i % 4; k++)
			frame();
		/* the counter is asked just after a frame, whose interrupt comes sooner than the last one did */
		time_now = last_frame + frame_ns + irq_delay + 900;
		frames++;
		CHECK(!drm_crtc_vblank_get(&crtc.base));
		last_frame += frame_ns;
		counted();
		time_now -= 4000 + i;
		cm_registers[IPU_INT_STAT(0) / 4] |= BIT(END_OF_FRAME);
		interrupts();
		irq_thread();
		CHECK(vblank.count.counter == frames);
		drm_crtc_vblank_put(&crtc.base);
		CHECK(vblank.count.counter == frames);
		time_now = last_frame + irq_delay;
	}
}

/* While the thread is still at work, another processor sets up a flip, and the next frame ends */
static bool frame_too;
static void flip_meanwhile(void)
{
	CHECK(flip_done && !locks);
	flip_done = false;
	flip = (struct drm_pending_vblank_event){ .event.base.type = DRM_EVENT_FLIP_COMPLETE };
	crtc.base.state->event = &flip;
	ipu_crtc_atomic_flush(&crtc.base, NULL);
	if (frame_too) {
		frame_ends_now();
		CHECK(run_thread);
		frame_too = false;
	}
}

static void twice(void)
{
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 30; i++) {
		commit(true, DRM_FORMAT_RGB565, SAME);
		frame_too = i & 1;
		ask(1);
		meanwhile = flip_meanwhile;
		frame_ends_now();
		irq_thread();
		if (flip_done != (i & 1))
			FAIL(flip_done ? "the app hears of a flip before a frame has ended" : "the app doesn't hear of its flip");
		CHECK(!flip_done || flip.event.vbl.sequence == frames);
		frame();
		CHECK(flip.event.vbl.sequence == frames - (i & 1));
		CHECK(flip_done && !crtc.event && !vblank.refcount.counter && !vblank.enabled);
	}
}

/* A frame ends at each step of a commit, with and without somebody who waits for it */
static void close_calls(void)
{
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 40; i++) {
		if (i & 1)
			ask(1 + i % 3);
		end_in = 1 + i / 2 % 4;		/* the picture is set up; the interrupt's switch-on; after it; the end */
		commit(true, DRM_FORMAT_RGB565, SAME);
		CHECK(!end_in);
		if (told_late != (i / 2 % 4 == 0 || i % 8 == 2))
			FAIL("a frame that ends at step %d is told %s", i / 2 % 4, told_late ? "late" : "at once");
		while (waiting)
			frame();
	}
}

static int set_then;

static void frame_and_look(void)
{
	held_off = true;	/* the processor that switches it on takes no interrupts yet */
	frame_ends_now();
	set_then = ipu_frames_ended(&crtc);
	held_off = false;
}

static void last_one_goes(void)
{
	drm_crtc_vblank_put(&crtc.base);
	flip_meanwhile();
}

/* Somebody waits, a frame has ended, and the interrupt has not told of it when a flip is set up */
static void untold(void)
{
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 50; i++) {
		ask(2);
		if (i % 5 == 0) {		/* another processor has the interrupt off */
			held_off = true;
			frame_ends_now();
			commit(true, DRM_FORMAT_RGB565, SAME);
			CHECK(told_late);
		} else if (i % 5 == 1) {	/* it has just begun with it */
			commit(true, DRM_FORMAT_RGB565, SAME);
			ask(1);
			before_told = flip_meanwhile;
			frame_ends_now();
			irq_thread();
			CHECK(!flip_done);
			frame();
			CHECK(flip_done);
		} else if (i % 5 == 2) {	/* the thread took so long that the interrupt is still off */
			frame_ends_now();
			frame_ends_now();
			commit(true, DRM_FORMAT_RGB565, SAME);
			CHECK(told_late);
		} else if (i % 5 == 3) {	/* and at that moment nobody else waits any more */
			while (waiting)
				frame();
			commit(true, DRM_FORMAT_RGB565, SAME);
			CHECK(!drm_crtc_vblank_get(&crtc.base));
			before_told = last_one_goes;
			frame_ends_now();
			irq_thread();
			CHECK(!flip_done);
			frame();
			CHECK(flip_done);
		} else {			/* nobody waits: the frames before are nothing */
			while (waiting)
				frame();
			CHECK(!drm_crtc_vblank_get(&crtc.base));
			drm_crtc_vblank_put(&crtc.base);
			frame();
			commit(true, DRM_FORMAT_RGB565, SAME);
		}
		while (waiting)
			frame();
	}
	/* Somebody switches it on, and a frame ends before DRM knows: a flip that is set up then must wait for the next */
	for (int i = 0; i < 10; i++) {
		while (waiting)
			frame();
		commit(true, DRM_FORMAT_RGB565, SAME);
		CHECK(!vblank.enabled);
		switched_on = frame_and_look;
		CHECK(!drm_crtc_vblank_get(&crtc.base) && !switched_on);
		if (crtc.ended.counter - set_then > 0)
			FAIL("a flip counts from before a frame that has ended");
		irq_thread();
		drm_crtc_vblank_put(&crtc.base);
		frame();
	}
}

static void alphas(void)
{
	static const u32 formats[] = { DRM_FORMAT_RGB565_A8, DRM_FORMAT_BGRX8888_A8, DRM_FORMAT_RGB888_A8 };

	for (int i = 0; i < 3; i++) {
		commit(true, DRM_FORMAT_RGB565, formats[i]);
		for (int k = 0; k < 10; k++)
			commit(true, k & 1 ? DRM_FORMAT_RGB565 : SAME, formats[i]);
		commit(true, SAME, OFF);
	}
	commit(true, DRM_FORMAT_RGB565_A8, OFF);
	commit(true, DRM_FORMAT_RGB565_A8, SAME);
}

/* Either picture in front, with and without alpha, while one of them stays as it is */
static void blends(void)
{
	static const u32 formats[] = { DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB1555,
				       DRM_FORMAT_XRGB1555, DRM_FORMAT_RGB565_A8, DRM_FORMAT_RGB565 };

	for (int i = 0; i < 72; i++) {
		u32 back = formats[i % 6], front = formats[i / 6 % 6];

		under = i / 36;
		commit(true, back, front);
		commit(true, back, SAME);
		commit(true, SAME, front);
		under = !under;
		commit(true, SAME, SAME);
		commit(true, back, SAME);
		commit(true, SAME, front);
		if (i % 3 == 0) {
			commit(true, SAME, OFF);
			commit(true, back, SAME);
		}
	}
}

/* Video in either plane or both, each with its own encoding */
static void colours(void)
{
	static const u32 formats[] = { DRM_FORMAT_YUYV, DRM_FORMAT_NV12, DRM_FORMAT_YVU420, DRM_FORMAT_RGB565 };

	for (int i = 0; i < 64; i++) {
		u32 back = formats[i % 4], front = formats[i / 4 % 4];

		encoding[0] = i / 16 & 1;
		encoding[1] = i / 32;
		commit(true, back, OFF);
		commit(true, SAME, front);
		commit(true, back, front);
		mode_change = true;
		commit(true, back, SAME);
		commit(false, SAME, SAME);
		commit(true, SAME, SAME);
		encoding[i & 1] = !encoding[i & 1];
		commit(true, SAME, front);
		commit(true, SAME, OFF);
		commit(true, back, SAME);
	}
}

static void every_format(void)
{
	for (int i = 0; i < ARRAY_SIZE(ipu_plane_all_formats); i++) {
		commit(true, DRM_FORMAT_RGB565, ipu_plane_all_formats[i]);
		commit(true, SAME, ipu_plane_all_formats[i]);
		commit(true, ipu_plane_all_formats[i], OFF);
	}
	/* the other CRTC's only plane has no blender and no alpha channel */
	start();
	planes[0].dp = NULL;
	planes[0].dp_flow = -EINVAL;
	planes[0].alpha_ch = NULL;
	channels[0].num = IPUV3_CHANNEL_MEM_DC_SYNC;
	for (int i = 0; i < ARRAY_SIZE(ipu_plane_rgb_formats); i++) {
		commit(true, ipu_plane_rgb_formats[i], OFF);
		commit(true, ipu_plane_rgb_formats[i], OFF);
	}
}

static void anything(void)
{
	static const u32 back[] = { DRM_FORMAT_RGB565, DRM_FORMAT_ARGB8888, DRM_FORMAT_NV12 };
	u32 front = OFF;

	drift = (int)rnd(101) - 50;
	irq_delay = rnd(200000);
	thread_delay = rnd(8000000);

	commit(true, back[rnd(3)], OFF);
	for (int i = 0; i < 60; i++) {
		bool on = crtc.base.state->active;

		if (!rnd(20))
			under = !under;
		if (!rnd(4)) {
			from_x = rnd(3) * 16;
			from_y = rnd(2) * 2;
			to_x = rnd(480);
			to_y = rnd(240);
		}
		encoding[0] ^= !rnd(10);
		time_now += rnd(last_frame + frame_ns - 100 - time_now);	/* at any moment of a frame */
		switch (rnd(9)) {
		case 0:
			front = ipu_plane_all_formats[rnd(ARRAY_SIZE(ipu_plane_all_formats))];
			encoding[1] = rnd(2);
			commit(on, SAME, front);
			break;
		case 1:
			front = OFF;
			commit(on, SAME, OFF);
			break;
		case 2:
			commit(!on, SAME, SAME);
			break;
		case 3:
			mode_change = rnd(2);
			connector_change = !mode_change;
			commit(on, SAME, SAME);
			break;
		case 4:
			if (rnd(3))
				ask(1 + rnd(5));
			else
				peek();
			break;
		case 5:
			for (int k = rnd(4) ? rnd(6) : rnd(700); k--;)
				frame();
			break;
		default:
			commit(on, rnd(3) ? planes[0].base.state->fb->format->format : back[rnd(3)], rnd(2) ? front : SAME);
		}
	}
}

int main(int argc, char **argv)
{
	static const struct { const char *name; void (*run)(void); } cases[] = {
		{ "sources", sources }, { "flips", flips }, { "ask", asks }, { "restart", restarts }, { "rest", rests }, { "mode", modes },
		{ "late", late_threads }, { "race", races },		{ "twice", twice },
		{ "close", close_calls }, { "told", untold },
		{ "alpha", alphas },		{ "blend", blends }, { "colour", colours }, { "formats", every_format },
	};
	unsigned int runs;

	CHECK(argc == 3);
	test_case = argv[1];
	runs = strtoul(argv[2], NULL, 0);
	if (!strcmp(test_case, "random")) {
		for (seed_now = 1; seed_now <= runs; seed_now++) {
			lottery = seed_now * 2654435761u;
			start();
			anything();
		}
		printf("random: ok, %u sequences\n", runs);
		return 0;
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
		if (strcmp(test_case, cases[i].name))
			continue;
		start();
		cases[i].run();
		printf("%s: ok, %u commits\n", test_case, commits);
		return 0;
	}
	FAIL("no such case");
}
