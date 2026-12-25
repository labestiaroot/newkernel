"""loader/kexec_ram.c handoff: the shutdown both units share.

The loader is compiled for the SP-16 and for the DJS-1000 against stand-ins for
the stock kernel and run through its handoff with failures injected. The harness
logs every step, register write and refusal, so each case states the exact order.
"""
from __future__ import annotations

import re
import shutil
import tempfile
import unittest
from pathlib import Path

import test_wave2_loader as wave2

EBUSY, EINVAL, ENODEV, ENOENT, ENOMEM, ESRCH = 16, 22, 19, 2, 12, 3
REACHED_JUMP = 0x7FFF

HEADERS = dict(wave2.LOADER_MOCK_HEADERS)
HEADERS["linux/kernel.h"] += "#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))\n"
HEADERS["linux/module.h"] += "#define MODULE_INFO(tag, info)\n"
HEADERS["linux/cpumask.h"] = "unsigned int num_online_cpus(void);\n"
HEADERS["linux/fb.h"] = (
    HEADERS["linux/fb.h"]
    .replace("static inline int lock_fb_info(struct fb_info *i) { (void)i; return fb_lock_ok; }",
             "int lock_fb_info(struct fb_info *i);")
    .replace("static int fb_lock_ok = 1;\n", "")
    .replace("static inline void unlock_fb_info(struct fb_info *i) { (void)i; }",
             "void unlock_fb_info(struct fb_info *i);")
    .replace("static inline int fb_pan_display(struct fb_info *i, struct fb_var_screeninfo *v) "
             "{ (void)i; (void)v; return 0; }",
             "int fb_pan_display(struct fb_info *i, struct fb_var_screeninfo *v);")
)
# 16-bit writes reach the harness, which keeps and logs the watchdog's.
_COUNTING_WRITEW = (
    "static unsigned int mock_mmio_writes;\n"
    "static inline void writew(u16 v, volatile void *p) { (void)v; (void)p; mock_mmio_writes++; }\n"
)
assert _COUNTING_WRITEW in HEADERS["asm/io.h"]
HEADERS["asm/io.h"] = HEADERS["asm/io.h"].replace(_COUNTING_WRITEW, "void writew(u16 v, volatile void *p);\n")
_PRINTK = "#define printk printf\n"
assert _PRINTK in HEADERS["linux/kernel.h"]
HEADERS["linux/kernel.h"] = HEADERS["linux/kernel.h"].replace(
    _PRINTK, "int mock_printk(const char *format, ...);\n#define printk mock_printk\n"
)
HEADERS.update({
    "linux/utsname.h": "struct new_utsname { char release[65]; };\nstruct new_utsname *utsname(void);\n",
    "generated/utsrelease.h": '#define UTS_RELEASE "3.0.101-mock"\n',
    # Allocations can be counted and made to fail, and user writes are copied.
    "linux/vmalloc.h": "#include <stddef.h>\nvoid *vmalloc(size_t s);\nvoid vfree(const void *p);\n",
    "linux/uaccess.h": "#include <string.h>\n" + wave2.LOADER_MOCK_HEADERS["linux/uaccess.h"].replace(
        "(void)t; (void)f; (void)n; return 0UL;", "memcpy(t, f, n); return 0UL;"),
})
_FS = wave2.LOADER_MOCK_HEADERS["linux/fs.h"]
for _name, _declared in (
    ("filp_open", "struct file *filp_open(const char *p, int f, int m);"),
    ("i_size_read", "loff_t i_size_read(const struct inode *i);"),
    ("vfs_read", "ssize_t vfs_read(struct file *f, char *b, size_t c, loff_t *p);"),
):
    _FS, _found = re.subn(rf"static inline [^\n]*\b{_name}\([^\n]*", _declared, _FS)
    assert _found == 1, _name
HEADERS["linux/fs.h"] = _FS
# The lock can be taken, so a second caller is turned away.
_TRYLOCK = "static inline int mutex_trylock(struct mutex *m) { (void)m; return 1; }\n"
_UNLOCK = "static inline void mutex_unlock(struct mutex *m) { (void)m; }\n"
assert _TRYLOCK in HEADERS["linux/mutex.h"] and _UNLOCK in HEADERS["linux/mutex.h"]
HEADERS["linux/mutex.h"] = HEADERS["linux/mutex.h"].replace(
    _TRYLOCK, "static inline int mutex_trylock(struct mutex *m) { if (m->v) return 0; m->v = 1; return 1; }\n"
).replace(_UNLOCK, "static inline void mutex_unlock(struct mutex *m) { m->v = 0; }\n")

