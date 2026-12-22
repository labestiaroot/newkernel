"""Wave 5 forensic black-box QA tests for peripherals, RT audio, panel, and DTB.

Covers W5-01 (compiled C99 sp16_rt_guard.c & sp16-rt-tune CLI: VFPv3 FPSCR,
SMP IRQ affinity masks, cyclictest p99, RGB LED clamp, DAC7811 framing, RED-09
slave-first SSI teardown, galcore absence) and W5-02 (compiled binary DTB
peripherals verification via dtc when out/imx6q-toraiz-sp16.dtb is present).

Uses robust_tempdir() and zero unittest.skip calls.
"""
from __future__ import annotations

import contextlib
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import textwrap
import time
import unittest
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
RT_AUDIO_DIR = REPO_ROOT / "initramfs" / "rt_audio"


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    """Create a temp directory with retry cleanup for transient Windows/WSL file locks."""
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave5_"))
    try:
        yield tmp_path
    finally:
        for attempt in range(10):
            try:
                shutil.rmtree(tmp_path)
                break
            except OSError:
                if attempt == 9:
                    shutil.rmtree(tmp_path, ignore_errors=True)
                else:
                    time.sleep(0.05)


def snapshot_tree(root: Path) -> dict[str, str]:
    """Return a deterministic relative-path -> SHA-256 digest map for all files."""
    digests: dict[str, str] = {}
    if not root.exists():
        return digests
    for path in sorted(root.rglob("*")):
        if path.is_file():
            rel = path.relative_to(root).as_posix()
            digests[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return digests


class PosixRunner:
    """Run POSIX commands (gcc, dtc, compiled CLIs) natively or via wsl.exe."""

    def __init__(self) -> None:
        self.use_wsl = False
        self.wsl_exe: str | None = None
        if os.name == "nt":
            wsl_path = shutil.which("wsl.exe") or shutil.which("wsl")
            if wsl_path:
                self.use_wsl = True
                self.wsl_exe = wsl_path

    def to_posix(self, path: Path) -> str:
        resolved = path.resolve()
        if not self.use_wsl:
            return str(resolved)
        assert self.wsl_exe is not None
        proc = subprocess.run(
            [self.wsl_exe, "--exec", "wslpath", "-u", str(resolved)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        if proc.returncode == 0 and proc.stdout.strip():
            return proc.stdout.strip()
        win_str = str(resolved)
        if len(win_str) >= 2 and win_str[1] == ":":
            drive = win_str[0].lower()
            rest = win_str[2:].replace("\\", "/")
            return f"/mnt/{drive}{rest}"
        return win_str.replace("\\", "/")

    def run(
        self,
        argv: list[str],
        *,
        env_vars: dict[str, str] | None = None,
        cwd: Path | None = None,
    ) -> subprocess.CompletedProcess[str]:
        if env_vars:
            cmd = ["env", *(f"{k}={v}" for k, v in env_vars.items()), *argv]
        else:
            cmd = list(argv)

        if self.use_wsl:
            assert self.wsl_exe is not None
            full_cmd = [self.wsl_exe, "--exec", *cmd]
        else:
            full_cmd = cmd

        return subprocess.run(
            full_cmd,
            cwd=str(cwd) if cwd is not None else None,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )


POSIX = PosixRunner()


def extract_dts_block(dts_text: str, node_header: str) -> str:
    """Return the braced block text for a DTS node matching ``node_header``."""
    idx = dts_text.find(node_header)
    if idx < 0:
        raise AssertionError(f"DTS node not found: {node_header}")
    brace_start = dts_text.find("{", idx)
    if brace_start < 0:
        raise AssertionError(f"Opening brace not found for DTS node: {node_header}")
    depth = 0
    for pos in range(brace_start, len(dts_text)):
        ch = dts_text[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return dts_text[brace_start : pos + 1]
    raise AssertionError(f"Unclosed DTS node block: {node_header}")


def parse_dts_cells(prop_line: str) -> list[int]:
    """Parse ``<0x00 0x13 ...>`` integer cells from a DTS property assignment."""
    match = re.search(r"<([^>]+)>", prop_line)
    if not match:
        raise AssertionError(f"No angle-bracket cell list found in: {prop_line!r}")
    return [int(tok, 0) for tok in match.group(1).split()]


RT_GUARD_HARNESS_C = textwrap.dedent(
    """\
    #include <errno.h>
    #include <stdint.h>
    #include <stdio.h>
    #include <string.h>

    #include "sp16_rt_guard.h"

    static int g_checks = 0;
    static int g_failures = 0;

    static void chk_u32(uint32_t actual, uint32_t expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got 0x%08x expected 0x%08x\\n",
                    line, lbl, (unsigned int)actual, (unsigned int)expected);
            g_failures++;
        }
    }

    static void chk_int(int actual, int expected, const char *lbl, int line)
    {
        g_checks++;
        if (actual != expected) {
            fprintf(stderr, "FAIL line %d (%s): got %d expected %d\\n",
                    line, lbl, actual, expected);
            g_failures++;
        }
    }

    static void chk_true(int cond, const char *lbl, int line)
    {
        g_checks++;
        if (!cond) {
            fprintf(stderr, "FAIL line %d (%s): false\\n", line, lbl);
            g_failures++;
        }
    }

    #define CHK_U32(a, e, l) chk_u32((uint32_t)(a), (uint32_t)(e), (l), __LINE__)
    #define CHK_INT(a, e, l) chk_int((a), (e), (l), __LINE__)
    #define CHK_TRUE(c, l) chk_true((c) ? 1 : 0, (l), __LINE__)

    int main(void)
    {
        uint8_t tx[128];
        uint8_t tx_short[127];
        uint8_t tx_sentinel[127];
        uint16_t dac_word;
        const char *valid_ssi[5] = {
            "pcmC1D1c", "pcmC1D1p", "pcmC1D0c", "pcmC1D0p", "pcmC0D0p"
        };
        const char *reversed_ssi[5] = {
            "pcmC0D0p", "pcmC1D0p", "pcmC1D0c", "pcmC1D1p", "pcmC1D1c"
        };
        const char *null_elem_ssi[5] = {
            "pcmC1D1c", "pcmC1D1p", NULL, "pcmC1D0p", "pcmC0D0p"
        };
        size_t i;

        /* 1. VFPv3 FPSCR FZ|DN */
        CHK_U32(sp16_fpscr_apply_fz_dn(0U), 0x03000000U, "fpscr from 0");
        CHK_U32(sp16_fpscr_apply_fz_dn(0x00000010U), 0x03000010U, "fpscr preserves bits");
        CHK_TRUE((sp16_fpscr_enable_current_thread() & 0x03000000U) == 0x03000000U,
                 "fpscr current thread");

        /* 2. IRQ affinity mapping */
        CHK_U32(sp16_irq_affinity_mask_for_name("2188000.ethernet-fec"), 0x1U, "fec -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name("enet"), 0x1U, "enet -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name("imx-ipu"), 0x1U, "ipu -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name("ldb"), 0x1U, "ldb -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name("etnaviv"), 0x1U, "etnaviv -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name("20ec000.sdma"), 0x2U, "sdma -> 0x2");
        CHK_U32(sp16_irq_affinity_mask_for_name("2008000.ecspi"), 0x4U, "ecspi -> 0x4");
        CHK_U32(sp16_irq_affinity_mask_for_name("21e8000.serial"), 0x4U, "21e8000 -> 0x4");
        CHK_U32(sp16_irq_affinity_mask_for_name("uart2"), 0x4U, "uart2 -> 0x4");
        CHK_U32(sp16_irq_affinity_mask_for_name("ehci_hcd:usb1"), 0x4U, "ehci -> 0x4");
        CHK_U32(sp16_irq_affinity_mask_for_name("ci_hdrc_imx"), 0x4U, "ci_hdrc -> 0x4");
        CHK_U32(sp16_irq_affinity_mask_for_name("2028000.ssi"), 0x2U, "ssi -> 0x2");
        CHK_U32(sp16_irq_affinity_mask_for_name("audmux"), 0x2U, "audmux -> 0x2");
        CHK_U32(sp16_irq_affinity_mask_for_name("ak4458"), 0x2U, "ak4458 -> 0x2");
        CHK_U32(sp16_irq_affinity_mask_for_name("other_irq"), 0x1U, "unknown -> 0x1");
        CHK_U32(sp16_irq_affinity_mask_for_name(NULL), 0x1U, "NULL -> 0x1");

        /* 3. Cyclictest p99 */
        CHK_INT(sp16_rt_check_cyclictest_p99(0U), 0, "p99 0");
        CHK_INT(sp16_rt_check_cyclictest_p99(149U), 0, "p99 149");
        CHK_INT(sp16_rt_check_cyclictest_p99(150U), -ERANGE, "p99 150");
        CHK_INT(sp16_rt_check_cyclictest_p99(500U), -ERANGE, "p99 500");
        CHK_INT(sp16_rt_check_cyclictest_p99(UINT32_MAX), -ERANGE, "p99 max");

        /* 4. Panel RGB clamp */
        CHK_INT(sp16_panel_clamp_rgb_frame(NULL, 128U), -EINVAL, "panel NULL");
        memset(tx_sentinel, 0xA5, sizeof(tx_sentinel));
        memcpy(tx_short, tx_sentinel, sizeof(tx_short));
        CHK_INT(sp16_panel_clamp_rgb_frame(tx_short, sizeof(tx_short)), -EINVAL, "panel len 127");
        CHK_TRUE(memcmp(tx_short, tx_sentinel, sizeof(tx_short)) == 0, "panel short untouched");

        memset(tx, 0xCC, sizeof(tx));
        tx[0] = 0xAAU;
        for (i = 1U; i <= 96U; i++) {
            tx[i] = (i % 2U == 0U) ? 200U : 42U;
        }
        tx[1] = 74U;
        tx[2] = 75U;
        tx[110] = 0U;
        CHK_INT(sp16_panel_clamp_rgb_frame(tx, sizeof(tx)), 0, "panel clamp dim 0");
        CHK_U32(tx[0], 0xAAU, "tx[0] untouched");
        CHK_U32(tx[1], 74U, "tx[1] == 74 kept");
        CHK_U32(tx[2], 74U, "tx[2] == 75 clamped");
        for (i = 3U; i <= 96U; i++) {
            uint8_t exp_val = (i % 2U == 0U) ? 74U : 42U;
            if (tx[i] != exp_val) {
                CHK_TRUE(0, "tx[3..96] clamp mismatch");
                break;
            }
        }
        for (i = 97U; i <= 109U; i++) {
            if (tx[i] != 0xCCU) {
                CHK_TRUE(0, "tx[97..109] mutated");
                break;
            }
        }
        CHK_U32(tx[110], 1U, "dim 0 -> 1");
        tx[110] = 3U;
        CHK_INT(sp16_panel_clamp_rgb_frame(tx, sizeof(tx)), 0, "panel clamp dim 3");
        CHK_U32(tx[110], 3U, "dim 3 kept");
        tx[110] = 9U;
        CHK_INT(sp16_panel_clamp_rgb_frame(tx, sizeof(tx)), 0, "panel clamp dim 9");
        CHK_U32(tx[110], 4U, "dim 9 -> 4");

        /* 5. DAC7811 encoding */
        dac_word = 0xBEEFU;
        CHK_INT(sp16_dac7811_encode_word(100U, NULL), -EINVAL, "dac NULL");
        CHK_INT(sp16_dac7811_encode_word(4096U, &dac_word), -EINVAL, "dac > 4095");
        CHK_U32(dac_word, 0xBEEFU, "dac out untouched on error");
        CHK_INT(sp16_dac7811_encode_word(0U, &dac_word), 0, "dac 0");
        CHK_U32(dac_word, 0x1004U, "dac 0 -> 0x1004");
        CHK_INT(sp16_dac7811_encode_word(3U, &dac_word), 0, "dac 3");
        CHK_U32(dac_word, 0x1004U, "dac 3 -> 0x1004");
        CHK_INT(sp16_dac7811_encode_word(2000U, &dac_word), 0, "dac 2000");
        CHK_U32(dac_word, 0x17D0U, "dac 2000 -> 0x17D0");
        CHK_INT(sp16_dac7811_encode_word(3277U, &dac_word), 0, "dac 3277");
        CHK_U32(dac_word, 0x1CCCU, "dac 3277 -> 0x1CCC");
        CHK_INT(sp16_dac7811_encode_word(4095U, &dac_word), 0, "dac 4095");
        CHK_U32(dac_word, 0x1CCCU, "dac 4095 -> 0x1CCC");

        /* 6. SSI teardown order */
        CHK_INT(sp16_ssi_validate_teardown_order(valid_ssi, 5U), 0, "ssi valid order");
        CHK_INT(sp16_ssi_validate_teardown_order(valid_ssi, 4U), -EINVAL, "ssi wrong count 4");
        CHK_INT(sp16_ssi_validate_teardown_order(valid_ssi, 6U), -EINVAL, "ssi wrong count 6");
        CHK_INT(sp16_ssi_validate_teardown_order(reversed_ssi, 5U), -EINVAL, "ssi reversed");
        CHK_INT(sp16_ssi_validate_teardown_order(null_elem_ssi, 5U), -EINVAL, "ssi null elem");
        CHK_INT(sp16_ssi_validate_teardown_order(NULL, 5U), -EINVAL, "ssi NULL devs");

        /* 7. galcore detector */
        CHK_INT(sp16_modules_has_galcore(NULL), 0, "galcore NULL");
        CHK_INT(sp16_modules_has_galcore(""), 0, "galcore empty");
        CHK_INT(sp16_modules_has_galcore("etnaviv 12345 0 - Live 0x00000000\\ndrm 67890 1 etnaviv, Live 0x00000000\\n"),
                0, "etnaviv only");
        CHK_INT(sp16_modules_has_galcore("galcore_mock 100 0 - Live 0x00000000\\n"),
                0, "galcore_mock ignored");
        CHK_INT(sp16_modules_has_galcore("etnaviv 12345 0 - Live 0x00000000\\ngalcore 12345 1 - Live 0x00000000\\n"),
                1, "galcore present");

        if (g_failures > 0) {
            return 1;
        }
        printf("RT_GUARD_HARNESS_PASSED checks=%d\\n", g_checks);
        return 0;
    }
    """
)


class TestWave5RtAudioCompiledC(unittest.TestCase):
    """W5-01 / W5-02: Compiled C99 sp16_rt_guard.c + sp16-rt-tune CLI verification."""

    def test_rt_guard_library_c99_boundaries(self) -> None:
        with robust_tempdir() as sandbox:
            harness_c = sandbox / "rt_guard_harness.c"
            harness_c.write_text(RT_GUARD_HARNESS_C, encoding="utf-8", newline="\n")
            bin_path = sandbox / "rt_guard_harness"

            before_src = snapshot_tree(RT_AUDIO_DIR)
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(RT_AUDIO_DIR)}",
                    POSIX.to_posix(RT_AUDIO_DIR / "sp16_rt_guard.c"),
                    POSIX.to_posix(harness_c),
                    "-o",
                    POSIX.to_posix(bin_path),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            run_proc = POSIX.run([POSIX.to_posix(bin_path)], cwd=sandbox)
            self.assertEqual(run_proc.returncode, 0, msg=run_proc.stdout + run_proc.stderr)
            self.assertIn("RT_GUARD_HARNESS_PASSED", run_proc.stdout)
            self.assertEqual(before_src, snapshot_tree(RT_AUDIO_DIR))

    def test_sp16_rt_tune_cli_fpscr_p99_galcore_and_dry_run(self) -> None:
        with robust_tempdir() as sandbox:
            cli_bin = sandbox / "sp16-rt-tune"
            comp = POSIX.run(
                [
                    "gcc",
                    "-std=c99",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    f"-I{POSIX.to_posix(RT_AUDIO_DIR)}",
                    POSIX.to_posix(RT_AUDIO_DIR / "sp16-rt-tune.c"),
                    POSIX.to_posix(RT_AUDIO_DIR / "sp16_rt_guard.c"),
                    "-o",
                    POSIX.to_posix(cli_bin),
                ],
                cwd=REPO_ROOT,
            )
            self.assertEqual(comp.returncode, 0, msg=comp.stdout + comp.stderr)
            self.assertEqual(comp.stderr.strip(), "")

            cli_posix = POSIX.to_posix(cli_bin)

            fpscr_proc = POSIX.run([cli_posix, "--verify-fpscr"], cwd=sandbox)
            self.assertEqual(fpscr_proc.returncode, 0, msg=fpscr_proc.stdout + fpscr_proc.stderr)
            self.assertIn("FPSCR_FZ_DN_OK", fpscr_proc.stdout)

            p99_ok = POSIX.run([cli_posix, "--check-p99", "149"], cwd=sandbox)
            self.assertEqual(p99_ok.returncode, 0, msg=p99_ok.stdout + p99_ok.stderr)
            self.assertIn("CYCLICTEST_P99_OK 149", p99_ok.stdout)

            for bad_p99 in ("150", "abc", "-1"):
                with self.subTest(p99=bad_p99):
                    proc = POSIX.run([cli_posix, "--check-p99", bad_p99], cwd=sandbox)
                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)

            etna_mods = sandbox / "modules_etnaviv"
            etna_mods.write_text(
                "etnaviv 12345 0 - Live 0x00000000\ndrm 67890 1 etnaviv, Live 0x00000000\n",
                encoding="utf-8",
                newline="\n",
            )
            no_gal_ok = POSIX.run(
                [cli_posix, "--check-no-galcore", POSIX.to_posix(etna_mods)],
                cwd=sandbox,
            )
            self.assertEqual(no_gal_ok.returncode, 0, msg=no_gal_ok.stdout + no_gal_ok.stderr)
            self.assertIn("NO_GALCORE_OK", no_gal_ok.stdout)

            gal_mods = sandbox / "modules_galcore"
            gal_mods.write_text(
                "galcore 12345 1 - Live 0x00000000\n",
                encoding="utf-8",
                newline="\n",
            )
            gal_fail = POSIX.run(
                [cli_posix, "--check-no-galcore", POSIX.to_posix(gal_mods)],
                cwd=sandbox,
            )
            self.assertEqual(gal_fail.returncode, 1)

            missing_mods = POSIX.run(
                [cli_posix, "--check-no-galcore", POSIX.to_posix(sandbox / "missing_mods")],
                cwd=sandbox,
            )
            self.assertEqual(missing_mods.returncode, 1)

            proc_irq = sandbox / "interrupts"
            proc_irq.write_text(
                textwrap.dedent(
                    """\
                               CPU0       CPU1       CPU2       CPU3
                     34:        100          0          0          0       GIC-0  150 Level     2188000.ethernet
                     35:         50          0          0          0       GIC-0   34 Level     sdma
                     36:         25          0          0          0       GIC-0   63 Level     2008000.ecspi
                     37:         12          0          0          0       GIC-0   59 Level     21e8000.serial
                     38:         18          0          0          0       GIC-0   72 Level     ci_hdrc_imx
                     39:        400          0          0          0       GIC-0   78 Level     2028000.ssi
                    """
                ),
                encoding="utf-8",
                newline="\n",
            )
            dry_proc = POSIX.run(
                [cli_posix, "--dry-run", "--proc-interrupts", POSIX.to_posix(proc_irq)],
                cwd=sandbox,
            )
            self.assertEqual(dry_proc.returncode, 0, msg=dry_proc.stdout + dry_proc.stderr)
            lines = dry_proc.stdout.splitlines()
            self.assertIn("34 2188000.ethernet -> mask=0x1", lines)
            self.assertIn("35 sdma -> mask=0x2", lines)
            self.assertIn("36 2008000.ecspi -> mask=0x4", lines)
            self.assertIn("37 21e8000.serial -> mask=0x4", lines)
            self.assertIn("38 ci_hdrc_imx -> mask=0x4", lines)
            self.assertIn("39 2028000.ssi -> mask=0x2", lines)


class TestWave5AudioWindow(unittest.TestCase):
    """Run both endpoint tools against fake procfs/sysfs, never live devices."""

    def test_audio_window(self) -> None:
        capture = POSIX.to_posix(RT_AUDIO_DIR / "sp16-audio-snapshot")
        compare = POSIX.to_posix(REPO_ROOT / "tools" / "audio-window.py")
        sdma = "sys/bus/platform/devices/20ec000.dma-controller"
        stats = "sys/kernel/debug/202c000.ssi/stats"
        fifo = "sys/bus/platform/devices/2028000.ssi/fifo_errors"
        debug = "sys/kernel/debug/2028000.ssi/stats"
        pcm = "proc/asound/ak4452audio/pcm1c/sub0/hw_params"
        stereo = "format: S24_LE\nchannels: 2\nrate: 44100 (44100/1)\nperiod_size: 64\nbuffer_size: 256\n"
        files: dict[str, str | None] = {
            "proc/sys/kernel/random/boot_id": "boot-a\n",
            "proc/uptime": "100.00 390.00\n",
            "proc/interrupts": "266: 10 30 0 0 GPC 2 Level 20ec000.dma-controller\n",
            sdma + "/cyclic_errors": "3\n",
            sdma + "/cyclic_restarts": "0\n",
            "proc/asound/ak4458audio/pcm0p/sub0/hw_params":
                "format: S16_LE\nchannels: 16\nrate: 44100\nperiod_size: 64\nbuffer_size: 128\n",
        }
        # One port has both providers, one only debugfs, one only sysfs.
        files.update({
            fifo: "roe0=0\ntue0=1\n",
            debug: "roe0=9\ntue0=9\n",
            stats: "roe0=0\ntue0=1\n",
            "sys/bus/platform/devices/2030000.ssi/fifo_errors": "roe0=0\ntue0=1\n",
        })
        for link in ("pcm0c", "pcm0p", "pcm1c", "pcm1p"):
            files[f"proc/asound/ak4452audio/{link}/sub0/hw_params"] = stereo

        def progress(frames=4862032, ns=110250000000, trigger="12.123456789") -> str:
            return f"RUNNING {trigger} {frames} {ns}\n"

        streams = [
            path.removesuffix("hw_params") + "progress"
            for path in files if path.endswith("/hw_params")
        ]
        files.update({path: progress(4410000, 100000000000) for path in streams})
        probe = streams[-1]

        with robust_tempdir() as sandbox:
            root = sandbox / "fixture"

            def snapshot():
                return snapshot_tree(sandbox), set(sandbox.rglob("*"))

            def run(*args: str, rc: int = 0) -> str:
                before = snapshot()
                result = POSIX.run(list(args), cwd=sandbox)
                self.assertEqual(snapshot(), before)
                self.assertEqual(result.returncode, rc, msg=result.stdout + result.stderr)
                return result.stdout if rc == 0 else result.stdout + result.stderr

            def sample(name: str, data: dict[str, str | None]) -> str:
                for key, value in data.items():
                    target = root / key
                    if value is None:
                        target.unlink(missing_ok=True)
                        continue
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_text(value, encoding="utf-8", newline="\n")
                dest = sandbox / name
                dest.write_text(run("sh", capture, POSIX.to_posix(root)), encoding="utf-8")
                return POSIX.to_posix(dest)

            start = sample("start", files)
            later = {
                **files,
                "proc/uptime": "110.25 421.00\n",
                "proc/interrupts": "266: 10 48 2 0 GPC 2 Level 20ec000.dma-controller\n",
                **{path: progress() for path in streams},
            }

            def check(case, change, rc, expected, initial=None):
                with self.subTest(case=case):
                    first = start if initial is None else sample("initial", {**files, **initial})
                    end = sample("end", {**later, **change})
                    result = run("python3", "-B", compare, first, end, rc=rc)
                    self.assertIn(expected.casefold(), result.casefold(), msg=result)

            clean = "SDMA IRQ deltas by CPU [0, 18, 2, 0]"
            for case, change, rc, expected in (
                ("clean", {}, 0, clean),
                ("sdma error", {sdma + "/cyclic_errors": "5\n"}, 1, "errors +2"),
                ("sdma restart", {sdma + "/cyclic_restarts": "1\n"}, 1, "restarts +1"),
                ("ssi overrun", {stats: "roe0=1\ntue0=1\n"}, 1, "202c000.roe0 +1"),
                ("ssi underrun", {stats: "roe0=0\ntue0=2\n"}, 1, "202c000.tue0 +1"),
                ("sysfs fifo error", {fifo: "roe0=2\ntue0=1\n"}, 1, "2028000.roe0 +2"),
                ("ignore stale debugfs", {debug: "roe0=20\ntue0=21\n"}, 0, clean),
                ("missing stats", {stats: None}, 2, "Missing counters"),
                ("frozen irq", {"proc/interrupts": "266: 10 30 0 0 GPC 2 Level 20ec000.dma-controller\n"}, 2, "no activity"),
                ("counter reset", {sdma + "/cyclic_errors": "0\n"}, 2, "counter reset"),
                ("reboot", {"proc/sys/kernel/random/boot_id": "boot-b\n"}, 2, "boot IDs"),
                ("changed geometry", {pcm: stereo.replace("64", "32")}, 2, "PCM geometry"),
                ("missing geometry", {pcm: "closed\n"}, 2, "ak4452audio/pcm1c"),
            ):
                check(case, change, rc, expected)

            for path in streams:
                check("missing " + path, {path: None}, 2, "progress")
            for case, value in (
                ("halted", progress().replace("RUNNING", "XRUN")),
                ("restarted", progress(trigger="12.123456790")),
                ("frozen frames", progress(4410000)),
                ("reversed frames", progress(4409936)),
                ("frozen clock", progress(ns=100000000000)),
                ("reversed clock", progress(ns=99999999999)),
                ("wrong frame rate", progress(4802000)),
                ("malformed count", "RUNNING 12.123456789 junk 110250000000\n"),
                ("truncated", "RUNNING 12.123456789 4862032\n"),
            ):
                check(case, {probe: value}, 2, "progress")

            check("missing initial progress", {}, 2, "progress", {probe: None})
            for trigger in ("0.000000000", "12.123"):
                check(f"bad trigger {trigger}", {probe: progress(trigger=trigger)}, 2, "progress",
                      {probe: progress(4410000, 100000000000, trigger)})

            # Cross the 32-bit frame boundary on a long-running ARM session.
            frames = (1 << 32) - 64
            check("64-bit progress",
                  {"proc/uptime": "100010.25 300010.00\n",
                   **{path: progress(frames + 452032, 100010250000000) for path in streams}},
                  0, clean,
                  {"proc/uptime": "100000.00 300000.00\n",
                   **{path: progress(frames, 100000000000000) for path in streams}})
            check("counter overflow", {probe: progress(1 << 64)}, 2, "progress",
                  {probe: progress((1 << 64) - 452032, 100000000000)})

            # Use identical geometry at both ends to distinguish a partial
            # period from a changed ring. Cumulative counters span many wraps.
            for ring, rc in ((192, 0), (320, 0), (257, 2)):
                geometry = {pcm: stereo.replace("256", str(ring))}
                check(f"ring {ring}", geometry, rc, "PCM geometry" if rc else clean, geometry)

            # 10.25 s * 44100 = 452025, tolerance 2 * 64 + 45.2025 frames.
            for offset in (-174, -173, 173, 174):
                rc = 0 if abs(offset) == 173 else 2
                check(f"drift {offset}", {probe: progress(4410000 + 452025 + offset)},
                      rc, "progress" if rc else clean)


class TestWave5DtbPeripheralsWhenPresent(unittest.TestCase):
    """W5-02: Non-skipping compiled DTB peripheral & Zero-Flash verification."""

    def test_dtb_wave5_peripherals_when_present(self) -> None:
        dtb_path = REPO_ROOT / "out" / "imx6q-toraiz-sp16.dtb"
        if dtb_path.is_file():
            before_sha = hashlib.sha256(dtb_path.read_bytes()).hexdigest()

            proc = POSIX.run(
                ["dtc", "-I", "dtb", "-O", "dts", "-q", POSIX.to_posix(dtb_path)],
                cwd=REPO_ROOT,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            dts = proc.stdout

            mmc2_block = extract_dts_block(dts, "mmc@2198000 {")
            self.assertIn('status = "okay";', mmc2_block)

            gpmi_block = extract_dts_block(dts, "nand-controller@112000 {")
            self.assertIn('status = "disabled";', gpmi_block)

            usbh1_block = extract_dts_block(dts, "usb@2184200 {")
            self.assertIn('status = "okay";', usbh1_block)

            i2c1_block = extract_dts_block(dts, "i2c@21a0000 {")
            self.assertIn('status = "okay";', i2c1_block)
            ak4458_block = extract_dts_block(i2c1_block, "dac@10 {")
            self.assertIn('compatible = "asahi-kasei,ak4458";', ak4458_block)

            for node in ("audmux@21d8000 {", "ssi@2028000 {", "ssi@202c000 {", "ssi@2030000 {"):
                block = extract_dts_block(dts, node)
                self.assertIn('status = "okay";', block, msg=node)

            ecspi1_block = extract_dts_block(dts, "spi@2008000 {")
            self.assertIn('status = "okay";', ecspi1_block)
            self.assertIsNone(
                re.search(r"@0\s*\{", ecspi1_block),
                "subucom_spi0.0 (@0) MUST remain absent from ecspi1",
            )
            subucom_block = extract_dts_block(ecspi1_block, "subucom@1 {")
            subucom_reg = next(ln for ln in subucom_block.splitlines() if "reg =" in ln)
            self.assertEqual(parse_dts_cells(subucom_reg), [1])

            for spi_node in ("spi@2010000 {", "spi@2018000 {"):
                spi_block = extract_dts_block(dts, spi_node)
                self.assertIn('status = "okay";', spi_block, msg=spi_node)
                self.assertIsNotNone(re.search(r"@0\s*\{", spi_block), msg=spi_node)

            uart2_block = extract_dts_block(dts, "serial@21e8000 {")
            self.assertIn('status = "okay";', uart2_block)

            # PR #30: set to 0 at probe, then released (patch 0016)
            dsf_block = extract_dts_block(dts, "dsf-thru-init {")
            self.assertIn("output-low;", dsf_block)
            self.assertNotIn("output-high;", dsf_block)
            self.assertIn("pioneer,release-after-init;", dsf_block)

            self._check_audio_routing(dtb_path)
            self.assertEqual(
                hashlib.sha256(dtb_path.read_bytes()).hexdigest(),
                before_sha,
            )

    def _check_audio_routing(self, dtb_path: Path) -> None:
        """Check the merged DTB, including inherited i.MX6Q DMA bindings."""
        dtb = POSIX.to_posix(dtb_path)

        def fdtget(*args: str) -> list[str]:
            proc = POSIX.run(["fdtget", *args])
            self.assertEqual(proc.returncode, 0, msg=f"{args}: {proc.stderr}")
            return proc.stdout.split()

        def cells(node: str, prop: str) -> list[int]:
            return [int(c) for c in fdtget("-t", "u", dtb, node, prop)]

        aips1 = "/soc/bus@2000000"
        spba = aips1 + "/spba-bus@2000000"
        uart2 = "/soc/bus@2100000/serial@21e8000"
        for node in (spba + "/spi@2010000", spba + "/spi@2018000",
                     spba + "/serial@2020000", uart2):
            with self.subTest(pio=node):
                self.assertEqual(fdtget("-t", "s", dtb, node, "status"), ["okay"])
                props = fdtget("-p", dtb, node)
                self.assertNotIn("dmas", props)
                self.assertNotIn("dma-names", props)
        self.assertEqual(cells(uart2, "fsl,rx-trigger-level"), [1])

        # Each SSI request uses IMX_DMATYPE_SSI_SP (1) and DMA_PRIO_HIGH (0).
        sdma = cells(aips1 + "/dma-controller@20ec000", "phandle")[0]
        for addr, rx, tx in (("2028000", 37, 38), ("202c000", 41, 42), ("2030000", 45, 46)):
            node = spba + "/ssi@" + addr
            with self.subTest(ssi=node):
                self.assertIn("pioneer,fixed-baudclk", fdtget("-p", dtb, node))
                self.assertEqual(cells(node, "assigned-clock-rates"), [45158400])
                self.assertEqual(fdtget("-t", "s", dtb, node, "dma-names"), ["rx", "tx"])
                self.assertEqual(cells(node, "dmas"), [sdma, rx, 1, 0, sdma, tx, 1, 0])


if __name__ == "__main__":
    unittest.main()
