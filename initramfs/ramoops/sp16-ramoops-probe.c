/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16-ramoops-probe.c - CLI for reading, writing, and verifying SP-16
 *                        DDR3 upper-RAM ramoops probe records.
 */

#define _POSIX_C_SOURCE 200809L

#include "sp16_ramoops.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SP16_RAMOOPS_MAX_RECORD (SP16_RAMOOPS_HEADER_BYTES + SP16_RAMOOPS_MAX_PAYLOAD)

enum probe_mode {
	MODE_NONE = 0,
	MODE_WRITE = 1,
	MODE_READ = 2,
	MODE_VERIFY = 3
};

static const char *skip_slash_dot(const char *p)
{
	while (p[0] != '\0') {
		if (p[0] == '/') {
			p++;
			continue;
		}
		if (p[0] == '.' && (p[1] == '/' || p[1] == '\0')) {
			p++;
			continue;
		}
		break;
	}
	return p;
}

static int is_dev_mem_path(const char *path)
{
	const char *cursor;

	if (path == NULL || path[0] != '/') {
		return 0;
	}
	cursor = skip_slash_dot(path);
	if (strncmp(cursor, "dev", 3U) != 0 || cursor[3] != '/') {
		return 0;
	}
	cursor = skip_slash_dot(cursor + 4);
	return strcmp(cursor, "mem") == 0;
}

static int parse_u32(const char *s, int base, uint32_t max_val, uint32_t *out)
{
	char *end = NULL;
	unsigned long val;

	if (s == NULL || s[0] == '\0' || s[0] == '-') {
		return -EINVAL;
	}
	errno = 0;
	val = strtoul(s, &end, base);
	if (errno != 0 || end == s || *end != '\0') {
		return -EINVAL;
	}
	if (val > (unsigned long)max_val) {
		return -EINVAL;
	}
	*out = (uint32_t)val;
	return 0;
}

static int parse_u64_hex(const char *s, uint64_t *out)
{
	char *end = NULL;
	unsigned long long val;

	if (s == NULL || s[0] == '\0' || s[0] == '-') {
		return -EINVAL;
	}
	errno = 0;
	val = strtoull(s, &end, 16);
	if (errno != 0 || end == s || *end != '\0') {
		return -EINVAL;
	}
	*out = (uint64_t)val;
	return 0;
}

static int check_dev_mem_window(uint64_t offset, size_t len)
{
	const uint64_t base = (uint64_t)SP16_RAMOOPS_PHYS_BASE;
	const uint64_t end_limit = base + (uint64_t)SP16_RAMOOPS_SIZE;

	if (offset < base || offset >= end_limit) {
		return -EINVAL;
	}
	if ((uint64_t)len > (end_limit - offset)) {
		return -EINVAL;
	}
	return 0;
}

static int pread_all(int fd, uint8_t *buf, size_t cap, uint64_t offset, size_t *out_read)
{
	size_t total = 0U;

	while (total < cap) {
		ssize_t n = pread(fd, buf + total, cap - total,
				  (off_t)(offset + (uint64_t)total));
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -errno;
		}
		if (n == 0) {
			break;
		}
		total += (size_t)n;
	}
	*out_read = total;
	return 0;
}

static int pwrite_all(int fd, const uint8_t *buf, size_t len, uint64_t offset)
{
	size_t total = 0U;

	while (total < len) {
		ssize_t n = pwrite(fd, buf + total, len - total,
				   (off_t)(offset + (uint64_t)total));
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -errno;
		}
		if (n == 0) {
			return -EIO;
		}
		total += (size_t)n;
	}
	return 0;
}

static void print_json_escaped(const uint8_t *buf, size_t len)
{
	size_t i;

	putchar('"');
	for (i = 0U; i < len; i++) {
		unsigned char c = buf[i];
		if (c == '"' || c == '\\') {
			printf("\\%c", (int)c);
		} else if (c == '\n') {
			fputs("\\n", stdout);
		} else if (c == '\r') {
			fputs("\\r", stdout);
		} else if (c == '\t') {
			fputs("\\t", stdout);
		} else if (c < 0x20U || c > 0x7EU) {
			printf("\\u%04x", (unsigned int)c);
		} else {
			putchar((int)c);
		}
	}
	putchar('"');
}

