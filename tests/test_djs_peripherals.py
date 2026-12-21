"""The DJS-1000 screen and touch strip, and the SP-16 wiring they share, as compiled.

The diagnostic DJS-1000 tree keeps both off. The peripherals tree turns on
IPU1, LDB, PWM2, the backlight and ECSPI3 and nothing else. Every check reads
the DTB that cpp and dtc produce, so it needs the kernel headers
(SP16_WORK_DIR).
"""
from __future__ import annotations

import re
import struct
import unittest
from pathlib import Path

if __package__:
    from .test_board_hw_pins import DTS_PATH, compile_dtb, find_linux_src, robust_tempdir
else:
    from test_board_hw_pins import DTS_PATH, compile_dtb, find_linux_src, robust_tempdir

DIAGNOSTIC = DTS_PATH.with_name("imx6q-djs1000.dts")
PERIPHERALS = DTS_PATH.with_name("imx6q-djs1000-peripherals.dts")

CCM = "clock-controller@20c4000"
GPIO_BASES = {1: 0x209C000, 2: 0x20A0000, 3: 0x20A4000, 4: 0x20A8000,
              5: 0x20AC000, 6: 0x20B0000, 7: 0x20B4000}
GPIO_MUX_MODE = 5  # ALT5 is GPIO on every i.MX6Q pad

UCOM_HOG = (5, 25, "output-high")
BACKLIGHT_HOGS = {
    (2, 11, "output-high"),
    (2, 9, "output-low"),
    (2, 10, "output-low"),
    (5, 16, "output-low"),
}
# Every GPIO the backlight needs, with the pad that carries it.
BACKLIGHT_PADS = {
    (1, 16): "MX6QDL_PAD_SD1_DAT0__GPIO1_IO16",
    (2, 9): "MX6QDL_PAD_SD4_DAT1__GPIO2_IO09",
    (2, 10): "MX6QDL_PAD_SD4_DAT2__GPIO2_IO10",
    (2, 11): "MX6QDL_PAD_SD4_DAT3__GPIO2_IO11",
    (5, 16): "MX6QDL_PAD_DISP0_DAT22__GPIO5_IO16",
}

# Touch strip pads shared by both boards, with their pad control values.
STRIP_PADS = {
    "MX6QDL_PAD_DISP0_DAT0__ECSPI3_SCLK": 0x100B1,
    "MX6QDL_PAD_DISP0_DAT1__ECSPI3_MOSI": 0x100B1,
    "MX6QDL_PAD_DISP0_DAT2__ECSPI3_MISO": 0x100B1,
    "MX6QDL_PAD_DISP0_DAT4__GPIO4_IO25": 0x1B0B0,  # strip power
    "MX6QDL_PAD_DISP0_DAT7__GPIO4_IO28": 0x1B0B0,  # strip interrupt
}
# Each board's select on DISP0_DAT3.
DJS_STRIP_SELECT = {"MX6QDL_PAD_DISP0_DAT3__ECSPI3_SS0": 0x100B1}
SP16_STRIP_SELECT = {"MX6QDL_PAD_DISP0_DAT3__GPIO4_IO24": 0x1B0B0}

# Stock LDB-WVGA.
PANEL_TIMING = {
    "clock-frequency": 33_000_000,
    "hactive": 800, "vactive": 480,
    "hback-porch": 16, "hfront-porch": 210,
    "vback-porch": 10, "vfront-porch": 22,
    "hsync-len": 30, "vsync-len": 13,
    "hsync-active": 0, "vsync-active": 0, "de-active": 1,
}


class Node:
    def __init__(self, path: str) -> None:
        self.path = path
        self.props: dict[str, bytes] = {}
        self.children: dict[str, Node] = {}

    def cells(self, name: str) -> list[int]:
        raw = self.props[name]
        return list(struct.unpack(f">{len(raw) // 4}I", raw))

    def strings(self, name: str) -> list[str]:
        return [s.decode("ascii") for s in self.props.get(name, b"").split(b"\0")[:-1]]

    def string(self, name: str) -> str:
        return self.strings(name)[0]


