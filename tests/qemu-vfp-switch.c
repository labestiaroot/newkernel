/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Do a thread's VFP and NEON registers survive everything that takes the CPU away from it?
 *
 * Twelve threads on four CPUs. Each round loads a new random pattern into all 32 registers and FPSCR,
 * makes one system call without touching them, and compares. Meanwhile threads move between CPUs, sleep,
 * wake each other, fork and get signals whose handler destroys the registers. The main thread reads and
 * replaces the registers of a stopped child as a debugger does.
 *
 * Then one thread does nothing but NEON instructions while another one moves it between two CPUs.
 * The first instruction after a move traps, and the thread can be moved again before the kernel has
 * handled the trap. A SIGILL means that the kernel took the instruction for an invalid one.
 * A NEON instruction that really is invalid must still end in one SIGILL each time.
 *
 * Not covered: exec while the thread is moved, kernel code that uses NEON, suspend, CPUs that go offline.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/ptrace.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define THREADS 12
#define SECONDS 40
#define PUSHED_SECONDS 15
#define INVALID 200
#define FPSCR_ROUNDING (3u << 22)
#define GETVFPREGS 27
#define SETVFPREGS 28

/* The layout of the kernel's struct user_vfp, padded to 8 bytes. */
struct regs {
	uint64_t d[32];
	uint32_t fpscr, pad;
};

/* Load the pattern, make the system call call[0](call[1] ... call[6]), spin, store the registers. */
long hold(const struct regs *pattern, struct regs *result, unsigned int spin, const long *call);
asm("	.text\n	.arm\n	.fpu neon\n	.align 2\n	.type hold, %function\nhold:\n"
    "	push {r4-r10, lr}\n	vpush {d8-d15}\n	mov r8, r1\n	mov r9, r2\n	mov r6, r3\n"
    "	vldmia r0!, {d0-d15}\n	vldmia r0!, {d16-d31}\n	ldr r1, [r0]\n	vmsr fpscr, r1\n"
    "	ldr r7, [r6]\n	ldr r0, [r6, #4]\n	ldr r1, [r6, #8]\n	ldr r2, [r6, #12]\n"
    "	ldr r3, [r6, #16]\n	ldr r4, [r6, #20]\n	ldr r5, [r6, #24]\n	svc #0\n"
    "1:	subs r9, r9, #1\n	bpl 1b\n"
    "	vstmia r8!, {d0-d15}\n	vstmia r8!, {d16-d31}\n	vmrs r1, fpscr\n	str r1, [r8]\n"
    "	mov r2, #0\n	vmsr fpscr, r2\n	vpop {d8-d15}\n	pop {r4-r10, pc}\n");

static volatile int stop;
static int wrong, gate[THREADS];
static unsigned long rounds, moves, signals, forks, debugger, pushes, killed, refused;
static pthread_t threads[THREADS];

static uint32_t next(uint32_t *seed)
{
	*seed ^= *seed << 13;
	*seed ^= *seed >> 17;
	return *seed ^= *seed << 5;
}

static void pattern(struct regs *p, uint32_t *seed)
{
	for (int i = 0; i < 32; i++)
		p->d[i] = (uint64_t)next(seed) << 32 | next(seed);
	p->fpscr = next(seed) & FPSCR_ROUNDING;
	p->pad = 0;
}

static int differ(const struct regs *want, const struct regs *got)
{
	return memcmp(want->d, got->d, sizeof(want->d)) || ((want->fpscr ^ got->fpscr) & FPSCR_ROUNDING);
}

static void compare(const char *after, const struct regs *want, const struct regs *got)
{
	if (differ(want, got) && __sync_fetch_and_add(&wrong, 1) < 5)
		printf("VFP_FAIL registers changed after %s\n", after);
}

static void handler(int number)
{
	long call[7] = { SYS_gettid };
	struct regs mine, got;

	(void)number;
	memset(&mine, 0x5a, sizeof(mine));
	mine.fpscr = FPSCR_ROUNDING;
	hold(&mine, &got, 20, call);
	compare("a system call in a signal handler", &mine, &got);
	__sync_fetch_and_add(&signals, 1);
}

