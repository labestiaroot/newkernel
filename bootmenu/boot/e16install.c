/* Ember16 boot: install / update / remove / roll back app folders on the internal storage. See e16install.h.
 * Our own code (MIT, like the menu). */
#define _GNU_SOURCE
#include "e16install.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static void log_stderr(const char *fmt, ...)
{
    va_list ap;
    fputs("[e16install] ", stderr);
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}
e16i_log_fn e16i_log = NULL;
#define LOG(...) do { if (e16i_log) e16i_log(__VA_ARGS__); else log_stderr(__VA_ARGS__); } while (0)
#define MSG(...) do { if (msg && ml) snprintf(msg, ml, __VA_ARGS__); LOG("install: %s", msg ? msg : ""); } while (0)

/* ---------- SHA-256 (FIPS 180-4) ---------- */
typedef struct { uint32_t h[8]; uint64_t n; uint8_t b[64]; size_t bl; } sha_t;
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))
static void sha_block(sha_t *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h, t1, t2;
    int i;
    for (i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha_init(sha_t *s)
{
    static const uint32_t h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, h0, sizeof h0); s->n = 0; s->bl = 0;
}
static void sha_add(sha_t *s, const void *data, size_t n)
{
    const uint8_t *p = data;
    s->n += n;
    if (s->bl) {
        while (n && s->bl < 64) { s->b[s->bl++] = *p++; n--; }
        if (s->bl == 64) { sha_block(s, s->b); s->bl = 0; }
    }
    while (n >= 64) { sha_block(s, p); p += 64; n -= 64; }
    while (n) { s->b[s->bl++] = *p++; n--; }
}
static void sha_hex(sha_t *s, char hex[65])
{
    const uint64_t bits = s->n * 8;
    uint8_t pad = 0x80, z = 0, len[8];
    int i;
    sha_add(s, &pad, 1);
    while (s->bl != 56) sha_add(s, &z, 1);
    for (i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_add(s, len, 8);
    for (i = 0; i < 8; i++) snprintf(hex + 8 * i, 9, "%08x", s->h[i]);
    hex[64] = 0;
}

#define CHUNK (256 * 1024)
static uint8_t g_buf[CHUNK];

int e16i_sha256_file(const char *path, char hex[65])
{
    sha_t s;
    ssize_t n;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    sha_init(&s);
    while ((n = read(fd, g_buf, sizeof g_buf)) > 0) sha_add(&s, g_buf, (size_t)n);
    close(fd);
    if (n < 0) return -1;
    sha_hex(&s, hex);
    return 0;
}
int e16i_want_sha(const char *path, char hex[65])     /* the same rule as launch612.sh's want_sha */
{
    char p[1100], line[160];
    FILE *f;
    int i;
    snprintf(p, sizeof p, "%s.sha256", path);
    if (!(f = fopen(p, "r"))) return -1;
    if (!fgets(line, sizeof line, f)) line[0] = 0;
    fclose(f);
    {
        const char *q = line;
        while (*q == ' ' || *q == '\t') q++;
        for (i = 0; i < 64; i++) {
            const char c = q[i];
            if (c >= '0' && c <= '9') hex[i] = c;
            else if (c >= 'a' && c <= 'f') hex[i] = c;
            else if (c >= 'A' && c <= 'F') hex[i] = (char)(c - 'A' + 'a');
            else return -1;
        }
    }
    hex[64] = 0;
    return 0;
}

/* ---------- small path helpers (lstat: a link is never followed) ---------- */
static int is_dir(const char *p) { struct stat st; return !lstat(p, &st) && S_ISDIR(st.st_mode); }
static int is_reg(const char *p) { struct stat st; return !lstat(p, &st) && S_ISREG(st.st_mode); }
static int exists(const char *p) { struct stat st; return !lstat(p, &st); }
static int jp(char *out, size_t n, const char *a, const char *b)
{
    return snprintf(out, n, "%s/%s", a, b) < (int)n ? 0 : -1;
}
static int id_ok(const char *id)          /* contract 0.2: ^[a-z0-9_-]{1,32}$ */
{
    size_t n = strlen(id), i;
    if (n < 1 || n > 32) return 0;
    for (i = 0; i < n; i++) if (!((id[i] >= 'a' && id[i] <= 'z') || (id[i] >= '0' && id[i] <= '9') || id[i] == '_' || id[i] == '-')) return 0;
    return 1;
}
static int tag_ok(const char *t) { return id_ok(t) || !strcmp(t, E16I_KERNEL_TAG) || !strcmp(t, E16I_PLUGINS_TAG); }
static int target_of(const char *root, const char *tag, char *out, size_t n)
{
    if (!strcmp(tag, E16I_KERNEL_TAG)) return snprintf(out, n, "%s/kernel", root) < (int)n ? 0 : -1;
    if (!strcmp(tag, E16I_PLUGINS_TAG)) return snprintf(out, n, "%s/Plugins", root) < (int)n ? 0 : -1;
    return snprintf(out, n, "%s/apps/%s", root, tag) < (int)n ? 0 : -1;
}
static int inst_of(const char *root, const char *tag, const char *suffix, char *out, size_t n)
{
    return snprintf(out, n, "%s/.install/%s.%s", root, tag, suffix) < (int)n ? 0 : -1;
}
static void sync_dir(const char *p)
{
    const int fd = open(p, O_RDONLY);
    if (fd >= 0) { fsync(fd); close(fd); }
}
static void sync_all(const char *root)
{
    char p[1100];
    sync();
    snprintf(p, sizeof p, "%s/.install", root); sync_dir(p);
    snprintf(p, sizeof p, "%s/apps", root); sync_dir(p);
    sync_dir(root);
}

/* delete a tree, never following a link (a link itself is removed) */
static int rm_tree_raw(const char *p, int depth)
{
    struct stat st;
    if (lstat(p, &st)) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d;
        struct dirent *e;
        int bad = 0;
        if (depth > 32 || !(d = opendir(p))) return -1;
        while ((e = readdir(d)) != NULL) {
            char q[1100];
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            if (jp(q, sizeof q, p, e->d_name) || rm_tree_raw(q, depth + 1)) bad = 1;
        }
        closedir(d);
        if (rmdir(p)) bad = 1;
        return bad ? -1 : 0;
    }
    return unlink(p);
}
/* the only delete: <root>/.install/<tag>.<new|prev|old|del|swap>, <tag> an app id, @kernel or @plugins. Anything else is
 * refused (an app folder is first renamed into .install/, never deleted where it is). */
static int safe_rm(const char *root, const char *path)
{
    char pre[1100];
    const char *rest, *dot;
    char tag[64];
    snprintf(pre, sizeof pre, "%s/.install/", root);
    if (strncmp(path, pre, strlen(pre))) { LOG("refused to delete %s (outside .install)", path); return -1; }
    rest = path + strlen(pre);
    dot = strrchr(rest, '.');
    if (strchr(rest, '/') || !dot || (size_t)(dot - rest) >= sizeof tag) { LOG("refused to delete %s", path); return -1; }
    snprintf(tag, sizeof tag, "%.*s", (int)(dot - rest), rest);
    if (!tag_ok(tag) || (strcmp(dot, ".new") && strcmp(dot, ".prev") && strcmp(dot, ".old") && strcmp(dot, ".del") && strcmp(dot, ".swap"))) {
        LOG("refused to delete %s (not one of ours)", path); return -1;
    }
    if (!exists(path)) return 0;
    if (rm_tree_raw(path, 0)) { LOG("could not delete all of %s", path); return -1; }
    return 0;
}

/* delete one of ours that is still listed (a .prev): renamed to .del first, so a power cut part-way never leaves a
 * half-deleted folder that still looks whole (recovery finishes a .del) */
static int drop_via_del(const char *root, const char *tag, const char *path)
{
    char pdel[1100];
    if (!exists(path)) return 0;
    if (inst_of(root, tag, "del", pdel, sizeof pdel)) return -1;
    if (exists(pdel) && safe_rm(root, pdel)) return -1;
    if (rename(path, pdel)) { LOG("cannot move %s aside (%s)", path, strerror(errno)); return -1; }
    sync();
    return safe_rm(root, pdel);
}

/* ---------- the file list of a folder ---------- */
typedef struct { char rel[512]; int64_t size; int dir, from; char hash[65]; } ent_t;
typedef struct { ent_t *e; int n, cap, plugins; } list_t;     /* plugins: a list of plug-ins, which has its own rules for a merge */
static int list_add(list_t *l, const char *rel, int64_t size, int dir, int from)
{
    if (l->n == l->cap) {
        ent_t *ne = realloc(l->e, sizeof *ne * (size_t)(l->cap ? l->cap * 2 : 64));
        if (!ne) return -1;
        l->e = ne; l->cap = l->cap ? l->cap * 2 : 64;
    }
    memset(&l->e[l->n], 0, sizeof l->e[0]);
    if (snprintf(l->e[l->n].rel, sizeof l->e[0].rel, "%s", rel) >= (int)sizeof l->e[0].rel) return -1;
    l->e[l->n].size = size; l->e[l->n].dir = dir; l->e[l->n].from = from;
    l->n++;
    return 0;
}
static ent_t *list_find(const list_t *l, const char *rel)    /* plug-ins: Kerf.clap and kerf.clap are one file (FAT) */
{
    int i;
    for (i = 0; i < l->n; i++) if (!(l->plugins ? strcasecmp : strcmp)(l->e[i].rel, rel)) return &l->e[i];
    return NULL;
}
/* regular files and folders; links and special files are skipped (a FAT stick has none) */
static int scan(list_t *l, const char *base, const char *rel, int from, const list_t *skip, int depth)
{
    char p[1100];
    DIR *d;
    struct dirent *e;
    int bad = 0;
    if (depth > 16) return -1;
    if (rel[0] ? jp(p, sizeof p, base, rel) : (snprintf(p, sizeof p, "%s", base) >= (int)sizeof p)) return -1;
    if (!(d = opendir(p))) return -1;
    while (!bad) {
        char r[600], q[1100];
        struct stat st;
        const ent_t *there;
        errno = 0;
        if (!(e = readdir(d))) { bad = errno != 0; break; }  /* a folder that cannot be read to its end is not a shorter one */
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        /* a Mac leaves these beside every file it copies to a FAT stick: not ours, and "._x.sha256" is no SHA-256 */
        if (!strncmp(e->d_name, "._", 2) || !strcmp(e->d_name, ".DS_Store")) continue;
        if (snprintf(r, sizeof r, "%s%s%s", rel, rel[0] ? "/" : "", e->d_name) >= (int)sizeof r || jp(q, sizeof q, base, r)) { bad = 1; break; }
        if (lstat(q, &st)) { bad = 1; break; }
        if (skip && (there = list_find(skip, r))) {      /* already there from the first source: its folder's */
            if (S_ISDIR(st.st_mode) && (there->dir || !skip->plugins) && scan(l, base, r, from, skip, depth + 1)) bad = 1;   /* other files still count */
            continue;
        }
        if (skip && skip->plugins && S_ISREG(st.st_mode)) {   /* the .sha256 of a plug-in that the first source replaces goes with it */
            const size_t n = strlen(r);
            char of[600];
            if (n > 7 && !strcasecmp(r + n - 7, ".sha256")) {
                snprintf(of, sizeof of, "%.*s", (int)(n - 7), r);
                if ((there = list_find(skip, of)) && there->from != from) continue;
            }
        }
        if (S_ISDIR(st.st_mode)) { if (list_add(l, r, 0, 1, from) || scan(l, base, r, from, skip, depth + 1)) bad = 1; }
        else if (S_ISREG(st.st_mode)) { if (list_add(l, r, (int64_t)st.st_size, 0, from)) bad = 1; }
        else LOG("skipped %s (not a file or folder)", q);
    }
    closedir(d);
    return bad ? -1 : 0;
}
static int cmp_ent(const void *a, const void *b) { return strcmp(((const ent_t *)a)->rel, ((const ent_t *)b)->rel); }

static int e16i_compare_files(const char *a, const char *b) { char x[65], y[65]; return e16i_sha256_file(a, x) || e16i_sha256_file(b, y) || strcmp(x, y); }   /* 0 = the same */
int e16i_compare(const char *a, const char *b)
{
    list_t la = { 0 }, lb = { 0 };
    int r = 0, i;
    if (scan(&la, a, "", 0, NULL, 0) || scan(&lb, b, "", 0, NULL, 0)) { r = -1; goto out; }
    if (la.n != lb.n) { r = 1; goto out; }
    qsort(la.e, (size_t)la.n, sizeof la.e[0], cmp_ent);
    qsort(lb.e, (size_t)lb.n, sizeof lb.e[0], cmp_ent);
    for (i = 0; i < la.n; i++)
        if (strcmp(la.e[i].rel, lb.e[i].rel) || la.e[i].dir != lb.e[i].dir || la.e[i].size != lb.e[i].size) { r = 1; goto out; }
    for (i = 0; i < la.n; i++) {          /* the same names and sizes: the contents decide (never the FAT time stamps) */
        char pa[1100], pb[1100], ha[65], hb[65];
        if (la.e[i].dir) continue;
        if (jp(pa, sizeof pa, a, la.e[i].rel) || jp(pb, sizeof pb, b, lb.e[i].rel)) { r = -1; goto out; }
        if (e16i_sha256_file(pa, ha) || e16i_sha256_file(pb, hb)) { r = -1; goto out; }
        if (strcmp(ha, hb)) { r = 1; goto out; }
    }
out:
    free(la.e); free(lb.e);
    return r;
}

int e16i_kernel_offer(const char *kdir, const char *root)
{
    char p[1100], q[1100], hs[65], hi[65];
    DIR *d;
    struct dirent *e;
    int offer = 0;
    if (jp(p, sizeof p, kdir, "zImage-sp16-dtb") || !is_reg(p) || e16i_want_sha(p, hs)) return 0;
    if (!(d = opendir(kdir))) return 0;
    while ((e = readdir(d)) != NULL && !offer) {           /* every <file>.sha256 the stick has */
        const size_t n = strlen(e->d_name);
        char name[256];
        if (n <= 7 || strcmp(e->d_name + n - 7, ".sha256")) continue;
        snprintf(name, sizeof name, "%.*s", (int)(n - 7), e->d_name);
        if (jp(p, sizeof p, kdir, name) || !is_reg(p) || e16i_want_sha(p, hs)) continue;
        if (snprintf(q, sizeof q, "%s/kernel/%s", root, name) >= (int)sizeof q) continue;
        if (!is_reg(q) || e16i_want_sha(q, hi) || strcmp(hs, hi)) offer = 1;
    }
    closedir(d);
    return offer;
}

/* ---------- is the internal storage there? ---------- */
static int mount_ok(const char *root, char *msg, size_t ml)
{
#ifdef E16_HOST
    if (getenv("E16_TEST_NOT_MOUNTED")) { MSG("The internal storage is not ready (not mounted)."); return -1; }
#else
    {   /* the volume that holds <root> must be its own mount (vfat, read-write): else a write would land in the NAND
         * root file system */
        char parent[512], dev[256], mnt[512], type[64], opts[512];
        FILE *f;
        int found = 0, rw = 0;
        char *s;
        snprintf(parent, sizeof parent, "%s", root);
        if ((s = strrchr(parent, '/')) && s != parent) *s = 0;
        if ((f = fopen("/proc/mounts", "r"))) {
            while (fscanf(f, "%255s %511s %63s %511s %*d %*d", dev, mnt, type, opts) == 4)
                if (!strcmp(mnt, parent)) { found = !strcmp(type, "vfat") || !strcmp(type, "exfat"); rw = !strncmp(opts, "rw", 2) && (opts[2] == ',' || !opts[2]); }
            fclose(f);
        }
        if (!found) { MSG("The internal storage is not ready (%s is not mounted).", parent); return -1; }
        if (!rw) { MSG("The internal storage is read-only just now."); return -1; }
    }
#endif
    return 0;
}
int e16i_root_ready(const char *root, char *msg, size_t ml)
{
    char apps[1100];
    if (mount_ok(root, msg, ml)) return -1;
    if (!is_dir(root) && mkdir(root, 0755) && errno != EEXIST) { MSG("Cannot make %s (%s).", root, strerror(errno)); return -1; }
    if (jp(apps, sizeof apps, root, "apps") || (!is_dir(apps) && mkdir(apps, 0755) && errno != EEXIST)) { MSG("Cannot make %s/apps.", root); return -1; }
    if (!is_dir(root) || !is_dir(apps)) { MSG("%s is not a folder.", root); return -1; }
    return 0;
}

/* ---------- start-up recovery ---------- */
static int read_marker(const char *p, char *out, size_t n)
{
    FILE *f = fopen(p, "r");
    out[0] = 0;
    if (!f) return -1;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
    return 0;
}
static int recover_tag(const char *root, const char *tag)
{
    char t[1100], pnew[1100], pprev[1100], pold[1100], pdel[1100], pswap[1100], mk[32];
    int fixed = 0, have_mk;
    const int plugins = !strcmp(tag, E16I_PLUGINS_TAG);  /* a removal never leaves their .prev: without Plugins it is the only copy */
    if (target_of(root, tag, t, sizeof t) || inst_of(root, tag, "new", pnew, sizeof pnew) || inst_of(root, tag, "prev", pprev, sizeof pprev)
        || inst_of(root, tag, "old", pold, sizeof pold) || inst_of(root, tag, "del", pdel, sizeof pdel) || inst_of(root, tag, "swap", pswap, sizeof pswap))
        return 0;
    have_mk = !read_marker(pswap, mk, sizeof mk);
    if (have_mk && !strcmp(mk, "rollback") && exists(pold)) {
        if (!exists(t)) { if (!rename(pold, t)) LOG("recovery: %s: a rollback was cut short: the current version put back", tag); fixed++; }
        else if (!exists(pprev)) { if (!rename(pold, pprev)) LOG("recovery: %s: a rollback was cut short: finished it", tag); fixed++; }
        else { safe_rm(root, pold); fixed++; }
    } else if (!exists(t) && (have_mk || plugins)) {
        if (exists(pprev)) { if (!rename(pprev, t)) LOG("recovery: %s: an update was cut short: the installed version put back", tag); fixed++; }
        else if (have_mk && !strcmp(mk, "old")) {         /* .new was checked before the marker was written */
            if (exists(pnew)) { if (!rename(pnew, t)) LOG("recovery: %s: an update was cut short: the new version put in place", tag); fixed++; }
            else LOG("recovery: %s: an update was cut short and no previous version is there", tag);
        }
    }
    /* it could not be put back: everything stays, the marker too, and the next start tries again */
    if (!exists(t) && (have_mk || plugins) && (exists(pprev) || (have_mk && (exists(pold) || (!strcmp(mk, "old") && exists(pnew)))))) {
        LOG("recovery: %s: could not be put back: left as it is for the next start", tag);
        return fixed;
    }
    if (!have_mk && !plugins && !exists(t) && exists(pprev)) {    /* a REMOVE cut short: the backup of an app that is gone */
        LOG("recovery: %s: a removal was cut short: its backup deleted", tag);
        if (exists(pdel)) safe_rm(root, pdel);
        if (!rename(pprev, pdel)) sync();
        fixed++;
    }
    if (plugins && !have_mk && exists(t) && exists(pprev)) { drop_via_del(root, tag, pprev); fixed++; }   /* installed, but its old one not yet cleared */
    if (exists(pnew)) { LOG("recovery: %s: an unfinished copy (.install/%s.new) deleted", tag, tag); safe_rm(root, pnew); fixed++; }
    if (exists(pdel)) { LOG("recovery: %s: a removal was cut short: finished it", tag); safe_rm(root, pdel); fixed++; }
    if (exists(pold) && (!have_mk || strcmp(mk, "rollback"))) { safe_rm(root, pold); fixed++; }
    if (have_mk) { unlink(pswap); fixed++; }
    return fixed;
}
int e16i_recover(const char *root)
{
    char p[1100], tags[64][40];
    DIR *d;
    struct dirent *e;
    int nt = 0, i, fixed = 0;
    char m[160];
    if (jp(p, sizeof p, root, ".install") || !is_dir(p)) return 0;
    if (mount_ok(root, m, sizeof m)) return 0;          /* never write where the storage is not mounted */
    if (!(d = opendir(p))) return 0;
    while ((e = readdir(d)) != NULL && nt < 64) {
        const char *dot = strrchr(e->d_name, '.');
        char tag[40];
        if (e->d_name[0] == '.' && (!e->d_name[1] || !strcmp(e->d_name, ".."))) continue;
        if (!dot || dot == e->d_name || (size_t)(dot - e->d_name) >= sizeof tag) continue;
        snprintf(tag, sizeof tag, "%.*s", (int)(dot - e->d_name), e->d_name);
        if (!tag_ok(tag)) continue;                  /* not ours: left alone */
        for (i = 0; i < nt && strcmp(tags[i], tag); i++) {}
        if (i == nt) snprintf(tags[nt++], sizeof tags[0], "%s", tag);
    }
    closedir(d);
    for (i = 0; i < nt; i++) fixed += recover_tag(root, tags[i]);
    if (fixed) sync_all(root);
    return fixed;
}

/* ---------- the copy ---------- */
typedef struct {
    e16i_progress_fn fn; void *ctx;
    int64_t done, total;
} prog_t;
static void prog(prog_t *p, int64_t add, const char *phase)
{
    p->done += add;
    if (p->fn) p->fn(p->ctx, p->done, p->total, phase);
}
static int copy_file(const char *src, const char *dst, ent_t *e, prog_t *pg, char *msg, size_t ml)
{
    struct stat st;
    sha_t s;
    ssize_t n;
    int in, out, err = 0;
    if ((in = open(src, O_RDONLY)) < 0) { MSG("Cannot read %s (%s).", e->rel, strerror(errno)); return -1; }
    fstat(in, &st);
    if ((out = open(dst, O_WRONLY | O_CREAT | O_EXCL, (st.st_mode & 0111) ? 0755 : 0644)) < 0) {
        MSG("Cannot write %s (%s).", e->rel, strerror(errno)); close(in); return -1;
    }
    sha_init(&s);
    while ((n = read(in, g_buf, sizeof g_buf)) > 0) {
        ssize_t w = 0;
        sha_add(&s, g_buf, (size_t)n);
        while (w < n) {
            const ssize_t k = write(out, g_buf + w, (size_t)(n - w));
            if (k <= 0) { err = k < 0 ? errno : ENOSPC; break; }
            w += k;
        }
        if (err) break;
        prog(pg, n, "COPYING");
    }
    if (n < 0 && !err) { MSG("Cannot read %s from the stick (%s).", e->rel, strerror(errno)); close(in); close(out); return -1; }
    if (!err && fsync(out)) err = errno;
    close(in);
    if (close(out) && !err) err = errno;
    if (err == ENOSPC) { MSG("The internal storage is full: nothing was changed."); return -1; }
    if (err) { MSG("Cannot write %s (%s).", e->rel, strerror(err)); return -1; }
    sha_hex(&s, e->hash);
    return 0;
}
static int stage(const char *dst, const char *const bases[2], list_t *l, prog_t *pg, char *msg, size_t ml)
{
    int i;
#ifdef E16_HOST
    static int copied;
    const char *die = getenv("E16_TEST_DIE_AFTER");
#endif
    if (mkdir(dst, 0755)) { MSG("Cannot make %s (%s).", dst, strerror(errno)); return -1; }
    for (i = 0; i < l->n; i++) {
        char s[1100], d[1100];
        if (jp(s, sizeof s, bases[l->e[i].from], l->e[i].rel) || jp(d, sizeof d, dst, l->e[i].rel)) { MSG("A path is too long: %s", l->e[i].rel); return -1; }
        if (l->e[i].dir) { if (mkdir(d, 0755) && errno != EEXIST) { MSG("Cannot make %s (%s).", l->e[i].rel, strerror(errno)); return -1; } continue; }
        if (copy_file(s, d, &l->e[i], pg, msg, ml)) return -1;
#ifdef E16_HOST
        if (die && ++copied >= atoi(die)) { LOG("TEST: power lost after %d files", copied); _exit(9); }
#endif
    }
    return 0;
}
static void drop_caches(void)
{
#ifndef E16_HOST
    /* the check must read the eMMC, not the page cache that still holds what was written */
    const int fd = open("/proc/sys/vm/drop_caches", O_WRONLY);
    if (fd >= 0) { if (write(fd, "3\n", 2) != 2) LOG("drop_caches: %s", strerror(errno)); close(fd); }
#endif
}
static int verify(const char *dst, list_t *l, prog_t *pg, char *msg, size_t ml)
{
    int i;
#ifdef E16_HOST
    const char *bad = getenv("E16_TEST_CORRUPT");
    if (bad) {   /* a test: one staged file goes bad after the copy */
        char p[1100];
        int fd;
        if (!jp(p, sizeof p, dst, bad) && (fd = open(p, O_RDWR)) >= 0) {
            uint8_t c = 0;
            if (pread(fd, &c, 1, 0) == 1) { c ^= 0x5a; if (pwrite(fd, &c, 1, 0) != 1) LOG("TEST: corrupt write failed"); }
            close(fd); LOG("TEST: corrupted %s", p);
        }
    }
#endif
    for (i = 0; i < l->n; i++) {
        char p[1100], h[65], want[65], sp[1100];
        const ent_t *side;
        struct stat st;
        if (l->e[i].dir) continue;
        if (jp(p, sizeof p, dst, l->e[i].rel)) return -1;
        if (lstat(p, &st) || !S_ISREG(st.st_mode) || (int64_t)st.st_size != l->e[i].size) {
            MSG("Copy check failed (%s: wrong size): nothing was changed.", l->e[i].rel); return -1;
        }
        if (e16i_sha256_file(p, h) || strcmp(h, l->e[i].hash)) {
            MSG("Copy check failed (%s reads back different): nothing was changed.", l->e[i].rel); return -1;
        }
        snprintf(sp, sizeof sp, "%s.sha256", l->e[i].rel);
        side = list_find(l, sp);
        if (side && (!l->plugins || side->from == l->e[i].from)) {   /* (a plug-in's that came with another copy says nothing about this one) */
            if (e16i_want_sha(p, want)) { MSG("Copy check failed (%s.sha256 is not a SHA-256): nothing was changed.", l->e[i].rel); return -1; }
            if (strcmp(want, h)) { MSG("Copy check failed (%s does not match its .sha256): nothing was changed.", l->e[i].rel); return -1; }
        }
        prog(pg, l->e[i].size, "CHECKING");
    }
    return 0;
}
static int write_marker(const char *p, const char *what)
{
    FILE *f = fopen(p, "w");
    if (!f) return -1;
    fprintf(f, "%s\n", what);
    if (fflush(f) || fsync(fileno(f))) { fclose(f); return -1; }
    return fclose(f);
}
/* .new -> target, the old target -> .prev (replacing an older .prev). Recoverable at every step (recover_tag). */
static int swap_in(const char *root, const char *tag, char *msg, size_t ml)
{
    char t[1100], pnew[1100], pprev[1100], pswap[1100];
    int had_old;
    if (target_of(root, tag, t, sizeof t) || inst_of(root, tag, "new", pnew, sizeof pnew) || inst_of(root, tag, "prev", pprev, sizeof pprev)
        || inst_of(root, tag, "swap", pswap, sizeof pswap)) return -1;
    had_old = exists(t);
    if (write_marker(pswap, had_old ? "old" : "none")) { MSG("Cannot write %s.", pswap); return -1; }
    sync_all(root);
    if (had_old) {
        if (exists(pprev) && drop_via_del(root, tag, pprev)) { MSG("Cannot clear the older backup of %s.", tag); goto undo; }
        if (rename(t, pprev)) { MSG("Cannot move the installed %s aside (%s).", tag, strerror(errno)); goto undo; }
        sync_all(root);
    }
#ifdef E16_HOST
    { const char *die = getenv("E16_TEST_DIE_AT"); if (die && !strcmp(die, "swap")) { LOG("TEST: power lost in the swap"); _exit(9); } }
#endif
    if (rename(pnew, t)) {
        MSG("Cannot put the new %s in place (%s).", tag, strerror(errno));
        if (had_old && rename(pprev, t)) LOG("could not put the old %s back: the next start will", tag);
        goto undo;
    }
    sync_all(root);
    unlink(pswap);
    sync_all(root);
    return 0;
undo:
    safe_rm(root, pnew);
    if (exists(t) || !had_old) unlink(pswap);
    sync_all(root);
    return -1;
}

int e16i_install(const char *root, const char *id, const char *src_dir, const char *kernel_src,
                 e16i_progress_fn progress, void *ctx, char *msg, size_t ml)
{
    char t[1100], kt[1100], ini[1100], pnew[1100], knew[1100], inst[1100];
    list_t la = { 0 }, lk = { 0 };
    struct statvfs vs;
    int64_t need = 0, freeb, cl;
    prog_t pg = { progress, ctx, 0, 0 };
    int i, r = -1;
    const char *abase[2], *kbase[2];
    if (!id_ok(id)) { MSG("%s is not an app id.", id); return -1; }
    if (e16i_root_ready(root, msg, ml)) return -1;
    e16i_recover(root);
    if (target_of(root, id, t, sizeof t) || target_of(root, E16I_KERNEL_TAG, kt, sizeof kt) || jp(ini, sizeof ini, src_dir, "app.ini")
        || inst_of(root, id, "new", pnew, sizeof pnew) || inst_of(root, E16I_KERNEL_TAG, "new", knew, sizeof knew) || jp(inst, sizeof inst, root, ".install"))
        { MSG("A path is too long."); return -1; }
    if (!is_reg(ini)) { MSG("The stick's %s has no app.ini: not installed.", id); return -1; }
    if (exists(t)) {                                      /* never replace what is not ours */
        char tini[1100];
        if (!is_dir(t) || jp(tini, sizeof tini, t, "app.ini") || !is_reg(tini)) {
            MSG("The internal apps/%s has no app.ini: it is not an app folder, so it was left alone.", id); return -1;
        }
    }
    if (kernel_src && exists(kt) && !is_dir(kt)) { MSG("The internal kernel is not a folder: not touched."); return -1; }
    if (scan(&la, src_dir, "", 0, NULL, 0)) { MSG("Cannot read the app folder on the stick."); goto out; }
    if (kernel_src) {
        if (scan(&lk, kernel_src, "", 0, NULL, 0)) { MSG("Cannot read the kernel folder on the stick."); goto out; }
        if (is_dir(kt) && scan(&lk, kt, "", 1, &lk, 0)) { MSG("Cannot read the internal kernel folder."); goto out; }   /* kept files */
    }
    if (statvfs(root, &vs)) { MSG("Cannot read the free space (%s).", strerror(errno)); goto out; }
    cl = vs.f_frsize ? (int64_t)vs.f_frsize : (int64_t)vs.f_bsize;
    if (cl < 512) cl = 512;
    freeb = (int64_t)vs.f_bavail * (int64_t)(vs.f_frsize ? vs.f_frsize : vs.f_bsize);
#ifdef E16_HOST
    if (getenv("E16_TEST_FREE_MB")) freeb = (int64_t)atoll(getenv("E16_TEST_FREE_MB")) * 1024 * 1024;
#endif
    for (i = 0; i < la.n; i++) { need += la.e[i].dir ? cl : (la.e[i].size + cl - 1) / cl * cl; pg.total += la.e[i].size; }
    for (i = 0; i < lk.n; i++) { need += lk.e[i].dir ? cl : (lk.e[i].size + cl - 1) / cl * cl; pg.total += lk.e[i].size; }
    pg.total *= 2;                                        /* copy + check */
    LOG("install %s: %d entries%s, needs %lld bytes + margin, %lld free", id, la.n + lk.n, kernel_src ? " (with the kernel)" : "",
        (long long)need, (long long)freeb);
    if (need + E16I_MARGIN > freeb) {
        MSG("Not enough space: needs %lld MB, %lld MB free.", (long long)((need + E16I_MARGIN + 1048575) / 1048576), (long long)(freeb / 1048576));
        goto out;
    }
    if (!is_dir(inst) && mkdir(inst, 0755)) { MSG("Cannot make %s (%s).", inst, strerror(errno)); goto out; }
    if (exists(pnew)) safe_rm(root, pnew);
    if (exists(knew)) safe_rm(root, knew);
    abase[0] = src_dir; abase[1] = src_dir;
    kbase[0] = kernel_src ? kernel_src : ""; kbase[1] = kt;
    if (stage(pnew, abase, &la, &pg, msg, ml)) goto fail;
    if (kernel_src && stage(knew, kbase, &lk, &pg, msg, ml)) goto fail;
    sync_all(root);
    drop_caches();
    if (verify(pnew, &la, &pg, msg, ml)) goto fail;
    if (kernel_src && verify(knew, &lk, &pg, msg, ml)) goto fail;
    if (progress) progress(ctx, pg.total, pg.total, "FINISHING");
    if (swap_in(root, id, msg, ml)) goto fail;
    LOG("install %s: in place%s", id, exists(t) ? "" : " (?)");
    if (kernel_src) {
        if (swap_in(root, E16I_KERNEL_TAG, msg, ml)) {
            char m2[200];
            snprintf(m2, sizeof m2, "The app was installed, but the kernel was not: %s", msg ? msg : "");
            if (msg && ml) snprintf(msg, ml, "%s", m2);
            goto fail;
        }
        LOG("install %s: the kernel is in place", id);
    }
    r = 0;
    goto out;
fail:
    safe_rm(root, pnew);
    safe_rm(root, knew);
    sync_all(root);
out:
    free(la.e); free(lk.e);
    return r;
}

static int read_num(const char *dir, const char *name)
{
    char p[1100]; FILE *f; int v = 0;
    if (jp(p, sizeof p, dir, name) || !(f = fopen(p, "r"))) return 0;
    if (fscanf(f, "%d", &v) != 1) v = 0;
    fclose(f); return v;
}
static int put_file(const char *dst, const char *src, const char *text, size_t n)      /* a finished copy, checked, then renamed over dst */
{
    char tmp[1100], ha[65], hb[65]; FILE *i = NULL, *o; char b[65536]; size_t k; int bad = 0;
    if (snprintf(tmp, sizeof tmp, "%s.new", dst) >= (int)sizeof tmp || (src && !(i = fopen(src, "rb")))) return -1;
    if (!(o = fopen(tmp, "wb"))) { if (i) fclose(i); return -1; }
    if (i) { while ((k = fread(b, 1, sizeof b, i)) > 0) if (fwrite(b, 1, k, o) != k) { bad = 1; break; } if (ferror(i)) bad = 1; fclose(i); }
    else if (fwrite(text, 1, n, o) != n) bad = 1;
    if (fflush(o) || fsync(fileno(o))) bad = 1;
    if (fclose(o)) bad = 1;
    if (!bad && src && (e16i_sha256_file(src, ha) || e16i_sha256_file(tmp, hb) || strcmp(ha, hb))) bad = 1;
    if (bad || rename(tmp, dst)) { unlink(tmp); return -1; }
    return 0;
}
int e16i_install_boot(const char *root, const char *stick, const char *id, char *msg, size_t ml)
{
    char s[1100], d[1100], prev[1100], conf[8192], line[1024], apps[1100]; size_t n = 0; int seen = 0, vs, vi; FILE *f;
    if (!id_ok(id)) { MSG("%s is not an app id.", id); return -1; }
    if (jp(s, sizeof s, stick, "autoexec.bin") || jp(d, sizeof d, root, "autoexec.bin") || jp(prev, sizeof prev, root, "autoexec.bin.prev")) { MSG("A path is too long."); return -1; }
    vs = read_num(stick, "bootmenu.version"); vi = read_num(root, "bootmenu.version");
    if (is_reg(s) && (vs >= vi || !is_reg(d))) {
        char v[32];
        if (is_reg(d) && e16i_compare_files(s, d) && put_file(prev, d, NULL, 0)) { MSG("The old start menu could not be kept: nothing was changed."); return -1; }
        if (put_file(d, s, NULL, 0)) { MSG("The start menu could not be copied (%s).", strerror(errno)); return -1; }
        snprintf(v, sizeof v, "%d\n", vs); if (!jp(s, sizeof s, root, "bootmenu.version")) put_file(s, NULL, v, strlen(v));
    } else if (!is_reg(d)) { MSG("The stick has no autoexec.bin: the start menu is not on the internal storage."); return -1; }
    if (jp(s, sizeof s, root, "bootmenu.conf")) { MSG("A path is too long."); return -1; }
    if ((f = fopen(s, "r"))) {
        while (fgets(line, sizeof line, f)) {
            const char *q = line; while (*q == ' ' || *q == '\t') q++;
            if (!strncmp(q, "default", 7) && strchr(" \t=", q[7])) {
                char now[64] = "", src[16] = "", ini[1100]; const char *e = strchr(q, '='); int usb;
                if (seen) continue;
                seen = 1; if (e) sscanf(e + 1, " %63[^ \t\r\n@]@%15[^ \t\r\n]", now, src);
                /* "none" stays; the player's choice stays while that app is there (<id>@usb: on the stick); an app's older id (sp16app -> sp16app612) gives
                 * way to the newer one, and the stick's copy to the one installed now */
                usb = !strcmp(src, "usb");
                snprintf(apps, sizeof apps, "%s", usb ? stick : root);
                if (strcmp(now, "none") && (snprintf(ini, sizeof ini, "%s/apps/%s/app.ini", apps, now) >= (int)sizeof ini || !now[0] || !is_reg(ini) || (!strncmp(id, now, strlen(now)) && (usb || strcmp(id, now)))))
                    snprintf(line, sizeof line, "default=%s\n", id);
            }
            if (n + strlen(line) >= sizeof conf - 80) { fclose(f); MSG("bootmenu.conf is too long: not changed."); return -1; }
            memcpy(conf + n, line, strlen(line)); n += strlen(line);
        }
        fclose(f); if (n && conf[n - 1] != '\n') conf[n++] = '\n';
    }
    if (!seen) n += (size_t)snprintf(conf + n, sizeof conf - n, "default=%s\n", id);
    if (put_file(s, NULL, conf, n)) { MSG("bootmenu.conf could not be written (%s).", strerror(errno)); return -1; }
    sync_all(root); LOG("install %s: the start menu (%d) and default=%s are in place", id, vs, id);
    return 0;
}

/* ---------- the shared plug-ins ---------- */
static int is_sum(const char *rel) { const size_t n = strlen(rel); return n > 7 && !strcasecmp(rel + n - 7, ".sha256"); }
/* the plug-in a file belongs to: the .clap or .lv2 folder it is in, else the file itself. 1 = another one than the last time */
static int next_name(char *last, size_t n, const char *rel)
{
    size_t k = strcspn(rel, "/");
    while (rel[k] && (k < 4 || strncasecmp(rel + k - 4, ".lv2", 4)) && (k < 5 || strncasecmp(rel + k - 5, ".clap", 5))) k += 1 + strcspn(rel + k + 1, "/");
    if (strlen(last) == k && !strncmp(last, rel, k)) return 0;
    snprintf(last, n, "%.*s", (int)k, rel);
    return 1;
}
int e16i_plugins_compare(const char *src, const char *root, e16i_plugins_t *c)
{
    char t[1100], fresh[512] = "", differ[512] = "", inside[512] = "";
    list_t l = { 0 };
    int r = -1, i;
    memset(c, 0, sizeof *c);
    l.plugins = 1;
    if (target_of(root, E16I_PLUGINS_TAG, t, sizeof t) || scan(&l, src, "", 0, NULL, 0) || (is_dir(t) && scan(&l, t, "", 1, &l, 0))) goto out;
    qsort(l.e, (size_t)l.n, sizeof l.e[0], cmp_ent);         /* the files of one plug-in in a row */
    for (i = 0; i < l.n; i++) {
        const ent_t *e = &l.e[i];
        char p[1100], q[1100];
        struct stat st;
        if (is_sum(e->rel)) continue;
        if (e->from) { if (!e->dir) c->inside += next_name(inside, sizeof inside, e->rel); continue; }
        if (jp(p, sizeof p, src, e->rel) || jp(q, sizeof q, t, e->rel)) goto out;
        if (lstat(q, &st)) {
            if (errno != ENOENT && errno != ENOTDIR) goto out;
            if (!e->dir) c->fresh += next_name(fresh, sizeof fresh, e->rel);
            continue;
        }
        if (e->dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode) && (int64_t)st.st_size == e->size && !e16i_compare_files(p, q)) continue;
        if (next_name(differ, sizeof differ, e->rel)) {
            const size_t n = strlen(c->names);
            if (n + strlen(differ) + 8 < sizeof c->names) snprintf(c->names + n, sizeof c->names - n, "%s%s", c->differ ? ", " : "", differ);
            else if (n < 3 || strcmp(c->names + n - 3, "...")) snprintf(c->names + n, sizeof c->names - n, "%s", n ? ", ..." : "...");
            c->differ++;
        }
    }
    r = 0;
out:
    free(l.e);
    return r;
}
int e16i_plugins_install(const char *root, const char *src, e16i_progress_fn progress, void *ctx, char *msg, size_t ml)
{
    char t[1100], pnew[1100], pprev[1100], pswap[1100], inst[1100];
    list_t l = { 0 };
    struct statvfs vs;
    int64_t need = 0, freeb, cl;
    prog_t pg = { progress, ctx, 0, 0 };
    const char *base[2];
    struct stat old;
    int i, r = -1, had;
    if (e16i_root_ready(root, msg, ml)) return -1;
    if (target_of(root, E16I_PLUGINS_TAG, t, sizeof t) || inst_of(root, E16I_PLUGINS_TAG, "new", pnew, sizeof pnew)
        || inst_of(root, E16I_PLUGINS_TAG, "prev", pprev, sizeof pprev) || inst_of(root, E16I_PLUGINS_TAG, "swap", pswap, sizeof pswap)
        || jp(inst, sizeof inst, root, ".install")) { MSG("A path is too long."); return -1; }
    had = exists(t);
    e16i_recover(root);
    if (!had && (exists(t) || exists(pprev) || exists(pswap))) {           /* an update was cut short: what was inside may be there and nowhere else */
        MSG(exists(t) ? "The plug-ins that were inside are back in place: nothing was installed. Choose PLUG-INS again."
                      : "The plug-ins that were inside could not be put back yet: nothing was installed. Switch the unit off and on again.");
        return -1;
    }
    if (lstat(t, &old) ? errno != ENOENT : !S_ISDIR(old.st_mode)) { MSG("The internal Plugins cannot be read, or is not a folder: not touched."); return -1; }
    l.plugins = 1;
    if (!is_dir(src) || scan(&l, src, "", 0, NULL, 0)) { MSG("Cannot read the Plugins folder on the stick."); goto out; }
    if (!l.n) { MSG("The Plugins folder on the stick is empty: nothing was changed."); goto out; }
    for (i = 0; i < l.n; i++) {                           /* a copy that went wrong on the stick never replaces one inside */
        char p[1100];
        struct stat st;
        if (l.e[i].dir || l.e[i].size || jp(p, sizeof p, t, l.e[i].rel) || lstat(p, &st) || (S_ISREG(st.st_mode) && !st.st_size)) continue;
        MSG("%s on the stick is empty: nothing was changed.", l.e[i].rel);
        goto out;
    }
    if (is_dir(t) && scan(&l, t, "", 1, &l, 0)) { MSG("Cannot read the internal Plugins folder."); goto out; }        /* kept */
    if (statvfs(root, &vs)) { MSG("Cannot read the free space (%s).", strerror(errno)); goto out; }
    cl = vs.f_frsize ? (int64_t)vs.f_frsize : (int64_t)vs.f_bsize;
    if (cl < 512) cl = 512;
    freeb = (int64_t)vs.f_bavail * (int64_t)(vs.f_frsize ? vs.f_frsize : vs.f_bsize);
#ifdef E16_HOST
    if (getenv("E16_TEST_FREE_MB")) freeb = (int64_t)atoll(getenv("E16_TEST_FREE_MB")) * 1024 * 1024;
#endif
    for (i = 0; i < l.n; i++) { need += l.e[i].dir ? cl : (l.e[i].size + cl - 1) / cl * cl; pg.total += l.e[i].size; }
    pg.total *= 2;                                        /* copy + check */
    LOG("install the plug-ins: %d entries, needs %lld bytes + margin, %lld free", l.n, (long long)need, (long long)freeb);
    if (need + E16I_MARGIN > freeb) {
        MSG("Not enough space: needs %lld MB, %lld MB free.", (long long)((need + E16I_MARGIN + 1048575) / 1048576), (long long)(freeb / 1048576));
        goto out;
    }
    if (!is_dir(inst) && mkdir(inst, 0755)) { MSG("Cannot make %s (%s).", inst, strerror(errno)); goto out; }
    base[0] = src; base[1] = t;
    if (stage(pnew, base, &l, &pg, msg, ml)) goto fail;
    sync_all(root);
    drop_caches();
    if (verify(pnew, &l, &pg, msg, ml)) goto fail;
    if (progress) progress(ctx, pg.total, pg.total, "FINISHING");
    if (swap_in(root, E16I_PLUGINS_TAG, msg, ml)) goto fail;
    if (exists(pprev)) { drop_via_del(root, E16I_PLUGINS_TAG, pprev); sync_all(root); }
    LOG("install the plug-ins: in place");
    r = 0;
    goto out;
fail:
    safe_rm(root, pnew);
    sync_all(root);
out:
    free(l.e);
    return r;
}
int e16i_plugins_remove(const char *root, char *msg, size_t ml)
{
    char t[1100], pdel[1100], inst[1100];
    if (e16i_root_ready(root, msg, ml)) return -1;
    e16i_recover(root);
    if (target_of(root, E16I_PLUGINS_TAG, t, sizeof t) || inst_of(root, E16I_PLUGINS_TAG, "del", pdel, sizeof pdel) || jp(inst, sizeof inst, root, ".install"))
        { MSG("A path is too long."); return -1; }
    if (!is_dir(t)) { MSG("There are no plug-ins on the internal storage."); return -1; }
    if (!is_dir(inst) && mkdir(inst, 0755)) { MSG("Cannot make %s (%s).", inst, strerror(errno)); return -1; }
    if (exists(pdel)) safe_rm(root, pdel);
    if (rename(t, pdel)) { MSG("Cannot remove the plug-ins (%s).", strerror(errno)); return -1; }
    sync_all(root);
    if (safe_rm(root, pdel)) LOG("remove the plug-ins: some files are left in .install (deleted at the next start)");
    sync_all(root);
    LOG("remove the plug-ins: done");
    return 0;
}

