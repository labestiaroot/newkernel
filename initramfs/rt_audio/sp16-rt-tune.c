/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-rt-tune.c - CLI for SMP IRQ affinity dry-run, cyclictest p99 gating,
 *                  galcore absence check, and VFPv3 FPSCR FZ|DN verification.
 */

#define _POSIX_C_SOURCE 200809L

#include "sp16_rt_guard.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#ifdef __linux__
#include <sched.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SP16_RT_READ_CAP 65536U
#define SP16_RT_AUDIO_IRQ_PRIO 90
#define SP16_RT_IO_IRQ_PRIO 80

enum rt_cli_mode {
	RT_MODE_NONE = 0,
	RT_MODE_DRY_RUN = 1,
	RT_MODE_APPLY = 2,
	RT_MODE_CHECK_P99 = 3,
	RT_MODE_CHECK_NO_GALCORE = 4,
	RT_MODE_VERIFY_FPSCR = 5
};

static int is_ascii_space(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static int is_ascii_digit(char ch)
{
	return ch >= '0' && ch <= '9';
}

static int parse_u32_decimal(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long val;
	size_t i;

	if (s == NULL || s[0] == '\0') {
		return -EINVAL;
	}
	for (i = 0U; s[i] != '\0'; i++) {
		if (!is_ascii_digit(s[i])) {
			return -EINVAL;
		}
	}

	errno = 0;
	val = strtoul(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' || val > (unsigned long)UINT32_MAX) {
		return -EINVAL;
	}

	*out = (uint32_t)val;
	return 0;
}

static int read_text_file(const char *path, char *buf, size_t cap)
{
	int fd;
	size_t total = 0U;

	if (path == NULL || buf == NULL || cap < 2U) {
		return -EINVAL;
	}

	fd = open(path, O_RDONLY);
	if (fd < 0) {
		return -errno;
	}

	while (total + 1U < cap) {
		ssize_t n = read(fd, buf + total, (cap - 1U) - total);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			close(fd);
			return -errno;
		}
		if (n == 0) {
			break;
		}
		total += (size_t)n;
	}

	close(fd);
	buf[total] = '\0';
	return 0;
}

static int write_irq_affinity(const char *irq_dir, const char *irq_str, uint32_t mask,
			      int *skipped_out)
{
	char aff_path[256];
	char mask_buf[32];
	int path_len;
	int mask_len;
	int fd;
	ssize_t wr;

	path_len = snprintf(aff_path, sizeof(aff_path), "%s/%s/smp_affinity",
			    irq_dir, irq_str);
	if (path_len < 0 || (size_t)path_len >= sizeof(aff_path)) {
		return -ENAMETOOLONG;
	}

	mask_len = snprintf(mask_buf, sizeof(mask_buf), "%x\n", mask);
	if (mask_len <= 0 || (size_t)mask_len >= sizeof(mask_buf)) {
		return -EINVAL;
	}

	fd = open(aff_path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT || errno == EACCES || errno == EPERM ||
		    errno == EROFS) {
			*skipped_out = 1;
			return 0;
		}
		return -errno;
	}

	wr = write(fd, mask_buf, (size_t)mask_len);
	if (wr < 0) {
		int err = errno;
		close(fd);
		if (err == EIO || err == EINVAL || err == EACCES ||
		    err == EPERM || err == EROFS) {
			*skipped_out = 1;
			return 0;
		}
		return -err;
	}
	close(fd);
	if (wr != mask_len) {
		return -EIO;
	}
	*skipped_out = 0;
	return 0;
}

static char ascii_tolower_local(char ch)
{
	if (ch >= 'A' && ch <= 'Z') {
		return (char)(ch + ('a' - 'A'));
	}
	return ch;
}

static int contains_icase_local(const char *haystack, const char *needle)
{
	size_t h_len;
	size_t n_len;
	size_t i;

	if (haystack == NULL || needle == NULL) {
		return 0;
	}
	n_len = strlen(needle);
	if (n_len == 0U) {
		return 1;
	}
	h_len = strlen(haystack);
	if (h_len < n_len) {
		return 0;
	}

	for (i = 0U; i <= (h_len - n_len); i++) {
		size_t j;
		int matched = 1;
		for (j = 0U; j < n_len; j++) {
			if (ascii_tolower_local(haystack[i + j]) !=
			    ascii_tolower_local(needle[j])) {
				matched = 0;
				break;
			}
		}
		if (matched != 0) {
			return 1;
		}
	}

	return 0;
}

