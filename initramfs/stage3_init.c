/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * stage3_init.c - Static ARMv7 PID 1 /init and Zero-Flash mount verifier
 *
 * Mounts early virtual filesystems (devtmpfs, proc, sysfs, tmpfs, pstore),
 * verifies ZERO-FLASH (no RW mounts on flash/eMMC block/MTD nodes), paints
 * /dev/fb0 Band 4 (Yellow, 0xFFE0), emits deterministic console markers, and
 * either exits cleanly for QEMU smoke tests or hands off to /etc/sp16-init.sh.
 */

#define _XOPEN_SOURCE 700

#include "fb_postcode/fb_postcode.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/gpio.h>
#include <linux/reboot.h>
#include <linux/spi/spidev.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SP16_READ_BUF_CAP 16384U

static int is_space_char(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

static int is_flash_dev_node(const char *dev, size_t dev_len)
{
	const char *node;
	size_t node_len;

	if (dev == NULL || dev_len == 0U) {
		return 0;
	}

	/* Prefixless UBIFS mount source syntax: ubi<N>:<volume> */
	if (dev_len >= 5U && strncmp(dev, "ubi", 3U) == 0 &&
	    dev[3] >= '0' && dev[3] <= '9') {
		size_t i = 4U;
		while (i < dev_len && dev[i] >= '0' && dev[i] <= '9') {
			i++;
		}
		if (i < dev_len && dev[i] == ':') {
			return 1;
		}
	}

	if (dev_len < 6U || strncmp(dev, "/dev/", 5U) != 0) {
		return 0;
	}
	node = dev + 5;
	node_len = dev_len - 5U;

	if (node_len >= 3U && strncmp(node, "mtd", 3U) == 0) {
		return 1;
	}
	if (node_len >= 3U && strncmp(node, "ubi", 3U) == 0) {
		return 1;
	}
	if (node_len >= 7U && strncmp(node, "mmcblk0", 7U) == 0) {
		return 1;
	}
	return 0;
}

static int opts_contain_rw(const char *opts, size_t opts_len)
{
	size_t i;
	size_t tok_start;

	if (opts == NULL || opts_len == 0U) {
		return 0;
	}

	tok_start = 0U;
	for (i = 0U; i <= opts_len; i++) {
		if (i == opts_len || opts[i] == ',') {
			size_t tok_len = i - tok_start;
			if (tok_len == 2U &&
			    opts[tok_start] == 'r' &&
			    opts[tok_start + 1U] == 'w') {
				return 1;
			}
			tok_start = i + 1U;
		}
	}
	return 0;
}

int sp16_mounts_have_rw_flash(const char *mounts_text)
{
	const char *p;

	if (mounts_text == NULL) {
		return 0;
	}

	p = mounts_text;
	while (*p != '\0') {
		const char *line_end;
		const char *cur;
		const char *dev = NULL;
		size_t dev_len = 0U;
		const char *opts = NULL;
		size_t opts_len = 0U;
		int col;

		line_end = strchr(p, '\n');
		if (line_end == NULL) {
			line_end = p + strlen(p);
		}

		cur = p;
		for (col = 0; col < 4 && cur < line_end; col++) {
			const char *tok_end;

			while (cur < line_end && (*cur == ' ' || *cur == '\t' || *cur == '\r')) {
				cur++;
			}
			if (cur >= line_end) {
				break;
			}
			tok_end = cur;
			while (tok_end < line_end && !is_space_char(*tok_end)) {
				tok_end++;
			}
			if (col == 0) {
				dev = cur;
				dev_len = (size_t)(tok_end - cur);
			} else if (col == 3) {
				opts = cur;
				opts_len = (size_t)(tok_end - cur);
			}
			cur = tok_end;
		}

		if (dev != NULL && opts != NULL &&
		    is_flash_dev_node(dev, dev_len) &&
		    opts_contain_rw(opts, opts_len)) {
			return 1;
		}

		p = (*line_end == '\n') ? (line_end + 1) : line_end;
	}

	return 0;
}

int sp16_cmdline_has_flag(const char *cmdline, const char *flag)
{
	size_t flag_len;
	const char *p;

	if (cmdline == NULL || flag == NULL || flag[0] == '\0') {
		return 0;
	}

	flag_len = strlen(flag);
	p = cmdline;
	while (*p != '\0') {
		const char *tok_end;
		size_t tok_len;

		while (*p != '\0' && is_space_char(*p)) {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		tok_end = p;
		while (*tok_end != '\0' && !is_space_char(*tok_end)) {
			tok_end++;
		}
		tok_len = (size_t)(tok_end - p);
		if (tok_len == flag_len && strncmp(p, flag, flag_len) == 0) {
			return 1;
		}
		p = tok_end;
	}

	return 0;
}

/* 1 when a command-line word starts with prefix (for example "sp16_app="). */
int sp16_cmdline_has_prefix(const char *cmdline, const char *prefix)
{
	size_t plen;
	const char *p;

	if (cmdline == NULL || prefix == NULL || prefix[0] == '\0') {
		return 0;
	}
	plen = strlen(prefix);
	p = cmdline;
	while (*p != '\0') {
		const char *tok_end;

		while (*p != '\0' && is_space_char(*p)) {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		tok_end = p;
		while (*tok_end != '\0' && !is_space_char(*tok_end)) {
			tok_end++;
		}
		if ((size_t)(tok_end - p) >= plen && strncmp(p, prefix, plen) == 0) {
			return 1;
		}
		p = tok_end;
	}
	return 0;
}

/*
 * Boot contract 0.2 (6.4 step 1): when the menu started an app (sp16_app=),
 * kexec_ram armed WDOG1 for 60 s; take it over before anything else by
 * starting the keeper (it holds /dev/watchdog and feeds it). Without
 * sp16_app= (hand launches, QEMU smoke) nothing opens /dev/watchdog and the
 * kernel keeps feeding it (CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED).
 */
static void start_watchdog_keeper(void)
{
	pid_t pid;

	if (access("/bin/sp16-wdog", X_OK) != 0) {
		printf("SP16_WDOG_ERR: /bin/sp16-wdog missing\n");
		fflush(stdout);
		return;
	}
	pid = fork();
	if (pid == 0) {
		char *wargv[3];
		wargv[0] = "sp16-wdog";
		wargv[1] = "--foreground";
		wargv[2] = NULL;
		execv("/bin/sp16-wdog", wargv);
		_exit(127);
	}
	if (pid < 0) {
		printf("SP16_WDOG_ERR: fork: %s\n", strerror(errno));
	} else {
		printf("SP16_WDOG_START: pid %ld\n", (long)pid);
	}
	fflush(stdout);
}

static int read_text_file(const char *path, char *buf, size_t cap, size_t *out_len)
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

	if (total + 1U >= cap) {
		char extra;
		for (;;) {
			ssize_t extra_n = read(fd, &extra, 1U);
			if (extra_n < 0) {
				if (errno == EINTR) {
					continue;
				}
				close(fd);
				return -errno;
			}
			if (extra_n > 0) {
				close(fd);
				return -EFBIG;
			}
			break;
		}
	}

	close(fd);
	buf[total] = '\0';
	if (out_len != NULL) {
		*out_len = total;
	}
	return 0;
}

static void trim_trailing_eol(char *buf)
{
	size_t len;

	if (buf == NULL) {
		return;
	}
	len = strlen(buf);
	while (len > 0U && (buf[len - 1U] == '\n' || buf[len - 1U] == '\r')) {
		buf[--len] = '\0';
	}
}

static void ensure_dir_and_mount(const char *src, const char *target,
				 const char *fstype, unsigned long flags,
				 const char *data)
{
	if (mkdir(target, 0755) < 0 && errno != EEXIST) {
		return;
	}
	if (mount(src, target, fstype, flags, data) < 0) {
		if (errno != EBUSY && errno != EEXIST) {
			fprintf(stderr, "stage3_init: mount %s on %s: %s\n",
				fstype, target, strerror(errno));
		}
	}
}

static void reopen_console_stdio(void)
{
	int cfd = open("/dev/console", O_RDWR);

	if (cfd >= 0) {
		(void)dup2(cfd, STDIN_FILENO);
		(void)dup2(cfd, STDOUT_FILENO);
		(void)dup2(cfd, STDERR_FILENO);
		if (cfd > STDERR_FILENO) {
			(void)close(cfd);
		}
	}
	(void)setvbuf(stdout, NULL, _IONBF, 0);
	(void)setvbuf(stderr, NULL, _IONBF, 0);
}

static void mount_early_filesystems(void)
{
	ensure_dir_and_mount("devtmpfs", "/dev", "devtmpfs", 0UL, NULL);
	reopen_console_stdio();
	ensure_dir_and_mount("devpts", "/dev/pts", "devpts", 0UL,
			     "mode=0620,ptmxmode=0666");
	ensure_dir_and_mount("proc", "/proc", "proc", 0UL, NULL);
	ensure_dir_and_mount("sysfs", "/sys", "sysfs", 0UL, NULL);
	ensure_dir_and_mount("tmpfs", "/run", "tmpfs", 0UL, "mode=0755");
	if (mkdir("/sys/fs", 0755) == 0 || errno == EEXIST) {
		ensure_dir_and_mount("pstore", "/sys/fs/pstore", "pstore", 0UL, NULL);
	}
	if (mkdir("/tmp", 01777) < 0 && errno != EEXIST) {
		fprintf(stderr, "stage3_init: mkdir /tmp: %s\n", strerror(errno));
	}
}

static void paint_band_if_available(enum sp16_fb_band band)
{
	struct fb_fix_screeninfo finfo;
	struct fb_var_screeninfo vinfo;
	struct stat st;
	void *map;
	int fd;

	fd = open("/dev/fb0", O_RDWR | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		return;
	}

	if (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) &&
	    ioctl(fd, FBIOGET_FSCREENINFO, &finfo) == 0 &&
	    ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) == 0 &&
	    finfo.smem_len >= SP16_FB_SMEM_LEN &&
	    finfo.line_length == SP16_FB_STRIDE &&
	    vinfo.xres == SP16_FB_WIDTH &&
	    vinfo.yres == SP16_FB_HEIGHT &&
	    vinfo.bits_per_pixel == SP16_FB_BPP) {
		map = mmap(NULL, (size_t)SP16_FB_SMEM_LEN, PROT_READ | PROT_WRITE,
			   MAP_SHARED, fd, (off_t)0);
		if (map != MAP_FAILED) {
			(void)sp16_fb_paint_band((uint8_t *)map,
						  (size_t)SP16_FB_SMEM_LEN,
						  band);
			munmap(map, (size_t)SP16_FB_SMEM_LEN);
			/* No fbcon on 6.12: show page 0 and switch the
			 * display on (the fbdev emulation's first modeset). */
			vinfo.xoffset = 0U;
			vinfo.yoffset = 0U;
			(void)ioctl(fd, FBIOPAN_DISPLAY, &vinfo);
			(void)ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
		}
	}

	close(fd);
}

