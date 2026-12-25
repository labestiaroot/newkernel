/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* Ember16 boot: our own launcher's menu program (docs/BOOT_SPEC.md, user 2026-12-08: "make our own bootloader",
 * "hold MODE at power-on for the menu, otherwise start Ember16 at once", stick and internal). Written from the
 * behaviour spec only; no code from any other launcher. Our own code.
 *
 *   ember16boot menu    --folder DIR [--embedded DIR] [--conf FILE] [--choice FILE] [--message TEXT] [--keep-stock]
 *                       [--always-menu]
 *       Shows the Ember16 boot screen at once (overlay plane fb1), stops the stock application with SIGKILL only
 *       (never SIGTERM: stock's handler can reformat a partition), opens the front panel and watches MODE for
 *       E16_MODE_MS. MODE held -> the app menu; not held -> the default app at once. Writes the choice (shell
 *       variables, E16_*) to --choice and "<id>@<source>" to DIR/bootmenu.last. Exit codes: 0 a choice was written,
 *       1 no choice (give the unit back to stock), 6 the session folder went away.
 *   ember16boot resolve --folder DIR [--embedded DIR] [--choice FILE] [--no-last] SPEC   SPEC = <id>[@<source>] | default
 *   ember16boot list    --folder DIR [--embedded DIR]
 *       One line per app: <id>@<source> TAB name TAB exe TAB kernel TAB version.
 *   ember16boot version
 *   ember16boot menu612 [--folder DIR] [--font FILE]                                    (the Linux 6.12 build only)
 *       The menu ON LINUX 6.12 after a deliberate quit (docs/BOOT_612_MENU.md, newkernel boot contract 0.3): run by the
 *       6.12 init as the session's k612.menu app with BOOTMENU_ROLE=menu. Always the list (no MODE, no countdown);
 *       writes the picked id to BOOTMENU_NEXT_FILE (default /run/sp16-next) and exits 0. The init starts a 6.12 app on
 *       the same kernel in place, anything else after a restart. Keeps BOOTMENU_BEAT_FILE changing every second.
 *
 * app.ini (docs/BOOT_SPEC.md 6.2 and 14): the freesp16 keys plus kernel=stock|6.12, image=, cmdline=, version=, needs=.
 * kernel=6.12 apps are not started here: the runner hands them to launch612.sh (kexec into Linux 6.12, the 6.12 side
 * then starts <folder>/<exe>). Script apps (exe=*.sh) run with /bin/sh. Apps without app.ini: as before (an ARM
 * program named like the folder).
 *
 * Mac / tests (E16_HOST build): --render OUT.ppm draws the screen it would show (--render-launch OUT.ppm: the
 * launch screen = the chosen app's splash); --keys "down,down,push" plays
 * input; --mode-held pretends MODE is held. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "../src/sp16.h"
#include "notice_gate.h"
#include "e16install.h"
#if defined(E16_612) && !defined(E16_HOST)
/* [menu612] Linux 6.12: fb0 of the DRM fbdev emulation, one page, CPU drawing (the app's software path,
 * src/plat/plat_display.h); never DRM master, so the last picture (the chosen app's splash) stays until that app's
 * first frame. No GPU, no overlay plane. */
#include "../src/plat/plat_display.h"
static plat_sw_screen_t g_scr;
static int gpufb_splash_open(uint16_t **fb, int *stride, int *nbuf, char *err, size_t len)
{
    if (!getenv("SP16_FB_MODE")) setenv("SP16_FB_MODE", "single", 1);
    if (plat_display_sw_open(&g_scr, err, len) != 0) return -1;
    if (!plat_sw_is565(&g_scr) || g_scr.w < 800 || g_scr.h < 480) {
        snprintf(err, len, "fb0 is not RGB565 800x480 (%s)", g_scr.desc);
        plat_display_sw_close(&g_scr);
        return -1;
    }
    *fb = (uint16_t *)g_scr.mem; *stride = g_scr.stride / 2; *nbuf = 1;
    return g_scr.fd >= 0 ? g_scr.fd : 0;
}
static int gpufb_restore_screen(int off) { (void)off; return 0; }   /* nothing to hand back on 6.12 */
#elif !defined(E16_HOST)
#include "../src/gpufb.h"
#endif

#define E16_VERSION "0.4.2"   /* 0.4.0 (menu612) + 0.3.3 (splash hand-over in launch612) */
#define E16_MODE_RUN 5                   /* samples in a row (10 ms apart) MODE must read held */
#define E16_MODE_MS 500                 /* user 2026-12-08: hold MODE until the boot screen shows; checked this long */
#define E16_MAX_APPS 32
#define STOCK_EXE "/root/pdj/EP085_Main_R"
#define STOCK_COMM "EP085_Main_R"

/* ---------- colours: NEUTRAL (user 2026-12-17: the menu belongs to no app; stock's list look, no app branding) ---------- */
#define C_BG     0xff15171bu
#define C_ROW    0xff1c1f24u
#define C_CURSOR 0xffe6e8ecu
#define C_TEXT   0xffcbd0dbu
#define C_DIM    0xff8b9099u
#define C_ACCENT 0xffe6e8ecu      /* the cursor edge, tags, the countdown: plain light grey */
#define C_PAD    0xff24262au

typedef struct {
    char id[48], name[64], desc[96], source[16];   /* source: stick | embedded | official */
    char dir[384], exe[448], args[128], data[64], run_from[8], env[512], conf[96], prefix[64], preload[448];
    char kernel[8], image[128], cmdline[256], version[24];   /* kernel: stock | 6.12 (BOOT_SPEC 14) */
    char needs[128];                                         /* needs=: informational (shared contract 0.1) */
    char splash[448];                                        /* splash=: full path; "" = none or not usable */
    int official, hidden, script, bad;                       /* bad: a value did not fit or is not allowed */
    int where;                                               /* 0 = the session folder; 1 = the other storage: source usb
                                                              * (runnable, see runnable()) | internal (install / remove only) */
    int plugins;                                             /* the PLUG-INS row, no app: 1 = on the stick, 2 = inside, 3 = both */
    long size, mtime;
} app_t;

static app_t g_apps[E16_MAX_APPS];
static int g_napps;
static char g_folder[384], g_embedded[384], g_conf[384], g_choice[384], g_message[160];
static char g_internal[384], g_usb[384];   /* --internal (/mnt/emmc/sp16boot) and --usb (the stick root): install */
static char g_default[64];
static char g_last[64];                    /* bootmenu.last: the app run last (the countdown target after an app quit) */
static int g_show_official = 1, g_no_last;
static int g_612;                          /* [menu612] the menu on Linux 6.12 (docs/BOOT_612_MENU.md) */
static int g_612_usb;                      /* [menu612] the session is on the stick (sp16_source=usb on the command line) */

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
    va_list ap;
    struct timeval tv;
    gettimeofday(&tv, NULL);
    fprintf(stderr, "[ember16boot %ld.%03ld] ", (long)tv.tv_sec, (long)(tv.tv_usec / 1000));
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}

/* ---------- small ini reader: key=value, '#' comments, CR stripped; keys lower-case letters/digits/_ ----------
 * Also: a UTF-8 BOM at the start is skipped, blanks around values are trimmed, and a line longer than the buffer is
 * dropped whole (with a log line) instead of being read as two lines. */
typedef void (*ini_fn)(void *ctx, const char *k, const char *v);
static int g_ini_bad;                     /* set by ini_read: a line or value too long (contract 0.2 4.1: skip the app) */
#define INI_MAX_VALUE 255
static int ini_read(const char *path, ini_fn fn, void *ctx)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    int first = 1;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        char *e, *p, *k = line, *v;
        size_t n = strlen(line);
        if (n == sizeof line - 1 && line[n - 1] != '\n') {      /* too long: skip the rest of this line */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
            logf_("%s: a line longer than %d bytes", path, (int)sizeof line - 2);
            g_ini_bad = 1;
            first = 0;
            continue;
        }
        if (first && (unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb && (unsigned char)line[2] == 0xbf) k += 3;
        first = 0;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = 0;
        e = strchr(k, '=');
        while (*k == ' ' || *k == '\t') k++;
        if (!*k || *k == '#' || !e) continue;
        *e = 0; v = e + 1;
        for (p = e - 1; p >= k && (*p == ' ' || *p == '\t'); p--) *p = 0;
        for (p = k; *p; p++) if (!(islower((unsigned char)*p) || isdigit((unsigned char)*p) || *p == '_')) break;
        if (*p) continue;                                 /* not a valid key: ignored, as the spec's 5.5 */
        while (*v == ' ' || *v == '\t') v++;
        if (strlen(v) > INI_MAX_VALUE) { logf_("%s: %s= is longer than %d bytes", path, k, INI_MAX_VALUE); g_ini_bad = 1; continue; }
        fn(ctx, k, v);
    }
    fclose(f);
    return 0;
}
static void conf_kv(void *ctx, const char *k, const char *v)
{
    (void)ctx;
    if (!strcmp(k, "default")) snprintf(g_default, sizeof g_default, "%s", v);
    else if (!strcmp(k, "show_official") || !strcmp(k, "show_stock")) g_show_official = atoi(v) != 0;
}
/* copy a value; a value that does not fit marks the app bad (never run a cut-off path) */
#define PUT(field, val) do { if (snprintf(a->field, sizeof a->field, "%s", (val)) >= (int)sizeof a->field) { \
        logf_("%s: %s= is too long", a->id, k); a->bad = 1; } } while (0)
