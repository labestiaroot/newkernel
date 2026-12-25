/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Does a new picture reach the display in time while other programs keep the processor busy?
 *
 * With one CPU: a real-time program hands over each new picture 3 ms before the end of a frame, first
 * on an idle system and then beside one and three ordinary programs that never sleep. A picture that
 * is shown a frame later than it could have been is late.
 * With four CPUs: may the thread that writes the pictures run on CPU 3, which is kept for sound? Does it
 * come after the interrupt threads?
 */
#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PICTURES 400
#define MARGIN 3000000
#define BUSY 3

static uint32_t crtcs[8], picture[2];
static int64_t period;
static int card;

static void end(const char *what)
{
	printf("%s\n", what);
	sleep(1);
	reboot(RB_AUTOBOOT);
}

static void call(unsigned long request, void *arg)
{
	while (ioctl(card, request, arg))
		if (errno != EINTR)
			end("FLIP_FAIL a call to the display driver failed");
}

static int64_t now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void until(int64_t t)
{
	struct timespec s = { t / 1000000000, t % 1000000000 };

	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &s, NULL) == EINTR)
		;
}

static void set_priority(int priority)
{
	struct sched_param param = { .sched_priority = priority };

	if (sched_setscheduler(0, priority ? SCHED_FIFO : SCHED_OTHER, &param))
		end("FLIP_FAIL can't set the priority");
}

/* The kernel's thread for the screen. */
static int find_thread(void)
{
	for (int pid = 2; pid < 400; pid++) {
		char path[32], name[32] = "";
		FILE *f;

		snprintf(path, sizeof(path), "/proc/%d/comm", pid);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(name, sizeof(name), f))
			name[0] = 0;
		fclose(f);
		if (!strncmp(name, "card0-crtc0", 11))
			return pid;
	}
	end("FLIP_FAIL no thread for the screen");
	return 0;
}

static void start_display(void)
{
	static struct drm_mode_modeinfo modes[256];
	uint32_t connectors[8];
	struct drm_mode_card_res res = { .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)connectors,
					 .count_crtcs = 8, .count_connectors = 8 };
	struct drm_mode_get_connector look = { 0 }, c = { .modes_ptr = (uintptr_t)modes, .count_modes = 256 };
	struct drm_mode_crtc set = { .mode_valid = 1, .count_connectors = 1, .set_connectors_ptr = (uintptr_t)connectors };

	card = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	call(DRM_IOCTL_MODE_GETRESOURCES, &res);
	look.connector_id = c.connector_id = connectors[0];
	call(DRM_IOCTL_MODE_GETCONNECTOR, &look);
	call(DRM_IOCTL_MODE_GETCONNECTOR, &c);
	period = 1000000LL * modes[0].htotal * modes[0].vtotal / modes[0].clock;
	for (int i = 0; i < 2; i++) {
		struct drm_mode_create_dumb memory = { .width = modes[0].hdisplay, .height = modes[0].vdisplay, .bpp = 32 };
		struct drm_mode_fb_cmd2 add = { .width = memory.width, .height = memory.height, .pixel_format = DRM_FORMAT_XRGB8888 };

		call(DRM_IOCTL_MODE_CREATE_DUMB, &memory);
		add.handles[0] = memory.handle;
		add.pitches[0] = memory.pitch;
		call(DRM_IOCTL_MODE_ADDFB2, &add);
		picture[i] = add.fb_id;
	}
	set.crtc_id = crtcs[0];
	set.fb_id = picture[0];
	set.mode = modes[0];
	call(DRM_IOCTL_MODE_SETCRTC, &set);
}

static void measure(int busy)
{
	int late = 0, asked = 0;
	pid_t pids[BUSY];
	int64_t last = 0;

	for (int i = 0; i < busy; i++) {
		pids[i] = fork();
		if (pids[i])
			continue;
		set_priority(0);
		for (volatile unsigned int k = 0;; k++)
			;
	}
	usleep(100000);
	for (int i = 0; i <= PICTURES; i++) {
		struct drm_mode_crtc_page_flip flip = { .crtc_id = crtcs[0], .fb_id = picture[i & 1], .flags = DRM_MODE_PAGE_FLIP_EVENT };
		struct pollfd wait = { .fd = card, .events = POLLIN };
		struct drm_event_vblank event;
		int64_t frame = last, start;

		if (last) {
			while (frame - MARGIN < now())
				frame += period;
			until(frame - MARGIN);
		}
		start = now();
		call(DRM_IOCTL_MODE_PAGE_FLIP, &flip);
		if (poll(&wait, 1, 2000) != 1 || read(card, &event, sizeof(event)) != sizeof(event))
			end("FLIP_FAIL a picture was never shown");
		/* Only what this program handed over in time counts. */
		if (last && frame - start > MARGIN - 300000) {
			asked++;
			late += event.tv_sec * 1000000000LL + event.tv_usec * 1000LL > frame + period / 2;
		}
		last = event.tv_sec * 1000000000LL + event.tv_usec * 1000LL;
	}
	for (int i = 0; i < busy; i++)
		kill(pids[i], SIGKILL);
	while (wait(NULL) > 0)
		;
	printf("FLIP_RESULT busy=%d late=%d of=%d\n", busy, late, asked);
}

int main(void)
{
	struct sched_param param;
	cpu_set_t cpus;
	int thread, online;

	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mkdir("/proc", 0755);
	mount("proc", "/proc", "proc", 0, NULL);
	if (!freopen("/dev/console", "w", stdout))
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	start_display();
	thread = find_thread();
	if (sched_getparam(thread, &param) || sched_getaffinity(thread, sizeof(cpus), &cpus))
		end("FLIP_FAIL no thread for the screen");
	online = sysconf(_SC_NPROCESSORS_ONLN);
	if (online == 1) {
		set_priority(2);
		measure(0);
		measure(1);
		measure(BUSY);
	}
	printf("FLIP_DONE %s online=%d priority=%d cpu3=%d\n", GUEST_TAG, online, param.sched_priority, !!CPU_ISSET(3, &cpus));
	sleep(1);
	reboot(RB_AUTOBOOT);
	return 0;
}
