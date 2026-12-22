"""Behaviour tests for the board images: tools/check-board-image.py and the board
match in bootmenu-app/launch-kernel.sh.

The build appends one board's device tree to the shared zImage. The checker and
the launcher both read the board from that tree, so the tests feed them images
built here and, when the kernel headers are present, the compiled board trees.
"""
from __future__ import annotations

import hashlib
import importlib.util
import shutil
import struct
import subprocess
import sys
import unittest
from pathlib import Path

import test_wave2_loader as wave2
from test_board_hw_pins import DTS_PATH, compile_dtb
from test_wave2_loader import board_image, board_tree, device_tree, robust_tempdir, snapshot_tree, zimage

CHECK = Path(__file__).resolve().parents[1] / "tools" / "check-board-image.py"
SP16, DJS = "pioneer,toraiz-sp16", "pioneer,djs1000"
SP16_IMAGE, DJS_IMAGE = "zImage-sp16-dtb", "zImage-djs1000-dtb"
DJS_PERIPHERALS_IMAGE = "zImage-djs1000-peripherals-dtb"
MAX_BYTES = 16 * 1024 * 1024
DJS_TREES = [DTS_PATH.with_name(n) for n in ("imx6q-djs1000.dts", "imx6q-djs1000-peripherals.dts")]


def checker():
    spec = importlib.util.spec_from_file_location("check_board_image", CHECK)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def compiled(source: Path) -> bytes:
    with robust_tempdir() as sandbox:
        compile_dtb(source, sandbox / "board.dtb")
        return (sandbox / "board.dtb").read_bytes()


