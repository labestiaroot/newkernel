"""The guided hardware check app (bootmenu-app/hw-check) and the panel frames.

initramfs/djs_panel.h is compiled into a small host harness. run.sh runs under
sh and BusyBox ash on a fake /sys and /proc with a stand-in for hw-check. The
real hw-check is built for the host for its refusals. Its whole guided flow is
also built into a harness with a virtual clock and fake sound and device calls,
which shows when the outputs are unmuted. build-initramfs.sh runs with a stand-in compiler to get the
commands the image has, and run.sh runs with only those.
"""
from __future__ import annotations

import re
import struct
import tempfile
import textwrap
import unittest
from pathlib import Path

import test_wave2_loader as wave2

POSIX = wave2.POSIX
ROOT = Path(__file__).resolve().parent.parent
APP = ROOT / "bootmenu-app" / "hw-check"
INITRAMFS = ROOT / "initramfs"
UDC = "2184000.usb"

PANEL_C = r"""
#include "djs_panel.h"
#include <stdlib.h>

int main(int argc, char **argv)
{
    uint8_t frame[128];
    uint32_t words[32];
    char hex[3] = { 0 };
    unsigned int i;

    if (argc < 3)
        return 2;
    if (strcmp(argv[1], "bytes") == 0) {
        for (i = 0; i < 32; i++)
            words[i] = (uint32_t)strtoul(argv[2 + i], NULL, 16);
        djs_panel_bytes(frame, words);
    } else {
        for (i = 0; i < strlen(argv[2]) / 2; i++) {
            memcpy(hex, argv[2] + 2 * i, 2);
            frame[i] = (uint8_t)strtoul(hex, NULL, 16);
        }
        if (strcmp(argv[1], "crc") == 0) {
            printf("%04x\n", djs_panel_crc(frame, i));
            return 0;
        }
        if (strcmp(argv[1], "ok") == 0) {
            printf("%d\n", djs_panel_reply_ok(frame));
            return 0;
        }
        if (strcmp(argv[1], "words") == 0) {
            djs_panel_words(words, frame);
            for (i = 0; i < 32; i++)
                printf("%08x\n", (unsigned int)words[i]);
            return 0;
        }
        djs_panel_seal(frame);
    }
    for (i = 0; i < 128; i++)
        printf("%02x", frame[i]);
    printf("\n");
    return 0;
}
"""


def posix(path: Path) -> str:
    return POSIX.to_posix(path)


def script(path: Path, body: str) -> None:
    path.write_bytes(("#!/bin/sh\n" + textwrap.dedent(body)).encode())
    POSIX.run(["chmod", "755", posix(path)])


class TestDjsPanelFrames(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        source = Path(temp.name) / "panel.c"
        source.write_text(PANEL_C, encoding="ascii", newline="\n")
        cls.binary = posix(Path(temp.name)) + "/panel"
        built = POSIX.run(["gcc", "-std=c99", "-D_XOPEN_SOURCE=700", "-Wall", "-Wextra", "-Werror",
                           "-Wno-unused-function", "-I", posix(INITRAMFS), posix(source), "-o", cls.binary])
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)

    def call(self, *args: str) -> list[str]:
        proc = POSIX.run([self.binary, *args])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return proc.stdout.split()

    def sealed(self, first: int) -> bytearray:
        frame = bytearray((i * 7 + 3) & 0xff for i in range(128))
        frame[0] = first
        return bytearray.fromhex(self.call("seal", frame.hex())[0])

    def accepted(self, frame: bytes) -> bool:
        return self.call("ok", bytes(frame).hex()) == ["1"]

    def test_the_crc_is_x25(self) -> None:
        self.assertEqual(self.call("crc", b"123456789".hex()), ["906e"])

    def test_a_sealed_reply_is_accepted(self) -> None:
        plain = bytearray((i * 7 + 3) & 0xff for i in range(128))
        plain[0] = 0x01
        frame = self.sealed(0x01)
        self.assertEqual(frame[:124], plain[:124])
        self.assertEqual(frame[126:], plain[126:])
        crc = int(self.call("crc", frame[:124].hex())[0], 16)
        self.assertEqual(frame[124:126], crc.to_bytes(2, "little"))
        self.assertTrue(self.accepted(frame))

    def test_a_flipped_bit_is_rejected(self) -> None:
        frame = self.sealed(0x01)
        for byte, bit in ((1, 0), (60, 3), (123, 7), (124, 0), (124, 7), (125, 0), (125, 7)):
            with self.subTest(byte=byte, bit=bit):
                damaged = bytearray(frame)
                damaged[byte] ^= 1 << bit
                self.assertFalse(self.accepted(damaged))

    def test_another_first_byte_is_rejected_with_a_good_crc(self) -> None:
        for first in (0x00, 0x02, 0x81, 0xff):
            with self.subTest(first=first):
                self.assertFalse(self.accepted(self.sealed(first)))

    def test_words_are_msb_first_in_both_directions(self) -> None:
        frame = bytes(range(128, 256))
        words = [frame[i:i + 4].hex() for i in range(0, 128, 4)]
        self.assertEqual(self.call("words", frame.hex()), words)
        self.assertEqual(self.call("bytes", *words), [frame.hex()])


# Removes a gadget the way configfs allows it: the config's links first, then
# the function, and the gadget only once its folders are empty.
CONFIGFS_RMDIR = r"""
status=0
for d in "$@"; do
    case "$d" in
        */configs/c.1) [ -z "$(ls -A "$d")" ] && /bin/rmdir "$d" || status=1 ;;
        */functions/midi.usb0)
            [ -z "$(ls -A "${d%/functions/*}/configs/c.1" 2>/dev/null)" ] && /bin/rmdir "$d" || status=1 ;;
        */strings/0x409) rm -r "$d" || status=1 ;;
        */usb_gadget/*)
            [ -z "$(ls -A "$d/configs" "$d/functions" "$d/strings" | grep -v -e ':$' -e '^$')" ] &&
                [ -z "$(cat "$d/UDC" 2>/dev/null)" ] && rm -r "$d" || status=1 ;;
        *) status=1 ;;
    esac
done
exit "$status"
"""