static int safe_word(const char *v, const char *extra)   /* letters, digits and EXTRA only; no "..": goes on the */
{                                                        /* kernel command line or into a path */
    const char *p;
    if (!*v || strstr(v, "..")) return 0;
    for (p = v; *p; p++)
        if (!(((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')) || strchr(extra, *p))) return 0;
    return 1;
}
static void app_kv(void *ctx, const char *k, const char *v)
{
    app_t *a = ctx;
    if (!strcmp(k, "kernel")) {
        if (!strcmp(v, "stock") || !strcmp(v, "6.12")) snprintf(a->kernel, sizeof a->kernel, "%s", v);
        else { logf_("%s: kernel=%s is not known (stock or 6.12)", a->id, v); a->bad = 1; }
    } else if (!strcmp(k, "image")) {                    /* relative to the app folder */
        if (v[0] == '/' || !safe_word(v, "._-/")) { logf_("%s: image=%s is not allowed", a->id, v); a->bad = 1; }
        else PUT(image, v);
    } else if (!strcmp(k, "cmdline")) {                  /* extra kernel words: checked word by word by the launcher */
        if (strpbrk(v, "\"'\\`$")) { logf_("%s: cmdline= holds quotes or $", a->id); a->bad = 1; }
        else PUT(cmdline, v);
    } else if (!strcmp(k, "version")) snprintf(a->version, sizeof a->version, "%s", v);
    else if (!strcmp(k, "needs")) snprintf(a->needs, sizeof a->needs, "%s", v);
    else if (!strcmp(k, "splash")) {                     /* a picture in the app folder (BOOT_SPEC 14.7) */
        if (v[0] == '/' || !safe_word(v, "._-/")) logf_("%s: splash=%s is not allowed (ignored)", a->id, v);
        else if (snprintf(a->splash, sizeof a->splash, "%s/%s", a->dir, v) >= (int)sizeof a->splash) { logf_("%s: splash= too long (ignored)", a->id); a->splash[0] = 0; }
    }
    else if (!strcmp(k, "name")) snprintf(a->name, sizeof a->name, "%s", v);
    else if (!strcmp(k, "description")) snprintf(a->desc, sizeof a->desc, "%s", v);
    else if (!strcmp(k, "args")) snprintf(a->args, sizeof a->args, "%s", v);
    else if (!strcmp(k, "data")) snprintf(a->data, sizeof a->data, "%s", v);
    else if (!strcmp(k, "run_from")) snprintf(a->run_from, sizeof a->run_from, "%s", !strcmp(v, "stick") ? "stick" : "ram");
    else if (!strcmp(k, "conf")) snprintf(a->conf, sizeof a->conf, "%s", v);
    else if (!strcmp(k, "prefix")) snprintf(a->prefix, sizeof a->prefix, "%s", v);
    else if (!strcmp(k, "hidden")) a->hidden = atoi(v) != 0;
    else if (!strcmp(k, "preload") && *v && !strchr(v, '/')) snprintf(a->preload, sizeof a->preload, "%s/%s", a->dir, v);   /* a library in the app folder */
    else if (!strcmp(k, "exe")) {
        size_t n = strlen(v);
        if (!strcmp(v, "official")) a->official = 1;
        else if (v[0] == '/' || !safe_word(v, "._-/+") || v[n - 1] == '/') { logf_("%s: exe=%s is not a path inside the app folder", a->id, v); a->bad = 1; }
        else if (snprintf(a->exe, sizeof a->exe, "%s/%s", a->dir, v) >= (int)sizeof a->exe) { logf_("%s: exe= too long", a->id); a->bad = 1; }
        a->script = n > 3 && !strcmp(v + n - 3, ".sh");
    } else if (!strcmp(k, "env")) {                        /* repeatable: one per line in E16_ENV */
        const size_t n = strlen(a->env);
        if (n + strlen(v) + 2 < sizeof a->env) { if (n) strcat(a->env, "\n"); strcat(a->env, v); }
    }
}

/* ---------- discovery ---------- */
static int is_elf_arm(const char *path, long *size, long *mtime)
{
    unsigned char h[20];
    struct stat st;
    FILE *f;
    int ok;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) return 0;
    if (!(f = fopen(path, "rb"))) return 0;
    ok = fread(h, 1, sizeof h, f) == sizeof h && h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F'
         && h[4] == 1 && h[5] == 1 && h[18] == 40;          /* 32-bit, little-endian, EM_ARM */
    fclose(f);
    if (size) *size = (long)st.st_size;
    if (mtime) *mtime = (long)st.st_mtime;
    return ok;
}
static int id_ok(const char *id)          /* contract 0.2: ^[a-z0-9_-]{1,32}$ */
{
    size_t n = strlen(id), i;
    if (n < 1 || n > 32) return 0;
    for (i = 0; i < n; i++) if (!((id[i] >= 'a' && id[i] <= 'z') || (id[i] >= '0' && id[i] <= '9') || id[i] == '_' || id[i] == '-')) return 0;
    return 1;
}
static int is_file(const char *path, long *size, long *mtime)
{
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode)) return 0;
    if (size) *size = (long)st.st_size;
    if (mtime) *mtime = (long)st.st_mtime;
    return 1;
}
static void upper_prefix(app_t *a)
{
    char *p;
    if (a->prefix[0]) return;
    snprintf(a->prefix, sizeof a->prefix, "%s_", a->id);
    for (p = a->prefix; *p; p++) *p = (char)toupper((unsigned char)*p);
}
/* An internal session also starts the programs on the stick (source usb). The stick is then that program's session folder:
 * its data, <id>.conf, kernel/, k612.boots and bootmenu.next are the stick's, as when the stick's own menu starts it. The
 * session itself (log, bootmenu.conf, bootmenu.last) stays on the internal storage. */
static int from_usb(const app_t *a) { return !strcmp(a->source, "usb"); }
static int runnable(const app_t *a) { return !a->where || from_usb(a); }
static const char *app_folder(const app_t *a) { return from_usb(a) ? g_usb : g_folder; }
static int resolve(const char *spec);
static image_t *splash_load(const char *path, char *why, size_t wl);
static void scan_folder(const char *apps, const char *source)
{
    DIR *d = opendir(apps);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d)) != NULL && g_napps < E16_MAX_APPS) {
        app_t *a = &g_apps[g_napps];
        char ini[512];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        memset(a, 0, sizeof *a);
        snprintf(a->dir, sizeof a->dir, "%s/%s", apps, e->d_name);
        if (stat(a->dir, &st) || !S_ISDIR(st.st_mode)) continue;   /* folder apps only (v1) */
        if (!id_ok(e->d_name)) { logf_("skip %s: an app folder name must be a-z 0-9 _ - (1-32)", e->d_name); continue; }
        snprintf(a->id, sizeof a->id, "%s", e->d_name);
        snprintf(a->name, sizeof a->name, "%s", e->d_name);
        snprintf(a->source, sizeof a->source, "%s", source);
        a->where = !strcmp(source, "usb") || !strcmp(source, "internal");
        snprintf(a->exe, sizeof a->exe, "%s/%s", a->dir, a->id);
        snprintf(a->run_from, sizeof a->run_from, "ram");
        snprintf(a->kernel, sizeof a->kernel, "stock");
        snprintf(ini, sizeof ini, "%s/app.ini", a->dir);
        g_ini_bad = 0;
        ini_read(ini, app_kv, a);
        if (g_ini_bad) { logf_("skip %s: app.ini has a line or value that is too long", a->id); continue; }
        if (a->bad) { logf_("skip %s: app.ini has a value that is not allowed (see above)", a->id); continue; }
        if (!a->data[0]) {                                   /* contract 0.2: data/<id>; an existing <id>-data (older */
            char old[512];                                   /* menus' default) is kept when data/<id> is not there yet */
            struct stat so, sn;
            snprintf(old, sizeof old, "%s/%s-data", app_folder(a), a->id);
            snprintf(ini, sizeof ini, "%s/data/%s", app_folder(a), a->id);
            if (!stat(old, &so) && S_ISDIR(so.st_mode) && stat(ini, &sn)) {
                snprintf(a->data, sizeof a->data, "%s-data", a->id);
                logf_("%s: no data= in app.ini: keeps its existing %s-data folder", a->id, a->id);
            } else snprintf(a->data, sizeof a->data, "data/%s", a->id);
        }
        if (!a->conf[0]) snprintf(a->conf, sizeof a->conf, "%s.conf", a->id);
        upper_prefix(a);
        if (!strcmp(a->kernel, "6.12")) {                    /* started by the 6.12 side: no ELF check here (it may be */
            if (a->official) { logf_("skip %s: exe=official needs kernel=stock", a->id); continue; }   /* hard-float) */
            if (!is_file(a->exe, &a->size, &a->mtime)) { logf_("skip %s: no %s", a->id, a->exe); continue; }
        } else if (a->official) {                            /* exe=official: stock, with the app's preload / env */
            snprintf(a->exe, sizeof a->exe, "%s", STOCK_EXE);
            if (!is_elf_arm(a->exe, &a->size, &a->mtime)) { logf_("skip %s: no stock application", a->id); continue; }
        } else if (a->script) {                              /* exe=*.sh: run with /bin/sh */
            if (!is_file(a->exe, &a->size, &a->mtime)) { logf_("skip %s: no %s", a->id, a->exe); continue; }
        } else if (!is_elf_arm(a->exe, &a->size, &a->mtime)) { logf_("skip %s: no ARM program at %s", a->id, a->exe); continue; }
        if (a->hidden) continue;
        if (a->splash[0]) {                                  /* checked now (a log line), drawn after the choice */
            char why[96];
            image_t *im = splash_load(a->splash, why, sizeof why);
            if (!im) { logf_("%s: splash %s: %s (ignored)", a->id, a->splash, why); a->splash[0] = 0; }
            else { free(im); }
        }
        g_napps++;
    }
    closedir(d);
}
static int cmp_app(const void *x, const void *y)
{
    const app_t *a = x, *b = y;
    const int c = strcmp(a->name, b->name);
    return c ? c : a->where != b->where ? a->where - b->where : strcmp(a->source, b->source);
}
static int same_path(const char *a, const char *b)
{
    size_t n = strlen(a), m = strlen(b);
    while (n > 1 && a[n - 1] == '/') n--;
    while (m > 1 && b[m - 1] == '/') m--;
    return n == m && !strncmp(a, b, n);
}
static int internal_session(void) { return g_internal[0] && same_path(g_folder, g_internal); }
/* an internal session: is a stick with programs in just now? */
static int usb_in(void)
{
    char p[420];
    struct stat st;
    if (!g_usb[0] || !internal_session()) return 0;
    snprintf(p, sizeof p, "%s/apps", g_usb);
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}
static int g_usb_listed;                   /* usb_state() when the list was read */
static int g_plugins_row;                  /* the menu on stock: the shared plug-ins have a row (never in list / resolve) */
#define PLUGINS "Plugins"                  /* <session folder>/Plugins: every program's plug-ins (CLAP, LV2) */
static const char *stick_root(void) { return internal_session() ? g_usb : g_folder; }
static int plugins_at(const char *root, char *p, size_t n)       /* 1 = there is a Plugins folder with something in it */
{
    DIR *d;
    struct dirent *e;
    int any = 0;
    if (!root[0] || snprintf(p, n, "%s/" PLUGINS, root) >= (int)n || !(d = opendir(p))) return 0;
    while (!any && (e = readdir(d)) != NULL) any = e->d_name[0] != '.';
    closedir(d);
    return any;
}
static int usb_state(void)                 /* an internal session: what the stick has now, 1 = programs, 2 = plug-ins */
{
    char p[420];
    return !internal_session() ? 0 : usb_in() | plugins_at(g_usb, p, sizeof p) << 1;
}
/* the last row: install, update or remove the shared plug-ins inside. Only when something is installed there: a player who
 * runs everything from the stick has no use for it */
static void add_plugins_row(void)
{
    app_t *a = &g_apps[g_napps];
    char p[420];
    int i, inside = internal_session(), has;
    if (!g_plugins_row || !g_internal[0] || g_napps >= E16_MAX_APPS) return;
    for (i = 0; i < g_napps; i++) inside |= !strcmp(g_apps[i].source, "internal");
    has = plugins_at(stick_root(), p, sizeof p) | plugins_at(g_internal, p, sizeof p) << 1;
    if (!(has & 2) && !(has && inside)) return;
    memset(a, 0, sizeof *a);
    snprintf(a->id, sizeof a->id, "@plugins");              /* never an app id: nothing resolves to it */
    snprintf(a->name, sizeof a->name, "PLUG-INS");
    snprintf(a->desc, sizeof a->desc, "For every program: install, update or remove");
    a->plugins = has; a->where = 1;
    g_napps++;
}
static void discover(void)
{
    char p[512];
    g_napps = 0;
    g_usb_listed = usb_state();
    /* the official software, first. [menu612] on 6.12 stock's program is not mounted: listed anyway (it restarts) */
    if (g_show_official && (g_612 || is_elf_arm(STOCK_EXE, NULL, NULL))) {
        app_t *a = &g_apps[g_napps++];
        memset(a, 0, sizeof *a);
        snprintf(a->id, sizeof a->id, "official");
        snprintf(a->name, sizeof a->name, "PIONEER DJ OFFICIAL");
        snprintf(a->desc, sizeof a->desc, "The unit's own software");
        snprintf(a->source, sizeof a->source, "official");
        snprintf(a->exe, sizeof a->exe, "%s", STOCK_EXE);
        snprintf(a->dir, sizeof a->dir, "/root/pdj");
        snprintf(a->data, sizeof a->data, "none");
        snprintf(a->run_from, sizeof a->run_from, "stick");
        snprintf(a->kernel, sizeof a->kernel, "stock");
        a->official = 1;
    }
    {
        const int first = g_napps;
        snprintf(p, sizeof p, "%s/apps", g_folder);
        scan_folder(p, "stick");
        if (g_embedded[0]) scan_folder(g_embedded, "embedded");
        /* the other storage (install / update / remove; user 2026-12-19): the internal apps in a stick session (listed,
         * never started from here), the stick's apps in an internal session (started with the stick as their folder). */
        if (internal_session()) { if (g_usb[0] && !same_path(g_usb, g_folder)) { snprintf(p, sizeof p, "%s/apps", g_usb); scan_folder(p, "usb"); } }
        else if (g_internal[0]) { snprintf(p, sizeof p, "%s/apps", g_internal); scan_folder(p, "internal"); }
        qsort(g_apps + first, (size_t)(g_napps - first), sizeof g_apps[0], cmp_app);   /* apps by name */
        {   /* the default app first among the apps (Ember16 on top, the tools after it) */
            const int d = resolve("default");
            if (d > first) { app_t t = g_apps[d]; memmove(&g_apps[first + 1], &g_apps[first], sizeof(app_t) * (size_t)(d - first)); g_apps[first] = t; }
        }
    }
    add_plugins_row();
}
/* spec: <id>[@<source>] | default; returns the index or -1. Without a source the session folder's own copy comes first,
 * then the stick's */
static int resolve(const char *spec)
{
    char id[64], src[16] = "";
    const char *at;
    int i, usb;
    if (!spec || !*spec || !strcmp(spec, "none")) return -1;
    if (!strcmp(spec, "default")) return g_default[0] && strcmp(g_default, "default") ? resolve(g_default) : -1;
    at = strchr(spec, '@');
    snprintf(id, sizeof id, "%.*s", at ? (int)(at - spec) : (int)strlen(spec), spec);
    if (at) snprintf(src, sizeof src, "%s", at + 1);
    for (usb = 0; usb < 2; usb++)
        for (i = 0; i < g_napps; i++)
            if (runnable(&g_apps[i]) && from_usb(&g_apps[i]) == usb && !strcmp(g_apps[i].id, id) && (!src[0] || !strcmp(g_apps[i].source, src))) return i;
    return -1;
}

/* ---------- the choice ---------- */
static void shq(FILE *f, const char *k, const char *v)      /* KEY='value' with ' escaped */
{
    fprintf(f, "%s='", k);
    for (; *v; v++) { if (*v == '\'') fputs("'\\''", f); else fputc(*v, f); }
    fputs("'\n", f);
}
static int write_choice(int i)
{
    const app_t *a = &g_apps[i];
    char tmp[420], sz[32], mt[32];
    FILE *f;
    if (g_choice[0]) {
        snprintf(tmp, sizeof tmp, "%s.tmp", g_choice);
        if (!(f = fopen(tmp, "w"))) { logf_("cannot write %s: %s", tmp, strerror(errno)); return -1; }
        shq(f, "E16_KIND", a->official && !strcmp(a->source, "official") ? "official" : "app");
        shq(f, "E16_ID", a->id); shq(f, "E16_NAME", a->name); shq(f, "E16_SOURCE", a->source);
        shq(f, "E16_FOLDER", app_folder(a));                 /* the app's session folder: the stick for source usb */
        shq(f, "E16_EXE", a->exe); shq(f, "E16_DIR", a->dir); shq(f, "E16_ARGS", a->args);
        shq(f, "E16_DATA", a->data); shq(f, "E16_CONF", a->conf); shq(f, "E16_PREFIX", a->prefix);
        shq(f, "E16_RUN_FROM", a->run_from); shq(f, "E16_ENV", a->env); shq(f, "E16_PRELOAD", a->preload);
        shq(f, "E16_OFFICIAL_EXE", a->official ? "1" : "0");
        shq(f, "E16_KERNEL", a->kernel[0] ? a->kernel : "stock");   /* always written: the runner sources this file */
        shq(f, "E16_IMAGE", a->image); shq(f, "E16_CMDLINE", a->cmdline); shq(f, "E16_VERSION", a->version);
        shq(f, "E16_SCRIPT", a->script ? "1" : "0"); shq(f, "E16_NEEDS", a->needs); shq(f, "E16_SPLASH", a->splash);
        snprintf(sz, sizeof sz, "%ld", a->size); snprintf(mt, sizeof mt, "%ld", a->mtime);
        shq(f, "E16_SIZE", sz); shq(f, "E16_MTIME", mt);
        fclose(f);
        if (rename(tmp, g_choice)) { logf_("cannot place %s", g_choice); return -1; }
    }
    if (g_folder[0] && !g_no_last) {
        char last[420];
        snprintf(last, sizeof last, "%s/bootmenu.last", g_folder);
        if ((f = fopen(last, "w"))) { fprintf(f, "%s@%s\n", a->id, a->source); fclose(f); }
    }
    logf_("choice: %s@%s (%s)", a->id, a->source, a->exe);
    return 0;
}

/* ---------- the 6.12 auto-start counter (BOOT_SPEC 14.6): <the app's session folder>/k612.boots, ASCII decimal + newline ----------
 * +1 (synced) right before each power-on auto-start of a kernel=6.12 app; 0 after a manual pick in the menu; the 6.12
 * side writes 0 once its app started well. 3 or more = no auto-start. Missing, empty or garbage = 0. Its own file:
 * never the eMMC hook's bootfail. */