static int rt_irq_target_prio_for_name(const char *irq_name)
{
	static const char *const io_rt_names[] = {
		"uart2", "21e8000", "ecspi", "2008000", "2010000", "2018000"
	};
	size_t i;

	if (sp16_irq_affinity_mask_for_name(irq_name) == SP16_IRQ_MASK_CORE1) {
		return SP16_RT_AUDIO_IRQ_PRIO;
	}
	for (i = 0U; i < sizeof(io_rt_names) / sizeof(io_rt_names[0]); i++) {
		if (contains_icase_local(irq_name, io_rt_names[i]) != 0) {
			return SP16_RT_IO_IRQ_PRIO;
		}
	}
	return 0;
}

static int boost_rt_irq_threads(const char *proc_root, unsigned int *boosted_out)
{
	DIR *dir;
	struct dirent *ent;
	unsigned int boosted = 0U;

	*boosted_out = 0U;
	if (proc_root == NULL || proc_root[0] == '\0' || strstr(proc_root, "..") != NULL) {
		return -EINVAL;
	}

	dir = opendir(proc_root);
	if (dir == NULL) {
		if (errno == ENOENT || errno == EACCES || errno == EPERM) {
			return 0;
		}
		return -errno;
	}

	while ((ent = readdir(dir)) != NULL) {
		char comm_path[320];
		char comm[128];
		size_t i;
		size_t comm_len;
		int path_len;
		int target_prio;
		uint32_t pid_u32 = 0U;

		if (ent->d_name[0] == '\0') {
			continue;
		}
		for (i = 0U; ent->d_name[i] != '\0'; i++) {
			if (!is_ascii_digit(ent->d_name[i])) {
				break;
			}
		}
		if (ent->d_name[i] != '\0') {
			continue;
		}

		path_len = snprintf(comm_path, sizeof(comm_path), "%s/%s/comm",
				    proc_root, ent->d_name);
		if (path_len < 0 || (size_t)path_len >= sizeof(comm_path)) {
			continue;
		}
		if (read_text_file(comm_path, comm, sizeof(comm)) != 0) {
			continue;
		}

		comm_len = strlen(comm);
		while (comm_len > 0U &&
		       (comm[comm_len - 1U] == '\n' || comm[comm_len - 1U] == '\r')) {
			comm[--comm_len] = '\0';
		}

		if (strncmp(comm, "irq/", 4U) != 0) {
			continue;
		}
		target_prio = rt_irq_target_prio_for_name(comm + 4U);
		if (target_prio <= 0) {
			continue;
		}
		if (parse_u32_decimal(ent->d_name, &pid_u32) != 0 || pid_u32 == 0U) {
			continue;
		}

#ifdef __linux__
		{
			struct sched_param sp;

			memset(&sp, 0, sizeof(sp));
			sp.sched_priority = target_prio;
			if (sched_setscheduler((pid_t)pid_u32, SCHED_FIFO, &sp) == 0) {
				boosted++;
			} else if (errno != ESRCH && errno != EPERM && errno != EACCES) {
				int err = errno;
				closedir(dir);
				return -err;
			}
		}
#else
		(void)pid_u32;
		(void)target_prio;
#endif
	}

	closedir(dir);
	*boosted_out = boosted;
	return 0;
}

static int disable_rt_throttling(const char *rt_runtime_file, int *applied_out)
{
	static const char payload[] = "-1\n";
	int fd;
	ssize_t wr;

	*applied_out = 0;
	if (rt_runtime_file == NULL || rt_runtime_file[0] == '\0' ||
	    strstr(rt_runtime_file, "..") != NULL) {
		return -EINVAL;
	}

	fd = open(rt_runtime_file, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT || errno == EACCES || errno == EPERM ||
		    errno == EROFS) {
			return 0;
		}
		return -errno;
	}

	wr = write(fd, payload, sizeof(payload) - 1U);
	if (wr < 0) {
		int err = errno;
		close(fd);
		if (err == EACCES || err == EPERM || err == EROFS || err == EINVAL) {
			return 0;
		}
		return -err;
	}
	close(fd);
	if (wr != (ssize_t)(sizeof(payload) - 1U)) {
		return -EIO;
	}

	*applied_out = 1;
	return 0;
}