FAKES = {
    "dmesg": 'cat "$FAKE_DMESG"\n',
    "ip": '[ -z "$FAKE_ROUTE" ] || echo "default via $FAKE_ROUTE dev eth0"\n',
    "ping": 'echo "ping $*"\necho "$FAKE_PING"\necho "ping $*" >> "$FAKE_LOG"\n',
    "dd": """
        echo "dd $*" >> "$FAKE_LOG"
        for a; do case "$a" in of=*) echo data > "${a#of=}" ;; esac; done
        """,
    "sync": "exit 0\n",
    "sleep": """
        g=$HW_CHECK_SYS/kernel/config/usb_gadget/hw-check
        echo "sleep udc=$(cat "$g/UDC") ids=$(cat "$g/idVendor"):$(cat "$g/idProduct") \\
        links=$(ls "$g/configs/c.1")" >> "$FAKE_LOG"
        """,
    "mount": """
        echo "mount $*" >> "$FAKE_LOG"
        [ -n "$FAKE_MOUNT" ] && mkdir "$HW_CHECK_SYS/kernel/config/usb_gadget"
        """,
    "rmdir": CONFIGFS_RMDIR,
}

FLOW_C = r"""
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int fake_open(const char *path, int flags, ...);
static int fake_ioctl(int fd, unsigned long request, ...);
static ssize_t fake_readlink(const char *path, char *link, size_t size);
static int fake_clock_gettime(clockid_t clock, struct timespec *ts);
static int fake_nanosleep(const struct timespec *wait, struct timespec *left);
static int fake_vsnprintf(char *line, size_t size, const char *format, va_list args);
static int fake_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                               void *(*start)(void *), void *data);

#define open(...) fake_open(__VA_ARGS__)
#define ioctl(...) fake_ioctl(__VA_ARGS__)
#define readlink(path, link, size) fake_readlink(path, link, size)
#define clock_gettime(clock, ts) fake_clock_gettime(clock, ts)
#define nanosleep(wait, left) fake_nanosleep(wait, left)
#define vsnprintf(line, size, format, args) fake_vsnprintf(line, size, format, args)
#define pthread_create(thread, attr, start, data) fake_pthread_create(thread, attr, start, data)
#define main hw_check_main
#include "hw-check.c"
#undef main
#undef vsnprintf
#undef pthread_create

#define PHONES 700
/* The fake gpiochips and the line requested from one of them. */
#define OTHER_CHIP 600
#define MUTE_CHIP 601
#define MUTE_LINE 650

/* "ok", "absent" for no such chip, or "busy" for a refused request. */
static const char *gpio_how = "ok";
static int line_value = -1, pcm_opens;

/* Which audio run goes wrong, and how. Runs are counted from 1. */
static int bad_run;
static const char *bad_how = "";
static int runs, failed_once;
static double virtual_time;
static pthread_mutex_t clock_lock = PTHREAD_MUTEX_INITIALIZER;

static void advance(double seconds)
{
    pthread_mutex_lock(&clock_lock);
    virtual_time += seconds;
    pthread_mutex_unlock(&clock_lock);
}

static int fake_clock_gettime(clockid_t clock, struct timespec *ts)
{
    (void)clock;
    pthread_mutex_lock(&clock_lock);
    ts->tv_sec = (time_t)virtual_time;
    ts->tv_nsec = (long)((virtual_time - (double)ts->tv_sec) * 1e9);
    pthread_mutex_unlock(&clock_lock);
    return 0;
}

static int fake_nanosleep(const struct timespec *wait, struct timespec *left)
{
    (void)left;
    advance((double)wait->tv_sec + (double)wait->tv_nsec / 1e9);
    return 0;
}

/* A sound card and two gpiochips, and nothing else: no screen, panel, strip or MIDI. */
static int fake_open(const char *path, int flags, ...)
{
    (void)flags;
    printf("OPEN %s\n", path);
    if (strncmp(path, "/dev/snd/pcm", 12) == 0) {
        pcm_opens++;
        return strstr(path, "D0p") ? PHONES : strstr(path, "D1p") ? PHONES + 1 : PHONES + 2;
    }
    if (strcmp(path, "/dev/gpiochip0") == 0)
        return OTHER_CHIP;
    if (strcmp(path, "/dev/gpiochip1") == 0 && strcmp(gpio_how, "absent") != 0)
        return MUTE_CHIP;
    errno = ENOENT;
    return -1;
}

static ssize_t fake_readlink(const char *path, char *link, size_t size)
{
    (void)path;
    snprintf(link, size, "card0");
    return 5;
}

static int fake_gpio(int fd, unsigned long request, void *arg)
{
    if (request == (unsigned long)GPIO_GET_CHIPINFO_IOCTL) {
        struct gpiochip_info *info = arg;

        strcpy(info->label, fd == MUTE_CHIP ? "20a8000.gpio" : "20a4000.gpio");
    } else if (request == (unsigned long)GPIO_V2_GET_LINE_IOCTL) {
        struct gpio_v2_line_request *line = arg;
        const struct gpio_v2_line_config *config = &line->config;
        int value = 0;
        unsigned int i;

        for (i = 0; i < config->num_attrs; i++)
            if (config->attrs[i].attr.id == GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES &&
                (config->attrs[i].mask & 1))
                value = (int)(config->attrs[i].attr.values & 1);
        printf("REQUEST chip=%d lines=%u offset=%u output=%d value=%d pcm=%d\n", fd,
               line->num_lines, line->offsets[0],
               config->flags == GPIO_V2_LINE_FLAG_OUTPUT, value, pcm_opens);
        if (strcmp(gpio_how, "busy") == 0) {
            errno = EBUSY;
            return -1;
        }
        line_value = value;
        line->fd = MUTE_LINE;
    } else if (request == (unsigned long)GPIO_V2_LINE_SET_VALUES_IOCTL && fd == MUTE_LINE) {
        const struct gpio_v2_line_values *values = arg;

        if (values->mask & 1) {
            line_value = (int)(values->bits & 1);
            printf("LINE %d\n", line_value);
        }
    } else {
        errno = EBADF;
        return -1;
    }
    return 0;
}

static int fake_ioctl(int fd, unsigned long request, ...)
{
    void *arg;
    struct snd_xferi *xfer;
    va_list args;
    double speed = 1.0;
    int bad = runs == bad_run;

    va_start(args, request);
    arg = va_arg(args, void *);
    va_end(args);
    if (fd == OTHER_CHIP || fd == MUTE_CHIP || fd == MUTE_LINE || fd == -1)
        return fake_gpio(fd, request, arg);
    xfer = arg;
    /* The phones stream sets the pace. The first write only fills the buffer. */
    if (fd != PHONES || request != (unsigned long)SNDRV_PCM_IOCTL_WRITEI_FRAMES || xfer->frames != PERIOD)
        return 0;
    if (bad && strcmp(bad_how, "error") == 0) {
        errno = EIO;
        return -1;
    }
    if (bad && strcmp(bad_how, "xrun") == 0 && !failed_once) {
        failed_once = 1;
        errno = EPIPE;
        return -1;
    }
    if (bad && strcmp(bad_how, "2-percent-slow") == 0)
        speed = 0.98;
    if (bad && strcmp(bad_how, "2-percent-fast") == 0)
        speed = 1.02;
    if (bad && strcmp(bad_how, "half-percent-slow") == 0)
        speed = 0.995;
    advance(PERIOD / (RATE * speed));
    return 0;
}

static int fake_vsnprintf(char *line, size_t size, const char *format, va_list args)
{
    int length = vsnprintf(line, size, format, args);

    /* Every line that goes to the screen is formatted here. */
    printf("SHOW %s\n", line);
    return length;
}

static int fake_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                               void *(*start)(void *), void *data)
{
    if (start == audio_thread) {
        const struct audio *a = data;

        runs++;
        printf("RUN %d unmuted=%d seconds=%.0f tone=%u,%u,%u,%u out2=%d\n", runs, panel.unmute,
               a->seconds, a->tone[0][0], a->tone[0][1], a->tone[1][0], a->tone[1][1], line_value);
    }
    return pthread_create(thread, attr, start, data);
}

int main(int argc, char **argv)
{
    int rc;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 6)
        return 9;
    gpio_how = argv[5];
    bad_run = atoi(argv[3]);
    bad_how = argv[4];
    {
        /* Arguments after the fifth are the names of the tests. */
        char *run[16] = { argv[0], argv[1], argv[2], "none" };
        int count = 4, i;

        for (i = 6; i < argc && count < 15; i++)
            run[count++] = argv[i];
        rc = hw_check_main(count, run);
    }
    printf("END unmuted=%d out2=%d\n", panel.unmute, line_value);
    return rc;
}
"""