HARNESS_C = r"""
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

extern const unsigned char sp16_kexec_trampoline_start[];
extern const unsigned char sp16_kexec_trampoline_end[];

#include "kexec_ram.c"

struct proc_dir_entry g_mock_proc_entry;
int num_registered_fb = 1;
struct fb_info *registered_fb[1];

static char **faults;
static int fault_count;

static int fault(const char *name)
{
    int i;

    for (i = 0; i < fault_count; i++)
        if (strcmp(faults[i], name) == 0)
            return 1;
    return 0;
}

/* The value after the argument of the form name-N, or -1 without one. */
static int fault_value(const char *name)
{
    size_t length = strlen(name);
    int i;

    for (i = 0; i < fault_count; i++)
        if (strncmp(faults[i], name, length) == 0 && faults[i][length] == '-')
            return atoi(faults[i] + length + 1);
    return -1;
}

static char events[16384];

static void event(const char *name)
{
    strcat(events, " ");
    strcat(events, name);
}

static void event_at(const char *name, int index)
{
    char full[64];

    snprintf(full, sizeof(full), "%s%d", name, index);
    event(full);
}

/* Each log line is kept, and the ones that matter for the order are events. */
int mock_printk(const char *format, ...)
{
    char line[256];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    printf("LOG %s", line);
    if (strstr(line, "kexec_ram: refused"))
        event("refused");
    else if (strstr(line, "kexec_ram: handoff"))
        event("handoff");
    else if (strstr(line, "continuing"))
        event("warn");
    return 0;
}

static uint32_t bank_fec[1024], bank_usb[1024], bank_sdma[1024], bank_gpc[1024];
static uint32_t bank_gpt1[1024], bank_scu[1024], bank_gicd[1024], bank_pl310[1024];
static uint32_t bank_src[1024], bank_ccm[1024], bank_anatop[1024];
static uint32_t bank_wdog[1024], bank_apbh[1024], bank_marker[1024];
static uint32_t bank_usdhc[4][1024];
/* The hardware layout, not the loader's own macro. */
#define APBH_SEMA_WORD(n) ((0x140U + (unsigned int)(n) * 0x70U) / 4U)
static const struct { unsigned long phys; uint32_t *bank; const char *name; } banks[] = {
    { SP16_CCM_PHYS, bank_ccm, "ccm" }, { SP16_FEC0_PHYS, bank_fec, "fec0" },
    { SP16_USB_PHYS, bank_usb, "usb" }, { SP16_SDMA_PHYS, bank_sdma, "sdma" },
    { SP16_GPC_PHYS, bank_gpc, "gpc" }, { SP16_GPT1_PHYS, bank_gpt1, "gpt1" },
    { SP16_SCU_PHYS, bank_scu, "scu" }, { SP16_GIC_DIST_PHYS, bank_gicd, "gicd" },
    { SP16_PL310_PHYS, bank_pl310, "pl310" }, { SP16_SRC_PHYS, bank_src, "src" },
    { SP16_ANATOP_PHYS, bank_anatop, "anatop" }, { SP16_IMX2_WDT_PHYS, bank_wdog, "wdog" },
    { SP16_APBH_PHYS, bank_apbh, "apbh" }, { SP16_RAMOOPS_MARKER_PHYS, bank_marker, "ramoops" },
    { 0x02190000UL, bank_usdhc[0], "usdhc1" }, { 0x02194000UL, bank_usdhc[1], "usdhc2" },
    { 0x02198000UL, bank_usdhc[2], "usdhc3" }, { 0x0219C000UL, bank_usdhc[3], "usdhc4" },
};
static int mapped;
static int first_write_seen, marker_seen;

static const char *bank_of(const volatile void *p, unsigned int *offset)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(banks); i++) {
        uintptr_t at = (uintptr_t)p - (uintptr_t)banks[i].bank;

        if (at < sizeof(bank_ccm)) {
            *offset = (unsigned int)at;
            return banks[i].name;
        }
    }
    return NULL;
}

static unsigned long amber_pixels;

void writew(u16 v, volatile void *p)
{
    uintptr_t offset = (uintptr_t)p - (uintptr_t)bank_wdog;
    char full[64];

    /* The loader also paints the screen, which is only a stand-in here. */
    if (offset >= sizeof(bank_wdog)) {
        amber_pixels += v == 0xFC00U;
        return;
    }
    *(volatile u16 *)p = v;
    snprintf(full, sizeof(full), "wdog+%u=%04x", (unsigned int)offset, (unsigned int)v);
    event(full);
}

void *mock_ioremap(unsigned long p, size_t s)
{
    char full[64];
    size_t i;

    (void)s;
    for (i = 0; i < ARRAY_SIZE(banks); i++) {
        if (banks[i].phys != p)
            continue;
        snprintf(full, sizeof(full), "no-%s", banks[i].name);
        if (fault(full))
            return NULL;
        snprintf(full, sizeof(full), "map:%s", banks[i].name);
        event(full);
        mapped++;
        return banks[i].bank;
    }
    /* Nothing else has registers here, a GPU or VPU block least of all. */
    snprintf(full, sizeof(full), "UNKNOWN_MAP:%lx", p);
    event(full);
    return NULL;
}

void mock_iounmap(void *p)
{
    unsigned int offset;
    char full[64];

    snprintf(full, sizeof(full), "unmap:%s", bank_of(p, &offset));
    event(full);
    mapped--;
}

static int apbh_clocked;
static unsigned long register_reads;
static unsigned long waited;
static jmp_buf out;

/* The loader's polls are timed. None of them comes near ten seconds. */
void udelay(unsigned long us)
{
    waited += us;
    if (waited > 10000000UL)
        longjmp(out, 2);
}

/* A controller's registers answer only while its clock gate is open. */
static void check_gate(const volatile void *p)
{
    unsigned int offset = 0U;
    const char *bank = bank_of(p, &offset);
    uint32_t gate = 1U;

    if (!bank)
        return;
    if (!strcmp(bank, "fec0"))
        gate = bank_ccm[0x06C / 4] & (3U << 10);
    else if (!strcmp(bank, "usb"))
        gate = bank_ccm[0x080 / 4] & 3U;
    else if (!strcmp(bank, "sdma"))
        gate = bank_ccm[0x07C / 4] & (3U << 6);
    else if (!strncmp(bank, "usdhc", 5))
        gate = bank_ccm[0x080 / 4] & (3U << (2 + 2 * (bank[5] - '1')));
    if (!gate)
        event("GATED_ACCESS");
}

u32 mock_readl(const volatile void *p)
{
    uintptr_t offset = (uintptr_t)p - (uintptr_t)bank_apbh;

    /* The controller only answers while its clock runs. */
    if (offset < sizeof(bank_apbh) && !apbh_clocked)
        event("APBH_READ_UNCLOCKED");
    register_reads += bank_of(p, &(unsigned int){0U}) != NULL;
    check_gate(p);
    return *(const volatile u32 *)p;
}

void mock_writel(u32 v, volatile void *p)
{
    unsigned int offset = 0U;
    const char *bank = bank_of(p, &offset);
    int port;

    if (!bank) {
        event("WRITE_OUTSIDE_THE_REGISTERS");
        return;
    }
    if (!strcmp(bank, "ramoops")) {
        if (!marker_seen++)
            event("marker");
        *(volatile u32 *)p = v;
        return;
    }
    /* The first other 32-bit write is the first thing done to a controller. */
    if (!first_write_seen) {
        first_write_seen = 1;
        event("first_stop");
    }
    printf("W %s %03x %08x\n", bank, offset, (unsigned int)v);
    check_gate(p);
    /* A reset bit clears itself unless the controller is stuck. */
    if (p == &bank_fec[0x024 / 4] && !fault("fec-stuck"))
        v &= ~1U;
    if (p == &bank_sdma[0x024 / 4] && !fault("sdma-stuck"))
        v &= ~1U;
    /* Event and channel status bits are cleared by writing ones. */
    if (p == &bank_fec[0x004 / 4]) {
        bank_fec[0x004 / 4] &= ~v;
        return;
    }
    if (p == &bank_sdma[0x008 / 4]) {
        if (!fault("sdma-channel-stuck"))
            bank_sdma[0x008 / 4] &= ~v;
        return;
    }
    /* The graceful stop is only reported while there is a link. */
    if (p == &bank_fec[0x0C4 / 4] && (v & 1U) && !fault("no-link"))
        bank_fec[0x004 / 4] |= 1U << 28;
    for (port = 0; port < 2; port++) {
        uint32_t *regs = &bank_usb[port * 0x200 / 4];

        /* A flush empties the endpoints unless the port is stuck. */
        if (p == &regs[0x1B4 / 4]) {
            if (fault("otg-flush-stuck"))
                break;
            if (!fault("otg-stat-stuck"))
                regs[0x1B8 / 4] = 0U;
            regs[0x1B0 / 4] = 0U;
            v = 0U;
        }
        if (p == &regs[0x140 / 4]) {
            if (fault(port ? "h1-run-stuck" : "otg-run-stuck"))
                v |= 1U;
            /* A stopped host reports the halt. */
            if (!(v & 1U) && (regs[0x1A8 / 4] & 3U) == 3U &&
                !fault(port ? "h1-no-halt" : "otg-no-halt"))
                regs[0x144 / 4] |= 1U << 12;
        }
    }
    *(volatile u32 *)p = v;
}

static int rcu_depth;
static int flash_sleeps;

/*
 * The processes the loader walks. The two flash threads sleep interruptibly
 * unless a fault gives them work. The busy rest only look like them. The spare
 * becomes a second worker when a fault asks for one.
 */
static struct task_struct tasks[] = {
    { "init", 1 }, { "ubi_bgt0d", 1 }, { "ubifs_bgt0_0", 1 },
    { "flush-ubifs_7_0", 1 }, { "kubi", 1 }, { "spare", 1 },
};
static struct task_struct *const ubi = &tasks[1], *const ubifs = &tasks[2];
static int held_refs(void);

void rcu_read_lock(void) { rcu_depth++; }
void rcu_read_unlock(void) { rcu_depth--; }

struct task_struct *sp16_test_next_task(struct task_struct *prev)
{
    size_t next = prev ? (size_t)(prev - tasks) + 1U : 0U;

    if (rcu_depth != 1)
        event("TASKS_WALKED_UNLOCKED");
    return next < ARRAY_SIZE(tasks) ? &tasks[next] : NULL;
}

void msleep(unsigned int ms)
{
    char full[64];

    snprintf(full, sizeof(full), "sleep%u", ms);
    event(full);
    if (rcu_depth)
        event("SLEPT_UNDER_RCU");
    if (held_refs())
        event("SLEPT_WITH_THE_FLASH_HELD");
    else if (++flash_sleeps == fault_value("idle-after"))
        ubi->state = ubifs->state = TASK_INTERRUPTIBLE;
}

/*
 * A running unit: USB host on H1, a computer on the OTG port, every gate the
 * shutdown looks at open, no pending interrupt and no pending flash DMA.
 */
static void running_unit(void)
{
    unsigned int i;

    bank_ccm[0x06C / 4] = (3U << 10) | (3U << 20); /* ENET, GPT */
    bank_ccm[0x07C / 4] = 3U << 6;                 /* SDMA */
    bank_ccm[0x080 / 4] = 0x3FFU;                  /* USBOH3, uSDHC1..4 */
    if (fault_value("usdhc-off") >= 0)
        bank_ccm[0x080 / 4] &= ~(3U << (2 * fault_value("usdhc-off")));
    if (fault("gates-off"))
        bank_ccm[0x06C / 4] = bank_ccm[0x07C / 4] = bank_ccm[0x080 / 4] = 0U;
    if (fault("gpu-clock"))
        bank_ccm[0x06C / 4] |= 3U << 26;
    if (fault("openvg-clock"))
        bank_ccm[0x074 / 4] |= 3U << 30;
    if (fault("vpu-clock"))
        bank_ccm[0x080 / 4] |= 3U << 14;
    if (fault("pu-on"))
        bank_anatop[0x140 / 4] = 0x12U << 9;
    bank_fec[0x024 / 4] = fault("fec-off") ? 0U : 2U; /* ECR */
    bank_sdma[0x008 / 4] = 0x80000006U;               /* two channels running */
    for (i = 0; i < 2U; i++) {
        uint32_t *regs = &bank_usb[i * 0x200 / 4];

        regs[0x140 / 4] = 0x00080031U; /* USBCMD: running, schedules on */
        regs[0x148 / 4] = 0x37U;       /* USBINTR */
    }
    bank_usb[0x3A8 / 4] = fault("h1-unused") ? 0U : 3U;
    bank_usb[0x1A8 / 4] = fault("otg-unused") ? 0U : fault("otg-host") ? 3U : 2U;
    if ((bank_usb[0x1A8 / 4] & 3U) == 2U && !fault("otg-idle"))
        bank_usb[0x1B8 / 4] = 0x00010001U; /* ENDPTSTAT */
    if (fault("otg-primed-only")) {
        bank_usb[0x1B8 / 4] = 0U;
        bank_usb[0x1B0 / 4] = 0x00000001U;
    }
    /* Other state bits are set. Only a data line in use may count. */
    for (i = 0; i < 4U; i++)
        bank_usdhc[i][0x024 / 4] = 0xFFFFFFFFU & ~0x302U;
    if (fault_value("usdhc-busy") >= 0)
        bank_usdhc[fault_value("usdhc-busy")][0x024 / 4] |=
            fault_value("data-line") >= 0 ? (uint32_t)fault_value("data-line") : 2U;
    bank_scu[0x10C / 4] = 1023U; /* GICC_IAR: spurious */
    bank_wdog[0] = 0x0030U;      /* WCR out of reset */
    ubi_devices = 1U;
    /* Semaphores with no pending work, whatever their other bits hold. */
    if (fault("apbh-other-bits")) {
        unsigned int i;

        for (i = 0; i < 16U; i++)
            bank_apbh[APBH_SEMA_WORD(i)] = 0xFF00FFFFU;
        bank_apbh[APBH_SEMA_WORD(16)] = 0x00FF0000U;
    }
    if (fault_value("apbh-busy") >= 0)
        bank_apbh[APBH_SEMA_WORD(fault_value("apbh-busy"))] =
            fault("lowest-bit") ? 1U << 16 : 1U << 23;
    if (fault_value("ubi-busy") >= 0)
        ubi->state = fault_value("ubi-busy");
    if (fault_value("ubifs-busy") >= 0)
        ubifs->state = fault_value("ubifs-busy");
    if (fault_value("devices") >= 0)
        ubi_devices = (unsigned int)fault_value("devices");
    if (fault("no-ubi-worker"))
        strcpy(ubi->comm, "gone");
    if (fault("no-ubifs-worker"))
        strcpy(ubifs->comm, "gone");
    if (fault("second-worker"))
        strcpy(tasks[5].comm, "ubi_bgt1d");
    if (fault_value("second-busy") >= 0)
        tasks[5].state = fault_value("second-busy");
    if (fault("other-busy")) {
        tasks[3].state = 0;
        tasks[4].state = 2;
    }
}

static char screen[4];
static struct fb_info screen_info;
static int fb_locked, fb_locks;

int lock_fb_info(struct fb_info *i)
{
    (void)i;
    event("fb_lock");
    fb_locks++;
    if (fb_locks == fault_value("fb-lock-fails"))
        return 0;
    if (fb_locks == 2 && fault("screen-moved"))
        screen_info.fix.smem_start += PAGE_SIZE;
    fb_locked++;
    return 1;
}
void unlock_fb_info(struct fb_info *i) { (void)i; fb_locked--; event("fb_unlock"); }
int fb_pan_display(struct fb_info *i, struct fb_var_screeninfo *v)
{
    char full[64];

    i->var = *v;
    snprintf(full, sizeof(full), "pan:%u,%u", (unsigned int)v->xoffset, (unsigned int)v->yoffset);
    event(full);
    return 0;
}

unsigned int num_online_cpus(void) { return fault("two-cpus") ? 2U : 1U; }

static struct clk apbh_clock;

/*
 * The internal flash. By default device 0 is a NAND partition. Other tables
 * are picked by a fault.
 */
static struct mtd_info mtds[40];
static int mtd_refs[40];

static int mtd_suspend(struct mtd_info *mtd)
{
    if (fault("suspend-fails"))
        return -EBUSY;
    event_at("nand_suspend", (int)(mtd - mtds));
    if (fault("wakes-at-suspend"))
        ubi->state = 0;
    if (fault("worker-lost-at-suspend"))
        strcpy(ubi->comm, "gone");
    return 0;
}
static void mtd_resume(struct mtd_info *mtd) { event_at("nand_resume", (int)(mtd - mtds)); }

static struct mtd_info *mtd_entry(int num, int type, int can_suspend, int can_resume)
{
    mtds[num].type = type;
    mtds[num].suspend = can_suspend ? mtd_suspend : NULL;
    mtds[num].resume = can_resume ? mtd_resume : NULL;
    return &mtds[num];
}

struct mtd_info *get_mtd_device(struct mtd_info *mtd, int num)
{
    struct mtd_info *found = NULL;
    int at = fault_value("nand-at");

    if (mtd || num < 0 || num >= 40 || fault("no-mtd"))
        return NULL;
    if (at >= 0) {
        if (num == at)
            found = mtd_entry(num, MTD_NANDFLASH, 1, 1);
    } else if (fault("other-devices-first") || fault("no-nand")) {
        if (num == 0)
            found = mtd_entry(num, MTD_NORFLASH, 1, 1);
        else if (num == 1)
            found = mtd_entry(num, MTD_NANDFLASH, 0, 1);
        else if (num == 2)
            found = mtd_entry(num, MTD_NANDFLASH, 1, 0);
        else if (num == 4 && !fault("no-nand"))
            found = mtd_entry(num, MTD_NANDFLASH, 1, 1);
    } else if (num < 3) {
        found = mtd_entry(num, MTD_NANDFLASH, 1, 1);
    }
    if (found) {
        mtd_refs[num]++;
        event_at("mtd_get", num);
    }
    return found;
}

void put_mtd_device(struct mtd_info *mtd)
{
    mtd_refs[mtd - mtds]--;
    event_at("mtd_put", (int)(mtd - mtds));
}

static int held_refs(void)
{
    int i, total = 0;

    for (i = 0; i < 40; i++)
        total += mtd_refs[i];
    return total;
}

struct clk *clk_get(struct device *dev, const char *id)
{
    if (dev || strcmp(id, "mxs-dma-apbh") || fault("no-apbh-clock"))
        return NULL;
    event("apbh_get");
    return &apbh_clock;
}

int clk_get_usecount(struct clk *clk) { (void)clk; return 1; }
int clk_enable(struct clk *clk)
{
    (void)clk;
    if (fault("apbh-clock-enable"))
        return -EIO;
    apbh_clocked++;
    event("apbh_on");
    return 0;
}
void clk_disable(struct clk *clk) { (void)clk; apbh_clocked--; event("apbh_off"); }
void clk_put(struct clk *clk) { (void)clk; event("apbh_put"); }

void local_irq_save_mock(void)
{
    event("irq_save");
    /* Work that arrives after the flash hold, with no thread left to run. */
    if (fault_value("late-ubi") >= 0)
        ubi->state = fault_value("late-ubi");
    if (fault_value("late-ubifs") >= 0)
        ubifs->state = fault_value("late-ubifs");
    if (fault_value("late-apbh") >= 0)
        bank_apbh[APBH_SEMA_WORD(fault_value("late-apbh"))] = 1U << 16;
    if (fault("worker-lost-late"))
        strcpy(ubi->comm, "gone");
}
void local_irq_restore_mock(void) { event("irq_restore"); }

#ifdef SP16_DJS1000
struct new_utsname *utsname(void)
{
    static struct new_utsname u = { UTS_RELEASE };

    if (fault("other-release"))
        strcpy(u.release, "3.0.101-other");
    return &u;
}
#endif

void sp16_test_record(const char *ev) { event(ev); }
/* The barrier right before the trampoline: the handoff got to the jump. */
void sp16_test_on_isb(void) { longjmp(out, 1); }
static unsigned long relaxes;

/* Register polls give up, so no run comes near this. */
void sp16_test_on_cpu_relax(void)
{
    if (++relaxes > 100000UL)
        longjmp(out, 2);
}

static void mock_flush(void) { event("flush"); }
static void mock_setup_mm(char mode) { (void)mode; event("setup_mm"); }

unsigned long kallsyms_lookup_name(const char *n)
{
    if (strcmp(n, "setup_mm_for_reboot") == 0)
        return (unsigned long)mock_setup_mm;
    return strcmp(n, "v7_flush_kern_cache_all") == 0 ? (unsigned long)mock_flush : 0UL;
}

static int pages, heaps;
/* Only what the handoff itself allocates is counted. */
static int counting, page_calls, heap_calls;

/*
 * The loader works out a page's physical address from where it is mapped, so
 * every page comes from a fixed place. A host heap address could land in the
 * new kernel's way by chance and add a move.
 */
#define VA_OF(phys) ((phys) + SP16_STOCK_PAGE_OFFSET - SP16_STOCK_PHYS_OFFSET)
/* A page whose physical address lies where the new kernel will be written. */
#define IN_THE_WAY VA_OF(0x12000000UL)
/* The pages clear of it and of ramoops. None is used twice. */
#define CLEAR_PAGES VA_OF(0x30000000UL)
#define CLEAR_COUNT 1024UL

static void *map_at(unsigned long at, size_t size)
{
    void *p = mmap((void *)at, size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);

    if (p != (void *)at)
        exit(3);
    return p;
}

/* The pages in the order they were handed out, for reading the tree back. */
static uint8_t *handed[CLEAR_COUNT];
static size_t handed_count;

static void *clear_pages(unsigned long count)
{
    static unsigned long used;
    static char *arena;

    if (!arena)
        arena = map_at(CLEAR_PAGES, CLEAR_COUNT * PAGE_SIZE);
    /* A page is left between allocations, so none runs into the next. */
    if (count + 1UL > CLEAR_COUNT - used)
        exit(4);
    used += count + 1UL;
    handed[handed_count++] = (uint8_t *)arena + (used - count - 1UL) * PAGE_SIZE;
    return handed[handed_count - 1];
}

static void *in_the_way(const void *content)
{
    void *p = map_at(IN_THE_WAY, PAGE_SIZE);

    if (content)
        memcpy(p, content, PAGE_SIZE);
    return p;
}

/* Every shutdown result word in what the next kernel is handed. */
static void print_quiesce_words(void)
{
    static uint8_t all[CLEAR_COUNT * PAGE_SIZE];
    size_t i, length = handed_count * PAGE_SIZE;

    for (i = 0; i < handed_count; i++)
        memcpy(all + i * PAGE_SIZE, handed[i], PAGE_SIZE);
    for (i = 0; i + 24U <= length; i++) {
        if (memcmp(all + i, "sp16_quiesce=", 13U) != 0)
            continue;
        printf("QW %lu %.10s %s\n", (unsigned long)((i + 15U) % PAGE_SIZE),
               (const char *)all + i + 13U, all[i + 23U] ? "more" : "end");
    }
}

void *vmalloc(size_t s)
{
    void *p;

    if (counting && ++heap_calls == fault_value("vmalloc-fails"))
        return NULL;
    p = malloc(s);
    heaps += p != NULL;
    return p;
}

void vfree(const void *p)
{
    heaps -= p != NULL;
    free((void *)p);
}

unsigned long mock_get_free_pages(unsigned int g, unsigned int o)
{
    void *p;

    (void)g;
    page_calls += counting;
    if (counting && page_calls == fault_value("alloc-fails"))
        return 0UL;
    if (counting && page_calls == fault_value("alloc-in-the-way")) {
        pages++;
        return (unsigned long)in_the_way(NULL);
    }
    p = clear_pages(1UL << o);
    pages++;
    return (unsigned long)p;
}

void mock_free_pages(unsigned long va, unsigned int o)
{
    (void)va;
    (void)o;
    pages--;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = v & 0xffU;
    p[1] = (v >> 8) & 0xffU;
    p[2] = (v >> 16) & 0xffU;
    p[3] = (v >> 24) & 0xffU;
}

/*ZIMAGE_HEADER*/

static uint8_t file_bytes[4096];
static struct inode file_inode = { 1U };
static struct dentry file_dentry = { &file_inode };
/* The loader only reads an image from tmpfs. */
static struct super_block tmpfs = { TMPFS_MAGIC };
static struct vfsmount tmpfs_mount = { &tmpfs };
static struct file the_file = { { &file_dentry, &tmpfs_mount }, NULL };

struct file *filp_open(const char *p, int f, int m)
{
    (void)p; (void)f; (void)m;
    return fault("readable-image") ? &the_file : NULL;
}

loff_t i_size_read(const struct inode *i) { (void)i; return sizeof(file_bytes); }

ssize_t vfs_read(struct file *f, char *b, size_t c, loff_t *p)
{
    (void)f;
    memcpy(b, file_bytes + *p, c);
    *p += (loff_t)c;
    return (ssize_t)c;
}

/* A staged page is moved to where it has to be moved away again. */
static void stage_in_the_way(struct sp16_payload_buf *buf)
{
    buf->pages[0] = in_the_way(buf->pages[0]);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = (v >> 16) & 0xffU;
    p[2] = (v >> 8) & 0xffU;
    p[3] = v & 0xffU;
}

/* The smallest tree. The unpatchable one says its structure runs into its strings. */
static int stage_dtb(int unpatchable)
{
    static uint8_t tree[12288];
    /* A root property of this many bytes moves what is added after it. */
    uint32_t pad = fault_value("dtb-pad") >= 0 ? (uint32_t)fault_value("dtb-pad") & ~3U : 0U;
    uint32_t prop = pad ? 12U + pad : 0U;
    uint32_t size = 76U + prop;

    put_be32(tree, SP16_FDT_MAGIC);
    put_be32(tree + 4, size);
    put_be32(tree + 8, 56U);
    put_be32(tree + 12, 72U + prop);
    put_be32(tree + 16, 40U);
    put_be32(tree + 20, 17U);
    put_be32(tree + 24, 16U);
    put_be32(tree + 32, 4U);
    put_be32(tree + 36, unpatchable ? 20U : 16U + prop);
    put_be32(tree + 56, 1U);
    if (pad) {
        put_be32(tree + 64, 3U);
        put_be32(tree + 68, pad);
    }
    put_be32(tree + 64 + prop, 2U);
    put_be32(tree + 68 + prop, 9U);
    if (pad)
        memcpy(tree + 72 + prop, "pad", 4U);
    return sp16_pack_buffer_pages(&g_state.dtb, tree, size);
}

/* Releasing with nothing held, and only once for one hold. */
static int nand_hold_twice(void)
{
    int first, second;

    g_mmio.apbh = bank_apbh;
    ubi_devices = 1U;
    events[0] = '\0';
    sp16_nand_release();
    printf("EMPTY%s\n", events);
    first = sp16_nand_hold();
    sp16_nand_release();
    sp16_nand_release();
    second = sp16_nand_hold();
    sp16_nand_release();
    printf("TWICE %d %d %d%s\n", first, second, held_refs(), events);
    return 0;
}

/* The arming helper on its own: status and register writes per request. */
static int arm_helper(void)
{
    static const uint32_t seconds[] = { 0U, 9U, 10U, 128U, 129U };
    size_t i;
    int mapping;

    for (mapping = 1; mapping >= 0; mapping--) {
        for (i = 0; i < ARRAY_SIZE(seconds); i++) {
            int rc;

            bank_wdog[0] = 0x0030U;
            events[0] = '\0';
            g_mmio.wdog = mapping ? (void *)bank_wdog : NULL;
            rc = sp16_arm_imx2_wdt(seconds[i]);
            printf("ARM %d %u %d%s\n", mapping, (unsigned int)seconds[i], rc, events);
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    static uint8_t image[4096];
    static uint8_t initrd[4096];
    int rc, staged, staged_heaps, loaded, leaked;
    loff_t at = 0;

    faults = argv + 1;
    fault_count = argc - 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (fault("arm-helper"))
        return arm_helper();
    if (fault("hold-twice"))
        return nand_hold_twice();
    screen_info.var.xres = SP16_FB0_WIDTH;
    screen_info.var.yres = SP16_FB0_HEIGHT;
    screen_info.var.bits_per_pixel = SP16_FB0_BPP;
    screen_info.fix.line_length = SP16_FB0_STRIDE;
    screen_info.fix.smem_start = 0x18000000UL;
    screen_info.fix.smem_len = 0x100000U;
    screen_info.screen_base = screen;
    registered_fb[0] = &screen_info;
    if (fault("no-screen"))
        num_registered_fb = 0;
    if (fault("panned"))
        screen_info.var.yoffset = SP16_FB0_HEIGHT;
    if (fault_value("bands") >= 0)
        bands = (unsigned int)fault_value("bands");

    if (fault("bad-option"))
        wdt_timeout_sec = 9U;
    if (fault("image-path") || fault("readable-image"))
        image_path = "/tmp/zImage";
    if (fault("readable-image")) {
        make_zimage_header(file_bytes, 0x00800000U, 0x00100000U, 0x8000U);
        running_unit();
        if (setjmp(out) == 1) {
            printf("\nJUMPED%s\n", events);
            return 0;
        }
    }
    loaded = sp16_kexec_ram_init();
    if (fault("init-only")) {
        printf("INIT %d %d%s\n", loaded, mapped, events);
        return 0;
    }
    if (loaded != 0)
        return 2;
    events[0] = '\0';
    if (fault_value("cmdline-length") >= 0) {
        memset(g_state.cmdline, 'a', (size_t)fault_value("cmdline-length"));
        g_state.cmdline[fault_value("cmdline-length")] = '\0';
    }
    if (fault("user-word"))
        strcpy(g_state.cmdline, "a=1 sp16_quiesce=0x00000000 b=2 sp16_quiesce=0xffffffff");
    if (fault_value("timeout") >= 0)
        wdt_timeout_sec = (unsigned int)fault_value("timeout");
    if (fault("probe"))
        ramoops_probe = 1U;
    mutex_init(&g_state.lock);
    make_zimage_header(image, 0x00800000U, 0x00100000U, 0x8000U);
    if (sp16_pack_buffer_pages(&g_state.image, image, sizeof(image)) != 0)
        return 2;
    if ((fault("dtb") || fault("dtb-unpatchable")) && stage_dtb(fault("dtb-unpatchable")) != 0)
        return 2;
    if (fault("initrd") && sp16_pack_buffer_pages(&g_state.initrd, initrd, sizeof(initrd)) != 0)
        return 2;
    if (fault("image-in-the-way"))
        stage_in_the_way(&g_state.image);
    if (fault("initrd-in-the-way"))
        stage_in_the_way(&g_state.initrd);
    running_unit();
    /* What the trigger itself turns away. */
    if (fault("no-image"))
        sp16_payload_free(&g_state.image);
    g_state.booting = fault("booting");
    g_state.staging_active = fault("staging");
    g_state.lock.v = fault("lock-held");
    staged = pages;
    staged_heaps = heaps;
    counting = 1;

    switch (setjmp(out)) {
    case 0:
        /* The boot trigger is one of the loader's own two callers. */
        rc = fault("boot") ? (int)sp16_proc_boot_write(NULL, fault("command-0") ? "0" : "1", 1, &at)
                           : sp16_kexec_execute_handoff();
        break;
    case 1:
        rc = 0x7FFF;
        print_quiesce_words();
        break;
    default:
        rc = -9999; /* a poll that never gives up */
        break;
    }
    leaked = rc == 0x7FFF ? 0 : (pages - staged) + (heaps - staged_heaps);
    /* Only a handoff that reached the jump keeps the flash and its clock. */
    if (held_refs() != (rc == 0x7FFF ? 1 : 0) || apbh_clocked != (rc == 0x7FFF ? 1 : 0))
        event("FLASH_HOLD_WRONG");
    if (rc != 0x7FFF && (fb_locked || g_state.booting != fault("booting")))
        event("STATE_KEPT");
    /* The trigger gives back its own lock and only its own. */
    if (rc != 0x7FFF && g_state.lock.v != fault("lock-held"))
        event("LOCK_WRONG");
    if (rcu_depth)
        event("RCU_HELD");
    printf("\nAMBER %lu\nBOOTARGS %s", amber_pixels, g_state.bootargs);
    printf("\nWAITED %lu\nREADS %lu", waited, register_reads);
    printf("\nRESULT %d %d %d %lu%s\n", rc, mapped, leaked, relaxes, events);
    return 0;
}
"""