int e16i_has_prev(const char *root, const char *id)
{
    char p[1100], ini[1100];
    return id_ok(id) && !inst_of(root, id, "prev", p, sizeof p) && !jp(ini, sizeof ini, p, "app.ini") && is_reg(ini);
}

int e16i_remove(const char *root, const char *id, char *msg, size_t ml)
{
    char t[1100], ini[1100], pdel[1100], pprev[1100], inst[1100];
    if (!id_ok(id)) { MSG("%s is not an app id.", id); return -1; }
    if (e16i_root_ready(root, msg, ml)) return -1;
    e16i_recover(root);
    if (target_of(root, id, t, sizeof t) || jp(ini, sizeof ini, t, "app.ini") || inst_of(root, id, "del", pdel, sizeof pdel)
        || inst_of(root, id, "prev", pprev, sizeof pprev) || jp(inst, sizeof inst, root, ".install")) { MSG("A path is too long."); return -1; }
    if (!is_dir(t)) { MSG("%s is not installed.", id); return -1; }
    if (!is_reg(ini)) { MSG("The internal apps/%s has no app.ini: it is not an app folder, so it was left alone.", id); return -1; }
    if (!is_dir(inst) && mkdir(inst, 0755)) { MSG("Cannot make %s (%s).", inst, strerror(errno)); return -1; }
    if (exists(pdel)) safe_rm(root, pdel);
    if (rename(t, pdel)) { MSG("Cannot remove %s (%s).", id, strerror(errno)); return -1; }
    sync_all(root);
    if (safe_rm(root, pdel)) LOG("remove %s: some files are left in .install (deleted at the next start)", id);
    if (exists(pprev)) drop_via_del(root, id, pprev);  /* its backup goes too: nothing left to roll back to */
    sync_all(root);
    LOG("remove %s: done (its data folder is kept)", id);
    return 0;
}