static void try_fork(uint32_t *seed)
{
	long call[7] = { SYS_clone, SIGCHLD };
	struct regs want, got;
	int status = 0;
	long child;

	pattern(&want, seed);
	child = hold(&want, &got, next(seed) % 3000, call);
	if (!child)
		syscall(SYS_exit_group, differ(&want, &got));
	compare("fork, in the parent", &want, &got);
	if (child < 0)
		return;
	while (waitpid(child, &status, 0) < 0 && errno == EINTR)
		;
	__sync_fetch_and_add(&forks, 1);
	if (status) {
		__sync_fetch_and_add(&wrong, 1);
		puts("VFP_FAIL registers changed after fork, in the child");
	}
}

static void *worker(void *argument)
{
	int me = (int *)argument - gate;
	uint32_t seed = 77777u * (me + 1) + time(NULL);

	while (!stop) {
		struct timespec pause = { 0, next(&seed) % 200000 };
		uint32_t cpus = 1u << (next(&seed) & 3);
		int other = next(&seed) % THREADS;
		long none[7] = { SYS_getppid };
		long yield[7] = { SYS_sched_yield };
		long sleep[7] = { SYS_nanosleep, (long)&pause };
		long move[7] = { SYS_sched_setaffinity, 0, sizeof(cpus), (long)&cpus };
		long wait[7] = { SYS_futex, (long)&gate[me], FUTEX_WAIT_PRIVATE, gate[me], (long)&pause };
		long wake[7] = { SYS_futex, (long)&gate[other], FUTEX_WAKE_PRIVATE, THREADS };
		const struct { const char *name; const long *call; } step[] = {
			{ "yielding", yield }, { "sleeping", sleep }, { "moving to another CPU", move },
			{ "moving to another CPU", move }, { "waiting for a thread", wait },
			{ "waking a thread", wake }, { "a short system call", none },
		};
		unsigned int i = next(&seed) % 7;
		struct regs want, got;

		if (next(&seed) % 600 == 0)
			try_fork(&seed);
		if (step[i].call == wake)
			__sync_fetch_and_add(&gate[other], 1);
		if (step[i].call == move)
			__sync_fetch_and_add(&moves, 1);
		pattern(&want, &seed);
		hold(&want, &got, next(&seed) & 1 ? next(&seed) % 5000 : 0, step[i].call);
		compare(step[i].name, &want, &got);
		__sync_fetch_and_add(&rounds, 1);
	}
	return NULL;
}

static void *interrupt(void *argument)
{
	uint32_t seed = 4711;

	while (!stop) {
		struct timespec pause = { 0, 100000 + next(&seed) % 400000 };

		pthread_kill(threads[next(&seed) % THREADS], SIGUSR1);
		nanosleep(&pause, NULL);
	}
	return argument;
}

static void debug_child(uint32_t *seed)
{
	struct regs before, after, mine, got;
	int status = 0;
	pid_t child;

	pattern(&before, seed);
	pattern(&after, seed);
	pattern(&mine, seed);
	child = fork();
	if (!child) {
		long halt[7] = { SYS_kill, getpid(), SIGSTOP };

		ptrace(PTRACE_TRACEME, 0, 0, 0);
		hold(&before, &got, 100, halt);
		_exit(differ(&after, &got));
	}
	waitpid(child, &status, 0);
	memset(&got, 0, sizeof(got));
	ptrace(GETVFPREGS, child, 0, &got);
	compare("a debugger's read", &before, &got);
	long set[7] = { SYS_ptrace, SETVFPREGS, child, 0, (long)&after };
	hold(&mine, &got, 0, set);
	compare("a debugger's write, in the debugger", &mine, &got);
	ptrace(PTRACE_CONT, child, 0, 0);
	waitpid(child, &status, 0);
	if (status) {
		__sync_fetch_and_add(&wrong, 1);
		puts("VFP_FAIL a debugger's write did not arrive");
	}
	debugger++;
}