static void paint_band4_if_available(void)
{
	paint_band_if_available(SP16_FB_BAND_4);
}

static int run_check_mounts_cli(const char *path)
{
	static char buf[SP16_READ_BUF_CAP];
	int rc;

	rc = read_text_file(path, buf, sizeof(buf), NULL);
	if (rc != 0) {
		fprintf(stderr, "stage3_init: cannot read '%s': %s\n",
			path, strerror(-rc));
		printf("SP16_ZERO_FLASH_VIOLATION\n");
		fflush(stdout);
		return 1;
	}

	if (sp16_mounts_have_rw_flash(buf) != 0) {
		printf("SP16_ZERO_FLASH_VIOLATION\n");
		fflush(stdout);
		return 1;
	}

	printf("SP16_ZERO_FLASH_OK\n");
	fflush(stdout);
	return 0;
}

static int run_check_cmdline_cli(const char *path, const char *flag)
{
	static char buf[SP16_READ_BUF_CAP];
	const char *target = (flag != NULL) ? flag : "sp16_qemu_smoke=1";

	if (read_text_file(path, buf, sizeof(buf), NULL) != 0) {
		fprintf(stderr, "stage3_init: cannot read '%s': %s\n",
			path, strerror(errno));
		return 1;
	}

	if (sp16_cmdline_has_flag(buf, target) != 0) {
		printf("SP16_CMDLINE_MATCH\n");
		fflush(stdout);
		return 0;
	}

	printf("SP16_CMDLINE_MISS\n");
	fflush(stdout);
	return 1;
}

