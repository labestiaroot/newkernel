"""The DJS-1000 screen, GPU, touch strip, audio, Ethernet, USB and DIN MIDI, and the SP-16 wiring they share.

The diagnostic DJS-1000 tree keeps them off. The peripherals tree turns on
the GPU cores, IPU1, LDB, PWM2, the backlight, ECSPI3, I2C1, the AUDMUX, SSI2, SSI3, FEC,
UART2, I2C2, USB H1 and USB OTG and nothing else. Every check reads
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
    from .test_config_dynticks import resolve_kconfig
else:
    from test_board_hw_pins import DTS_PATH, compile_dtb, find_linux_src, robust_tempdir
    from test_config_dynticks import resolve_kconfig

DIAGNOSTIC = DTS_PATH.with_name("imx6q-djs1000.dts")
PERIPHERALS = DTS_PATH.with_name("imx6q-djs1000-peripherals.dts")

CCM = "clock-controller@20c4000"
GPIO_BASES = {1: 0x209C000, 2: 0x20A0000, 3: 0x20A4000, 4: 0x20A8000,
              5: 0x20AC000, 6: 0x20B0000, 7: 0x20B4000}
GPIO_MUX_MODE = 5  # ALT5 is GPIO on every i.MX6Q pad

UCOM_HOG = (5, 25, "output-high")
# Holds the switch behind FEC out of reset.
ENET_HOG = (2, 14, "output-high")
ENET_RESET_PAD = "MX6QDL_PAD_SD4_DAT6__GPIO2_IO14"
ENET_REF_PAD = "MX6QDL_PAD_GPIO_16__ENET_REF_CLK"
RMII_PADS = [f"MX6QDL_PAD_ENET_{name}" for name in (
    "MDIO__ENET_MDIO", "MDC__ENET_MDC", "RXD0__ENET_RX_DATA0", "RXD1__ENET_RX_DATA1",
    "CRS_DV__ENET_RX_EN", "RX_ER__ENET_RX_ER", "TXD0__ENET_TX_DATA0", "TXD1__ENET_TX_DATA1",
    "TX_EN__ENET_TX_EN")]
FEC = "ethernet@2188000"
UART2 = "serial@21e8000"
UART2_PADS = {
    "MX6QDL_PAD_GPIO_7__UART2_TX_DATA": 0x1B0B1,
    "MX6QDL_PAD_GPIO_8__UART2_RX_DATA": 0x1B0B1,
}
MIDI_HOG = (1, 5, "output-low")
MIDI_PASS_PAD = "MX6QDL_PAD_GPIO_5__GPIO1_IO05"
USB_OTG, USB_H1 = "usb@2184000", "usb@2184200"
GPUS = ("gpu@130000", "gpu@134000", "gpu@2204000")
VPU = "vpu@2040000"
EMMC = "mmc@2198000"
I2C2 = "i2c@21a4000"
USB_A_PADS = ("MX6QDL_PAD_GPIO_0__GPIO1_IO00", "MX6QDL_PAD_GPIO_3__GPIO1_IO03")
USB_HUB_RESET_PAD = "MX6QDL_PAD_DI0_DISP_CLK__GPIO4_IO16"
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

# Converter reset, input limiter and audio clock enable.
AUDIO_HOGS = {
    (4, 30, "output-high"),
    (5, 6, "output-low"),
    (7, 12, "output-high"),
}
AUDIO_GPIO_PADS = {
    4: "MX6QDL_PAD_DISP0_DAT9__GPIO4_IO30",
    5: "MX6QDL_PAD_DISP0_DAT12__GPIO5_IO06",
    7: "MX6QDL_PAD_GPIO_17__GPIO7_IO12",
}
# AUD5 and AUD6 pads with their pad control values, shared by both boards.
AUDIO_PADS = {
    "MX6QDL_PAD_DISP0_DAT16__AUD5_TXC": 0x130B0,
    "MX6QDL_PAD_DISP0_DAT17__AUD5_TXD": 0x110B0,
    "MX6QDL_PAD_DISP0_DAT18__AUD5_TXFS": 0x130B0,
    "MX6QDL_PAD_DISP0_DAT19__AUD5_RXD": 0x130B0,
    "MX6QDL_PAD_DI0_PIN15__AUD6_TXC": 0x130B0,
    "MX6QDL_PAD_DI0_PIN2__AUD6_TXD": 0x110B0,
    "MX6QDL_PAD_DI0_PIN3__AUD6_TXFS": 0x130B0,
    "MX6QDL_PAD_DI0_PIN4__AUD6_RXD": 0x130B0,
}
AUD4_PADS = {
    "MX6QDL_PAD_DISP0_DAT20__AUD4_TXC": 0x130B0,
    "MX6QDL_PAD_DISP0_DAT21__AUD4_TXD": 0x110B0,
    "MX6QDL_PAD_DISP0_DAT22__AUD4_TXFS": 0x130B0,
    "MX6QDL_PAD_DISP0_DAT23__AUD4_RXD": 0x130B0,
}
DSF_SELECT_PAD = "MX6QDL_PAD_DISP0_DAT11__GPIO5_IO05"
# OUTPUT 2's mute and source switch on the DJS-1000: hog node to
# bank, line, boot level, line name, pad and pad control value.
OUT2_LINES = {
    "out2-mute-init": (4, 31, "output-low", "OUT2_MUTE", "MX6QDL_PAD_DISP0_DAT10__GPIO4_IO31", 0x130B0),
    "out2-sel-init": (5, 5, "output-high", "OUT2_SEL", DSF_SELECT_PAD, 0x1B0B0),
}

SSI1, SSI2, SSI3 = "ssi@2028000", "ssi@202c000", "ssi@2030000"
AUDMUX = "audmux@21d8000"
I2C1 = "i2c@21a0000"
# AUDMUX port numbers as the registers count them, from zero.
SSI2_PORT, AUD5_PORT, AUD6_PORT, SSI3_PORT = 1, 4, 5, 6
PTCR_SYN = 1 << 11
SAMPLE_RATE = 44_100
BITS_PER_FRAME = 64  # two 32-bit slots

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


# Properties that hold phandles, with the property of the target that says how
# many argument cells follow each one. None means there are none.
REFERENCES = {"clocks": "#clock-cells", "power-domains": "#power-domain-cells",
              "resets": "#reset-cells", "pinctrl-0": None, "interrupt-parent": None}


def resolved(tree: Tree, node: Node) -> dict[str, dict[str, object]]:
    """A node and everything under it, with each phandle replaced by its target's path.

    Phandle numbers differ between trees, so raw bytes cannot be compared.
    """
    props: dict[str, object] = {}
    for name, raw in node.props.items():
        if name == "phandle":
            continue
        if name not in REFERENCES and not name.endswith("-supply"):
            props[name] = raw
            continue
        cells, values, index = node.cells(name), [], 0
        while index < len(cells):
            target = tree.phandles[cells[index]]
            size = REFERENCES.get(name)
            count = target.cells(size)[0] if size else 0
            values.append((target.path, tuple(cells[index + 1:index + 1 + count])))
            index += 1 + count
        props[name] = values
    found = {node.path: props}
    for child in node.children.values():
        found.update(resolved(tree, child))
    return found


class TestSharedPartsMatchTheSp16(CompiledTrees):
    def power(self, tree: Tree) -> dict[str, object]:
        pmic = tree.named("pfuze100@8")
        anatop = {n.string("regulator-name"): resolved(tree, n) for n in tree.nodes.values()
                  if "fsl,anatop-regulator" in n.strings("compatible")}
        return {
            "pmic": resolved(tree, pmic),
            "pmic pins": [resolved(tree, group) for group in tree.pin_groups(pmic)],
            "anatop": anatop,
            "core supplies": {
                (index, prop): resolved(tree, cpu)[cpu.path].get(prop)
                for index in range(4)
                for cpu in [tree.named(f"cpu@{index}")]
                for prop in ("arm-supply", "soc-supply")
            },
            "gpc": resolved(tree, tree.named("gpc@20dc000")),
            "gpus": {name: resolved(tree, tree.named(name)) for name in GPUS},
        }

    def storage(self, tree: Tree) -> dict[str, object]:
        emmc = tree.named(EMMC)
        return {
            "emmc": resolved(tree, emmc),
            "emmc pins": [resolved(tree, group) for group in tree.pin_groups(emmc)],
            "emmc supply": resolved(tree, tree.named("regulator-emmc-3v3")),
        }

    def test_the_internal_storage_its_pins_and_supply_are_the_same(self) -> None:
        sp16, djs = self.storage(self.sp16), self.storage(self.peripherals)
        for part in sp16:
            with self.subTest(part=part):
                self.assertEqual(djs[part], sp16[part])
        for tree in (self.sp16, self.peripherals):
            emmc = tree.named(EMMC)
            self.assertTrue(tree.available(emmc))
            self.assertEqual(len(tree.pin_groups(emmc)), 1)
            self.assertTrue(tree.pins(tree.pin_groups(emmc)[0]))
            self.assertEqual(tree.phandles[emmc.cells("vmmc-supply")[0]], tree.named("regulator-emmc-3v3"))

    def test_rails_supplies_pu_gating_and_gpu_nodes_are_the_same(self) -> None:
        sp16, djs = self.power(self.sp16), self.power(self.peripherals)
        for part in sp16:
            with self.subTest(part=part):
                self.assertEqual(djs[part], sp16[part])
        # Guard against two trees that agree only because both lack a part.
        for tree in (self.sp16, self.peripherals):
            for name in (I2C2, "pfuze100@8", "power-domain@1", *GPUS):
                with self.subTest(node=name):
                    self.assertTrue(tree.available(tree.named(name)))
            self.assertEqual(len(tree.named("regulators").children), 15)
            self.assertIn("vddpu", djs["anatop"])
            self.assertIn("pioneer,stock-gating", tree.named("power-domain@1").props)
        self.assertNotIn(None, sp16["core supplies"].values())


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

    def test_audio_stays_off(self) -> None:
        tree = self.diagnostic
        for name in (I2C1, AUDMUX, SSI1, SSI2, SSI3):
            with self.subTest(node=name):
                self.assertFalse(tree.available(tree.named(name)))
        for name in ("sound-ak4452", "codec-ak5386-in", "dac@12", "dac@13"):
            with self.subTest(node=name):
                self.assertFalse(tree.has(name))
        self.assertNotIn(self.clock_id("IMX6QDL_CLK_SSI2_SEL"), self.clock_parents(tree))

    def test_gpu_and_pu_power_stay_off(self) -> None:
        tree = self.diagnostic
        for name in (*GPUS, VPU):
            with self.subTest(node=name):
                node = tree.named(name)
                self.assertEqual(node.string("status"), "disabled")
                self.assertNotIn("power-domains", node.props)
        self.assertFalse(tree.has("power-domain@1"))
        self.assertFalse(tree.has("regulator-vddpu"))

    def test_internal_storage_stays_off(self) -> None:
        tree = self.diagnostic
        controllers = [n for p, n in tree.nodes.items() if re.search(r"/mmc@[0-9a-f]+$", p)]
        self.assertIn(tree.named(EMMC), controllers)
        for node in controllers:
            with self.subTest(node=node.path):
                self.assertFalse(tree.available(node))
        self.assertNotIn("vmmc-supply", tree.named(EMMC).props)
        self.assertFalse(tree.has("regulator-emmc-3v3"))

    def test_no_ldb_clock_reparent(self) -> None:
        self.assertNotIn(self.clock_id("IMX6QDL_CLK_LDB_DI0_SEL"), self.clock_parents(self.diagnostic))


def pad_cells(name: str) -> tuple[int, ...]:
    """mux_reg, conf_reg, input_reg, mux_mode, input_val from the pinfunc header."""
    defines = header_defines("arch/arm/boot/dts/nxp/imx/imx6q-pinfunc.h",
                             r"^#define\s+(MX6QDL_PAD_\w+)\s+((?:0x[0-9a-fA-F]+\s*){5})")
    return tuple(int(value, 16) for value in defines[name].split())


class TestPeripheralsTree(CompiledTrees):
    def test_enables_only_the_listed_controllers(self) -> None:
        base, shown = self.diagnostic, self.peripherals
        self.assertEqual(set(base.nodes) - set(shown.nodes), set())
        changed = {path.rsplit("/", 1)[-1] for path, node in base.nodes.items()
                   if node.props.get("status") != shown.nodes[path].props.get("status")}
        enabled = {"ipu@2400000", "ldb", "lvds-channel@0", "pwm@2084000", "spi@2010000",
                   I2C1, AUDMUX, SSI2, SSI3, FEC, UART2, I2C2, USB_H1, USB_OTG, *GPUS, EMMC}
        self.assertEqual(changed, enabled)
        for name in sorted(enabled):
            with self.subTest(node=name):
                self.assertTrue(shown.available(shown.named(name)))
        for name in ("ipu@2800000", SSI1):
            self.assertEqual(self.status(shown, name), "disabled")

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

    def test_gpio_hogs_are_backlight_audio_updater_switch_reset_and_midi_gate(self) -> None:
        out2 = {line[:3] for line in OUT2_LINES.values()}
        self.assertEqual(self.peripherals.hogs(),
                         sorted(BACKLIGHT_HOGS | AUDIO_HOGS | out2 | {UCOM_HOG, ENET_HOG, MIDI_HOG}))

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

    def test_vpu_stays_off_and_cpu_operating_points_stay_deleted(self) -> None:
        tree = self.peripherals
        vpu = tree.named(VPU)
        self.assertEqual(vpu.string("status"), "disabled")
        self.assertNotIn("power-domains", vpu.props)
        for index in range(4):
            with self.subTest(cpu=index):
                props = tree.named(f"cpu@{index}").props
                for prop in ("pu-supply", "operating-points", "fsl,soc-operating-points"):
                    self.assertNotIn(prop, props)

    def test_of_storage_and_usb_only_the_emmc_and_two_ports_are_on(self) -> None:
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
                self.assertEqual(tree.available(node), node.path.rsplit("/", 1)[-1] in (EMMC, USB_OTG, USB_H1))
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

    def test_every_pin_state_is_named_default(self) -> None:
        # The SP-16's MIDI port has a second state, which only the midi-thru node selects.
        uart = self.sp16.phandles[self.sp16.named("midi-thru").cells("pioneer,uart")[0]].path
        more = {("sp16", uart): ["default", "thru"]}
        for board, tree in (("sp16", self.sp16), ("djs1000-peripherals", self.peripherals)):
            for node in tree.nodes.values():
                if "pinctrl-0" in node.props:
                    with self.subTest(board=board, node=node.path):
                        names = more.get((board, node.path), ["default"])
                        self.assertEqual(node.strings("pinctrl-names"), names)
                        states = [p for p in node.props if re.fullmatch(r"pinctrl-\d+", p)]
                        self.assertEqual(sorted(states), [f"pinctrl-{i}" for i in range(len(names))])

    def test_no_sp16_only_audio_or_front_panel_line_nodes(self) -> None:
        sp16_only = ("sound-ak4458", "codec-ak5386-dsf", "dac@10",
                     "regulator-audio-dvdd", "regulator-audio-avdd",
                     "dsf-thru-init", "ramoops@4ff00000")
        for name in sp16_only:
            with self.subTest(node=name):
                self.assertTrue(self.sp16.has(name), "the name no longer matches the SP-16 tree")
                self.assertFalse(self.peripherals.has(name))
        self.assertEqual(self.peripherals.nodes["/"].strings("compatible"), ["pioneer,djs1000", "fsl,imx6q"])


class AudioWiring(CompiledTrees):
    def targets(self, tree: Tree, node: str, prop: str) -> list[str]:
        """Node names behind a list of phandles with no argument cells."""
        return [tree.phandles[p].path.rsplit("/", 1)[-1] for p in tree.named(node).cells(prop)]

    def muxed(self, tree: Tree, node: str) -> list[tuple[tuple[int, ...], int]]:
        return sorted((pin[:5], pin[5]) for group in tree.pin_groups(tree.named(node))
                      for pin in tree.pins(group))

    def pads(self, table: dict[str, int]) -> list[tuple[tuple[int, ...], int]]:
        return sorted((pad_cells(pad), value) for pad, value in table.items())

    def claimed(self, tree: Tree) -> list[tuple[int, ...]]:
        return [pin[:5] for node in tree.nodes.values() if tree.available(node)
                for group in tree.pin_groups(node) for pin in tree.pins(group)]

    def assert_converters(self, tree: Tree) -> None:
        for name, address in (("dac@12", 0x12), ("dac@13", 0x13)):
            with self.subTest(codec=name):
                dac = tree.named(name)
                self.assertTrue(tree.available(dac))
                self.assertEqual(dac.path.rsplit("/", 2)[-2], I2C1)
                self.assertEqual(dac.strings("compatible"), ["asahi-kasei,ak4452"])
                self.assertEqual(dac.cells("reg"), [address])
                self.assertEqual(dac.cells("#sound-dai-cells"), [0])
                self.assertIn("pioneer,stock-codec-setup", dac.props)
                # The reset line is hogged, so a driver could not take it.
                self.assertNotIn("reset-gpios", dac.props)
        adc = tree.named("codec-ak5386-in")
        self.assertTrue(tree.available(adc))
        self.assertEqual(adc.strings("compatible"), ["asahi-kasei,ak5386"])
        self.assertEqual(adc.string("sound-name-prefix"), "In")
        self.assertEqual(tree.named("dac@12").string("sound-name-prefix"), "Headphone")

    def assert_clocking(self, tree: Tree, rate: int) -> None:
        source = tree.named("anaclk1")
        self.assertEqual(source.path, "/clocks/anaclk1")  # the CCM driver looks here
        self.assertEqual(source.strings("compatible"), ["fixed-clock"])
        self.assertEqual(source.cells("clock-frequency"), [rate])
        ccm = tree.named(CCM).cells("phandle")[0]
        for name, clock in ((SSI2, "IMX6QDL_CLK_SSI2"), (SSI3, "IMX6QDL_CLK_SSI3")):
            with self.subTest(ssi=name):
                ssi = tree.named(name)
                self.assertTrue(tree.available(ssi))
                self.assertEqual(ssi.cells("assigned-clocks"), [ccm, self.clock_id(clock)])
                self.assertEqual(ssi.cells("assigned-clock-rates"), [rate])
                self.assertIn("pioneer,fixed-baudclk", ssi.props)
                self.assertEqual(ssi.cells("fsl,fifo-watermark"), [4])
                engine = tree.phandles[ssi.cells("dmas")[0]]
                self.assertTrue(tree.available(engine))
        # fsl_ssi divides by 2 * (PM + 1) and needs PM above zero.
        divider, rest = divmod(rate, 2 * SAMPLE_RATE * BITS_PER_FRAME)
        self.assertEqual(rest, 0)
        self.assertGreaterEqual(divider, 2)
        parents = self.clock_parents(tree)
        # The PLL4 bypass ids share the CCM clock numbering.
        for child, parent in (("IMX6QDL_PLL4_BYPASS_SRC", "IMX6QDL_CLK_LVDS1_IN"),
                              ("IMX6QDL_PLL4_BYPASS", "IMX6QDL_PLL4_BYPASS_SRC"),
                              ("IMX6QDL_CLK_SSI2_SEL", "IMX6QDL_CLK_PLL4_AUDIO_DIV"),
                              ("IMX6QDL_CLK_SSI3_SEL", "IMX6QDL_CLK_PLL4_AUDIO_DIV")):
            with self.subTest(clock=child):
                self.assertEqual(parents.get(self.any_clock_id(child)), self.any_clock_id(parent))

    def any_clock_id(self, name: str) -> int:
        defines = header_defines("include/dt-bindings/clock/imx6qdl-clock.h",
                                 r"^#define\s+(IMX6QDL_\w+)\s+(\d+)")
        return int(defines[name])

    def port_configs(self, tree: Tree) -> dict[int, tuple[int, int]]:
        """AUDMUX port to its (PTCR, PDCR)."""
        mux = tree.named(AUDMUX)
        self.assertTrue(tree.available(mux))
        ports = {}
        for child in mux.children.values():
            port = child.cells("fsl,audmux-port")[0]
            self.assertNotIn(port, ports)
            ptcr, pdcr = child.cells("fsl,port-config")
            ports[port] = (ptcr, pdcr)
        return ports


class TestDjsAudio(AudioWiring):
    def test_one_card_with_the_master_output_second(self) -> None:
        tree = self.peripherals
        cards = [n for n in tree.nodes.values()
                 if any(c.endswith("-audio") for c in n.strings("compatible"))]
        self.assertEqual([n.path for n in cards], ["/sound-ak4452"])
        card = cards[0]
        self.assertTrue(tree.available(card))
        self.assertEqual(card.strings("compatible"), ["pioneer,djs1000-io-audio"])
        self.assertEqual(card.string("model"), "ak4452audio")
        self.assertEqual(self.targets(tree, "sound-ak4452", "ssi-controller"), [SSI2, SSI3])
        self.assertEqual(self.targets(tree, "sound-ak4452", "audio-codec"), ["dac@12", "dac@13"])
        # One ADC: the second PCM has no capture side.
        self.assertEqual(self.targets(tree, "sound-ak4452", "audio-adc"), ["codec-ak5386-in"])

    def test_converters(self) -> None:
        tree = self.peripherals
        self.assert_converters(tree)
        self.assertEqual(tree.named("dac@13").string("sound-name-prefix"), "Master")
        self.assertEqual(sorted(tree.named(I2C1).children), ["dac@12", "dac@13"])

    def test_only_the_master_dac_swaps_left_and_right(self) -> None:
        for name, tree, expected in (("peripherals", self.peripherals, ["dac@13"]),
                                     ("diagnostic", self.diagnostic, []),
                                     ("sp16", self.sp16, [])):
            with self.subTest(tree=name):
                self.assertEqual([p.rsplit("/", 1)[-1] for p, node in tree.nodes.items()
                                  if "pioneer,swap-outputs" in node.props], expected)

    def test_clocks_run_at_half_the_sp16_rate(self) -> None:
        self.assert_clocking(self.peripherals, 22_579_200)

    def test_screen_clock_parent_is_kept_with_the_audio_ones(self) -> None:
        self.assertEqual(len(self.clock_parents(self.peripherals)), 5)

    def test_audmux_routes_ssi2_and_ssi3_as_on_the_sp16(self) -> None:
        ports = self.port_configs(self.peripherals)
        self.assertEqual(set(ports), {SSI2_PORT, AUD5_PORT, AUD6_PORT, SSI3_PORT})
        shared = self.port_configs(self.sp16)
        self.assertEqual(ports, {port: shared[port] for port in ports})
        # AUD6 clock pads stay inputs.
        self.assertEqual(ports[AUD6_PORT][0], PTCR_SYN)

    def test_audmux_muxes_aud5_and_aud6_only(self) -> None:
        self.assertEqual(self.muxed(self.peripherals, AUDMUX), self.pads(AUDIO_PADS))

    def test_aud4_pads_are_not_used_for_audio(self) -> None:
        claimed = self.claimed(self.peripherals)
        for pad in AUD4_PADS:
            with self.subTest(pad=pad):
                self.assertNotIn(pad_cells(pad), claimed)

    def test_converter_lines_are_muxed_as_gpio_by_their_banks(self) -> None:
        tree = self.peripherals
        for bank, pad in AUDIO_GPIO_PADS.items():
            with self.subTest(pad=pad):
                self.assertEqual(pad_cells(pad)[3], GPIO_MUX_MODE)
                muxed = [pin[:5] for group in tree.pin_groups(tree.gpio(bank))
                         for pin in tree.pins(group)]
                self.assertIn(pad_cells(pad), muxed)

    def test_only_the_switchable_lines_are_released_to_userspace(self) -> None:
        tree = self.peripherals
        released = {node.path.rsplit("/", 1)[-1] for node in tree.nodes.values()
                    if "pioneer,release-after-init" in node.props}
        self.assertEqual(released, {"input-limiter-init", "midi-pass-init", *OUT2_LINES})

    def test_output_2_starts_on_master_and_unmuted(self) -> None:
        tree = self.peripherals
        for name, (bank, line, state, line_name, pad, control) in OUT2_LINES.items():
            with self.subTest(hog=name):
                hog = tree.named(name)
                self.assertIs(tree.gpio(bank).children.get(name), hog)
                self.assertIn((bank, line, state), tree.hogs())
                self.assertEqual(hog.string("line-name"), line_name)
                self.assertEqual(pad_cells(pad)[3], GPIO_MUX_MODE)
                muxed = [(pin[:5], pin[5]) for group in tree.pin_groups(tree.gpio(bank))
                         for pin in tree.pins(group)]
                self.assertIn((pad_cells(pad), control), muxed)
        # The same pin is the SP-16's filter select, which still starts low.
        self.assertIn((5, 5, "output-low"), self.sp16.hogs())

    def test_no_driver_takes_the_output_2_lines(self) -> None:
        tree = self.peripherals
        taken = {(tree.gpio(bank).path, line) for bank, line, *_rest in OUT2_LINES.values()}
        for node in tree.nodes.values():
            for prop in node.props:
                if prop.endswith("-gpios"):  # controller, line, flags
                    cells = node.cells(prop)
                    for controller, line in zip(cells[::3], cells[1::3]):
                        with self.subTest(node=node.path, prop=prop):
                            self.assertNotIn((tree.phandles[controller].path, line), taken)

    def test_userspace_finds_the_lines_by_name(self) -> None:
        for bank, named in ((4, {31: "OUT2_MUTE"}), (5, {5: "OUT2_SEL", 6: "LMT_xOFF_ON"})):
            with self.subTest(bank=bank):
                expected = [named.get(line, "") for line in range(32)]
                self.assertEqual(self.peripherals.gpio(bank).strings("gpio-line-names"), expected)


class TestSp16Audio(AudioWiring):
    def test_both_cards(self) -> None:
        tree = self.sp16
        for name, compatible, ssis, codecs, adcs in (
                ("sound-ak4458", "pioneer,toraiz-sp16-main-audio", [SSI1], ["dac@10"], None),
                ("sound-ak4452", "pioneer,toraiz-sp16-io-audio", [SSI2, SSI3],
                 ["dac@12", "dac@13"], ["codec-ak5386-in", "codec-ak5386-dsf"])):
            with self.subTest(card=name):
                card = tree.named(name)
                self.assertTrue(tree.available(card))
                self.assertEqual(card.strings("compatible"), [compatible])
                self.assertEqual(card.string("model"), name.removeprefix("sound-") + "audio")
                self.assertEqual(self.targets(tree, name, "ssi-controller"), ssis)
                self.assertEqual(self.targets(tree, name, "audio-codec"), codecs)
                if adcs:
                    self.assertEqual(self.targets(tree, name, "audio-adc"), adcs)

    def test_shared_converters_keep_their_sp16_names_and_supplies(self) -> None:
        tree = self.sp16
        self.assert_converters(tree)
        self.assertEqual(tree.named("dac@13").string("sound-name-prefix"), "Send")
        analog = tree.named("regulator-audio-avdd")
        digital = tree.named("regulator-audio-dvdd")
        for name, props in (("dac@12", ("AVDD-supply", "DVDD-supply")),
                            ("dac@13", ("AVDD-supply", "DVDD-supply")),
                            ("codec-ak5386-in", ("va-supply", "vd-supply"))):
            for prop, supply in zip(props, (analog, digital)):
                with self.subTest(node=name, prop=prop):
                    self.assertIs(tree.phandles[tree.named(name).cells(prop)[0]], supply)

    def test_multichannel_dac_on_ssi1(self) -> None:
        tree = self.sp16
        dac = tree.named("dac@10")
        self.assertTrue(tree.available(dac))
        self.assertEqual(dac.strings("compatible"), ["asahi-kasei,ak4458"])
        self.assertEqual(dac.cells("reg"), [0x10])
        self.assertEqual(dac.cells("#sound-dai-cells"), [0])
        self.assertIn("pioneer,stock-codec-setup", dac.props)
        self.assertNotIn("reset-gpios", dac.props)
        ssi = tree.named(SSI1)
        self.assertTrue(tree.available(ssi))
        self.assertIn("pioneer,fixed-baudclk", ssi.props)

    def test_second_adc_is_the_filter_return(self) -> None:
        tree = self.sp16
        adc = tree.named("codec-ak5386-dsf")
        self.assertTrue(tree.available(adc))
        self.assertEqual(adc.strings("compatible"), ["asahi-kasei,ak5386"])
        self.assertEqual(adc.string("sound-name-prefix"), "Return")

    def test_ssi3_takes_its_clocks_from_ssi2(self) -> None:
        ports = self.port_configs(self.sp16)
        self.assertEqual(ports[SSI3_PORT][0], 0x8C400800)  # as measured on stock
        self.assertEqual(ports[AUD6_PORT][0], PTCR_SYN)

    def test_clocks_run_at_45_mhz(self) -> None:
        self.assert_clocking(self.sp16, 45_158_400)

    def test_audmux_keeps_all_six_ports_and_three_buses(self) -> None:
        self.assertEqual(len(self.port_configs(self.sp16)), 6)
        self.assertEqual(self.muxed(self.sp16, AUDMUX), self.pads({**AUD4_PADS, **AUDIO_PADS}))

    def test_converter_lines(self) -> None:
        self.assertLessEqual(AUDIO_HOGS, set(self.sp16.hogs()))
        for name, line_name in (("adda-reset-hog", "ADDA_xRST"), ("input-limiter-init", "LMT_xOFF_ON"),
                                ("audio-clk-gate-hog", "CLK_CONT")):
            with self.subTest(hog=name):
                self.assertEqual(self.sp16.named(name).string("line-name"), line_name)
        claimed = self.claimed(self.sp16)
        for pad in AUDIO_GPIO_PADS.values():
            with self.subTest(pad=pad):
                self.assertIn(pad_cells(pad), claimed)


    def test_switchable_lines_idle_low(self) -> None:
        # The 100k pull-down holds a released line low if it becomes an input.
        claimed = [pin for node in self.sp16.nodes.values() if self.sp16.available(node)
                   for group in self.sp16.pin_groups(node) for pin in self.sp16.pins(group)]
        for pad in (DSF_SELECT_PAD, AUDIO_GPIO_PADS[5], "MX6QDL_PAD_GPIO_5__GPIO1_IO05"):
            with self.subTest(pad=pad):
                self.assertIn((pad_cells(pad), 0x130B0), [(pin[:5], pin[5]) for pin in claimed])
        for hog in ("dsf-thru-hog", "midi-pass-hog"):  # a plain hog cannot be released
            self.assertFalse(self.sp16.has(hog))


class TestEthernet(AudioWiring):
    def test_diagnostic_tree_keeps_fec_and_the_switch_off(self) -> None:
        tree = self.diagnostic
        self.assertFalse(tree.available(tree.named(FEC)))
        self.assertNotIn(ENET_HOG[:2], [hog[:2] for hog in tree.hogs()])

    def test_fec_has_a_fixed_100_full_link_and_no_phy(self) -> None:
        tree = self.peripherals
        fec = tree.named(FEC)
        self.assertTrue(tree.available(fec))
        self.assertEqual(fec.string("phy-mode"), "rmii")
        self.assertEqual(sorted(fec.children), ["fixed-link"])
        link = fec.children["fixed-link"]
        self.assertEqual(link.cells("speed"), [100])
        self.assertIn("full-duplex", link.props)
        for prop in ("phy-handle", "phy-reset-gpios"):
            self.assertNotIn(prop, fec.props)

    def test_reference_clock_is_50_mhz_out_of_the_soc(self) -> None:
        tree = self.peripherals
        fec = tree.named(FEC)
        ccm = tree.named(CCM).cells("phandle")[0]
        self.assertEqual(fec.cells("assigned-clocks"), [ccm, self.clock_id("IMX6QDL_CLK_ENET_REF")])
        self.assertEqual(fec.cells("assigned-clock-rates"), [50_000_000])
        pins = dict(self.muxed(tree, FEC))
        self.assertEqual(pins[pad_cells(ENET_REF_PAD)], 0x4001B0A8)  # SION loops the clock back

    def test_fec_pads_are_the_ones_the_sp16_uses(self) -> None:
        muxed = [pin for pin, _value in self.muxed(self.peripherals, FEC)]
        for pad in RMII_PADS:
            with self.subTest(pad=pad):
                self.assertIn(pad_cells(pad), muxed)
        self.assertEqual(self.muxed(self.peripherals, FEC), self.muxed(self.sp16, FEC))

    def test_switch_reset_line_is_muxed_as_gpio_and_has_one_user(self) -> None:
        tree = self.peripherals
        self.assertIn(pad_cells(ENET_RESET_PAD), self.claimed(tree))
        self.assertEqual(pad_cells(ENET_RESET_PAD)[3], GPIO_MUX_MODE)
        self.assertEqual(tree.named("ethernet-switch-reset-hog").string("line-name"), "ENET_xRST")
        users = [node.path for node in tree.nodes.values() for name in node.props
                 if name.endswith("-gpios") and tree.phandles.get(node.cells(name)[0]) is tree.gpio(2)
                 and node.cells(name)[1] == ENET_HOG[1]]
        self.assertEqual(users, [])

    def test_no_tree_command_line_for_the_mac_argument_to_replace(self) -> None:
        # The DJS launcher passes a command line that holds only the MAC address.
        for tree in (self.diagnostic, self.peripherals):
            chosen = tree.nodes.get("/chosen")
            self.assertNotIn("bootargs", chosen.props if chosen else {})

    def test_sp16_keeps_its_phy(self) -> None:
        tree = self.sp16
        fec = tree.named(FEC)
        self.assertNotIn("fixed-link", fec.children)
        phy = tree.phandles[fec.cells("phy-handle")[0]]
        controller, line, flags = phy.cells("reset-gpios")
        self.assertEqual((tree.bank_of(controller), line, flags), (2, 14, 1))
        self.assertNotIn(ENET_HOG[:2], [hog[:2] for hog in tree.hogs()])


class TestDinMidi(AudioWiring):
    """The wiring both boards include from imx6q-pioneer-midi.dtsi."""

    def boards(self) -> list[tuple[str, Tree]]:
        return [("sp16", self.sp16), ("djs1000-peripherals", self.peripherals)]

    def test_uart2_runs_din_midi_without_dma(self) -> None:
        for board, tree in self.boards():
            with self.subTest(board=board):
                uart = tree.named(UART2)
                self.assertTrue(tree.available(uart))
                for prop in ("dmas", "dma-names"):
                    self.assertNotIn(prop, uart.props)
                self.assertEqual(uart.cells("fsl,rx-trigger-level"), [1])
                self.assertEqual(sorted(uart.children), ["midi"])
                midi = uart.children["midi"]
                self.assertTrue(tree.available(midi))
                self.assertEqual(midi.strings("compatible"), ["serial-midi"])
                self.assertEqual(midi.cells("current-speed"), [31_250])
                self.assertEqual(self.muxed(tree, UART2), self.pads(UART2_PADS))

    def test_thru_gate_boots_off_and_is_released_to_userspace(self) -> None:
        for board, tree in self.boards():
            with self.subTest(board=board):
                self.assertIn(MIDI_HOG, tree.hogs())
                hog = tree.named("midi-pass-init")
                self.assertIn("pioneer,release-after-init", hog.props)
                self.assertEqual(hog.string("line-name"), "MIDI_PASS")
                names = tree.gpio(1).strings("gpio-line-names")
                self.assertEqual((len(names), names.index("MIDI_PASS")), (32, MIDI_HOG[1]))
                # The pull-down keeps the gate off if the line becomes an input.
                self.assertIn((pad_cells(MIDI_PASS_PAD), 0x130B0), self.muxed(tree, tree.gpio(1).path.rsplit("/", 1)[-1]))

    def test_diagnostic_tree_keeps_midi_off(self) -> None:
        tree = self.diagnostic
        self.assertFalse(tree.available(tree.named(UART2)))
        self.assertFalse(tree.has("midi"))
        self.assertNotIn(MIDI_HOG[:2], [hog[:2] for hog in tree.hogs()])


class TestDjsUsb(AudioWiring):
    def test_diagnostic_tree_keeps_usb_and_the_hub_off(self) -> None:
        tree = self.diagnostic
        for name in (USB_OTG, USB_H1, I2C2):
            with self.subTest(node=name):
                self.assertFalse(tree.available(tree.named(name)))
        self.assertFalse(tree.has("usb-hub@2c"))
        self.assertFalse(tree.has("regulator-usb-a-vbus"))

    def test_usb_a_is_a_host_behind_its_own_5v_switch(self) -> None:
        tree = self.peripherals
        port = tree.named(USB_H1)
        self.assertTrue(tree.available(port))
        self.assertEqual(port.string("dr_mode"), "host")
        supply = tree.phandles[port.cells("vbus-supply")[0]]
        self.assertIs(supply, tree.named("regulator-usb-a-vbus"))
        self.assertTrue(tree.available(supply))
        self.assertEqual(supply.strings("compatible"), ["regulator-fixed"])
        for prop in ("regulator-min-microvolt", "regulator-max-microvolt"):
            self.assertEqual(supply.cells(prop), [5_000_000])
        controller, line, flags = supply.cells("gpio")
        self.assertEqual((tree.bank_of(controller), line, flags), (1, 0, 0))
        self.assertIn("enable-active-high", supply.props)

    def test_usb_a_fault_line_is_a_plain_input(self) -> None:
        tree = self.peripherals
        port = tree.named(USB_H1)
        self.assertIn("disable-over-current", port.props)
        self.assertNotIn("over-current-active-low", port.props)
        muxed = [pin for pin, _value in self.muxed(tree, USB_H1)]
        self.assertEqual(muxed, sorted(pad_cells(pad) for pad in USB_A_PADS))
        for pad in USB_A_PADS:
            self.assertEqual(pad_cells(pad)[3], GPIO_MUX_MODE)
        self.assertNotIn((1, 3), [hog[:2] for hog in tree.hogs()])
        for node in tree.nodes.values():
            for name in node.props:
                if name == "gpio" or name.endswith("-gpios"):
                    controller, line = node.cells(name)[:2]
                    with self.subTest(node=node.path, prop=name):
                        self.assertFalse(tree.phandles.get(controller) is tree.gpio(1) and line == 3)

    def test_usb_b_is_the_otg_controller_as_a_device(self) -> None:
        tree = self.peripherals
        port = tree.named(USB_OTG)
        self.assertTrue(tree.available(port))
        self.assertEqual(port.string("dr_mode"), "peripheral")
        # The computer powers this side, through the hub.
        self.assertNotIn("vbus-supply", port.props)

    def test_hub_is_configured_over_i2c2(self) -> None:
        tree = self.peripherals
        bus = tree.named(I2C2)
        self.assertTrue(tree.available(bus))
        self.assertEqual(sorted(bus.children), ["pfuze100@8", "usb-hub@2c"])
        hub = bus.children["usb-hub@2c"]
        self.assertTrue(tree.available(hub))
        self.assertEqual(hub.strings("compatible"), ["microchip,usb2512b"])
        self.assertEqual(hub.cells("reg"), [0x2C])
        for prop in ("self-powered", "individual-port-switching"):
            self.assertIn(prop, hub.props)
        for prop in ("bus-powered", "ganged-port-switching", "skip-config"):
            self.assertNotIn(prop, hub.props)
        self.assertEqual(hub.cells("non-removable-ports"), [1, 2])

    def test_hub_reset_is_an_active_low_gpio_with_one_user(self) -> None:
        tree = self.peripherals
        hub = tree.named("usb-hub@2c")
        controller, line, flags = hub.cells("reset-gpios")
        self.assertEqual((tree.bank_of(controller), line, flags), (4, 16, 1))
        self.assertEqual(self.muxed(tree, "usb-hub@2c"), self.pads({USB_HUB_RESET_PAD: 0x1B0B0}))
        self.assertEqual(pad_cells(USB_HUB_RESET_PAD)[3], GPIO_MUX_MODE)
        self.assertNotIn((4, 16), [hog[:2] for hog in tree.hogs()])
        users = [node.path for node in tree.nodes.values() for name in node.props
                 if (name == "gpio" or name.endswith("-gpios"))
                 and tree.phandles.get(node.cells(name)[0]) is tree.gpio(4) and node.cells(name)[1] == 16]
        self.assertEqual(users, [hub.path])


class TestSp16StaysAUsbHost(CompiledTrees):
    def test_no_chipidea_port_takes_the_device_role(self) -> None:
        # The shared kernel now has the ChipIdea device controller.
        tree = self.sp16
        ports = [n for p, n in tree.nodes.items() if re.search(r"/usb@[0-9a-f]+$", p) and tree.available(n)
                 and "fsl,imx27-usb" in n.strings("compatible")]
        self.assertEqual(sorted(p.path.rsplit("@", 1)[1] for p in ports), ["2184000", "2184200"])
        for port in ports:
            with self.subTest(port=port.path):
                self.assertEqual(port.string("dr_mode"), "host")
        self.assertFalse(tree.has("usb-hub@2c"))


class TestKernelConfig(unittest.TestCase):
    def config(self) -> dict[str, str | None]:
        config = resolve_kconfig()
        if config is None:
            self.skipTest("6.12.120 source (SP16_WORK_DIR) or ARM cross compiler not available")
        return config

    def test_resolved_config_has_multicast_and_the_fixed_link_phy(self) -> None:
        config = self.config()
        for symbol in ("CONFIG_IP_MULTICAST", "CONFIG_FEC", "CONFIG_FIXED_PHY"):
            with self.subTest(symbol=symbol):
                self.assertEqual(config.get(symbol), "y")

    def test_resolved_config_has_the_usb_device_side_built_in(self) -> None:
        config = self.config()
        for symbol in ("CONFIG_USB_CHIPIDEA_UDC", "CONFIG_USB_HUB_USB251XB", "CONFIG_USB_GADGET",
                       "CONFIG_USB_CONFIGFS", "CONFIG_USB_CONFIGFS_F_MIDI", "CONFIG_SERIAL_DEV_BUS",
                       "CONFIG_REGULATOR_FIXED_VOLTAGE"):
            with self.subTest(symbol=symbol):
                self.assertEqual(config.get(symbol), "y")

    def test_no_gadget_starts_without_userspace(self) -> None:
        # A built-in legacy gadget binds to the first device controller at boot.
        # A configfs gadget does nothing until userspace names its functions.
        config = self.config()
        for symbol in ("CONFIG_USB_ZERO", "CONFIG_USB_AUDIO", "CONFIG_USB_ETH", "CONFIG_USB_G_NCM",
                       "CONFIG_USB_GADGETFS", "CONFIG_USB_FUNCTIONFS", "CONFIG_USB_MASS_STORAGE",
                       "CONFIG_USB_G_SERIAL", "CONFIG_USB_MIDI_GADGET", "CONFIG_USB_G_PRINTER",
                       "CONFIG_USB_CDC_COMPOSITE", "CONFIG_USB_G_ACM_MS", "CONFIG_USB_G_MULTI",
                       "CONFIG_USB_G_HID", "CONFIG_USB_G_DBGP", "CONFIG_USB_G_WEBCAM"):
            with self.subTest(symbol=symbol):
                self.assertNotEqual(config.get(symbol), "y")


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