# Each run as (unmuted, seconds, tones): muted, four tones, input, stability.
MUTED = ("0", "10", "0,0,0,0")
TONES = [("1", "3", "440,0,0,0"), ("1", "3", "0,440,0,0"), ("1", "3", "0,0,440,0"), ("1", "3", "0,0,0,440")]
INPUT = ("1", "10", "0,0,440,660")
STABILITY = ("0", "60", "0,0,0,0")
NO_TONES = "audio: the muted run was not clean, so no tones"
NO_MORE = "audio: that tone was not clean, so no more sound"
NO_MUTE = "audio: no control of the OUTPUT 2 mute, so no tones"
# The one request: GPIO4_IO31 as an output, muted, before any PCM is opened.
REQUEST = "REQUEST chip=601 lines=1 offset=31 output=1 value=1 pcm=0"


class TestHwCheckAudio(unittest.TestCase):
    """The real program's guided flow: when it lets sound out."""

    @classmethod
    def setUpClass(cls) -> None:
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        source = cls.root / "flow.c"
        source.write_text(FLOW_C, encoding="ascii", newline="\n")
        cls.binary = posix(cls.root) + "/flow"
        built = POSIX.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                           "-I", posix(APP), posix(source), "-o", cls.binary, "-lm", "-lpthread"])
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)

    def flow(self, bad_run: int = 0, how: str = "none", unit: str = "djs1000", gpio: str = "ok",
             tests: tuple[str, ...] = ()):
        """Run the check. Returns its audio runs, report lines and screen lines.

        OUTPUT 2's mute line has to follow the panel mute at every run and at the end.
        """
        temp = tempfile.TemporaryDirectory(dir=self.root)
        self.addCleanup(temp.cleanup)
        folder = Path(temp.name) / "report-7"
        folder.mkdir()
        proc = POSIX.run(["timeout", "60", self.binary, unit, posix(folder / "report.txt"), str(bad_run), how, gpio,
                          *tests])
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr)
        lines = proc.stdout.splitlines()
        self.requests = [line for line in lines if line.startswith("REQUEST ")]
        held = unit == "djs1000" and gpio == "ok"
        self.assertEqual(lines[-1], f"END unmuted=0 out2={1 if held else -1}", "the outputs were left open")
        runs, events = [], []
        for line in lines:
            if line.startswith("LINE "):
                events.append(line)
            elif line.startswith("RUN "):
                *run, out2 = (field.split("=")[1] for field in line.split()[2:])
                self.assertEqual(out2, str(1 - int(run[0])) if held else "-1", line)
                runs.append(tuple(run))
                events.append(f"RUN {run[0]}")
        # The line opens just before an unmuted run and closes right after it.
        opened = ["LINE 0", "RUN 1", "LINE 1"] if held else ["RUN 1"]
        expected = [event for run in runs for event in (opened if run[0] == "1" else ["RUN 0"])]
        self.assertEqual(events, expected)
        shown = [line[5:] for line in lines if line.startswith("SHOW ")]
        return runs, (folder / "report.txt").read_text().splitlines(), shown

    def questions(self, report: list[str]) -> list[str]:
        return [line.split("?")[0] for line in report if "?" in line]

    def test_a_clean_run_gets_every_tone_and_the_input_test(self) -> None:
        for bad_run, how in ((0, "none"), (1, "half-percent-slow")):
            with self.subTest(how=how):
                runs, report, _ = self.flow(bad_run, how)
                self.assertEqual(runs, [MUTED, *TONES, INPUT, STABILITY])
                self.assertEqual(self.questions(report),
                                 [f"Heard it, only {name}" for name in
                                  ("PHONES left", "PHONES right", "MASTER left", "MASTER right")]
                                 + ["Any loud pop or crackle"])
                self.assertNotIn(NO_TONES, report)
                self.assertNotIn(NO_MORE, report)

    def test_a_muted_run_that_is_not_clean_lets_no_sound_out(self) -> None:
        for how in ("xrun", "2-percent-slow", "2-percent-fast"):
            with self.subTest(how=how):
                runs, report, _ = self.flow(1, how)
                self.assertEqual(runs, [MUTED, STABILITY])
                self.assertEqual(report.count(NO_TONES), 1, report)
                self.assertEqual(self.questions(report), [])
                self.assertNotIn("== INPUT", report)

    def test_a_muted_run_that_stops_lets_no_sound_out(self) -> None:
        runs, report, _ = self.flow(1, "error")
        self.assertEqual([run for run in runs if run[0] != "0"], [], runs)
        self.assertEqual(self.questions(report), [])
        self.assertTrue(any(line.startswith("rate, muted: stopped") for line in report), report)

    def test_a_tone_that_is_not_clean_is_the_last_sound(self) -> None:
        for bad_run, how in ((2, "xrun"), (3, "error"), (4, "2-percent-slow"), (5, "2-percent-fast")):
            with self.subTest(tone=bad_run - 1, how=how):
                runs, report, _ = self.flow(bad_run, how)
                self.assertEqual(runs, [MUTED, *TONES[:bad_run - 1], STABILITY])
                self.assertEqual(report.count(NO_MORE), 1, report)
                # Only the clean tones before it were asked about.
                self.assertEqual(len(self.questions(report)), bad_run - 2, report)
                self.assertNotIn("== INPUT", report)

    def test_output_2_is_muted_before_any_audio_is_opened(self) -> None:
        self.flow()
        self.assertEqual(self.requests, [REQUEST])

    def test_without_the_output_2_mute_there_is_no_tone(self) -> None:
        for gpio, requests in (("absent", []), ("busy", [REQUEST])):
            with self.subTest(gpio=gpio):
                runs, report, _ = self.flow(gpio=gpio)
                self.assertEqual(self.requests, requests)
                self.assertEqual(runs, [MUTED, STABILITY])
                self.assertEqual(report.count(NO_MUTE), 1, report)
                self.assertEqual(self.questions(report), [])
                self.assertNotIn("== INPUT", report)

    def test_the_sp16_runs_no_tone(self) -> None:
        runs, report, _ = self.flow(unit="sp16")
        self.assertEqual(self.requests, [])
        self.assertEqual(runs, [MUTED, STABILITY])
        self.assertNotIn(NO_TONES, report)

    def test_the_last_page_names_the_report_folder(self) -> None:
        _, report, shown = self.flow()
        self.assertEqual(shown[-4:], ["Connect a computer to USB-B now.", "The unit restarts in about a minute.",
                                      "Do not cut the power before that.", "Results: report-7"])
        self.assertIn("== LAST CHECKS", report)

    def headings(self, report: list[str]) -> list[str]:
        return [line.strip("= ") for line in report if line.startswith("== ")]

    def test_no_name_and_all_run_the_same_full_check(self) -> None:
        _, report, shown = self.flow()
        for tests in (("--all",), ("audio", "--all")):
            with self.subTest(tests=tests):
                runs, again, screen = self.flow(tests=tests)
                self.assertEqual(runs, [MUTED, *TONES, INPUT, STABILITY])
                self.assertEqual(self.headings(again), self.headings(report))
                self.assertEqual(screen, shown)

    def test_audio_alone_is_everything_but_the_stability_minute(self) -> None:
        runs, report, shown = self.flow(tests=("audio",))
        self.assertEqual(runs, [MUTED, *TONES, INPUT])
        self.assertEqual(self.headings(report), ["AUDIO", "AUDIO TONES", *(
            f"{out} {side}" for out in ("PHONES", "MASTER") for side in ("left", "right")),
            "INPUT", "LAST CHECKS"])
        self.assertNotIn("Connect a computer to USB-B now.", shown)

    def test_stability_alone_never_unmutes(self) -> None:
        runs, report, _ = self.flow(tests=("stability",))
        self.assertEqual(runs, [STABILITY])
        self.assertEqual(self.headings(report), ["AUDIO", "AUDIO STABILITY", "LAST CHECKS"])
        self.assertEqual(self.questions(report), [])

    def test_audio_alone_still_gives_no_tone_after_an_unclean_muted_run(self) -> None:
        for how in ("xrun", "2-percent-slow", "error"):
            with self.subTest(how=how):
                runs, report, _ = self.flow(1, how, tests=("audio",))
                self.assertEqual(runs, [MUTED])
                self.assertEqual(self.questions(report), [])

    def test_an_unknown_name_opens_nothing(self) -> None:
        for tests in (("audoi",), ("audio", "audoi"), ("--all", "audoi")):
            with self.subTest(tests=tests):
                temp = tempfile.TemporaryDirectory(dir=self.root)
                self.addCleanup(temp.cleanup)
                report = Path(temp.name) / "report.txt"
                proc = POSIX.run(["timeout", "60", self.binary, "djs1000", posix(report), "0", "none", "ok",
                                  *tests])
                self.assertEqual(proc.returncode, 2, proc.stderr)
                self.assertIn("No test named audoi", proc.stderr)
                self.assertFalse(report.exists())
                self.assertEqual([line for line in proc.stdout.splitlines() if not line.startswith("END ")], [])


