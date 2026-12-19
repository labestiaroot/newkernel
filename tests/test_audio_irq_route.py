"""Exercise the audio IRQ router using synthetic procfs files only."""
from __future__ import annotations

import hashlib
import re
import unittest
from contextlib import ExitStack
from pathlib import Path

if __package__:
    from .test_wave5_peripherals import POSIX, RT_AUDIO_DIR, robust_tempdir
else:
    from test_wave5_peripherals import POSIX, RT_AUDIO_DIR, robust_tempdir


class TestAudioIrqRoute(unittest.TestCase):
    # IRQ numbers are assigned at boot. Deliberately vary their order.
    AUDIO = {
        124: "2030000.ssi", 91: "2028000.ssi",
        307: "20ec000.dma-controller", 208: "202c000.ssi",
    }
    OTHER = {
        31: "2188000.ethernet", 106: "2028000.ssi-extra",
        87: "20ec000Xdma-controller", 171: "other-2030000.ssi",
    }
    REQUEST = "smp_affinity_list"
    EFFECTIVE = "effective_affinity_list"

    def setUp(self) -> None:
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.root = stack.enter_context(robust_tempdir())
        self.proc = self.root / "fake proc"
        script = RT_AUDIO_DIR / "sp16-audio-irqs"
        self.assertTrue(script.is_file(), msg=str(script))
        self.script = POSIX.to_posix(script)
        self.proc_path = POSIX.to_posix(self.proc)
        bin_dir = self.root / "bin"
        bin_dir.mkdir()
        self.env = {
            "PATH": POSIX.to_posix(bin_dir) + ":/usr/bin:/bin",
            "MOCK_FORBIDDEN": POSIX.to_posix(self.root / "forbidden.log"),
        }
        for name in ("chrt", "renice", "taskset", "sysctl"):
            stub = bin_dir / name
            stub.write_bytes(b'#!/bin/sh\necho "$0 $*" >> "$MOCK_FORBIDDEN"\nexit 1\n')
            stub.chmod(0o755)
        # IRQ 319 is available for a second registration of the same action.
        for irq in (*self.AUDIO, *self.OTHER, 319):
            (self.proc / "irq" / str(irq)).mkdir(parents=True)
            self.affinity(irq, self.REQUEST).write_bytes(b"0-2\n")
            self.affinity(irq, self.EFFECTIVE).write_bytes(b"1\n")
        (self.proc / "irq/default_smp_affinity").write_bytes(b"7\n")
        (self.proc / "sys/kernel").mkdir(parents=True)
        (self.proc / "sys/kernel/sched_rt_runtime_us").write_bytes(b"950000\n")
        self.interrupts(list(self.AUDIO.items()))

    def affinity(self, irq: int, field: str) -> Path:
        return self.proc / "irq" / str(irq) / field

    def interrupts(self, actions: list[tuple[int, str]]) -> None:
        lines = ["           CPU0       CPU1       CPU2       CPU3"]
        for irq, action in [*self.OTHER.items(), *actions]:
            lines.append(f"{irq:3d}:  10  20  0  0   GPC  2 Level     {action}")
        lines.extend(("IPI0: 0  0  0  0 Rescheduling interrupts", "Err: 0"))
        (self.proc / "interrupts").write_bytes(("\n".join(lines) + "\n").encode())

    def snapshot(self) -> dict[Path, bytes | None]:
        return {
            path: hashlib.sha256(path.read_bytes()).digest() if path.is_file() else None
            for path in self.root.rglob("*")
        }

    def route(self, *args: str, success: bool = True) -> str:
        expected = self.snapshot()
        if success and "--apply" in args:
            for irq in self.AUDIO:
                expected[self.affinity(irq, self.REQUEST)] = hashlib.sha256(b"1\n").digest()
        argv = ["sh", self.script, "--proc-root", self.proc_path, *args]
        if args == ("--apply",):
            argv = ["sh", self.script, "--apply", "--proc-root", self.proc_path]
        result = POSIX.run(
            argv,
            env_vars=self.env, cwd=self.root,
        )
        self.assertEqual(self.snapshot(), expected)
        self.assertEqual(result.returncode == 0, success, msg=result.stdout + result.stderr)
        return result.stdout

    def test_dry_run_reports_each_irq_without_writes(self) -> None:
        self.affinity(91, self.EFFECTIVE).write_bytes(b"2\n")
        mtimes = {p: p.stat().st_mtime_ns for p in self.root.rglob("*") if p.is_file()}
        lines = self.route().splitlines()
        self.assertEqual({p: p.stat().st_mtime_ns for p in mtimes}, mtimes)
        for irq, action in self.AUDIO.items():
            with self.subTest(irq=irq):
                report = [line for line in lines if action in line and re.search(rf"\b{irq}\b", line)]
                self.assertEqual(len(report), 1, msg=lines)
                self.assertRegex(report[0], r"\brequested\w*\W+0-2\b")
                self.assertRegex(report[0], rf"\beffective\w*\W+{2 if irq == 91 else 1}\b")

    def test_apply_exact_actions_in_any_order_and_repeat(self) -> None:
        for actions in (list(self.AUDIO.items()), list(reversed(self.AUDIO.items()))):
            self.interrupts(actions)
            self.affinity(91, self.REQUEST).write_bytes(b"0-1\n")
            self.affinity(307, self.REQUEST).write_bytes(b"1-2\n")
            self.route("--apply")
            mtimes = {p: p.stat().st_mtime_ns for p in self.root.rglob("*") if p.is_file()}
            self.route("--apply")
            self.assertEqual({p: p.stat().st_mtime_ns for p in mtimes}, mtimes)

    def test_reject_missing_duplicate_shared_and_ambiguous_irqs(self) -> None:
        pairs = list(self.AUDIO.items())
        for case, actions in (
            ("missing", pairs[1:]),
            ("duplicate action", [*pairs, (319, pairs[0][1])]),
            ("second registration shared", [*pairs, (319, "other, " + pairs[0][1])]),
            ("same irq twice", [(91, pairs[0][1]), *pairs[1:]]),
            ("shared first", [(124, pairs[0][1] + ", other"), *pairs[1:]]),
            ("shared last", [(124, "other, " + pairs[0][1]), *pairs[1:]]),
        ):
            with self.subTest(case=case):
                self.interrupts(actions)
                self.route("--apply", success=False)

    def test_reject_broken_affinity_files(self) -> None:
        for field in (self.REQUEST, self.EFFECTIVE):
            target = self.affinity(208, field)
            original = target.read_bytes()
            for value in (None, b"\n", b"0--2\n", b"1junk\n", b"1\n2\n", b"0-4\n",
                          b"1,1\n", b"0-2,2-3\n", b"2-1\n", b"1,\n"):
                with self.subTest(field=field, value=value):
                    if value is None:
                        target.unlink()
                    else:
                        target.write_bytes(value)
                    self.route("--apply", success=False)
            target.write_bytes(original)

    def test_no_expansion_of_existing_cpu_list(self) -> None:
        self.affinity(124, self.REQUEST).write_bytes(b"0,2\n")
        self.affinity(124, self.EFFECTIVE).write_bytes(b"0\n")
        self.route()
        self.route("--apply", success=False)

    def test_failed_effective_readback_restores_each_original_request(self) -> None:
        self.affinity(91, self.REQUEST).write_bytes(b"0-1\n")
        self.affinity(307, self.REQUEST).write_bytes(b"1-2\n")
        for irq in self.AUDIO:
            with self.subTest(irq=irq):
                target = self.affinity(irq, self.EFFECTIVE)
                target.write_bytes(b"0\n")
                self.route("--apply", success=False)
                target.write_bytes(b"1\n")

    def test_bad_arguments(self) -> None:
        for args in (("--unknown",), ("--apply", "unexpected"), ("--apply", "--apply"),
                     ("--proc-root",), ("--proc-root", self.proc_path)):
            with self.subTest(args=args):
                self.route(*args, success=False)


if __name__ == "__main__":
    unittest.main()