MAPPED = ("ccm", "fec0", "usb", "sdma", "gpc", "gpt1", "scu", "gicd", "pl310", "src", "anatop", "wdog", "apbh",
          "usdhc1", "usdhc2", "usdhc3", "usdhc4")
# The loader samples the screen first, then holds it through the handoff.
SCREEN = ["fb_lock", "fb_unlock", "fb_lock"]
# The DMA clock stays on for the last look before the jump.
CLOCK_ON = ["apbh_get", "apbh_on"]
HOLD = ["mtd_get0", "nand_suspend0"] + CLOCK_ON
RESUME = ["nand_resume0", "mtd_put0"]
FLASH = ["apbh_off", "apbh_put"] + RESUME
# WCR 0x0030 armed for 60 s: WT first with WDE clear, then WDE, then service.
ARMED = ["wdog+0=7730", "wdog+0=7734", "wdog+2=5555", "wdog+2=aaaa"]
ARM = "timeout-60"
MARKER = ["map:ramoops", "marker", "unmap:ramoops"]
# Interrupts off for good, the controllers stopped, the caches flushed, the jump.
SHUTDOWN = ["irq_off", "fiq_off", "first_stop", "setup_mm", "flush", "outer_flush", "outer_disable", "dsb", "isb"]
SLEEP = "sleep100"