FAKE_HW_CHECK = """
    printf '%s\\n' "$@" > "$HW_SEEN"
    ls "${2%/*}" > "$HW_SEEN.files"
    [ ! -f "${2%/*}/usb.txt" ] || cp "${2%/*}/usb.txt" "$HW_SEEN.usb"
    echo "hw-check" >> "$FAKE_LOG"
    echo "fake result" >> "$2"
    [ -z "$HW_ERR" ] || echo "$HW_ERR" >&2
    exit "$HW_CODE"
    """

# What a run leaves in its report folder.
REPORT = ["dmesg-end.txt", "dmesg-start.txt", "interrupts-end.txt", "network.txt", "report.txt",
          "system.txt", "usb.txt"]


# One panel reply per "offset value" argument pair: every word is zero but that one.
# Each reply goes through the controls step and through a question.
PADS_C = r"""
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static time_t virtual_time;

static int fake_clock_gettime(clockid_t clock, struct timespec *ts)
{
    (void)clock;
    ts->tv_sec = virtual_time;
    ts->tv_nsec = 0;
    return 0;
}

/* Every pause is a whole second, so the two minute step is soon over. */
static int fake_nanosleep(const struct timespec *wait, struct timespec *left)
{
    (void)wait;
    (void)left;
    virtual_time++;
    return 0;
}

#define clock_gettime(clock, ts) fake_clock_gettime(clock, ts)
#define nanosleep(wait, left) fake_nanosleep(wait, left)
#define main hw_check_main
#include "hw-check.c"
#undef main

int main(int argc, char **argv)
{
    unsigned int offset, value;
    int i;

    panel.good = 1;
    panel.running = 1;
    for (i = 1; i + 1 < argc; i += 2) {
        offset = (unsigned int)atoi(argv[i]);
        value = (unsigned int)atoi(argv[i + 1]);
        memset(panel.reply, 0, sizeof(panel.reply));
        panel.reply[offset] = value & 0xff;
        panel.reply[offset + 1] = value >> 8;
        printf("CASE\n");
        check_controls();
        ask("Which?");
    }
    return 0;
}
"""

