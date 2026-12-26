// SPDX-License-Identifier: GPL-2.0-only
/* Model for tests/ipu-planes.py: one screen, its two planes and their users. */
#include <errno.h>
#include <math.h>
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
typedef int32_t s32;
typedef int64_t ktime_t;
typedef u32 dma_addr_t;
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
#define BIT_ULL(n) (1ull << (n))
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
#define min(a, b) ({ __typeof__(a) a_ = (a), b_ = (b); a_ < b_ ? a_ : b_; })
#define mul_u32_u32(a, b) ((u64)(a) * (b))
#define DIV_ROUND_UP_ULL(a, b) (((a) + (b) - 1) / (b))
#define DIV_ROUND_DOWN_ULL(a, b) ((a) / (b))
#define DIV_ROUND_CLOSEST(a, b) (((a) + (b) / 2) / (b))
#define DIV_ROUND_CLOSEST_ULL(a, b) (((a) + (b) / 2) / (b))

static ktime_t time_now;	/* ns */
#define jiffies ((unsigned long)(time_now / 10000000))
#define ktime_get() (time_now)
#define ktime_to_ns(t) (t)
#define ktime_sub(a, b) ((a) - (b))
#define ktime_add_ns(t, ns) ((t) + (ns))
#define ktime_us_delta(a, b) (((a) - (b)) / 1000)
static void usleep_range(unsigned long least, unsigned long most);
struct timespec64 { int64_t tv_sec; long tv_nsec; };
static struct timespec64 ktime_to_timespec64(ktime_t t)
{
	return (struct timespec64){ t / 1000000000, t % 1000000000 };
}

static int locks;	/* interrupts are off while one is held */
static int missed;	/* so many times, the driver has to wait for the channel once more */
static bool turned;	/* a channel, since interrupts are off */
static int unlucky;	/* so many frames can show it without the rest */
static bool withheld;	/* a commit keeps the registers from the panel until it has written all */
static void interrupts(void);
static void interrupted(void);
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
/* Something may get in between just before */
#define local_irq_save(f) do { (f) = 1; CHECK(!locks); interrupted(); locks++; turned = false; } while (0)
#define local_irq_restore(f) do { CHECK((f) && locks == 1); locks--; missed += withheld; interrupts(); } while (0)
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
struct drm_display_mode { int crtc_clock, crtc_vdisplay, crtc_vtotal; u32 flags; };
struct drm_file;
struct drm_pending_event { struct drm_event *event; struct drm_file *file_priv; struct list_head link; };
struct drm_rect { int x1, y1, x2, y2; };
#define drm_rect_width(r) ((r)->x2 - (r)->x1)
#define drm_rect_height(r) ((r)->y2 - (r)->y1)
#define drm_rect_visible(r) (drm_rect_width(r) > 0 && drm_rect_height(r) > 0)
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
struct drm_property { int unused; };
struct drm_property_blob { size_t length; void *data; };
enum { DRM_COLOR_LUT_EQUAL_CHANNELS = 1, DRM_COLOR_LUT_NON_DECREASING = 2 };
struct drm_crtc_state {
	struct drm_crtc *crtc;
	bool enable, active, mode_changed, active_changed, connectors_changed, color_mgmt_changed;
	struct drm_property_blob *ctm, *gamma_lut;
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
	bool visible;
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
#define drm_atomic_crtc_state_for_each_plane_state(plane, plane_state, state) \
	for (int p_ = 0; p_ < 2; p_++) if ((state)->plane_mask & BIT(p_) && ((plane) = &planes[p_].base, (void)(plane), \
		(plane_state) = new_plane_states[p_]))
static const struct drm_plane_state *new_plane_states[2];
static bool drm_atomic_crtc_needs_modeset(const struct drm_crtc_state *s)
{
	return s->mode_changed || s->active_changed || s->connectors_changed;
}
static bool drm_atomic_plane_disabling(struct drm_plane_state *old, struct drm_plane_state *new)
{
	return old->crtc && !new->crtc;
}
#define DRM_PLANE_NO_SCALING (1 << 16)
#define trace_drm_vblank_event_delivered(...) ((void)0)
#define trace_drm_vblank_event(pipe, seq, time, precise) ((void)(precise))
#define drm_handle_vblank_works(v) ((void)(v))
#define drm_vblank_cancel_pending_works(v) ((void)(v))
#define drm_vblank_flush_worker(v) ((void)(v))
static void drm_send_event_timestamp_locked(struct drm_device *dev, struct drm_pending_event *e, ktime_t time);

/* The display controller: a channel reads a picture, the blender puts one over the other */
struct irq_domain { int unused; };
struct ipu_soc { struct ipu_dp_priv *dp_priv; struct device *dev; struct irq_domain *domain; void *cm_reg; };
struct ipu_dc; struct ipu_di; struct ipu_dp;
struct dmfc_channel { bool on; };
struct ipuv3_channel;
#include "plane.h"
struct ipuv3_channel {
	struct ipu_soc *ipu;
	int num;
	bool enabled, separate, idle, late;
	u32 buffer[2];
	int current;
	bool ready[2], fresh[2];
	unsigned int width, height, stride, bits;
	unsigned int nfields;
	struct { u32 field, value; } fields[32];
};
enum { IPUV3_CHANNEL_MEM_BG_SYNC = 23, IPUV3_CHANNEL_MEM_FG_SYNC = 27, IPUV3_CHANNEL_MEM_DC_SYNC = 28,
       IPUV3_CHANNEL_MEM_FG_SYNC_ALPHA = 31 };
enum { IPU_DP_FLOW_SYNC_BG = 0, IPU_DP_FLOW_SYNC_FG = 1 };
static struct ipu_soc ipu;
static u32 dp_registers[0x200];
static u32 dp_taken[0x200];	/* as the panel's frame has them */
static bool controller, screen, blender;
static bool dp_open;		/* written, and not yet handed over to the next frame */
static bool dp_asked;		/* the next frame takes the registers over, as they are then */
static bool dp_waiting;		/* and has not started yet */
static bool in_commit;		/* without a new mode, which is set with the panel off */
static bool turns;		/* the overlay goes to another picture, and its channel counts */
static bool commit_asked;	/* and it has asked for the take-over: too early for all that follows */
static bool fills_early;	/* an overlay is read ahead as soon as its channel starts. The manual doesn't say. */
static bool fills;		/* that has happened, but no frame has shown it */
static bool dp_repeats;		/* every frame after that takes them over too: NXP's manual leaves that open */
/* Nobody knows if it keeps what it was asked for while the screen was off (0) or not (1), or listens from the first frame on (2) */
static int dp_forgets;
static bool dp_deaf;		/* that frame has not started */
static bool dp_lost;		/* the last request came to nothing */
/*
 * So the panel has what the blender did before the screen was off (2). In the first frame after that (1) pictures and
 * places can be a frame apart, as the driver has waited in vain for the end of an overlay that nobody reads.
 */
static int dp_stale;
static bool dp_left;		/* the screen went off before the blender took the last request */
static ktime_t copies;		/* and is at it until then */
/* What comes next, or 0: */
static ktime_t starts;		/* the next frame, while the panel is between two */
static ktime_t overlay_starts;	/* the overlay in this frame, one line early */
static ktime_t overlay_ends;	/* and its last line */
static ktime_t ends;		/* this frame */
static ktime_t irq_comes, thread_comes;	/* after its end */
static bool overlay_reads;
static int line_ns, next_line;	/* of this mode, and of the next one */
static bool stays;		/* somebody waits, also over a mode set */
static bool unknown_length;	/* the mode has no clock */
#define LINE line_ns			/* ns */
static int blank;	/* lines from the end of a picture to the next frame. The controller may start before the panel does */
#define BLANK (blank * LINE)
#define FRAME (525 * LINE)		/* by the panel's timing */
static ktime_t drift;			/* that a frame really takes longer */
#define PERIOD (FRAME + drift)
static void check_within_commit(void);

static unsigned int accesses;	/* to the blender's registers, which are slow */
static u32 readl(void *address) { accesses++; return *(u32 *)address; }
static void writel(u32 value, void *address)
{
	if (commit_asked && *(u32 *)address != value)
		FAIL("a register changes after its commit has asked for the hand-over");
	*(u32 *)address = value;
	accesses++;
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
#define IPU_CONF_DP_EN 0
#define IPU_CONF_DI0_EN 1
static void ipu_module_enable(struct ipu_soc *ipu, u32 bit)
{
	if (bit == IPU_CONF_DP_EN) {
		blender = true;
		return;
	}
	CHECK(controller);
	screen = true;
	dp_deaf = dp_forgets == 2;
	if (dp_forgets && dp_asked) {
		dp_lost = true;
		dp_stale = 2;
		dp_asked = dp_waiting = false;
	}
}
#define clk_prepare_enable(clk) ((void)(clk), 0)
#define IS_ERR(pointer) ((void)(pointer), false)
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
static void ipu_di_disable(struct ipu_di *di)
{
	screen = false;
	dp_left = dp_waiting || (dp_left && dp_stale == 2);
}

/* The report of a late memory has its own test, ipu-screen-data.py */
struct delayed_work { int unused; };
#define ipu_late_start(crtc) CHECK((crtc) && screen)
#define ipu_late_stop(crtc) CHECK((crtc) && screen)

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
#define generic_handle_domain_irq(d, irq) do { \
	unsigned int before = irqs; \
	CHECK((irq) == END_OF_FRAME); \
	handle_level_irq(&end_of_frame); \
	if (irqs == before) \
		FAIL("an interrupt that nobody waits for"); \
} while (0)
#define irq_set_status_flags(irq, some) ((void)(irq), (void)(end_of_frame.flags |= (some)))
#define for_each_set_bit(bit, bits, size) for (bit = 0; bit < (size); bit++) if (*(bits) & BIT(bit))
#include "irq.h"

static void hand_over(u32 mode);
static u32 ipu_cm_read(struct ipu_soc *ipu, unsigned int reg)
{
	accesses += reg == IPU_SRM_PRI2;
	/* The blender's bit is the first; the others are of blocks that nobody asks for here */
	return reg == IPU_SRM_STAT ? 0x3f6 | (time_now < copies) : cm_registers[reg / 4];
}
static void ipu_cm_write(struct ipu_soc *ipu, u32 value, unsigned int reg)
{
	if (reg >= IPU_INT_STAT(0) && reg < IPU_INT_STAT(IPU_NUM_IRQS / 32))
		cm_registers[reg / 4] &= ~value;
	else
		cm_registers[reg / 4] = value;
	if (reg == IPU_SRM_PRI2) {
		accesses++;
		hand_over(value);
	}
}
/* As the kernel's, but here everything that the driver waits for has to come, if the chip shows it */
static bool blind;
static void passes(void);
#define read_poll_timeout(op, val, cond, sleep_us, timeout_us, sleep_before, ...) ({ \
	ktime_t last_ = time_now + (timeout_us) * 1000ll; \
	while ((val) = op(__VA_ARGS__), !(cond)) { \
		if (time_now > last_ && (blind || dp_stale)) \
			break; \
		if (time_now > last_) \
			FAIL("the driver waits in vain"); \
		usleep_range(((sleep_us) >> 2) + 1, sleep_us); \
	} \
	(cond) ? 0 : -ETIMEDOUT; })