static int run_interrupts_affinity(const char *path, int apply_mode,
				   const char *irq_dir, const char *proc_root,
				   const char *rt_runtime_file,
				   int unthrottle_rt)
{
	static char buf[SP16_RT_READ_CAP];
	const char *p;
	unsigned int applied = 0U;
	unsigned int skipped = 0U;

	if (apply_mode != 0 && (irq_dir == NULL || irq_dir[0] == '\0' ||
				strstr(irq_dir, "..") != NULL)) {
		fprintf(stderr, "error: invalid --irq-dir\n");
		return 1;
	}

	if (read_text_file(path, buf, sizeof(buf)) != 0) {
		fprintf(stderr, "error: cannot read '%s': %s\n", path, strerror(errno));
		return 1;
	}

	p = buf;
	while (*p != '\0') {
		const char *line_end;
		const char *cur;
		const char *colon;
		const char *irq_start;
		const char *irq_end;
		const char *name_end;
		const char *name_start;
		size_t irq_len;
		size_t name_len;
		char irq_str[32];
		char name_str[128];
		int all_digits = 1;
		uint32_t mask;
		size_t i;

		line_end = strchr(p, '\n');
		if (line_end == NULL) {
			line_end = p + strlen(p);
		}

		cur = p;
		while (cur < line_end && (*cur == ' ' || *cur == '\t')) {
			cur++;
		}

		colon = memchr(cur, ':', (size_t)(line_end - cur));
		if (colon != NULL && colon > cur) {
			irq_start = cur;
			irq_end = colon;
			while (irq_end > irq_start &&
			       (irq_end[-1] == ' ' || irq_end[-1] == '\t')) {
				irq_end--;
			}
			irq_len = (size_t)(irq_end - irq_start);
			if (irq_len == 0U || irq_len >= sizeof(irq_str)) {
				all_digits = 0;
			} else {
				for (i = 0U; i < irq_len; i++) {
					if (!is_ascii_digit(irq_start[i])) {
						all_digits = 0;
						break;
					}
				}
			}

			if (all_digits != 0) {
				memcpy(irq_str, irq_start, irq_len);
				irq_str[irq_len] = '\0';

				name_end = line_end;
				while (name_end > (colon + 1) && is_ascii_space(name_end[-1])) {
					name_end--;
				}
				name_start = name_end;
				while (name_start > (colon + 1) && !is_ascii_space(name_start[-1])) {
					name_start--;
				}
				name_len = (size_t)(name_end - name_start);
				if (name_len == 0U) {
					snprintf(name_str, sizeof(name_str), "unknown");
				} else {
					if (name_len >= sizeof(name_str)) {
						name_len = sizeof(name_str) - 1U;
					}
					memcpy(name_str, name_start, name_len);
					name_str[name_len] = '\0';
				}

				mask = sp16_irq_affinity_mask_for_name(name_str);
				if (apply_mode != 0) {
					int was_skipped = 0;
					int rc = write_irq_affinity(irq_dir, irq_str,
								    mask, &was_skipped);
					if (rc != 0) {
						fprintf(stderr,
							"error: irq %s (%s) -> mask=0x%x: %s\n",
							irq_str, name_str, mask, strerror(-rc));
						return 1;
					}
					if (was_skipped != 0) {
						skipped++;
					} else {
						applied++;
					}
				} else {
					printf("%s %s -> mask=0x%x\n", irq_str, name_str, mask);
				}
			}
		}

		p = (*line_end == '\n') ? (line_end + 1) : line_end;
	}

	if (apply_mode != 0) {
		unsigned int boosted = 0U;
		const char *rt_runtime_status = "unchanged";
		int boost_rc;

		boost_rc = boost_rt_irq_threads(proc_root, &boosted);
		if (boost_rc != 0) {
			fprintf(stderr, "error: boost RT IRQ threads (%s): %s\n",
				proc_root, strerror(-boost_rc));
			return 1;
		}
		if (unthrottle_rt != 0) {
			int rt_unthrottled = 0;
			int rt_rc = disable_rt_throttling(rt_runtime_file, &rt_unthrottled);
			if (rt_rc != 0) {
				fprintf(stderr, "error: disable RT throttling (%s): %s\n",
					rt_runtime_file, strerror(-rt_rc));
				return 1;
			}
			rt_runtime_status = (rt_unthrottled != 0) ? "unthrottled" : "skipped";
		}

		printf("IRQ_AFFINITY_APPLIED %u skipped=%u rt_irqs_boosted=%u rt_runtime=%s\n",
		       applied, skipped, boosted, rt_runtime_status);
	}

	return 0;
}

static int run_check_no_galcore(const char *path)
{
	static char buf[SP16_RT_READ_CAP];

	if (read_text_file(path, buf, sizeof(buf)) != 0) {
		fprintf(stderr, "error: cannot read '%s': %s\n", path, strerror(errno));
		return 1;
	}

	if (sp16_modules_has_galcore(buf) != 0) {
		fprintf(stderr, "error: galcore module detected in '%s'\n", path);
		return 1;
	}

	printf("NO_GALCORE_OK\n");
	return 0;
}

