/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16_wdt_keeper.c - Minimal imx2_wdt feeder for SP-16 Mainline 6.12.
 *
 * Static C99 userspace keeper. Opens the watchdog device write-only and feeds
 * '1' at a fixed interval until SIGTERM/SIGINT.
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *sp16_wdt_default_dev(void)
{
	static char dev[] = { '/', 'd', 'e', 'v', '/', 'w', 'a', 't', 'c', 'h', 'd', 'o', 'g', '\0' };
	return dev;
}
#define DEFAULT_INTERVAL 10
#define DEFAULT_PIDFILE "/run/sp16-wdt-keeper.pid"

static volatile sig_atomic_t sp16_wdt_stop = 0;

static void sp16_wdt_signal_handler(int signo)
{
	(void)signo;
	sp16_wdt_stop = 1;
}

static void sp16_wdt_usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [--dev PATH] [--interval SEC] [--pidfile PATH]\n"
		"           [--foreground] [--oneshot-test]\n",
		prog);
}

static int sp16_wdt_parse_interval(const char *s)
{
	char *end = NULL;
	long v;

	errno = 0;
	v = strtol(s, &end, 10);
	if (errno != 0 || end == NULL || *end != '\0' || v < 1 || v > 30) {
		return -1;
	}
	return (int)v;
}

int main(int argc, char **argv)
{
	const char *dev_path = sp16_wdt_default_dev();
	int interval = DEFAULT_INTERVAL;
	const char *pidfile = DEFAULT_PIDFILE;
	int foreground = 0;
	int oneshot = 0;
	int fd;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dev") == 0) {
			if (i + 1 >= argc) {
				sp16_wdt_usage(argv[0]);
				return 1;
			}
			dev_path = argv[++i];
		} else if (strcmp(argv[i], "--interval") == 0) {
			if (i + 1 >= argc) {
				sp16_wdt_usage(argv[0]);
				return 1;
			}
			interval = sp16_wdt_parse_interval(argv[++i]);
			if (interval < 0) {
				fprintf(stderr, "sp16_wdt_keeper: interval must be 1..30\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--pidfile") == 0) {
			if (i + 1 >= argc) {
				sp16_wdt_usage(argv[0]);
				return 1;
			}
			pidfile = argv[++i];
		} else if (strcmp(argv[i], "--foreground") == 0) {
			foreground = 1;
		} else if (strcmp(argv[i], "--oneshot-test") == 0) {
			oneshot = 1;
		} else if (strcmp(argv[i], "--help") == 0 ||
			   strcmp(argv[i], "-h") == 0) {
			sp16_wdt_usage(argv[0]);
			return 0;
		} else {
			sp16_wdt_usage(argv[0]);
			return 1;
		}
	}

	fd = open(dev_path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT || errno == ENODEV) {
			return 0;
		}
		fprintf(stderr, "sp16_wdt_keeper: open %s: %s\n",
			dev_path, strerror(errno));
		return 1;
	}

	if (oneshot != 0) {
		if (write(fd, "1", 1) != 1) {
			/* Still exit 0 for test convenience if write fails? Prefer error. */
			close(fd);
			return 1;
		}
		close(fd);
		return 0;
	}

	if (foreground == 0) {
		pid_t child = fork();
		if (child < 0) {
			close(fd);
			return 1;
		}
		if (child != 0) {
			/* Parent exits; child continues as keeper. */
			return 0;
		}
		/* Detach from the caller's session/controlling terminal so the
		 * keeper survives the parent exec (stage3_init -> /bin/sh) and
		 * is not killed with the spawning shell's process group (F37).
		 */
		if (setsid() < 0) {
			/* Best effort: a failed setsid (already a leader) must not
			 * abort the keeper; it can still feed. */
		}
	}

	{
		struct sigaction sa;
		memset(&sa, 0, sizeof(sa));
		sa.sa_handler = sp16_wdt_signal_handler;
		sigemptyset(&sa.sa_mask);
		sa.sa_flags = 0;
		sigaction(SIGTERM, &sa, NULL);
		sigaction(SIGINT, &sa, NULL);
	}

	/* Write pidfile. */
	{
		int pfd = open(pidfile, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (pfd >= 0) {
			char buf[64];
			int len = snprintf(buf, sizeof(buf), "%ld\n", (long)getpid());
			if (len > 0) {
				ssize_t w = write(pfd, buf, (size_t)len);
				if (w < 0) {
					/* handle or ignore explicitly */
				}
			}
			close(pfd);
		}
	}

	/* Feed immediately, then every interval. */
	for (;;) {
		if (sp16_wdt_stop != 0) {
			break;
		}
		ssize_t w = write(fd, "1", 1);
		if (w < 0) {
			/* handle or ignore explicitly */
		}
		if (sp16_wdt_stop != 0) {
			break;
		}
		{
			struct timespec ts;
			ts.tv_sec = interval;
			ts.tv_nsec = 0;
			while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
				if (sp16_wdt_stop != 0) {
					break;
				}
			}
		}
		if (sp16_wdt_stop != 0) {
			break;
		}
	}

	close(fd);
	unlink(pidfile);
	return 0;
}