PADS = 16
# The panel reply's little-endian pad words, one for each pad in each block.
HIT_FORCE = 0x16
HOLD = 0x36


class TestHwCheckPads(unittest.TestCase):
    """How the real program reads the DJS-1000's pad words."""

    @classmethod
    def setUpClass(cls) -> None:
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        root = Path(temp.name)
        source = root / "pads.c"
        source.write_text(PADS_C, encoding="ascii", newline="\n")
        cls.binary = posix(root) + "/pads"
        built = POSIX.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                           "-I", posix(APP), posix(source), "-o", cls.binary, "-lm", "-lpthread"])
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)

    def read(self, words: list[tuple[int, int]]) -> list[tuple[list[tuple[int, bool]], str]]:
        """Each reply's (force, held) for every pad, and the answer it gave."""
        proc = POSIX.run(["timeout", "60", self.binary, *(str(part) for word in words for part in word)])
        self.assertEqual(proc.returncode, 0, proc.stdout[-2000:] + proc.stderr)
        found = []
        for case in proc.stdout.split("CASE\n")[1:]:
            pads = re.findall(r"^pad (\d+): force up to (\d+)(, never held)?$", case, re.M)
            self.assertEqual([int(n) for n, _force, _never in pads], list(range(PADS)), case)
            answer = re.search(r"^Which\? (.+)$", case, re.M)
            self.assertIsNotNone(answer, case)
            found.append(([(int(force), not never) for _n, force, never in pads], answer[1]))
        self.assertEqual(len(found), len(words))
        return found

    def test_a_pad_is_held_by_its_own_hold_word_above_59(self) -> None:
        for value, held in ((59, False), (60, True), (0x100, True)):
            cases = self.read([(HOLD + 2 * n, value) for n in range(PADS)])
            for n, (pads, _answer) in enumerate(cases):
                with self.subTest(pad=n, value=value):
                    self.assertEqual(pads, [(0, held and other == n) for other in range(PADS)])

    def test_a_hit_force_word_is_its_pads_force_and_not_a_hold(self) -> None:
        cases = self.read([(HIT_FORCE + 2 * n, 1000 + n) for n in range(PADS)])
        for n, (pads, answer) in enumerate(cases):
            with self.subTest(pad=n):
                self.assertEqual(pads, [(1000 + n if other == n else 0, False) for other in range(PADS)])
                self.assertEqual(answer, "no answer")

    def test_only_a_held_pad_0_or_1_answers_yes_or_no(self) -> None:
        cases = self.read([(HOLD + 2 * n, 200) for n in range(PADS)])
        self.assertEqual([answer for _pads, answer in cases], ["yes", "no"] + ["no answer"] * (PADS - 2))


class Unit:
    """The app folder, a data folder and a fake /sys and /proc."""

    def __init__(self, root: Path, shell: str) -> None:
        self.shell = shell
        self.root = root
        self.app, self.home, self.sys, self.proc, self.bin = (
            root / name for name in ("app", "home", "sys", "proc", "bin"))
        for folder in (self.app, self.home, self.sys, self.proc, self.bin):
            folder.mkdir()
        (self.app / "run.sh").write_bytes((APP / "run.sh").read_bytes())
        script(self.app / "hw-check", FAKE_HW_CHECK)
        for name, body in FAKES.items():
            script(self.bin / name, body)
        self.log = root / "log"
        self.seen = root / "seen"

    def put(self, path: str, text: str) -> None:
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(text.encode())

    def controller(self, state: str) -> None:
        self.put(f"sys/class/udc/{UDC}/state", state + "\n")
        (self.sys / "kernel" / "config" / "usb_gadget").mkdir(parents=True, exist_ok=True)

    def run(self, *args: str, **env: str):
        values = {
            "PATH": f"{posix(self.bin)}:/usr/sbin:/usr/bin:/sbin:/bin",
            "BOOTMENU_APP_DIR": posix(self.app), "BOOTMENU_UNIT": "djs1000", "HOME": posix(self.home),
            "HW_CHECK_SYS": posix(self.sys), "HW_CHECK_PROC": posix(self.proc),
            "FAKE_LOG": posix(self.log), "FAKE_DMESG": posix(self.root / "dmesg"), "FAKE_ROUTE": "",
            "FAKE_PING": "", "FAKE_MOUNT": "", "HW_SEEN": posix(self.seen), "HW_CODE": "0", "HW_ERR": "", **env,
        }
        # By path: a test's own PATH may hold a BusyBox "sh".
        argv = ["/bin/sh"]
        if self.shell == "busybox":
            # BusyBox ash prefers its own applets over PATH, so name the fakes.
            prelude = "".join(f'{fake.name}() {{ "{posix(fake)}" "$@"; }}\n'
                              for fake in sorted(self.bin.iterdir()))
            argv = ["busybox", "sh", "-c", prelude + '. "$0"']
        return POSIX.run([*argv, posix(self.app / "run.sh"), *args], env_vars=values)

    def calls(self) -> list[str]:
        return self.log.read_text().splitlines() if self.log.exists() else []

    def report(self, name: str, number: int = 1) -> str:
        return (self.home / f"report-{number}" / name).read_text()


