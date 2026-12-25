/* Ember16 boot: install / update / remove / roll back an app folder on the internal storage (user 2026-12-19:
 * "RUN FROM USB / INSTALL TO INTERNAL"). No drawing here: the menu draws, this file copies, so a later installer can
 * reuse it. Our own code (MIT, like the menu).
 *
 * Layout (shared contract 0.2 section 3, plus .install/):
 *   <root>/apps/<id>/            the installed app (root = /mnt/emmc/sp16boot on the unit)
 *   <root>/kernel/               the shared Linux 6.12 files
 *   <root>/Plugins/              the shared plug-ins (CLAP, LV2), for every program that uses them
 *   <root>/.install/<tag>.new    a copy being made (deleted at the next start if it was not finished)
 *   <root>/.install/<tag>.prev   the version before the last update (one rollback level)
 *   <root>/.install/<tag>.swap   "old" | "none" | "rollback": a swap in progress (start-up recovery reads it)
 *   <root>/.install/<tag>.old    the current version during a rollback
 *   <root>/.install/<tag>.del    a folder being removed
 * <tag> is the app id, "@kernel" for kernel/ or "@plugins" for Plugins/ (never valid app ids).
 * Nothing outside apps/<id>, kernel/, Plugins/ and .install/ is ever written or deleted; a folder in apps/ without app.ini is
 * never deleted or replaced (it is not ours). */
#ifndef E16INSTALL_H
#define E16INSTALL_H
#include <stddef.h>
#include <stdint.h>

/* the start from the internal storage: the stick's autoexec.bin (kept as autoexec.bin.prev; only when its number in bootmenu.version is
 * the same or higher) and `default=<id>` in bootmenu.conf (every other line stays). Each by a finished copy and a rename. 0 = done */
int e16i_install_boot(const char *root, const char *stick, const char *id, char *msg, size_t ml);

#define E16I_MARGIN (20LL * 1024 * 1024)      /* free space kept on top of the copy */
#define E16I_KERNEL_TAG "@kernel"
#define E16I_PLUGINS_TAG "@plugins"

typedef void (*e16i_log_fn)(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern e16i_log_fn e16i_log;                 /* set by the caller; NULL = stderr */

/* done / total in bytes; phase: "COPYING" | "CHECKING" | "FINISHING" */
typedef void (*e16i_progress_fn)(void *ctx, int64_t done, int64_t total, const char *phase);

/* SHA-256 of a file: hex[65]; 0 = ok */
int e16i_sha256_file(const char *path, char hex[65]);
/* the first 64 hex digits of <path>.sha256 (lower-case) into hex[65]; 0 = ok */
int e16i_want_sha(const char *path, char hex[65]);

/* is <root> on a mounted, writable volume (the unit: /mnt/emmc must be a vfat mount, never the NAND root file
 * system)? Creates <root>/apps if needed. 0 = ready, else msg says why. */
int e16i_root_ready(const char *root, char *msg, size_t ml);

/* start-up recovery: finishes or undoes whatever an interrupted install / rollback / remove left in .install/.
 * Returns the number of things fixed (logged). */
int e16i_recover(const char *root);

/* 0 = the two app folders hold the same files (names, sizes, SHA-256), 1 = they differ, -1 = cannot read */
int e16i_compare(const char *a, const char *b);
/* 1 = the stick's kernel/ holds zImage-sp16-dtb + .sha256 and some .sha256 there differs from the internal one (or
 * the internal one is missing): worth offering; 0 = not */
int e16i_kernel_offer(const char *stick_kernel_dir, const char *root);

/* the whole install / update: space check, copy to .install/<id>.new (and .install/@kernel.new when kernel_src is
 * given), verify (sizes + re-read SHA-256 of every file + every file's .sha256 when there is one), sync, then swap in
 * (the old one to .install/<tag>.prev). 0 = done; else msg is a plain sentence and the installed version is as it was. */
int e16i_install(const char *root, const char *id, const char *src_dir, const char *kernel_src,
                 e16i_progress_fn progress, void *ctx, char *msg, size_t ml);
/* REMOVE: apps/<id> (must hold app.ini) and its .prev. 0 = done */
int e16i_remove(const char *root, const char *id, char *msg, size_t ml);
/* ROLLBACK: apps/<id> <-> .install/<id>.prev. 0 = done */
int e16i_rollback(const char *root, const char *id, char *msg, size_t ml);
/* the shared plug-ins. compare: <src> (the stick's Plugins/) against the ones inside, 0 = done, -1 = cannot read. install: as
 * e16i_install, for <root>/Plugins; what is only inside is kept; an empty file never replaces one inside; no backup stays (the stick is
 * the source). remove: the whole folder. 0 = done, else msg and nothing changed */
typedef struct {
    int fresh, differ, inside;                /* plug-ins that are only on the stick, on both but not the same, only inside */
    char names[88];                           /* the first ones that differ, "Kerf.clap, Set.lv2, ..." */
} e16i_plugins_t;
int e16i_plugins_compare(const char *src, const char *root, e16i_plugins_t *c);
int e16i_plugins_install(const char *root, const char *src, e16i_progress_fn progress, void *ctx, char *msg, size_t ml);
int e16i_plugins_remove(const char *root, char *msg, size_t ml);
/* does .install/<id>.prev hold an app (app.ini)? */
int e16i_has_prev(const char *root, const char *id);
#endif
