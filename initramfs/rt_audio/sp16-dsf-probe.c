/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-dsf-probe.c - Wave 8 Prophet-6 DAC7811 safe bring-up & Triple-SSI CLI
 *
 * Modes:
 *   --encode-code <N>
 *   --write-sim <path> --code <N> [--slew-ms <M>]
 *   --check-relay <0|1> [--allow-factory-test]
 *   --check-teardown <dev1,dev2,dev3,dev4,dev5>
 */

#define _POSIX_C_SOURCE 200809L

#include "sp16_rt_guard.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SP16_DSF_TEARDOWN_BUF_CAP 256U

enum dsf_cli_mode {
	DSF_MODE_NONE = 0,
	DSF_MODE_ENCODE_CODE = 1,
	DSF_MODE_WRITE_SIM = 2,
	DSF_MODE_CHECK_RELAY = 3,
	DSF_MODE_CHECK_TEARDOWN = 4
};

static int is_ascii_digit(char ch)
{
	return ch >= '0' && ch <= '9';
}

static int parse_u32_decimal(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long val;
	size_t i;

	if (s == NULL || s[0] == '\0' || out == NULL) {
		return -EINVAL;
	}
	for (i = 0U; s[i] != '\0'; i++) {
		if (!is_ascii_digit(s[i])) {
			return -EINVAL;
		}
	}

	errno = 0;
	val = strtoul(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' ||
	    val > (unsigned long)UINT32_MAX) {
		return -EINVAL;
	}

	*out = (uint32_t)val;
	return 0;
}

static int run_encode_code(const char *code_arg)
{
	uint32_t raw_code = 0U;
	uint16_t clamped;
	uint16_t word = 0U;

	if (parse_u32_decimal(code_arg, &raw_code) != 0) {
		fprintf(stderr, "error: invalid --encode-code value '%s'\n",
			code_arg != NULL ? code_arg : "");
		return 1;
	}

	clamped = sp16_dac7811_clamp_code(raw_code);
	if (sp16_dac7811_encode_clamped_word(raw_code, &word) != 0) {
		fprintf(stderr, "error: failed to encode DAC7811 word\n");
		return 1;
	}

	printf("code=%u word=0x%04x\n", (unsigned)clamped, (unsigned)word);
	return 0;
}

static int write_all_bytes(int fd, const uint8_t *buf, size_t len)
{
	size_t written = 0U;

	while (written < len) {
		ssize_t n = write(fd, buf + written, len - written);
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -errno;
		}
		if (n == 0) {
			return -EIO;
		}
		written += (size_t)n;
	}

	return 0;
}

