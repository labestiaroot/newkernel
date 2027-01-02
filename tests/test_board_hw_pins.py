"""App-switchable board lines (PR #30): SEL_xDSF/THRU, LMT_xOFF/ON and
MIDI_PASS are set to 0 at gpiochip probe and then released to userspace
(kernel patch 0016, pioneer,release-after-init).

Executable sandbox tests: patch 0016 is applied with patch(1) to a
reconstructed pre-image (and to the real 6.12.120 gpiolib-of.c when
SP16_WORK_DIR holds the source); the board DTS is compiled with cpp + dtc and
checked as a decompiled tree when the kernel headers are present.
"""
from __future__ import annotations

import contextlib
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
KERNEL_DIR = REPO_ROOT / "kernel"
PATCHES_DIR = KERNEL_DIR / "patches"
DTS_PATH = KERNEL_DIR / "dts" / "imx6q-toraiz-sp16.dts"

HOG_PATCH = "0016-gpiolib-of-hog-release-after-init.patch"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    tmp = Path(tempfile.mkdtemp(prefix="sp16_hw_pins_"))
    try:
        yield tmp
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def run(argv: list[str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        argv,
        cwd=str(cwd) if cwd else None,
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
        timeout=120,
    )


def extract_block(text: str, header: str) -> str:
    idx = text.find(header)
    if idx < 0:
        raise AssertionError(f"DTS node not found: {header}")
    start = text.find("{", idx)
    depth = 0
    for pos in range(start, len(text)):
        if text[pos] == "{":
            depth += 1
        elif text[pos] == "}":
            depth -= 1
            if depth == 0:
                return text[start : pos + 1]
    raise AssertionError(f"Unclosed DTS node block: {header}")


def patch_preimages(patch_text: str) -> dict[str, list[str]]:
    """Rebuild each target file's pre-image from the patch hunks.

    Context and removed lines are placed at their hunk's old line numbers,
    everything else is blank filler, so patch(1) applies at the recorded
    offsets with no fuzz.
    """
    files: dict[str, list[str]] = {}
    current: str | None = None
    old_line = 0
    for line in patch_text.splitlines():
        if line.startswith("--- a/"):
            current = line[len("--- a/") :].strip()
            files.setdefault(current, [])
            continue
        if line.startswith("+++ "):
            continue
        m = re.match(r"^@@ -(\d+)(?:,\d+)? \+\d+(?:,\d+)? @@", line)
        if m and current is not None:
            old_line = int(m.group(1))
            continue
        if current is None or old_line == 0:
            continue
        if line.startswith((" ", "-")) or line == "":
            body = files[current]
            while len(body) < old_line - 1:
                body.append("")
            body.append(line[1:] if line else "")
            old_line += 1
    return files


def find_linux_src() -> Path | None:
    env_work = os.environ.get("SP16_WORK_DIR")
    candidates = []
    if env_work:
        candidates.append(Path(env_work) / "src" / "linux-6.12.120")
    candidates.append(REPO_ROOT / "work" / "src" / "linux-6.12.120")
    return next((p for p in candidates if p.is_dir()), None)


def compile_dtb(source: Path, dtb: Path) -> None:
    linux = find_linux_src()
    if linux is None or shutil.which("dtc") is None or shutil.which("cpp") is None:
        raise unittest.SkipTest("kernel headers (SP16_WORK_DIR) or dtc not available")
    imx_dts = linux / "arch" / "arm" / "boot" / "dts" / "nxp" / "imx"
    with robust_tempdir() as sandbox:
        pre = sandbox / "board.pre.dts"
        cpp = run(
            ["cpp", "-nostdinc", f"-I{linux / 'include'}", f"-I{imx_dts}", f"-I{source.parent}",
             "-undef", "-x", "assembler-with-cpp", str(source), "-o", str(pre)]
        )
        if cpp.returncode:
            raise AssertionError(cpp.stderr)
        comp = run(["dtc", "-I", "dts", "-O", "dtb", "-q", "-o", str(dtb), str(pre)])
        if comp.returncode:
            raise AssertionError(comp.stderr)


class PatchSandboxMixin:
    """Apply a series patch in a sandbox and hand back the patched files."""

    def apply_in_sandbox(self, patch_name: str) -> dict[str, str]:
        patch_path = PATCHES_DIR / patch_name
        self.assertTrue(patch_path.is_file(), f"Missing {patch_path}")  # type: ignore[attr-defined]
        series = (PATCHES_DIR / "series").read_text(encoding="utf-8").split()
        self.assertIn(patch_name, series)  # type: ignore[attr-defined]
        pre = patch_preimages(patch_path.read_text(encoding="utf-8"))
        self.assertTrue(pre, f"{patch_name}: no target files")  # type: ignore[attr-defined]
        with robust_tempdir() as sandbox:
            for rel, lines in pre.items():
                target = sandbox / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text("\n".join(lines) + "\n\n\n\n", encoding="utf-8")
            base = ["patch", "-d", str(sandbox), "-p1", "-N", "--batch", "-F0", "-i", str(patch_path)]
            dry = run(base + ["--dry-run"])
            self.assertEqual(dry.returncode, 0, msg=dry.stdout + dry.stderr)  # type: ignore[attr-defined]
            applied = run(base)
            self.assertEqual(applied.returncode, 0, msg=applied.stdout + applied.stderr)  # type: ignore[attr-defined]
            self.assertEqual(list(sandbox.rglob("*.rej")), [])  # type: ignore[attr-defined]
            again = run(base + ["--dry-run"])
            self.assertNotEqual(again.returncode, 0, "patch applied twice")  # type: ignore[attr-defined]
            return {rel: (sandbox / rel).read_text(encoding="utf-8") for rel in pre}

    def apply_to_upstream_when_present(self, patch_name: str) -> dict[str, str] | None:
        """Apply to the real 6.12.120 file(s) when SP16_WORK_DIR has the source.

        The build tree may already carry the series: every series patch that
        touches the same files is first reversed (last to first) where it is
        applied, then the series is applied forward up to ``patch_name``.
        """
        linux = find_linux_src()
        if linux is None:
            return None
        rels = list(patch_preimages((PATCHES_DIR / patch_name).read_text(encoding="utf-8")))
        if not all((linux / rel).is_file() for rel in rels):
            return None
        series = [ln.strip() for ln in (PATCHES_DIR / "series").read_text(encoding="utf-8").splitlines()
                  if ln.strip() and not ln.startswith("#")]
        related = [
            name for name in series
            if set(patch_preimages((PATCHES_DIR / name).read_text(encoding="utf-8"))) & set(rels)
        ]
        touched = sorted({
            rel for name in related
            for rel in patch_preimages((PATCHES_DIR / name).read_text(encoding="utf-8"))
        })
        if not all((linux / rel).is_file() for rel in touched):
            return None
        with robust_tempdir() as sandbox:
            for rel in touched:  # every file the related patches touch, so each applies whole
                (sandbox / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(linux / rel, sandbox / rel)

            def cmd(name: str, *extra: str) -> list[str]:
                return ["patch", "-d", str(sandbox), "-p1", "--batch", "-F0", *extra, "-i", str(PATCHES_DIR / name)]

            for name in reversed(related):
                if run(cmd(name, "-N", "--dry-run")).returncode != 0 and \
                        run(cmd(name, "-R", "--dry-run")).returncode == 0:
                    rev = run(cmd(name, "-R"))
                    self.assertEqual(rev.returncode, 0, msg=rev.stdout + rev.stderr)  # type: ignore[attr-defined]
            for name in related[: related.index(patch_name) + 1]:
                applied = run(cmd(name, "-N"))
                self.assertEqual(applied.returncode, 0, msg=name + applied.stdout + applied.stderr)  # type: ignore[attr-defined]
            self.assertEqual(list(sandbox.rglob("*.rej")), [])  # type: ignore[attr-defined]
            return {rel: (sandbox / rel).read_text(encoding="utf-8") for rel in rels}


def decode_string_list(value: str) -> list[str]:
    """Decode a decompiled DTS string-list value (dtc prints lists with empty
    entries as a byte string or as cells) into its entries."""
    value = value.strip()
    if value.startswith("["):
        raw = bytes(int(b, 16) for b in value.strip("[]").split())
    elif value.startswith("<"):
        raw = b"".join(int(c, 0).to_bytes(4, "big") for c in value.strip("<>").split())
    else:
        parts = re.findall(r'"((?:[^"\\]|\\.)*)"', value)
        raw = b"".join(p.encode().decode("unicode_escape").encode("latin-1") + b"\0" for p in parts)
    return [x.decode("ascii") for x in raw.split(b"\0")[:-1]]


class TestHogReleasePatch(PatchSandboxMixin, unittest.TestCase):
    def _assert_release(self, src: str) -> None:
        # after the hog is in place (direction and level already set)
        hog = src.find("WRITE_ONCE(desc->hog, hog);")
        rel = src.find('if (of_property_read_bool(hog, "pioneer,release-after-init")) {')
        free = src.find("gpiochip_free_own_desc(desc);", rel)
        self.assertGreater(hog, 0)
        self.assertGreater(rel, hog, "release must follow a successful hog (level already set)")
        hogged = src.find("ret = gpiod_hog(desc, name, lflags, dflags);")
        if hogged >= 0:  # full source: gpiod_hog() and its error return come first
            self.assertLess(hogged, rel)
        # the free sits inside the opt-in block only: a plain hog stays claimed
        self.assertGreater(free, rel)
        self.assertLess(free, src.find("}", rel))

    def test_0016_applies_in_sandbox_and_releases_after_hog(self) -> None:
        out = self.apply_in_sandbox(HOG_PATCH)
        self._assert_release(out["drivers/gpio/gpiolib-of.c"])
        real = self.apply_to_upstream_when_present(HOG_PATCH)
        if real is not None:
            self._assert_release(real["drivers/gpio/gpiolib-of.c"])


LINES = {
    # (compiled node, hog node, line)
    "SEL_xDSF_THRU": ("gpio@20ac000 {", "dsf-thru-init {", 5),
    "LMT_xOFF_ON": ("gpio@20ac000 {", "input-limiter-init {", 6),
    "MIDI_PASS": ("gpio@209c000 {", "midi-pass-init {", 5),
}


class TestSwitchableLinesDts(unittest.TestCase):
    def _assert_hog(self, block: str, line: int, name: str) -> None:
        self.assertIn("gpio-hog;", block)
        self.assertIn("output-low;", block)
        self.assertNotIn("output-high;", block)
        self.assertIn("pioneer,release-after-init;", block)
        self.assertIn(f'line-name = "{name}";', block)
        cells = re.search(r"gpios = <([^>]+)>;", block)
        self.assertIsNotNone(cells)
        assert cells is not None
        first = cells.group(1).split()[0]
        self.assertEqual(int(first, 0), line)
        self.assertEqual(int(cells.group(1).split()[1], 0), 0, "active high")

    def _compile_tree(self, source: Path) -> str:
        with robust_tempdir() as sandbox:
            dtb = sandbox / "board.dtb"
            compile_dtb(source, dtb)
            dec = run(["dtc", "-I", "dtb", "-O", "dts", "-q", str(dtb)])
            self.assertEqual(dec.returncode, 0, msg=dec.stderr)
            return dec.stdout

    def _assert_shared_controls(self, tree: str, *, enabled: bool) -> None:
        def cells(block: str, key: str) -> list[int]:
            match = re.search(r"^\s*" + re.escape(key) + r" = <([^>]+)>;", block, re.M)
            self.assertIsNotNone(match, f"missing {key} in {block}")
            assert match is not None
            return [int(item, 0) for item in match.group(1).split()]

        def controller(node: str, active: bool = enabled) -> str:
            block = extract_block(tree, node + " {")
            expected = "okay" if active else "disabled"
            self.assertIn(f'status = "{expected}";', block.split("{", 2)[1], node)
            return block

        memory = extract_block(tree, "memory@10000000 {")
        self.assertIn('device_type = "memory";', memory)
        self.assertEqual(cells(memory, "reg"), [0x10000000, 1024 ** 3])
        if not enabled:
            self.assertNotIn('compatible = "ramoops";', tree)

        for node, group in (("serial@21e8000", "uart2grp"), ("pwm@2084000", "pwm2grp")):
            pins = extract_block(tree, group + " {")
            self.assertEqual(cells(controller(node), "pinctrl-0"), cells(pins, "phandle"))

        i2c1 = controller("i2c@21a0000")
        self.assertEqual(cells(i2c1, "clock-frequency"), [300_000])
        self.assertEqual(cells(controller("i2c@21a4000"), "clock-frequency"), [100_000])
        if not enabled:
            self.assertNotIn("dac@10 {", i2c1)
            self.assertNotIn("sound-ak4458 {", tree)
            self.assertNotIn("codec-ak5386-dsf {", tree)
            self.assertNotIn("dsf-thru-init {", extract_block(tree, "gpio@20ac000 {"))
            self.assertNotIn("audio-clk-gate-hog {", extract_block(tree, "gpio@20b4000 {"))
            self.assertNotIn("pwm-backlight {", tree)
            self.assertNotIn("panel-cwx4352 {", tree)

        otg = controller("usb@2184000")
        host = controller("usb@2184200")
        mode = "host" if enabled else "peripheral"
        self.assertIn(f'dr_mode = "{mode}";', otg)
        self.assertIn('dr_mode = "host";', host)
        for port in (otg, host):
            self.assertEqual("vbus-supply =" in port, enabled)

        fec = controller("ethernet@2188000")
        self.assertIn('phy-mode = "rmii";', fec)
        enet = extract_block(tree, "enetgrp {")
        self.assertIn(cells(enet, "phandle")[0], cells(fec, "pinctrl-0"))
        if enabled:
            phy = extract_block(fec, "ethernet-phy@1 {")
            self.assertEqual(cells(fec, "phy-handle"), cells(phy, "phandle"))
        else:
            self.assertNotIn("phy-handle", fec)
            self.assertNotIn("ethernet-phy@1", fec)

        panel = controller("spi@2008000", active=True)
        self.assertEqual(re.findall(r"([\w-]+@[0-9a-f]+)\s*\{", panel), ["subucom@1"])
        for prop in ("dmas", "dma-names", "cs-gpios"):
            self.assertNotIn(prop + " =", panel)
        self.assertEqual(cells(panel, "pinctrl-0"), cells(extract_block(tree, "ecspi1grp {"), "phandle"))
        gpio5 = extract_block(tree, "gpio@20ac000 {")
        select = extract_block(gpio5, "ucom1-cs-hog {")
        self.assertIn("gpio-hog;", select)
        self.assertIn("output-high;", select)
        self.assertEqual(cells(select, "gpios"), [25, 0])
        pins = extract_block(tree, "ucom1cshoggrp {")
        self.assertIn(cells(pins, "phandle")[0], cells(gpio5, "pinctrl-0"))
        strip = controller("spi@2010000")
        self.assertEqual("cs-gpios =" in strip, enabled)
        for bus, device, cs, mode in ((panel, "subucom", 1, 1), (strip, "strip", 0, 3)):
            with self.subTest(device=device):
                child = extract_block(bus, f"{device}@{cs} {{")
                self.assertEqual(cells(child, "reg"), [cs])
                self.assertEqual(cells(child, "spi-max-frequency"), [1_500_000])
                self.assertEqual("spi-cpha;" in child, bool(mode & 1))
                self.assertEqual("spi-cpol;" in child, bool(mode & 2))

    def test_djs_tree_keeps_unverified_controllers_disabled(self) -> None:
        tree = self._compile_tree(DTS_PATH.with_name("imx6q-djs1000.dts"))
        self._assert_shared_controls(tree, enabled=False)
        self.assertIn('model = "Pioneer DJ DJS-1000";', tree)
        wdog1 = extract_block(tree, "watchdog@20bc000 {")
        self.assertIn('status = "okay";', wdog1)
        self.assertIn("timeout-sec = <0x3c>;", wdog1)
        self.assertNotIn("watchdog0 =", tree)
        pgc = extract_block(extract_block(tree, "gpc@20dc000 {"), "pgc {")
        self.assertIn("power-domain@0 {", pgc)
        self.assertNotIn("power-domain@1 {", pgc)
        self.assertNotIn("regulator-vddpu {", tree)
        cpus = extract_block(tree, "cpus {")
        for index in range(4):
            with self.subTest(cpu=index):
                cpu = extract_block(cpus, f"cpu@{index} {{")
                for prop in ("pu-supply", "operating-points", "fsl,soc-operating-points"):
                    self.assertNotRegex(cpu, rf"(?m)^\s*{re.escape(prop)}\s*=")
        for node in (
            "nand-controller@112000", "mmc@2198000", "serial@2020000",
            "asrc@2034000", "dma-controller@110000", "vpu@2040000",
            "watchdog@20c0000",
            "ipu@2400000", "ipu@2800000", "gpu@130000", "gpu@134000", "gpu@2204000",
        ):
            with self.subTest(node=node):
                block = extract_block(tree, node + " {")
                self.assertIn('status = "disabled";', block.split("{", 2)[1])
                if node.startswith(("gpu@", "vpu@")):
                    self.assertNotIn("power-domains =", block)

    def test_compiled_dtb_when_headers_present(self) -> None:
        tree = self._compile_tree(DTS_PATH)
        self._assert_shared_controls(tree, enabled=True)
        for name, (node, hog, line) in LINES.items():
            ctl_block = extract_block(tree, node)
            self._assert_hog(extract_block(ctl_block, hog), line, name)
            names = re.search(r"gpio-line-names = ([^;]+);", ctl_block)
            self.assertIsNotNone(names, f"{node} has no gpio-line-names")
            assert names is not None
            listed = decode_string_list(names.group(1))
            self.assertEqual(len(listed), 32)
            self.assertEqual(listed[line], name)
        # The over-current line has a name only. A hog would keep programs off it.
        gpio4 = extract_block(tree, "gpio@20a8000 {")
        names = re.search(r"gpio-line-names = ([^;]+);", gpio4)
        self.assertIsNotNone(names, "gpio4 has no gpio-line-names")
        assert names is not None
        listed = decode_string_list(names.group(1))
        self.assertEqual(len(listed), 32)
        self.assertEqual(listed[14], "USBPWR_OC")
        self.assertNotRegex(gpio4, r"gpios = <0x0?e ")

    def test_midi_thru_changes_only_the_transmit_pin(self) -> None:
        tree = self._compile_tree(DTS_PATH)
        cells = {}
        for group in ("uart2grp", "uart2thrugrp"):
            pins = re.search(r"fsl,pins = <([^>]+)>;", extract_block(tree, group + " {"))
            assert pins is not None
            words = [int(word, 0) for word in pins.group(1).split()]
            cells[group] = [words[i:i + 6] for i in range(0, len(words), 6)]
        # mux register, pad register, input register, mux mode, input value, pad
        self.assertEqual(cells["uart2grp"][0], [0x240, 0x610, 0, 4, 0, 0x1B0B1])
        self.assertEqual(cells["uart2thrugrp"][0], [0x240, 0x610, 0, 5, 0, 0x1B0B1])
        self.assertEqual(cells["uart2thrugrp"][1:], cells["uart2grp"][1:])
        uart = extract_block(tree, "serial@21e8000 {")
        self.assertIn('pinctrl-names = "default\\0thru";', uart.replace('", "', "\\0"))
        self.assertIn('compatible = "pioneer,sp16-midi-thru";', extract_block(tree, "midi-thru {"))


if __name__ == "__main__":
    unittest.main()