class TestHwCheckRun(unittest.TestCase):
    SHELL = "sh"

    def fresh(self) -> Unit:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        return Unit(Path(temp.name), self.SHELL)

    def ran(self, unit: Unit, code: int = 0, **env: str) -> None:
        proc = unit.run(HW_CODE=str(code), **env)
        self.assertEqual(proc.returncode, code, proc.stdout + proc.stderr)

    def test_each_run_makes_a_new_report_and_keeps_the_others(self) -> None:
        unit = self.fresh()
        unit.put("home/report-1/report.txt", "first\n")
        unit.put("home/report-2", "a file in the way\n")
        unit.put("home/report-4/report.txt", "fourth\n")
        self.ran(unit)
        self.ran(unit)
        self.assertEqual(sorted(p.name for p in unit.home.iterdir()),
                         [f"report-{n}" for n in range(1, 6)])
        self.assertEqual(unit.report("report.txt", 1), "first\n")
        self.assertEqual((unit.home / "report-2").read_text(), "a file in the way\n")
        self.assertEqual(unit.report("report.txt", 4), "fourth\n")
        for number in (3, 5):
            self.assertEqual(sorted(p.name for p in (unit.home / f"report-{number}").iterdir()), REPORT)

    def test_without_a_data_folder_nothing_runs(self) -> None:
        unit = self.fresh()
        unit.put("blocked", "not a folder\n")
        proc = unit.run(HOME=posix(unit.root / "blocked"))
        self.assertEqual(proc.returncode, 1, proc.stderr)
        self.assertFalse(unit.seen.exists())
        self.assertEqual(unit.calls(), [])

    def test_the_program_gets_the_unit_and_report_and_its_status_is_passed_on(self) -> None:
        for board, code in (("djs1000", 0), ("sp16", 1), ("djs1000", 142)):
            with self.subTest(board=board, code=code):
                unit = self.fresh()
                self.ran(unit, code, BOOTMENU_UNIT=board)
                self.assertEqual(unit.seen.read_text().splitlines(),
                                 [board, posix(unit.home) + "/report-1/report.txt", "none"])
                self.assertEqual(unit.report("report.txt").splitlines(),
                                 ["fake result", f"hw-check ended with {code}"])
                before = (unit.root / "seen.files").read_text().split()
                for name in ("system.txt", "usb.txt", "dmesg-start.txt"):
                    self.assertIn(name, before)
                self.assertNotIn("network.txt", before)

    def test_the_network_and_usb_b_tests_wait_for_hw_check(self) -> None:
        for code in (0, 1, 139):
            with self.subTest(code=code):
                unit = self.fresh()
                unit.controller("not attached")
                unit.put("sys/class/net/eth0/statistics/rx_packets", "41\n")
                self.ran(unit, code, FAKE_ROUTE="198.51.100.1")
                calls = [c.split()[0] for c in unit.calls()]
                checked = calls.index("hw-check")
                self.assertEqual({c for c in calls[:checked]} & {"ping", "sleep", "mount"}, set())
                self.assertIn("dd", calls[:checked])
                self.assertEqual((calls[checked:].count("ping"), calls[checked:].count("sleep")), (1, 30))
                before = (unit.root / "seen.usb").read_text()
                self.assertIn("==== stick write", before)
                self.assertNotIn("usb-b", before)
                after = unit.report("usb.txt")
                self.assertTrue(after.startswith(before), after)
                self.assertIn("==== usb-b", after[len(before):])
                self.assertEqual(after.count("==== stick write"), 1)

    def test_the_din_midi_node_is_the_card_with_a_midi_port(self) -> None:
        for cards, node in (((), "none"), (("card0/pcm0p",), "none"),
                            (("card0/pcm0p", "card2/midi0"), "/dev/snd/midiC2D0"),
                            (("card1/midi0", "card2/midi0"), "/dev/snd/midiC1D0"),
                            (("card10/midi0",), "/dev/snd/midiC10D0")):
            with self.subTest(cards=cards):
                unit = self.fresh()
                unit.put("proc/asound/cards", "cards\n")
                for card in cards:
                    unit.put(f"proc/asound/{card}", "")
                self.ran(unit)
                self.assertEqual(unit.seen.read_text().splitlines()[2], node)

    def test_addresses_and_serial_numbers_are_masked_in_every_file(self) -> None:
        octets = ["02", "4a", "5b", "6c", "7d", "8e"]
        mac = ":".join(octets)
        dashed = "-".join(octets).upper()
        words = ",".join("0x" + octet for octet in octets)
        ips = ("192.0.2.17", "198.51.100.1", "203.0.113.9")
        serial = "ZZSERIAL1234"
        unit = self.fresh()
        unit.put("proc/cmdline", f"console=ttymxc0 fec.macaddr={words} ip={ips[0]} panic=10\n")
        unit.put("proc/mounts", f"{ips[2]}:/share /mnt nfs rw 0 0\n")
        unit.put("proc/interrupts", f"1: 2 {mac}\n")
        unit.put("sys/kernel/debug/devices_deferred", f"phy {mac.upper()}\n")
        unit.put("sys/bus/usb/devices/1-1/product", f"adapter {dashed} {ips[0]}\n")
        unit.put("dmesg", f"eth0: {mac} {ips[1]}\nusb 1-1: SerialNumber: {serial}\n"
                          f"Serial\t\t: {serial}\ncmdline {words}\n")
        self.ran(unit, FAKE_ROUTE=ips[1], FAKE_PING=f"64 bytes from {ips[1]}: {mac}")
        texts = {path.name: path.read_text() for path in (unit.home / "report-1").iterdir()}
        for name, text in texts.items():
            for secret in (mac, mac.upper(), dashed, words, serial, *ips):
                with self.subTest(file=name, secret=secret):
                    self.assertNotIn(secret, text)
        self.assertIn("fec.macaddr=<mac> ip=<ip> panic=10", texts["system.txt"])
        self.assertIn("adapter <mac> <ip>", texts["system.txt"])
        self.assertIn("64 bytes from <ip>: <mac>", texts["network.txt"])
        for name in ("dmesg-start.txt", "dmesg-end.txt"):
            self.assertIn("eth0: <mac> <ip>\nusb 1-1: SerialNumber: <serial>\n", texts[name])
            self.assertIn(": <serial>\ncmdline <mac>\n", texts[name])
        self.assertIn("1: 2 <mac>", texts["interrupts-end.txt"])

    def test_the_router_is_pinged_when_there_is_one(self) -> None:
        for route, pings in (("198.51.100.1", ["ping -c 10 -W 2 198.51.100.1"]), ("", [])):
            with self.subTest(route=route):
                unit = self.fresh()
                unit.put("sys/class/net/eth0/statistics/rx_packets", "41\n")
                self.ran(unit, FAKE_ROUTE=route)
                self.assertEqual([c for c in unit.calls() if c.startswith("ping ")], pings)
                text = unit.report("network.txt")
                self.assertEqual(text.count("rx_packets: 41"), 2)
                self.assertEqual("no router" in text, not route)

    def test_the_write_test_file_is_removed(self) -> None:
        unit = self.fresh()
        self.ran(unit)
        self.assertIn(f"of={posix(unit.home)}/report-1/speed.tmp", " ".join(unit.calls()))
        self.assertEqual(sorted(p.name for p in (unit.home / "report-1").iterdir()), REPORT)

    def gadgets(self, unit: Unit) -> list[str]:
        return [p.name for p in (unit.sys / "kernel" / "config" / "usb_gadget").iterdir()]

    def test_the_usb_b_midi_device_is_offered_and_removed(self) -> None:
        for state, waits in (("not attached", 30), ("configured", 0)):
            with self.subTest(state=state):
                unit = self.fresh()
                unit.controller(state)
                self.ran(unit)
                sleeps = [c for c in unit.calls() if c.startswith("sleep ")]
                self.assertEqual(sleeps, [f"sleep udc={UDC} ids=0x1d6b:0x0104 links=midi.usb0"] * waits)
                text = unit.report("usb.txt")
                self.assertIn(f"after {waits} s", text)
                self.assertIn(f"state: {state}", text)
                self.assertEqual(self.gadgets(unit), [])

    def test_a_part_that_cannot_be_made_leaves_no_gadget_behind(self) -> None:
        for part in ("strings/0x409", "configs/c.1", "functions/midi.usb0"):
            with self.subTest(part=part):
                unit = self.fresh()
                unit.controller("configured")
                script(unit.bin / "mkdir", f"""
                    status=0
                    for d; do
                        case "$d" in
                            -p) ;;
                            */{part}) echo "mkdir: cannot create $d" >&2; status=1 ;;
                            *) /bin/mkdir -p "$d" || status=1 ;;
                        esac
                    done
                    exit "$status"
                    """)
                self.ran(unit)
                self.assertIn("cannot create", unit.report("usb.txt"))
                self.assertEqual(self.gadgets(unit), [])
                self.assertTrue(unit.seen.exists())

    def test_a_refused_bind_still_removes_the_gadget(self) -> None:
        unit = self.fresh()
        unit.controller("not attached")
        # A folder in place of the UDC file makes the write fail.
        script(unit.bin / "mkdir", """
            /bin/mkdir "$@" || exit 1
            for d; do
                case "$d" in */functions/midi.usb0) /bin/mkdir "${d%/functions/*}/UDC" ;; esac
            done
            """)
        self.ran(unit)
        self.assertNotIn("after ", unit.report("usb.txt"))
        self.assertEqual([c for c in unit.calls() if c.startswith("sleep ")], [])
        self.assertEqual(self.gadgets(unit), [])

    def test_ipv6_addresses_are_masked_but_not_macs_or_clock_times(self) -> None:
        link_local = "fe80::4a5b:6cff:fe7d:8e02"
        addresses = (link_local, "2001:db8:4a5b:6c7d:8e9f:a0b1:c2d3:e4f5",
                     "2001:db8::17", "3fff:0:12::7", "fe80::1", link_local.upper(), "fd12:3456:789a::1")
        # Colons and hex digits that are not addresses: a USB HID id and two sizes.
        others = "hid-generic 0003:2B73:0028.0001: input\nubi0: 2048:6400\n"
        mac = ":".join(["02", "4a", "5b", "6c", "7d", "8e"])
        unit = self.fresh()
        unit.put("dmesg", "".join(f"eth0: inet6 {address}/64 scope\n" for address in addresses)
                 + f"rtc: 2026-12-22 12:34:56 then 23:59:59 from {mac}\n" + others)
        self.ran(unit)
        for name in ("dmesg-start.txt", "dmesg-end.txt"):
            self.assertEqual(unit.report(name).splitlines(),
                             ["eth0: inet6 <ip>/64 scope"] * len(addresses)
                             + ["rtc: 2026-12-22 12:34:56 then 23:59:59 from <mac>"] + others.splitlines())
        self.ran(unit, FAKE_ROUTE="198.51.100.1", FAKE_PING=f"64 bytes from {link_local}%eth0")
        self.assertIn("64 bytes from <ip>%eth0", unit.report("network.txt", 2))

    def test_configfs_is_mounted_when_needed(self) -> None:
        for works in (True, False):
            with self.subTest(works=works):
                unit = self.fresh()
                unit.put(f"sys/class/udc/{UDC}/state", "configured\n")
                (unit.sys / "kernel" / "config").mkdir(parents=True)
                self.ran(unit, FAKE_MOUNT="1" if works else "")
                self.assertIn(f"mount -t configfs none {posix(unit.sys)}/kernel/config", unit.calls())
                self.assertEqual("after 0 s" in unit.report("usb.txt"), works)
                if works:
                    self.assertEqual(self.gadgets(unit), [])
                self.assertTrue(unit.seen.exists())

    def test_it_goes_on_when_everything_is_missing(self) -> None:
        unit = self.fresh()
        self.ran(unit, 7)
        self.assertEqual(sorted(p.name for p in (unit.home / "report-1").iterdir()), REPORT)
        self.assertIn("no USB device controller", unit.report("usb.txt"))
        self.assertEqual(unit.seen.read_text().splitlines()[2], "none")

    def test_its_own_three_parts_run_when_chosen(self) -> None:
        every = {"stick", "network", "usb-b"}
        for args, parts in (((), every), (("--all",), every), (("audio", "midi"), set()),
                            (("stick",), {"stick"}), (("network",), {"network"}), (("usb-b",), {"usb-b"}),
                            (("audio", "usb-b", "stick"), {"stick", "usb-b"})):
            with self.subTest(args=args):
                unit = self.fresh()
                unit.controller("configured")
                unit.put("sys/class/net/eth0/statistics/rx_packets", "41\n")
                proc = unit.run(*args, FAKE_ROUTE="198.51.100.1")
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                calls = {c.split()[0] for c in unit.calls()}
                self.assertEqual(("dd" in calls, "ping" in calls), ("stick" in parts, "network" in parts))
                folder = unit.home / "report-1"
                self.assertEqual((folder / "network.txt").exists(), "network" in parts)
                usb = unit.report("usb.txt") if (folder / "usb.txt").exists() else ""
                self.assertEqual(("==== stick write" in usb, "==== usb-b" in usb),
                                 ("stick" in parts, "usb-b" in parts))
                self.assertIn("hw-check", calls)

    def test_the_names_reach_hw_check_and_its_error_is_in_the_report(self) -> None:
        unit = self.fresh()
        proc = unit.run("audio", "audoi", HW_CODE="2", HW_ERR="No test named audoi")
        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertEqual(unit.seen.read_text().splitlines()[3:], ["audio", "audoi"])
        self.assertEqual(unit.report("report.txt").splitlines(),
                         ["fake result", "No test named audoi", "hw-check ended with 2"])
        self.assertFalse((unit.home / "report-1" / "error.tmp").exists())


