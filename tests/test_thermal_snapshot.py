"""Run the on-demand thermal snapshot against disposable captured sysfs trees."""
import hashlib
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "sp16-thermal-snapshot.sh"
SHELL = ("sh",)


def snapshot(root):
    return {p: hashlib.sha256(p.read_bytes()).digest() if p.is_file() else None
            for p in root.rglob("*")}


class ThermalSnapshot(unittest.TestCase):
    def sample(self, status, changes=None, *, zone="thermal_zone18", other="board"):
        with tempfile.TemporaryDirectory(prefix="thermal capture ") as scratch:
            root = Path(scratch)
            thermal = root / "sys/class/thermal"
            (thermal / "thermal_zone0").mkdir(parents=True)
            (thermal / "thermal_zone0/type").write_text(other + "\n")
            target = thermal / zone
            target.mkdir()
            fields = {
                "type": "imx_thermal_zone", "mode": "enabled", "temp": 43000,
                "trip_point_0_type": "active", "trip_point_0_temp": 25000,
                "trip_point_13_type": "passive", "trip_point_13_temp": 80000,
                "trip_point_2_type": "critical", "trip_point_2_temp": 90000,
            }
            fields.update(changes or {})
            for name, value in fields.items():
                if isinstance(value, bytes):
                    (target / name).write_bytes(value)
                elif value is not None:
                    (target / name).write_text(f"{value}\n")
            before = snapshot(root)
            result = subprocess.run([*SHELL, SCRIPT, f"{root}/"], cwd=root, timeout=5,
                                    text=True, capture_output=True)
            self.assertEqual(snapshot(root), before)
            self.assertEqual(result.returncode, status, result.stderr or result.stdout)
            if status == 2:
                self.assertEqual(result.stdout, "")
                self.assertIn("unavailable", result.stderr)
            else:
                self.assertEqual(result.stderr, "")
            return result.stdout.splitlines()

    def test_margins_and_boundaries(self):
        for temp, state in (
            (-40000, "below"), (-1, "below"), (0, "below"), (79999, "below"),
            (80000, "passive"), (89999, "passive"), (90000, "critical"), (90001, "critical"),
        ):
            with self.subTest(temp=temp):
                lines = self.sample(0 if state == "below" else 1, {"temp": temp})
                self.assertCountEqual(lines, [
                    f"temperature_mC {temp}", "passive_mC 80000", "critical_mC 90000",
                    f"passive_margin_mC {80000 - temp}", f"critical_margin_mC {90000 - temp}",
                    "passive_bindings 0", f"state {state}",
                ])

    def test_only_passive_bindings_count(self):
        lines = self.sample(0, {
            "cdev0_trip_point": 2, "cdev1_trip_point": 13, "cdev3_trip_point": -1,
            "cdev19_trip_point": 13, "cdev21_trip_point": 0,
        })
        self.assertIn("passive_bindings 2", lines)
        self.assertIn("state below", lines)

    def test_zero_passive_trip_and_index(self):
        lines = self.sample(1, {
            "trip_point_13_type": None, "trip_point_13_temp": None,
            "trip_point_0_type": "passive", "trip_point_0_temp": 0,
            "temp": 0, "cdev0_trip_point": 0,
        })
        self.assertIn("passive_bindings 1", lines)
        self.assertIn("passive_margin_mC 0", lines)
        self.assertIn("state passive", lines)

    def test_missing_duplicate_or_disabled_zone(self):
        self.sample(2, other="imx_thermal_zone")
        for data in ({"type": "imx_thermal_zone_extra"}, {"type": None},
                     {"mode": None}, {"mode": "disabled"}):
            with self.subTest(data=data):
                self.sample(2, data)

    def test_missing_duplicate_or_invalid_trips(self):
        for kind, index in (("critical", 2), ("passive", 13)):
            with self.subTest(trip=kind):
                self.sample(2, {f"trip_point_{index}_type": None})
                self.sample(2, {f"trip_point_{index}_temp": None})
                self.sample(2, {"trip_point_9_type": kind, "trip_point_9_temp": 85000})
        for passive in (-1, 90000, 90001):
            with self.subTest(passive=passive):
                self.sample(2, {"trip_point_13_temp": passive})

    def test_missing_or_invalid_sensor(self):
        for value in (None, "", -40001, -274000, " 40", "43.1", "08", "-0", "--1", "10000000"):
            with self.subTest(value=value):
                self.sample(2, {"temp": value})

    def test_decimal_values_only(self):
        for field in ("temp", "trip_point_2_temp", "trip_point_13_temp", "cdev5_trip_point"):
            for value in ("1+2", "0x10", "passive", "$((5+1))"):
                with self.subTest(field=field, value=value):
                    self.sample(2, {field: value})

    def test_ambiguous_attributes(self):
        for field, value in (
            ("type", "imx_thermal_zone"), ("mode", "enabled"), ("temp", "43000"),
            ("trip_point_13_type", "passive"), ("trip_point_2_temp", "90000"),
            ("cdev2_trip_point", "13"),
        ):
            with self.subTest(field=field):
                self.sample(2, {field: value + "\n85000"})

        self.sample(2, {"temp": b"43000\n85000"})

    def test_noncanonical_indices(self):
        for index in ("5x", "01"):
            with self.subTest(index=index, path="zone"):
                self.sample(2, zone=f"thermal_zone{index}")
            with self.subTest(index=index, path="cooling"):
                self.sample(2, {f"cdev{index}_trip_point": 13})
            with self.subTest(index=index, path="trip"):
                self.sample(2, {
                    "trip_point_2_type": None, "trip_point_2_temp": None,
                    f"trip_point_{index}_type": "critical", f"trip_point_{index}_temp": 90000,
                })


if __name__ == "__main__":
    unittest.main()