class Tree:
    """A flattened device tree, read straight from the DTB."""

    def __init__(self, blob: bytes) -> None:
        magic, _size, struct_off, strings_off = struct.unpack(">4I", blob[:16])
        if magic != 0xD00DFEED:
            raise AssertionError("not a DTB")
        self.nodes: dict[str, Node] = {}
        stack: list[Node] = []
        pos = struct_off
        while True:
            (token,) = struct.unpack_from(">I", blob, pos)
            pos += 4
            if token == 1:  # begin node
                end = blob.index(b"\0", pos)
                name = blob[pos:end].decode("ascii")
                pos = (end + 4) & ~3
                path = "/" if not stack else stack[-1].path.rstrip("/") + "/" + name
                node = Node(path)
                if stack:
                    stack[-1].children[name] = node
                self.nodes[path] = node
                stack.append(node)
            elif token == 2:  # end node
                stack.pop()
            elif token == 3:  # property
                length, name_off = struct.unpack_from(">II", blob, pos)
                pos += 8
                start = strings_off + name_off
                name = blob[start:blob.index(b"\0", start)].decode("ascii")
                stack[-1].props[name] = blob[pos:pos + length]
                pos = (pos + length + 3) & ~3
            elif token == 9:  # end
                break
        self.phandles = {n.cells("phandle")[0]: n for n in self.nodes.values() if "phandle" in n.props}

    def named(self, name: str) -> Node:
        found = [n for p, n in self.nodes.items() if p.rsplit("/", 1)[-1] == name]
        if len(found) != 1:
            raise AssertionError(f"expected one node {name}, found {[n.path for n in found]}")
        return found[0]

    def has(self, name: str) -> bool:
        return any(p.rsplit("/", 1)[-1] == name for p in self.nodes)

    def gpio(self, bank: int) -> Node:
        return self.named(f"gpio@{GPIO_BASES[bank]:x}")

    def bank_of(self, phandle: int) -> int:
        base = int(self.phandles[phandle].path.rsplit("@", 1)[1], 16)
        return next(bank for bank, value in GPIO_BASES.items() if value == base)

    def available(self, node: Node) -> bool:
        """Linux probes a node only when it and all its parents are enabled."""
        path = node.path
        while True:
            current = self.nodes[path]
            if "status" in current.props and current.string("status") not in ("okay", "ok"):
                return False
            if path == "/":
                return True
            path = path.rsplit("/", 1)[0] or "/"

    def hogs(self) -> list[tuple[int, int, str]]:
        found = []
        for bank in GPIO_BASES:
            for hog in self.gpio(bank).children.values():
                if "gpio-hog" not in hog.props:
                    continue
                states = [s for s in ("input", "output-low", "output-high") if s in hog.props]
                if len(states) != 1:
                    raise AssertionError(f"{hog.path}: hog states {states}")
                cells = hog.cells("gpios")
                for line, flags in zip(cells[::2], cells[1::2]):
                    if flags != 0:
                        raise AssertionError(f"{hog.path}: line {line} is not active high")
                    found.append((bank, line, states[0]))
        return sorted(found)

    def pin_groups(self, node: Node) -> list[Node]:
        """The pin groups of a node's default pinctrl state."""
        if "pinctrl-0" not in node.props:
            return []
        if node.strings("pinctrl-names")[:1] != ["default"]:
            raise AssertionError(f"{node.path}: pinctrl-0 has no default state name, so it is never applied")
        return [self.phandles[p] for p in node.cells("pinctrl-0")]

    @staticmethod
    def pins(group: Node) -> list[tuple[int, ...]]:
        cells = group.cells("fsl,pins")
        return [tuple(cells[i:i + 6]) for i in range(0, len(cells), 6)]


def header_defines(relative: str, pattern: str) -> dict[str, str]:
    linux = find_linux_src()
    assert linux is not None
    text = (linux / relative).read_text(encoding="utf-8")
    return dict(re.findall(pattern, text, re.M))


def compile_tree(source: Path) -> Tree:
    with robust_tempdir() as sandbox:
        dtb = sandbox / "board.dtb"
        compile_dtb(source, dtb)
        return Tree(dtb.read_bytes())