#define K612_BOOTS "k612.boots"
#define K612_MAX 3
static int k612_read(const char *folder)
{
    char p[420], b[32] = "";
    FILE *f;
    long n;
    char *end;
    snprintf(p, sizeof p, "%s/" K612_BOOTS, folder);
    if (!(f = fopen(p, "r"))) return 0;
    if (!fgets(b, sizeof b, f)) b[0] = 0;
    fclose(f);
    b[strcspn(b, "\r\n \t")] = 0;
    n = strtol(b, &end, 10);
    if (!b[0] || *end || n < 0 || n > 1000) return 0;
    return (int)n;
}
static int k612_write(const char *folder, int n)
{
    char p[420], t[430];
    FILE *f;
    if (!folder[0]) return -1;
    snprintf(p, sizeof p, "%s/" K612_BOOTS, folder);
    snprintf(t, sizeof t, "%s.tmp", p);
    if (!(f = fopen(t, "w"))) { logf_("cannot write %s: %s", t, strerror(errno)); return -1; }
    fprintf(f, "%d\n", n);
    if (fflush(f) || fsync(fileno(f))) { fclose(f); remove(t); return -1; }
    fclose(f);
    if (rename(t, p)) { remove(t); return -1; }
    sync();
    return 0;
}
/* <session>/bootmenu.next: "menu" or an app id, one line, at most 64 bytes. Returns the app's index, or -1 (then
 * *want_menu = 1 when the file was there: "menu", empty, unknown or junk all mean the menu). Always deleted + synced. */
#define NEXT_MAX 64
static int take_next_in(const char *folder, int *want_menu)
{
    char p[420], b[NEXT_MAX + 4] = "", usb[NEXT_MAX + 8];
    FILE *f;
    size_t n;
    int k = -1, extra = 0;
    snprintf(p, sizeof p, "%s/bootmenu.next", folder);
    if (!(f = fopen(p, "r"))) return -1;
    n = fread(b, 1, sizeof b - 1, f);
    b[n] = 0;
    extra = fgetc(f) != EOF;
    fclose(f);
    if (remove(p)) logf_("bootmenu.next: cannot delete it (%s)", strerror(errno));
    sync();
    *want_menu = 1;
    b[strcspn(b, "\r\n")] = 0;
    if (extra || strlen(b) > NEXT_MAX) { logf_("bootmenu.next: longer than %d bytes: the menu", NEXT_MAX); return -1; }
    if (!strcmp(b, "menu")) { logf_("bootmenu.next: menu"); *want_menu = 2; return -1; }   /* 2 = an app quit: countdown */
    snprintf(usb, sizeof usb, "%s@usb", b);
    if (b[0] && id_ok(b) && !same_path(folder, g_folder)) k = resolve(usb);      /* asked on the stick: the stick's copy first */
    if (!b[0] || !id_ok(b) || (k < 0 && (k = resolve(b)) < 0)) { logf_("bootmenu.next: '%s' is not an app here: the menu", b); return -1; }
    *want_menu = 0;
    return k;
}
/* The stick's program that ran last in an internal session: Linux 6.12 had the stick as its session folder, so what it left
 * for the menu (bootmenu.next, bootmenu.stay) is there. Another stick's files are never followed: only after "<id>@usb". */
static int last_on_usb(void)
{
    const size_t n = strlen(g_last);
    return g_usb[0] && internal_session() && n > 4 && !strcmp(g_last + n - 4, "@usb");
}
static int take_next(int *want_menu)
{
    const int k = take_next_in(g_folder, want_menu);
    return k < 0 && !*want_menu && last_on_usb() ? take_next_in(g_usb, want_menu) : k;
}
/* <session>/bootmenu.stay (OURS, not the shared contract; BOOT_SPEC decision 34, user 2026-12-20): an empty one-shot
 * marker an app writes (and syncs) right before a deliberate quit to the menu. Read on every menu start (not list /
 * resolve), deleted + synced whatever happens next; it only counts together with bootmenu.next=menu (an app quit): then
 * the menu waits instead of the 5 s countdown. A marker without that (stale: power loss, a stock-session quit) is just
 * removed. Returns 1 when it was there. */
static int take_stay_in(const char *folder)
{
    char p[420];
    struct stat st;
    snprintf(p, sizeof p, "%s/bootmenu.stay", folder);
    if (lstat(p, &st)) return 0;
    if (remove(p)) logf_("bootmenu.stay: cannot delete it (%s)", strerror(errno));
    sync();
    return 1;
}
static int take_stay(void)
{
    const int here = take_stay_in(g_folder);
    return (last_on_usb() && take_stay_in(g_usb)) || here;
}
static void k612_manual_pick(int k)         /* a pick in the menu: the counter back to 0 (only when there is one) */
{
    const char *folder = app_folder(&g_apps[k]);
    char p[420];
    struct stat st;
    snprintf(p, sizeof p, "%s/" K612_BOOTS, folder);
    if (!stat(p, &st) && k612_read(folder) != 0) k612_write(folder, 0);
}

/* ---------- stock: SIGKILL only (the user's rule; spec 3.1) ---------- */
static int stock_pids(int *pids, int max)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d)) != NULL && n < max) {
        char path[64], comm[64] = "", st[256] = "";
        FILE *f;
        const int pid = atoi(e->d_name);
        if (pid <= 1) continue;
        snprintf(path, sizeof path, "/proc/%d/comm", pid);
        if (!(f = fopen(path, "r"))) continue;
        if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
        fclose(f);
        if (strcmp(comm, STOCK_COMM)) continue;
        snprintf(path, sizeof path, "/proc/%d/stat", pid);
        if ((f = fopen(path, "r"))) {
            if (fgets(st, sizeof st, f)) { const char *p = strrchr(st, ')'); if (p && p[1] == ' ' && p[2] == 'Z') { fclose(f); continue; } }
            fclose(f);
        }
        pids[n++] = pid;
    }
    closedir(d);
    return n;
}
static int stop_stock(void)
{
    int pids[16], n = stock_pids(pids, 16), i, t;
    if (n == 0) return 0;
    for (i = 0; i < n; i++) { logf_("stock: SIGKILL pid %d", pids[i]); kill(pids[i], SIGKILL); }   /* never SIGTERM */
    for (t = 0; t < 200 && stock_pids(pids, 16) > 0; t++) usleep(10000);
    if (stock_pids(pids, 16) > 0) { logf_("stock: still there after 2 s"); return -1; }
    return n;
}

/* ---------- drawing (CPU canvas -> the overlay plane fb1, RGB565) ----------
 * Neutral (user 2026-12-17): stock boot screens -> this neutral SP-16 menu -> the chosen app's splash -> the app. No
 * app's wordmark or brand colour here; every app is listed the same way. */
static canvas_t *g_c;
static uint16_t *g_fb; static int g_fd = -1, g_stride, g_nbuf = 1;
static int g_have_text;

static void txt(const char *s, int x, int y, int w, int align, int size, uint32_t rgb)
{
    if (g_have_text) text_draw(g_c, s, x, y, w, align, size, rgb & 0xffffffu);
}
static void present(void)
{
#ifndef E16_HOST
    /* the same ordered dither as the apps' own fb1 splash (EMBER16 Splash.h to565), so a splash handed over from here
     * to the app's first frame does not shift */
    static const uint8_t bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
    int y, x, b;
    if (!g_fb) return;
    for (y = 0; y < SCREEN_H; y++) {
        const uint32_t *s = g_c->px + y * g_c->w;
        uint16_t *d = g_fb + (size_t)y * (size_t)g_stride;
        for (x = 0; x < SCREEN_W; x++) {
            const uint32_t p = s[x];
            const int k = bayer[(y & 3) * 4 + (x & 3)];
            int r = (int)(p >> 16 & 255) + k / 2, g = (int)(p >> 8 & 255) + k / 4, bl = (int)(p & 255) + k / 2;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (bl > 255) bl = 255;
            d[x] = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | bl >> 3);
        }
        for (b = 1; b < g_nbuf; b++) memcpy(g_fb + (size_t)(y + b * SCREEN_H) * (size_t)g_stride, d, SCREEN_W * sizeof *d);
    }
#endif
}
static void draw_boot(const char *hint)
{
    gfx_fill(g_c, 0, 0, SCREEN_W, SCREEN_H, C_BG);
    txt("SP-16", 0, 236, SCREEN_W, 1, 56, C_CURSOR);
    gfx_fill(g_c, 340, 258, 120, 1, C_PAD);
    txt("BOOT MENU", 0, 290, SCREEN_W, 1, 16, C_DIM);
    if (hint && *hint) txt(hint, 0, 430, SCREEN_W, 1, 14, C_DIM);
}
static void draw_menu(int cur, int top, const char *msg)
{
    const int rows = 6, rh = 52, y0 = 96;
    int i;
    gfx_fill(g_c, 0, 0, SCREEN_W, SCREEN_H, C_BG);
    txt("SP-16", 24, 62, 120, 0, 30, C_CURSOR);
    txt("BOOT MENU", 24 + (g_have_text ? text_width("SP-16", 30) : 90) + 12, 62, 160, 0, 16, C_DIM);
    gfx_fill(g_c, 24, 80, SCREEN_W - 48, 1, C_PAD);
    for (i = 0; i < rows && top + i < g_napps; i++) {
        const app_t *a = &g_apps[top + i];
        const int y = y0 + i * rh, sel = top + i == cur;
        const uint32_t sub = sel ? 0xff444444u : C_DIM;
        char tag[48];
        gfx_fill(g_c, 24, y, SCREEN_W - 48, rh - 4, sel ? C_CURSOR : C_ROW);
        if (sel) gfx_fill(g_c, 24, y, 6, rh - 4, C_DIM);
        txt(a->name, 44, y + 23, 500, 0, 20, sel ? 0xff111111u : C_TEXT);
        if (a->version[0] && g_have_text) {                 /* version= after the name, small */
            const int nx = 44 + text_width(a->name, 20) + 10;
            if (nx < 520) txt(a->version, nx, y + 23, 540 - nx, 0, 13, sub);
        }
        txt(a->desc, 44, y + 42, 500, 0, 13, sub);
        snprintf(tag, sizeof tag, "%s%s", a->plugins ? (a->plugins == 3 ? "USB STICK + INTERNAL" : a->plugins == 2 ? "INTERNAL" : "USB STICK")
                 : !strcmp(a->source, "official") ? "PIONEER"
                 : g_612 && !strcmp(a->source, "stick") ? (g_612_usb ? "USB STICK" : "INTERNAL") : !strcmp(a->source, "embedded") ? "BUILT IN"
                 : !strcmp(a->source, "usb") ? "USB STICK" : !strcmp(a->source, "internal") ? "INTERNAL"
                 : internal_session() ? "INTERNAL" : (g_internal[0] || strstr(g_folder, "/media/")) ? "USB STICK" : "INTERNAL",
                 resolve(g_default) == top + i ? "  -  DEFAULT" : "");
        if (g_612 ? strcmp(a->kernel, "6.12") != 0 : !strcmp(a->kernel, "6.12")) {   /* a second tag line: this one */
            txt(tag, 556, y + 22, 200, 2, 13, sub);                                  /* restarts the unit */
            txt(g_612 ? "RESTART" : "LINUX 6.12", 556, y + 40, 200, 2, 13, sub);
        } else txt(tag, 556, y + 30, 200, 2, 13, sub);
    }
    if (top > 0) txt("^", SCREEN_W - 40, y0 - 8, 20, 1, 16, C_DIM);
    if (top + rows < g_napps) txt("v", SCREEN_W - 40, y0 + rows * rh + 8, 20, 1, 16, C_DIM);
    txt(msg && *msg ? msg : g_612 ? "TURN TO MOVE   -   PUSH OR PLAY TO START   -   BACK: PIONEER (RESTART)"
        : g_internal[0] ? "TURN TO MOVE   -   PUSH: CHOOSE   -   PLAY: START   -   BACK: PIONEER"
                                          : "TURN TO MOVE   -   PUSH OR PLAY TO START   -   BACK: PIONEER", 0, 452, SCREEN_W, 1, 14, C_DIM);
}

static void draw_notice(const app_t *a, int secs)    /* before every power-on auto-start (user 2026-12-18) */
{
    char l1[160], l2[32];
    int w;
    draw_boot("");
    snprintf(l1, sizeof l1, "Starting %s%s", a->name, !strcmp(a->kernel, "6.12") ? " (Linux 6.12)" : "");
    txt(l1, 0, 372, SCREEN_W, 1, 20, C_TEXT);
    txt("press any button for the menu", 0, 400, SCREEN_W, 1, 14, C_DIM);
    snprintf(l2, sizeof l2, "%d", secs);
    txt(l2, 0, 446, SCREEN_W, 1, 22, C_TEXT);
    w = (SCREEN_W - 240) * secs / 5;                  /* the countdown bar */
    gfx_fill(g_c, 120, 458, SCREEN_W - 240, 4, C_PAD);
    gfx_fill(g_c, 120, 458, w, 4, C_ACCENT);
}

