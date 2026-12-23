"""GPU power (PR #28, then #36): pd_pu restored, VDDPU in forced LDO bypass,
etnaviv GPU cores enabled (patches 0013/0014); #36 gates pd_pu as stock does
(patch 0019: pioneer,stock-gating, brownout detector off) instead of holding it
on, so &reg_pu is no longer always-on.

Executable sandbox tests: the patches are applied with patch(1) to a
reconstructed pre-image in a temporary tree (and to the real 6.12.120 file when
SP16_WORK_DIR holds the source), and the board DTS is compiled with cpp + dtc
and checked as a decompiled tree when the kernel headers are present.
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

ANATOP_PATCH = "0013-regulator-anatop-pioneer-force-ldo-bypass.patch"
GPC_PATCH = "0014-pmdomain-imx-gpc-pioneer-always-on.patch"
GATING_PATCH = "0019-pmdomain-imx-gpc-pioneer-stock-pu-gating.patch"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    tmp = Path(tempfile.mkdtemp(prefix="sp16_gpu_power_"))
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

        The build tree may already carry the series. Reverse applied patches
        sharing files directly or transitively, then replay in series order
        up to ``patch_name``.
        """
        linux = find_linux_src()
        if linux is None:
            return None
        series = [ln.strip() for ln in (PATCHES_DIR / "series").read_text(encoding="utf-8").splitlines()
                  if ln.strip() and not ln.startswith("#")]
        targets = {name: tuple(patch_preimages((PATCHES_DIR / name).read_text(encoding="utf-8")))
                   for name in series}
        rels = targets[patch_name]
        touched = set(rels)
        # 0019 joins ANATOP and GPC. A GPC-only change can block reversing
        # 0019 for ANATOP, even when that change never touches ANATOP.
        while True:
            before = len(touched)
            for paths in targets.values():
                if not touched.isdisjoint(paths):
                    touched.update(paths)
            if len(touched) == before:
                break
        related = [name for name in series if not touched.isdisjoint(targets[name])]
        if not all((linux / rel).is_file() for rel in touched):
            return None
        with robust_tempdir() as sandbox:
            for rel in sorted(touched):  # copy each patch's full set of targets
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


class TestGpuPowerPatches(PatchSandboxMixin, unittest.TestCase):
    def _assert_anatop(self, src: str) -> None:
        m = re.search(
            r'if \(of_property_read_bool\(np, "pioneer,force-ldo-bypass"\)\)\s*\n\s*sreg->bypass = true;',
            src,
        )
        self.assertIsNotNone(m, "force-ldo-bypass check missing")
        assert m is not None
        # set before the probe's "no valid default selector" bail-out, which bypass skips
        bail = src.find("if (!sreg->bypass && !sreg->sel)")
        self.assertGreater(bail, m.start())

    def _assert_gpc(self, src: str) -> None:
        m = re.search(
            r'if \(of_property_read_bool\(np, "pioneer,always-on"\)\)\s*\n\s*'
            r"domain->base\.flags \|= GENPD_FLAG_ALWAYS_ON;",
            src,
        )
        self.assertIsNotNone(m, "always-on flag missing")
        assert m is not None
        # flag set while the pgc domain is being set up, before its platform device is created
        self.assertLess(m.start(), src.find("pd_pdev->dev.of_node = of_node_get(np);"))

    def test_0013_applies_in_sandbox_and_forces_bypass(self) -> None:
        out = self.apply_in_sandbox(ANATOP_PATCH)
        self._assert_anatop(out["drivers/regulator/anatop-regulator.c"])
        real = self.apply_to_upstream_when_present(ANATOP_PATCH)
        if real is not None:
            self._assert_anatop(real["drivers/regulator/anatop-regulator.c"])

    def test_0014_applies_in_sandbox_and_sets_always_on(self) -> None:
        out = self.apply_in_sandbox(GPC_PATCH)
        self._assert_gpc(out["drivers/pmdomain/imx/gpc.c"])
        real = self.apply_to_upstream_when_present(GPC_PATCH)
        if real is not None:
            self._assert_gpc(real["drivers/pmdomain/imx/gpc.c"])