class CompiledTrees(unittest.TestCase):
    diagnostic: Tree
    peripherals: Tree
    sp16: Tree

    @classmethod
    def setUpClass(cls) -> None:
        cls.diagnostic = compile_tree(DIAGNOSTIC)
        cls.peripherals = compile_tree(PERIPHERALS)
        cls.sp16 = compile_tree(DTS_PATH)

    def status(self, tree: Tree, name: str) -> str:
        return tree.named(name).string("status")

    def clock_parents(self, tree: Tree) -> dict[int, int]:
        """CCM clock id to the CCM parent id it is assigned."""
        ccm = tree.named(CCM)
        if "assigned-clocks" not in ccm.props:
            return {}
        clocks = ccm.cells("assigned-clocks")
        parents = ccm.cells("assigned-clock-parents")
        ours = ccm.cells("phandle")[0]
        self.assertEqual(set(clocks[::2]) | set(parents[::2]), {ours})
        return dict(zip(clocks[1::2], parents[1::2]))

    def clock_id(self, name: str) -> int:
        defines = header_defines("include/dt-bindings/clock/imx6qdl-clock.h",
                                 r"^#define\s+(IMX6QDL_CLK_\w+)\s+(\d+)")
        return int(defines[name])


class TestDiagnosticTreeKeepsPeripheralsOff(CompiledTrees):
    def test_display_controllers_stay_disabled(self) -> None:
        tree = self.diagnostic
        for name in ("ipu@2400000", "ipu@2800000", "ldb", "pwm@2084000"):
            with self.subTest(node=name):
                self.assertEqual(self.status(tree, name), "disabled")

    def test_no_panel_backlight_or_backlight_lines(self) -> None:
        tree = self.diagnostic
        compatibles = {c for n in tree.nodes.values() for c in n.strings("compatible")}
        self.assertFalse(compatibles & {"pwm-backlight", "panel-lvds"})
        self.assertEqual(tree.hogs(), [UCOM_HOG])
        claimed = {pin[0] for n in tree.nodes.values() if tree.available(n)
                   for group in tree.pin_groups(n) for pin in tree.pins(group)}
        for line, pad in BACKLIGHT_PADS.items():
            with self.subTest(line=line):
                self.assertNotIn(pad_cells(pad)[0], claimed)

    def test_touch_strip_bus_stays_disabled(self) -> None:
        tree = self.diagnostic
        bus = tree.named("spi@2010000")
        self.assertEqual(bus.string("status"), "disabled")
        self.assertNotIn("pinctrl-0", bus.props)
        claimed = {pin[0] for n in tree.nodes.values() if tree.available(n)
                   for group in tree.pin_groups(n) for pin in tree.pins(group)}
        for pad in (*STRIP_PADS, *DJS_STRIP_SELECT):
            with self.subTest(pad=pad):
                self.assertNotIn(pad_cells(pad)[0], claimed)

    def test_no_ldb_clock_reparent(self) -> None:
        self.assertNotIn(self.clock_id("IMX6QDL_CLK_LDB_DI0_SEL"), self.clock_parents(self.diagnostic))


def pad_cells(name: str) -> tuple[int, ...]:
    """mux_reg, conf_reg, input_reg, mux_mode, input_val from the pinfunc header."""
    defines = header_defines("arch/arm/boot/dts/nxp/imx/imx6q-pinfunc.h",
                             r"^#define\s+(MX6QDL_PAD_\w+)\s+((?:0x[0-9a-fA-F]+\s*){5})")
    return tuple(int(value, 16) for value in defines[name].split())