/* ---------- the chosen app's splash (splash= in app.ini: 800x480, 24/32-bit uncompressed BMP or PNG) ---------- */
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static image_t *bmp_load(const char *path, char *why, size_t wl)
{
    FILE *f = fopen(path, "rb");
    uint8_t h[54], *row = NULL;
    image_t *im = NULL;
    long w, hh, off, bpp, comp, stride, y, x, n;
    int topdown;
    if (!f) { snprintf(why, wl, "cannot open"); return NULL; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (fread(h, 1, sizeof h, f) != sizeof h || h[0] != 'B' || h[1] != 'M' || rd32(h + 14) < 40) { snprintf(why, wl, "not a BMP"); goto out; }
    off = (long)rd32(h + 10); w = (int32_t)rd32(h + 18); hh = (int32_t)rd32(h + 22);
    bpp = h[28] | h[29] << 8; comp = (long)rd32(h + 30);
    topdown = hh < 0; if (topdown) hh = -hh;
    if (w != SCREEN_W || hh != SCREEN_H) { snprintf(why, wl, "%ldx%ld, not %dx%d", w, hh, SCREEN_W, SCREEN_H); goto out; }
    if ((bpp != 24 && bpp != 32) || comp != 0 || (h[26] | h[27] << 8) != 1) { snprintf(why, wl, "not an uncompressed 24/32-bit BMP"); goto out; }
    stride = (w * bpp / 8 + 3) & ~3L;
    if (off < 54 || off + stride * hh > n) { snprintf(why, wl, "file too short"); goto out; }
    im = malloc(sizeof *im + (size_t)(w * hh) * sizeof(uint32_t)); row = malloc((size_t)stride);   /* one block, like png.c */
    if (!im || !row) { free(im); im = NULL; snprintf(why, wl, "no memory"); goto out; }
    im->px = (uint32_t *)(im + 1);
    im->w = (int)w; im->h = (int)hh;
    fseek(f, off, SEEK_SET);
    for (y = 0; y < hh; y++) {
        uint32_t *d = im->px + (topdown ? y : hh - 1 - y) * w;
        if (fread(row, 1, (size_t)stride, f) != (size_t)stride) { free(im); im = NULL; snprintf(why, wl, "read error"); goto out; }
        for (x = 0; x < w; x++) { const uint8_t *q = row + x * (bpp / 8); d[x] = 0xff000000u | (uint32_t)q[2] << 16 | (uint32_t)q[1] << 8 | q[0]; }
    }
out:
    free(row);
    fclose(f);
    return im;
}
static image_t *splash_load(const char *path, char *why, size_t wl)    /* NULL + why for anything not usable */
{
    const size_t n = strlen(path);
    image_t *im;
    if (n > 4 && !strcasecmp(path + n - 4, ".png")) {
        if (!(im = png_load(path))) { snprintf(why, wl, "not a PNG the menu can read"); return NULL; }
        if (im->w != SCREEN_W || im->h != SCREEN_H) { snprintf(why, wl, "%dx%d, not %dx%d", im->w, im->h, SCREEN_W, SCREEN_H); free(im); return NULL; }
        return im;
    }
    return bmp_load(path, why, wl);
}
/* what the screen shows from the choice until the app draws: the app's splash, else a neutral "Starting <name>" */
static void draw_launch(const app_t *a)
{
    char why[96] = "", l1[160];
    image_t *im = a->splash[0] ? splash_load(a->splash, why, sizeof why) : NULL;
    if (a->splash[0] && !im) logf_("%s: splash %s: %s (the plain screen instead)", a->id, a->splash, why);
    if (im) {
        gfx_fill(g_c, 0, 0, SCREEN_W, SCREEN_H, 0xff000000u);   /* under a PNG's transparent parts */
        gfx_blit(g_c, im, 0, 0, 100, 0);
        free(im);
        return;
    }
    draw_boot("");
    snprintf(l1, sizeof l1, "Starting %s ...", a->name);
    txt(l1, 0, 380, SCREEN_W, 1, 20, C_TEXT);
}

/* ---------- input ---------- */
#include "power_gate.h"
enum { IN_NONE, IN_UP, IN_DOWN, IN_GO, IN_BACK, IN_MODE, IN_PLAY, IN_TAP, IN_PAD, IN_POWER };
static int g_tap_x, g_tap_y, g_pad;       /* IN_TAP: screen position; IN_PAD: pad index 0.. */
static const char *g_keys; /* host tests: comma list (up, down, push, play, back, power, tap:X:Y, pad:N, usb:out,
                            * usb:in; busy:power = POWER while an installation or another long operation runs) */
static int host_key(void)
{
    char k[24];
    int n = 0;
    if (!g_keys || !*g_keys) return -1;
    while (*g_keys && *g_keys != ',' && n < 23) k[n++] = *g_keys++;
    k[n] = 0;
    if (*g_keys == ',') g_keys++;
    if (!strncmp(k, "usb:", 4)) {                         /* the stick pulled / put in again while the menu waits */
        char out[400];
        snprintf(out, sizeof out, "%s.out", g_usb);
        if (strcmp(k, "usb:in") ? rename(g_usb, out) : rename(out, g_usb)) logf_("TEST: %s failed", k);
    }
    if (sscanf(k, "tap:%d:%d", &g_tap_x, &g_tap_y) == 2) return IN_TAP;
    if (sscanf(k, "pad:%d", &g_pad) == 1) return IN_PAD;
    return !strcmp(k, "up") ? IN_UP : !strcmp(k, "down") ? IN_DOWN : !strcmp(k, "push") ? IN_GO : !strcmp(k, "play") ? IN_PLAY
         : !strcmp(k, "back") ? IN_BACK : !strcmp(k, "power") ? IN_POWER : IN_NONE;
}
#ifndef E16_HOST
static int g_btn_mode = -1, g_btn_sel = -1, g_btn_play = -1, g_btn_back = -1, g_btn_power = -1;
static pg_t g_power = { -1, -1, 0, 0 };
static long now_ms(void);
static uint8_t g_prev[PANEL_BUTTONS];
static void find_buttons(void)
{
    int i;
    for (i = 0; i < PANEL_BUTTONS; i++) {
        const char *n = panel_button_name(i);
        if (!strcmp(n, "mode")) g_btn_mode = i;
        else if (!strcmp(n, "selector")) g_btn_sel = i;
        else if (!strcmp(n, "play")) g_btn_play = i;
        else if (!strcmp(n, "back")) g_btn_back = i;
        else if (!strcmp(n, "power")) g_btn_power = i;
    }
}
/* the touch panel, raw -> screen: the unit's calibration (stock's files, read only), else our unit's values (the same
 * mapping as juce/app/TouchCal.h, in short). A tap counts once 4 frames in a row read pressed, and only after the panel
 * read untouched since the last one (a held finger is one tap). */
static int g_tcal[8] = { 937, 103, 47, 88, 937, 876, 57, 832 };   /* raw x0,y0 .. x3,y3: TL, TR, BL, BR */
static int g_touch_run, g_touch_armed = 1;
static void touch_cal_load(void)
{
    static const char *files[2] = { "/root/data/userTouchCalibration.xml", "/root/data/touchcalibration.xml" };
    int f, i;
    for (f = 0; f < 2; f++) {
        FILE *fp = fopen(files[f], "r");
        char buf[2048];
        size_t n;
        int v[8], ok = 1;
        if (!fp) continue;
        n = fread(buf, 1, sizeof buf - 1, fp); buf[n] = 0; fclose(fp);
        for (i = 0; i < 8 && ok; i++) {
            char key[40];
            const char *q;
            snprintf(key, sizeof key, "CALIB_VALUE_TOUCH_%c%d=\"", i % 2 ? 'Y' : 'X', i / 2);
            if (!(q = strstr(buf, key))) ok = 0;
            else { v[i] = atoi(q + strlen(key)); if (v[i] < 0 || v[i] > 1023) ok = 0; }
        }
        if (ok && v[0] > 0x200 && v[1] < 0x200 && v[2] < 0x200 && v[3] < 0x200 && v[4] > 0x200 && v[5] > 0x200 && v[6] < 0x200 && v[7] > 0x200) {
            memcpy(g_tcal, v, sizeof v); logf_("touch: calibration from %s", files[f]); return;
        }
    }
    logf_("touch: built-in calibration");
}
static void touch_map(int rx, int ry, int *x, int *y)
{
    const double l = (g_tcal[0] + g_tcal[4]) / 2.0, r = (g_tcal[2] + g_tcal[6]) / 2.0;
    const double t = (g_tcal[1] + g_tcal[3]) / 2.0, b = (g_tcal[5] + g_tcal[7]) / 2.0;
    double fx = 40 + (rx - l) * (720.0 / (r - l)), fy = 29 + (ry - t) * (405.0 / (b - t));
    *x = fx < 0 ? 0 : fx > 799 ? 799 : (int)fx;
    *y = fy < 0 ? 0 : fy > 479 ? 479 : (int)fy;
}
static int panel_input(int *mode_held)
{
    panel_state_t ps;
    int ev = IN_NONE, i;
    panel_take(&ps);
    if (mode_held) *mode_held = g_btn_mode >= 0 && ps.buttons[g_btn_mode];
    if (ps.enc_delta[6] > 0) ev = IN_DOWN; else if (ps.enc_delta[6] < 0) ev = IN_UP;
    for (i = 0; i < PANEL_BUTTONS; i++) {
        if (ps.buttons[i] && !g_prev[i]) {
            if (i == g_btn_sel) ev = IN_GO;
            else if (i == g_btn_play) ev = IN_PLAY;
            else if (i == g_btn_back) ev = IN_BACK;
        }
        g_prev[i] = ps.buttons[i];
    }
    if (g_btn_power >= 0 && ps.ok >= 3 && pg_feed(&g_power, ps.buttons[g_btn_power], now_ms())) ev = IN_POWER;
    for (i = 0; i < ps.n_pad_events && i < 32 && ev == IN_NONE; i++)
        if (ps.pad_events[i].down) { g_pad = ps.pad_events[i].pad; ev = IN_PAD; }
    for (i = 0; i < ps.n_touch && i < 16; i++) {
        const int rx = ps.touch[i].x, ry = ps.touch[i].y;
        if (rx >= 10 && rx <= 1000 && ry >= 10 && ry <= 1000) {
            if (++g_touch_run == 4 && g_touch_armed && ev == IN_NONE) { touch_map(rx, ry, &g_tap_x, &g_tap_y); g_touch_armed = 0; ev = IN_TAP; }
        } else { g_touch_run = 0; g_touch_armed = 1; }
    }
    return ev;
}
static void input_flush(void)      /* after a long copy: what was pressed meanwhile is dropped */
{
    panel_state_t ps;
    int i;
    panel_take(&ps);
    for (i = 0; i < PANEL_BUTTONS; i++) g_prev[i] = ps.buttons[i];
    g_touch_run = 0; g_touch_armed = 0;              /* a finger still down is not a new tap */
}
#endif
/* POWER while the menu works and does not look at the panel itself (a copy, a comparison, a removal: one sync alone can take seconds):
 * a thread of its own reads the button. A press is kept in g_power_off and the menu switches off when the work is done. */
static int g_panel_up;
static volatile int g_power_off;            /* POWER above the list: every screen closes, the menu ends with it */
static void busy_power(void) { g_power_off = 1; logf_("POWER: switching off when this is done"); }
#ifdef E16_HOST
static void busy_key(void)
{
    if (g_power_off || !g_keys || strncmp(g_keys, "busy:power", 10)) return;
    g_keys += g_keys[10] == ',' ? 11 : 10;
    busy_power();
}
static void busy_begin(void) {}
static void busy_end(void) { busy_key(); }
#else
static volatile int g_busy;
static pthread_t g_busy_thr;
static void *busy_loop(void *arg)
{
    panel_state_t ps;
    (void)arg;
    while (g_busy) {
        panel_take(&ps);
        if (g_btn_power >= 0 && ps.ok >= 3 && pg_feed(&g_power, ps.buttons[g_btn_power], now_ms()) && !g_612) busy_power();
        usleep(10000);
    }
    return NULL;
}
static void busy_begin(void)
{
    if (!g_panel_up || g_busy) return;
    g_busy = 1;
    if (pthread_create(&g_busy_thr, NULL, busy_loop, NULL)) { g_busy = 0; logf_("POWER is not read while this runs"); }
}
static void busy_end(void)                  /* what else was pressed meanwhile is dropped */
{
    if (g_busy) { g_busy = 0; pthread_join(g_busy_thr, NULL); }
    if (g_panel_up) input_flush();
}
#endif

static long now_ms(void);
#if !defined(E16_HOST) && !defined(E16_612)
/* ---------- the X pointer: hidden over the official software (it draws the X cross otherwise, after we started it
 * outside its own start script). libX11 loaded at run time; the blank cursor is kept after we disconnect. ---------- */
#include <dlfcn.h>
typedef struct { unsigned long pixel; unsigned short red, green, blue; char flags, pad; } e16_xcolor;
static int cursor_off(int seconds)
{
    void *lib = dlopen("libX11.so.6", RTLD_NOW);
    void *(*open_)(const char *); int (*screen_)(void *); unsigned long (*root_)(void *, int);
    unsigned long (*pixmap_)(void *, unsigned long, unsigned, unsigned, unsigned);
    unsigned long (*pcursor_)(void *, unsigned long, unsigned long, e16_xcolor *, e16_xcolor *, unsigned, unsigned);
    int (*define_)(void *, unsigned long, unsigned long); int (*flush_)(void *); int (*close_)(void *); int (*mode_)(void *, int);
    int (*tree_)(void *, unsigned long, unsigned long *, unsigned long *, unsigned long **, unsigned *); int (*free_)(void *);
    void *d; unsigned long root, pix, cur; e16_xcolor black; long t0;
    int n = 0;
    if (!lib) { logf_("cursor: no libX11"); return 1; }
    open_ = dlsym(lib, "XOpenDisplay"); screen_ = dlsym(lib, "XDefaultScreen"); root_ = dlsym(lib, "XRootWindow");
    pixmap_ = dlsym(lib, "XCreatePixmap"); pcursor_ = dlsym(lib, "XCreatePixmapCursor"); define_ = dlsym(lib, "XDefineCursor");
    flush_ = dlsym(lib, "XFlush"); close_ = dlsym(lib, "XCloseDisplay"); mode_ = dlsym(lib, "XSetCloseDownMode");
    tree_ = dlsym(lib, "XQueryTree"); free_ = dlsym(lib, "XFree");
    if (!open_ || !screen_ || !root_ || !pixmap_ || !pcursor_ || !define_ || !flush_ || !close_ || !mode_ || !tree_ || !free_) return 1;
    if (!(d = open_(":0"))) { logf_("cursor: no X display"); return 1; }
    root = root_(d, screen_(d));
    pix = pixmap_(d, root, 1, 1, 1);
    memset(&black, 0, sizeof black);
    cur = pcursor_(d, pix, pix, &black, &black, 0, 0);
    mode_(d, 1);                                       /* RetainPermanent: the blank cursor outlives this client */
    t0 = now_ms();
    do {                                               /* the root + every top-level window (the app's appears later) */
        unsigned long r2, par, *kids = NULL; unsigned nk = 0, i;
        define_(d, root, cur);
        if (tree_(d, root, &r2, &par, &kids, &nk)) { for (i = 0; i < nk; i++) define_(d, kids[i], cur); if (kids) free_(kids); }
        flush_(d); n++;
        if (now_ms() - t0 < seconds * 1000L) usleep(500000);
    } while (now_ms() - t0 < seconds * 1000L);
    close_(d);
    logf_("cursor: hidden (%d passes)", n);
    return 0;
}
#endif
#ifndef E16_HOST
/* the front panel's HARD MUTE (TX 0x66 bit 0, src/panel.c; the same frame Jim's launcher sends as TX[102]) before a
 * switch to 6.12, so the analog outputs do not pop. on: the bit is set, a few frames are clocked out, and the panel is
 * NOT closed (closing sends an all-zero frame = unmuted); the sub-MCU keeps the last frame. off (an aborted switch):
 * a normal frame, then a normal close. Only /dev/subucom_spi0.1 (chip select 1), as always. */
static long now_ms(void);
static int analog_mute(int on)
{
    long t0;
    unsigned f0;
    if (panel_open() != 0) { logf_("mute: panel not opened"); return 1; }
    if (on) panel_request_hard_mute(0x53544259u);         /* panel.c's confirmation word ("STBY") */
    /* panel.c's TX thread sends a changed frame at once, then one every 100 ms when nothing changes: the old wait
     * (5 frames within 300 ms) could see 3 at most, so every mute was reported failed although the mute frame had gone
     * out (unit log 2026-12-20, every launch: "mute failed"). 2 frames after the request = the frame with the bit plus
     * one more; 600 ms is room for both at the idle rate. */
    f0 = panel_tx_frames();
    for (t0 = now_ms(); now_ms() - t0 < 600 && panel_tx_frames() - f0 < 2; ) usleep(5000);
    if (panel_tx_frames() - f0 < 2) { logf_("mute: %u frames sent in 600 ms (2 needed)", panel_tx_frames() - f0); return 1; }
    if (!on) panel_close();
    logf_("mute: %s (%u frames in %ld ms)", on ? "hard mute on (TX 0x66 bit 0)" : "off", panel_tx_frames() - f0, now_ms() - t0);
    return 0;
}
#ifndef E16_612
/* the power off: HARD MUTE, then the standby bit in every frame until the sub-MCU cuts the power. Every drive is
 * read-only by now (standby.sh). 1 = still on after 20 s. */
static int panel_standby(void)
{
    if (analog_mute(1)) return 1;
    logf_("standby: asked");
    panel_request_standby(0x53544259u);
    sleep(20);
    logf_("standby: still on after 20 s");
    return 1;
}
#endif
#endif
static long now_ms(void) { struct timeval tv; gettimeofday(&tv, NULL); return tv.tv_sec * 1000L + tv.tv_usec / 1000; }

/* the 5 s notice before every power-on auto-start (6.12 apps since 2026-12-17, all apps since 2026-12-18, user):
 * 1 = start it, 0 = the menu, -3 = POWER.
 * Any other button, pad, knob turn or touch = the menu. Host build: any --keys entry = a press; no waiting. */
static const char *g_render_notice;          /* host tests: the notice's first frame to this file */
static void render_out(const char *path);
static int k612_notice(const app_t *a)
{
    int s;
#ifndef E16_HOST
    uint8_t base[PANEL_BUTTONS];
    panel_state_t ps;
    ng_t g;
    int i;
    memset(base, 0, sizeof base);
    if (g_panel_up) { panel_take(&ps); for (i = 0; i < PANEL_BUTTONS; i++) base[i] = ps.buttons[i] ? 1 : 0; }  /* held from before: not a press */
    ng_start(&g, now_ms());
#endif
    for (s = 5; s > 0; s--) {
        draw_notice(a, s);
        present();
#ifdef E16_HOST
        if (s == 5 && g_render_notice) render_out(g_render_notice);
        if (g_keys && *g_keys) return host_key() == IN_POWER ? -3 : 0;
#else
        {
            const long t0 = now_ms();
            while (now_ms() - t0 < 1000) {
                long t;
                if (!g_panel_up) { usleep(20000); continue; }
                panel_take(&ps);
                t = now_ms();
                /* POWER: its own rule (power_gate.h), which knows a press from the bit's resting level after a second */
                if (g_btn_power >= 0 && ps.ok >= 3 && pg_feed(&g_power, ps.buttons[g_btn_power], t)) { logf_("notice: POWER after %ld ms", t - g.t0); return -3; }
                /* the grace time (notice_gate.h): stale knob turns and pad hits are drained, not taken */
                for (i = 0; i < PANEL_BUTTONS; i++)
                    if (! (i == g_btn_power && g_power.idle >= 0) && ng_button(&g, t, ps.buttons[i], &base[i])) { logf_("notice: button %d (%s) pressed after %ld ms: the menu", i, panel_button_name(i), t - g.t0); return 0; }
                if (!ng_in_grace(&g, t)) {
                    for (i = 0; i < 7; i++) if (ps.enc_delta[i]) { logf_("notice: knob %d turned (%d) after %ld ms: the menu", i, ps.enc_delta[i], t - g.t0); return 0; }
                    for (i = 0; i < ps.n_pad_events && i < 32; i++)
                        if (ps.pad_events[i].down) { logf_("notice: pad %d hit after %ld ms: the menu", ps.pad_events[i].pad, t - g.t0); return 0; }
                }
                for (i = 0; i < ps.n_touch && i < 16; i++) {
                    const int had_first = g.have_first;
                    if (ng_touch(&g, t, ps.touch[i].x, ps.touch[i].y)) {
                        logf_("notice: touch pressed (raw %d,%d, %d frames in a row) after %ld ms: the menu", g.last_x, g.last_y, g.run, t - g.t0);
                        return 0;
                    }
                    if (!had_first) logf_("notice: touch first reading raw %d,%d (%s)", g.first_x, g.first_y, ng_touch_pressed(g.first_x, g.first_y) ? "pressed: ignored until lifted" : "idle");
                }
                usleep(10000);
            }
        }
#endif
    }
    return 1;
}

static const char *g_render_launch;           /* host tests: the launch screen to this file */
static void render_out(const char *path);
static void show_launch(int k)
{
    draw_launch(&g_apps[k]);
    present();
    if (g_render_launch) render_out(g_render_launch);
    logf_("launch screen: %s", g_apps[k].splash[0] ? g_apps[k].splash : "plain (no splash)");
}
static void render_out(const char *path)
{
    FILE *f = fopen(path, "wb");
    int i;
    if (!f) return;
    fprintf(f, "P6 %d %d 255\n", SCREEN_W, SCREEN_H);
    for (i = 0; i < SCREEN_W * SCREEN_H; i++) { const uint32_t p = g_c->px[i]; const unsigned char b[3] = { p >> 16, p >> 8, p }; fwrite(b, 1, 3, f); }
    fclose(f);
}

/* ---------- app actions: RUN FROM USB / INSTALL TO INTERNAL / UPDATE FROM USB / REMOVE / ROLLBACK (user 2026-12-19) ----------
 * PUSH on an app that has more than RUN opens its action screen; PLAY still starts it at once. Every action runs
 * inside this menu process and comes back to the list: the 5 s countdown only runs before the list, never here.
 * The copying itself is boot/e16install.c (no drawing). */
enum { A_RUN, A_INSTALL, A_UPDATE, A_REMOVE, A_ROLLBACK, A_PREPARE, A_BACK };
typedef struct {
    int act[7], n;
    char info[2][160];
    int kernel_offer;          /* INSTALL / UPDATE: the stick's 6.12 kernel differs from the internal one */
    char stick_root[384];      /* where the stick's kernel/ is */
} acts_t;
static int g_host_end;         /* host tests: the keys ran out inside an action screen: no choice at all */
static const char *g_render_action;   /* host tests: each action screen's last frame to this file */
static const char *act_label(const app_t *a, int act)
{
    switch (act) {
    case A_RUN: return internal_session() && !from_usb(a) ? "RUN" : "RUN FROM USB";
    case A_INSTALL: return "INSTALL TO INTERNAL";
    case A_UPDATE: return "UPDATE FROM USB";
    case A_REMOVE: return "REMOVE";
    case A_ROLLBACK: return "ROLLBACK";
    case A_PREPARE: return "START WITHOUT THE STICK ...";
    default: return "BACK";
    }
}
static void ini_version(void *ctx, const char *k, const char *v) { if (!strcmp(k, "version")) snprintf(ctx, 24, "%s", v); }
/* [internal start] does this unit's start script look for the menu on the internal storage? (sp16boot/hook.sh). -1 = cannot tell (6.12) */
static int internal_start_ready(void)
{
    const char *p = getenv("E16_APL") ? getenv("E16_APL") : "/root/pdj/apl_start";
    char b[16384]; size_t n; FILE *f = fopen(p, "rb");
    if (!f) return -1;
    n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    return strstr(b, "/mnt/emmc/sp16boot") != NULL;
}
static void draw_wait(const char *what)
{
    draw_boot("");
    txt(what, 0, 380, SCREEN_W, 1, 18, C_TEXT);
    present();
}
/* INSTALL / UPDATE / "same version": the stick app a (its folder a->dir) against the internal apps/<id> */
static void install_actions(const app_t *a, acts_t *x)
{
    char t[512], tini[600], iv[24] = "";
    struct stat st;
    if (snprintf(t, sizeof t, "%s/apps/%s", g_internal, a->id) >= (int)sizeof t) return;
    snprintf(tini, sizeof tini, "%s/app.ini", t);
    if (!strcmp(a->kernel, "6.12")) {
        char kd[420];
        snprintf(kd, sizeof kd, "%s/kernel", x->stick_root);
        x->kernel_offer = e16i_kernel_offer(kd, g_internal);
    }
    if (lstat(t, &st)) { x->act[x->n++] = A_INSTALL; snprintf(x->info[0], sizeof x->info[0], "NOT ON THE INTERNAL STORAGE YET"); }
    else if (!S_ISDIR(st.st_mode) || stat(tini, &st)) {
        snprintf(x->info[0], sizeof x->info[0], "THE INTERNAL apps/%s HAS NO app.ini: NOT AN APP FOLDER, LEFT ALONE", a->id);
    } else {
        ini_read(tini, ini_version, iv);
        if (strcmp(iv, a->version)) {
            x->act[x->n++] = A_UPDATE;
            snprintf(x->info[0], sizeof x->info[0], "INTERNAL %s   ->   USB STICK %s", iv[0] ? iv : "(NO VERSION)", a->version[0] ? a->version : "(NO VERSION)");
        } else {
            int c;
            draw_wait("CHECKING THE FILES ...");
            busy_begin(); c = e16i_compare(a->dir, t); busy_end();
            if (c == 0) {
                snprintf(x->info[0], sizeof x->info[0], "THE SAME VERSION IS INSTALLED%s%s", a->version[0] ? ": " : "", a->version);
                if (x->kernel_offer) x->act[x->n++] = A_UPDATE;    /* its Linux is missing (APP ONLY, or a power cut between the two): it can still come */
            }
            else {
                x->act[x->n++] = A_UPDATE;
                snprintf(x->info[0], sizeof x->info[0], c > 0 ? "SAME VERSION NUMBER (%s), DIFFERENT FILES" : "VERSION %s; THE FILES COULD NOT BE COMPARED",
                         a->version[0] ? a->version : "NONE");
            }
        }
    }
    if (x->kernel_offer && x->n && (x->act[x->n - 1] == A_INSTALL || x->act[x->n - 1] == A_UPDATE))
        snprintf(x->info[1], sizeof x->info[1], "THE STICK ALSO HAS A LINUX 6.12 KERNEL THE INTERNAL STORAGE DOES NOT HAVE");
}
static void internal_actions(const app_t *a, acts_t *x)
{
    char ini[600];
    struct stat st;
    snprintf(ini, sizeof ini, "%s/app.ini", a->dir);
    if (e16i_has_prev(g_internal, a->id)) x->act[x->n++] = A_ROLLBACK;
    if (!stat(ini, &st)) x->act[x->n++] = A_REMOVE;
    else snprintf(x->info[1], sizeof x->info[1], "NO app.ini: NOT REMOVED FROM HERE");
}
static void app_actions(int k, acts_t *x)
{
    const app_t *a = &g_apps[k];
    memset(x, 0, sizeof *x);
    snprintf(x->stick_root, sizeof x->stick_root, "%s", stick_root());
    if (!a->where) {
        x->act[x->n++] = A_RUN;
        if (a->official || !strcmp(a->source, "embedded") || !g_internal[0]) return;   /* RUN only: PUSH starts it */
        if (internal_session()) internal_actions(a, x);
        else {
            install_actions(a, x);
        }
    } else if (from_usb(a)) {
        x->act[x->n++] = A_RUN;
        install_actions(a, x);
    } else internal_actions(a, x);
    x->act[x->n++] = A_BACK;
}

/* a screen of big rows (touch targets 752 x 54): returns the chosen row, -1 = BACK; host keys running out = -1 too */
#define ROWS_Y 206
#define ROW_H 60
static void draw_rows(const char *title, const char *sub, const char *i1, const char *i2, const char *const *labels, int n, int cur, int danger)
{
    int i;
    gfx_fill(g_c, 0, 0, SCREEN_W, SCREEN_H, C_BG);
    txt("SP-16", 24, 62, 120, 0, 30, C_CURSOR);
    txt("BOOT MENU", 24 + (g_have_text ? text_width("SP-16", 30) : 90) + 12, 62, 160, 0, 16, C_DIM);
    gfx_fill(g_c, 24, 80, SCREEN_W - 48, 1, C_PAD);
    txt(title, 24, 122, SCREEN_W - 48, 0, 26, C_TEXT);
    if (sub && *sub) txt(sub, 24, 146, SCREEN_W - 48, 0, 14, C_DIM);
    if (i1 && *i1) txt(i1, 24, 172, SCREEN_W - 48, 0, 14, C_TEXT);
    if (i2 && *i2) txt(i2, 24, 192, SCREEN_W - 48, 0, 13, C_DIM);
    for (i = 0; i < n; i++) {
        const int y = ROWS_Y + i * ROW_H, sel = i == cur;
        gfx_fill(g_c, 24, y, SCREEN_W - 48, ROW_H - 6, sel ? C_CURSOR : C_ROW);
        if (sel) gfx_fill(g_c, 24, y, 6, ROW_H - 6, danger && i == danger - 1 ? 0xffd0453au : C_DIM);
        txt(labels[i], 0, y + 35, SCREEN_W, 1, 20, sel ? 0xff111111u : C_TEXT);
    }
    txt("TURN TO MOVE   -   PUSH OR TAP TO CHOOSE   -   BACK: THE LIST", 0, 466, SCREEN_W, 1, 13, C_DIM);
}
static int rows_loop(const char *title, const char *sub, const char *i1, const char *i2, const char *const *labels, int n, int cur, int danger)
{
#ifndef E16_HOST
    /* a new screen: what was pressed before it (or a bounce of the press that opened it) does not count here */
    const long t_open = now_ms();
    if (g_panel_up) input_flush();
#endif
    if (g_power_off) return -1;                          /* pressed while the menu worked: no more screens */
    for (;;) {
        int ev;
        draw_rows(title, sub, i1, i2, labels, n, cur, danger);
        present();
#ifdef E16_HOST
        ev = host_key();
        if (ev < 0) { if (g_render_action) render_out(g_render_action); g_host_end = 1; return -1; }
#else
        ev = panel_input(NULL);
        if (ev == IN_NONE) { usleep(15000); continue; }
        if (now_ms() - t_open < 400 && ev != IN_POWER) continue;   /* the first 400 ms: nothing but POWER is taken */
#endif
        if (ev == IN_POWER && !g_612) { g_power_off = 1; return -1; }
        if (ev == IN_PAD && danger) continue;            /* a confirm: no pads (one hit must not pass it) */
        if (ev == IN_UP && cur > 0) cur--;
        else if (ev == IN_DOWN && cur < n - 1) cur++;
        else if (ev == IN_GO || ev == IN_PLAY) return cur;
        else if (ev == IN_BACK) return -1;
        else if (ev == IN_PAD && g_pad >= 0 && g_pad < n) return g_pad;
        else if (ev == IN_TAP && g_tap_x >= 24 && g_tap_x < SCREEN_W - 24 && g_tap_y >= ROWS_Y) {
            const int r = (g_tap_y - ROWS_Y) / ROW_H;
            if (r < n && (g_tap_y - ROWS_Y) % ROW_H < ROW_H - 6) return r;
        }
    }
}
/* plain-words result: wrapped over a few lines, one OK row */
static int show_result(const char *title, const char *msg)
{
    static const char *const ok[1] = { "OK" };
    char l[3][120] = { "", "", "" };
    const char *p = msg;
    int i;
    for (i = 0; i < 3 && *p; i++) {                      /* wrap at a space, about 90 characters a line */
        size_t n = strlen(p);
        if (n > 90) { n = 90; while (n > 40 && p[n] != ' ') n--; }
        snprintf(l[i], sizeof l[i], "%.*s", (int)n, p);
        p += n; while (*p == ' ') p++;
    }
    logf_("result: %s: %s", title, msg);
    {
        char both[260];
        snprintf(both, sizeof both, "%s%s%s", l[1], l[2][0] ? " " : "", l[2]);
        rows_loop(title, "", l[0], both, ok, 1, 0, 0);
    }
    return 0;
}
typedef struct { long last; const char *title; } progctx_t;
static void draw_progress(const char *title, int64_t done, int64_t total, const char *phase)
{
    char l[96];
    const int bw = SCREEN_W - 160;
    const int w = total > 0 ? (int)(bw * (done > total ? total : done) / total) : 0;
    draw_boot("");
    txt(title, 0, 330, SCREEN_W, 1, 22, C_TEXT);
    gfx_fill(g_c, 80, 362, bw, 20, C_ROW);
    gfx_fill(g_c, 80, 362, w, 20, C_ACCENT);
    {   /* total = copy + check: each phase shows its own MB */
        const double half = total / 2.0, d = strcmp(phase, "COPYING") ? done - half : done;
        snprintf(l, sizeof l, "%s   %.1f / %.1f MB", phase, (d < 0 ? 0 : d > half ? half : d) / 1048576.0, half / 1048576.0);
    }
    txt(l, 0, 410, SCREEN_W, 1, 14, C_DIM);
    txt(g_power_off ? "SWITCHES OFF WHEN THIS IS DONE" : "DO NOT SWITCH OFF OR PULL THE STICK", 0, 440, SCREEN_W, 1, 14, C_DIM);
}
static void on_progress(void *ctx, int64_t done, int64_t total, const char *phase)
{
    progctx_t *p = ctx;
    const long t = now_ms();
#ifdef E16_HOST
    busy_key();
    {   /* tests: one frame at about half way */
        static int shot;
        const char *f = getenv("E16_TEST_RENDER_PROGRESS");
        if (f && !shot && done * 2 >= total) { shot = 1; draw_progress(p->title, done, total, phase); render_out(f); }
    }
#endif
    if (t - p->last < 120 && done < total) return;     /* the screen at most ~8 times a second */
    p->last = t;
    draw_progress(p->title, done, total, phase);
    present();
}
/* runs one action; returns 1 = start the app (RUN), 0 = back to the list */
static int do_action(int k, const acts_t *x, int act)
{
    const app_t *a = &g_apps[k];
    char msg[256] = "", title[128];
    if (act == A_RUN) return 1;
    if (act == A_BACK) return 0;
    e16i_log = logf_;
    if (act == A_INSTALL || act == A_UPDATE) {
        int with_kernel = 0;
        char ksrc[420];
        progctx_t pc = { 0, NULL };
        snprintf(ksrc, sizeof ksrc, "%s/kernel", x->stick_root);
        if (x->kernel_offer) {
            static const char *const q[3] = { "COPY THE KERNEL TOO", "APP ONLY", "CANCEL" };
            char i1[160];
            int r;
            snprintf(i1, sizeof i1, "%s RUNS ON LINUX 6.12. THE STICK'S KERNEL IS NOT ON THE INTERNAL STORAGE.", a->name);
            r = rows_loop("ALSO COPY THE KERNEL?", "", i1, "The old kernel is kept as a backup, like the app.", q, 3, 0, 0);
            if (r < 0 || r == 2) return 0;
            with_kernel = r == 0;
        }
        snprintf(title, sizeof title, "%s %s", act == A_INSTALL ? "INSTALLING" : "UPDATING", a->name);
        pc.title = title;
        logf_("%s %s from %s%s", act == A_INSTALL ? "install" : "update", a->id, a->dir, with_kernel ? " + the kernel" : "");
        draw_progress(title, 0, 1, "COPYING"); present();
        busy_begin();
        if (e16i_install(g_internal, a->id, a->dir, with_kernel ? ksrc : NULL, on_progress, &pc, msg, sizeof msg)) {
            busy_end();
            return show_result(act == A_INSTALL ? "NOT INSTALLED" : "NOT UPDATED", msg);
        }
        if (e16i_install_boot(g_internal, x->stick_root, a->id, msg, sizeof msg)) {
            char m2[250]; snprintf(m2, sizeof m2, "%s is on the internal storage, but not its start: %s", a->name, msg);
            busy_end();
            return show_result("NOT FINISHED", m2);
        }
        busy_end();
        if (!internal_session() && internal_start_ready() == 0) {
            snprintf(msg, sizeof msg, "%s %s is on the internal storage. This unit's start script does not look there yet, so it still starts from the stick (BOOT.md, Internal).", a->name, a->version);
            return show_result("INSTALLED, ONE STEP LEFT", msg);
        }
        {
            char p[420];
            const int left = plugins_at(x->stick_root, p, sizeof p) && !plugins_at(g_internal, p, sizeof p);
            snprintf(msg, sizeof msg, "%s %s is on the internal storage now%s.%s%s", a->name, a->version, with_kernel ? ", with the Linux 6.12 kernel" : "",
                     act == A_UPDATE ? " The version before is kept for ROLLBACK." : "",
                     left ? " The stick's plug-ins are not: PLUG-INS in the list installs them." : "");
        }
        return show_result(act == A_INSTALL ? "INSTALLED" : "UPDATED", msg);
    }
    if (act == A_REMOVE) {
        static const char *const q[2] = { "CANCEL", "REMOVE" };
        char i1[160];
        int r;
        snprintf(i1, sizeof i1, "REMOVE %s FROM THE INTERNAL STORAGE?", a->name);
        if (rows_loop("REMOVE?", a->version, i1, "Its data folder is kept. Its backup (ROLLBACK) goes too.", q, 2, 0, 2) != 1) return 0;
        draw_wait("REMOVING ...");
        busy_begin(); r = e16i_remove(g_internal, a->id, msg, sizeof msg); busy_end();
        if (r) return show_result("NOT REMOVED", msg);
        snprintf(msg, sizeof msg, "%s was removed from the internal storage. Its data is kept.", a->name);
        return show_result("REMOVED", msg);
    }
    if (act == A_ROLLBACK) {
        char pv[24] = "", pini[600];
        int r;
        snprintf(pini, sizeof pini, "%s/.install/%s.prev/app.ini", g_internal, a->id);
        ini_read(pini, ini_version, pv);
        draw_wait("ROLLING BACK ...");
        busy_begin(); r = e16i_rollback(g_internal, a->id, msg, sizeof msg); busy_end();
        if (r) return show_result("NOT ROLLED BACK", msg);
        snprintf(msg, sizeof msg, "%s is back to %s. ROLLBACK again returns to %s.", a->name, pv[0] ? pv : "the version before",
                 a->version[0] ? a->version : "the newer one");
        return show_result("ROLLED BACK", msg);
    }
    return 0;
}
/* PUSH on PLUG-INS. The stick's go in beside what is there already; the stick stays as it is */
static void plugins_screen(const app_t *a)
{
    char src[420], in[420], msg[256] = "", i1[160];
    const char *labels[3];
    int act[3], n = 0, same = 1, r, known = 0;
    e16i_plugins_t c = { 0 };
    plugins_at(stick_root(), src, sizeof src); plugins_at(g_internal, in, sizeof in);
    if (a->plugins == 3) { draw_wait("CHECKING THE FILES ..."); busy_begin(); known = !e16i_plugins_compare(src, g_internal, &c); busy_end(); same = known && !c.fresh && !c.differ; }
    if (a->plugins == 1) act[n++] = A_INSTALL;
    if (a->plugins == 3 && !same) act[n++] = A_UPDATE;
    if (a->plugins & 2) act[n++] = A_REMOVE;
    act[n++] = A_BACK;
    for (r = 0; r < n; r++) labels[r] = act_label(a, act[r]);
    snprintf(i1, sizeof i1, "%s", a->plugins == 1 ? "NOT ON THE INTERNAL STORAGE YET" : a->plugins == 2 ? "THE STICK IS NOT IN, OR HAS NO PLUG-INS"
             : same ? "THE STICK'S PLUG-INS ARE ALL INSIDE" : "THE STICK HAS PLUG-INS THAT ARE NOT INSIDE, OR OTHER VERSIONS");
    logf_("plug-ins: %s%s%s%s%s | %s", labels[0], n > 1 ? " / " : "", n > 1 ? labels[1] : "", n > 2 ? " / " : "", n > 2 ? labels[2] : "", i1);
    r = rows_loop("PLUG-INS", "THE Plugins FOLDER, SHARED BY EVERY PROGRAM", i1, "WITH THE STICK IN, PROGRAMS CAN ALSO USE THEM FROM THE STICK.", labels, n, 0, 0);
    if (r < 0 || act[r] == A_BACK) return;
    e16i_log = logf_;
    if (act[r] == A_REMOVE) {
        static const char *const q[2] = { "CANCEL", "REMOVE" };
        if (a->plugins == 2) snprintf(i1, sizeof i1, "THE STICK IS NOT IN, OR HAS NO PLUG-INS: THESE ARE THE ONLY COPIES THE MENU CAN SEE");
        else if (!known) snprintf(i1, sizeof i1, "THE FILES COULD NOT BE COMPARED: SOME MAY NOT BE ON THE STICK");
        else if (c.inside || c.differ) snprintf(i1, sizeof i1, "NOT ON THE STICK: %d   -   THERE IN ANOTHER VERSION: %d", c.inside, c.differ);
        else snprintf(i1, sizeof i1, "ALL OF THEM ARE ON THE STICK TOO");
        logf_("plug-ins: remove? %s", i1);
        if (rows_loop("REMOVE?", "ALL PLUG-INS ON THE INTERNAL STORAGE", i1, "The stick's and your presets are kept. Projects need their plug-ins to sound.", q, 2, 0, 2) != 1) return;
        draw_wait("REMOVING ...");
        busy_begin(); r = e16i_plugins_remove(g_internal, msg, sizeof msg); busy_end();
        if (r) show_result("NOT REMOVED", msg);
        else show_result("REMOVED", "The plug-ins were removed from the internal storage.");
    } else {
        progctx_t pc = { 0, act[r] == A_INSTALL ? "INSTALLING THE PLUG-INS" : "UPDATING THE PLUG-INS" };
        int bad;
        if (act[r] == A_UPDATE && (!known || c.differ)) {
            static const char *const q[2] = { "CANCEL", "UPDATE" };
            if (known) snprintf(i1, sizeof i1, "%d FILE%s INSIDE WILL BE REPLACED BY THE STICK'S. NO BACKUP IS KEPT.", c.differ, c.differ == 1 ? "" : "S");
            else snprintf(i1, sizeof i1, "THE FILES COULD NOT BE COMPARED. THE STICK'S REPLACE THOSE INSIDE. NO BACKUP IS KEPT.");
            logf_("plug-ins: update? %s %s", i1, c.names);
            if (rows_loop("UPDATE THE PLUG-INS?", "THE ONES THAT ARE ONLY INSIDE ARE KEPT", i1, c.names, q, 2, 0, 2) != 1) return;
        }
        draw_progress(pc.title, 0, 1, "COPYING"); present();
        busy_begin();
        bad = e16i_plugins_install(g_internal, src, on_progress, &pc, msg, sizeof msg);
        busy_end();
        if (bad) show_result(act[r] == A_INSTALL ? "NOT INSTALLED" : "NOT UPDATED", msg);
        else show_result(act[r] == A_INSTALL ? "INSTALLED" : "UPDATED", "The stick's plug-ins are on the internal storage now. Programs started without the stick can use them.");
    }
}
/* PUSH on an app: its action screen (or RUN at once when that is all there is). 1 = start it, 0 = the list */
static int app_screen(int k)
{
    acts_t x;
    const char *labels[6];
    char sub[160];
    int i, r;
    const app_t *a = &g_apps[k];
    if (a->plugins) { plugins_screen(a); return 0; }
    app_actions(k, &x);
    if (x.n == 1 && x.act[0] == A_RUN) return 1;
    {
        char all[200] = "";
        for (i = 0; i < x.n; i++) {
            labels[i] = act_label(a, x.act[i]);
            snprintf(all + strlen(all), sizeof all - strlen(all), "%s%s", i ? " / " : "", labels[i]);
        }
        logf_("%s@%s: actions %s%s%s%s%s", a->id, a->source, all, x.info[0][0] ? " | " : "", x.info[0], x.info[1][0] ? " | " : "", x.info[1]);
    }
    snprintf(sub, sizeof sub, "%s%s%s%s", a->version[0] ? "VERSION " : "", a->version, a->version[0] ? "   -   " : "",
             from_usb(a) ? "ON THE USB STICK" : !strcmp(a->source, "internal") ? "ON THE INTERNAL STORAGE"
             : internal_session() ? "ON THE INTERNAL STORAGE" : "ON THE USB STICK");
    r = rows_loop(a->name, sub, x.info[0], x.info[1], labels, x.n, 0, 0);
    if (r < 0) return 0;
    logf_("%s@%s: %s", a->id, a->source, act_label(a, x.act[r]));
    return do_action(k, &x, x.act[r]);
}

/* [menu612] the heartbeat the 6.12 init watches (contract 0.3: a change at least every 10 s, 30 s = stopped): a counter
 * written to BOOTMENU_BEAT_FILE at most once a second, also while the menu only waits for input */
static char g_beat[384];
static int g_cur0 = -1;
static void menu612_beat(void)
{
    static long last = -1, n;
    char t[400];
    FILE *f;
    const long now = (long)time(NULL);
    if (!g_beat[0] || now == last) return;
#if !defined(E16_HOST) && defined(E16_612)
    if (g_panel_up) {   /* only while the panel still answers: a menu nobody can use must not look alive to the init */
        static int ok_last = -1;
        const int ok = panel_rx_ok();
        if (ok == ok_last) return;
        ok_last = ok;
    }
#endif
    last = now;
    snprintf(t, sizeof t, "%s.tmp", g_beat);
    if (!(f = fopen(t, "w"))) return;
    fprintf(f, "%ld\n", ++n);
    fclose(f);
    rename(t, g_beat);
}
/* the list again, read afresh, the cursor on the same row when it is still there; -1 = nothing left to list */
static int relist(int cur)
{
    char id[48], src[16];
    int j;
    snprintf(id, sizeof id, "%s", g_apps[cur].id); snprintf(src, sizeof src, "%s", g_apps[cur].source);
    discover();
    for (j = 0; j < g_napps; j++) if (!strcmp(g_apps[j].id, id) && !strcmp(g_apps[j].source, src)) return j;
    return cur < g_napps ? cur : g_napps - 1;
}
/* Power-on, the program to start is on the stick and the stick is not mounted yet: it gets a few seconds. (Also with
 * default=none: what a 6.12 program left for the menu, bootmenu.next, is on that stick.) 1 = go on, 0 = a button was pressed
 * meanwhile: the menu, -3 = POWER */
#define USB_WAIT_MS 6000
static int wait_for_usb(void)
{
    const char *at = strchr(g_default, '@');
    long t0 = now_ms(), max = USB_WAIT_MS;
#ifndef E16_HOST
    uint8_t held[PANEL_BUTTONS] = { 0 };
#endif
    if (!g_usb[0] || !internal_session() || usb_in() || !(last_on_usb() || (at && !strcmp(at, "@usb")))) return 1;
#ifdef E16_HOST
    max = getenv("E16_TEST_USB_WAIT_MS") ? atol(getenv("E16_TEST_USB_WAIT_MS")) : 0;
#else
    if (g_panel_up) { input_flush(); memcpy(held, g_prev, sizeof held); }
#endif
    logf_("%s is on the USB stick: waiting for the stick", last_on_usb() ? g_last : g_default);
    draw_boot("WAITING FOR THE USB STICK   -   PRESS ANY BUTTON FOR THE MENU");
    present();
    while (!usb_in() && now_ms() - t0 < max) {
#ifdef E16_HOST
        if (g_keys && *g_keys) return host_key() == IN_POWER ? -3 : 0;
#else
        if (g_panel_up) {                                   /* every button, also one that does nothing in the list */
            const int ev = panel_input(NULL);
            int i, hit = ev != IN_NONE;
            if (ev == IN_POWER) return -3;
            for (i = 0; i < PANEL_BUTTONS; i++) {
                if (i != g_btn_power && g_prev[i] && !held[i]) hit = 1;
                held[i] = g_prev[i];
            }
            if (hit) { logf_("the wait for the stick: a button: the menu"); return 0; }
        }
#endif
        usleep(10000);
    }
    if (usb_in()) { logf_("the USB stick is in after %ld ms", now_ms() - t0); discover(); }
    else {
        logf_("no USB stick in %ld ms", now_ms() - t0);
        if (strcmp(g_default, "none"))
            snprintf(g_message, sizeof g_message, "THE LAST PROGRAM IS ON THE USB STICK: PUT IT IN, OR CHOOSE ANOTHER");
    }
    return 1;
}
/* POWER: the picture, and the exit code with which the runner closes the drives and switches the unit off */
static int menu_power(const char *render)
{
    logf_("POWER: switching off");
    draw_boot("SWITCHING OFF"); present();
    if (render) render_out(render);
    return 7;
}
/* the interactive part: returns the chosen index, -1 = give back to stock, -2 = the session folder went away, -3 = POWER */
static int menu_loop(const char *render)
{
    int cur = 0, top = 0, back_armed = 0, d = resolve("default");
    long usb_t = now_ms();
    if (d >= 0) cur = d;
    if (g_cur0 >= 0 && g_cur0 < g_napps) cur = g_cur0;   /* [menu612] the app that quit */
    for (;;) {
        int ev;
        struct stat st;
        if (top > cur) top = cur;
        if (cur >= top + 6) top = cur - 5;
        draw_menu(cur, top, back_armed ? (g_612 ? "BACK AGAIN: RESTART INTO THE PIONEER SOFTWARE" : "BACK AGAIN: START THE PIONEER SOFTWARE") : g_message);
        present();
        menu612_beat();
#ifdef E16_HOST
        ev = host_key();
        if (ev < 0) { if (render) render_out(render); return cur; }
        if (ev == IN_NONE) usb_t = 0;
#else
        (void)render;
        ev = panel_input(NULL);
        if (ev == IN_NONE) { usleep(15000); menu612_beat(); if (g_folder[0] && stat(g_folder, &st)) return -2; }
#endif
        if (ev == IN_NONE) {                                /* a stick put in or pulled: its programs come and go */
            if (now_ms() - usb_t >= 500) {
                usb_t = now_ms();
                const int now_in = usb_state();
                if (now_in != g_usb_listed) {
                    back_armed = 0; g_message[0] = 0;
                    logf_("the USB stick %s: the list again", now_in ? "is in" : "is out");
                    if ((cur = relist(cur)) < 0) return -1;
                }
            }
            continue;
        }
        if (ev == IN_UP && cur > 0) { cur--; back_armed = 0; }
        else if (ev == IN_DOWN && cur < g_napps - 1) { cur++; back_armed = 0; }
        else if (ev == IN_GO || ev == IN_PLAY || ev == IN_TAP) {
            back_armed = 0;
            if (ev == IN_TAP) {                             /* a tap on a row: select it; on the selected row: choose */
                const int r = g_tap_y >= 96 && g_tap_y < 96 + 6 * 52 && (g_tap_y - 96) % 52 < 48 ? top + (g_tap_y - 96) / 52 : -1;
                if (r < 0 || r >= g_napps) continue;
                if (r != cur) { cur = r; continue; }
            }
            if (ev == IN_PLAY && runnable(&g_apps[cur])) return cur;    /* PLAY: start at once */
            if (g_612) return cur;                          /* [menu612] no install actions on 6.12: PUSH = start */
            if (app_screen(cur)) return cur;
            if (g_power_off) return -3;
            if (g_host_end) return -1;
            if ((cur = relist(cur)) < 0) return -1;         /* back from an action: an app may have come or gone */
        }
        else if (ev == IN_POWER && !g_612) return -3;      /* the runner closes the drives, then the unit goes off */
        else if (ev == IN_BACK) {                         /* BACK twice: the official software */
            if (back_armed) { const int o = resolve("official@official"); return o >= 0 ? o : -1; }
            back_armed = 1;
        }
    }
}

/* ---------- [menu612] the menu on Linux 6.12 (docs/BOOT_612_MENU.md, newkernel boot contract 0.3) ----------
 * Started by the 6.12 init after a deliberate quit (rc 0 + "menu" in /run/sp16-next). No MODE check, no bootmenu.next,
 * no countdown: the list at once, the cursor on the app that quit. A pick: bootmenu.stay deleted (a menu that dies
 * leaves it, so the stock menu after the fallback restart still waits), bootmenu.last, k612.boots to 0, then the id to
 * BOOTMENU_NEXT_FILE and exit 0; the init decides in place or restart. No screen or no panel: exit 1 at once (the init
 * then restarts into the stock menu) rather than a menu nobody can use. */
static void draw_restart(const app_t *a)
{
    char l1[160];
    draw_boot("");
    snprintf(l1, sizeof l1, "Restarting for %s ...", a->name);
    txt(l1, 0, 380, SCREEN_W, 1, 20, C_TEXT);
}
static int menu612_run(const char *render, const char *font)
{
    const char *nf = getenv("BOOTMENU_NEXT_FILE"), *bf = getenv("BOOTMENU_BEAT_FILE"), *quit = getenv("BOOTMENU_QUIT_APP");
    const char *role = getenv("BOOTMENU_ROLE");
    char next[400], tmp[420];
    FILE *f;
    int k;
    snprintf(next, sizeof next, "%s", nf && *nf ? nf : "/run/sp16-next");
    snprintf(g_beat, sizeof g_beat, "%s", bf && *bf ? bf : "/run/sp16-menu.beat");
    if (!role || strcmp(role, "menu")) logf_("menu612: BOOTMENU_ROLE is not 'menu' (started by hand?)");
    menu612_beat();
    g_c = canvas_new(SCREEN_W, SCREEN_H);
    g_have_text = text_init(font) == 0;
    text_set_xscale(100);
    if (!g_have_text) logf_("menu612: font %s not usable: no text", font);
#ifndef E16_HOST
    {
        char err[160] = "";
        g_fd = gpufb_splash_open(&g_fb, &g_stride, &g_nbuf, err, sizeof err);
        if (g_fd < 0) { logf_("menu612: no screen: %s: back to the restart", err); return 1; }
    }
    draw_boot("");
    present();
    setenv("SP16_PANEL_STRIP", "off", 1);               /* panel only: the strip stays as the last app left it */
    if (panel_open() != 0) { logf_("menu612: panel not opened: back to the restart"); return 1; }
    g_panel_up = 1;
    /* the analog outputs stay hard-muted while the menu runs (nothing plays; as before a switch to 6.12: the stock-side
     * launcher mutes too). panel.c's first frames are all-zero = unmuted, so the bit goes in at once; the close on
     * 6.12 ends with muted all-off frames (src/plat: plat_panel_stop); the next app unmutes with its own frames. */
    panel_request_hard_mute(0x53544259u);
    find_buttons();
    touch_cal_load();
    {   /* the panel must answer (3 good frames within 3 s; the spidev open succeeds even when the MCU is silent), and
         * the quit combo may still be held: at least 300 ms, then a clean state */
        const long t0 = now_ms();
        while (now_ms() - t0 < 3000 && (panel_rx_ok() < 3 || now_ms() - t0 < 300)) usleep(20000);
        if (panel_rx_ok() < 3) { logf_("menu612: the panel sent %d good frames in 3 s: back to the restart", panel_rx_ok()); panel_close(); return 1; }
        menu612_beat();
        input_flush();
    }
#endif
    if (quit && *quit) {
        g_cur0 = resolve(quit);
        logf_("menu612: after %s quit (%s)", quit, g_cur0 >= 0 ? "the cursor on it" : "not in the list");
    }
    k = g_napps > 0 ? menu_loop(render) : -1;
    if (k < 0) {
#ifndef E16_HOST
        panel_close();
#endif
        logf_("menu612: no choice (%d)", k);
        return k == -2 ? 6 : 1;
    }
    if (take_stay()) logf_("menu612: bootmenu.stay removed");
    k612_manual_pick(k);
    write_choice(k);                                      /* bootmenu.last (no --choice file on 6.12) */
    if (!strcmp(g_apps[k].kernel, "6.12")) show_launch(k);   /* the init may start it in place: its splash */
    else { draw_restart(&g_apps[k]); present(); if (g_render_launch) render_out(g_render_launch); }
    snprintf(tmp, sizeof tmp, "%s.tmp", next);
    if (!(f = fopen(tmp, "w"))) { logf_("menu612: cannot write %s: %s", tmp, strerror(errno)); return 1; }
    fprintf(f, "%s\n", g_apps[k].id);
    if (fclose(f) || rename(tmp, next)) { logf_("menu612: cannot place %s", next); remove(tmp); return 1; }
#ifndef E16_HOST
    panel_close();                                        /* all-off + hard mute: the next app opens a quiet panel */
#endif
    logf_("menu612: %s (%s) -> %s", g_apps[k].id, strcmp(g_apps[k].kernel, "6.12") ? "needs a restart" : "Linux 6.12", next);
    return 0;
}

static void usage(void)
{
    fputs("usage: ember16boot menu|menu612|resolve|list|version --folder DIR [--embedded DIR] [--conf FILE] [--choice FILE]\n"
          "       [--message TEXT] [--keep-stock] [--always-menu] [--internal DIR] [--usb DIR] [SPEC]\n"
          "       ember16boot install --internal DIR --from APPDIR [--kernel KDIR] ID\n"
          "       ember16boot remove|rollback --internal DIR ID;  recover --internal DIR;  sha256 FILE\n"
          "       ember16boot plugins-install --internal DIR --from STICK/Plugins;  plugins-remove --internal DIR\n"
          "       ember16boot compare --from DIR_A DIR_B;  kernel-offer --internal DIR --kernel KDIR\n", stderr);
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "", *spec = NULL, *render = NULL, *font = "/root/gui/pdj/fontdata/decker.ttf";
    int keep_stock = 0, always_menu = 0, fake_mode = 0, i;
    const char *from = NULL, *kdir = NULL;
    for (i = 2; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(a, "--folder")) { snprintf(g_folder, sizeof g_folder, "%s", v); i++; }
        else if (!strcmp(a, "--embedded")) { snprintf(g_embedded, sizeof g_embedded, "%s", v); i++; }
        else if (!strcmp(a, "--internal")) { snprintf(g_internal, sizeof g_internal, "%s", v); i++; }
        else if (!strcmp(a, "--usb")) { snprintf(g_usb, sizeof g_usb, "%s", v); i++; }
        else if (!strcmp(a, "--from")) { from = v; i++; }
        else if (!strcmp(a, "--kernel")) { kdir = v; i++; }
        else if (!strcmp(a, "--render-action")) { g_render_action = v; i++; }
        else if (!strcmp(a, "--conf")) { snprintf(g_conf, sizeof g_conf, "%s", v); i++; }
        else if (!strcmp(a, "--choice")) { snprintf(g_choice, sizeof g_choice, "%s", v); i++; }
        else if (!strcmp(a, "--message")) { snprintf(g_message, sizeof g_message, "%s", v); i++; }
        else if (!strcmp(a, "--font")) { font = v; i++; }
        else if (!strcmp(a, "--render")) { render = v; i++; }
        else if (!strcmp(a, "--render-launch")) { g_render_launch = v; i++; }
        else if (!strcmp(a, "--render-notice")) { g_render_notice = v; i++; }
        else if (!strcmp(a, "--keys")) { g_keys = v; i++; }
        else if (!strcmp(a, "--mode-held")) fake_mode = 1;
        else if (!strcmp(a, "--keep-stock")) keep_stock = 1;
        else if (!strcmp(a, "--always-menu")) always_menu = 1;
        else if (!strcmp(a, "--no-last")) g_no_last = 1;           /* resolve for a check: bootmenu.last untouched */
        else if (a[0] != '-') spec = a;
        else { usage(); return 2; }
    }
    if (!strcmp(cmd, "version")) { printf("ember16boot %s\n", E16_VERSION); return 0; }
    {   /* the install core on its own (tests, ctl, a later installer): no screen */
        char msg[256] = "";
        e16i_log = logf_;
        if (!strcmp(cmd, "install-boot") && g_internal[0] && from && spec) { const int r = e16i_install_boot(g_internal, from, spec, msg, sizeof msg); if (r) printf("%s\n", msg); return r ? 1 : 0; }
        if (!strcmp(cmd, "sha256") && spec) { char h[65]; if (e16i_sha256_file(spec, h)) return 1; printf("%s\n", h); return 0; }
        if (!strcmp(cmd, "compare") && from && spec) { const int r = e16i_compare(from, spec); printf("%s\n", r == 0 ? "same" : r > 0 ? "different" : "error"); return r == 0 ? 0 : 1; }
        if (!strcmp(cmd, "kernel-offer") && g_internal[0] && kdir) { const int r = e16i_kernel_offer(kdir, g_internal); printf("%s\n", r ? "offer" : "no"); return 0; }
        if (!strcmp(cmd, "recover") && g_internal[0]) { printf("%d\n", e16i_recover(g_internal)); return 0; }
        if (!strcmp(cmd, "install") && g_internal[0] && from && spec) {
            if (e16i_install(g_internal, spec, from, kdir, NULL, NULL, msg, sizeof msg)) { printf("%s\n", msg); return 1; }
            return 0;
        }
        if (!strcmp(cmd, "plugins-install") && g_internal[0] && from) { const int r = e16i_plugins_install(g_internal, from, NULL, NULL, msg, sizeof msg); if (r) printf("%s\n", msg); return r ? 1 : 0; }
        if (!strcmp(cmd, "plugins-remove") && g_internal[0]) { const int r = e16i_plugins_remove(g_internal, msg, sizeof msg); if (r) printf("%s\n", msg); return r ? 1 : 0; }
        if ((!strcmp(cmd, "remove") || !strcmp(cmd, "rollback")) && g_internal[0] && spec) {
            const int r = !strcmp(cmd, "remove") ? e16i_remove(g_internal, spec, msg, sizeof msg) : e16i_rollback(g_internal, spec, msg, sizeof msg);
            if (r) printf("%s\n", msg);
            return r ? 1 : 0;
        }
        if (!strcmp(cmd, "sha256") || !strcmp(cmd, "compare") || !strcmp(cmd, "kernel-offer") || !strcmp(cmd, "recover")
            || !strcmp(cmd, "plugins-install") || !strcmp(cmd, "plugins-remove") || !strcmp(cmd, "install") || !strcmp(cmd, "remove") || !strcmp(cmd, "rollback")) { usage(); return 2; }
    }
#ifndef E16_HOST
    if (!strcmp(cmd, "screen-off")) return gpufb_restore_screen(1) == 0 ? 0 : 1;   /* the overlay cleared + off */
#ifndef E16_612
    if (!strcmp(cmd, "cursor-off")) return cursor_off(spec ? atoi(spec) : 0);        /* SPEC = seconds to keep at it */
#endif
#ifndef E16_612
    if (!strcmp(cmd, "standby")) return panel_standby();                             /* cuts the power: standby.sh only */
#endif
    if (!strcmp(cmd, "mute")) return analog_mute(spec && !strcmp(spec, "off") ? 0 : 1);   /* before a 6.12 switch */
#endif
    if (!strcmp(cmd, "menu612")) {                     /* [menu612] */
#if !defined(E16_612) && !defined(E16_HOST)
        fputs("menu612: this is the stock build (boot/build612.sh builds the Linux 6.12 one)\n", stderr);
        return 2;
#endif
        g_612 = 1;
        {   /* where the session is: sp16_source= on the 6.12 command line (the folder is /mnt/sp16/... either way) */
            FILE *cf = fopen("/proc/cmdline", "r");
            char cl[2048] = "";
            if (cf) { if (!fgets(cl, sizeof cl, cf)) cl[0] = 0; fclose(cf); }
            g_612_usb = strstr(cl, " sp16_source=usb") != NULL || !strncmp(cl, "sp16_source=usb", 15);
            if (getenv("E16_TEST_SOURCE")) g_612_usb = !strcmp(getenv("E16_TEST_SOURCE"), "usb");   /* host tests */
        }
        if (!g_folder[0] && getenv("BOOTMENU_STICK")) snprintf(g_folder, sizeof g_folder, "%s", getenv("BOOTMENU_STICK"));
    }
    if (!g_folder[0]) { usage(); return 2; }
    if (!g_conf[0]) snprintf(g_conf, sizeof g_conf, "%s/bootmenu.conf", g_folder);
    ini_read(g_conf, conf_kv, NULL);
    /* the app to start at power-on (shared contract 2.4, user 2026-12-17): the LAST app the user ran
     * (bootmenu.last); default= in bootmenu.conf still wins when it is there (default=none = always the menu). No
     * last app, or it is gone / not listed (e.g. stock with show_official=0) -> the menu. */
    {
        char last[420];
        FILE *f;
        snprintf(last, sizeof last, "%s/bootmenu.last", g_folder);
        if ((f = fopen(last, "r"))) {
            if (fgets(g_last, sizeof g_last, f)) g_last[strcspn(g_last, "\r\n \t")] = 0;
            fclose(f);
        }
        if (!g_default[0]) snprintf(g_default, sizeof g_default, "%s", g_last);
    }
    if (!strcmp(cmd, "menu") && g_internal[0]) {         /* an install / rollback / remove cut short (power loss): */
        e16i_log = logf_;                                /* finished or undone before anything is listed */
        const int n = e16i_recover(g_internal);
        if (n) logf_("install recovery: %d fixes in %s/.install", n, g_internal);
    }
    g_plugins_row = !g_612 && !strcmp(cmd, "menu");
    discover();
    if (g_612) return menu612_run(render, font);
    if (!strcmp(cmd, "list")) {
        for (i = 0; i < g_napps; i++)
            printf("%s@%s\t%s\t%s\t%s\t%s\n", g_apps[i].id, g_apps[i].source, g_apps[i].name, g_apps[i].exe,
                   g_apps[i].kernel[0] ? g_apps[i].kernel : "stock", g_apps[i].version);
        return 0;
    }
    if (!strcmp(cmd, "resolve")) {
        const int k = resolve(spec ? spec : "default");
        if (k < 0) { logf_("resolve %s: nothing", spec ? spec : "default"); return 1; }
        return write_choice(k) ? 1 : 0;
    }
    if (strcmp(cmd, "menu")) { usage(); return 2; }

    /* ---- menu: the boot screen first, then stock away, then MODE ---- */
    g_c = canvas_new(SCREEN_W, SCREEN_H);
    g_have_text = text_init(font) == 0;
    text_set_xscale(100);
#ifndef E16_HOST
    {
        char err[160] = "";
        g_fd = gpufb_splash_open(&g_fb, &g_stride, &g_nbuf, err, sizeof err);
        if (g_fd < 0) logf_("no screen: %s (the choice still works)", err);
    }
#endif
    draw_boot("");
    present();
    if (!keep_stock) {
        const int n = stop_stock();
        if (n < 0) logf_("stock did not stop");
    }
    {
        int held = fake_mode, after_quit = 0;
#ifndef E16_HOST
        long t0;
        if (panel_open() != 0) logf_("panel: not opened (MODE cannot be read: the default starts)");
        else {
            g_panel_up = 1;
            find_buttons();
            touch_cal_load();
            draw_boot("HOLD MODE FOR THE MENU");
            present();
            /* MODE counts only once the panel sends good frames, and only when it reads held in E16_MODE_RUN samples in a
             * row (unit 2026-12-08: a first reading right after opening the panel said "held") */
            {
                int run = 0, good = 0;
                t0 = now_ms();
                while (now_ms() - t0 < E16_MODE_MS + 300 && !held) {
                    panel_state_t ps;
                    panel_take(&ps);
                    if (ps.ok < 3) { usleep(10000); continue; }          /* not yet 3 frames with a good checksum */
                    if (!good) { good = 1; t0 = now_ms(); }              /* the window starts with real data */
                    run = (g_btn_mode >= 0 && ps.buttons[g_btn_mode]) ? run + 1 : 0;
                    if (run >= E16_MODE_RUN) held = 1;
                    if (now_ms() - t0 >= E16_MODE_MS) break;
                    usleep(10000);
                }
                if (!good) logf_("panel: no good frames in time (MODE not read)");
            }
        }
#endif
        if (!held && !always_menu) {
            const int w = wait_for_usb();
            if (w == -3) return menu_power(render);
            held = !w;
        }
        /* bootmenu.next (shared contract 2.3): a one-shot request left by an app (6.12 writes it before its restart).
         * Read once, deleted + synced whatever it says; MODE held still wins. */
        const int stay = take_stay();                        /* always taken away, whatever follows */
        if (!always_menu) {
            int want_menu = 0;
            const int nk = take_next(&want_menu);
            if (stay && want_menu != 2) logf_("bootmenu.stay: without bootmenu.next=menu: ignored (removed)");
            if (held) { if (nk >= 0 || want_menu) logf_("bootmenu.next: MODE held, the menu"); }
            else if (nk >= 0) {
                logf_("bootmenu.next: %s, as if picked by hand", g_apps[nk].id);
                k612_manual_pick(nk);
                if (g_apps[nk].official) {
#ifndef E16_HOST
                    gpufb_restore_screen(1);
#endif
                } else show_launch(nk);
                if (render) render_out(render);
                return write_choice(nk) ? 1 : 0;
            } else if (want_menu == 2 && stay) {   /* a deliberate quit to the menu (SHIFT + BACK): the menu waits */
                logf_("bootmenu.next: menu after a deliberate quit (bootmenu.stay): the menu, no countdown");
                always_menu = 1;
            } else if (want_menu == 2) {  /* an app quit with a restart (6.12): the same 5 s countdown (user 2026-12-18) */
                logf_("bootmenu.next: after an app quit: the 5 s countdown to the last app, any input = the menu");
                after_quit = 1;
            }
            else if (want_menu) always_menu = 1;
        } else if (stay) logf_("bootmenu.stay: removed (the menu shows anyway)");
        if (!held && !always_menu) {
            int k = resolve("default");
            /* after an app quit: back to the app that quit (bootmenu.last), even when bootmenu.conf names a default=
             * (unit 2026-12-20: default=sp16app made the countdown after a 6.12 quit point at the Linux 3.0 app);
             * default=none (always the menu) still wins */
            if (after_quit && g_last[0] && strcmp(g_default, "none") && resolve(g_last) >= 0 && resolve(g_last) != k) {
                logf_("after an app quit: the countdown to the last app %s, not default=%s", g_last, g_default);
                k = resolve(g_last);
            }
            if (k >= 0 && strcmp(g_apps[k].kernel, "6.12")) {      /* same 5 s notice for a stock-kernel app */
                const int nt = k612_notice(&g_apps[k]);
                if (nt == -3) return menu_power(render);
                if (!nt) { logf_("%s: notice interrupted: the menu", g_apps[k].id); k = -2; }
                else logf_("%s: notice over", g_apps[k].id);
            }
            if (k >= 0 && g_apps[k].official) {                 /* after the notice: the official app draws below */
#ifndef E16_HOST
                gpufb_restore_screen(1);
#endif
            }
            if (k >= 0 && !strcmp(g_apps[k].kernel, "6.12")) {      /* restarts the unit: counter + notice */
                const char *folder = app_folder(&g_apps[k]);
                const int n = k612_read(folder), nt = n >= K612_MAX ? 0 : k612_notice(&g_apps[k]);
                if (nt == -3) return menu_power(render);
                if (n >= K612_MAX) {
                    logf_("%s: %d auto-starts without a good-start confirmation: the menu", g_apps[k].id, n);
                    snprintf(g_message, sizeof g_message, "%s DID NOT CONFIRM A GOOD START %d TIMES - PICK IT AGAIN TO RETRY", g_apps[k].name, n);
                    k = -2;
                } else if (!nt) {
                    logf_("%s: notice interrupted: the menu", g_apps[k].id);
                    k = -2;
                } else {
                    show_launch(k);                              /* the countdown is over: the app's splash */
                    if (k612_write(folder, n + 1)) logf_("cannot count the auto-start in " K612_BOOTS ": the menu");
                    else logf_(K612_BOOTS " %d -> %d", n, n + 1);
                    if (k612_read(folder) != n + 1) k = -2;            /* never auto-start what could not be counted */
                }
            }
            if (k >= 0) {
                logf_("MODE not held: %s at once", g_apps[k].id);
                if (render) render_out(render);
                if (!g_apps[k].official && strcmp(g_apps[k].kernel, "6.12")) show_launch(k);
                return write_choice(k) ? 1 : 0;
            }
            if (k == -1) logf_("no default app: the menu");
        } else logf_(held ? "MODE held: the menu" : "the menu (--always-menu)");
    }
    {
        const int k = g_napps > 0 ? menu_loop(render) : -1;
        if (k == -3) return menu_power(render);
        /* the official software draws underneath the overlay: take our picture away before handing over (an app
         * takes the overlay over itself) */
        const int off = k < 0 || g_apps[k].official;
#ifndef E16_HOST
        if (off) gpufb_restore_screen(1);
#endif
        (void)off;
        if (k == -2) return 6;
        if (k < 0) return 1;
        k612_manual_pick(k);                                 /* a pick by hand: the 6.12 auto-start counter to 0 */
        if (!off) show_launch(k);                            /* the app's splash until it draws itself */
        return write_choice(k) ? 1 : 0;
    }
}