/* VADD.I32 on q8 with an odd register number, which the architecture does not allow. */
void invalid_neon(void);
extern const char invalid_place[];
asm("	.text\n	.arm\n	.align 2\n	.type invalid_neon, %function\ninvalid_neon:\n"
    "invalid_place:\n	.inst 0xf26018e2\n	bx lr\n");

/* Returning restarts a valid instruction, so every wrong SIGILL is counted. */
static void illegal(int number, siginfo_t *info, void *context)
{
	ucontext_t *uc = context;

	(void)number;
	(void)info;
	if (uc->uc_mcontext.arm_pc == (unsigned long)invalid_place) {
		uc->uc_mcontext.arm_pc += 4;
		refused++;
	} else {
		__sync_fetch_and_add(&killed, 1);
	}
}

static void try_invalid(void)
{
	for (int i = 0; i < INVALID; i++) {
		if (i & 1)
			usleep(1000);
		asm volatile(".fpu neon\n	vadd.i32 q8, q8, q9" : : : "d16", "d17");
		if (i & 2)
			usleep(1000);
		invalid_neon();
	}
	if (refused != INVALID) {
		wrong++;
		printf("VFP_FAIL %d invalid instructions, %lu SIGILL\n", INVALID, refused);
	}
}

static void *neon_only(void *argument)
{
	while (!stop)
		asm volatile(".fpu neon\n	vadd.i32 q8, q8, q9" : : : "d16", "d17");
	return argument;
}

static void spin(uint32_t rounds)
{
	while (rounds--)
		asm volatile("");
}

static void push_around(uint32_t *seed)
{
	time_t end = time(NULL) + PUSHED_SECONDS;
	pthread_t pushed;
	cpu_set_t cpu[3];

	for (int i = 0; i < 3; i++) {
		CPU_ZERO(&cpu[i]);
		CPU_SET(i, &cpu[i]);
	}
	stop = 0;
	if (pthread_create(&pushed, NULL, neon_only, NULL)) {
		wrong++;
		return;
	}
	pthread_setaffinity_np(pthread_self(), sizeof(cpu[0]), &cpu[0]);
	while (time(NULL) < end) {
		pthread_setaffinity_np(pushed, sizeof(cpu[1]), &cpu[1]);
		spin(2000 + next(seed) % 8192);
		pthread_setaffinity_np(pushed, sizeof(cpu[2]), &cpu[2]);
		spin(next(seed) & ((1u << (6 + next(seed) % 8)) - 1));
		pushes++;
	}
	stop = 1;
	pthread_join(pushed, NULL);
	if (killed) {
		wrong += killed;
		printf("VFP_FAIL %lu of %lu pushes to another CPU ended in SIGILL\n", killed, pushes);
	}
}

int main(void)
{
	struct sigaction invalid = { .sa_sigaction = illegal, .sa_flags = SA_SIGINFO };
	struct sigaction action = { .sa_handler = handler, .sa_flags = SA_RESTART };
	time_t end = time(NULL) + SECONDS;
	uint32_t seed = 99;
	pthread_t sender;

	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	if (!freopen("/dev/console", "w", stdout))
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGILL, &invalid, NULL);
	for (int i = 0; i < THREADS; i++)
		if (pthread_create(&threads[i], NULL, worker, &gate[i]))
			return 1;
	if (pthread_create(&sender, NULL, interrupt, NULL))
		return 1;
	while (time(NULL) < end) {
		debug_child(&seed);
		usleep(3000);
	}
	stop = 1;
	pthread_join(sender, NULL);
	for (int i = 0; i < THREADS; i++)
		pthread_join(threads[i], NULL);
	try_invalid();
	push_around(&seed);
	printf("VFP_%s %s rounds=%lu moves=%lu signals=%lu forks=%lu debugger=%lu pushes=%lu wrong=%d\n",
	       wrong ? "FAIL" : "PASS", GUEST_TAG, rounds, moves, signals, forks, debugger, pushes, wrong);
	sync();
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
