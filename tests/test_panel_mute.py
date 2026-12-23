"""Run bootmenu-app/panel-mute/panel-mute.c against a scripted panel driver.

The real program is compiled for the host. Its ioctl and read calls are wrapped
at link time, so no panel and no character device is needed.
"""
from __future__ import annotations

import shutil
import tempfile
import unittest
from pathlib import Path

import test_wave2_loader as wave2

SOURCE = wave2.BOOTMENU_APP_DIR / "panel-mute" / "panel-mute.c"

# The fake behaves like the stock driver with its timer running. read() always
# returns the last frame received, and only poll() tells that a new one arrived.
# PANEL_SCRIPT holds one character per poll: - nothing new, G a valid reply, C a
# bad CRC, W another reply type, S a short read, E an error without new data.
# PANEL_OLD is the frame already received before the program started. Once the
# script runs out the panel stays silent. PANEL_FAIL names the ioctl that fails
# and PANEL_LINK=running reports a link that is already set up as wanted.
FAKE_C = r"""
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>

static void note(const char *line)
{
    FILE *log = fopen(getenv("PANEL_LOG"), "a");

    fprintf(log, "%s\n", line);
    fclose(log);
}

static uint16_t crc(const uint8_t *frame)
{
    uint16_t value = 0xffff;
    int i, bit;

    for (i = 0; i < 124; i++) {
        value ^= frame[i];
        for (bit = 0; bit < 8; bit++)
            value = value >> 1 ^ (value & 1 ? 0x8408 : 0);
    }
    return value ^ 0xffff;
}

static int failing(const char *name)
{
    const char *fail = getenv("PANEL_FAIL");

    if (!fail || strcmp(fail, name))
        return 0;
    errno = EIO;
    return 1;
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    static const char *const names[] = {
        "message", "timer", "interval", "bits", "bytes", "5", "6", "7", "8", "endian"
    };
    const char *link = getenv("PANEL_LINK");
    int running = link && !strcmp(link, "running");
    unsigned int nr = _IOC_NR(request);
    char line[400], name[32];
    va_list args;
    void *value;
    int i;

    (void)fd;
    va_start(args, request);
    value = va_arg(args, void *);
    va_end(args);
    if (_IOC_TYPE(request) != 'p' || nr > 9) {
        note("UNKNOWN");
        return -1;
    }
    if (_IOC_DIR(request) == _IOC_READ) {
        snprintf(name, sizeof(name), "get-%s", names[nr]);
        note(name);
        if (failing(name))
            return -1;
        if (nr == 1)
            *(uint8_t *)value = running;
        else if (nr == 2)
            *(uint32_t *)value = running ? 2 : 0;
        else if (nr == 3)
            *(uint16_t *)value = running ? 32 : 8;
        else
            *(uint32_t *)value = running ? 128 : 0;
        return 0;
    }
    if (nr == 0) {
        struct { uint8_t multi_id, reserved, part_id, part_num; uint32_t bytes; uint64_t tx; } transfer;
        const uint8_t *frame;

        memcpy(&transfer, value, sizeof(transfer));
        frame = (const uint8_t *)(uintptr_t)transfer.tx;
        snprintf(line, sizeof(line), "message %u %u %u %u %u ", transfer.multi_id, transfer.reserved,
                 transfer.part_id, transfer.part_num, (unsigned int)transfer.bytes);
        for (i = 0; i < 128; i++)
            snprintf(line + strlen(line), 3, "%02x", frame[i]);
        note(line);
        return failing("message") ? -1 : 128;
    }
    i = nr == 2 || nr == 4 ? (int)*(uint32_t *)value
        : nr == 3 ? (int)*(uint16_t *)value : (int)*(uint8_t *)value;
    snprintf(line, sizeof(line), "%s=%d", names[nr], i);
    note(line);
    return failing(line) || failing(names[nr]) ? -1 : 0;
}

static char cached;
static int fresh;

static char last_frame(void)
{
    const char *old = getenv("PANEL_OLD");

    return cached ? cached : old ? old[0] : 0;
}

int __wrap_poll(struct pollfd *fds, nfds_t count, int timeout)
{
    static size_t at;
    const char *script = getenv("PANEL_SCRIPT");
    char kind = script && at < strlen(script) ? script[at++] : '-';

    if (count != 1 || timeout != 0)
        note("BLOCKING");
    fds->revents = 0;
    if (kind == 'E') {
        fds->revents = POLLERR;
        return 1;
    }
    if (kind != '-') {
        cached = kind;
        fresh = 1;
    }
    if (fresh)
        fds->revents = fds->events & POLLIN;
    return fds->revents ? 1 : 0;
}

ssize_t __wrap_read(int fd, void *buffer, size_t size)
{
    uint8_t *reply = buffer;
    char kind = last_frame();
    uint16_t sum;

    (void)fd;
    if (!kind || size != 128) {
        errno = EAGAIN;
        return -1;
    }
    fresh = 0;
    memset(reply, 0, size);
    reply[0] = kind == 'W' ? 0x02 : 0x01;
    sum = crc(reply) ^ (kind == 'C' ? 1 : 0);
    reply[124] = sum & 0xff;
    reply[125] = sum >> 8;
    return kind == 'S' ? 64 : 128;
}
"""