class TestPeripheralsTree(CompiledTrees):
    def test_enables_only_the_screen_and_strip(self) -> None:
        base, shown = self.diagnostic, self.peripherals
        self.assertEqual(set(base.nodes) - set(shown.nodes), set())
        changed = {path.rsplit("/", 1)[-1] for path, node in base.nodes.items()
                   if node.props.get("status") != shown.nodes[path].props.get("status")}
        self.assertEqual(changed, {"ipu@2400000", "ldb", "lvds-channel@0", "pwm@2084000", "spi@2010000"})
        for name in ("ipu@2400000", "ldb", "lvds-channel@0", "pwm@2084000", "spi@2010000"):
            with self.subTest(node=name):
                self.assertTrue(shown.available(shown.named(name)))
        self.assertEqual(self.status(shown, "ipu@2800000"), "disabled")

    def test_backlight_pwm_and_enable_line(self) -> None:
        tree = self.peripherals
        light = tree.named("pwm-backlight")
        self.assertTrue(tree.available(light))
        self.assertEqual(light.strings("compatible"), ["pwm-backlight"])
        phandle, channel, period, flags = light.cells("pwms")
        self.assertIs(tree.phandles[phandle], tree.named("pwm@2084000"))
        self.assertEqual((channel, period, flags), (0, 3030303, 0))
        controller, line, flags = light.cells("enable-gpios")
        self.assertEqual((tree.bank_of(controller), line, flags), (1, 16, 0))
        levels = light.cells("brightness-levels")
        self.assertEqual(levels, [0, 19, 44, 91, 158, 248])
        self.assertEqual(light.cells("default-brightness-level"), [len(levels) - 1])

    def test_current_select_divider_and_updater_hogs(self) -> None:
        self.assertEqual(self.peripherals.hogs(), sorted(BACKLIGHT_HOGS | {UCOM_HOG}))

    def test_backlight_pads_are_muxed_as_gpio_by_their_users(self) -> None:
        tree = self.peripherals
        for (bank, line), pad in BACKLIGHT_PADS.items():
            owner = tree.named("pwm-backlight") if (bank, line) == (1, 16) else tree.gpio(bank)
            with self.subTest(pad=pad):
                muxed = [pin[:5] for group in tree.pin_groups(owner) for pin in tree.pins(group)]
                self.assertIn(pad_cells(pad), muxed)
                self.assertEqual(pad_cells(pad)[3], GPIO_MUX_MODE)

    def test_updater_select_stays_muxed(self) -> None:
        tree = self.peripherals
        muxed = [pin[:5] for group in tree.pin_groups(tree.gpio(5)) for pin in tree.pins(group)]
        self.assertIn(pad_cells("MX6QDL_PAD_CSI0_DAT7__GPIO5_IO25"), muxed)

    def test_no_pad_is_claimed_twice(self) -> None:
        tree = self.peripherals
        owners: dict[int, str] = {}
        for node in tree.nodes.values():
            if not tree.available(node):
                continue
            for group in tree.pin_groups(node):
                for pin in tree.pins(group):
                    self.assertNotIn(pin[0], owners,
                                     f"{group.path} on {node.path} also used by {owners.get(pin[0])}")
                    owners[pin[0]] = node.path
        self.assertIn(pad_cells("MX6QDL_PAD_SD1_DAT2__PWM2_OUT")[0], owners)

    def test_backlight_gpios_have_one_user(self) -> None:
        tree = self.peripherals
        controller, line, _flags = tree.named("pwm-backlight").cells("enable-gpios")
        lines = [(bank, hogged) for bank, hogged, _state in tree.hogs()]
        lines.append((tree.bank_of(controller), line))
        self.assertEqual(len(lines), len(set(lines)))

    def test_ldb_di0_runs_from_the_video_pll(self) -> None:
        parents = self.clock_parents(self.peripherals)
        self.assertEqual(parents.get(self.clock_id("IMX6QDL_CLK_LDB_DI0_SEL")),
                         self.clock_id("IMX6QDL_CLK_PLL5_VIDEO_DIV"))

    def test_gpu_vpu_and_pu_power_stay_off(self) -> None:
        tree = self.peripherals
        for name in ("gpu@130000", "gpu@134000", "gpu@2204000", "vpu@2040000"):
            with self.subTest(node=name):
                node = tree.named(name)
                self.assertEqual(node.string("status"), "disabled")
                self.assertNotIn("power-domains", node.props)
        self.assertFalse(tree.has("power-domain@1"))
        self.assertFalse(tree.has("regulator-vddpu"))
        for index in range(4):
            with self.subTest(cpu=index):
                props = tree.named(f"cpu@{index}").props
                for prop in ("pu-supply", "operating-points", "fsl,soc-operating-points"):
                    self.assertNotIn(prop, props)

    def test_storage_and_usb_stay_disabled(self) -> None:
        tree = self.peripherals
        storage_and_usb = [n for n in tree.nodes.values()
                           if re.search(r"/(mmc|usb|nand-controller|sata|dma-controller)@[0-9a-f]+$", n.path)]
        names = {n.path.rsplit("/", 1)[-1] for n in storage_and_usb}
        self.assertLessEqual({"mmc@2198000", "usb@2184000", "usb@2184200",
                              "nand-controller@112000", "dma-controller@110000"}, names)
        for node in storage_and_usb:
            if node.path.endswith("dma-controller@20ec000"):
                continue  # SDMA is a peripheral engine, not storage
            with self.subTest(node=node.path):
                self.assertFalse(tree.available(node))
        self.assertEqual(self.status(tree, "watchdog@20c0000"), "disabled")

    def test_only_wdog1_runs_with_a_60_second_timeout_on_every_board(self) -> None:
        for board, tree in (("sp16", self.sp16), ("djs1000", self.diagnostic),
                            ("djs1000-peripherals", self.peripherals)):
            with self.subTest(board=board):
                wdog = tree.named("watchdog@20bc000")
                self.assertTrue(tree.available(wdog))
                self.assertEqual(wdog.cells("timeout-sec"), [60])
                # The i.MX driver numbers it. No alias moves it around.
                self.assertNotIn("watchdog0", tree.nodes["/aliases"].props)

    def test_no_sp16_audio_or_front_panel_line_nodes(self) -> None:
        sp16_only = ("sound-ak4458", "sound-ak4452", "codec-ak5386-in", "codec-ak5386-dsf",
                     "dac@10", "dac@12", "dac@13", "regulator-audio-dvdd", "regulator-audio-avdd",
                     "dsf-thru-init", "input-limiter-init", "midi-pass-init",
                     "audio-clk-gate-hog", "adda-reset-hog", "ramoops@4ff00000", "midi")
        for name in sp16_only:
            with self.subTest(node=name):
                self.assertTrue(self.sp16.has(name), "the name no longer matches the SP-16 tree")
                self.assertFalse(self.peripherals.has(name))
        self.assertEqual(self.peripherals.nodes["/"].strings("compatible"), ["pioneer,djs1000", "fsl,imx6q"])