/* The four per-CPU counters precede the interrupt controller and source. */
static int djs_timer_count(unsigned long long *total)
{
	FILE *irqs = fopen("/proc/interrupts", "r");
	char line[512];
	unsigned int a, b, c, d;
	int found = 0;

	if (!irqs)
		return -1;
	while (fgets(line, sizeof(line), irqs)) {
		if (strstr(line, "GIC") && strstr(line, "twd") &&
		    sscanf(line, " %*u: %u %u %u %u", &a, &b, &c, &d) == 4) {
			*total = (unsigned long long)a + b + c + d;
			found = 1;
			break;
		}
	}
	fclose(irqs);
	return found ? 0 : -1;
}

static int djs_core_check(const char *cpus)
{
	struct sysinfo info;
	unsigned long long mib, before, after;
	const struct timespec delay = { 0, 50000000L };

	if (strcmp(cpus, "0-3") != 0 || sysinfo(&info) != 0)
		return -1;

	/* Linux excludes reserved pages from totalram. Allow 1/8 for them. */
	mib = ((unsigned long long)info.totalram * info.mem_unit) >> 20;
	printf("DJS_USABLE_MIB: %llu\n", mib);
	if (mib < 896 || mib > 1024)
		return -1;

	if (djs_timer_count(&before) || nanosleep(&delay, NULL) ||
	    djs_timer_count(&after))
		return -1;
	printf("DJS_GIC_TWD: %llu -> %llu\n", before, after);
	return after > before ? 0 : -1;
}

