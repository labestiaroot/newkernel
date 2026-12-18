/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-wdog.c - WDOG1 keeper for the SP-16 boot contract 0.2 (section 6.4 step 1)
 *
 * kexec_ram armed WDOG1 for 60 s before the jump, and with
 * CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED the kernel only feeds it until userspace
 * opens /dev/watchdog. This keeper opens it once and feeds it, so a userspace
 * that stops running (stuck PID 1, this keeper killed) resets the unit back to
 * stock.
 *
 * It NEVER writes the magic close character 'V': i.MX2 WDOG cannot be stopped,
 * so a magic close would only hand the feeding back to the kernel and the
 * restart fallback below would never fire.
 *
 * Signals:
 *   SIGUSR1  restart now: timeout 1 s, one last ping, stop feeding. This is
 *            the app start's PRIMARY restart (a WDOG1 time-out reset, the one
 *            reset proven on the unit): it needs no kernel restart path, no
 *            device_shutdown() and no restart handler. The ack file is written
 *            only after the 1 s value is loaded; messages come after the ioctls
 *            so a console that blocks cannot delay them. Afterwards the timeout
 *            is kept at 1 s even if the kernel's shutdown hook raises it to 128 s.
 *   SIGUSR2  deadline: the same, SP16_WDOG_DEADLINE_S from now (CLOCK_MONOTONIC)
 *            unless SIGUSR1 comes first. Sent when the app is gone and before
 *            sync / read-only, so a sync or remount that hangs still resets.
 *   SIGTERM, SIGINT, SIGHUP, SIGQUIT  ignored (a stray kill must not stop it).
 *
 * Usage: sp16-wdog [--dev PATH] [--interval S] [--pidfile PATH] [--ackfile PATH]
 *                  [--foreground]
 *        sp16-wdog --flush BLOCKDEV
 *   --flush: one shot, no watchdog: fsync() on BLOCKDEV opened read-only, which
 *   makes the kernel send a cache flush (eMMC FLUSH_CACHE) before a restart
 *   that skips device_shutdown(). Exit 0 when the flush succeeded.
 */

#define _XOPEN_SOURCE 700

#include <errno.h>
#include <fcntl.h>
#include <linux/watchdog.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define SP16_WDOG_DEADLINE_S 60

static volatile sig_atomic_t g_restart_now;
static volatile sig_atomic_t g_restart_armed;

static void on_signal(int sig)
{
	if (sig == SIGUSR1) {
		g_restart_now = 1;
	} else if (sig == SIGUSR2) {
		g_restart_armed = 1;
	}
}

static long mono_s(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return (long)time(NULL);
	}
	return (long)ts.tv_sec;
}

static void sleep_s(unsigned int s)
{
	struct timespec ts;

	ts.tv_sec = (time_t)s;
	ts.tv_nsec = 0;
	(void)nanosleep(&ts, NULL); /* a signal ends it early: checked by the caller */
}

static void feed(int fd)
{
	int dummy = 0;

	if (ioctl(fd, WDIOC_KEEPALIVE, &dummy) != 0) {
		/* not a watchdog device (tests) or an old driver: a plain write pings */
		(void)!write(fd, "\0", 1U);
	}
}

static int open_watchdog(const char *dev)
{
	int tries;

	for (tries = 0; tries < 50; tries++) {
		int fd = open(dev, O_WRONLY | O_CLOEXEC);
		if (fd >= 0) {
			return fd;
		}
		if (errno != ENOENT && errno != EBUSY && errno != ENODEV) {
			fprintf(stderr, "sp16-wdog: open %s: %s\n", dev, strerror(errno));
			return -1;
		}
		{
			struct timespec ts = { 0, 100000000L };
			(void)nanosleep(&ts, NULL);
		}
	}
	fprintf(stderr, "sp16-wdog: %s did not appear\n", dev);
	return -1;
}

static void write_pidfile(const char *path)
{
	char buf[32];
	char tmp[256];
	int fd;
	int n;

	if (path == NULL || path[0] == '\0') {
		return;
	}
	if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
		return;
	}
	n = snprintf(buf, sizeof(buf), "%ld\n", (long)getpid());
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		return;
	}
	if (n > 0 && write(fd, buf, (size_t)n) == (ssize_t)n) {
		close(fd);
		(void)rename(tmp, path);
		return;
	}
	close(fd);
	(void)unlink(tmp);
}

/* write "timeout N" to PATH (tmp + rename): the init's proof that 1 s is loaded */
static void write_ack(const char *path, int rc, int cur)
{
	char buf[64];
	char tmp[256];
	int fd;
	int n;

	if (path == NULL || path[0] == '\0') {
		return;
	}
	if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
		return;
	}
	if (rc == 0) {
		n = snprintf(buf, sizeof(buf), "timeout %d\n", cur);
	} else {
		n = snprintf(buf, sizeof(buf), "error %d\n", rc);
	}
	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		return;
	}
	if (n > 0 && write(fd, buf, (size_t)n) == (ssize_t)n) {
		close(fd);
		(void)rename(tmp, path);
		return;
	}
	close(fd);
	(void)unlink(tmp);
}

