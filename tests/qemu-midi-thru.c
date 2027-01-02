// SPDX-License-Identifier: GPL-2.0-only
/* PID 1 in QEMU: switch the DIN OUT socket to MIDI THRU and back. */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/gpio.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) fail(__LINE__, #x); } while (0)
#define THRU "/proc/midi_through"

static _Noreturn void fail(int line, const char *what)
{
	printf("THRU_FAIL line %d: %s (errno %d)\n", line, what, errno);
	fflush(stdout);
	sleep(1);
	reboot(RB_AUTOBOOT);
	exit(1);
}

/* the writes after this line belong to this step */
static void mark(const char *name)
{
	usleep(50000);
	printf("THRU_MARK %s\n", name);
	CHECK(!tcdrain(1));
	usleep(50000);
}

/* 0, or the error */
static int thru(const char *text)
{
	int fd = open(THRU, O_WRONLY | O_CLOEXEC), ret;

	CHECK(fd >= 0);
	ret = write(fd, text, strlen(text)) == (ssize_t)strlen(text) ? 0 : errno;
	close(fd);
	return ret;
}

static int state(void)
{
	char text[8] = "";
	int fd = open(THRU, O_RDONLY | O_CLOEXEC);

	CHECK(fd >= 0 && read(fd, text, sizeof(text)) == 2 && text[1] == '\n');
	CHECK(read(fd, text + 2, 4) == 0);
	close(fd);
	return text[0] - '0';
}

/* request the gate's line as a program does, by name; -1 and errno if it is taken */
static int request_pass(int value)
{
	struct gpio_v2_line_request req = { .num_lines = 1, .consumer = "test" };
	struct gpio_v2_line_info info;
	int chip = open("/dev/gpiochip0", O_RDWR | O_CLOEXEC), ret, error;

	CHECK(chip >= 0);
	memset(&info, 0, sizeof(info));
	info.offset = 5;
	CHECK(!ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &info));
	CHECK(!strcmp(info.name, "MIDI_PASS"));
	req.offsets[0] = 5;
	req.config.flags = GPIO_V2_LINE_FLAG_OUTPUT;
	req.config.num_attrs = 1;
	req.config.attrs[0].attr.id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES;
	req.config.attrs[0].attr.values = value;
	req.config.attrs[0].mask = 1;
	ret = ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req);
	error = errno;
	close(chip);
	errno = error;
	return ret ? -1 : req.fd;
}

static void *toggle(void *arg)
{
	for (int i = 0; i < 500; i++)
		CHECK(!thru(i & 1 ? "1" : "0"));
	return arg;
}

int main(void)
{
	static const unsigned char message[] = { 0x90, 0x3c, 0x40 };
	unsigned char got[16];
	struct timespec a, b;
	pthread_t threads[2];
	struct pollfd p;
	glob_t ports;
	int console, out, in, fd;

	mkdir("/dev", 0755);
	mkdir("/proc", 0755);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("proc", "/proc", "proc", 0, NULL);
	console = open("/dev/console", O_RDWR);
	if (console >= 0) {
		dup2(console, 1);
		dup2(console, 2);
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	for (int tries = 0; glob("/dev/snd/midiC*D0", 0, NULL, &ports); tries++) {
		CHECK(tries < 100);
		usleep(100000);
	}
	CHECK((out = open(ports.gl_pathv[0], O_WRONLY)) >= 0);
	CHECK((in = open(ports.gl_pathv[0], O_RDONLY | O_NONBLOCK)) >= 0);
	p = (struct pollfd) { .fd = in, .events = POLLIN };

	CHECK(state() == 0);
	mark("on");
	CHECK(!thru("1\n") && state() == 1);
	mark("again");
	CHECK(!thru("1") && state() == 1);
	mark("input");	/* the other side sends 3 bytes now */
	for (size_t n = 0; n < sizeof(message);) {
		ssize_t r;

		CHECK(poll(&p, 1, 10000) == 1);
		CHECK((r = read(in, got + n, sizeof(got) - n)) > 0);
		n += r;
		CHECK(n < sizeof(message) || !memcmp(got, message, sizeof(message)));
	}
	CHECK(request_pass(0) == -1 && errno == EBUSY);
	CHECK(thru("x") == EINVAL && thru("2") == EINVAL && state() == 1);
	mark("off");
	CHECK(!thru("0\n") && state() == 0);
	mark("held");
	CHECK(write(out, message, 3) == 3 && !ioctl(out, _IOW('W', 0x31, int), &(int) { 0 }));

	/* a program holds the line, and later leaves it on THRU */
	CHECK((fd = request_pass(1)) >= 0);
	CHECK(thru("1") == EBUSY && thru("0") == EBUSY && state() == 0);
	close(fd);
	mark("left");
	CHECK(!thru("0") && state() == 0);
	mark("end");

	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int i = 0; i < 2; i++)
		CHECK(!pthread_create(&threads[i], NULL, toggle, NULL));
	for (int i = 0; i < 2; i++)
		CHECK(!pthread_join(threads[i], NULL));
	clock_gettime(CLOCK_MONOTONIC, &b);
	CHECK(!thru("0") && state() == 0);
	CHECK((fd = request_pass(0)) >= 0);
	close(fd);
	printf("THRU_TIME %ld ms for 1000 switches\n",
	       (long)(b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
	printf("THRU_PASS " GUEST_TAG "\n");
	fflush(stdout);
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