def damaged_images(board: str) -> dict[str, bytes]:
    """Images for `board` that the checker and the launcher must both refuse."""
    good = board_image(board)
    tree = board_tree(board)
    kernel = zimage()

    def word(offset: int, value: int, order: str = "<") -> bytes:
        return good[:offset] + struct.pack(order + "I", value) + good[offset + 4:]

    return {
        "empty": b"",
        "header only": good[:47],
        "zImage magic": word(36, 0),
        "bare zImage": kernel,
        "size words reversed": word(40, len(good)),
        "size past the file": word(44, len(good) + 4),
        "size inside the header": word(44, 44),
        "cut inside the tree header": good[:len(kernel) + 39],
        "cut in the middle of the tree": good[:len(kernel) + len(tree) // 2],
        "last byte lost": good[:-1],
        "bytes after the tree": good + b"\0",
        "two trees": good + tree,
        "tree magic": word(len(kernel), 0, ">"),
        "tree size": word(len(kernel) + 4, len(tree) - 4, ">"),
        "structure offset outside the tree": word(len(kernel) + 8, len(tree) + 64, ">"),
        "strings offset outside the tree": word(len(kernel) + 12, len(tree) + 64, ">"),
    }


class TestCheckBoardImage(unittest.TestCase):
    def check(self, images: dict[str, bytes | None], ok: bool = False, order: list[str] | None = None) -> str:
        with robust_tempdir() as root:
            for name, data in images.items():
                if data is not None:
                    (root / name).write_bytes(data)
            before = snapshot_tree(root)
            proc = subprocess.run(
                [sys.executable, "-B", str(CHECK), *(str(root / n) for n in order or images)],
                cwd=root, capture_output=True, text=True, check=False,
            )
            self.assertEqual(snapshot_tree(root), before)
        self.assertNotIn("Traceback", proc.stderr)
        self.assertEqual(proc.returncode, 0 if ok else 1, proc.stdout + proc.stderr)
        return proc.stdout + proc.stderr

    def pair(self, **override: bytes | None) -> dict[str, bytes | None]:
        images = {SP16_IMAGE: board_image(SP16), DJS_IMAGE: board_image(DJS)}
        images.update({{"sp16": SP16_IMAGE, "djs": DJS_IMAGE}[k]: v for k, v in override.items()})
        return images

    def test_accepts_the_pair_in_either_order_and_one_alone(self) -> None:
        output = self.check(self.pair(), True)
        self.assertIn(f"{SP16_IMAGE} OK: {SP16}", output)
        self.assertIn(f"{DJS_IMAGE} OK: {DJS}", output)
        self.check(self.pair(), True, order=[DJS_IMAGE, SP16_IMAGE])
        self.check({DJS_IMAGE: board_image(DJS)}, True)

    def test_accepts_the_three_images_of_a_build(self) -> None:
        images = {**self.pair(), DJS_PERIPHERALS_IMAGE: board_image(DJS)}
        output = self.check(images, True)
        self.assertIn(f"{DJS_PERIPHERALS_IMAGE} OK: {DJS}", output)
        self.check(images, True, order=list(reversed(images)))
        for case, bad in (("the SP-16's tree", board_image(SP16)),
                          ("another kernel", zimage(b"\x01" * 64) + board_tree(DJS)),
                          ("cut short", board_image(DJS)[:-1])):
            with self.subTest(case):
                self.check({**images, DJS_PERIPHERALS_IMAGE: bad})

    def test_accepts_a_tree_with_no_op_tokens(self) -> None:
        tree = device_tree([("model", b"unit\0"), ("compatible", SP16.encode() + b"\0")], nops=3)
        self.check({SP16_IMAGE: zimage() + tree}, True)

    def test_refuses_the_other_boards_tree_and_swapped_names(self) -> None:
        for images in (self.pair(sp16=board_image(DJS)), self.pair(djs=board_image(SP16)),
                       self.pair(sp16=board_image(DJS), djs=board_image(SP16))):
            with self.subTest(images=[len(v) for v in images.values()]):
                self.assertIn("tree is for", self.check(images))

    def test_refuses_an_unknown_image_name_and_a_missing_file(self) -> None:
        for name in ("zImage", "zImage-sp16-dtb.old", "zimage-sp16-dtb"):
            with self.subTest(name=name):
                self.assertIn("unknown board image name", self.check({name: board_image(SP16)}))
        self.check(self.pair(djs=None))

    def test_refuses_different_kernels(self) -> None:
        other = zimage(b"\x01" * 64) + board_tree(DJS)
        self.assertIn("different kernels", self.check(self.pair(djs=other)))
        longer = zimage(bytes(68)) + board_tree(DJS)
        self.assertIn("different kernels", self.check(self.pair(djs=longer)))

    def test_refuses_a_damaged_or_truncated_image(self) -> None:
        for case, data in damaged_images(SP16).items():
            with self.subTest(case):
                self.check({SP16_IMAGE: data})

    def test_any_truncated_or_overwritten_tree_byte_is_a_clean_answer(self) -> None:
        module = checker()
        good = board_image(SP16)
        start = len(zimage())
        for length in range(len(good)):
            with self.subTest(length=length), self.assertRaises((ValueError, struct.error)):
                module.split(good[:length], SP16)
        for offset in range(start, len(good)):
            for value in (0x00, 0x01, 0x7F, 0xFF):
                data = good[:offset] + bytes([value]) + good[offset + 1:]
                with self.subTest(offset=offset, value=value):
                    try:
                        self.assertEqual(module.split(data, SP16), good[:start])
                    except (ValueError, struct.error):
                        pass

    def test_refuses_a_tree_whose_root_names_no_board(self) -> None:
        named = [("compatible", SP16.encode() + b"\0")]
        for case, tree in {
            "no compatible": device_tree([("model", b"unit\0")]),
            "only a child has one": device_tree([("model", b"unit\0")], named),
        }.items():
            with self.subTest(case):
                self.assertIn("names no board", self.check({SP16_IMAGE: zimage() + tree}))
        second = device_tree([("compatible", b"fsl,imx6q\0" + SP16.encode() + b"\0")])
        self.assertIn("tree is for fsl,imx6q", self.check({SP16_IMAGE: zimage() + second}))

    def test_size_limit_is_the_loaders_16_mib(self) -> None:
        spare = MAX_BYTES - len(board_image(SP16))
        full = zimage(bytes(64 + spare)) + board_tree(SP16)
        self.assertEqual(len(full), MAX_BYTES)
        self.check({SP16_IMAGE: full}, True)
        over = zimage(bytes(65 + spare)) + board_tree(SP16)
        self.assertIn("16 MiB", self.check({SP16_IMAGE: over}))

    def test_accepts_the_compiled_board_trees(self) -> None:
        sp16 = zimage() + compiled(DTS_PATH)
        self.check({SP16_IMAGE: sp16, **{name: zimage() + compiled(source)
                    for name, source in zip((DJS_IMAGE, DJS_PERIPHERALS_IMAGE), DJS_TREES)}}, True)
        for source in DJS_TREES:
            with self.subTest(source.name):
                djs = zimage() + compiled(source)
                self.check({SP16_IMAGE: sp16, DJS_IMAGE: djs}, True)
                self.check({SP16_IMAGE: djs, DJS_IMAGE: sp16})


class TestLauncherBoardMatch(unittest.TestCase):
    """The launcher refuses an image built for the other unit before any change."""

    UNITS = {
        "sp16": (SP16_IMAGE, "3.0.101-2790-gc248ed7", SP16, DJS),
        "djs1000": (DJS_IMAGE, wave2.TestWave2LaunchKernelSandbox.DJS_RELEASE, DJS, SP16),
    }

    def setUp(self) -> None:
        self.box = wave2.TestWave2LaunchKernelSandbox()

    def sandbox(self, root: Path, unit: str) -> tuple[dict[str, Path], Path]:
        paths, payload = self.unit_sandbox(root, unit)
        if not shutil.which("hexdump"):
            # The CI container has no hexdump of its own.
            if not shutil.which("busybox"):
                self.fail("the launcher needs hexdump and this host has neither hexdump nor BusyBox")
            self.use_busybox(paths, ("hexdump",))
        return paths, payload

    def unit_sandbox(self, root: Path, unit: str) -> tuple[dict[str, Path], Path]:
        if unit == "sp16":
            paths = self.box._create_sandbox(root / "disk")
            paths["log"] = paths["log"].rename(root / "calls.log")
            return paths, paths["app"]
        paths = self.box._djs_sandbox(root)
        return paths, paths["app"] / "djs1000"

    def install(self, payload: Path, name: str, data: bytes) -> None:
        """Put an image in the bundle with a manifest that agrees with it."""
        (payload / name).write_bytes(data)
        (payload / "SHA256SUMS.txt").write_bytes("".join(
            f"{hashlib.sha256(f.read_bytes()).hexdigest()}  {f.name}\n"
            for f in sorted(payload.iterdir()) if f.is_file() and f.name != "SHA256SUMS.txt"
        ).encode())

    def run_unit(self, paths: dict[str, Path], unit: str, args: list[str], **kwargs):
        paths["log"].write_bytes(b"")
        disk = paths["app"].parent
        before = snapshot_tree(disk), sorted(disk.rglob("*"))
        kwargs.setdefault("image_name", "")
        proc, calls = self.box._run_launch(paths, unit=unit, uname_r=self.UNITS[unit][1], args=args, **kwargs)
        self.assertEqual((snapshot_tree(disk), sorted(disk.rglob("*"))), before)
        self.assertFalse(paths["stage"].exists())
        return proc, calls

    def use_busybox(self, paths: dict[str, Path],
                    tools: tuple[str, ...] = ("awk", "dd", "hexdump", "tail", "wc")) -> None:
        """Run the board check with BusyBox's tools, as the units do."""
        for tool in tools:
            shim = paths["bin"] / tool
            shim.write_bytes(f'#!/bin/sh\nexec busybox {tool} "$@"\n'.encode())
            shim.chmod(0o755)

    def assert_refused(self, unit: str, data: bytes, args: list[str], busybox: bool = False) -> None:
        name, _, board, _ = self.UNITS[unit]
        with robust_tempdir() as root:
            paths, payload = self.sandbox(root, unit)
            if busybox:
                self.use_busybox(paths)
            self.install(payload, name, data)
            proc, calls = self.run_unit(paths, unit, args)
        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertIn(f"{name} was not built for this unit ({board})", proc.stderr)
        self.assertEqual(calls, ["uname -r"])

    def test_refuses_the_other_units_image(self) -> None:
        for unit, args in (("sp16", []), ("sp16", ["--preflight-only"]),
                           ("djs1000", ["--preflight-only"])):
            other = self.UNITS[unit][3]
            with self.subTest(unit=unit, args=args):
                self.assert_refused(unit, board_image(other), args)

    def test_refuses_an_image_that_names_no_unit(self) -> None:
        for unit, (_, _, board, _) in self.UNITS.items():
            for label, data in (("no tree", zimage()), ("shortened name", board_image(board[:-1])),
                                ("empty", b"")):
                with self.subTest(unit=unit, image=label):
                    self.assert_refused(unit, data, ["--preflight-only"])

    def assert_both_units_refuse(self, images, busybox: bool) -> None:
        for unit, args in (("sp16", []), ("djs1000", ["--preflight-only"])):
            _, _, board, other = self.UNITS[unit]
            for case, data in images(board, other).items():
                with self.subTest(unit=unit, image=case):
                    self.assert_refused(unit, data, args, busybox)

    @staticmethod
    def two_trees(board: str, other: str) -> dict[str, bytes]:
        return {
            "own tree then the other": board_image(board) + board_tree(other),
            "other tree then own": board_image(other) + board_tree(board),
        }

    @staticmethod
    def name_outside_the_root_compatible(board: str, other: str) -> dict[str, bytes]:
        """The other board's image that also carries this board's name."""
        named = [("compatible", board.encode() + b"\0")]
        root = [("compatible", other.encode() + b"\0fsl,imx6q\0")]
        second = [("compatible", other.encode() + b"\0" + board.encode() + b"\0")]
        return {
            "in the kernel": zimage(board.encode() + b"\0") + board_tree(other),
            "in a child node": zimage() + device_tree(root, named),
            "only a child is compatible": zimage() + device_tree([("model", b"unit\0")], named),
            "in another root property": zimage() + device_tree([("model", board.encode() + b"\0"), *root]),
            "second root compatible": zimage() + device_tree(second),
        }

    @classmethod
    def damaged(cls, board: str, other: str) -> dict[str, bytes]:
        return damaged_images(board)

    def test_refuses_a_second_appended_tree(self) -> None:
        self.assert_both_units_refuse(self.two_trees, busybox=False)

    def test_refuses_the_units_name_outside_the_root_compatible(self) -> None:
        self.assert_both_units_refuse(self.name_outside_the_root_compatible, busybox=False)

    def test_refuses_a_damaged_or_truncated_tree(self) -> None:
        self.assert_both_units_refuse(self.damaged, busybox=False)

    @unittest.skipUnless(shutil.which("busybox"), "needs BusyBox")
    def test_busybox_tools_refuse_the_same_images(self) -> None:
        for images in (self.two_trees, self.name_outside_the_root_compatible, self.damaged):
            self.assert_both_units_refuse(images, busybox=True)

    def assert_accepts_built_trees(self, busybox: bool) -> None:
        for unit, (name, _, board, _) in self.UNITS.items():
            own = [("compatible", board.encode() + b"\0fsl,imx6q\0")]
            for case, data in {
                "no-op tokens": zimage() + device_tree(own, nops=3),
                "properties before compatible": zimage() + device_tree([("model", b"odd\0"), *own]),
                "child node": zimage() + device_tree(own, [("compatible", b"other,part\0")]),
                "nonzero start word": zimage(start=0x01020304) + board_tree(board),
                "size words past one byte": zimage(bytes(70001)) + board_tree(board),
            }.items():
                with self.subTest(unit=unit, image=case), robust_tempdir() as root:
                    paths, payload = self.sandbox(root, unit)
                    if busybox:
                        self.use_busybox(paths)
                    self.install(payload, name, data)
                    proc, _ = self.run_unit(paths, unit, ["--preflight-only"])
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_accepts_built_trees(self) -> None:
        self.assert_accepts_built_trees(busybox=False)

    @unittest.skipUnless(shutil.which("busybox"), "needs BusyBox")
    def test_accepts_built_trees_with_busybox_tools(self) -> None:
        self.assert_accepts_built_trees(busybox=True)

    def test_refuses_the_djs_image_chosen_by_name_on_an_sp16(self) -> None:
        with robust_tempdir() as root:
            paths, payload = self.sandbox(root, "sp16")
            self.install(payload, DJS_IMAGE, board_image(DJS))
            proc, calls = self.run_unit(paths, "sp16", [], image_name=DJS_IMAGE)
        self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
        self.assertIn("was not built for this unit", proc.stderr)
        self.assertEqual(calls, ["uname -r"])

    def test_a_plain_djs_launch_says_it_cannot_start_and_changes_nothing(self) -> None:
        for label, overrides in (("plain", {}), ("approval in the environment", {"DJS_LAUNCH_APPROVED": "1"}),
                                 ("uname skip", {"SP16_SKIP_UNAME_CHECK": "1"})):
            with self.subTest(label), robust_tempdir() as root:
                paths, _ = self.sandbox(root, "djs1000")
                proc, calls = self.run_unit(paths, "djs1000", [], overrides=overrides)
                self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                self.assertIn("Linux 6.12 cannot be started on a DJS-1000 yet. Nothing was changed.",
                              proc.stderr)
                self.assertEqual(calls, [])

    def test_a_refused_djs_check_keeps_its_own_message(self) -> None:
        with robust_tempdir() as root:
            paths, _ = self.sandbox(root, "djs1000")
            proc, _ = self.run_unit(paths, "djs1000", ["--preflight-only"],
                                    overrides={"SP16_SKIP_UNAME_CHECK": "1"})
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertNotIn("cannot be started", proc.stderr)
        self.assertIn("DJS accepts no overrides", proc.stderr)

    def assert_compiled_match(self, busybox: bool) -> None:
        sp16 = zimage() + compiled(DTS_PATH)
        cases = [("sp16", sp16, True)]
        for source in DJS_TREES:
            djs = zimage() + compiled(source)
            cases += [("djs1000", djs, True), ("sp16", djs, False), ("djs1000", sp16, False)]
        for unit, data, ok in cases:
            with self.subTest(unit=unit, ok=ok, size=len(data)), robust_tempdir() as root:
                paths, payload = self.sandbox(root, unit)
                if busybox:
                    self.use_busybox(paths)
                self.install(payload, self.UNITS[unit][0], data)
                proc, _ = self.run_unit(paths, unit, ["--preflight-only"])
                self.assertEqual(proc.returncode, 0 if ok else 2, proc.stdout + proc.stderr)

    def test_matches_the_compiled_board_trees(self) -> None:
        self.assert_compiled_match(busybox=False)

    @unittest.skipUnless(shutil.which("busybox"), "needs BusyBox")
    def test_matches_the_compiled_board_trees_with_busybox_tools(self) -> None:
        self.assert_compiled_match(busybox=True)


if __name__ == "__main__":
    unittest.main()
