/* SPDX-License-Identifier: GPL-2.0-only */
/* Stands in for the etnaviv driver and the GC320, see blit2d.c */
#include <stddef.h>
#include <sys/types.h>
int model_ioctl(int card, unsigned long request, void *arg);
int model_open(const char *path, int flags, ...);
void *model_mmap(void *at, size_t size, int prot, int flags, int card, off_t offset);
int model_munmap(void *at, size_t size);
int model_close(int card);
extern int model_refuse;
#define ioctl model_ioctl
#define open(...) model_open(__VA_ARGS__)
#define mmap model_mmap
#define munmap model_munmap
#define close model_close