def x25(data: bytes) -> int:
    value = 0xFFFF
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = value >> 1 ^ (0x8408 if value & 1 else 0)
    return value ^ 0xFFFF


def request(*fields: tuple[int, int]) -> bytes:
    """A 128-byte panel request: the given bytes plus the CRC over the first 124."""
    frame = bytearray(128)
    for offset, value in fields:
        frame[offset] = value
    frame[124:126] = x25(bytes(frame[:124])).to_bytes(2, "little")
    return bytes(frame)


def build(directory: Path) -> Path:
    """Compile the real helper with the scripted panel linked in."""
    fake = directory / "fake_panel.c"
    fake.write_text(FAKE_C, encoding="ascii", newline="\n")
    binary = directory / "panel-mute-host"
    posix = wave2.POSIX.to_posix
    built = wave2.POSIX.run(
        ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", posix(SOURCE), posix(fake),
         "-Wl,--wrap=ioctl", "-Wl,--wrap=poll", "-Wl,--wrap=read", "-o", posix(binary)],
        cwd=directory,
    )
    if built.returncode:
        raise AssertionError(built.stdout + built.stderr)
    return binary


SETUP = ["timer=0", "bits=32", "bytes=128", "interval=2"]


class TestPanelMute(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.sandbox = Path(tempfile.mkdtemp(prefix="sp16_panel_mute_"))
        cls.addClassCleanup(shutil.rmtree, cls.sandbox, ignore_errors=True)
        cls.binary = build(cls.sandbox)

    def run_helper(self, frame: bytes, script: str = "-GGGG", *, fail: str = "", link: str = "",
                   old: str = "",
                   device: str = "panel", args: list[str] | None = None):
        """Run one request and return the exit code, the driver calls and the messages."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "panel").write_bytes(b"")
            (root / "request").write_bytes(frame)
            posix = wave2.POSIX.to_posix
            command = [posix(self.binary), *([posix(root / device)] if args is None else args)]
            proc = wave2.POSIX.run(
                ["sh", "-c", 'request=$1; shift; exec "$@" <"$request"', "sh",
                 posix(root / "request"), *command],
                env_vars={"PANEL_LOG": posix(root / "log"), "PANEL_SCRIPT": script,
                          "PANEL_FAIL": fail, "PANEL_LINK": link, "PANEL_OLD": old},
                cwd=root,
            )
            log = root / "log"
            calls = log.read_text(encoding="ascii").splitlines() if log.exists() else []
            # The helper only talks to the device. It leaves no files behind.
            self.assertEqual((root / "panel").read_bytes(), b"")
            self.assertEqual({p.name for p in root.iterdir()} - {"log"}, {"panel", "request"})
            return proc.returncode, calls, proc.stderr

    FRAME = request((0, 0x02), (108, 0x01), (109, 0x04))

    def test_three_valid_replies_succeed_after_one_exact_message(self) -> None:
        code, calls, errors = self.run_helper(self.FRAME)
        self.assertEqual((code, errors), (0, ""))
        message = "message 0 0 0 1 128 " + self.FRAME.hex()
        setup = [c for c in calls if not c.startswith("get-")]
        self.assertEqual(setup, SETUP + ["endian=1", message, "timer=1"])
        self.assertNotIn("UNKNOWN", calls)

    def test_running_link_is_not_set_up_again(self) -> None:
        code, calls, errors = self.run_helper(self.FRAME, link="running")
        self.assertEqual(code, 0, errors)
        self.assertEqual([c for c in calls if not c.startswith("get-")],
                         ["endian=1", "message 0 0 0 1 128 " + self.FRAME.hex()])

    def test_damaged_requests_are_refused_without_touching_the_device(self) -> None:
        damaged = bytearray(self.FRAME)
        damaged[5] ^= 1
        wrong_crc = bytearray(self.FRAME)
        wrong_crc[125] ^= 0x80
        for name, frame in {
            "empty": b"",
            "short": self.FRAME[:127],
            "long": self.FRAME + b"\0",
            "changed body": bytes(damaged),
            "changed CRC": bytes(wrong_crc),
        }.items():
            with self.subTest(name):
                # A device that is missing proves that it is never opened.
                code, calls, errors = self.run_helper(frame, device="missing")
                self.assertEqual((code, calls), (2, []), errors)
                self.assertIn("incomplete or damaged request", errors)

    def test_wrong_argument_count_is_refused(self) -> None:
        for args in ([], ["panel", "panel"]):
            with self.subTest(args=args):
                code, calls, errors = self.run_helper(self.FRAME, args=args)
                self.assertEqual((code, calls), (2, []))
                self.assertIn("usage", errors)

    def test_device_that_cannot_be_opened_fails(self) -> None:
        code, calls, errors = self.run_helper(self.FRAME, device="missing")
        self.assertEqual((code, calls), (1, []))
        self.assertIn("missing", errors)

    def test_replies_that_prove_the_link_runs(self) -> None:
        for name, script, old, expected in (
            ("the first new frame is not counted", "-GGGG", "", 0),
            ("three new frames in total", "-GGG", "", 1),
            # One already waiting is read away, and the next one is not counted.
            ("a frame was waiting", "GGGGG", "G", 0),
            ("a frame was waiting and three follow", "GGGG", "G", 1),
            ("junk between valid replies", "-GCWSGCG-G", "", 0),
            ("only one frame is skipped", "-CGGG", "", 0),
            ("bad CRC", "-" + "C" * 8, "", 1),
            ("other reply type", "-" + "W" * 8, "", 1),
            ("short reads", "-" + "S" * 8, "", 1),
            ("silence", "", "", 1),
            ("an old valid frame stays readable", "", "G", 1),
            ("an old frame after too few new ones", "-GGG", "G", 1),
            ("errors without new data", "E" * 8, "G", 1),
            ("frames within the second", "-" * 200 + "GGGG", "", 0),
            ("frames after the second", "-" * 700 + "GGGG", "", 1),
        ):
            with self.subTest(name):
                code, calls, errors = self.run_helper(self.FRAME, script, old=old)
                self.assertEqual(code, expected, errors)
                self.assertNotIn("BLOCKING", calls)
                if expected:
                    self.assertIn("the panel does not answer", errors)

    def test_any_refused_setting_or_message_fails(self) -> None:
        for fail in ("timer=0", "bits", "bytes", "interval", "endian", "message", "timer=1"):
            with self.subTest(fail=fail):
                code, calls, errors = self.run_helper(self.FRAME, fail=fail)
                self.assertEqual(code, 1, errors)
                self.assertIn("panel link", errors)
                sent = any(c.startswith("message ") for c in calls)
                self.assertEqual(sent, fail in ("message", "timer=1"))

    def test_unreadable_link_settings_lead_to_a_fresh_setup(self) -> None:
        for fail in ("get-timer", "get-bits", "get-bytes", "get-interval"):
            with self.subTest(fail=fail):
                code, calls, errors = self.run_helper(self.FRAME, link="running", fail=fail)
                self.assertEqual(code, 0, errors)
                self.assertEqual([c for c in calls if not c.startswith("get-")][:4], SETUP)


if __name__ == "__main__":
    unittest.main()
