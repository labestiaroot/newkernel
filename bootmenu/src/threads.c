/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [pretest] Thread roles, the role map, mlockall and the thread / scheduler readouts (see threads.h). */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#include "threads.h"

static char g_map[512];
static int g_off;

static const char *policy_name(int p) { return p == 1 ? "SCHED_FIFO" : p == 2 ? "SCHED_RR" : p == 3 ? "SCHED_BATCH" : p == 5 ? "SCHED_IDLE" : "SCHED_OTHER"; }

unsigned threads_parse_cores(const char *s)
{
    unsigned m = 0;
    while (*s && *s != ';' && !isspace((unsigned char)*s)) {
        char *e;
        long a = strtol(s, &e, 10), b;
        if (e == s || a < 0 || a > 31) return 0;
        b = a;
        s = e;
        if (*s == '-') { b = strtol(s + 1, &e, 10); if (e == s + 1 || b < a || b > 31) return 0; s = e; }
        for (; a <= b; a++) m |= 1u << a;
        if (*s == ',') s++;
        else if (*s && *s != ';' && !isspace((unsigned char)*s)) return 0;
    }
    return m;
}

void threads_format_cores(unsigned m, char *buf, int len)
{
    int i = 0, n = 0;
    buf[0] = 0;
    while (i < 32) {
        int j;
        if (!(m >> i & 1)) { i++; continue; }
        for (j = i; j + 1 < 32 && (m >> (j + 1) & 1); j++) {}
        n += snprintf(buf + n, n < len ? (size_t)(len - n) : 0, "%s%d", n ? "," : "", i);
        if (j > i) n += snprintf(buf + n, n < len ? (size_t)(len - n) : 0, "-%d", j);
        i = j + 1;
    }
    if (!m) snprintf(buf, (size_t)len, "-");
}

/* one entry "role=policy:value:cores" -> spec; 1 = ok */
static int parse_entry(const char *e, const char *end, char *role, int rlen, thread_spec_t *s)
{
    const char *eq = memchr(e, '=', (size_t)(end - e)), *p;
    char pol[8], tmp[64];
    int n;
    if (!eq || eq == e || eq - e >= rlen) return 0;
    memcpy(role, e, (size_t)(eq - e)); role[eq - e] = 0;
    n = (int)(end - eq - 1);
    if (n <= 0 || n >= (int)sizeof tmp) return 0;
    memcpy(tmp, eq + 1, (size_t)n); tmp[n] = 0;
    p = strchr(tmp, ':');
    if (!p || p - tmp >= (int)sizeof pol) return 0;
    memcpy(pol, tmp, (size_t)(p - tmp)); pol[p - tmp] = 0;
    if (!strcmp(pol, "other")) s->policy = 0;
    else if (!strcmp(pol, "fifo")) s->policy = 1;
    else if (!strcmp(pol, "rr")) s->policy = 2;
    else if (!strcmp(pol, "batch")) s->policy = 3;
    else return 0;
    {
        char *q;
        long v = strtol(p + 1, &q, 10);
        if (q == p + 1 || *q != ':') return 0;
        if (s->policy == 1 || s->policy == 2) { if (v < 1 || v > 99) return 0; }
        else if (v < -20 || v > 19) return 0;
        s->value = (int)v;
        s->cores = threads_parse_cores(q + 1);
        if (!s->cores) return 0;
    }
    return 1;
}

/* walk a map; for each entry call back. Returns -1 when an entry was malformed (others still taken). */
static int walk(const char *map, const char *want, thread_spec_t *out, int *found)
{
    const char *s = map;
    int bad = 0;
    while (s && *s) {
        const char *end;
        char role[32];
        thread_spec_t sp;
        while (*s == ';' || isspace((unsigned char)*s)) s++;
        if (!*s) break;
        for (end = s; *end && *end != ';' && !isspace((unsigned char)*end); end++) {}
        if (parse_entry(s, end, role, sizeof role, &sp)) { if (want && !strcmp(role, want)) { *out = sp; *found = 1; } }
        else bad = 1;
        s = end;
    }
    return bad ? -1 : 0;
}

int threads_parse_role(const char *map, const char *role, thread_spec_t *out)
{
    int found = 0;
    walk(THREADS_DEFAULT_MAP, role, out, &found);
    walk(THREADS_PLAT_MAP, role, out, &found);          /* [panelstab] platform defaults (src/threads.h) */
    if (map && *map && strcmp(map, "off")) walk(map, role, out, &found);
    return found;
}