/*
 * The DJS panel uses 128-byte frames with a CRC-16/X-25 and 32-bit
 * MSB-first SPI words. Only two low-intensity pad lamps are used here.
 * Keep HardMute asserted and never request standby or updater access.
 */
static uint16_t djs_panel_crc(const uint8_t *bytes, size_t len)
{
	uint16_t crc = 0xffff;
	size_t i;
	unsigned int bit;

	for (i = 0; i < len; i++) {
		crc ^= bytes[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
	}
	return crc ^ 0xffff;
}

static void djs_panel_frame(uint8_t frame[128], int failed, int startup,
			    unsigned int phase)
{
	uint16_t crc;

	memset(frame, 0, 128);
	frame[0] = 0x02;
	frame[0x6c] = 0x01 | (startup ? 0x04 : 0);
	frame[0x6d] = 4;
	if (!startup)
		frame[1 + (phase & 1) * 3 + (failed ? 0 : 1)] = 0x20;
	crc = djs_panel_crc(frame, 124);
	frame[124] = crc & 0xff;
	frame[125] = crc >> 8;
}

static void djs_panel_words(uint32_t words[32], const uint8_t frame[128])
{
	unsigned int i;

	for (i = 0; i < 32; i++)
		words[i] = ((uint32_t)frame[4 * i] << 24) |
			   ((uint32_t)frame[4 * i + 1] << 16) |
			   ((uint32_t)frame[4 * i + 2] << 8) |
			   frame[4 * i + 3];
}

static void djs_panel_bytes(uint8_t frame[128], const uint32_t words[32])
{
	unsigned int i;

	for (i = 0; i < 32; i++) {
		frame[4 * i] = words[i] >> 24;
		frame[4 * i + 1] = words[i] >> 16;
		frame[4 * i + 2] = words[i] >> 8;
		frame[4 * i + 3] = words[i];
	}
}

/* Request the panel's ready line, GPIO5_IO31, as an input. */
static int djs_panel_ready_open(void)
{
	struct gpiochip_info info;
	struct gpio_v2_line_request request;
	char path[32];
	unsigned int i;
	int chip;

	for (i = 0; i < 16; i++) {
		(void)snprintf(path, sizeof(path), "/dev/gpiochip%u", i);
		chip = open(path, O_RDWR | O_CLOEXEC);
		if (chip < 0)
			continue;
		memset(&info, 0, sizeof(info));
		if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) == 0 &&
		    strcmp(info.label, "20ac000.gpio") == 0) {
			memset(&request, 0, sizeof(request));
			request.offsets[0] = 31;
			request.num_lines = 1;
			request.config.flags = GPIO_V2_LINE_FLAG_INPUT;
			(void)strcpy(request.consumer, "panel-ready");
			if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &request) < 0)
				request.fd = -1;
			close(chip);
			return request.fd;
		}
		close(chip);
	}
	return -1;
}

/*
 * The panel toggles the line when it is ready for the next exchange. Return 1
 * once the level differs from *last, 0 if it does not within about 1 ms and
 * -1 on an error.
 */
static int djs_panel_ready(int line, unsigned int *last)
{
	const struct timespec delay = { 0, 100000L };
	struct gpio_v2_line_values values;
	unsigned int level, tries;

	for (tries = 0; ; tries++) {
		values.bits = 0;
		values.mask = 1;
		if (ioctl(line, GPIO_V2_LINE_GET_VALUES_IOCTL, &values) < 0)
			return -1;
		level = values.bits & 1;
		if (level != *last) {
			*last = level;
			return 1;
		}
		if (tries == 11)
			return 0;
		if (nanosleep(&delay, NULL))
			return -1;
	}
}