static void print_sanitized_payload(const uint8_t *buf, size_t len)
{
	size_t i;

	for (i = 0U; i < len; i++) {
		unsigned char c = buf[i];
		if (c < 0x20U || c >= 0x7FU) {
			printf("\\x%02x", (unsigned int)c);
		} else {
			putchar((int)c);
		}
	}
}

static void print_usage(const char *prog)
{
	fprintf(stderr,
		"Usage:\n"
		"  %s --write --file <path> [--offset <hex>] --stage <0..6> --band <0..6> --seq <N> [--wdt-armed <sec>] [--fb-paddr <hex>] [--msg <text>]\n"
		"  %s --read --file <path> [--offset <hex>] [--json]\n"
		"  %s --verify --file <path> [--offset <hex>] [--expect-seq <N>]\n",
		prog, prog, prog);
}

static int run_write(const char *path, uint64_t offset,
		     const struct sp16_ramoops_record_hdr *meta,
		     const char *msg)
{
	uint8_t record[SP16_RAMOOPS_MAX_RECORD];
	struct stat st;
	size_t msg_len;
	size_t record_len = 0U;
	int dev_mem;
	int flags;
	int fd;
	int rc;

	msg_len = (msg != NULL) ? strlen(msg) : 0U;
	if (msg_len > SP16_RAMOOPS_MAX_PAYLOAD) {
		fprintf(stderr, "error: --msg length %zu exceeds %u\n",
			msg_len, SP16_RAMOOPS_MAX_PAYLOAD);
		return 1;
	}

	rc = sp16_ramoops_encode(record, sizeof(record), meta,
				 (const uint8_t *)msg, msg_len, &record_len);
	if (rc != 0) {
		fprintf(stderr, "error: sp16_ramoops_encode failed (%d)\n", rc);
		return 1;
	}

	dev_mem = is_dev_mem_path(path);
	if (dev_mem && check_dev_mem_window(offset, record_len) != 0) {
		fprintf(stderr,
			"error: /dev/mem write offset 0x%llx+%zu outside [0x%08x..0x%08x]\n",
			(unsigned long long)offset, record_len,
			SP16_RAMOOPS_PHYS_BASE,
			SP16_RAMOOPS_PHYS_BASE + SP16_RAMOOPS_SIZE - 1U);
		return 1;
	}

	flags = dev_mem
		? (O_RDWR | O_NOFOLLOW | O_CLOEXEC)
		: (O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC);
	fd = open(path, flags, 0644);
	if (fd < 0) {
		fprintf(stderr, "error: open('%s'): %s\n", path, strerror(errno));
		return 1;
	}

	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "error: fstat('%s'): %s\n", path, strerror(errno));
		close(fd);
		return 1;
	}
	if (dev_mem ? !S_ISCHR(st.st_mode) : !S_ISREG(st.st_mode)) {
		fprintf(stderr, "error: unexpected file type for '%s'\n", path);
		close(fd);
		return 1;
	}

	rc = pwrite_all(fd, record, record_len, offset);
	if (rc != 0) {
		fprintf(stderr, "error: write('%s'): %s\n", path, strerror(-rc));
		close(fd);
		return 1;
	}

	if (!dev_mem && fsync(fd) < 0) {
		fprintf(stderr, "error: fsync('%s'): %s\n", path, strerror(errno));
		close(fd);
		return 1;
	}

	close(fd);
	return 0;
}