int threads_configure(const char *map)
{
    int n = 0, found = 0;
    thread_spec_t dummy;
    const char *s;
    g_off = map && !strcmp(map, "off");
    snprintf(g_map, sizeof g_map, "%s", map && !g_off ? map : "");
    for (s = g_map; *s; s++) if (*s == '=') n++;
    if (walk(g_map, NULL, &dummy, &found) < 0) {
        fprintf(stderr, "[sp16-mod] app: threads: threadMap \"%s\" has a malformed entry (skipped; syntax role=fifo:80:1-3)\n", g_map);
        return -1;
    }
    fprintf(stderr, "[sp16-mod] app: threads: role map %s%s%s\n", g_off ? "OFF (threadMap=off: nothing changed, only logged)" : "defaults",
            n ? " + threadMap " : "", n ? g_map : "");
    return n;
}

unsigned threads_online(void)
{
    unsigned m = 0;
    FILE *f = fopen("/sys/devices/system/cpu/online", "r");
    if (f) {
        char b[64];
        if (fgets(b, sizeof b, f)) { b[strcspn(b, "\n")] = 0; m = threads_parse_cores(b); }
        fclose(f);
    }
    if (!m) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        if (n < 1) n = 1;
        if (n > 32) n = 32;
        m = n >= 32 ? 0xffffffffu : (1u << n) - 1;
    }
    return m;
}

static int my_tid(void)
{
#ifdef __linux__
    return (int)syscall(SYS_gettid);
#else
    return 0;
#endif
}

/* what the kernel says about the calling thread */
static void readback(char *buf, int len)
{
    struct sched_param sp;
    int pol = 0, nice;
    char cores[64] = "?";
    memset(&sp, 0, sizeof sp);
    pthread_getschedparam(pthread_self(), &pol, &sp);
    errno = 0;
#ifdef __linux__
    nice = getpriority(PRIO_PROCESS, (id_t)my_tid());
    {
        cpu_set_t cs;
        CPU_ZERO(&cs);
        if (pthread_getaffinity_np(pthread_self(), sizeof cs, &cs) == 0) {
            unsigned m = 0;
            int i;
            for (i = 0; i < 32; i++) if (CPU_ISSET(i, &cs)) m |= 1u << i;
            threads_format_cores(m, cores, sizeof cores);
        }
    }
#else
    nice = getpriority(PRIO_PROCESS, 0);
#endif
    {
        int raw = pol;
        pol = raw == SCHED_FIFO ? 1 : raw == SCHED_RR ? 2 : 0;
#ifdef SCHED_BATCH
        if (raw == SCHED_BATCH) pol = 3;
#endif
#ifdef SCHED_IDLE
        if (raw == SCHED_IDLE) pol = 5;
#endif
    }
    if (pol == 1 || pol == 2) snprintf(buf, (size_t)len, "%s %d, cores %s", policy_name(pol), sp.sched_priority, cores);
    else snprintf(buf, (size_t)len, "%s nice %d, cores %s", policy_name(pol), nice, cores);
}