/* Stop trying if the controller or panel fails. Never run this in QEMU. */
static void djs_panel_report(int failed)
{
	const struct timespec delay = { 0, 2000000L };
	uint8_t frame[128], reply[128];
	uint32_t tx[32], rx[32];
	uint32_t mode = SPI_MODE_1 | SPI_CS_WORD;
	uint8_t bits = 32;
	unsigned int missed = 0, tick = 0, last = 2, waited = 0;
	int startup = 1, ready, line;
	int fd = open("/dev/spidev0.1", O_RDWR | O_CLOEXEC);
	struct spi_ioc_transfer transfer = { 0 };

	if (fd < 0)
		return;
	line = djs_panel_ready_open();
	if (line < 0) {
		close(fd);
		return;
	}
	if (ioctl(fd, SPI_IOC_WR_MODE32, &mode) < 0 ||
	    ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0)
		goto out;

	/* No level equals 2, so this only takes the level to compare with. */
	if (djs_panel_ready(line, &last) < 0)
		goto out;

	transfer.tx_buf = (uintptr_t)tx;
	transfer.rx_buf = (uintptr_t)rx;
	transfer.len = sizeof(tx);
	transfer.speed_hz = 1500000;
	transfer.bits_per_word = bits;

	while (missed < 250) {
		ready = djs_panel_ready(line, &last);
		if (ready < 0)
			break;
		missed++;
		/*
		 * The line only answers an exchange, so the first one cannot
		 * wait for it. One more every 50 periods gets a lost link going.
		 * Its reply does not count, only the line shows a live panel.
		 */
		if (!ready && waited++ % 50) {
			if (nanosleep(&delay, NULL))
				break;
			continue;
		}
		if (ready)
			waited = 1;
		djs_panel_frame(frame, failed, startup, tick / 125);
		djs_panel_words(tx, frame);
		if (ioctl(fd, SPI_IOC_MESSAGE(1), &transfer) != (int)sizeof(tx))
			break;
		djs_panel_bytes(reply, rx);
		if (ready && reply[0] == 0x01 &&
		    djs_panel_crc(reply, 124) ==
		    (uint16_t)(reply[124] | (reply[125] << 8))) {
			missed = 0;
			startup = 0;
			tick++;
		}
		if (nanosleep(&delay, NULL))
			break;
	}
out:
	close(line);
	close(fd);
}