class StripBus(CompiledTrees):
    def assert_strip_child(self, tree: Tree) -> None:
        bus = tree.named("spi@2010000")
        self.assertTrue(tree.available(bus))
        self.assertEqual(list(bus.children), ["strip@0"])
        strip = bus.children["strip@0"]
        self.assertTrue(tree.available(strip))
        self.assertEqual(strip.strings("compatible"), ["rohm,dh2228fv"])
        self.assertEqual(strip.cells("reg"), [0])
        self.assertEqual(strip.cells("spi-max-frequency"), [1_500_000])
        self.assertIn("spi-cpol", strip.props)  # mode 3
        self.assertIn("spi-cpha", strip.props)
        self.assertNotIn("spi-cs-high", strip.props)

    def assert_strip_pads(self, tree: Tree, select: dict[str, int]) -> None:
        bus = tree.named("spi@2010000")
        muxed = [pin for group in tree.pin_groups(bus) for pin in tree.pins(group)]
        expected = {**STRIP_PADS, **select}
        self.assertEqual(sorted((pin[:5], pin[5]) for pin in muxed),
                         sorted((pad_cells(pad), value) for pad, value in expected.items()))


class TestTouchStrip(StripBus):
    def test_strip_is_on_native_ss0_without_dma(self) -> None:
        tree = self.peripherals
        self.assert_strip_child(tree)
        bus = tree.named("spi@2010000")
        for prop in ("cs-gpios", "dmas", "dma-names"):
            with self.subTest(prop=prop):
                self.assertNotIn(prop, bus.props)

    def test_strip_pads_are_the_default_pin_state(self) -> None:
        # Without the name Linux calls the state "0" and never applies it.
        for board, tree in (("sp16", self.sp16), ("djs1000-peripherals", self.peripherals)):
            with self.subTest(board=board):
                self.assertEqual(tree.named("spi@2010000").strings("pinctrl-names"), ["default"])

    def test_strip_pads_select_ss0_on_dat3(self) -> None:
        self.assert_strip_pads(self.peripherals, DJS_STRIP_SELECT)

    def test_strip_power_and_interrupt_are_left_to_userspace(self) -> None:
        hogged = {(bank, line) for bank, line, _state in self.peripherals.hogs()}
        self.assertFalse(hogged & {(4, 25), (4, 28)})

    def test_panel_mcu_stays_on_cs1_with_no_updater_child(self) -> None:
        tree = self.peripherals
        bus = tree.named("spi@2008000")
        self.assertTrue(tree.available(bus))
        self.assertEqual(list(bus.children), ["subucom@1"])
        self.assertEqual(bus.children["subucom@1"].cells("reg"), [1])
        for prop in ("cs-gpios", "dmas", "dma-names"):
            self.assertNotIn(prop, bus.props)

    def test_filter_bus_stays_off(self) -> None:
        tree = self.peripherals
        self.assertFalse(tree.available(tree.named("spi@2018000")))
        self.assertEqual(tree.named("spi@2018000").children, {})

    def test_sp16_strip_keeps_its_gpio_select(self) -> None:
        tree = self.sp16
        self.assert_strip_child(tree)
        controller, line, flags = tree.named("spi@2010000").cells("cs-gpios")
        self.assertEqual((tree.bank_of(controller), line, flags), (4, 24, 1))  # active low
        self.assert_strip_pads(tree, SP16_STRIP_SELECT)