static int run_write_sim(const char *path, const char *code_arg,
			 const char *slew_arg, int msb_first)
{
	uint32_t raw_code = 0U;
	uint32_t slew_ms = SP16_DAC7811_SLEW_MIN_MS;
	uint16_t clamped;
	uint16_t word = 0U;
	uint8_t payload[2];
	struct stat st;
	int fd;
	int open_flags;
	int rc;

	if (path == NULL || path[0] == '\0') {
		fprintf(stderr, "error: --write-sim requires a target path\n");
		return 1;
	}
	if (sp16_dsf_is_forbidden_device_path(path) != 0) {
		fprintf(stderr, "error: forbidden target path '%s'\n", path);
		return 1;
	}
	if (code_arg == NULL) {
		fprintf(stderr, "error: --write-sim requires --code <N>\n");
		return 1;
	}
	if (parse_u32_decimal(code_arg, &raw_code) != 0) {
		fprintf(stderr, "error: invalid --code value '%s'\n", code_arg);
		return 1;
	}
	if (slew_arg != NULL) {
		if (parse_u32_decimal(slew_arg, &slew_ms) != 0) {
			fprintf(stderr, "error: invalid --slew-ms value '%s'\n",
				slew_arg);
			return 1;
		}
	}
	if (sp16_dac7811_validate_slew_ms(slew_ms) != 0) {
		fprintf(stderr,
			"error: --slew-ms %u below minimum %u ms\n",
			(unsigned)slew_ms, (unsigned)SP16_DAC7811_SLEW_MIN_MS);
		return 1;
	}

	clamped = sp16_dac7811_clamp_code(raw_code);
	if (sp16_dac7811_encode_clamped_word(raw_code, &word) != 0) {
		fprintf(stderr, "error: failed to encode DAC7811 word\n");
		return 1;
	}

	/*
	 * Byte order by transport:
	 *   - little-endian (default): the stock 3.0.101 /dev/dac_spi4.0
	 *     chardev contract - the kernel driver takes a 2-byte LE payload
	 *     and builds the 16-bit MSB-first frame itself.
	 *   - --msb-first: raw SPI transports (spidev & friends) shift MSB
	 *     first, so the frame must go out hi-byte first. The DAC7811
	 *     16-bit frame is (control 0001 "Load and update") << 12 | code,
	 *     loaded MSB first (datasheet Table 2).
	 */
	if (msb_first) {
		payload[0] = (uint8_t)((word >> 8) & 0xFFU);
		payload[1] = (uint8_t)(word & 0xFFU);
	} else {
		payload[0] = (uint8_t)(word & 0xFFU);
		payload[1] = (uint8_t)((word >> 8) & 0xFFU);
	}

	open_flags = O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
	fd = open(path, open_flags, 0600);
	if (fd < 0) {
		fprintf(stderr, "error: cannot open '%s' safely: %s\n",
			path, strerror(errno));
		return 1;
	}

	if (fstat(fd, &st) != 0) {
		int saved = errno;
		close(fd);
		fprintf(stderr, "error: fstat failed on '%s': %s\n",
			path, strerror(saved));
		return 1;
	}
	if (!S_ISREG(st.st_mode) && !S_ISCHR(st.st_mode)) {
		close(fd);
		fprintf(stderr,
			"error: target '%s' must be a regular file or char device\n",
			path);
		return 1;
	}

	rc = write_all_bytes(fd, payload, sizeof(payload));
	if (rc != 0) {
		close(fd);
		fprintf(stderr, "error: write failed on '%s': %s\n",
			path, strerror(-rc));
		return 1;
	}

	if (S_ISREG(st.st_mode)) {
		if (fsync(fd) != 0) {
			int saved = errno;
			close(fd);
			fprintf(stderr, "error: fsync failed on '%s': %s\n",
				path, strerror(saved));
			return 1;
		}
	}

	if (close(fd) != 0) {
		fprintf(stderr, "error: close failed on '%s': %s\n",
			path, strerror(errno));
		return 1;
	}

	printf("WRITE_SIM_OK path=%s code=%u word=0x%04x slew_ms=%u\n",
	       path, (unsigned)clamped, (unsigned)word, (unsigned)slew_ms);
	return 0;
}

static int run_check_relay(const char *relay_arg, int allow_factory_test)
{
	uint32_t pin133_val = 0U;

	if (parse_u32_decimal(relay_arg, &pin133_val) != 0 || pin133_val > 1U) {
		fprintf(stderr, "error: invalid --check-relay value '%s' (expected 0 or 1)\n",
			relay_arg != NULL ? relay_arg : "");
		return 1;
	}

	if (sp16_dsf_validate_relay_gpio_state((int)pin133_val,
					       allow_factory_test) != 0) {
		fprintf(stderr,
			"error: ERR-11 violation: pin 133=%u requires --allow-factory-test\n",
			(unsigned)pin133_val);
		return 1;
	}

	printf("RELAY_OK pin133=%u factory_test=%d\n",
	       (unsigned)pin133_val, allow_factory_test != 0 ? 1 : 0);
	return 0;
}

static int run_check_teardown(const char *list_arg)
{
	char copy[SP16_DSF_TEARDOWN_BUF_CAP];
	const char *devs[SP16_SSI_TEARDOWN_COUNT];
	size_t arg_len;
	size_t count = 0U;
	char *p;

	if (list_arg == NULL || list_arg[0] == '\0') {
		fprintf(stderr, "error: --check-teardown requires a non-empty device list\n");
		return 1;
	}

	arg_len = strlen(list_arg);
	if (arg_len >= sizeof(copy)) {
		fprintf(stderr, "error: --check-teardown list exceeds %u bytes\n",
			(unsigned)(sizeof(copy) - 1U));
		return 1;
	}
	memcpy(copy, list_arg, arg_len + 1U);

	p = copy;
	for (;;) {
		char *comma = strchr(p, ',');
		if (comma != NULL) {
			*comma = '\0';
		}
		if (count >= SP16_SSI_TEARDOWN_COUNT) {
			fprintf(stderr,
				"error: RED-09 violation: expected exactly %u devices\n",
				(unsigned)SP16_SSI_TEARDOWN_COUNT);
			return 1;
		}
		devs[count++] = p;
		if (comma == NULL) {
			break;
		}
		p = comma + 1;
	}

	if (sp16_ssi_validate_teardown_order(devs, count) != 0) {
		fprintf(stderr,
			"error: RED-09 violation: invalid slave-first teardown order '%s'\n",
			list_arg);
		return 1;
	}

	printf("TEARDOWN_ORDER_OK\n");
	return 0;
}