static int run_read_or_verify(const char *path, uint64_t offset, int verify_only,
			      int json_out, int has_expect_seq, uint32_t expect_seq)
{
	uint8_t buf[SP16_RAMOOPS_MAX_RECORD];
	uint8_t payload[SP16_RAMOOPS_MAX_PAYLOAD + 1U];
	struct sp16_ramoops_record_hdr hdr;
	struct stat st;
	size_t to_read;
	size_t nread = 0U;
	int dev_mem;
	int fd;
	int rc;

	dev_mem = is_dev_mem_path(path);
	if (dev_mem) {
		uint64_t max_avail;
		if (check_dev_mem_window(offset, SP16_RAMOOPS_HEADER_BYTES) != 0) {
			fprintf(stderr,
				"error: /dev/mem read offset 0x%llx outside [0x%08x..0x%08x]\n",
				(unsigned long long)offset,
				SP16_RAMOOPS_PHYS_BASE,
				SP16_RAMOOPS_PHYS_BASE + SP16_RAMOOPS_SIZE - 1U);
			return 1;
		}
		max_avail = ((uint64_t)SP16_RAMOOPS_PHYS_BASE +
			     (uint64_t)SP16_RAMOOPS_SIZE) - offset;
		to_read = (max_avail < (uint64_t)sizeof(buf))
			? (size_t)max_avail
			: sizeof(buf);
	} else {
		to_read = sizeof(buf);
	}

	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "error: open('%s'): %s\n", path, strerror(errno));
		return 1;
	}

	if (fstat(fd, &st) < 0) {
		fprintf(stderr, "error: fstat('%s'): %s\n", path, strerror(errno));
		close(fd);
		return 1;
	}
	if (dev_mem ? !S_ISCHR(st.st_mode) : !S_ISREG(st.st_mode)) {
		fprintf(stderr, "error: unexpected file type for '%s'\n", path);
		close(fd);
		return 1;
	}

	rc = pread_all(fd, buf, to_read, offset, &nread);
	close(fd);
	if (rc != 0) {
		fprintf(stderr, "error: read('%s'): %s\n", path, strerror(-rc));
		return 1;
	}

	rc = sp16_ramoops_decode(buf, nread, &hdr, payload, SP16_RAMOOPS_MAX_PAYLOAD);
	if (rc != 0) {
		fprintf(stderr, "error: invalid ramoops probe record (%d)\n", rc);
		return 1;
	}
	payload[hdr.payload_len] = '\0';

	if (verify_only) {
		if (has_expect_seq && hdr.seq != expect_seq) {
			fprintf(stderr, "error: seq mismatch (got %u, expected %u)\n",
				hdr.seq, expect_seq);
			return 1;
		}
		return 0;
	}

	if (json_out) {
		printf("{\"magic\":\"0x%08x\",\"version\":%u,\"stage\":%u,\"band\":%u,"
		       "\"seq\":%u,\"wdt_armed\":%u,\"fb_paddr\":\"0x%08x\","
		       "\"payload_len\":%u,\"payload_crc32\":\"0x%08x\","
		       "\"header_crc32\":\"0x%08x\",\"payload\":",
		       hdr.magic, (unsigned int)hdr.version,
		       (unsigned int)hdr.stage, (unsigned int)hdr.band,
		       hdr.seq, hdr.wdt_armed, hdr.fb_paddr,
		       hdr.payload_len, hdr.payload_crc32, hdr.header_crc32);
		print_json_escaped(payload, (size_t)hdr.payload_len);
		printf("}\n");
	} else {
		printf("magic=0x%08x\nversion=%u\nstage=%u\nband=%u\n"
		       "seq=%u\nwdt_armed=%u\nfb_paddr=0x%08x\n"
		       "payload_len=%u\npayload_crc32=0x%08x\n"
		       "header_crc32=0x%08x\npayload=",
		       hdr.magic, (unsigned int)hdr.version,
		       (unsigned int)hdr.stage, (unsigned int)hdr.band,
		       hdr.seq, hdr.wdt_armed, hdr.fb_paddr,
		       hdr.payload_len, hdr.payload_crc32, hdr.header_crc32);
		print_sanitized_payload(payload, (size_t)hdr.payload_len);
		putchar('\n');
	}

	return 0;
}

