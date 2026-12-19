/* [l2cmp] syscall / clock cost on the unit, read-only (no writes anywhere): the per-block calls of the audio thread
 * (src/audio.c loop: clock_gettime MONOTONIC x3-4, CLOCK_THREAD_CPUTIME_ID x1, getrusage(RUSAGE_THREAD) x1) plus a
 * null syscall (getppid) and a plain memory/ALU loop (cache + core speed, no kernel). Usage: sysbench [cpu] [n]
 * (default cpu -1 = no pinning, n 20000). Syscall costs: min over n/100 batches of 100 (preemption only adds). Same static softfp binary runs on stock 3.0.101 and on 6.12.
 * Build: docker run --rm -v $PWD:/w sp16-app-tc:native arm-linux-gnueabi-gcc -static -O2 -march=armv7-a \
 *   -mfpu=neon -mfloat-abi=softfp -o /w/tools/aperf/sysbench /w/tools/aperf/sysbench.c -lrt */
#define _GNU_SOURCE
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#ifndef RUSAGE_THREAD
#define RUSAGE_THREAD 1
#endif
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static volatile unsigned sink;
static unsigned char mem[4u << 20];                       /* 4 MB: bigger than the 1 MB L2 */
int main(int argc, char **argv)
{
    const int cpu = argc > 1 ? atoi(argv[1]) : -1, n = argc > 2 ? atoi(argv[2]) : 20000;
    struct timespec t; struct rusage ru; int i; double a, b;
    if (cpu >= 0) { cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s); if (sched_setaffinity(0, sizeof s, &s)) perror("affinity"); }
    setvbuf(stdout, 0, _IONBF, 0);
    /* min over many short batches: a preempting FIFO thread (the app's audio) only ever adds time */
#define BEST(label, call) do { double best = 1e9; int r; for (r = 0; r < n / 100; r++) { a = now(); \
        for (i = 0; i < 100; i++) call; b = now(); if (b - a < best) best = b - a; } \
        printf("%-32s %7.0f ns\n", label, best * 1e9 / 100); } while (0)
    BEST("clock_gettime(MONOTONIC)", clock_gettime(CLOCK_MONOTONIC, &t));
    BEST("clock_gettime(THREAD_CPUTIME)", clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t));
    BEST("getrusage(RUSAGE_THREAD)", getrusage(RUSAGE_THREAD, &ru));
    BEST("null syscall (getppid)", syscall(SYS_getppid));
    {   /* ALU only: core clock check (should match on both kernels at 996 MHz) */
        unsigned x = 1; a = now(); for (i = 0; i < 50000000; i++) x = x * 1664525u + 1013904223u; b = now(); sink = x;
        printf("ALU 50M dependent mul-add       %7.2f ns/iter\n", (b - a) * 1e9 / 50000000.0);
    }
    {   /* L1/L2 resident read (64 KB) and DDR streaming read (4 MB), 32-byte lines */
        unsigned s = 0; int r, k;
        memset(mem, 1, sizeof mem);
        a = now(); for (r = 0; r < 2000; r++) for (k = 0; k < 65536; k += 32) s += mem[k]; b = now();
        printf("64 KB read, per line            %7.2f ns\n", (b - a) * 1e9 / (2000.0 * 2048));
        a = now(); for (r = 0; r < 20; r++) for (k = 0; k < (int)sizeof mem; k += 32) s += mem[k]; b = now();
        printf("4 MB stream read, per line      %7.2f ns\n", (b - a) * 1e9 / (20.0 * (sizeof mem / 32)));
        sink = s;
    }
    {   /* dependent random loads (pointer chase, 32-byte stride slots): L1 (16 KB), L2 (256 KB), DDR (8 MB of the 4 MB
         * buffer x2 is not possible: 4 MB) - load-to-use latency, the part prefetch cannot hide */
        static const unsigned sz[3] = { 16u << 10, 256u << 10, 4u << 20 };
        static const char *nm[3] = { "chase 16 KB (L1), per load", "chase 256 KB (L2), per load", "chase 4 MB (DDR), per load" };
        int z;
        for (z = 0; z < 3; z++) {
            const unsigned slots = sz[z] / 32; unsigned k, p = 0, x = 12345, *u = (unsigned *)mem; int r;
            for (k = 0; k < slots; k++) u[k * 8] = k;              /* identity, then a random cycle (Sattolo) */
            for (k = slots - 1; k > 0; k--) { unsigned j, tmp; x = x * 1103515245u + 12345u; j = (x >> 8) % k; tmp = u[k * 8]; u[k * 8] = u[j * 8]; u[j * 8] = tmp; }
            a = now(); for (r = 0; r < 2000000; r++) p = u[p * 8]; b = now(); sink = p;
            printf("%-32s %7.2f ns\n", nm[z], (b - a) * 1e9 / 2000000.0);
        }
    }
    return 0;
}