static void print_usage(const char *prog)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s --encode-code <N>\n"
		"  %s --write-sim <path> --code <N> [--slew-ms <M>] [--msb-first]\n"
		"  %s --check-relay <0|1> [--allow-factory-test]\n"
		"  %s --check-teardown <dev1,dev2,dev3,dev4,dev5>\n",
		prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
	enum dsf_cli_mode mode = DSF_MODE_NONE;
	const char *encode_arg = NULL;
	const char *write_path = NULL;
	const char *code_arg = NULL;
	const char *slew_arg = NULL;
	const char *relay_arg = NULL;
	const char *teardown_arg = NULL;
	int allow_factory_test = 0;
	int msb_first = 0;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--encode-code") == 0) {
			if (mode != DSF_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = DSF_MODE_ENCODE_CODE;
			encode_arg = argv[++i];
		} else if (strcmp(argv[i], "--write-sim") == 0) {
			if (mode != DSF_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = DSF_MODE_WRITE_SIM;
			write_path = argv[++i];
		} else if (strcmp(argv[i], "--code") == 0) {
			if ((i + 1) >= argc || code_arg != NULL) {
				print_usage(argv[0]);
				return 1;
			}
			code_arg = argv[++i];
		} else if (strcmp(argv[i], "--slew-ms") == 0) {
			if ((i + 1) >= argc || slew_arg != NULL) {
				print_usage(argv[0]);
				return 1;
			}
			slew_arg = argv[++i];
		} else if (strcmp(argv[i], "--check-relay") == 0) {
			if (mode != DSF_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = DSF_MODE_CHECK_RELAY;
			relay_arg = argv[++i];
		} else if (strcmp(argv[i], "--allow-factory-test") == 0) {
			allow_factory_test = 1;
		} else if (strcmp(argv[i], "--check-teardown") == 0) {
			if (mode != DSF_MODE_NONE || (i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			mode = DSF_MODE_CHECK_TEARDOWN;
			teardown_arg = argv[++i];
		} else if (strcmp(argv[i], "--msb-first") == 0) {
			msb_first = 1;
		} else if (strcmp(argv[i], "--help") == 0 ||
			   strcmp(argv[i], "-h") == 0) {
			print_usage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			print_usage(argv[0]);
			return 1;
		}
	}

	if (mode != DSF_MODE_WRITE_SIM &&
	    (code_arg != NULL || slew_arg != NULL)) {
		fprintf(stderr,
			"error: --code/--slew-ms are only valid with --write-sim\n");
		return 1;
	}
	if (mode != DSF_MODE_CHECK_RELAY && allow_factory_test != 0) {
		fprintf(stderr,
			"error: --allow-factory-test is only valid with --check-relay\n");
		return 1;
	}
	if (mode != DSF_MODE_WRITE_SIM && msb_first != 0) {
		fprintf(stderr,
			"error: --msb-first is only valid with --write-sim\n");
		return 1;
	}

	switch (mode) {
	case DSF_MODE_ENCODE_CODE:
		return run_encode_code(encode_arg);
	case DSF_MODE_WRITE_SIM:
		return run_write_sim(write_path, code_arg, slew_arg, msb_first);
	case DSF_MODE_CHECK_RELAY:
		return run_check_relay(relay_arg, allow_factory_test);
	case DSF_MODE_CHECK_TEARDOWN:
		return run_check_teardown(teardown_arg);
	default:
		print_usage(argv[0]);
		return 1;
	}
}