int thread_role(const char *role)
{
    thread_spec_t s;
    char got[96], want[48], why[96] = "";
    int ok = 0;
    if (!threads_parse_role(g_off ? NULL : g_map, role, &s)) {
        readback(got, sizeof got);
        fprintf(stderr, "[sp16-mod] app: thread %s (tid %d): no such role, left as %s\n", role, my_tid(), got);
        return -1;
    }
#ifdef __linux__
    {   /* an unnamed thread (comm = the process name) is named after its role */
        char cur[17] = "", proc[17] = "";
        FILE *f = fopen("/proc/self/comm", "r");
        if (f) { if (fgets(proc, sizeof proc, f)) proc[strcspn(proc, "\n")] = 0; fclose(f); }
        prctl(PR_GET_NAME, cur, 0, 0, 0);
        if (!strcmp(cur, proc)) { char nm[16]; snprintf(nm, sizeof nm, "sp16-%s", role); prctl(PR_SET_NAME, nm, 0, 0, 0); }
    }
#endif
    threads_format_cores(s.cores, want, sizeof want);
    if (!g_off) {
        struct sched_param sp;
        int pol = s.policy == 1 ? SCHED_FIFO : s.policy == 2 ? SCHED_RR : SCHED_OTHER, e;
#ifdef SCHED_BATCH
        if (s.policy == 3) pol = SCHED_BATCH;
#endif
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = (s.policy == 1 || s.policy == 2) ? s.value : 0;
        if ((e = pthread_setschedparam(pthread_self(), pol, &sp)) != 0) { ok = -1; snprintf(why + strlen(why), sizeof why - strlen(why), " policy refused (%s)", strerror(e)); }
#ifdef __linux__
        if (s.policy == 0 || s.policy == 3) {
            if (setpriority(PRIO_PROCESS, (id_t)my_tid(), s.value) != 0) { ok = -1; snprintf(why + strlen(why), sizeof why - strlen(why), " nice refused (%s)", strerror(errno)); }
        }
        {
            unsigned online = threads_online(), m = s.cores & online;
            cpu_set_t cs;
            int i;
            if (!m) { m = online; snprintf(why + strlen(why), sizeof why - strlen(why), " cores %s not online: all online", want); }
            CPU_ZERO(&cs);
            for (i = 0; i < 32; i++) if (m >> i & 1) CPU_SET(i, &cs);
            if ((e = pthread_setaffinity_np(pthread_self(), sizeof cs, &cs)) != 0) {
                ok = -1;
                snprintf(why + strlen(why), sizeof why - strlen(why), " affinity refused (%s)", strerror(e));
            }
        }
#else
        snprintf(why + strlen(why), sizeof why - strlen(why), " (no affinity on this OS)");
#endif
    }
    readback(got, sizeof got);
    {   /* a role started again (a worker per job) logs only when its result changed */
        static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
        static struct { char role[16]; unsigned h; } seen[24];
        unsigned h = 5381;
        const char *c;
        int i, dup = 0;
        for (c = got; *c; c++) h = h * 33 + (unsigned char)*c;
        for (c = why; *c; c++) h = h * 33 + (unsigned char)*c;
        pthread_mutex_lock(&mx);
        for (i = 0; i < 24 && seen[i].role[0]; i++) if (!strncmp(seen[i].role, role, sizeof seen[i].role - 1)) { dup = seen[i].h == h; seen[i].h = h; break; }
        if (i < 24 && !seen[i].role[0]) { snprintf(seen[i].role, sizeof seen[i].role, "%s", role); seen[i].h = h; }
        pthread_mutex_unlock(&mx);
        if (dup) return g_off ? -1 : ok;
    }
    fprintf(stderr, "[sp16-mod] app: thread %s (tid %d): %s (asked %s %d cores %s)%s%s\n", role, my_tid(), got,
            s.policy == 1 ? "fifo" : s.policy == 2 ? "rr" : s.policy == 3 ? "batch" : "other", s.value, want,
            g_off ? " [threadMap=off: not applied]" : "", why);
    return g_off ? -1 : ok;
}

static int g_mlock_on = 1;                       /* [unitfix3] memLock != off */
static void status_fields(const char *path, char *out, int len, const char *const *keys, int nkeys)
{
    FILE *f = fopen(path, "r");
    char line[256];
    int n = 0;
    out[0] = 0;
    if (!f) { snprintf(out, (size_t)len, "n/a"); return; }
    while (fgets(line, sizeof line, f)) {
        int k;
        for (k = 0; k < nkeys; k++) {
            size_t kl = strlen(keys[k]);
            if (!strncmp(line, keys[k], kl) && line[kl] == ':') {
                char *v = line + kl + 1;
                while (*v == ' ' || *v == '\t') v++;
                v[strcspn(v, "\n")] = 0;
                n += snprintf(out + n, n < len ? (size_t)(len - n) : 0, "%s%s %s", n ? ", " : "", keys[k], v);
            }
        }
    }
    fclose(f);
}

int threads_mlock(const char *mode)
{
    static const char *const k[2] = { "VmLck", "VmRSS" };
    char before[96], after[96];
    int r = 0, flags;
    if (!mode || !strcmp(mode, "off")) { g_mlock_on = 0; fprintf(stderr, "[sp16-mod] app: mlock: off (memLock=off)\n"); return 0; }
    flags = !strcmp(mode, "current") ? MCL_CURRENT : MCL_CURRENT | MCL_FUTURE;
    status_fields("/proc/self/status", before, sizeof before, k, 2);
    if (mlockall(flags) != 0) r = -errno;
    status_fields("/proc/self/status", after, sizeof after, k, 2);
    fprintf(stderr, "[sp16-mod] app: mlock: mlockall(%s) %s%s; before %s; after %s\n", flags & MCL_FUTURE ? "MCL_CURRENT|MCL_FUTURE" : "MCL_CURRENT",
            r ? "REFUSED: " : "ok", r ? strerror(-r) : "", before, after);
    return r;
}