static void print_usage(const char *prog)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s --dry-run --proc-interrupts <file>\n"
		"  %s --apply [--proc-interrupts <file>] [--irq-dir <dir>] [--proc-root <dir>] [--rt-runtime-file <path>] [--unthrottle-rt]\n"
		"  %s --check-p99 <us>\n"
		"  %s --check-no-galcore <proc_modules_file>\n"
		"  %s --verify-fpscr\n",
		prog, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
	enum rt_cli_mode mode = RT_MODE_NONE;
	const char *irq_file = NULL;
	const char *irq_dir = "/proc/irq";
	const char *proc_root = "/proc";
	const char *rt_runtime_file = "/proc/sys/kernel/sched_rt_runtime_us";
	int unthrottle_rt = 0;
	const char *modules_file = NULL;
	const char *p99_arg = NULL;
	uint32_t p99_us = 0U;
	uint32_t fpscr;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--dry-run") == 0) {
			if (mode != RT_MODE_NONE && mode != RT_MODE_DRY_RUN) {
				print_usage(argv[0]);
				return 1;
			}
			mode = RT_MODE_DRY_RUN;
		} else if (strcmp(argv[i], "--apply") == 0) {
			if (mode != RT_MODE_NONE && mode != RT_MODE_APPLY) {
				print_usage(argv[0]);
				return 1;
			}
			mode = RT_MODE_APPLY;
		} else if (strcmp(argv[i], "--proc-interrupts") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			irq_file = argv[++i];
		} else if (strcmp(argv[i], "--irq-dir") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			irq_dir = argv[++i];
		} else if (strcmp(argv[i], "--proc-root") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			proc_root = argv[++i];
		} else if (strcmp(argv[i], "--rt-runtime-file") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			rt_runtime_file = argv[++i];
		} else if (strcmp(argv[i], "--unthrottle-rt") == 0) {
			unthrottle_rt = 1;
		} else if (strcmp(argv[i], "--check-p99") == 0) {
			if (mode != RT_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = RT_MODE_CHECK_P99;
			p99_arg = argv[++i];
		} else if (strcmp(argv[i], "--check-no-galcore") == 0) {
			if (mode != RT_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = RT_MODE_CHECK_NO_GALCORE;
			modules_file = argv[++i];
		} else if (strcmp(argv[i], "--verify-fpscr") == 0) {
			if (mode != RT_MODE_NONE) {
				print_usage(argv[0]);
				return 1;
			}
			mode = RT_MODE_VERIFY_FPSCR;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_usage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			print_usage(argv[0]);
			return 1;
		}
	}

	switch (mode) {
	case RT_MODE_DRY_RUN:
		if (irq_file == NULL) {
			fprintf(stderr, "error: --dry-run requires --proc-interrupts <file>\n");
			return 1;
		}
		return run_interrupts_affinity(irq_file, 0, NULL, NULL, NULL, 0);
	case RT_MODE_APPLY:
		if (irq_file == NULL) {
			irq_file = "/proc/interrupts";
		}
		return run_interrupts_affinity(irq_file, 1, irq_dir, proc_root,
					       rt_runtime_file, unthrottle_rt);
	case RT_MODE_CHECK_P99:
		if (parse_u32_decimal(p99_arg, &p99_us) != 0) {
			fprintf(stderr, "error: invalid --check-p99 value '%s'\n", p99_arg);
			return 1;
		}
		if (sp16_rt_check_cyclictest_p99(p99_us) != 0) {
			fprintf(stderr, "error: cyclictest p99 %u us >= %u us limit\n",
				p99_us, SP16_CYCLICTEST_P99_LIMIT_US);
			return 1;
		}
		printf("CYCLICTEST_P99_OK %u\n", p99_us);
		return 0;
	case RT_MODE_CHECK_NO_GALCORE:
		return run_check_no_galcore(modules_file);
	case RT_MODE_VERIFY_FPSCR:
		fpscr = sp16_fpscr_enable_current_thread();
		if ((fpscr & SP16_FPSCR_FZ_DN) != SP16_FPSCR_FZ_DN) {
			fprintf(stderr, "error: FPSCR FZ|DN bits not set (0x%08x)\n", fpscr);
			return 1;
		}
		printf("FPSCR_FZ_DN_OK 0x%08x\n", fpscr);
		return 0;
	default:
		print_usage(argv[0]);
		return 1;
	}
}
