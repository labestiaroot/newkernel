// SPDX-License-Identifier: GPL-2.0-only
/*
 * PID 1 in QEMU: write to the DIN MIDI port and close it at once. Then let the
 * other side send while no program listens.
 */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) fail(__LINE__, #x); } while (0)

static _Noreturn void fail(int line, const char *what)
{
	printf("MIDI_FAIL line %d: %s (errno %d)\n", line, what, errno);
	fflush(stdout);
	sleep(1);
	reboot(RB_AUTOBOOT);
	exit(1);
}

int main(void)
{
	static const int lengths[] = { 1, 3, 16, 32, 33, 48, 64, 100, 200, 500, 2000, 5000 };
	static unsigned char data[5000];
	unsigned char got[100];
	int console, out, in = -1;
	glob_t ports;

	mkdir("/dev", 0755);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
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
	for (int held = 0; held < 2; held++) {
		if (held)	/* the UART stays on after the close */
			CHECK((in = open(ports.gl_pathv[0], O_RDONLY | O_NONBLOCK)) >= 0);
		for (size_t i = 0; i < sizeof(lengths) / sizeof(*lengths); i++) {
			int n = lengths[i], out = open(ports.gl_pathv[0], O_WRONLY);

			CHECK(out >= 0);
			for (int j = 0; j < n; j++)
				data[j] = j * 7 + i + held * 3;
			CHECK(write(out, data, n) == n);
			CHECK(!close(out));
			usleep(500000);
			printf("MIDI_WROTE %d %zu %d\n", n, i, held);
			usleep(200000);
		}
	}
	close(in);

	/* From here, the other side returns every byte. */
	printf("MIDI_ECHO\n");
	usleep(300000);
	CHECK((out = open(ports.gl_pathv[0], O_WRONLY)) >= 0);
	CHECK(write(out, data, 50) == 50);
	usleep(500000);
	CHECK((in = open(ports.gl_pathv[0], O_RDONLY | O_NONBLOCK)) >= 0);
	CHECK(read(in, got, sizeof(got)) == -1 && errno == EAGAIN);
	CHECK(write(out, "\xfe", 1) == 1);
	usleep(500000);
	printf("MIDI_OLD %d\n", (int)read(in, got, sizeof(got)) - 1);
	CHECK(!close(in) && !close(out));
	printf("MIDI_PASS " GUEST_TAG "\n");
	fflush(stdout);
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