int e16i_rollback(const char *root, const char *id, char *msg, size_t ml)
{
    char t[1100], ini[1100], pprev[1100], pold[1100], pswap[1100];
    if (!id_ok(id)) { MSG("%s is not an app id.", id); return -1; }
    if (e16i_root_ready(root, msg, ml)) return -1;
    e16i_recover(root);
    if (target_of(root, id, t, sizeof t) || jp(ini, sizeof ini, t, "app.ini") || inst_of(root, id, "prev", pprev, sizeof pprev)
        || inst_of(root, id, "old", pold, sizeof pold) || inst_of(root, id, "swap", pswap, sizeof pswap)) { MSG("A path is too long."); return -1; }
    if (!is_reg(ini)) { MSG("The internal apps/%s has no app.ini: it is not an app folder, so it was left alone.", id); return -1; }
    if (!e16i_has_prev(root, id)) { MSG("There is no earlier version of %s to go back to.", id); return -1; }
    if (write_marker(pswap, "rollback")) { MSG("Cannot write %s.", pswap); return -1; }
    sync_all(root);
    if (rename(t, pold)) { MSG("Cannot move the installed %s aside (%s).", id, strerror(errno)); unlink(pswap); sync_all(root); return -1; }
    sync_all(root);
#ifdef E16_HOST
    { const char *die = getenv("E16_TEST_DIE_AT"); if (die && !strcmp(die, "rollback")) { LOG("TEST: power lost in the rollback"); _exit(9); } }
#endif
    if (rename(pprev, t)) {
        MSG("Cannot put the earlier %s in place (%s).", id, strerror(errno));
        if (rename(pold, t)) LOG("could not put %s back: the next start will", id);
        else unlink(pswap);
        sync_all(root);
        return -1;
    }
    sync_all(root);
    if (rename(pold, pprev)) LOG("rollback %s: the version rolled back from could not be kept as .prev", id);
    sync_all(root);
    unlink(pswap);
    sync_all(root);
    LOG("rollback %s: done (the version before is now the backup)", id);
    return 0;
}