/* A channel is busy from the start of its picture until it has read the end */
static bool ipu_idmac_channel_busy(struct ipu_soc *ipu, unsigned int channel)
{
	/* A screen without a blender is 28, and 31 and 51 are for alpha */
	if (channel != 23 && channel != 27 && channel != 28 && channel != 31 && channel != 51)
		FAIL("the driver looks at channel %u", channel);
	passes();
	return !blind && (channel == 27 || channel == 31 ? overlay_reads || fills : ends && !starts);
}
#include "chip.h"

/* Only the blender's part of the register for all that is taken over from memory */
static void hand_over(u32 mode)
{
	CHECK(!(mode & ~DP_S_SRM_MODE_MASK));
	if (!mode && dp_waiting && screen)
		FAIL("a change that waits for the next frame is held back");
	if (!mode && time_now < copies)
		FAIL("registers are held back while the frame takes them over");
	dp_asked = dp_waiting = mode == DP_S_SRM_MODE_NEXT_FRAME && !dp_deaf;
	if (mode)
		dp_lost = mode == DP_S_SRM_MODE_NEXT_FRAME && dp_deaf;
	if (dp_lost)
		dp_stale = 2;
	withheld = !mode && in_commit;
	commit_asked = dp_asked && in_commit;
	if (mode)
		dp_open = false;
	if (mode == DP_S_SRM_MODE_NOW) {
		CHECK(!screen);
		memcpy(dp_taken, dp_registers, sizeof(dp_taken));
	}
	check_within_commit();
}