/* [unitfix3] Lock what was allocated after the start-up mlockall(MCL_CURRENT): sample data, voice / FX / bus buffers,
 * heap growth. Unit run 4: 150-250 minor faults per 10 s in the audio thread's slow blocks, steady over 20 min with no
 * new allocations - on this ARMv7 kernel the "young" bit is software-managed, so unlocked pages the reclaim scan aged
 * fault again on the next touch; locked pages sit on the unevictable list and are never aged. MCL_FUTURE is not used
 * (it would make every later thread's 8 MB stack resident): instead /proc/self/maps is walked and every anonymous
 * rw-p region is mlock()ed (which also populates it), except thread stacks (an rw-p region right above a <= 64 KB ---p
 * guard). Called after a project load and every 5 s by the monitor thread; only new or grown regions are locked.
 * Returns the bytes newly locked (0 = nothing new, < 0 = memLock off / failed). */
static int g_scan_blind;                         /* [audiopass] the census saw no anonymous region: use mlockall */
long threads_mlock_scan(const char *maps, int (*lockfn)(const void *, size_t))
{
    static struct { unsigned long a, b; } done[1024];
    static int nd;
    FILE *f;
    char line[512];
    unsigned long pa = 0, pb = 0, total = 0;
    char pperm[8] = "";
    int fails = 0;
    /* [audiopass] first-scan census (always logged once): the unit log of 2026-11-29 showed VmLck flat at the
     * mlockall value (27 MB of 108 MB RSS) and no "newly locked" line at all, i.e. this scan locked nothing there
     * (cause UNVERIFIED: the same parse locks on glibc 2.15 / 2.36 x86 / arm64 containers). The census says what it saw. */
    static int census_done;
    int nlines = 0, nanon = 0, nstack = 0;
    unsigned long anon_kb = 0;
    char first[2][96] = { "", "" };
    f = fopen(maps, "r");
    if (!f) {
        if (!census_done) { census_done = 1; g_scan_blind = 1; fprintf(stderr, "[sp16-mod] app: mlock: maps scan: cannot open %s (%s): falling back to mlockall at each lock point\n", maps, strerror(errno)); }
        return -1;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned long a, b, off;
        char perm[8], dev[16];
        unsigned long ino;
        int k, known = 0;
        if (nlines < 2) snprintf(first[nlines], sizeof first[0], "%.*s", (int)strcspn(line, "\n"), line);
        nlines++;
        if (sscanf(line, "%lx-%lx %7s %lx %15s %lu", &a, &b, perm, &off, dev, &ino) < 6) continue;
        {
            /* [audiopass] the path found by hand (5 fields, then blanks), not with %n (libc-independent) */
            const char *path = line;
            int fld;
            for (fld = 0; fld < 5 && *path; fld++) { while (*path == ' ' || *path == '\t') path++; while (*path && *path != ' ' && *path != '\t' && *path != '\n') path++; }
            while (*path == ' ' || *path == '\t') path++;
            {
            const int anon = ino == 0 && (path[0] == '\n' || path[0] == 0 || !strncmp(path, "[heap]", 6));
            const int stack = pb == a && !strcmp(pperm, "---p") && pb - pa <= 64 * 1024;
            /* [audiopass] rw-p or rwxp (READ_IMPLIES_EXEC personality makes anonymous maps executable) */
            const int rw = perm[0] == 'r' && perm[1] == 'w' && perm[3] == 'p';
            if (anon && rw) { if (stack) nstack++; else { nanon++; anon_kb += (b - a) / 1024; } }
            if (anon && rw && !stack) {
                for (k = 0; k < nd; k++) if (done[k].a == a && done[k].b >= b) { known = 1; break; }
                if (!known) {
                    if (lockfn((const void *)a, b - a) == 0) {
                        total += b - a;
                        for (k = 0; k < nd && done[k].a != a; k++) {}
                        if (k == nd && nd < 1024) nd++;
                        if (k < 1024) { done[k].a = a; done[k].b = b; }
                    } else fails++;
                }
            }
            }
        }
        pa = a; pb = b; snprintf(pperm, sizeof pperm, "%s", perm);
    }
    fclose(f);
    if (!census_done) {
        census_done = 1;
        fprintf(stderr, "[sp16-mod] app: mlock: maps scan census: %d lines, anonymous rw regions %d (%lu kB), thread stacks skipped %d, newly locked %lu kB, refused %d%s%s%s%s%s\n",
                nlines, nanon, anon_kb, nstack, total / 1024, fails, nanon ? "" : "; NO anonymous region recognised (falling back to mlockall at each lock point), first lines: [", nanon ? "" : first[0], nanon ? "" : "] [", nanon ? "" : first[1], nanon ? "" : "]");
        g_scan_blind = !nanon;
    }
    if (total || fails) {
        static const char *const kk[1] = { "VmLck" };
        char lck[64];
        status_fields("/proc/self/status", lck, sizeof lck, kk, 1);
        fprintf(stderr, "[sp16-mod] app: mlock: +%lu kB newly locked (heap, samples, buffers; thread stacks skipped)%s; %s\n",
                total / 1024, fails ? ", some regions REFUSED" : "", lck);
    }
    return (long)total;
}
long threads_mlock_new(void)
{
    static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;   /* [multicore] UI publish points + the monitor's 5 s pass */
    long r;
    struct timespec a, b;
    double ms;
    if (!g_mlock_on) return -1;
    pthread_mutex_lock(&mx);
    clock_gettime(CLOCK_MONOTONIC, &a);
    r = threads_mlock_scan("/proc/self/maps", mlock);
    if (g_scan_blind) {                                  /* [audiopass] the scan cannot see the regions: lock everything mapped
                                                          * now (thread stacks become resident too: the cost of being blind) */
        /* [lead] OFF unless SP16_MLOCKALL_FALLBACK=1: every thread's whole stack reservation would become resident RAM
         * (up to ~8 MB each, taken from the sample budget) before we know why the scan is blind on the unit; the census
         * line tells us first. */
        static int said, on = -1;
        if (on < 0) { const char *v = getenv("SP16_MLOCKALL_FALLBACK"); on = v && *v == '1'; }
        if (on) {
            const int e = mlockall(MCL_CURRENT) == 0 ? 0 : errno;
            if (!said) { said = 1; fprintf(stderr, "[sp16-mod] app: mlock: fallback mlockall(MCL_CURRENT) at each lock point: %s\n", e ? strerror(e) : "ok"); }
        } else if (!said) { said = 1; fprintf(stderr, "[sp16-mod] app: mlock: scan blind; mlockall fallback OFF (SP16_MLOCKALL_FALLBACK=1 enables it)\n"); }
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    pthread_mutex_unlock(&mx);
    ms = (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
    {   /* [multicore] publish points call this on the UI thread (FX loads: a scene change = one per effect): its cost */
        static double last;
        const double now = (double)b.tv_sec + (double)b.tv_nsec / 1e9;
        if (ms > 2.0 && now - last > 1.0) { last = now; fprintf(stderr, "[sp16-mod] app: mlock: maps scan took %.1f ms\n", ms); }
    }
    return r;
}

/* [multicore] page faults in the audio threads' slow blocks (unit 2026-11-29: 398 of 554 faults were in blocks over
 * 50 % of the budget): what a publish hands to the audio side is locked first, the stacks of the audio thread and its
 * helpers too (the maps scan skips stacks on purpose) */
int threads_mlock_range(const void *p, size_t n)
{
    if (!g_mlock_on || !p || !n) return -1;
#ifdef __linux__
    return mlock(p, n) == 0 ? 0 : -1;
#else
    return -1;
#endif
}
void threads_lock_stack(void)
{
    volatile char pad[96 * 1024];
    size_t i;
    for (i = 0; i < sizeof pad; i += 1024) pad[i] = 0;
#ifdef __linux__
    if (g_mlock_on) mlock((const void *)pad, sizeof pad);
#endif
}
unsigned threads_role_mask(const char *role)
{
    thread_spec_t s;
    unsigned online = threads_online(), m;
    if (g_off || !threads_parse_role(g_map, role, &s)) return 0;
    m = s.cores & online;
    return m ? m : online;
}
unsigned threads_self_mask(void)
{
#ifdef __linux__
    cpu_set_t cs;
    unsigned m = 0;
    int i;
    CPU_ZERO(&cs);
    if (pthread_getaffinity_np(pthread_self(), sizeof cs, &cs) != 0) return 0;
    for (i = 0; i < 32; i++) if (CPU_ISSET(i, &cs)) m |= 1u << i;
    return m;
#else
    return 0;
#endif
}

static void read_line(const char *path, char *out, int len)
{
    FILE *f = fopen(path, "r");
    out[0] = 0;
    if (f) { if (fgets(out, len, f)) out[strcspn(out, "\n")] = 0; fclose(f); }
    if (!out[0]) snprintf(out, (size_t)len, "n/a");
}

void threads_log_system(void)
{
    char rt[32], per[32], on[32], gov[256] = "", b[48], p[96];
    unsigned m = threads_online();
    int i, n = 0;
    read_line("/proc/sys/kernel/sched_rt_runtime_us", rt, sizeof rt);
    read_line("/proc/sys/kernel/sched_rt_period_us", per, sizeof per);
    threads_format_cores(m, on, sizeof on);
    for (i = 0; i < 32; i++) {
        char g[32], fq[32];
        if (!(m >> i & 1)) continue;
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_governor", i); read_line(p, g, sizeof g);
        snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i); read_line(p, fq, sizeof fq);
        snprintf(b, sizeof b, "%scpu%d %s %s", n ? ", " : "", i, g, fq);
        n += snprintf(gov + n, n < (int)sizeof gov ? sizeof gov - (size_t)n : 0, "%s", b);
    }
    fprintf(stderr, "[sp16-mod] app: DIAG sched: cores online %s (%ld configured), sched_rt_runtime_us %s%s, sched_rt_period_us %s; governor %s (not changed)\n",
            on, sysconf(_SC_NPROCESSORS_CONF), rt, !strcmp(rt, "-1") ? " (RT throttling OFF: a spinning FIFO thread owns its core)" : "", per, gov);
}

void threads_dump(const char *why)
{
#ifdef __linux__
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    int n = 0;
    if (!d) { fprintf(stderr, "[sp16-mod] app: threads (%s): /proc/self/task unreadable\n", why); return; }
    while ((e = readdir(d)) != NULL) {
        char path[96], buf[512], name[32] = "?", cores[64] = "?", *q;
        const char *const k[1] = { "Cpus_allowed_list" };
        long f[48];
        int i = 0;
        FILE *fp;
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
        if (!(fp = fopen(path, "r"))) continue;
        buf[0] = 0;
        if (!fgets(buf, sizeof buf, fp)) buf[0] = 0;
        fclose(fp);
        if ((q = strchr(buf, '(')) != NULL) {
            char *r = strrchr(buf, ')');
            if (r && r > q) { size_t l = (size_t)(r - q - 1); if (l > sizeof name - 1) l = sizeof name - 1; memcpy(name, q + 1, l); name[l] = 0; q = r + 2; }
        }
        /* after ") ": field 3 = state ... 18 priority, 19 nice, 39 processor, 40 rt_priority, 41 policy */
        memset(f, 0, sizeof f);
        if (q) {
            char *t = strtok(q, " ");
            for (i = 3; t && i < 48; i++, t = strtok(NULL, " ")) f[i] = strtol(t, NULL, 10);
        }
        snprintf(path, sizeof path, "/proc/self/task/%s/status", e->d_name);
        status_fields(path, buf, sizeof buf, k, 1);
        snprintf(cores, sizeof cores, "%s", strncmp(buf, "Cpus_allowed_list ", 18) ? buf : buf + 18);
        fprintf(stderr, "[sp16-mod] app: threads (%s): tid %s %-15s %s %ld nice %ld, cores %s, last ran on %ld\n", why, e->d_name, name,
                policy_name((int)f[41]), f[40], f[19], cores, f[39]);
        n++;
    }
    closedir(d);
    fprintf(stderr, "[sp16-mod] app: threads (%s): %d threads\n", why, n);
#else
    fprintf(stderr, "[sp16-mod] app: threads (%s): no /proc on this OS\n", why);
#endif
}

/* [unitfix] spin watchdog (see threads.h) */
int threads_spin_judge(double cpu_s, double wall_s, long vcsw)
{
    return wall_s >= 0.5 && cpu_s >= 0.8 * wall_s && vcsw == 0;
}

int threads_watchdog(void)
{
#ifdef __linux__
    static struct { int tid; long cpu, vcsw; double t; int demoted; } seen[64];
    static long hz;
    DIR *d;
    struct dirent *e;
    struct timespec ts;
    double now;
    int demoted = 0;
    if (!hz) { hz = sysconf(_SC_CLK_TCK); if (hz <= 0) hz = 100; }
    clock_gettime(CLOCK_MONOTONIC, &ts);
    now = (double)ts.tv_sec + ts.tv_nsec / 1e9;
    if (!(d = opendir("/proc/self/task"))) {
        static int said;
        if (!said) { said = 1; fprintf(stderr, "[sp16-mod] app: threads: spin watchdog INERT: /proc/self/task unreadable\n"); }
        return 0;
    }
    while ((e = readdir(d)) != NULL) {
        char path[96], buf[512], name[32] = "?", *q;
        const char *const k[1] = { "voluntary_ctxt_switches" };
        long f[48], vcsw = -1, cpu;
        int i, tid, slot = -1, freeSlot = -1;
        FILE *fp;
        if (e->d_name[0] == '.') continue;
        tid = atoi(e->d_name);
        snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
        if (!(fp = fopen(path, "r"))) continue;
        buf[0] = 0;
        if (!fgets(buf, sizeof buf, fp)) buf[0] = 0;
        fclose(fp);
        memset(f, 0, sizeof f);
        if ((q = strchr(buf, '(')) != NULL) {
            char *r = strrchr(buf, ')');
            if (r && r > q) { size_t l = (size_t)(r - q - 1); if (l > sizeof name - 1) l = sizeof name - 1; memcpy(name, q + 1, l); name[l] = 0; q = r + 2; }
            if (q) { char *t = strtok(q, " "); for (i = 3; t && i < 48; i++, t = strtok(NULL, " ")) f[i] = strtol(t, NULL, 10); }
        }
        cpu = f[14] + f[15];
        snprintf(path, sizeof path, "/proc/self/task/%s/status", e->d_name);
        status_fields(path, buf, sizeof buf, k, 1);
        if (!strncmp(buf, "voluntary_ctxt_switches ", 24)) vcsw = strtol(buf + 24, NULL, 10);
        for (i = 0; i < 64; i++) { if (seen[i].tid == tid) { slot = i; break; } if (!seen[i].tid && freeSlot < 0) freeSlot = i; }
        if (slot < 0) {                                   /* new thread: remember, judge next time */
            if (freeSlot >= 0) { seen[freeSlot].tid = tid; seen[freeSlot].cpu = cpu; seen[freeSlot].vcsw = vcsw; seen[freeSlot].t = now; seen[freeSlot].demoted = 0; }
            continue;
        }
        if ((f[41] == 1 || f[41] == 2) && vcsw >= 0 && !seen[slot].demoted
            && threads_spin_judge((double)(cpu - seen[slot].cpu) / (double)hz, now - seen[slot].t, vcsw - seen[slot].vcsw)) {
            struct sched_param sp;
            int r;
            memset(&sp, 0, sizeof sp);
            r = sched_setscheduler(tid, SCHED_OTHER, &sp);
            seen[slot].demoted = 1;
            demoted++;
            fprintf(stderr, "[sp16-mod] app: threads: WATCHDOG tid %d %s %s %ld used %.0f ms of %.0f ms without blocking: %s\n", tid, name,
                    policy_name((int)f[41]), f[40], (double)(cpu - seen[slot].cpu) * 1000.0 / (double)hz, (now - seen[slot].t) * 1000.0,
                    r == 0 ? "now SCHED_OTHER" : strerror(errno));
        }
        seen[slot].cpu = cpu; seen[slot].vcsw = vcsw; seen[slot].t = now;
    }
    closedir(d);
    {   /* first call: say whether the watchdog can see what it needs */
        static int said;
        if (!said) {
            int watched = 0, i;
            for (i = 0; i < 64; i++) if (seen[i].tid && seen[i].vcsw >= 0) watched++;
            said = 1;
            fprintf(stderr, "[sp16-mod] app: threads: spin watchdog %s (%d threads with voluntary_ctxt_switches)\n",
                    watched ? "on" : "INERT: /proc/self/task/<tid>/status has no voluntary_ctxt_switches", watched);
        }
    }
    return demoted;
#else
    return 0;
#endif
}