class TestHwCheckRunBusyBox(TestHwCheckRun):
    SHELL = "busybox"


def arm_elf() -> bytes:
    """The header of a 32-bit ARM EABI5 program, all build-initramfs.sh checks."""
    ident = b"\x7fELF" + bytes((1, 1, 1)) + bytes(9)
    return ident + struct.pack("<HHIIIIIHHHHHH", 2, 40, 1, 0, 0, 0, 0x05000000, 52, 32, 0, 40, 0, 0)


class TestHwCheckImageCommands(unittest.TestCase):
    """run.sh with no other commands than the ones the image links to BusyBox."""

    def test_the_image_has_every_command_the_check_calls(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "busybox-arm").write_bytes(arm_elf())
            script(root / "cross-gcc", """
                while [ "$1" != -o ]; do shift; done
                : > "$2"
                """)
            built = POSIX.run(["sh", posix(INITRAMFS / "build-initramfs.sh")], env_vars={
                "WORK_DIR": posix(root / "work"), "CROSS_COMPILE": posix(root) + "/cross-",
                "SP16_ARM_BUSYBOX": posix(root / "busybox-arm"), "SP16_ARM_DROPBEAR": "",
                "SP16_DROPBEAR_KEYS": "",
            })
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)

            unit = Unit(root, "sh")
            unit.controller("not attached")
            (unit.sys / "kernel" / "config" / "usb_gadget").rmdir()
            unit.put("proc/asound/card0/midi0", "")
            unit.put("sys/class/net/eth0/operstate", "up\n")
            # A command the image lacks is taken away here too, fake or not.
            linked = POSIX.run([
                "sh", "-c",
                'mkdir "$3" || exit 1\n'
                'tool=$(command -v busybox) || exit 1\n'
                'for app in "$1"/bin/* "$1"/sbin/*; do\n'
                '    [ -L "$app" ] || continue\n'
                '    name=${app##*/}\n'
                '    if [ -e "$2/$name" ]; then cp "$2/$name" "$3/$name"; else ln -s "$tool" "$3/$name"; fi\n'
                'done\n',
                "sh", posix(root / "work" / "initramfs" / "root"), posix(unit.bin), posix(root / "image"),
            ])
            self.assertEqual(linked.returncode, 0, linked.stderr)

            proc = unit.run(PATH=posix(root / "image"), FAKE_ROUTE="198.51.100.1", FAKE_MOUNT="1")
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            texts = [proc.stderr] + [path.read_text() for path in (unit.home / "report-1").iterdir()]
            self.assertNotIn("not found", "".join(texts))
            self.assertIn("ping -c 10 -W 2 198.51.100.1", unit.calls())
            self.assertEqual([c.split()[0] for c in unit.calls()].count("sleep"), 30)
            self.assertEqual(list((unit.sys / "kernel" / "config" / "usb_gadget").iterdir()), [])