class TestGpuStockGatingPatch(PatchSandboxMixin, unittest.TestCase):
    def _assert_gating(self, files: dict[str, str]) -> None:
        gpc = files["drivers/pmdomain/imx/gpc.c"]
        off = gpc[gpc.index("static int imx6_pm_domain_power_off"):gpc.index("static int imx6_pm_domain_power_on")]
        poll = off.find("regmap_read_poll_timeout_atomic(pd->regmap, GPC_CNTR, val,")
        cut = off.find("regulator_disable(pd->supply);")
        self.assertGreater(poll, 0, "no wait for the PGC power-down request")
        self.assertGreater(cut, poll, "VDDPU must be cut only after the PGC finished")
        self.assertIn("!(val & req)", off)
        self.assertRegex(
            gpc, r'of_property_read_bool\(dev->of_node, "pioneer,stock-gating"\)'
        )
        self.assertIn('"pioneer_%s_stats"', gpc)
        self.assertIn("DEFINE_SHOW_ATTRIBUTE(imx_pgc_stats);", gpc)
        anatop = files["drivers/regulator/anatop-regulator.c"]
        bo = anatop.find('of_property_read_u32(np, "pioneer,brownout-enable-bit"')
        self.assertGreater(bo, 0)
        self.assertIn("regmap_update_bits(regmap, 0x170, BIT(val), 0);", anatop)
        # before the first possible LDO switch at probe (the selector check)
        self.assertLess(bo, anatop.find("if (!sreg->bypass && !sreg->sel)"))

    def test_0019_applies_in_sandbox_and_waits_before_cut(self) -> None:
        self._assert_gating(self.apply_in_sandbox(GATING_PATCH))
        real = self.apply_to_upstream_when_present(GATING_PATCH)
        if real is not None:
            self._assert_gating(real)


class TestGpuPowerDts(unittest.TestCase):
    def test_source_gates_pd_pu_and_enables_gpu_cores(self) -> None:
        dts = DTS_PATH.read_text(encoding="utf-8")
        self.assertNotRegex(dts, r"/delete-node/\s+power-domain@1\s*;")
        pd_pu = extract_block(dts, "&pd_pu {")
        self.assertIn("pioneer,stock-gating;", pd_pu)
        self.assertNotIn("pioneer,always-on;", pd_pu)
        for node in ("&gpu_3d {", "&gpu_2d {", "&gpu_vg {"):
            block = extract_block(dts, node)
            self.assertIn('status = "okay";', block)
            self.assertNotIn("/delete-property/ power-domains", block)
        reg_pu = extract_block(dts, "&reg_pu {")
        for prop in ("pioneer,force-ldo-bypass;", "regulator-allow-bypass;"):
            self.assertIn(prop, reg_pu)
        # gated with the domain (its only consumer), so never always-on here
        self.assertNotIn("regulator-always-on;", reg_pu)
        self.assertRegex(reg_pu, r"pioneer,brownout-enable-bit\s*=\s*<13>;")

    def test_compiled_dtb_when_headers_present(self) -> None:
        linux = find_linux_src()
        if linux is None or shutil.which("dtc") is None or shutil.which("cpp") is None:
            self.skipTest("kernel headers (SP16_WORK_DIR) or dtc not available")
        imx_dts = linux / "arch" / "arm" / "boot" / "dts" / "nxp" / "imx"
        with robust_tempdir() as sandbox:
            pre = sandbox / "sp16.pre.dts"
            dtb = sandbox / "sp16.dtb"
            cpp = run(
                ["cpp", "-nostdinc", f"-I{linux / 'include'}", f"-I{imx_dts}", f"-I{DTS_PATH.parent}",
                 "-undef", "-x", "assembler-with-cpp", str(DTS_PATH), "-o", str(pre)]
            )
            self.assertEqual(cpp.returncode, 0, msg=cpp.stderr)
            comp = run(["dtc", "-I", "dts", "-O", "dtb", "-q", "-o", str(dtb), str(pre)])
            self.assertEqual(comp.returncode, 0, msg=comp.stderr)
            dec = run(["dtc", "-I", "dtb", "-O", "dts", "-q", str(dtb)])
            self.assertEqual(dec.returncode, 0, msg=dec.stderr)
            tree = dec.stdout
        cpu0 = extract_block(extract_block(tree, "cpus {"), "cpu@0 {")
        self.assertRegex(cpu0, r"(?m)^\s*operating-points = <0x")
        self.assertIn("fsl,soc-operating-points = <", cpu0)
        pgc = extract_block(extract_block(tree, "gpc@20dc000 {"), "pgc {")
        pd1 = extract_block(pgc, "power-domain@1 {")
        self.assertIn("pioneer,stock-gating;", pd1)
        self.assertNotIn("pioneer,always-on;", pd1)
        self.assertIn("power-supply = <", pd1)
        for unit in ("gpu@130000 {", "gpu@134000 {", "gpu@2204000 {"):
            gpu = extract_block(tree, unit)
            self.assertIn('status = "okay";', gpu)
            self.assertIn("power-domains = <", gpu)
        vddpu = extract_block(tree, "regulator-vddpu {")
        self.assertIn("pioneer,force-ldo-bypass;", vddpu)
        self.assertNotIn("regulator-always-on;", vddpu)
        self.assertIn("pioneer,brownout-enable-bit = <0x0d>;", vddpu)


if __name__ == "__main__":
    unittest.main()