int main(int argc, char **argv)
{
	enum probe_mode mode = MODE_NONE;
	const char *file_path = NULL;
	const char *msg = NULL;
	uint64_t offset = 0ULL;
	struct sp16_ramoops_record_hdr meta;
	uint32_t tmp_u32 = 0U;
	uint32_t expect_seq = 0U;
	int has_stage = 0;
	int has_band = 0;
	int has_seq = 0;
	int has_expect_seq = 0;
	int json_out = 0;
	int i;

	memset(&meta, 0, sizeof(meta));

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--write") == 0) {
			if (mode != MODE_NONE) {
				print_usage(argv[0]);
				return 1;
			}
			mode = MODE_WRITE;
		} else if (strcmp(argv[i], "--read") == 0) {
			if (mode != MODE_NONE) {
				print_usage(argv[0]);
				return 1;
			}
			mode = MODE_READ;
		} else if (strcmp(argv[i], "--verify") == 0) {
			if (mode != MODE_NONE) {
				print_usage(argv[0]);
				return 1;
			}
			mode = MODE_VERIFY;
		} else if (strcmp(argv[i], "--file") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			file_path = argv[++i];
		} else if (strcmp(argv[i], "--offset") == 0) {
			if ((i + 1) >= argc || parse_u64_hex(argv[++i], &offset) != 0) {
				fprintf(stderr, "error: invalid --offset\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--stage") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 0, 6U, &tmp_u32) != 0) {
				fprintf(stderr, "error: invalid --stage (expected 0..6)\n");
				return 1;
			}
			meta.stage = (uint8_t)tmp_u32;
			has_stage = 1;
		} else if (strcmp(argv[i], "--band") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 0, 6U, &tmp_u32) != 0) {
				fprintf(stderr, "error: invalid --band (expected 0..6)\n");
				return 1;
			}
			meta.band = (uint8_t)tmp_u32;
			has_band = 1;
		} else if (strcmp(argv[i], "--seq") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 0, UINT32_MAX, &meta.seq) != 0) {
				fprintf(stderr, "error: invalid --seq\n");
				return 1;
			}
			has_seq = 1;
		} else if (strcmp(argv[i], "--wdt-armed") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 0, UINT32_MAX, &meta.wdt_armed) != 0) {
				fprintf(stderr, "error: invalid --wdt-armed\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--fb-paddr") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 16, UINT32_MAX, &meta.fb_paddr) != 0) {
				fprintf(stderr, "error: invalid --fb-paddr\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--msg") == 0) {
			if ((i + 1) >= argc) {
				print_usage(argv[0]);
				return 1;
			}
			msg = argv[++i];
		} else if (strcmp(argv[i], "--json") == 0) {
			json_out = 1;
		} else if (strcmp(argv[i], "--expect-seq") == 0) {
			if ((i + 1) >= argc || parse_u32(argv[++i], 0, UINT32_MAX, &expect_seq) != 0) {
				fprintf(stderr, "error: invalid --expect-seq\n");
				return 1;
			}
			has_expect_seq = 1;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_usage(argv[0]);
			return 0;
		} else {
			fprintf(stderr, "error: unknown option '%s'\n", argv[i]);
			print_usage(argv[0]);
			return 1;
		}
	}

	if (mode == MODE_NONE || file_path == NULL) {
		print_usage(argv[0]);
		return 1;
	}

	if (sp16_ramoops_is_forbidden_path(file_path)) {
		fprintf(stderr, "error: forbidden target path '%s'\n", file_path);
		return 1;
	}

	if (mode == MODE_WRITE) {
		if (!has_stage || !has_band || !has_seq) {
			fprintf(stderr, "error: --write requires --stage, --band, and --seq\n");
			return 1;
		}
		return run_write(file_path, offset, &meta, msg);
	}

	return run_read_or_verify(file_path, offset, mode == MODE_VERIFY,
				  json_out, has_expect_seq, expect_seq);
}
