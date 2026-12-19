"""Run the SP-16 timer collector and window CLI on synthetic procfs only."""
from __future__ import annotations

import unittest
from contextlib import ExitStack
from uuid import UUID

if __package__:
    from .test_wave5_peripherals import POSIX, REPO_ROOT, RT_AUDIO_DIR, robust_tempdir, snapshot_tree
else:
    from test_wave5_peripherals import POSIX, REPO_ROOT, RT_AUDIO_DIR, robust_tempdir, snapshot_tree


class TestTimerWindow(unittest.TestCase):
    BOOT = str(UUID(int=1, version=4))

    def setUp(self) -> None:
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.root = stack.enter_context(robust_tempdir())
        self.proc = self.root / "proc"
        (self.proc / "sys/kernel/random").mkdir(parents=True)
        (self.proc / "sys/kernel/random/boot_id").write_bytes(f"{self.BOOT}\n".encode())
        self.collect = ["sh", POSIX.to_posix(RT_AUDIO_DIR / "sp16-timer-snapshot"), POSIX.to_posix(self.root)]
        self.compare = [
            "python3", "-B", POSIX.to_posix(REPO_ROOT / "tools/timer-window.py"),
            POSIX.to_posix(self.root / "before"), POSIX.to_posix(self.root / "after"),
        ]

    def invoke(self, command: list[str], rc: int) -> str:
        before = snapshot_tree(self.root), set(self.root.rglob("*"))
        result = POSIX.run(command, cwd=self.root)
        self.assertEqual((snapshot_tree(self.root), set(self.root.rglob("*"))), before)
        self.assertEqual(result.returncode, rc, msg=result.stdout + result.stderr)
        return result.stdout

    def capture(self, uptime: str, rows: dict[int, tuple[int, int, int, int]]) -> str:
        (self.proc / "uptime").write_bytes(f"{uptime} 3.20\n".encode())
        timer_list = ["Timer List Version: v0.9", "now at 123456789 nsecs"]
        for cpu, (events, retries, hangs, maximum) in rows.items():
            timer_list.extend((
                f"cpu: {cpu}", " clock 0:", "  .resolution: 1 nsecs",
                f"  .nr_events      : {events}", f"  .nr_retries     : {retries}",
                f"  .nr_hangs       : {hangs}", f"  .max_hang_time  : {maximum}", "",
            ))
        (self.proc / "timer_list").write_bytes(("\n".join(timer_list) + "\n").encode())
        text = self.invoke(self.collect, 0)
        fields = [line.split() for line in text.splitlines()]
        self.assertEqual(fields[:2], [["boot", self.BOOT], ["uptime", uptime]])
        self.assertCountEqual(fields[2:], [["cpu", str(n), *map(str, counts)] for n, counts in rows.items()])
        return text

    def window(self, before: str, after: str, rc: int) -> str:
        (self.root / "before").write_bytes(before.encode())
        (self.root / "after").write_bytes(after.encode())
        report = self.invoke(self.compare, rc)
        if rc == 2:
            self.assertEqual(report, "", "Incomplete windows must not report partial results")
        return report

    def test_retries_and_existing_peak_are_not_new_hangs(self) -> None:
        for cpus in ((0,), (0, 3), (0, 1, 2, 3)):
            with self.subTest(cpus=cpus):
                start = {n: (500 + n, 3, 1, 85000 + n) for n in cpus}
                end = {n: (700 + n, 6, 1, 85000 + n) for n in reversed(cpus)}
                before = self.capture("10.25", start)
                report = self.window(before, self.capture("15.75", end), 0)
                self.assertEqual(report.splitlines()[-1], "New hrtimer hangs 0")
                self.assertNotIn("(new peak)", report)
                self.assertNotIn("(unchanged peak)", report)
                # A shorter hang increments nr_hangs without moving the all-time peak.
                n = cpus[-1]
                end[n] = (700 + n, 6, 2, 85000 + n)
                report = self.window(before, self.capture("15.75", end), 1)
                self.assertEqual(report.count("(unchanged peak)"), 1)
                self.assertEqual(report.splitlines()[-1], "New hrtimer hangs 1")

    def test_first_hang_sets_a_peak(self) -> None:
        before = self.capture("99.50", {0: (5, 0, 0, 0)})
        after = self.capture("100.25", {0: (75, 3, 1, 43000)})
        report = self.window(before, after, 1)
        self.assertIn("43000 ns (new peak)", report)

    def test_per_cpu_peaks_and_inclusive_retry_limits(self) -> None:
        before = self.capture("10.25", {n: (100, 10, 1, 60000) for n in range(4)})
        after = self.capture("15.75", {
            3: (105, 16, 3, 60000),  # Two hangs, minimum retries.
            2: (104, 20, 3, 75000),  # Two hangs, maximum retries.
            1: (104, 18, 1, 60000),  # Maximum retries without hanging.
            0: (101, 13, 2, 61000),  # Every event hung.
        })
        report = self.window(before, after, 1)
        self.assertEqual([" ".join(line.split()) for line in report.splitlines()], [
            "Window 5.50 s",
            "CPU 0 events +1 retries +3 hangs +1 boot peak 61000 ns (new peak)",
            "CPU 1 events +4 retries +8 hangs +0 boot peak 60000 ns",
            "CPU 2 events +4 retries +10 hangs +2 boot peak 75000 ns (new peak)",
            "CPU 3 events +5 retries +6 hangs +2 boot peak 60000 ns (unchanged peak)",
            "New hrtimer hangs 5",
        ])

    def test_inconsistent_last_cpu_discards_a_valid_first_hang(self) -> None:
        before = self.capture("10.25", {0: (100, 10, 1, 60000), 3: (500, 90, 5, 80000)})
        # Absolute counts remain plausible. Only the window deltas are inconsistent.
        for case, events, retries, hangs in (
            ("fewer than three retries per hang", 4, 5, 2),
            ("more than two retries per event plus hangs", 4, 10, 1),
            ("more hangs than events", 1, 6, 2),
            ("retry without an event", 0, 1, 0),
        ):
            with self.subTest(case=case):
                after = self.capture("15.75", {
                    0: (101, 13, 2, 61000),
                    3: (500 + events, 90 + retries, 5 + hangs, 80000),
                })
                self.window(before, after, 2)

    def test_collector_rejects_partial_or_duplicate_cpu_fields(self) -> None:
        self.capture("10.25", {0: (5, 0, 0, 0), 2: (90, 3, 1, 63000)})
        timer_list = self.proc / "timer_list"
        lines = timer_list.read_bytes().splitlines(keepends=True)
        # Corrupt the second CPU. Even the complete first row must not leak.
        for field in (b".nr_events", b".nr_retries", b".nr_hangs", b".max_hang_time"):
            index = max(i for i, line in enumerate(lines) if field in line)
            for copies in (0, 2):
                with self.subTest(field=field, copies=copies):
                    damaged = lines[:index] + [lines[index]] * copies + lines[index + 1:]
                    timer_list.write_bytes(b"".join(damaged))
                    self.assertEqual(self.invoke(self.collect, 2), "")

    def test_kernel_counter_widths(self) -> None:
        before = self.capture("10.25", {0: (4294967294, 65535, 65535, 4294967295)})
        # Events and peak are u32. Retries and hangs are u16.
        limits = [4294967295, 65535, 65535, 4294967295]
        self.window(before, self.capture("15.75", {0: tuple(limits)}), 0)
        for index, field in enumerate(("events", "retries", "hangs", "peak")):
            with self.subTest(field=field):
                counters = limits.copy()
                counters[index] += 1
                row = " ".join(map(str, counters))
                # Equal counters isolate width validation from the delta checks.
                self.window(f"boot {self.BOOT}\nuptime 10.25\ncpu 0 {row}\n",
                            f"boot {self.BOOT}\nuptime 15.75\ncpu 0 {row}\n", 2)

    def test_invalid_windows_are_incomplete(self) -> None:
        header = f"boot {self.BOOT}\nuptime 10.25\n"
        later = f"boot {self.BOOT}\nuptime 15.75\n"
        row = "cpu 0 100 4 1 85000\n"
        for case, invalid in (
            ("missing boot", "uptime 15.75\n" + row),
            ("boot change", later.replace(self.BOOT, str(UUID(int=2, version=4))) + row),
            ("equal time", header + row),
            ("reverse time", later.replace("15.75", "9.25") + row),
            ("invalid time", later.replace("15.75", "nan") + row),
            ("missing cpu", later),
            ("added cpu", later + row + "cpu 3 7 0 0 0\n"),
            ("changed cpu", later + "cpu 2 100 4 1 85000\n"),
            ("duplicate cpu", later + row + row),
            ("short row", later + "cpu 0 101 5 1\n"),
            ("bad count", later + "cpu 0 101 bad 1 85000\n"),
            ("extra field", later + "cpu 0 101 5 1 85000 2\n"),
            ("event reset", later + "cpu 0 99 5 1 85000\n"),
            ("retry reset", later + "cpu 0 101 3 1 85000\n"),
            ("hang reset", later + "cpu 0 101 5 0 0\n"),
            ("peak change without new hang", later + "cpu 0 101 5 1 85001\n"),
        ):
            with self.subTest(case=case):
                self.window(header + row, invalid, 2)

        self.window(header + "cpu 0 4294967295 4 1 85000\n", later + row, 2)
        # Invalid on both sides, so a CPU-set mismatch cannot mask bad IDs.
        for cpu in (-1, 4):
            with self.subTest(cpu=cpu):
                invalid = f"cpu {cpu} 100 4 1 85000\n"
                self.window(header + invalid, later + invalid, 2)


if __name__ == "__main__":
    unittest.main()