def maps(*missing: str) -> list[str]:
    """The register mapping, with a refusal in place of each block that fails."""
    return ["refused" if name in missing else f"map:{name}" for name in MAPPED]


def unmaps(*missing: str) -> list[str]:
    return [f"unmap:{name}" for name in reversed(MAPPED) if name not in missing]


def jump(*, armed: bool = False, missing: tuple[str, ...] = (), hold: list[str] = HOLD,
         marker: list[str] = []) -> list[str]:
    """Every step of a handoff that reaches the jump."""
    return (SCREEN + maps(*missing) + hold + marker + ["handoff", "irq_save"]
            + (ARMED if armed else []) + SHUTDOWN)


class Outcome:
    def __init__(self, stdout: str) -> None:
        lines = stdout.splitlines()
        fields = lines[-1].split()
        assert fields[0] == "RESULT", stdout
        self.rc, self.mapped, self.leaked, self.relaxes = map(int, fields[1:5])
        self.events = fields[5:]
        # The card hosts may be given back in either order among themselves.
        given_back = [i for i, e in enumerate(self.events) if e.startswith("unmap:usdhc")]
        for i, event in zip(given_back, sorted((self.events[i] for i in given_back), reverse=True)):
            self.events[i] = event
        self.log = [line[4:] for line in lines if line.startswith("LOG ")]
        self.writes = [tuple(line.split()[1:]) for line in lines if line.startswith("W ")]
        self.amber = next(int(line[6:]) for line in lines if line.startswith("AMBER "))
        self.bootargs = next(line[9:] for line in lines if line.startswith("BOOTARGS "))
        self.waited = next((int(line.split()[1]) for line in lines if line.startswith("WAITED ")), 0)
        self.reads = next((int(line.split()[1]) for line in lines if line.startswith("READS ")), 0)
        # (place of the digits in their page, value, whether the command line goes on)
        self.words = [(int(f[1]), f[2], f[3]) for f in (line.split() for line in lines) if f[:1] == ["QW"]]