class TestSharedPanel(CompiledTrees):
    def boards(self) -> list[tuple[str, Tree]]:
        return [("sp16", self.sp16), ("djs1000-peripherals", self.peripherals)]

    def timing(self, tree: Tree) -> dict[str, int]:
        node = tree.named("panel-timing")
        return {name: node.cells(name)[0] for name in node.props if name != "phandle"}

    def test_both_boards_use_the_stock_timing(self) -> None:
        for board, tree in self.boards():
            with self.subTest(board=board):
                self.assertEqual(self.timing(tree), PANEL_TIMING)

    def test_panel_is_linked_to_lvds0_and_its_backlight(self) -> None:
        for board, tree in self.boards():
            with self.subTest(board=board):
                panel = tree.named("panel-cwx4352")
                self.assertTrue(tree.available(panel))
                self.assertEqual(panel.strings("compatible"), ["panel-lvds"])
                self.assertEqual(panel.string("data-mapping"), "jeida-18")
                self.assertEqual((panel.cells("width-mm"), panel.cells("height-mm")), ([152], [91]))
                self.assertIs(tree.phandles[panel.cells("backlight")[0]], tree.named("pwm-backlight"))
                channel = tree.named("ldb").children["lvds-channel@0"]
                self.assertTrue(tree.available(channel))
                self.assertEqual(channel.string("fsl,data-mapping"), "spwg")
                self.assertEqual(channel.cells("fsl,data-width"), [18])
                out = channel.children["port@4"].children["endpoint"]
                into = panel.children["port"].children["endpoint"]
                self.assertIs(tree.phandles[out.cells("remote-endpoint")[0]], into)
                self.assertIs(tree.phandles[into.cells("remote-endpoint")[0]], out)

    def test_sp16_keeps_its_own_backlight_wiring(self) -> None:
        tree = self.sp16
        light = tree.named("pwm-backlight")
        phandle, channel, period, flags = light.cells("pwms")
        self.assertIs(tree.phandles[phandle], tree.named("pwm@2084000"))
        self.assertEqual((channel, period, flags), (0, 50000, 0))
        self.assertNotIn("enable-gpios", light.props)
        self.assertEqual(tree.pin_groups(light), [])
        self.assertEqual(light.cells("brightness-levels"), [0, 19, 44, 91, 158, 248])
        self.assertEqual(light.cells("default-brightness-level"), [5])
        self.assertEqual(self.status(tree, "pwm@2084000"), "okay")
        hogged = {(bank, line) for bank, line, _state in tree.hogs()}
        self.assertFalse(hogged & set(BACKLIGHT_PADS))


if __name__ == "__main__":
    unittest.main()