static void restart_by_watchdog(int fd, const char *ackfile)
{
	int t = 1;
	int rc = 0;
	int cur = 0;

	/* the ioctls first, any output after: stderr is the console, and a
	 * console write must never stand between us and the 1 s load */
	if (ioctl(fd, WDIOC_SETTIMEOUT, &t) != 0) {
		rc = errno;
	}
	feed(fd); /* load the 1 s value into the running counter (SETTIMEOUT pings too) */
	if (ioctl(fd, WDIOC_GETTIMEOUT, &cur) != 0) {
		cur = t;
	}
	write_ack(ackfile, rc, cur);
	if (rc != 0) {
		fprintf(stderr, "sp16-wdog: WDIOC_SETTIMEOUT: %s\n", strerror(rc));
	}
	fprintf(stderr, "SP16_WDOG_RESTART: timeout %d s, feeding stopped\n", cur);
	for (;;) {
		struct timespec ts = { 0, 200000000L };

		/* keep the fd open: closing must not be a clean stop. The kernel's
		 * imx2_wdt shutdown hook (run by a reboot -f fallback that hangs in
		 * another driver's shutdown) sets 128 s and pings: put 1 s back. */
		(void)nanosleep(&ts, NULL);
		if (ioctl(fd, WDIOC_GETTIMEOUT, &cur) == 0 && cur != 1) {
			t = 1;
			(void)ioctl(fd, WDIOC_SETTIMEOUT, &t);
			fprintf(stderr, "SP16_WDOG_RESTART: timeout was %d s, 1 s again\n", cur);
		}
	}
}

static int flush_blockdev(const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	int rc;

	if (fd < 0) {
		fprintf(stderr, "sp16-wdog: --flush %s: %s\n", path, strerror(errno));
		return 1;
	}
	rc = fsync(fd);
	if (rc != 0) {
		fprintf(stderr, "sp16-wdog: --flush %s: fsync: %s\n", path, strerror(errno));
	}
	close(fd);
	return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
	const char *dev = "/dev/watchdog";
	const char *pidfile = "/run/sp16-wdog.pid";
	const char *ackfile = "/run/sp16-wdog.ack";
	unsigned int interval = 5U;
	int foreground = 0;
	int timeout = 0;
	int fd;
	int i;
	struct sigaction sa;
	long armed_at = -1;

	if (argc == 3 && strcmp(argv[1], "--flush") == 0) {
		return flush_blockdev(argv[2]);
	}
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) {
			dev = argv[++i];
		} else if (strcmp(argv[i], "--pidfile") == 0 && i + 1 < argc) {
			pidfile = argv[++i];
		} else if (strcmp(argv[i], "--ackfile") == 0 && i + 1 < argc) {
			ackfile = argv[++i];
		} else if (strcmp(argv[i], "--interval") == 0 && i + 1 < argc) {
			long v = strtol(argv[++i], NULL, 10);
			if (v < 1 || v > 30) {
				fprintf(stderr, "sp16-wdog: --interval 1..30\n");
				return 2;
			}
			interval = (unsigned int)v;
		} else if (strcmp(argv[i], "--foreground") == 0) {
			foreground = 1;
		} else {
			fprintf(stderr,
				"Usage: %s [--dev PATH] [--interval S] [--pidfile PATH] [--ackfile PATH] [--foreground]\n"
				"       %s --flush BLOCKDEV\n",
				argv[0], argv[0]);
			return 2;
		}
	}

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigemptyset(&sa.sa_mask);
	(void)sigaction(SIGUSR1, &sa, NULL);
	(void)sigaction(SIGUSR2, &sa, NULL);
	sa.sa_handler = SIG_IGN;
	(void)sigaction(SIGTERM, &sa, NULL);
	(void)sigaction(SIGINT, &sa, NULL);
	(void)sigaction(SIGHUP, &sa, NULL);
	(void)sigaction(SIGQUIT, &sa, NULL);
	(void)sigaction(SIGPIPE, &sa, NULL);

	fd = open_watchdog(dev);
	if (fd < 0) {
		printf("SP16_WDOG_ERR: cannot open %s\n", dev);
		fflush(stdout);
		return 1;
	}
	feed(fd);
	if (ioctl(fd, WDIOC_GETTIMEOUT, &timeout) != 0) {
		timeout = 0;
	}

	if (!foreground) {
		pid_t pid = fork();
		if (pid < 0) {
			fprintf(stderr, "sp16-wdog: fork: %s\n", strerror(errno));
			/* keep going in the foreground: feeding matters more */
		} else if (pid > 0) {
			_exit(0);
		} else {
			(void)setsid();
		}
	}
	write_pidfile(pidfile);
	printf("SP16_WDOG_KEEPER: pid %ld dev %s timeout %d s interval %u s\n",
	       (long)getpid(), dev, timeout, interval);
	fflush(stdout);

	for (;;) {
		if (g_restart_now) {
			restart_by_watchdog(fd, ackfile);
		}
		if (g_restart_armed && armed_at < 0) {
			armed_at = mono_s();
			fprintf(stderr, "SP16_WDOG_DEADLINE: restart in %d s unless told sooner\n",
				SP16_WDOG_DEADLINE_S);
		}
		if (armed_at >= 0) {
			if (mono_s() - armed_at >= SP16_WDOG_DEADLINE_S) {
				restart_by_watchdog(fd, ackfile);
			}
			feed(fd);
			sleep_s(1U);
			continue;
		}
		feed(fd);
		sleep_s(interval);
	}
	return 0;
}