def refused_steps(log: list[str]) -> list[str]:
    return [line for line in log if line.startswith("kexec_ram: refused while")]


def build(sandbox: Path, name: str, defines: list[str], trampoline: str = wave2.MOCK_TRAMP_S) -> Path:
    include = sandbox / "mock_inc"
    for header, body in HEADERS.items():
        path = include / header
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body if body.startswith("#ifndef") else "#pragma once\n" + body,
                        encoding="utf-8", newline="\n")
    tramp = sandbox / f"{name}_tramp.S"
    tramp.write_text(trampoline, encoding="utf-8", newline="\n")
    source = sandbox / f"{name}.c"
    source.write_text(HARNESS_C.replace("/*ZIMAGE_HEADER*/", wave2.ZIMAGE_HEADER_C),
                      encoding="ascii", newline="\n")
    binary = sandbox / name
    posix = wave2.POSIX.to_posix
    built = wave2.POSIX.run(
        ["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
         *defines, f"-I{posix(include)}", f"-I{posix(wave2.LOADER_DIR)}",
         f"-I{posix(wave2.STUB_DIR)}", posix(wave2.LOADER_DIR / "kexec_validate.c"),
         posix(tramp), posix(source), "-o", posix(binary)],
        cwd=sandbox,
    )
    if built.returncode:
        raise AssertionError(built.stdout + built.stderr)
    return binary


