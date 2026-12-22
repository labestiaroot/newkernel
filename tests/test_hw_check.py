"""The guided hardware check app (bootmenu-app/hw-check) and the panel frames.

initramfs/djs_panel.h is compiled into a small host harness. run.sh runs under
sh and BusyBox ash on a fake /sys and /proc with a stand-in for hw-check. The
real hw-check is built for the host, but only its refusals are run: the guided
flow takes minutes. build-initramfs.sh runs with a stand-in compiler to get the
commands the image has, and run.sh runs with only those.
"""
from __future__ import annotations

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

FAKE_HW_CHECK = """
    printf '%s\\n' "$@" > "$HW_SEEN"
    ls "${2%/*}" > "$HW_SEEN.files"
    echo "fake result" >> "$2"
    exit "$HW_CODE"
    """

# What a run leaves in its report folder.
REPORT = ["dmesg-end.txt", "dmesg-start.txt", "interrupts-end.txt", "network.txt", "report.txt",
          "system.txt", "usb.txt"]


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

    def run(self, **env: str):
        values = {
            "PATH": f"{posix(self.bin)}:/usr/sbin:/usr/bin:/sbin:/bin",
            "BOOTMENU_APP_DIR": posix(self.app), "BOOTMENU_UNIT": "djs1000", "HOME": posix(self.home),
            "HW_CHECK_SYS": posix(self.sys), "HW_CHECK_PROC": posix(self.proc),
            "FAKE_LOG": posix(self.log), "FAKE_DMESG": posix(self.root / "dmesg"), "FAKE_ROUTE": "",
            "FAKE_PING": "", "FAKE_MOUNT": "", "HW_SEEN": posix(self.seen), "HW_CODE": "0", **env,
        }
        # By path: a test's own PATH may hold a BusyBox "sh".
        argv = ["/bin/sh"]
        if self.shell == "busybox":
            # BusyBox ash prefers its own applets over PATH, so name the fakes.
            prelude = "".join(f'{fake.name}() {{ "{posix(fake)}" "$@"; }}\n'
                              for fake in sorted(self.bin.iterdir()))
            argv = ["busybox", "sh", "-c", prelude + '. "$0"']
        return POSIX.run([*argv, posix(self.app / "run.sh")], env_vars=values)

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
                for name in ("system.txt", "network.txt", "usb.txt", "dmesg-start.txt"):
                    self.assertIn(name, before)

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
        for state, waits in (("not attached", 15), ("configured", 0)):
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
            self.assertEqual([c.split()[0] for c in unit.calls()].count("sleep"), 15)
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