class TestHwCheckProgram(unittest.TestCase):
    """The real program, up to where it would start the check."""

    @classmethod
    def setUpClass(cls) -> None:
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        built = POSIX.run(["make", "-s", "-C", posix(APP), "CC=gcc", f"BUILD_DIR={posix(cls.root)}"])
        if built.returncode:
            raise AssertionError(built.stdout + built.stderr)
        cls.binary = posix(cls.root) + "/hw-check"

    def test_wrong_arguments_print_the_usage(self) -> None:
        report = posix(self.root / "never.txt")
        for args in ((), ("djs1000",), ("djs1000", report), ("djs1000", report, "none", "more")):
            with self.subTest(args=args):
                proc = POSIX.run(["timeout", "10", self.binary, *args])
                self.assertEqual(proc.returncode, 2, proc.stderr)
                self.assertIn("Usage:", proc.stderr)
                self.assertFalse((self.root / "never.txt").exists())

    def test_a_report_that_cannot_be_written_stops_it(self) -> None:
        for report in (self.root / "missing" / "report.txt", self.root):
            with self.subTest(report=report.name):
                proc = POSIX.run(["timeout", "10", self.binary, "djs1000", posix(report), "none"])
                self.assertEqual(proc.returncode, 1, proc.stderr)
                self.assertIn(posix(report), proc.stderr)
                self.assertEqual(proc.stdout, "")


class TestHwCheckSplash(unittest.TestCase):
    def test_the_splash_tool_shows_the_apps_picture(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            binary, screen = f"{posix(root)}/splash", root / "fb"
            built = POSIX.run(["gcc", "-std=c99", "-Wall", posix(INITRAMFS / "splash" / "sp16-splash.c"),
                               "-o", binary])
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            screen.write_bytes(b"")
            proc = POSIX.run([binary, "--fb", posix(screen), "--geometry", "800x480x16",
                              posix(APP / "splash.bmp")])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            shown = screen.read_bytes()
        self.assertEqual(len(shown), 800 * 480 * 2)
        self.assertTrue(any(shown), "a black screen")


class TestHwCheckAppIni(unittest.TestCase):
    def test_the_initramfs_reader_accepts_it_and_it_names_a_program_of_the_app(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            proc = POSIX.run([
                "sh", "-c",
                '. "$1"; sp16_ini_normalize "$2" "$3" || exit 3\n'
                'for key in name kernel exe; do sp16_ini_get "$3" "$key" || exit 4; done\n'
                'sp16_valid_exe "$(sp16_ini_get "$3" exe)" || exit 5\n'
                'sp16_valid_id hw-check || exit 6\n'
                'sp16_data_dir /session hw-check "" 0',
                "sh", posix(INITRAMFS / "sp16-bootlib.sh"), posix(APP / "app.ini"),
                posix(Path(temp)) + "/ini",
            ])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        name, kernel, exe, data = proc.stdout.splitlines()
        self.assertTrue(name)
        self.assertEqual(kernel, "6.12")
        self.assertTrue((APP / exe).is_file(), exe)
        self.assertEqual(data, "/session/data/hw-check")


if __name__ == "__main__":
    unittest.main()