class HandoffCases:
    """Cases that hold for every build. The classes below name the build."""

    DEFINES: list[str] = []

    @classmethod
    def setUpClass(cls) -> None:
        cls.sandbox = Path(tempfile.mkdtemp(prefix="sp16_loader_handoff_"))
        cls.addClassCleanup(shutil.rmtree, cls.sandbox, ignore_errors=True)
        cls.binary = build(cls.sandbox, "loader", cls.DEFINES)

    def run_harness(self, *faults: str, binary: Path | None = None) -> str:
        proc = wave2.POSIX.run([wave2.POSIX.to_posix(binary or self.binary), *faults], cwd=self.sandbox)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        return proc.stdout

    def handoff(self, *faults: str, binary: Path | None = None) -> Outcome:
        """Run one handoff. Whatever fails, nothing may stay mapped or allocated."""
        outcome = Outcome(self.run_harness(*faults, binary=binary))
        self.assertEqual(outcome.leaked, 0, "pages were kept")
        if outcome.rc != REACHED_JUMP:
            self.assertEqual(outcome.mapped, 0, "registers stayed mapped")
            self.assertEqual(outcome.writes, [], "a controller was stopped before a refusal")
        return outcome

    def assert_jumps(self, faults: tuple[str, ...], events: list[str]) -> Outcome:
        outcome = self.handoff(*faults)
        self.assertEqual((outcome.rc, outcome.events), (REACHED_JUMP, events), outcome.log)
        return outcome

    def assert_refused(self, faults: tuple[str, ...], rc: int, events: list[str], reason: str) -> None:
        """A refusal says why. The watchdog is asked for, so a write would show."""
        outcome = self.handoff(ARM, *faults)
        self.assertEqual((outcome.rc, outcome.events), (rc, events), outcome.log)
        refusals = [line for line in outcome.log if line.startswith("kexec_ram: refused")]
        self.assertEqual(len(refusals), 1, outcome.log)
        self.assertIn(reason, refusals[0])

    def assert_hold_refused(self, faults: tuple[str, ...], rc: int, steps: list[str], reason: str) -> None:
        """A flash that does not stop ends the handoff before the handoff message."""
        self.assert_refused(faults, rc, SCREEN + maps() + steps + unmaps() + ["fb_unlock"], reason)

    def assert_last_check_refused(self, faults: tuple[str, ...], rc: int, reason: str) -> None:
        """A refusal with interrupts masked restores them before the flash resumes."""
        self.assert_refused(faults, rc, SCREEN + maps() + HOLD
                            + ["handoff", "irq_save", "refused", "irq_restore"]
                            + FLASH + unmaps() + ["fb_unlock"], reason)

    def test_the_handoff_runs_its_steps_in_order(self) -> None:
        # Without a timeout the watchdog is left alone.
        self.assert_jumps((), jump())
        self.assert_jumps((ARM,), jump(armed=True))
        self.assert_jumps((ARM, "probe"), jump(armed=True, marker=MARKER))
        self.assert_jumps((ARM, "probe", "no-ramoops"), jump(armed=True, marker=["warn"]))

    def test_bands_0_paints_nothing_and_still_pans_and_names_the_screen(self) -> None:
        # The trampoline gets the framebuffer's address only to paint its band.
        for faults, amber, painted_at in (((), 64000, "0x18000000"), (("bands-0",), 0, "0x00000000")):
            with self.subTest(faults=faults):
                outcome = self.handoff("panned", *faults)
                self.assertEqual(outcome.rc, REACHED_JUMP, outcome.log)
                self.assertEqual(outcome.amber, amber)
                self.assertIn("pan:0,0", outcome.events)
                self.assertIn("sp16_fb_paddr=0x18000000", outcome.bootargs)
                handoff = [line for line in outcome.log if line.startswith("kexec_ram: handoff")]
                self.assertTrue(handoff[0].endswith(f" fb={painted_at}"), handoff)

    def test_both_usb_controllers_and_the_other_dma_engines_are_stopped(self) -> None:
        writes = self.handoff().writes
        for controller in (0x000, 0x200):
            with self.subTest(controller=controller):
                interrupts = ("usb", f"{controller + 0x148:03x}", "00000000")
                command = ("usb", f"{controller + 0x140:03x}", "00080000")
                self.assertLess(writes.index(interrupts), writes.index(command))
        self.assertIn(("fec0", "024", "00000001"), writes)
        self.assertIn(("sdma", "024", "00000001"), writes)

    def test_a_gated_controller_is_left_alone(self) -> None:
        outcome = self.handoff("gates-off")
        self.assertEqual(outcome.rc, REACHED_JUMP)
        self.assertEqual({w[0] for w in outcome.writes} & {"fec0", "usb", "sdma", "gpt1"}, set())

    def test_a_controller_that_never_reports_stopped_does_not_block_the_jump(self) -> None:
        answering = self.handoff(ARM)
        # Each controller has its own limit, in microseconds.
        for name, limit in (("h1-no-halt", 4000), ("fec-stuck", 1000), ("sdma-stuck", 1000),
                            ("usdhc-busy-1", 100000)):
            with self.subTest(name):
                stuck = self.assert_jumps((ARM, name), jump(armed=True))
                self.assertEqual((stuck.relaxes, stuck.waited - answering.waited, stuck.writes),
                                 (0, limit, answering.writes))

    def mask(self, *faults: str) -> str:
        """The result word the next kernel reads."""
        outcome = self.handoff("dtb", *faults)
        self.assertEqual(outcome.rc, REACHED_JUMP, outcome.log)
        self.assertNotIn("GATED_ACCESS", outcome.events)
        self.assertEqual([e for e in outcome.events if e.startswith("UNKNOWN_MAP")], [])
        self.assertEqual([w[1:] for w in outcome.words], [("0x" + outcome.words[0][1][2:], "end")], outcome.words)
        return outcome.words[0][1]

    def test_every_part_that_stops_leaves_an_empty_result(self) -> None:
        for faults in ((), ("otg-host",), ("otg-primed-only",), ("pu-on",), (ARM, "initrd"),
                       ("initrd", "alloc-in-the-way-2")):
            with self.subTest(faults=faults):
                self.assertEqual(self.mask(*faults), "0x00000000")

    def test_a_result_that_crosses_a_page_is_filled_in_on_both(self) -> None:
        base = 4000
        # The command line's length decides how the eight digits are split.
        for length in (1, 2, 3, 4):
            line = f"cmdline-length-{length}"
            first = self.handoff("dtb", line, f"dtb-pad-{base}").words[0][0]
            # The tree only grows by words, so one place in four is in reach.
            split = 4092 + first % 4
            pad = base + (split - first) % 4096
            with self.subTest(before=4096 - split):
                outcome = self.handoff("dtb", line, f"dtb-pad-{pad}", "h1-no-halt", "sdma-channel-stuck")
                self.assertEqual(outcome.words, [(split, "0x0000000a", "end")])

    def test_one_stuck_part_gives_only_its_own_bit(self) -> None:
        cases = (
            (("fec-stuck",), 0x01),
            (("h1-no-halt",), 0x02),
            (("h1-run-stuck",), 0x02),
            (("otg-stat-stuck",), 0x04),
            (("otg-flush-stuck",), 0x04),
            (("otg-run-stuck",), 0x04),
            (("otg-host", "otg-no-halt"), 0x04),
            (("sdma-channel-stuck",), 0x08),
            (("sdma-stuck",), 0x08),
            (("usdhc-busy-0", "data-line-2"), 0x10),
            (("usdhc-busy-1", "data-line-256"), 0x10),
            (("usdhc-busy-2", "data-line-512"), 0x10),
            (("usdhc-busy-3",), 0x10),
            (("pu-on", "gpu-clock"), 0x20),
            (("pu-on", "openvg-clock"), 0x20),
            (("pu-on", "vpu-clock"), 0x20),
        )
        for faults, bit in cases:
            with self.subTest(faults=faults):
                self.assertEqual(self.mask(*faults), f"0x{bit:08x}")

    def test_parts_that_are_off_or_unused_are_not_reported(self) -> None:
        for faults in (
            ("no-link",),
            ("fec-off", "no-link"),
            ("h1-unused", "h1-no-halt"),
            ("otg-unused", "otg-no-halt", "otg-stat-stuck"),
            ("otg-idle", "otg-flush-stuck"),
            ("gates-off", "fec-stuck", "sdma-stuck", "sdma-channel-stuck", "h1-no-halt", "usdhc-busy-0"),
            ("usdhc-off-3", "usdhc-busy-2"),
            # The graphics clocks run but their supply is off.
            ("gpu-clock", "openvg-clock", "vpu-clock"),
        ):
            with self.subTest(faults=faults):
                self.assertEqual(self.mask(*faults), "0x00000000")

    def test_only_a_device_with_endpoints_in_use_is_flushed(self) -> None:
        flush = ("usb", "1b4", "ffffffff")
        for faults, flushed in (((), True), (("otg-primed-only",), True), (("otg-idle",), False),
                                (("otg-host",), False), (("otg-unused",), False)):
            with self.subTest(faults=faults):
                self.assertEqual(flush in self.handoff(*faults).writes, flushed)

    def test_the_card_hosts_are_only_read(self) -> None:
        for faults in ((), ("usdhc-busy-0",)):
            with self.subTest(faults=faults):
                writes = self.handoff(*faults).writes
                self.assertEqual([w for w in writes if w[0].startswith("usdhc")], [])

    def test_sdma_channels_are_stopped_before_its_reset(self) -> None:
        writes = self.handoff().writes
        self.assertLess(writes.index(("sdma", "008", "ffffffff")), writes.index(("sdma", "024", "00000001")))

    def test_a_full_command_line_goes_on_without_the_result_word(self) -> None:
        # The last word only just fits, then does not fit by one byte.
        room = self.handoff("dtb", "cmdline-length-900")
        longest = 900
        while longest < 1023:
            outcome = self.handoff("dtb", f"cmdline-length-{longest + 1}")
            if not outcome.words:
                break
            longest += 1
            room = outcome
        self.assertEqual([w[1:] for w in room.words], [("0x00000000", "end")])
        full = self.handoff("dtb", f"cmdline-length-{longest + 1}", "h1-no-halt")
        self.assertEqual((full.rc, full.words), (REACHED_JUMP, []), full.log)
        self.assertEqual([line for line in full.log if "no room" in line],
                         ["kexec_ram: no room on the command line for the shutdown result"])
        self.assertIn(("sdma", "024", "00000001"), full.writes)

    def test_a_result_word_the_user_gave_is_not_the_one_filled_in(self) -> None:
        outcome = self.handoff("dtb", "user-word", "h1-no-halt")
        self.assertEqual([w[1:] for w in outcome.words],
                         [("0x00000000", "more"), ("0xffffffff", "more"), ("0x00000002", "end")])

    def test_a_register_block_that_does_not_map_refuses_the_handoff(self) -> None:
        labels = {"scu": "SCU/GICC", "wdog": "WDOG1"}
        for name in MAPPED:
            with self.subTest(name):
                outcome = self.handoff("boot", ARM, f"no-{name}")
                # No flash hold and no interrupts off, and everything mapped is given back.
                self.assertEqual((outcome.rc, outcome.events, outcome.reads),
                                 (-ENOMEM, SCREEN + maps(name) + unmaps(name) + ["fb_unlock", "refused"], 0),
                                 outcome.log)
                label = labels.get(name, name.rstrip("1234") if name.startswith("usdhc") else name).upper()
                missing, step = [line for line in outcome.log if line.startswith("kexec_ram: refused")]
                self.assertTrue(missing.startswith(f"kexec_ram: refused, no {label} registers (0x"), missing)
                self.assertEqual(step, f"kexec_ram: refused while mapping the controller registers ({-ENOMEM})")

    def test_a_second_cpu_refuses_before_anything_is_touched(self) -> None:
        self.assert_refused(("two-cpus",), -EBUSY, ["refused"], "2 CPUs online")

    def assert_step_logged(self, faults: tuple[str, ...], step: str, rc: int,
                           binary: Path | None = None) -> Outcome:
        """A refused boot trigger names the step and the error in one line."""
        outcome = self.handoff("boot", *faults, binary=binary)
        self.assertEqual(outcome.rc, rc, outcome.log)
        self.assertEqual(refused_steps(outcome.log), [f"kexec_ram: refused while {step} ({rc})"], outcome.log)
        return outcome

    def test_a_framebuffer_that_cannot_be_held_refuses(self) -> None:
        for fault, step in (("fb-lock-fails-1", "locking the framebuffer"),
                            ("fb-lock-fails-2", "locking the framebuffer"),
                            ("screen-moved", "checking the framebuffer again")):
            with self.subTest(fault):
                self.assert_step_logged((ARM, fault), step, -EBUSY)

    def test_every_allocation_that_fails_names_its_step(self) -> None:
        # The harness fails the Nth allocation the handoff makes itself.
        for faults, step in (
            (("dtb", "vmalloc-fails-1"), "allocating the DTB copy"),
            (("dtb", "vmalloc-fails-2"), "storing the patched DTB"),
            (("dtb", "alloc-fails-1"), "storing the patched DTB"),
            (("image-in-the-way", "alloc-fails-1"), "moving the image pages"),
            (("dtb", "image-in-the-way", "alloc-fails-2"), "moving the image pages"),
            (("dtb", "alloc-in-the-way-1", "alloc-fails-2"), "moving the DTB pages"),
            (("dtb", "initrd", "initrd-in-the-way", "alloc-fails-2"), "moving the initrd pages"),
            (("initrd", "initrd-in-the-way", "alloc-fails-1"), "moving the initrd pages"),
            (("alloc-fails-1",), "allocating the trampoline page"),
            (("alloc-fails-2",), "allocating the arguments page"),
            (("alloc-fails-3",), "allocating the chunk list"),
            (("dtb", "alloc-fails-2"), "allocating the trampoline page"),
            (("dtb", "alloc-fails-3"), "allocating the arguments page"),
            (("dtb", "alloc-fails-4"), "allocating the chunk list"),
        ):
            with self.subTest(faults=faults):
                self.assert_step_logged(faults, step, -ENOMEM)

    def test_a_dtb_that_cannot_be_patched_names_its_step(self) -> None:
        self.assert_step_logged(("dtb-unpatchable",), "patching the DTB", -EINVAL)

    def test_a_request_the_trigger_turns_away_logs_one_line(self) -> None:
        checking = "kexec_ram: refused while checking the boot request"
        for fault, rc, line in (("two-cpus", -EBUSY, f"{checking} ({-EBUSY})"),
                                ("booting", -EBUSY, f"{checking} ({-EBUSY})"),
                                ("staging", -EBUSY, f"{checking} ({-EBUSY})"),
                                ("no-image", -ENOENT, f"{checking} ({-ENOENT})"),
                                ("command-0", -EINVAL, f"{checking} ({-EINVAL})"),
                                ("lock-held", -EBUSY, "kexec_ram: refused, the loader is busy")):
            with self.subTest(fault):
                outcome = self.handoff("boot", ARM, fault)
                # Each build also has a line of its own from loading the module.
                log = [text for text in outcome.log if "refused" in text]
                self.assertEqual((outcome.rc, outcome.events, log), (rc, ["refused"], [line]))

    def test_a_trampoline_of_a_wrong_size_names_its_step(self) -> None:
        sixteen = "    .byte 0, 0, 0, 0, 0, 0, 0, 0\n" * 2
        assert sixteen in wave2.MOCK_TRAMP_S
        for name, body in (("empty_tramp", ""), ("long_tramp", "    .space 4097\n")):
            with self.subTest(name):
                binary = build(self.sandbox, name, self.DEFINES, wave2.MOCK_TRAMP_S.replace(sixteen, body))
                self.assert_step_logged((), "checking the trampoline size", -EINVAL, binary=binary)

    def test_a_refused_option_at_the_trigger_names_its_step(self) -> None:
        self.assert_step_logged(("timeout-9",), "checking the image and layout", -EINVAL)

    def test_a_handoff_that_reaches_the_jump_logs_no_refusal(self) -> None:
        for faults in ((), ("dtb", "initrd"), ("image-in-the-way",)):
            with self.subTest(faults=faults):
                outcome = self.handoff("boot", ARM, *faults)
                self.assertEqual(outcome.rc, REACHED_JUMP, outcome.log)
                self.assertEqual([line for line in outcome.log if "refused" in line], [], outcome.log)

    def test_without_a_screen_the_handoff_goes_on(self) -> None:
        self.assert_jumps(("no-screen",), jump()[len(SCREEN):])

    def test_an_invalid_watchdog_timeout_takes_nothing(self) -> None:
        for timeout in ("timeout-9", "timeout-129"):
            with self.subTest(timeout):
                outcome = self.handoff(timeout)
                self.assertEqual((outcome.rc, outcome.events), (-EINVAL, []))

    def test_the_arming_helper_writes_only_for_a_usable_request(self) -> None:
        results = {}
        for line in self.run_harness("arm-helper").splitlines():
            if line.startswith("ARM "):
                _, mapping, seconds, rc, *steps = line.split()
                results[int(mapping), int(seconds)] = (int(rc), [s for s in steps if s != "refused"])
        longest = [word.replace("77", "ff") for word in ARMED]
        shortest = [word.replace("77", "13") for word in ARMED]
        self.assertEqual(results, {
            (1, 0): (0, []), (1, 9): (-EINVAL, []), (1, 10): (0, shortest),
            (1, 128): (0, longest), (1, 129): (-EINVAL, []),
            (0, 0): (0, []), (0, 9): (-EINVAL, []), (0, 10): (-ENOMEM, []),
            (0, 128): (-ENOMEM, []), (0, 129): (-EINVAL, []),
        })

    def test_without_a_nand_that_can_suspend_there_is_no_handoff(self) -> None:
        reason = "no internal flash found"
        self.assert_hold_refused(("no-mtd",), -ENODEV, ["refused"], reason)
        self.assert_hold_refused(("no-nand",), -ENODEV,
                                 ["mtd_get0", "mtd_put0", "mtd_get1", "mtd_put1", "mtd_get2", "mtd_put2", "refused"],
                                 reason)
        self.assert_hold_refused(("nand-at-32",), -ENODEV, ["refused"], reason)

    def test_devices_that_are_not_the_nand_are_put_back(self) -> None:
        skipped = ["mtd_get0", "mtd_put0", "mtd_get1", "mtd_put1", "mtd_get2", "mtd_put2"]
        self.assert_jumps(("other-devices-first",),
                          jump(hold=skipped + ["mtd_get4", "nand_suspend4"] + CLOCK_ON))

    def test_the_last_scanned_device_can_be_the_nand(self) -> None:
        self.assert_jumps(("nand-at-31",), jump(hold=["mtd_get31", "nand_suspend31"] + CLOCK_ON))

    def test_a_flash_that_does_not_stop_is_given_back(self) -> None:
        self.assert_hold_refused(("suspend-fails",), -EBUSY, ["mtd_get0", "mtd_put0", "refused"],
                                 "did not suspend")
        suspended = ["mtd_get0", "nand_suspend0"]
        self.assert_hold_refused(("no-apbh-clock",), -EBUSY, suspended + ["refused"] + RESUME,
                                 "no flash DMA clock")
        self.assert_hold_refused(("apbh-clock-enable",), -EBUSY,
                                 suspended + ["apbh_get", "apbh_put", "refused"] + RESUME,
                                 "DMA clock did not start")

    def test_pending_work_on_any_flash_dma_channel_refuses(self) -> None:
        for channel in range(16):
            for bit in ((), ("lowest-bit",)):
                with self.subTest(channel=channel, bit=bit):
                    self.assert_hold_refused((f"apbh-busy-{channel}", *bit), -EBUSY,
                                             HOLD + ["refused"] + FLASH, f"channel {channel} pending")

    def test_other_semaphore_bits_and_channels_do_not_refuse(self) -> None:
        self.assert_jumps((ARM, "apbh-other-bits"), jump(armed=True))

    def test_releasing_the_flash_twice_or_unheld_does_nothing(self) -> None:
        lines = [line for line in self.run_harness("hold-twice").splitlines()
                 if line.startswith(("EMPTY", "TWICE"))]
        self.assertEqual(lines[0], "EMPTY")
        self.assertEqual(lines[1].split(), ["TWICE", "0", "0", "0"] + (HOLD + FLASH) * 2)

    def test_idle_flash_threads_and_other_busy_processes_are_not_waited_for(self) -> None:
        self.assert_jumps((ARM, "other-busy"), jump(armed=True))

    def test_a_flash_thread_with_work_refuses_before_the_flash_is_touched(self) -> None:
        for thread in ("ubi-busy", "ubifs-busy"):
            for state in (0, 2):
                with self.subTest(thread=thread, state=state):
                    self.assert_hold_refused((f"{thread}-{state}",), -EBUSY, [SLEEP] * 50 + ["refused"],
                                             f"flash threads not idle ({-EBUSY})")

    def test_a_flash_thread_that_finishes_in_time_is_waited_for(self) -> None:
        for sleeps in (1, 50):
            with self.subTest(sleeps=sleeps):
                self.assert_jumps((ARM, "ubifs-busy-0", f"idle-after-{sleeps}"),
                                  jump(armed=True, hold=[SLEEP] * sleeps + HOLD))
        self.assert_hold_refused(("ubifs-busy-0", "idle-after-51"), -EBUSY, [SLEEP] * 50 + ["refused"],
                                 "flash threads not idle")

    def test_without_one_worker_for_each_ubi_device_there_is_no_handoff_and_no_wait(self) -> None:
        for faults in (("no-ubi-worker",), ("devices-0",), ("devices-0", "no-ubi-worker"),
                       ("devices-2",), ("second-worker",),
                       # A missing worker is reported even while another is busy.
                       ("devices-2", "ubi-busy-0"), ("devices-2", "ubifs-busy-2")):
            with self.subTest(faults=faults):
                self.assert_hold_refused(faults, -ESRCH, ["refused"], f"flash threads not idle ({-ESRCH})")

    def test_a_refusal_for_the_worker_count_logs_both_numbers(self) -> None:
        log = self.handoff("devices-2").log
        self.assertIn("kexec_ram: 1 UBI threads, expected 2", log)

    def test_a_worker_for_each_of_two_devices_is_accepted_and_waited_for(self) -> None:
        two = ("devices-2", "second-worker")
        self.assert_jumps((ARM, *two), jump(armed=True))
        for state in (0, 2):
            with self.subTest(state=state):
                self.assert_hold_refused((*two, f"second-busy-{state}"), -EBUSY, [SLEEP] * 50 + ["refused"],
                                         "flash threads not idle")

    def test_a_missing_ubifs_thread_is_fine(self) -> None:
        self.assert_jumps((ARM, "no-ubifs-worker"), jump(armed=True))

    def test_flash_work_that_starts_during_the_suspend_gives_the_flash_back(self) -> None:
        for name, rc in (("worker-lost-at-suspend", -ESRCH), ("wakes-at-suspend", -EBUSY)):
            with self.subTest(name):
                self.assert_hold_refused((name,), rc, HOLD + ["refused"] + FLASH,
                                         f"flash threads not idle ({rc})")

    def test_flash_work_that_arrives_before_the_jump_unwinds_everything(self) -> None:
        for name, rc, reason in (
            ("late-ubi-0", -EBUSY, "flash threads not idle"),
            ("late-ubifs-2", -EBUSY, "flash threads not idle"),
            ("worker-lost-late", -ESRCH, "flash threads not idle"),
            ("late-apbh-0", -EBUSY, "channel 0 pending"),
            ("late-apbh-15", -EBUSY, "channel 15 pending"),
        ):
            with self.subTest(name):
                self.assert_last_check_refused((name,), rc, reason)


    def test_an_image_given_to_the_module_boots_without_a_refusal(self) -> None:
        lines = self.run_harness("readable-image").splitlines()
        self.assertEqual(lines[-1].split()[0], "JUMPED", lines)
        self.assertEqual([line for line in lines if "refused" in line], [], lines)

    def test_a_refusal_while_loading_the_module_names_its_step(self) -> None:
        # The image cannot be opened, so the read fails with what open returned.
        for fault, step, rc in (("bad-option", "checking the module options", -EINVAL),
                                ("image-path", "reading the kernel image", -ENOENT)):
            with self.subTest(fault):
                lines = self.run_harness("init-only", fault).splitlines()
                status = lines[-1].split()
                self.assertEqual((status[0], int(status[1]), int(status[2])), ("INIT", rc, 0))
                log = [line[4:] for line in lines if line.startswith("LOG ")]
                self.assertEqual(refused_steps(log), [f"kexec_ram: refused while {step} ({rc})"], log)


class TestLoaderHandoffSp16(HandoffCases, unittest.TestCase):
    def test_the_djs_build_writes_the_same_registers_in_the_same_order(self) -> None:
        djs = build(self.sandbox, "loader_djs", ["-DSP16_DJS1000"])
        for faults in ((), (ARM, "probe"), ("gates-off",), ("h1-no-halt",), ("no-screen",)):
            with self.subTest(faults=faults):
                sp16, other = self.handoff(*faults), self.handoff(*faults, binary=djs)
                self.assertEqual((other.rc, other.writes, other.events), (sp16.rc, sp16.writes, sp16.events))
                self.assertTrue(sp16.writes)


class TestLoaderHandoffDjs(HandoffCases, unittest.TestCase):
    DEFINES = ["-DSP16_DJS1000"]

    def test_the_module_refuses_another_release(self) -> None:
        lines = self.run_harness("init-only", "other-release").splitlines()
        status = lines[-1].split()
        self.assertEqual((status[0], int(status[1]), int(status[2])), ("INIT", -EINVAL, 0))
        self.assertLessEqual(set(status[3:]), {"refused"}, "something was touched")
        self.assertIn("refused, built for 3.0.101-mock", lines[0])


if __name__ == "__main__":
    unittest.main()