/* Whatever waits, as soon as the processor takes interrupts */
static bool elsewhere;		/* another processor takes the interrupt, whatever this one has locked */
static bool held_off;		/* by the other processor */
static void (*switched_on)(void);	/* on another processor, before DRM knows that it is on */
static void interrupts(void)
{
	static const int group = 0;
	static bool busy;

	if (busy || held_off || (locks && !elsewhere))
		return;
	busy = true;
	while (cm_registers[IPU_INT_STAT(0) / 4] & cm_registers[IPU_INT_CTRL(0) / 4] || end_of_frame.resend) {
		if (cm_registers[IPU_INT_STAT(0) / 4] & cm_registers[IPU_INT_CTRL(0) / 4]) {
			ipu_irq_handle(&ipu, &group, 1);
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
static void synchronize_irq(int irq) { irq_thread(); }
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
	passes();
	CHECK(!ch->enabled || n != ch->current);	/* never the picture on the panel */
	if (ch->enabled && ch->ready[n])
		FAIL("a picture is replaced that waits: the channel could turn to it at that moment");
	CHECK(!(address & 7));
	ch->buffer[n] = address;
	ch->fresh[n] = true;
}
static void step(void);
static int ipu_idmac_get_current_buffer(struct ipuv3_channel *ch) { passes(); return ch->current; }
static bool ipu_idmac_buffer_is_ready(struct ipuv3_channel *ch, u32 n) { passes(); return ch->ready[n]; }
static bool given_late;		/* the overlay's picture, after the end of the last one */
static void ipu_idmac_select_buffer(struct ipuv3_channel *ch, int n)
{
	passes();
	CHECK(ch->fresh[n]);
	ch->fresh[n] = false;
	ch->ready[n] = true;
	if (ch->num == 27 || ch->num == 31)
		given_late |= blind || (!overlay_reads && !fills);
	step();
}
static void ipu_idmac_clear_buffer(struct ipuv3_channel *ch, u32 n)
{
	passes();
	ch->ready[n] = false;
	if (turned)	/* two channels came to their end within these microseconds */
		unlucky = 2;
}
static void ipu_idmac_enable_channel(struct ipuv3_channel *ch)
{
	ch->enabled = true;
	fills |= fills_early && screen && ch->num == IPUV3_CHANNEL_MEM_FG_SYNC;
	ch->fresh[0] = ch->fresh[1] = false;
}
static struct ipu_plane planes[2];
static bool blends_overlay(void);
static void ipu_idmac_disable_channel(struct ipuv3_channel *ch)
{
	if (screen && ch == planes[1].ipu_ch && blends_overlay())
		FAIL("the overlay is switched off, and the blender still wants it");
	if (screen && !ch->idle && (ch == planes[0].ipu_ch || ch == planes[1].ipu_ch))
		FAIL("channel %d is switched off in the middle of a frame", ch->num);
	fills &= ch->num != IPUV3_CHANNEL_MEM_FG_SYNC;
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
static void *kmalloc(size_t size, int flags);
#define __drm_atomic_helper_plane_duplicate_state(plane, copy) (*(copy) = *(plane)->state)
/* Cuts off what is beside the panel, with the kernel's own code */
static int drm_atomic_helper_check_plane_state(struct drm_plane_state *state, const struct drm_crtc_state *crtc,
					       int least, int most, bool can_position, bool can_update)
{
	static const struct drm_rect panel = { 0, 0, 800, 480 };

	state->visible = drm_rect_clip_scaled(&state->src, &state->dst, &panel);
	return can_position || !memcmp(&state->dst, &panel, sizeof(panel)) ? 0 : -EINVAL;
}
/* Other things can happen in these places of the driver */
static bool handle_vblank_then(struct drm_crtc *);
static int step_vblank_get(struct drm_crtc *);
#define drm_crtc_handle_vblank handle_vblank_then
#define drm_crtc_vblank_get step_vblank_get
#include "driver.h"
static struct ipu_di di = { .ipu = &ipu, .module = IPU_CONF_DI0_EN };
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
static struct ipu_plane_state plane_states[2][2], *next_state;
static void *kmalloc(size_t size, int flags)
{
	CHECK(size == sizeof(*next_state));
	return memset(next_state, 0xa5, size);	/* whatever was there */
}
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
/*
 * A channel turns to its next picture when it has read one to the end, or when it starts again. NXP's manual
 * leaves that open.
 */
static bool turn_at_start;
static bool flip_done, waiting;
static bool told_late;		/* only with the frame after the next */
static bool told_later;		/* and only with the one after that */
static u64 flushed;		/* the frames up to the flip */
static u64 asked_for;
static ktime_t last_frame;	/* its end, true to the ns */
static u64 frames;		/* what the frame counter has to say */
static bool new_mode;		/* no interrupt since the screen came on */
static ktime_t turned_on;	/* the screen */
static ktime_t irq_delay, thread_delay;	/* ns */
static ktime_t late;		/* that the counter's time may be */
static bool held_up;		/* and some microseconds more: interrupts were off */
static unsigned int rest;	/* frames since the last interrupt */
static bool lags;		/* and then stays one behind, until the next interrupt */
static bool behind;		/* asked right after a frame that the counter had not seen */

/* Whoever asks is told how many frames there have been, and when the last one ended */
static void counted(void)
{
	ktime_t time, since = time_now - last_frame;
	u64 count = drm_vblank_count_and_time(&drm, 0, &time);
	ktime_t off = late + held_up * 20000 + rest * (drift < 0 ? -drift : drift);

	/* Around the end of a frame, the old and the new number are both right */
	if (count < frames ? frames - count > lags + (since <= off || irq_comes || thread_comes) :
	    count > frames && (count > frames + 1 || FRAME - since > off))
		FAIL("after %llu frames the counter is at %llu", (unsigned long long)frames, (unsigned long long)count);
	lags = count < frames;
	if (new_mode)
		CHECK(time == (unknown_length ? 0 : turned_on - FRAME / 2));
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
		for (int i = 0; i < 4 && screen && !turn_at_start; i++) {
			struct ipuv3_channel *ch = &channels[i];

			if (ch->enabled && ch->ready[!ch->current] && ch->buffer[0] != ch->buffer[1])
				FAIL("the app hears of its picture while channel %d still has to show the last one", ch->num);
		}
	} else {
		CHECK(e == &asked.base && waiting);
		waiting = false;
		if (screen && vblank.enabled && asked.event.vbl.sequence != asked_for &&
		    asked.event.vbl.sequence != asked_for + behind)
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

static const u32 *seen = dp_registers;	/* or what the panel has: the registers to check */

/* The nine factors that turn Y, U and V into R, G and B, in 128ths, and what is added to each colour, in halves */
static const char *matrix_fault(enum drm_color_encoding encoding)
{
	static const double wanted[2][9] = {
		{ 1.164, 0, 1.596, 1.164, -0.391, -0.813, 1.164, 2.018, 0 },
		{ 1.164, 0, 1.793, 1.164, -0.213, -0.533, 1.164, 2.112, 0 },
	};

	for (int i = 0; i < 9; i++) {
		u32 pair = seen[(i < 8 ? DP_CSC_A_0 + i / 2 * 4 : DP_CSC_0) / 4];
		int value = pair >> (i & 1 && i < 8 ? 16 : 0) & 0x3ff;
		double factor = (value & 0x200 ? value - 0x400 : value) / 128.0;

		if (factor < wanted[encoding][i] - 0.03 || factor > wanted[encoding][i] + 0.03)
			return "the video's colours are mixed wrongly";
	}
	for (int i = 0; i < 3; i++) {
		u32 half = seen[(i ? DP_CSC_1 : DP_CSC_0) / 4] >> (i == 1 ? 0 : 16);
		const double *w = &wanted[encoding][i * 3];
		double sum = ((half & 0x2000) ? (int)(half & 0x3fff) - 0x4000 : (int)(half & 0x3fff)) / 2.0;
		double sum_wanted = -16 * w[0] - 128 * (w[1] + w[2]);

		if (sum < sum_wanted - 4 || sum > sum_wanted + 4 || (half >> 14 & 3) != 1)
			return "the video's colours are too light or too dark";
	}
	return NULL;
}

/* The matrix that a user has set, and whether it changes anything */
struct tint { bool on; struct drm_color_ctm ctm; };
static double factor_of(const struct tint *tint, int i)
{
	double size = (tint->ctm.matrix[i] & ~BIT_ULL(63)) / 4294967296.0;

	return tint->ctm.matrix[i] >> 63 ? -size : size;
}

/* Three factors to a colour with a common scale: 64ths, 128ths or 256ths; and nothing added */
static bool matrix_fits(const u32 *registers, const struct tint *tint)
{
	static const struct { u8 word, shift; } factors[9] = {
		{ 0, 0 }, { 0, 16 }, { 1, 0 }, { 1, 16 }, { 2, 0 }, { 2, 16 }, { 3, 0 }, { 3, 16 }, { 4, 0 } };
	static const struct { u8 word, shift; } sums[3] = { { 4, 16 }, { 5, 0 }, { 5, 16 } };

	for (int i = 0; i < 9; i++) {
		u32 sum = registers[sums[i / 3].word] >> sums[i / 3].shift;
		int value = registers[factors[i].word] >> factors[i].shift & 0x3ff;
		int scale = sum >> 14 & 3, one = 64 << scale;
		double off = (value >= 512 ? value - 1024 : value) - factor_of(tint, i) * one;

		if (sum & 0x3fff || scale < 1 || scale > 2 || off < -0.5 || off > 0.5)
			return false;
	}
	return !(registers[4] & 0xfc00) && !((registers[0] | registers[1] | registers[2] | registers[3]) & 0xfc00fc00);
}

/* A colour as the display unpacks it from a picture with fewer bits: the bits start again from the first */
static u32 unpacked(u32 rgb, const struct drm_format_info *format)
{
	int bits[3] = { 8, 8, 8 };	/* blue, green, red */
	u32 out = 0;

	if (format->cpp[0] == 2) {
		bits[0] = bits[2] = 5;
		bits[1] = format->format == DRM_FORMAT_RGB565 || format->format == DRM_FORMAT_BGR565 ? 6 : 5;
	}
	for (int i = 0; i < 24; i++)
		if (rgb >> (i / 8 * 8 + 7 - i % 8 % bits[i / 8]) & 1)
			out |= 1u << (i / 8 * 8 + 7 - i % 8);
	return out;
}

/* The blender takes its alpha from the picture in front, or a fixed one; one colour of it can be left out */
static const char *check_blend(const struct drm_format_info *front, bool below, u32 wanted_key)
{
	u32 conf = seen[DP_COM_CONF / 4], alpha = seen[DP_GRAPH_WIND_CTRL / 4] >> 24;
	bool overlay_leads = conf & DP_COM_CONF_GWSEL, fixed = conf & DP_COM_CONF_GWAM;

	if (front->has_alpha || front->is_yuv)
		wanted_key = 0;		/* a key has no meaning there, but may be left from another program */
	if (!(conf & DP_COM_CONF_GWCKE) != !(wanted_key >> 24))
		return wanted_key >> 24 ? "the key is off" : "a key is on that nobody asked for";
	if (wanted_key >> 24 && (seen[DP_GRAPH_WIND_CTRL / 4] & 0xffffff) != unpacked(wanted_key, front))
		return "the key is another colour";
	if (front->has_alpha)
		return fixed || overlay_leads == below ? "the picture in front is opaque" : NULL;
	return !fixed || alpha != (overlay_leads == below ? 0 : 255) ? "the picture in front lets the other through" : NULL;
}

/*
 * The blender's registers go to the panel at the start of the next frame, and
 * that can be within a commit. It then has to show the old or the new order.
 */
static struct { const struct drm_format_info *front; bool below; u32 key; const struct tint *tint; const struct curve *curve; } order[2];
static bool video_below;

static struct tint tints[2], tint;	/* of the last commits, and for the next one */
static u32 keys[2];			/* for the next commit */

/* Without video, the converter is off or has a whole matrix, for all that is on the panel */
/*
 * What the panel gets for each level: NXP's manual, 37.4.9.6. It counts from 0 to 383, or its 16 lines
 * would not do. The sentence there that makes that up to 511 is at odds with its own tables.
 */
static int bent(const u32 *registers, int level)
{
	int in = level + level / 2 + level / 128;
	int line = in < 32 ? (in > 1) + (in > 3) + (in > 7) + (in > 15) : 4 + in / 32;
	int constant = registers[line / 2] >> line % 2 * 16 & 0xffff, slope = registers[8 + line / 4] >> line % 4 * 8 & 255;

	CHECK(!(constant & ~0x1ff));
	return (constant & 0x100 && in < 32 ? constant - 512 : constant) + ((((in & 31) * slope >> 4) + 1) >> 1);
}

struct curve { bool on; struct drm_color_lut lut[256]; };
static struct curve curves[2], curve;	/* of the last commits, and for the next one */
static int wanted_level(const struct curve *curve, int level) { return (curve->lut[level].green + 128) / 257; }

/* At the start of a line and at both ends of the table */
static bool curve_fits(const struct curve *curve)
{
	static const u8 level[] = { 0, 128, 255 };

	if (!curve->on != !(seen[DP_COM_CONF / 4] & BIT(12)))
		return false;
	for (int i = 0; curve->on && i < 3; i++) {
		int off = bent(&seen[0x14 / 4], level[i]) - wanted_level(curve, level[i]);

		if (off < -1 || off > 1)
			return false;
	}
	return true;
}

static bool tint_fits(const struct tint *tint)
{
	u32 conf = seen[DP_COM_CONF / 4], place = conf & DP_COM_CONF_CSC_DEF_MASK;

	if (!tint->on)
		return !place || (place == DP_COM_CONF_CSC_DEF_FG && !(conf & DP_COM_CONF_FG_EN));
	return (place == DP_COM_CONF_CSC_DEF_BOTH || (place == DP_COM_CONF_CSC_DEF_BG && !(conf & DP_COM_CONF_FG_EN))) &&
	       matrix_fits(&seen[DP_CSC_A_0 / 4], tint);
}

static void check_within_commit(void)
{
	const char *fault = NULL;
	bool overlay = dp_registers[DP_COM_CONF / 4] & DP_COM_CONF_FG_EN;

	if (!in_commit || !screen || !dp_asked)
		return;
	if (!video_below && !(overlay && planes[1].dp->in_cs == IPUV3_COLORSPACE_YUV) &&
	    !tint_fits(order[0].tint) && !tint_fits(order[1].tint))
		FAIL("if a frame starts within the commit, its colours are neither the old nor the new ones");
	if (!curve_fits(order[0].curve) && !curve_fits(order[1].curve))
		FAIL("if a frame starts within the commit, its curve is neither the old nor the new one");
	if (!overlay)
		return;
	for (int k = 0; k < 2; k++) {
		if (!order[k].front)
			continue;
		fault = check_blend(order[k].front, order[k].below, order[k].key);
		if (!fault)
			return;
	}
	FAIL("if a frame starts within the commit, %s", fault ?: "an overlay comes from nowhere");
}

/*
 * What the last commits have set up. A commit can be too late for the next frame, or for the overlay's part
 * of it. The panel then has an older picture of that plane, with all that the blender should do for it. Both
 * planes can show pictures of different commits, if what the blender does is the same for both.
 */
static struct setup {
	struct ipu_plane_state planes[2];
	struct drm_framebuffer pictures[2];
	struct tint tint;
	struct curve curve;
} setups[4];
static unsigned int set_up;	/* the last commit that is through with the registers */
static unsigned int sure[2];	/* the last one that was in time for the plane's next picture */

/* What the blender does in this frame, against what a commit asked for */
static const char *blender_fault(const struct setup *s)
{
	u32 conf = dp_taken[DP_COM_CONF / 4], place = conf & DP_COM_CONF_CSC_DEF_MASK;
	const struct drm_plane_state *base = &s->planes[0].base, *overlay = &s->planes[1].base;
	bool video[2] = { base->fb && base->fb->format->is_yuv, overlay->fb && overlay->fb->format->is_yuv };
	bool below = base->normalized_zpos;
	const char *fault;

	if (!(conf & DP_COM_CONF_FG_EN) != !overlay->fb)
		return "the blender has an overlay too many or too few";
	if (overlay->fb && dp_taken[DP_FG_POS / 4] != (overlay->dst.x1 << 16 | overlay->dst.y1))
		return "the overlay is somewhere else";
	/* There is one converter. Two videos share it, with the encoding of the primary plane. */
	if (video[0] || video[1]) {
		if (place != (video[0] && video[1] ? DP_COM_CONF_CSC_DEF_BOTH : video[0] ? DP_COM_CONF_CSC_DEF_BG :
			      DP_COM_CONF_CSC_DEF_FG))
			return "the wrong plane is taken for video";
		fault = matrix_fault(video[0] ? base->color_encoding : overlay->color_encoding);
		if (fault)
			return fault;
	} else if (!tint_fits(&s->tint)) {
		return "the panel's colours are not the ones of the matrix";
	}
	if (!curve_fits(&s->curve))
		return "the panel's curve is not the one of the table";
	if (!overlay->fb)	/* nothing is blended */
		return conf & DP_COM_CONF_GWCKE ? "a key is on without an overlay" : NULL;
	return check_blend(below ? base->fb->format : overlay->fb->format, below, s->planes[!below].colorkey);
}

/* So few pixels are in the FIFO at once. Nobody sees them read, and the blender can be one frame ahead of them. */
static bool quick(const struct drm_plane_state *state)
{
	int width = drm_rect_width(&state->dst);

	return width * drm_rect_height(&state->dst) < 1024 + 16 * width;
}

/* A plane's picture starts on the panel */
static void look(int i)
{
	struct ipuv3_channel *ch = &channels[i], *alpha = &channels[i + 2];
	const struct drm_plane_state *state;
	const char *fault = NULL;

	CHECK(ch->enabled && set_up - sure[i] < ARRAY_SIZE(setups));
	if (unlucky)
		return;
	if (i && turn_at_start && withheld && locks && (!turns || blind))
		return;		/* given its picture just now, and too small to wait for, or nobody could see it read */
	seen = dp_taken;
	for (unsigned int commit = set_up;; commit--) {
		const struct setup *s = &setups[commit % ARRAY_SIZE(setups)];

		state = &s->planes[i].base;
		if (state->fb && ch->buffer[ch->current] == start_of(state, 0)) {
			const char *now = planes[0].dp && !dp_stale ? blender_fault(s) : NULL;
			bool whole = !ch->separate || alpha->buffer[alpha->current] == start_of(state, 1);

			if (!whole)
				now = "the alpha is one of another picture";
			if (!now || (whole && (blind || (i && quick(state)))))
				break;
			fault = fault ?: now;
		}
		if (commit == sure[i])
			FAIL("%s", fault ?: "a picture is not the one that it should be");
	}
	seen = dp_registers;
	check_pixels(ch, state);
	CHECK(ch->separate == (state->fb->format->num_planes == 2 && !state->fb->format->is_yuv));
	if (!ch->separate)
		return;
	CHECK(alpha->stride == state->fb->pitches[1] && alpha->bits == 8);
	CHECK(alpha->width == ch->width && alpha->height == ch->height);
	CHECK(field(ch, IPU_FIELD_WID3) == 7);
}

static void turn(int plane)
{
	for (int i = plane; i < 4; i += 2) {
		struct ipuv3_channel *ch = &channels[i];

		if (ch->enabled && ch->ready[!ch->current]) {
			ch->current = !ch->current;
			ch->ready[ch->current] = false;
			turned = true;
		}
	}
}

/* In this frame, or in the next one if that is about to start */
static bool blends_overlay(void)
{
	return (starts && dp_asked ? dp_registers : dp_taken)[DP_COM_CONF / 4] & DP_COM_CONF_FG_EN;
}

static int fifo;	/* pixels */
static void frame_starts(void)
{
	int y, left;

	if (dp_lost && dp_forgets == 1)
		FAIL("the blender doesn't know in the first frame what to do");
	if (dp_stale == 2 && dp_taken[DP_COM_CONF / 4] & DP_COM_CONF_FG_EN && !dp_left)
		FAIL("the blender still has an overlay from before the screen was off");
	dp_deaf = false;
	if (dp_stale == 1 || (dp_stale && dp_asked))
		dp_stale--;
	if (dp_asked) {
		memcpy(dp_taken, dp_registers, sizeof(dp_taken));
		copies = time_now + 5 * LINE;
	}
	dp_waiting = false;
	dp_asked &= dp_repeats;
	if (turn_at_start)
		turn(0);
	for (int i = 0; i < 4; i++)
		channels[i].idle = false;
	/* a plane that goes away leaves the panel first and stops reading a frame later */
	for (int i = 0; i < 2; i++) {
		CHECK(channels[i].enabled == (setups[set_up % ARRAY_SIZE(setups)].planes[i].base.fb || planes[i].disabling));
		CHECK(channels[i].enabled == fifos[i].on || (withheld && fifos[i].on));
		CHECK(channels[i + 2].enabled == (channels[i].enabled && channels[i].separate));
	}
	CHECK(!planes[0].dp || (blender && (!dp_open || withheld)));
	look(0);
	if (!planes[0].dp || !(dp_taken[DP_COM_CONF / 4] & DP_COM_CONF_FG_EN))
		return;
	y = dp_taken[DP_FG_POS / 4] & 0x7ff;
	overlay_starts = time_now + (y ? y - 1 : 0) * LINE;
	left = (int)(channels[1].width * channels[1].height) - fifo;
	overlay_ends = max(overlay_starts + 5000, time_now + y * LINE + (s64)left * LINE / channels[1].width);
}

static void overlay_begins(void)
{
	if (dp_stale == 2 && !channels[1].enabled)	/* one from before the screen was off */
		return;
	overlay_reads = true;
	if (turn_at_start && !fills)	/* else with the picture that it had when it started */
		turn(1);
	fills = false;
	look(1);
}

static void overlay_is_over(void)
{
	overlay_reads = false;
	given_late |= withheld && locks;	/* before the driver could see it read */
	sure[1] = set_up;
	if (!turn_at_start)
		turn(1);
}

static void frame_ends(void);
static void first_half(void);
static void second_half(void);
static bool postponed;		/* an interrupt, while the driver hands its changes over */
/* Time goes by, with all that happens in it */
static void pass(ktime_t ns)
{
	static const struct { ktime_t *when; void (*what)(void); } events[] = {
		{ &starts, frame_starts }, { &overlay_starts, overlay_begins },
		{ &overlay_ends, overlay_is_over }, { &ends, frame_ends },
		{ &irq_comes, first_half }, { &thread_comes, second_half } };
	ktime_t then = time_now + ns;

	for (;;) {
		int next = -1;

		for (int i = 0; i < ARRAY_SIZE(events); i++)
			if (*events[i].when && *events[i].when <= then) {
				if (i > 3 && locks && !elsewhere)
					postponed = held_up = true;
				else if (next < 0 || *events[i].when < *events[next].when)
					next = i;
			}
		if (next < 0)
			break;
		time_now = max(time_now, *events[next].when);	/* an interrupt may have had to wait */
		*events[next].when = 0;
		events[next].what();
	}
	time_now = then;
}
/* No step of the driver takes no time at all, least of all while it hands the changes over */
static void passes(void)
{
	if (withheld && locks == 1 && !elsewhere)
		pass(rnd(1000));
}

static ktime_t waited;
static unsigned int sleeps;
static void usleep_range(unsigned long least, unsigned long most)
{
	sleeps++;
	CHECK(!locks && least <= most);
	/* On a processor that rests the timer comes at the latest time. And then the thread has to run. */
	least = (rnd(2) ? most : least + rnd(most - least + 1)) * 1000 + rnd(60000);
	waited += least;
	pass(least);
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
	thread_comes = time_now + thread_delay;
	run_thread = true;
}

/* The second half of the interrupt, and what irq_finalize_oneshot() does after it */
static void irq_thread(void)
{
	while (run_thread) {
		run_thread = false;
		thread_comes = 0;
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

static void first_half(void)
{
	bool wanted = vblank.enabled && cm_registers[IPU_INT_STAT(0) / 4] & BIT(END_OF_FRAME) &&
		      !irqd_irq_masked(&end_of_frame.irq_data) && !held_off;
	unsigned int before = irqs;

	held_up = postponed;
	postponed = false;
	interrupts();
	if (irqs - before != wanted)
		FAIL("%u interrupts for a frame that %s waits for", irqs - before, wanted ? "someone" : "nobody");
}

static void second_half(void)
{
	u64 count = vblank.count.counter;

	if (starved || !run_thread)
		return;
	irq_thread();
	if (new_mode && vblank.count.counter != count) {	/* it may take more than a frame to come on */
		CHECK(vblank.count.counter >= frames && vblank.count.counter <= frames + 3);
		frames = vblank.count.counter;
		new_mode = false;
	}
	lags = false;
	if (vblank.count.counter != count) {	/* or the counter knew of this frame, and keeps its time */
		late = irq_delay;
		rest = 0;
	} else {
		late = max(late, irq_delay);
	}
	if (vblank.count.counter != frames)
		FAIL("the counter is at %llu after %llu frames", (unsigned long long)vblank.count.counter,
		     (unsigned long long)frames);
}

/* After the end of a picture, the panel is between two frames for a while. */
static void frame_ends(void)
{
	last_frame = time_now;
	rest++;
	unlucky -= unlucky && !withheld;	/* until the driver could give the other one its picture too */
	if (screen) {
		starts = time_now + BLANK;
		ends = time_now + PERIOD;
		sure[0] = set_up;
		if (!turn_at_start)
			turn(0);
		cm_registers[IPU_INT_STAT(0) / 4] |= BIT(END_OF_FRAME) | OTHERS;
		frames++;
	}
	irq_comes = time_now + irq_delay;
}

/* The end of a frame while a commit or the thread is at work */
static void frame_ends_now(void)
{
	bool before = starved;

	starved = elsewhere = true;
	pass(ends - time_now);
	starved = before;
	elsewhere = false;
}

static int end_in;		/* so many steps */
static void step(void)
{
	if (end_in && !--end_in) {
		frame_ends_now();
		if (!locks)	/* the thread has to wait for them */
			second_half();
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

/* Up to the end of the next picture, with all that it brings */
static void frame(void)
{
	pass((screen ? ends - time_now : PERIOD) + irq_delay + thread_delay);
	if (!screen)
		frame_ends();
}

static void drm_atomic_helper_commit_modeset_disables(struct drm_device *d, struct drm_atomic_state *state)
{
	if (state->old_crtc_state->active && drm_atomic_crtc_needs_modeset(state->new_crtc_state)) {
		ipu_crtc_atomic_disable(&crtc.base, state);
		if (vblank.count.counter > frames + 1 || vblank.count.counter + 1 < frames)
			FAIL("after %llu frames the screen goes off with the counter at %llu", (unsigned long long)frames,
			     (unsigned long long)vblank.count.counter);
		frames = vblank.count.counter;
	}
	if (drm_atomic_crtc_needs_modeset(state->new_crtc_state)) {
		line_ns = vblank.linedur_ns = next_line;	/* drm_atomic_helper_calc_timestamping_constants() */
		vblank.framedur_ns = unknown_length ? 0 : FRAME;
	}
	if (!screen) {
		starts = overlay_starts = overlay_ends = ends = 0;
		overlay_reads = false;
	}
}

static bool calm;	/* nothing gets in the way of a commit */
static void interrupted(void)
{
	ktime_t end = overlay_ends && !overlay_starts && rnd(2) ? overlay_ends : ends;

	if (calm)
		return;
	if (withheld && !starts && end && !rnd(4))	/* just before a channel comes to its end */
		pass(max(end - time_now - (s64)rnd(12000), 0));
	else if (!rnd(8))
		pass(rnd(3000000));
}

/*
 * A commit that holds the blender takes its time, or something gets in its way. What it has written so far must not
 * show. Its channel may come to its end meanwhile, and the driver has to wait for it once more.
 */
static bool goes_blind;	/* the channel stops, or the bit that tells what it does */
static void work(void)
{
	int channel = turns ? IPUV3_CHANNEL_MEM_FG_SYNC : IPUV3_CHANNEL_MEM_BG_SYNC;

	if (!withheld)
		return;
	blind |= goes_blind;
	pass(rnd(calm || rnd(16) ? 40000 : 5000000));
	missed = !ipu_idmac_channel_busy(NULL, channel);
}

static void drm_atomic_helper_commit_planes(struct drm_device *d, struct drm_atomic_state *state, int flags)
{
	bool modeset = drm_atomic_crtc_needs_modeset(state->new_crtc_state);
	struct setup *s;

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
		work();
		if (state->planes[i].new_state->crtc)
			ipu_plane_atomic_update(plane, state);
		else if (state->planes[i].old_state->crtc && !modeset)
			ipu_plane_atomic_disable(plane, state);
	}
	work();
	flushed = frames;
	ipu_crtc_atomic_flush(&crtc.base, state);
	CHECK(!withheld);
	set_up = commits;
	s = &setups[set_up % ARRAY_SIZE(setups)];
	s->tint = tints[commits & 1];
	s->curve = curves[commits & 1];
	for (int i = 0; i < 2; i++) {
		s->planes[i] = *to_ipu_plane_state(planes[i].base.state);
		if (s->planes[i].base.fb) {
			s->pictures[i] = *s->planes[i].base.fb;
			s->planes[i].base.fb = &s->pictures[i];
		}
		if (modeset || !state->planes[i].old_state->fb)
			sure[i] = set_up;
	}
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
	if (screen && drm_atomic_crtc_needs_modeset(state->new_crtc_state)) {
		starts = time_now + BLANK;
		ends = time_now + PERIOD;
	}
}

static void drm_atomic_helper_wait_for_flip_done(struct drm_device *d, struct drm_atomic_state *state)
{
	if (!thread_comes)
		second_half();
	/* What an app reads between its flip and the next frame */
	if (state->new_crtc_state->active)
		counted();
	if (!flip_done && (irq_comes || thread_comes))	/* of the last frame, which had ended */
		pass((irq_comes ? irq_comes : thread_comes) + thread_delay - time_now);
	if (state->new_crtc_state->active && flip_done && frames == flushed)
		FAIL("the app hears of its picture without a new frame");
	told_late = !flip_done;
	if (!flip_done)
		frame();
	told_later = !flip_done && given_late;
	if (told_later)			/* an overlay that had come to its end is a frame behind */
		frame();
	CHECK(flip_done);
}

static int over_w, over_h;	/* the size of the overlay's next picture */
static struct drm_framebuffer *picture(int plane, u32 format)
{
	struct drm_framebuffer *fb = &pictures[plane][commits & 1];

	*fb = (struct drm_framebuffer){ .format = __drm_format_info(format),
					.width = plane ? over_w + 32 : 832, .height = plane ? over_h + 2 : 482 };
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
static bool same_moves, other_alpha;	/* an overlay that keeps its picture takes these too, or another alpha */

/* Ten bits hold up to 3.99 and down to -4 */
static bool in_range(const struct tint *t)
{
	for (int i = 0; i < 9; i++)
		if (factor_of(t, i) >= 511.5 / 128 || factor_of(t, i) <= -512.5 / 128)
			return false;
	return true;
}

static bool tints_nothing(const struct tint *t)
{
	for (int i = 0; i < 9; i++) {
		double steps = factor_of(t, i) * 256;

		if (i % 4 ? steps >= 0.5 || steps <= -0.5 : steps >= 256.5 || steps < 255.5)
			return false;
	}
	return true;
}

static bool at_once;	/* the next commit doesn't wait before it begins */
static bool unseen;	/* nobody sees an overlay read before this commit */
/* One commit, as drm_atomic_commit() with the driver's own checks and tail; false if they refuse it */
static bool commit(bool active, u32 primary, u32 overlay)
{
	u32 pause = rnd(5);
	static struct drm_property_blob blobs[2], tables[2];
	struct drm_atomic_state state = { .dev = &drm };
	bool wrong = false, refused = false;
	struct drm_crtc_state *old = crtc.base.state, *new = &crtc_states[++commits & 1];
	u32 wanted[2] = { primary, overlay };
	bool all = false, both;
	ktime_t most, before;

	/* At once after the last one, a bit later but before the next frame, when that has just started, or later */
	pass(at_once || pause == 0 ? 0 : pause == 1 ? rnd(BLANK) : pause == 2 ? BLANK + rnd(10 * LINE) : rnd(PERIOD));
	at_once = false;
	*new = (struct drm_crtc_state){ .crtc = &crtc.base, .enable = true, .active = active };
	new->mode_changed = mode_change || !old->enable;
	new->connectors_changed = connector_change;
	new->active_changed = old->active != active;
	tints[commits & 1] = tint;
	blobs[commits & 1].data = &tints[commits & 1].ctm;
	new->ctm = tint.on ? &blobs[commits & 1] : NULL;
	new->color_mgmt_changed = tint.on != tints[!(commits & 1)].on ||
				  memcmp(&tint.ctm, &tints[!(commits & 1)].ctm, sizeof(tint.ctm));
	curves[commits & 1] = curve;
	tables[commits & 1] = (struct drm_property_blob){ sizeof(curve.lut), &curves[commits & 1].lut };
	new->gamma_lut = curve.on ? &tables[commits & 1] : NULL;
	new->color_mgmt_changed |= memcmp(&curve, &curves[!(commits & 1)], sizeof(curve)) != 0;
	state.old_crtc_state = old;
	state.new_crtc_state = new;
	for (int i = 0; i < 2; i++) {
		struct drm_plane_state *from = planes[i].base.state, *to;
		uint64_t key;

		next_state = &plane_states[i][commits & 1];
		to = ipu_plane_duplicate_state(&planes[i].base);
		next_state->use_pre = false;	/* see ipu_planes_assign_pre() */
		CHECK(!ipu_plane_atomic_get_property(&planes[i].base, to, planes[i].colorkey, &key));
		CHECK(key == to_ipu_plane_state(from)->colorkey);
		if (keys[i] != key)
			CHECK(!ipu_plane_atomic_set_property(&planes[i].base, to, planes[i].colorkey, keys[i]));
		if (wanted[i] == OFF) {
			to->crtc = NULL;
			to->fb = NULL;
		} else if (wanted[i] != SAME || from->fb) {
			to->crtc = &crtc.base;
			if (wanted[i] == SAME) {	/* keep the picture: its memory is reused by the next commit */
				pictures[i][commits & 1] = *from->fb;
				to->fb = &pictures[i][commits & 1];
				if (i && other_alpha) {
					to->fb->obj[1].dma_addr = 0x10000000 + next_address;
					next_address += to->fb->pitches[1] * to->fb->height;
				}
			}
			if (wanted[i] != SAME || (i && same_moves)) {
				int width = i ? over_w : 800, height = i ? over_h : 480, x = i ? to_x : 0, y = i ? to_y : 0;

				if (wanted[i] != SAME)
					to->fb = picture(i, wanted[i]);
				wrong |= min(x + width, 800) <= max(x, 0) || min(y + height, 480) < max(y, 0) + 2;
				to->dst = (struct drm_rect){ x, y, x + width, y + height };
				to->src = (struct drm_rect){ from_x << 16, from_y << 16, (from_x + width) << 16,
							     (from_y + height) << 16 };
			}
			to->color_encoding = encoding[i];
		}
		if (to->fb) {
			new->plane_mask |= BIT(i);
			wrong |= tint.on && !tints_nothing(&tint) && to->fb->format->is_yuv;
		}
		new_plane_states[i] = to;
		state.planes[i].old_state = from;
		state.planes[i].new_state = to;
	}
	both = new->plane_mask != old->plane_mask;	/* see drm_atomic_normalize_zpos() */
	for (int i = 0; i < 2; i++) {
		struct drm_plane_state *to = state.planes[i].new_state;

		to->normalized_zpos = new->plane_mask == 3 ? i ^ under : 0;
		both |= to->normalized_zpos != state.planes[i].old_state->normalized_zpos;
	}
	wrong |= tint.on && !in_range(&tint);
	for (int i = 0; i < 2; i++) {
		refused |= ipu_plane_atomic_check(&planes[i].base, &state);
		all |= drm_atomic_crtc_needs_modeset(new);
	}
	refused |= ipu_crtc_atomic_check(&crtc.base, &state) != 0;
	if (refused != wrong)
		FAIL("a commit is %s", refused ? "refused for no reason" : "accepted that can't be shown");
	if (refused) {	/* and all stays as it was */
		tint = tints[!(commits & 1)];
		curve = curves[!(commits & 1)];
		for (int i = 0; i < 2; i++)
			keys[i] = to_ipu_plane_state(planes[i].base.state)->colorkey;
		mode_change = connector_change = false;
		commits--;
		return false;
	}
	tints[commits & 1].on &= !tints_nothing(&tint);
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
		order[k].key = to_ipu_plane_state(order[k].below ? base : over)->colorkey;
		order[k].tint = &tints[(commits & 1) ^ !k];
		order[k].curve = &curves[(commits & 1) ^ !k];
	}
	video_below = state.planes[0].new_state->fb && state.planes[0].new_state->fb->format->is_yuv;
	/* Another picture for an overlay that stays, or another alpha */
	turns = false;
	if (!all && state.planes[1].old_state->fb && state.planes[1].new_state->fb && !quick(state.planes[1].new_state))
		for (int i = 0; i < state.planes[1].new_state->fb->format->num_planes; i++)
			turns |= start_of(state.planes[1].old_state, i) != start_of(state.planes[1].new_state, i);
	/* It never replaces a picture that waits for the next frame, or for the overlay in it */
	before = 0;
	for (int i = 0; i < 4 && !all; i++)
		if (channels[i].enabled && channels[i].ready[!channels[i].current])
			before = i & 1 ? PERIOD + BLANK : max(before, BLANK);
	waited = missed = unlucky = 0;
	commit_asked = given_late = false;
	in_commit = !all;
	unseen = dp_stale && !all;
	imx_drm_atomic_commit_tail(&state);
	in_commit = commit_asked = false;
	if (dp_lost && screen && !all)
		FAIL("a request that the blender has lost is not repeated");
	/* At the most from the end of the overlay to its start in the next frame, or the blank lines */
	most = BLANK;
	if (turns)
		most = PERIOD - (drm_rect_height(&state.planes[1].new_state->dst) -
				 fifo / drm_rect_width(&state.planes[1].new_state->dst)) * LINE;
	/* It may look once a millisecond, if no short overlay gets another picture. A blind driver sleeps before it looks. */
	if (waited > (all ? 0 : before + 1000000 + (blind || unseen ? 50400000 + PERIOD : 0) +
			     ((blind || unseen) && !goes_blind ? 0 : (missed + 1) * (most + 5 * LINE + (turns && (drm_rect_height(&state.planes[1].new_state->dst) - 1024 / drm_rect_width(&state.planes[1].new_state->dst)) * LINE < 4000000 ? 400000 : 1100000)))))
		FAIL("a commit waits for %lld us", (long long)waited / 1000);
	mode_change = connector_change = false;
	CHECK(!new->event && !crtc.event);
	CHECK(vblank.refcount.counter == waiting + stays + vblank.inmodeset);
	CHECK(vblank.enabled == (active && (waiting || stays)));
	if (active)
		CHECK(flip.event.vbl.sequence == frames && vblank.count.counter == frames);
	return true;
}

static struct drm_property colorkeys[2];
static void start(void)
{
	memset(dp_registers, 0, sizeof(dp_registers));
	dp_registers[DP_FG_POS / 4] = 5 << 16 | 5;	/* left by whoever ran before */
	memset(plane_states, 0, sizeof(plane_states));
	memset(crtc_states, 0, sizeof(crtc_states));
	memset(tints, 0, sizeof(tints));
	memset(&tint, 0, sizeof(tint));
	memset(curves, 0, sizeof(curves));
	memset(&curve, 0, sizeof(curve));
	memset(keys, 0, sizeof(keys));
	line_ns = next_line = 32000;
	vblank = (struct drm_vblank_crtc){ .dev = &drm, .linedur_ns = LINE,
					   .hwmode = { .crtc_vdisplay = 480, .crtc_vtotal = 525 } };
	INIT_LIST_HEAD(&vblank.pending_work);
	INIT_LIST_HEAD(&drm.vblank_event_list);
	memset(dp_taken, 0, sizeof(dp_taken));
	time_now = last_frame = 5000000000;
	starts = overlay_starts = overlay_ends = ends = irq_comes = thread_comes = copies = 0;
	set_up = sure[0] = sure[1] = 0;
	vblank.framedur_ns = FRAME;
	stays = unknown_length = false;
	drift = irq_delay = thread_delay = late = 0;
	frames = 0;
	new_mode = true;
	starved = run_thread = lags = postponed = held_up = false;
	blank = rnd(2) ? 45 : 20;
	rest = 0;
	commits = next_address = from_x = from_y = 0;
	to_x = 40;
	to_y = 60;
	over_w = 320;
	over_h = 240;
	same_moves = other_alpha = blind = commit_asked = false;
	controller = screen = waiting = mode_change = connector_change = under = dp_open = dp_asked = dp_waiting = dp_deaf = dp_lost = overlay_reads = false;
	dp_stale = 0;
	dp_left = false;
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
	chips[0].chip_types[0].mask_cache = &chips[0].mask_cache;
	end_of_frame.irq_data = (struct irq_data){ .mask = BIT(END_OF_FRAME), .disabled = true, .masked = true,
						   .chip = &chips[0].chip_types[0].chip, .generic = &chips[0] };
	for (int i = 0; i < 2; i++) {
		planes[i] = (struct ipu_plane){ .ipu = &ipu, .ipu_ch = &channels[i], .alpha_ch = &channels[i + 2],
						.dp_flow = i, .dp = ipu_dp_get(&ipu, i), .dmfc = &fifos[i],
						.colorkey = &colorkeys[i] };
		fifos[i].on = false;
		planes[i].base.base.id = i;
		planes[i].base.dev = &drm;
		planes[i].base.type = i ? DRM_PLANE_TYPE_OVERLAY : DRM_PLANE_TYPE_PRIMARY;
		planes[i].base.state = &plane_states[i][0].base;
	}
	for (int i = 0; i < 4; i++)
		channels[i] = (struct ipuv3_channel){ .ipu = &ipu, .num = channels[i].num };
	the_crtc = &crtc.base;
	di.id = 0;
	crtc.di = &di;
	crtc.event = NULL;
	crtc.frame_time.counter = 0;
	crtc.ended.counter = 0x7ffffffa;	/* it may wrap at any time */
	crtc.base.state = &crtc_states[0];
	drm_crtc_vblank_reset(&crtc.base);
}

static void flips(void)
{
	commit(true, DRM_FORMAT_RGB565, seed_now & 1 ? OFF : DRM_FORMAT_ARGB8888);
	sleeps = 0;
	for (int i = 0; i < 300; i++) {
		unsigned int before = irqs;

		commit(true, DRM_FORMAT_RGB565, i % 3 ? SAME : seed_now & 1 ? OFF : DRM_FORMAT_ARGB8888);
		CHECK(!sleeps || turn_at_start);	/* new pictures alone wait for nothing, if none waits */
		if (i % 7 == 0)
			frame();
		CHECK(irqs == before + 1 + told_later);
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
		pass(moments[i / 4 % 4]);
		if (i % 5 == 0)
			peek();
		if (i % 10 == 0) {
			frame();
			pass(moments[i / 4 % 4]);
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
	static const int lines[] = { 32000, 63492, 15238, 38095 };

	for (int i = 0; i < 48; i++) {
		commit(true, DRM_FORMAT_RGB565, SAME);
		if (i / 4 & 1) {
			CHECK(!drm_crtc_vblank_get(&crtc.base));
			stays = true;
		}
		for (int k = 0; k < i % 7; k++)
			frame();
		peek();
		next_line = lines[i % 4];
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
			CHECK(flip.event.vbl.sequence > before);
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
		pass(i % 8 * 2000000);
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
		second_half();
		interrupts();
		second_half();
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
		pass(ends + irq_delay + 900 - time_now);
		CHECK(!drm_crtc_vblank_get(&crtc.base));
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
		second_half();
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
		if (starts)
			pass(starts - time_now);
		at_once = true;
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
		at_once = true;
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
			second_half();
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
			second_half();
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
		second_half();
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

/* The overlay goes sideways, down, and both, or to the back, and has a new picture each time */
static void moves(void)
{
	commit(true, DRM_FORMAT_RGB565, DRM_FORMAT_RGB565);
	for (int i = 0; i < 400; i++) {
		if (i % 4 < 2)
			to_x = rnd(480);
		if (i % 4 == 1 || i % 4 == 2)
			to_y = rnd(8) ? rnd(240) : 0;
		under ^= i % 4 == 3;
		commit(true, i % 5 ? DRM_FORMAT_RGB565 : SAME, i % 7 ? DRM_FORMAT_RGB565 : SAME);
		if (i % 5 == 0) {	/* at once after it was switched on, when it may be read ahead of its first frame */
			commit(true, SAME, OFF);
			commit(true, SAME, DRM_FORMAT_RGB565);
			at_once = true;
		}
	}
}

/*
 * An app that commits as soon as it hears that the last picture is there gets the next one there a frame later, wherever
 * the overlay is, and if it moves with each picture. That wakes the processor a few times, and not once per 200 us.
 */
static void soon(void)
{
	static const struct { int w, h; } sizes[] = { { 320, 20 }, { 320, 24 }, { 320, 48 }, { 320, 240 }, { 64, 64 }, { 8, 200 }, { 8, 150 }, { 16, 90 }, { 800, 20 } };
	u32 format;

	calm = true;
	for (int i = 0; i < 2 * ARRAY_SIZE(sizes); i++) {
		over_w = sizes[i / 2].w;
		over_h = sizes[i / 2].h;
		next_line = i % 2 ? 63000 : 32000;
		mode_change = true;
		format = i % 3 ? DRM_FORMAT_RGB565 : DRM_FORMAT_RGB565_A8;	/* one with an alpha of its own */
		for (int y = 0; y + over_h <= 480; y += 12) {
			bool moves = y % 24 && over_w < 600;

			to_x = 0;
			to_y = y;
			commit(true, DRM_FORMAT_RGB565, format);
			for (int j = 0; j < 12; j++) {
				u64 before = frames;

				if (moves)
					to_x = j % 2 * 200;
				sleeps = 0;
				at_once = true;
				commit(true, j % 3 ? SAME : DRM_FORMAT_RGB565, format);
				if (j > 1 && frames - before > 1)
					FAIL("%d x %d at line %d: %u frames", over_w, over_h, y, (unsigned int)(frames - before));
				/* It may look in the blank lines, and while the FIFO could take the first lines */
				if (sleeps > 10 + (BLANK + min(y, 1024 / over_w) * LINE) / 100000)
					FAIL("%u looks for %d x %d at line %d", sleeps, over_w, over_h, y);
			}
		}
	}
	calm = false;
}

/* Unless a short overlay gets another picture, the right time lasts long, so a few looks are enough */
static void looks(void)
{
	static const struct { const char *what; int h; bool picture, place, colours; } kinds[] = {
		{ "place", 64, false, true, false }, { "place at the top", 20, false, true, false }, { "colours", 64, false, false, true },
		{ "tall overlay", 480, true, true, false }, { "half the screen", 240, true, true, false },
	};

	calm = true;
	over_w = 320;
	for (int i = 0; i < ARRAY_SIZE(kinds); i++) {
		int all = 0;

		over_h = kinds[i].h;
		to_y = kinds[i].h == 64 ? 200 : 0;
		commit(true, DRM_FORMAT_RGB565, DRM_FORMAT_RGB565);
		for (int j = 0; j < 100; j++) {
			u64 before = frames;

			to_x = kinds[i].place ? j % 2 * 200 : 0;
			tint = (struct tint){ .on = kinds[i].colours && j % 2 };
			same_moves = kinds[i].place;
			sleeps = 0;
			at_once = true;
			commit(true, SAME, kinds[i].picture ? DRM_FORMAT_RGB565 : SAME);
			all += sleeps;
			if (j > 1 && frames - before > 1)
				FAIL("%s: %u frames", kinds[i].what, (unsigned int)(frames - before));
		}
		if (all > 100 * (2 + BLANK / 400000))
			FAIL("%s: %d looks for 100 commits", kinds[i].what, all);
	}
	tint.on = false;

	/* Another picture alone is nothing to the blender, nor is one in the same place */
	for (int i = 0; i < 60; i++) {
		accesses = 0;
		commit(true, DRM_FORMAT_RGB565, i / 20 == 1 ? OFF : i / 20 ? DRM_FORMAT_RGB565 : SAME);
		if (i % 20 > 1 && accesses)
			FAIL("%u accesses to the blender's registers for a flip", accesses);
	}
	calm = false;
}

/* A cursor near the top is read so early and so quickly that it may be too late for the next frame. But not often. */
static void cursor(void)
{
	int late = 0;

	calm = true;
	over_w = over_h = 16;
	for (int i = 0; i < 600; i++) {
		u64 before = frames;

		if (i % 40 == 0) {
			to_y = i / 40 * 4;
			commit(true, DRM_FORMAT_RGB565, DRM_FORMAT_RGB565);
		}
		to_x = 40 + i % 2 * 200;
		before = frames;
		at_once = true;
		commit(true, SAME, DRM_FORMAT_RGB565);
		late += frames - before > 1;
	}
	calm = false;
	if (late > 135)
		FAIL("%d of 600 pictures of a cursor come late", late);
}

/* Another part of the same picture, or another alpha for it, at another place */
static void pans(void)
{
	same_moves = true;
	for (int i = 0; i < 400; i++) {
		if (i % 100 == 0)
			commit(true, DRM_FORMAT_RGB565, i / 100 % 2 ? DRM_FORMAT_RGB565_A8 : DRM_FORMAT_RGB565);
		other_alpha = i / 100 % 2 && i % 3;
		if (!other_alpha)
			from_x = i % 5 * 8;
		if (i % 4) {
			to_x = rnd(480);
			to_y = rnd(240);
		}
		commit(true, i % 5 ? DRM_FORMAT_RGB565 : SAME, SAME);
	}
}

/* Overlays of any size: a few lines, a cursor, one column and the whole panel. Each moves, with a new picture or without. */
static const struct { int w, h; } sizes[] = { { 320, 240 }, { 800, 480 }, { 800, 2 }, { 320, 2 }, { 32, 2 }, { 16, 16 },
	{ 40, 40 }, { 64, 64 }, { 64, 33 }, { 8, 240 }, { 320, 10 }, { 320, 12 }, { 800, 8 }, { 800, 10 }, { 8, 2 } };
static void any_size(int i)
{
	over_w = sizes[i].w;
	over_h = sizes[i].h;
	to_x = rnd(800 - over_w + 1);
	to_y = rnd(480 - over_h + 1);
}

static void resizes(void)
{
	same_moves = true;
	for (int i = 0; i < ARRAY_SIZE(sizes); i++)
		for (int k = 0; k < 80; k++) {
			any_size(i);
			commit(true, k % 3 != 1 ? DRM_FORMAT_RGB565 : SAME, k % 4 != 1 ? DRM_FORMAT_RGB565 : SAME);
		}
}

/* Partly beside the panel, and all of it */
static void edges(void)
{
	static const struct { int x, y; bool fits; } places[] = {
		{ -304, 60, true }, { -320, 60, false }, { -400, 60, false }, { 784, 60, true }, { 800, 60, false },
		{ 900, 60, false }, { 40, -238, true }, { 40, -239, false }, { 40, -300, false }, { 40, 478, true },
		{ 40, 479, false }, { 40, 500, false }, { -160, -120, true }, { 640, 360, true }, { 900, 900, false } };

	for (int i = 0; i < 90; i++) {
		to_x = places[i % 15].x;
		to_y = places[i % 15].y;
		CHECK(commit(i % 4, DRM_FORMAT_RGB565, i / 15 % 2 ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_RGB565) == places[i % 15].fits);
		if (i / 30 == 1)
			commit(true, SAME, OFF);
	}
}

/* If the chip never shows that it reads, a change comes late and maybe in two parts. But all of it comes. */
static void blinds(void)
{
	commit(true, DRM_FORMAT_RGB565, DRM_FORMAT_RGB565);
	for (int i = 0; i < 40; i++) {
		to_x = (to_x + 1 + rnd(400)) % 480;
		blind = true;
		commit(true, i % 3 ? DRM_FORMAT_RGB565 : SAME, DRM_FORMAT_RGB565);
		CHECK(waited >= 50000000);
		frame();
		blind = false;
		frame();
		/* The same, but only when the commit has begun */
		to_x = (to_x + 1 + rnd(400)) % 480;
		goes_blind = true;
		commit(true, i % 3 ? DRM_FORMAT_RGB565 : SAME, DRM_FORMAT_RGB565);
		CHECK(waited >= 50000000);
		goes_blind = false;
		frame();
		blind = false;
		frame();
		commit(true, DRM_FORMAT_RGB565, i % 2 ? SAME : DRM_FORMAT_RGB565);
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
	di.id = 1;
	for (int i = 0; i < ARRAY_SIZE(ipu_plane_rgb_formats); i++) {
		commit(true, ipu_plane_rgb_formats[i], OFF);
		commit(true, ipu_plane_rgb_formats[i], OFF);
	}
}

static u64 fixed_point(double value)
{
	u64 size = (value < 0 ? -value : value) * 4294967296.0;

	return value < 0 ? size | BIT_ULL(63) : size;
}

static void set_tint(double r, double g, double b)
{
	tint = (struct tint){ .on = true };
	tint.ctm.matrix[0] = fixed_point(r);
	tint.ctm.matrix[4] = fixed_point(g);
	tint.ctm.matrix[8] = fixed_point(b);
}

static void any_tint(void)
{
	static const double sizes[] = { 0.25, 1, 1.99, 2.01, 3.98, 4.02, 5000 };
	double most = sizes[rnd(rnd(4) ? 5 : 7)];

	memset(&tint, 0, sizeof(tint));
	if (!rnd(4))
		return;
	set_tint(1, 1, 1);
	for (int i = 0; i < 9 && most; i++)
		if (rnd(3))
			tint.ctm.matrix[i] = fixed_point((rnd(20001) / 10000.0 - 1) * most);
}

/* From a user's matrix to the registers: the whole range, both ends of it and the steps around 1 and 2 */
static void matrices(void)
{
	static const double edges[] = { 0, 1, -1, 2, -2, 511 / 256.0, -511 / 256.0, 511 / 128.0, -4, 0.5 / 256, 1 / 512.0 };
	u32 registers[6];

	lottery = 1;
	for (int i = 0; i < 400000; i++) {
		int ret;

		any_tint();
		if (i < 9 * 11 * 41) {
			set_tint(1, 1, 1);
			tint.ctm.matrix[i % 9] = fixed_point(edges[i / 9 % 11] + (i / 99 - 20) / 8192.0);
		}
		memset(registers, 0xa5, sizeof(registers));
		ret = ipu_dp_ctm_to_matrix(&tint.ctm, registers);
		if (!tint.on)
			CHECK(!registers[0] && ret == 1);	/* all zero: a black screen */
		else if (!in_range(&tint))
			CHECK(ret == -EINVAL);
		else
			CHECK(ret == !tints_nothing(&tint) && matrix_fits(registers, &tint));
	}
}

/* The matrix comes, changes and goes with one plane or two, with video, and with the screen off */
static void tinting(void)
{
	static const u32 formats[] = { DRM_FORMAT_RGB565, DRM_FORMAT_ARGB8888, DRM_FORMAT_NV12, OFF };

	for (int i = 0; i < 96; i++) {
		u32 before = formats[i % 4], after = formats[i / 4 % 4];

		memset(&tint, 0, sizeof(tint));
		CHECK(commit(true, DRM_FORMAT_RGB565, before));
		set_tint(1, 0.8, 0.5);
		CHECK(commit(true, SAME, after) == (after != DRM_FORMAT_NV12));
		set_tint(0.3, 0, 2.5);
		commit(true, i & 16 ? DRM_FORMAT_RGB565 : SAME, SAME);
		set_tint(5, 1, 1);
		CHECK(!commit(true, SAME, SAME));
		if (i & 32) {
			commit(false, SAME, SAME);
			set_tint(0.1, 0.1, 0.1);
			commit(false, SAME, SAME);
			commit(true, SAME, SAME);
		}
		mode_change = i & 64;
		commit(true, SAME, before);
		set_tint(1, 1, 1);
		CHECK(commit(true, DRM_FORMAT_RGB565, DRM_FORMAT_NV12));
	}
	memset(&tint, 0, sizeof(tint));
	CHECK(commit(true, DRM_FORMAT_NV12, OFF));
	set_tint(1, 1, 0);
	CHECK(!commit(true, SAME, DRM_FORMAT_RGB565));
	CHECK(commit(true, DRM_FORMAT_RGB565, SAME));
}

static void set_level(int i, double level)
{
	curve.lut[i].red = curve.lut[i].green = curve.lut[i].blue = level * 65535 + 0.5;
}

/* Brighter or darker in the middle, with more or less contrast */
static void set_curve(double gamma, double low, double high)
{
	memset(&curve, 0, sizeof(curve));
	curve.on = true;
	for (int i = 0; i < 256; i++)
		set_level(i, low + (high - low) * pow(i / 255.0, 1 / gamma));
}

/* From a user's table to the registers, and the curves with one plane or two, with video and with the screen off */
static void bending(void)
{
	static const u32 formats[] = { DRM_FORMAT_RGB565, DRM_FORMAT_NV12, OFF };
	struct drm_crtc_state state = { .active = false };
	struct drm_property_blob blob = { sizeof(curve.lut), curve.lut };
	struct drm_atomic_state one = { .new_crtc_state = &state };
	u32 registers[12];

	for (int i = 0; i < 4000; i++) {
		double gamma = 0.4 + i % 14 / 10.0, low = i / 14 % 5 / 20.0, high = 1 - i / 70 % 5 / 20.0;
		int last = 0, most = 0;

		set_curve(gamma, low, high);
		if (i >= 1000) {	/* any table that doesn't fall */
			u32 sum = rnd(3) ? 0 : rnd(20000);

			for (int k = 0; k < 256; k++) {
				sum = min(sum + rnd(rnd(8) ? 200 : rnd(6) ? 1500 : 65536), 65535u);
				set_level(k, sum / 65535.0);
			}
		}
		memset(registers, 0xa5, sizeof(registers));
		ipu_dp_lut_to_gamma(curve.lut, registers);
		for (int k = 0; k < 256; k++) {
			int now = bent(registers, k), off = abs(now - wanted_level(&curve, k));

			CHECK(now >= last && now <= 255);
			last = now;
			most = off > most ? off : most;
			/* where a line starts, whatever comes before: 32, 64 and so on of 383 */
			if (k >= 128 && !((k + k / 2 + 1) % 32))
				CHECK(off <= 1 + (wanted_level(&curve, min(k + 1, 255)) - wanted_level(&curve, k - 1)));
		}
		CHECK(!(abs(bent(registers, 0) - wanted_level(&curve, 0)) > 0));
		if (i < 1000) {
			CHECK(most <= (gamma <= 1.01 && gamma >= 0.99 ? 1 : gamma < 1 ? 2 : 4));
			CHECK(bent(registers, 255) == wanted_level(&curve, 255));
		}
		state.gamma_lut = &blob;
		CHECK(!ipu_crtc_atomic_check(&crtc.base, &one));
		if (i % 4 == 1)
			blob.length -= sizeof(curve.lut[0]);
		else if (i % 4 == 2)
			curve.lut[rnd(256)].blue ^= 1 + rnd(65535);
		else if (i % 4 == 3)
			set_level(255, 0), curve.lut[254].red = curve.lut[254].green = curve.lut[254].blue = 1;
		CHECK(ipu_crtc_atomic_check(&crtc.base, &one) == (i % 4 ? -EINVAL : 0));
		blob.length = sizeof(curve.lut);
	}
	memset(&curve, 0, sizeof(curve));
	commit(true, DRM_FORMAT_RGB565, OFF);
	for (int i = 0; i < 108; i++) {
		if (i % 4)
			set_curve(0.6 + i % 7 / 5.0, i % 3 / 10.0, 1 - i % 5 / 10.0);
		else
			memset(&curve, 0, sizeof(curve));
		if (i % 5 == 1)
			set_tint(1, 0.8, 0.5);
		else if (i % 5 == 2)
			memset(&tint, 0, sizeof(tint));
		commit(i % 9 != 8, SAME, formats[i / 3 % 3]);
	}
}

/* One colour of the picture in front is left out */
static void keying(void)
{
	static const u32 plain[] = { DRM_FORMAT_RGB565, DRM_FORMAT_XRGB8888, DRM_FORMAT_XRGB1555, DRM_FORMAT_RGBX8888 };
	uint64_t value;

	for (int i = 0; i < 128; i++) {
		under = i & 1;
		keys[!under] = BIT(24) | (i * 0x3a59c7 & 0xffffff);
		CHECK(commit(true, plain[i / 2 % 4], plain[i / 8 % 4]));
		keys[!under] ^= 0x818181;
		commit(true, SAME, SAME);
		keys[under] = i & 2 ? BIT(24) | 0xff00ff : 0;
		commit(true, SAME, SAME);
		under = !under;
		commit(true, SAME, SAME);
		commit(true, SAME, plain[i / 8 % 4]);
		keys[i / 4 & 1] = 0;
		commit(true, plain[i / 2 % 4], SAME);
		if (i % 5 == 0) {
			commit(true, SAME, OFF);
			commit(true, SAME, SAME);
		}
		/* The key of an earlier program does nothing to a picture with alpha, a video, or the one behind */
		keys[1] = BIT(24);
		CHECK(commit(true, SAME, DRM_FORMAT_ARGB8888));
		CHECK(commit(true, SAME, DRM_FORMAT_NV12));
		keys[0] = BIT(24);
		keys[1] = 0;
		CHECK(commit(true, DRM_FORMAT_ARGB8888, OFF));
		CHECK(commit(true, SAME, plain[i / 8 % 4]));
		keys[0] = keys[1] = 0;
		commit(true, SAME, SAME);
	}
	CHECK(ipu_plane_atomic_set_property(&planes[0].base, planes[0].base.state, NULL, 1) == -EINVAL);
	CHECK(ipu_plane_atomic_get_property(&planes[0].base, planes[0].base.state, NULL, &value) == -EINVAL);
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
			any_size(rnd(2) ? 0 : rnd(ARRAY_SIZE(sizes)));
			if (!rnd(6)) {	/* partly or all beside the panel */
				to_x = ((int)rnd(80) - 20) * 16;
				to_y = ((int)rnd(300) - 40) * 2;
			}
		}
		encoding[0] ^= !rnd(10);
		if (seed_now & 1 && !rnd(4))
			any_tint();
		if (seed_now & 16 && !rnd(4)) {
			if (rnd(3))
				set_curve(0.5 + rnd(20) / 10.0, rnd(5) / 20.0, 1 - rnd(5) / 20.0);
			else
				memset(&curve, 0, sizeof(curve));
		}
		if (seed_now & 2 && !rnd(4))
			keys[rnd(2)] = rnd(3) ? BIT(24) | rnd(1 << 24) : 0;
		switch (rnd(9)) {
		case 0:
			front = ipu_plane_all_formats[rnd(ARRAY_SIZE(ipu_plane_all_formats))];
			if (rnd(2))
				front = back[rnd(3)];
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
			pass(rnd(PERIOD));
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
		{ "flips", flips }, { "ask", asks }, { "restart", restarts }, { "rest", rests }, { "mode", modes },
		{ "late", late_threads }, { "race", races }, { "twice", twice }, { "close", close_calls }, { "told", untold },
		{ "alpha", alphas },		{ "blend", blends }, { "move", moves }, { "soon", soon }, { "looks", looks }, { "cursor", cursor }, { "pan", pans },
		{ "size", resizes }, { "edge", edges }, { "blind", blinds }, { "colour", colours }, { "formats", every_format },
		{ "matrix", matrices },		{ "tint", tinting }, { "curve", bending }, { "key", keying },
	};
	unsigned int runs, last;

	CHECK(argc == 3);
	test_case = argv[1];
	runs = strtoul(argv[2], NULL, 0);
	if (!strcmp(test_case, "random")) {
		for (seed_now = 1; seed_now <= runs; seed_now++) {
			lottery = seed_now * 2654435761u;
			turn_at_start = seed_now & 4;
			fills_early = seed_now & 64;
			dp_repeats = seed_now & 8;
			dp_forgets = (seed_now >> 7) % 3;
			fifo = seed_now & 32 ? 512 : 1024;
			start();
			anything();
			frame();
		}
		printf("random: ok, %u sequences\n", runs);
		return 0;
	}
	for (unsigned int i = 0; i < ARRAY_SIZE(cases); i++) {
		if (strcmp(test_case, cases[i].name))
			continue;
		for (seed_now = last = 0; seed_now < 8; seed_now++) {
			lottery = seed_now + 1;
			turn_at_start = seed_now & 1;
			fills_early = seed_now & 4;
			dp_repeats = seed_now & 2;
			dp_forgets = seed_now * 2 % 3;
			fifo = seed_now % 3 ? 512 : 1024;
			start();
			cases[i].run();
			frame();
			last = commits;
		}
		printf("%s: ok, eight times %u commits\n", test_case, last);
		return 0;
	}
	FAIL("no such case");
}