static int run_pid1_init(void)
{
	static char cpus_buf[256];
	static char mounts_buf[SP16_READ_BUF_CAP];
	static char cmdline_buf[SP16_READ_BUF_CAP];
	struct utsname u;
	int zero_flash_bad = 0;

	int contract_app = 0;
	int dev_device = 0;
	int smoke = 0;
	char compatible[256];
	int djs;

	mount_early_filesystems();

	/* The first string in the DT compatible list identifies the board. */
	if (read_text_file("/sys/firmware/devicetree/base/compatible",
			   compatible, sizeof(compatible), NULL) != 0)
		compatible[0] = '\0';
	djs = strcmp(compatible, "pioneer,djs1000") == 0;

	if (read_text_file("/proc/cmdline", cmdline_buf, sizeof(cmdline_buf), NULL) != 0) {
		cmdline_buf[0] = '\0';
	}
	smoke = sp16_cmdline_has_flag(cmdline_buf, "sp16_qemu_smoke=1");
	if (!djs && !smoke && strcmp(compatible, "pioneer,toraiz-sp16") != 0) {
		fprintf(stderr, "stage3_init: unknown board, stopping\n");
		for (;;)
			pause();
	}
	contract_app = !smoke && sp16_cmdline_has_prefix(cmdline_buf, "sp16_app=");
	dev_device = sp16_cmdline_has_prefix(cmdline_buf, "sp16_dev=");
	/* The DJS starts it after the core check, so a unit parked there resets. */
	if (contract_app && !djs) {
		start_watchdog_keeper();
	}

	printf("SP16_STAGE3_INIT_START\n");
	fflush(stdout);

	if (uname(&u) == 0) {
		printf("SP16_UNAME: %s %s %s\n", u.sysname, u.release, u.machine);
	} else {
		printf("SP16_UNAME: unknown\n");
	}
	fflush(stdout);

	if (read_text_file("/sys/devices/system/cpu/online", cpus_buf,
			   sizeof(cpus_buf), NULL) == 0) {
		trim_trailing_eol(cpus_buf);
		printf("SP16_CPUS_ONLINE: %s\n", cpus_buf);
	} else {
		printf("SP16_CPUS_ONLINE: unknown\n");
	}
	fflush(stdout);

	if (read_text_file("/proc/mounts", mounts_buf, sizeof(mounts_buf), NULL) != 0 ||
	    sp16_mounts_have_rw_flash(mounts_buf) != 0) {
		zero_flash_bad = 1;
	}
	if (zero_flash_bad != 0) {
		printf("SP16_ZERO_FLASH_VIOLATION\n");
		fflush(stdout);
		if (djs) {
			if (!smoke)
				djs_panel_report(1);
			for (;;)
				pause();
		}
		paint_band_if_available(SP16_FB_BAND_ERR);
		sync();
		(void)reboot(LINUX_REBOOT_CMD_HALT);
		for (;;) {
			pause();
		}
	}
	printf("SP16_ZERO_FLASH_OK\n");
	fflush(stdout);

	if (djs) {
		int failed = djs_core_check(cpus_buf);

		puts(failed ? "DJS_BRINGUP_FAIL" : "DJS_BRINGUP_OK");
		fflush(stdout);
		/* Without an app to start, a bring-up boot ends on the panel. */
		if (!smoke && (failed || !contract_app))
			djs_panel_report(failed);
		if (failed || (!smoke && !contract_app)) {
			for (;;)
				pause();
		}
		if (contract_app)
			start_watchdog_keeper();
	}

	/* contract 0.2 (2.1): an app start shows the app's splash, bands only on test devices */
	if (!contract_app || dev_device) {
		paint_band4_if_available();
	}

	if (smoke != 0) {
		struct timespec ts;

		printf("SP16_STAGE3_INIT_READY\n");
		fflush(stdout);
		printf("SP16_QEMU_SMOKE_PASS\n");
		fflush(stdout);
		sync();
		ts.tv_sec = 0;
		ts.tv_nsec = 100000000L;
		(void)nanosleep(&ts, NULL);
		(void)reboot(LINUX_REBOOT_CMD_RESTART);
		(void)reboot(LINUX_REBOOT_CMD_POWER_OFF);
		(void)reboot(LINUX_REBOOT_CMD_HALT);
		for (;;) {
			pause();
		}
	}

	if (zero_flash_bad == 0 &&
	    access("/bin/sh", X_OK) == 0 &&
	    access("/etc/sp16-init.sh", X_OK) == 0) {
		char *sh_argv[3];
		sh_argv[0] = "/bin/sh";
		sh_argv[1] = "/etc/sp16-init.sh";
		sh_argv[2] = NULL;
		execv("/bin/sh", sh_argv);
	}

	fprintf(stderr, "stage3_init: /bin/sh or /etc/sp16-init.sh unavailable\n");
	paint_band_if_available(SP16_FB_BAND_ERR);
	if (contract_app) {
		/* An app start cannot go on without a shell (an image built without
		 * BusyBox). Parking here would leave the keeper feeding the watchdog
		 * for ever: restart back to stock instead (the menu counts the
		 * failed starts in k612.boots). */
		struct timespec ts = { 3, 0 };

		printf("SP16_K612_ERR: no shell for the app start, restarting\n");
		fflush(stdout);
		(void)nanosleep(&ts, NULL);
		sync();
		(void)reboot(LINUX_REBOOT_CMD_RESTART);
	}
	printf("SP16_STAGE3_INIT_READY\n");
	fflush(stdout);

	for (;;) {
		while (waitpid(-1, NULL, WNOHANG) > 0) {
		}
		sleep(1U);
	}

	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "--check-mounts") == 0) {
		if (argc != 3) {
			fprintf(stderr, "Usage: %s --check-mounts <path>\n", argv[0]);
			return 1;
		}
		return run_check_mounts_cli(argv[2]);
	}

	if (argc >= 2 && strcmp(argv[1], "--check-cmdline") == 0) {
		if (argc < 3 || argc > 4) {
			fprintf(stderr, "Usage: %s --check-cmdline <path> [flag]\n", argv[0]);
			return 1;
		}
		return run_check_cmdline_cli(argv[2], (argc == 4) ? argv[3] : NULL);
	}

	if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
		fprintf(stderr,
			"Usage:\n"
			"  %s                        Run as PID 1 /init\n"
			"  %s --check-mounts <path>  Verify ZERO-FLASH on mounts file\n"
			"  %s --check-cmdline <path> [flag]\n",
			argv[0], argv[0], argv[0]);
		return 0;
	}

	if (getpid() != 1 && argc > 1) {
		fprintf(stderr, "stage3_init: unknown option '%s'\n", argv[1]);
		return 1;
	}

	return run_pid1_init();
}
