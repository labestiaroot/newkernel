"""Wave 0 forensic black-box and adversarial boundary gate tests for newkernel.

All tests execute real CLI tools or parse declarative data/lock artifacts inside
isolated tempfile sandboxes, verifying both exit codes and SHA-256 disk
immutability on rejection paths. Adversarial clean-room vectors are synthesized
dynamically at runtime so this test file itself stays INV-FW-03 clean-room safe.
"""
import configparser
import contextlib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest
from pathlib import Path
from typing import Iterator

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
DOCS_INCEPTION_DIR = REPO_ROOT / "docs" / "00-inception"

PLACEHOLDER_RE = re.compile(r"\b(?:TODO|TBD|FIXME)\b")
SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+$")


@contextlib.contextmanager
def robust_tempdir() -> Iterator[Path]:
    """Create a temp directory with retry cleanup for transient Windows locks."""
    tmp_path = Path(tempfile.mkdtemp(prefix="sp16_wave0_"))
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
    for path in sorted(root.rglob("*")):
        if path.is_file():
            rel = path.relative_to(root).as_posix()
            digests[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
    return digests


def run_tool(script_name: str, *args: str, cwd: Path = REPO_ROOT) -> subprocess.CompletedProcess[str]:
    """Invoke a repository Python CLI tool via the active interpreter."""
    cmd = [sys.executable, str(TOOLS_DIR / script_name), *args]
    return subprocess.run(
        cmd,
        cwd=str(cwd),
        capture_output=True,
        text=True,
        encoding="utf-8",
        check=False,
    )


class TestCleanRoomGate(unittest.TestCase):
    """Black-box and adversarial tests for tools/check-cleanroom.py."""

    def test_live_repo_cleanroom_passes(self) -> None:
        proc = run_tool("check-cleanroom.py", "--root", str(REPO_ROOT))
        self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
        self.assertIn("clean-room OK", proc.stdout)

    def test_sandbox_rejects_adversarial_leaks_and_preserves_disk(self) -> None:
        # Synthesize adversarial vectors dynamically to keep this file clean-room.
        vectors = [
            ("rfc1918-ipv4", "ip=" + ".".join(["192", "168", "1", "50"])),
            ("rfc1918-ipv4", "ip=" + ".".join(["10", "0", "42", "9"])),
            ("rfc1918-ipv4", "ip=" + ".".join(["172", "20", "10", "5"])),
            ("mac-address", "mac=" + ":".join(["C8", "3D", "FC", "01", "02", "03"])),
            ("mac-address", "mac=" + "-".join(["aa", "bb", "cc", "dd", "ee", "ff"])),
            ("host-user-path", "path=" + "C:" + "\\Us" + "ers\\" + "alice\\work"),
            ("host-user-path", "path=" + "/ho" + "me/" + "builder/src"),
            ("host-user-path", "path=" + "/Us" + "ers/" + "builder/src"),
            ("dmcrypt-key-material", "key=" + "dm" + "-cry" + "pt_unit.key"),
            ("dmcrypt-key-material", "key=" + "aes" + "256" + "_root.key"),
            ("dmcrypt-key-material", "-----BEG" + "IN RSA PRI" + "VATE KEY-----"),
            ("dmcrypt-key-material", "pdj" + "_unit_" + "key=" + ("ab" * 16)),
        ]

        for expected_rule, payload in vectors:
            with self.subTest(rule=expected_rule, payload=payload):
                with tempfile.TemporaryDirectory() as tmpdir:
                    sandbox = Path(tmpdir)
                    sample = sandbox / "sample.txt"
                    sample.write_text(f"# fixture\n{payload}\n", encoding="utf-8")
                    before = snapshot_tree(sandbox)

                    proc = run_tool("check-cleanroom.py", "--root", str(sandbox))

                    after = snapshot_tree(sandbox)
                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertIn(expected_rule, proc.stdout)
                    self.assertEqual(before, after)
                    self.assertEqual([p for p in after if p.endswith(".tmp")], [])

    def test_sandbox_allows_rfc5737_and_placeholder_macs(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            allowed_lines = [
                "doc_ip_1=" + ".".join(["192", "0", "2", "10"]),
                "doc_ip_2=" + ".".join(["198", "51", "100", "20"]),
                "doc_ip_3=" + ".".join(["203", "0", "113", "30"]),
                "loopback=" + ".".join(["127", "0", "0", "1"]),
                "zero_mac=" + ":".join(["00"] * 6),
                "bcast_mac=" + ":".join(["ff"] * 6),
            ]
            (sandbox / "safe.txt").write_text("\n".join(allowed_lines) + "\n", encoding="utf-8")
            before = snapshot_tree(sandbox)

            proc = run_tool("check-cleanroom.py", "--root", str(sandbox))

            after = snapshot_tree(sandbox)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertIn("clean-room OK", proc.stdout)
            self.assertEqual(before, after)

    def test_sandbox_missing_root_exits_nonzero(self) -> None:
        with robust_tempdir() as sandbox:
            missing = sandbox / "nonexistent-dir"
            proc = run_tool("check-cleanroom.py", "--root", str(missing))
            self.assertEqual(proc.returncode, 1)
            self.assertIn("Root directory not found", proc.stderr)

    def test_sandbox_exclude_tests_binary_skip_and_non_utf8(self) -> None:
        with robust_tempdir() as sandbox:
            tests_dir = sandbox / "tests"
            core_dir = sandbox / "core"
            tests_dir.mkdir()
            core_dir.mkdir()
            rfc1918_sample = "ip=" + ".".join(["192", "168", "50", "10"]) + "\n"
            (tests_dir / "sample.txt").write_text(rfc1918_sample, encoding="utf-8")
            (core_dir / "clean.txt").write_text("safe=1\n", encoding="utf-8")
            (core_dir / "blob.bin").write_bytes(rfc1918_sample.encode("ascii"))
            (core_dir / "nul_blob.dat").write_bytes(b"\x00\x01" + rfc1918_sample.encode("ascii"))
            (core_dir / "non_utf8.txt").write_bytes(b"\xff\xfe\xfd\x80\n")

            without_excl = run_tool("check-cleanroom.py", "--root", str(sandbox))
            self.assertEqual(without_excl.returncode, 1)
            self.assertIn("tests/sample.txt", without_excl.stdout)

            with_excl = run_tool(
                "check-cleanroom.py", "--root", str(sandbox), "--exclude-tests"
            )
            self.assertEqual(with_excl.returncode, 0, msg=with_excl.stdout + with_excl.stderr)
            self.assertIn("clean-room OK", with_excl.stdout)


class TestChangelogGate(unittest.TestCase):
    """Black-box and boundary tests for tools/changelog.py and VERSION."""

    def test_live_version_and_changelog_extraction(self) -> None:
        version = (REPO_ROOT / "VERSION").read_text(encoding="utf-8").strip()
        self.assertRegex(version, SEMVER_RE)

        check_proc = run_tool("changelog.py", "--check", version)
        self.assertEqual(check_proc.returncode, 0, msg=check_proc.stdout + check_proc.stderr)
        self.assertEqual(check_proc.stdout.strip(), "")

        extract_proc = run_tool("changelog.py", version)
        self.assertEqual(extract_proc.returncode, 0, msg=extract_proc.stdout + extract_proc.stderr)
        self.assertTrue(extract_proc.stdout.strip(), "Extracted changelog section must be non-empty")

    def test_sandbox_rejects_missing_empty_and_malformed_versions(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            changelog = sandbox / "CHANGELOG.md"
            changelog.write_text(
                "# Changelog\n\n"
                "## [0.0.1] - 2026-12-05\n\n"
                "### Added\n- Initial foundation.\n\n"
                "## [0.0.2] - 2026-12-06\n\n",
                encoding="utf-8",
            )
            before = snapshot_tree(sandbox)

            ok_proc = run_tool("changelog.py", "--changelog", str(changelog), "--check", "0.0.1")
            self.assertEqual(ok_proc.returncode, 0, msg=ok_proc.stdout + ok_proc.stderr)

            bad_versions = [
                "9.9.9",
                "0.0.2",
                "not-a-semver",
                "1.2",
                "0.0.1.*",
                "",
            ]
            for bad_ver in bad_versions:
                with self.subTest(version=bad_ver):
                    proc = run_tool("changelog.py", "--changelog", str(changelog), "--check", bad_ver)
                    self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                    self.assertIn("no non-empty", proc.stderr)

            missing_changelog = sandbox / "DOES_NOT_EXIST.md"
            missing_proc = run_tool("changelog.py", "--changelog", str(missing_changelog), "--check", "0.0.1")
            self.assertEqual(missing_proc.returncode, 1)
            self.assertIn("Missing changelog file", missing_proc.stderr)

            after = snapshot_tree(sandbox)
            self.assertEqual(before, after)
            self.assertEqual([p for p in after if p.endswith(".tmp")], [])


class TestMarkdownLinksGate(unittest.TestCase):
    """Black-box tests for tools/check-markdown-links.py."""

    def test_live_repo_markdown_links_pass(self) -> None:
        proc = run_tool("check-markdown-links.py", "--root", str(REPO_ROOT))
        self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
        self.assertIn("markdown-links OK", proc.stdout)

    def test_sandbox_valid_and_broken_relative_links(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            sandbox = Path(tmpdir)
            docs = sandbox / "docs"
            docs.mkdir()
            (docs / "target.md").write_text("# Target\n", encoding="utf-8")
            (sandbox / "README.md").write_text(
                "# Valid\n"
                "- [Target](docs/target.md#anchor)\n"
                "- [External](https://example.invalid/spec)\n"
                "```sh\n"
                "# [Ignored](docs/nonexistent-in-fence.md)\n"
                "```\n",
                encoding="utf-8",
            )
            before_valid = snapshot_tree(sandbox)
            valid_proc = run_tool("check-markdown-links.py", "--root", str(sandbox))
            after_valid = snapshot_tree(sandbox)
            self.assertEqual(valid_proc.returncode, 0, msg=valid_proc.stdout + valid_proc.stderr)
            self.assertIn("markdown-links OK", valid_proc.stdout)
            self.assertEqual(before_valid, after_valid)

            (sandbox / "BROKEN.md").write_text(
                "# Broken\n- [Missing](docs/missing-file.md)\n",
                encoding="utf-8",
            )
            before_broken = snapshot_tree(sandbox)
            broken_proc = run_tool("check-markdown-links.py", "--root", str(sandbox))
            after_broken = snapshot_tree(sandbox)
            self.assertEqual(broken_proc.returncode, 1, msg=broken_proc.stdout + broken_proc.stderr)
            self.assertIn("broken link 'docs/missing-file.md'", broken_proc.stdout)
            self.assertEqual(before_broken, after_broken)
            self.assertEqual([p for p in after_broken if p.endswith(".tmp")], [])

    def test_sandbox_out_of_root_anchors_queries_root_links_and_missing_root(self) -> None:
        with robust_tempdir() as sandbox:
            docs_sub = sandbox / "docs" / "sub"
            docs_sub.mkdir(parents=True)
            (sandbox / "TOP.md").write_text("# Top\n", encoding="utf-8")
            (sandbox / "docs" / "with space.md").write_text("# Space\n", encoding="utf-8")
            (docs_sub / "valid.md").write_text(
                "# Valid\n"
                "- [SelfAnchor](#local-only)\n"
                "- [Root](/TOP.md#sec)\n"
                "- [Query](/TOP.md?raw=1)\n"
                "- [Angle](<../with%20space.md>)\n"
                "- [Titled](../with%20space.md \"title\")\n"
                "~~~\n"
                "- [IgnoredTilde](does/not/exist.md)\n"
                "~~~\n",
                encoding="utf-8",
            )
            ok_proc = run_tool("check-markdown-links.py", "--root", str(sandbox))
            self.assertEqual(ok_proc.returncode, 0, msg=ok_proc.stdout + ok_proc.stderr)
            self.assertIn("markdown-links OK", ok_proc.stdout)

            (docs_sub / "escape.md").write_text(
                "# Escape\n- [Outside](../../../outside.md)\n",
                encoding="utf-8",
            )
            bad_proc = run_tool("check-markdown-links.py", "--root", str(sandbox))
            self.assertEqual(bad_proc.returncode, 1, msg=bad_proc.stdout + bad_proc.stderr)
            self.assertIn("out-of-root link '../../../outside.md'", bad_proc.stdout)

            missing_proc = run_tool(
                "check-markdown-links.py", "--root", str(sandbox / "no-such-root")
            )
            self.assertEqual(missing_proc.returncode, 1)
            self.assertIn("Root directory not found", missing_proc.stderr)


class TestGovernanceAndLockfiles(unittest.TestCase):
    """Schema and contract checks for craftsman.config.json and upstream lockfiles."""

    def test_craftsman_config_contract(self) -> None:
        cfg = json.loads((REPO_ROOT / "craftsman.config.json").read_text(encoding="utf-8"))
        self.assertEqual(cfg.get("version"), "0.5.2")
        self.assertEqual(cfg.get("orchestration", {}).get("quotaProfile"), "balanced")
        self.assertEqual(cfg.get("orchestration", {}).get("maxSubagentChainDepth"), 3)
        self.assertIs(cfg.get("orchestration", {}).get("enforceTreeTopology"), True)
        self.assertIs(cfg.get("opencodeOffload", {}).get("enabled"), True)
        self.assertEqual(cfg.get("opencodeOffload", {}).get("model"), "auto-free")
        self.assertEqual(cfg.get("federatedVaults", {}).get("centralHub"), "knowledge-vault")
        self.assertEqual(cfg.get("auditLedgerMaxBytes"), 5242880)
        self.assertIs(cfg.get("enforceSoD"), True)
        self.assertEqual(cfg.get("testDirs"), ["tests"])
        self.assertIs(cfg.get("forbidStaticStringTests"), True)
        self.assertIs(cfg.get("forbidPlaceholders"), True)
        self.assertEqual(cfg.get("mutationScoreThreshold"), 100)
        self.assertEqual(cfg.get("testCommand"), "sh tests/run-all.sh")
        self.assertIn("sh tests/run-all.sh", cfg.get("testCommands", []))
        core_dirs = set(cfg.get("coreDirs", []))
        test_dirs = set(cfg.get("testDirs", []))
        self.assertTrue(core_dirs.isdisjoint(test_dirs))

    def test_stock_kbuild_upstream_ref_lock(self) -> None:
        lock = json.loads(
            (REPO_ROOT / "stock-kbuild" / "upstream-ref.lock.json").read_text(encoding="utf-8")
        )
        self.assertEqual(
            lock.get("vermagic"),
            "3.0.101-2790-gc248ed7 SMP preempt mod_unload modversions ARMv7",
        )
        self.assertEqual(lock.get("uImageZImageOffset"), 64)
        self.assertEqual(lock.get("uImageLoadAddr"), "0x10008000")
        self.assertEqual(lock.get("vmlinuxGzipOffset"), "0x00004874")
        required_exports = {
            "cpu_down",
            "outer_cache",
            "printk",
            "__kmalloc",
            "module_layout",
            "kallsyms_lookup_name",
        }
        required_kallsyms_lookup = {
            "disable_nonboot_cpus",
            "setup_mm_for_reboot",
            "v7_flush_kern_cache_all",
            "cpu_v7_proc_fin",
            "cpu_v7_reset",
        }
        self.assertEqual(set(lock.get("requiredExports", [])), required_exports)
        self.assertEqual(
            set(lock.get("requiredKallsymsLookup", [])),
            required_kallsyms_lookup,
        )

    def test_kernel_upstream_ref_lock(self) -> None:
        lock = json.loads(
            (REPO_ROOT / "kernel" / "upstream-ref.lock.json").read_text(encoding="utf-8")
        )
        self.assertEqual(lock.get("series"), "6.12.y")
        self.assertEqual(lock.get("arch"), "arm")
        self.assertEqual(lock.get("defconfig"), "imx_v7_defconfig")
        self.assertIs(lock.get("appendedDtb"), True)
        self.assertIs(lock.get("preemptRt"), False)
        self.assertEqual(lock.get("preemptModel"), "PREEMPT+IRQ_FORCED_THREADING")
        self.assertEqual(lock.get("gpuStack"), "etnaviv")
        self.assertEqual(lock.get("configFragment"), "kernel/configs/sp16.config")
        self.assertEqual(lock.get("dts"), "kernel/dts/imx6q-toraiz-sp16.dts")


def validate_app_ini_contract(ini_text: str) -> None:
    """Strictly validate bootmenu-app/app.ini zero-flash contract."""
    parser = configparser.ConfigParser(interpolation=None)
    parser.read_string("[bootmenu]\n" + ini_text)
    section = parser["bootmenu"]

    if section.get("data") != "none":
        raise ValueError(f"invalid data={section.get('data')!r}")
    if section.get("gui") != "none":
        raise ValueError(f"invalid gui={section.get('gui')!r}")
    exe_val = section.get("exe", "")
    if exe_val != "launch-kernel.sh" or ";" in exe_val or "/" in exe_val:
        raise ValueError(f"invalid exe={exe_val!r}")
    if section.get("run_from") != "stick":
        raise ValueError(f"invalid run_from={section.get('run_from')!r}")
    if not section.get("name", "").strip() or not section.get("description", "").strip():
        raise ValueError("missing name or description")

    for key, value in section.items():
        combined = f"{key}={value}"
        for forbidden in ("/dev/mtd", "/dev/ubi", "/dev/mmcblk0"):
            if forbidden in combined:
                raise ValueError(f"forbidden flash path in {combined!r}")


class TestBootmenuAppDescriptor(unittest.TestCase):
    """Contract validation for bootmenu-app/app.ini."""

    def test_bootmenu_app_ini_zero_flash_contract(self) -> None:
        ini_path = REPO_ROOT / "bootmenu-app" / "app.ini"
        raw_text = ini_path.read_text(encoding="utf-8")
        validate_app_ini_contract(raw_text)

        tampered_cases = [
            ("data=rw", raw_text.replace("data=none", "data=rw")),
            ("gui=fb", raw_text.replace("gui=none", "gui=fb")),
            ("exe=bad;cmd", raw_text.replace("exe=launch-kernel.sh", "exe=bad;cmd")),
            ("run_from=nand", raw_text.replace("run_from=stick", "run_from=nand")),
        ]
        for label, bad_ini in tampered_cases:
            with self.subTest(tampered=label):
                with self.assertRaises(ValueError):
                    validate_app_ini_contract(bad_ini)


def _find_powershell() -> tuple[str, bool]:
    """Return (ps_exe, is_windows_ps) on Windows, WSL2, or Linux CI."""
    if os.name == "nt":
        ps = shutil.which("powershell.exe") or shutil.which("pwsh")
        if ps:
            return ps, ps.lower().endswith("powershell.exe")
        raise RuntimeError("No PowerShell executable found on Windows PATH")
    pwsh = shutil.which("pwsh")
    if pwsh:
        return pwsh, False
    wsl_win_ps = Path("/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe")
    if wsl_win_ps.is_file():
        return str(wsl_win_ps), True
    raise RuntimeError("Neither pwsh nor Windows powershell.exe found")


def _to_ps_path(path: Path, is_windows_ps: bool) -> str:
    abs_path = os.path.abspath(str(path))
    if os.name == "nt" or not is_windows_ps:
        return abs_path
    match = re.match(r"^/mnt/([a-zA-Z])(/.*)?$", abs_path)
    if match:
        drive = match.group(1).upper()
        rest = (match.group(2) or "\\").replace("/", "\\")
        return f"{drive}:{rest}"
    parent_proc = subprocess.run(
        ["wslpath", "-w", os.path.dirname(abs_path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if parent_proc.returncode == 0 and parent_proc.stdout.strip():
        return parent_proc.stdout.strip().rstrip("\\") + "\\" + os.path.basename(abs_path)
    return abs_path


_WIN_TEMP_IN_WSL_CACHE: Path | None = None


@contextlib.contextmanager
def _ps_accessible_tempdir(is_windows_ps: bool) -> Iterator[Path]:
    """Create a temp dir accessible via local drive path (no UNC) to PowerShell."""
    global _WIN_TEMP_IN_WSL_CACHE
    if os.name != "nt" and is_windows_ps:
        if _WIN_TEMP_IN_WSL_CACHE is None:
            cmd_proc = subprocess.run(
                ["/mnt/c/Windows/System32/cmd.exe", "/c", "echo", "%TEMP%"],
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            win_tmp = cmd_proc.stdout.strip()
            wsl_proc = subprocess.run(
                ["wslpath", "-u", win_tmp],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            _WIN_TEMP_IN_WSL_CACHE = Path(wsl_proc.stdout.strip())
        tmp_path = Path(tempfile.mkdtemp(prefix="sp16_usb_", dir=str(_WIN_TEMP_IN_WSL_CACHE)))
    else:
        tmp_path = Path(tempfile.mkdtemp(prefix="sp16_usb_"))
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


class TestStageUsbGuard(unittest.TestCase):
    """Black-box PowerShell safety guard tests for tools/stage-usb.ps1."""

    STAGE_USB_PS1 = REPO_ROOT / "tools" / "stage-usb.ps1"

    def _run_sandboxed_stage_usb(
        self,
        ps_exe: str,
        is_windows_ps: bool,
        *,
        drive_letter: str,
        source_dir_arg: str,
        mock_drive_type: int,
        mock_fs: str,
        mock_bus: str,
        inject_nul: bool = False,
    ) -> subprocess.CompletedProcess[str]:
        with _ps_accessible_tempdir(is_windows_ps) as runner_dir:
            runner_ps1 = runner_dir / "run_stage_usb_sandbox.ps1"
            runner_ps1.write_text(
                textwrap.dedent(
                    """\
                    param(
                        [string]$ScriptPath,
                        [string]$DriveLetter,
                        [string]$SourceDirArg,
                        [int]$MockDriveType,
                        [string]$MockFs,
                        [string]$MockBus,
                        [int]$InjectNul
                    )
                    $ErrorActionPreference = 'Stop'
                    function Get-CimInstance {
                        param([string]$ClassName, [string]$Filter)
                        [PSCustomObject]@{ DriveType = $MockDriveType; FileSystem = $MockFs }
                    }
                    function Get-Partition {
                        param([string]$DriveLetter)
                        [PSCustomObject]@{ DriveLetter = $DriveLetter }
                    }
                    function Get-Disk {
                        param([Parameter(ValueFromPipeline=$true)]$InputObject)
                        process { [PSCustomObject]@{ BusType = $MockBus } }
                    }
                    $src = $SourceDirArg
                    if ($InjectNul -eq 1) {
                        $src = $SourceDirArg + [char]0 + 'bad'
                    }
                    $driveName = $DriveLetter.TrimEnd(':').ToUpperInvariant()
                    $createdMockDrive = $false
                    if (-not (Get-PSDrive -Name $driveName -ErrorAction SilentlyContinue)) {
                        $null = New-PSDrive -Name $driveName -PSProvider FileSystem -Root ([System.IO.Path]::GetTempPath()) -Scope Script
                        $createdMockDrive = $true
                    }
                    try {
                        & $ScriptPath -DriveLetter $DriveLetter -SourceDir $src -DryRun
                    } finally {
                        if ($createdMockDrive) {
                            Remove-PSDrive -Name $driveName -Force -ErrorAction SilentlyContinue
                        }
                    }
                    """
                ),
                encoding="utf-8",
            )
            cmd = [
                ps_exe,
                "-NoProfile",
            ]
            if is_windows_ps:
                cmd.extend(["-ExecutionPolicy", "Bypass"])
            cmd.extend(
                [
                    "-File",
                    _to_ps_path(runner_ps1, is_windows_ps),
                    "-ScriptPath",
                    _to_ps_path(self.STAGE_USB_PS1, is_windows_ps),
                    "-DriveLetter",
                    drive_letter,
                    "-SourceDirArg",
                    source_dir_arg,
                    "-MockDriveType",
                    str(mock_drive_type),
                    "-MockFs",
                    mock_fs,
                    "-MockBus",
                    mock_bus,
                    "-InjectNul",
                    "1" if inject_nul else "0",
                ]
            )
            return subprocess.run(
                cmd,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )

    def test_real_windows_fixed_drive_c_refused(self) -> None:
        ps_exe, is_windows_ps = _find_powershell()
        if is_windows_ps:
            with _ps_accessible_tempdir(is_windows_ps) as sandbox:
                (sandbox / "payload.bin").write_bytes(b"ok")
                before = snapshot_tree(sandbox)
                cmd = [
                    ps_exe,
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    _to_ps_path(self.STAGE_USB_PS1, is_windows_ps),
                    "-DriveLetter",
                    "C",
                    "-SourceDir",
                    _to_ps_path(sandbox, is_windows_ps),
                    "-DryRun",
                ]
                proc = subprocess.run(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    check=False,
                )
                self.assertNotEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                self.assertIn("DriveType=3", proc.stdout + proc.stderr)
                self.assertEqual(before, snapshot_tree(sandbox))

    def test_sandboxed_stage_usb_guards_happy_and_rejection_vectors(self) -> None:
        ps_exe, is_windows_ps = _find_powershell()

        with _ps_accessible_tempdir(is_windows_ps) as sandbox:
            src_dir = sandbox / "single_file_src"
            src_dir.mkdir()
            (src_dir / "zImage-sp16-dtb").write_bytes(b"\x00" * 64)
            bad_dir = sandbox / "subucom_spi0.0"
            bad_dir.mkdir()
            (bad_dir / "payload.bin").write_bytes(b"ok")
            src_ps = _to_ps_path(src_dir, is_windows_ps)
            bad_dir_ps = _to_ps_path(bad_dir, is_windows_ps)
            before = snapshot_tree(src_dir)
            before_bad = snapshot_tree(bad_dir)

            cases = [
                {
                    "label": "happy_single_file",
                    "src": src_ps,
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": True,
                },
                {
                    "label": "fixed_drive_type3",
                    "src": src_ps,
                    "dtype": 3,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "ntfs_filesystem",
                    "src": src_ps,
                    "dtype": 2,
                    "fs": "NTFS",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "sata_bustype",
                    "src": src_ps,
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "SATA",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "forbidden_existing_subucom",
                    "src": bad_dir_ps,
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "forbidden_subucom",
                    "src": "C:\\subucom_spi0.0",
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "forbidden_dev_mtd",
                    "src": "/dev/mtd0",
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "nul_byte",
                    "src": src_ps,
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": True,
                    "expect_zero": False,
                },
                {
                    "label": "unc_path",
                    "src": "\\\\server\\share\\dir",
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
                {
                    "label": "traversal_dotdot",
                    "src": src_ps + "\\..\\bad",
                    "dtype": 2,
                    "fs": "FAT32",
                    "bus": "USB",
                    "nul": False,
                    "expect_zero": False,
                },
            ]
            cases_json = sandbox / "cases.json"
            cases_json.write_text(json.dumps(cases), encoding="utf-8")
            batch_ps1 = sandbox / "run_batch.ps1"
            batch_ps1.write_text(
                textwrap.dedent(
                    """\
                    param([string]$ScriptPath, [string]$CasesPath)
                    $ErrorActionPreference = 'Stop'
                    $cases = Get-Content -LiteralPath $CasesPath -Raw | ConvertFrom-Json
                    $createdMockDrive = $false
                    if (-not (Get-PSDrive -Name 'E' -ErrorAction SilentlyContinue)) {
                        $null = New-PSDrive -Name 'E' -PSProvider FileSystem -Root ([System.IO.Path]::GetDirectoryName($CasesPath)) -Scope Script
                        $createdMockDrive = $true
                    }
                    $results = @()
                    try {
                        foreach ($c in $cases) {
                            $res = & {
                                $mockType = [int]$c.dtype
                                $mockFs = [string]$c.fs
                                $mockBus = [string]$c.bus
                                function Get-CimInstance {
                                    param([string]$ClassName, [string]$Filter)
                                    [PSCustomObject]@{ DriveType = $mockType; FileSystem = $mockFs }
                                }
                                function Get-Partition {
                                    param([string]$DriveLetter)
                                    [PSCustomObject]@{ DriveLetter = $DriveLetter }
                                }
                                function Get-Disk {
                                    param([Parameter(ValueFromPipeline=$true)]$InputObject)
                                    process { [PSCustomObject]@{ BusType = $mockBus } }
                                }
                                $s = [string]$c.src
                                if ($c.nul) { $s = $s + [char]0 + 'bad' }
                                $global:LASTEXITCODE = 0
                                try {
                                    $txt = (& $ScriptPath -DriveLetter 'E' -SourceDir $s -DryRun 2>&1 | Out-String)
                                    $code = if ($null -eq $LASTEXITCODE) { 0 } else { [int]$LASTEXITCODE }
                                    [PSCustomObject]@{ label = $c.label; rc = $code; out = $txt }
                                } catch {
                                    [PSCustomObject]@{ label = $c.label; rc = 1; out = $_.Exception.Message }
                                }
                            }
                            $results += $res
                        }
                    } finally {
                        if ($createdMockDrive) {
                            Remove-PSDrive -Name 'E' -Force -ErrorAction SilentlyContinue
                        }
                    }
                    $results | ConvertTo-Json -Compress
                    """
                ),
                encoding="utf-8",
            )

            cmd = [ps_exe, "-NoProfile"]
            if is_windows_ps:
                cmd.extend(["-ExecutionPolicy", "Bypass"])
            cmd.extend(
                [
                    "-File",
                    _to_ps_path(batch_ps1, is_windows_ps),
                    "-ScriptPath",
                    _to_ps_path(self.STAGE_USB_PS1, is_windows_ps),
                    "-CasesPath",
                    _to_ps_path(cases_json, is_windows_ps),
                ]
            )
            proc = subprocess.run(
                cmd,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            parsed = json.loads(proc.stdout.strip())
            by_label = {item["label"]: item for item in parsed}

            for case in cases:
                with self.subTest(case=case["label"]):
                    entry = by_label[case["label"]]
                    if case["expect_zero"]:
                        self.assertEqual(entry["rc"], 0, msg=entry["out"])
                        self.assertIn("BusType=USB", entry["out"])
                        self.assertIn("zImage-sp16-dtb", entry["out"])
                    else:
                        self.assertNotEqual(entry["rc"], 0, msg=entry["out"])
                        if case["label"] in (
                            "forbidden_existing_subucom",
                            "forbidden_subucom",
                            "forbidden_dev_mtd",
                        ):
                            self.assertIn(
                                "unsafe flash device reference",
                                entry["out"].lower(),
                                msg=entry["out"],
                            )
            self.assertEqual(before, snapshot_tree(src_dir))
            self.assertEqual(before_bad, snapshot_tree(bad_dir))

    def test_sandboxed_stage_usb_rejects_reparse_point_junction_or_symlink(self) -> None:
        ps_exe, is_windows_ps = _find_powershell()

        with _ps_accessible_tempdir(is_windows_ps) as sandbox:
            target_dir = sandbox / "real_target"
            target_dir.mkdir()
            (target_dir / "payload.bin").write_bytes(b"data")
            link_dir = sandbox / "reparse_src"

            try:
                if is_windows_ps:
                    target_win = _to_ps_path(target_dir, True)
                    link_win = _to_ps_path(link_dir, True)
                    mk_cmd = (
                        ["cmd.exe", "/c", "mklink", "/J", link_win, target_win]
                        if os.name == "nt"
                        else [
                            "/mnt/c/Windows/System32/cmd.exe",
                            "/c",
                            "mklink",
                            "/J",
                            link_win,
                            target_win,
                        ]
                    )
                    mk_proc = subprocess.run(
                        mk_cmd,
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )
                    self.assertEqual(mk_proc.returncode, 0, msg=mk_proc.stdout + mk_proc.stderr)
                else:
                    os.symlink(target_dir, link_dir)

                proc = self._run_sandboxed_stage_usb(
                    ps_exe,
                    is_windows_ps,
                    drive_letter="E",
                    source_dir_arg=_to_ps_path(link_dir, is_windows_ps),
                    mock_drive_type=2,
                    mock_fs="FAT32",
                    mock_bus="USB",
                )
                self.assertNotEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                self.assertIn("reparse point", (proc.stdout + proc.stderr).lower())
            finally:
                if link_dir.exists() or link_dir.is_symlink():
                    if is_windows_ps:
                        link_win = _to_ps_path(link_dir, True)
                        del_cmd = (
                            ["cmd.exe", "/c", "rmdir", link_win]
                            if os.name == "nt"
                            else ["/mnt/c/Windows/System32/cmd.exe", "/c", "rmdir", link_win]
                        )
                        del_proc = subprocess.run(
                            del_cmd,
                            stdin=subprocess.DEVNULL,
                            capture_output=True,
                            text=True,
                            encoding="utf-8",
                            errors="replace",
                            check=False,
                        )
                        if del_proc.returncode != 0:
                            if link_dir.is_symlink():
                                link_dir.unlink()
                            elif link_dir.exists():
                                os.rmdir(link_dir)
                    else:
                        os.unlink(link_dir)


    def test_sandboxed_stage_usb_excludes_preexisting_sha256sums_from_manifest(self) -> None:
        ps_exe, is_windows_ps = _find_powershell()
        with _ps_accessible_tempdir(is_windows_ps) as sandbox:
            src_dir = sandbox / "src"
            src_dir.mkdir()
            (src_dir / "zImage-sp16-dtb").write_bytes(b"\x00" * 64)
            (src_dir / "payload.bin").write_bytes(b"hello world")
            (src_dir / "SHA256SUMS.txt").write_text("cafebabe  old.txt\n", encoding="utf-8")

            drive_root = sandbox / "drive"
            drive_root.mkdir()

            src_ps = _to_ps_path(src_dir, is_windows_ps)
            drive_root_ps = _to_ps_path(drive_root, is_windows_ps)
            stage_ps = _to_ps_path(self.STAGE_USB_PS1, is_windows_ps)

            drive_letter = "Q"
            use_subst = os.name == "nt" or is_windows_ps

            if use_subst:
                subst_proc = subprocess.run(
                    (["cmd.exe", "/c", "subst", f"{drive_letter}:", drive_root_ps]
                     if os.name == "nt"
                     else ["/mnt/c/Windows/System32/cmd.exe", "/c", "subst", f"{drive_letter}:", drive_root_ps]),
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    check=False,
                )
                if subst_proc.returncode != 0:
                    subst_exe = "subst.exe" if os.name == "nt" else "/mnt/c/Windows/System32/subst.exe"
                    subst_proc = subprocess.run(
                        [subst_exe, f"{drive_letter}:", drive_root_ps],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )
                self.assertEqual(subst_proc.returncode, 0, msg=subst_proc.stdout + subst_proc.stderr)

            try:
                if use_subst:
                    runner_ps1 = sandbox / "run_stage_usb_sha.ps1"
                    runner_ps1.write_text(
                        textwrap.dedent(
                            """
                            param(
                                [string]$ScriptPath,
                                [string]$SourceDirArg
                            )
                            $ErrorActionPreference = 'Stop'
                            function Get-CimInstance {
                                param([string]$ClassName, [string]$Filter)
                                [PSCustomObject]@{ DriveType = 2; FileSystem = 'FAT32' }
                            }
                            function Get-Partition {
                                param([string]$DriveLetter)
                                [PSCustomObject]@{ DriveLetter = $DriveLetter }
                            }
                            function Get-Disk {
                                param([Parameter(ValueFromPipeline=$true)]$InputObject)
                                process { [PSCustomObject]@{ BusType = 'USB' } }
                            }
                            & $ScriptPath -DriveLetter '""" + drive_letter + """' -SourceDir $SourceDirArg
                            """
                        ),
                        encoding="utf-8",
                    )
                    cmd = [ps_exe, "-NoProfile"]
                    if is_windows_ps:
                        cmd.extend(["-ExecutionPolicy", "Bypass"])
                    cmd.extend(
                        [
                            "-File",
                            _to_ps_path(runner_ps1, is_windows_ps),
                            "-ScriptPath",
                            stage_ps,
                            "-SourceDirArg",
                            src_ps,
                        ]
                    )
                    proc = subprocess.run(
                        cmd,
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )
                else:
                    runner_ps1 = sandbox / "run_stage_usb_sha.ps1"
                    runner_ps1.write_text(
                        textwrap.dedent(
                            """
                            param(
                                [string]$ScriptPath,
                                [string]$SourceDirArg,
                                [string]$DriveRoot
                            )
                            $ErrorActionPreference = 'Stop'
                            function Get-CimInstance {
                                param([string]$ClassName, [string]$Filter)
                                [PSCustomObject]@{ DriveType = 2; FileSystem = 'FAT32' }
                            }
                            function Get-Partition {
                                param([string]$DriveLetter)
                                [PSCustomObject]@{ DriveLetter = $DriveLetter }
                            }
                            function Get-Disk {
                                param([Parameter(ValueFromPipeline=$true)]$InputObject)
                                process { [PSCustomObject]@{ BusType = 'USB' } }
                            }
                            $driveName = '""" + drive_letter + """'
                            $createdMockDrive = $false
                            if (-not (Get-PSDrive -Name $driveName -ErrorAction SilentlyContinue)) {
                                $null = New-PSDrive -Name $driveName -PSProvider FileSystem -Root $DriveRoot -Scope Script
                                $createdMockDrive = $true
                            }
                            try {
                                & $ScriptPath -DriveLetter '""" + drive_letter + """' -SourceDir $SourceDirArg
                            } finally {
                                if ($createdMockDrive) {
                                    Remove-PSDrive -Name $driveName -Force -ErrorAction SilentlyContinue
                                }
                            }
                            """
                        ),
                        encoding="utf-8",
                    )
                    cmd = [ps_exe, "-NoProfile"]
                    if is_windows_ps:
                        cmd.extend(["-ExecutionPolicy", "Bypass"])
                    cmd.extend(
                        [
                            "-File",
                            _to_ps_path(runner_ps1, is_windows_ps),
                            "-ScriptPath",
                            stage_ps,
                            "-SourceDirArg",
                            src_ps,
                            "-DriveRoot",
                            drive_root_ps,
                        ]
                    )
                    proc = subprocess.run(
                        cmd,
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )

                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

                target_dir = drive_root / "apps" / "live-kernel"
                manifest_path = target_dir / "SHA256SUMS.txt"
                self.assertTrue(manifest_path.is_file(), msg=proc.stdout + proc.stderr)
                manifest_text = manifest_path.read_text(encoding="utf-8")

                for line in manifest_text.splitlines():
                    if not line.strip():
                        continue
                    tokens = line.split()
                    if len(tokens) >= 2:
                        self.assertNotEqual(
                            tokens[-1],
                            "SHA256SUMS.txt",
                            msg=f"self-hash entry found: {line}",
                        )

                import hashlib

                for src_file in sorted(src_dir.rglob("*")):
                    if not src_file.is_file() or src_file.name == "SHA256SUMS.txt":
                        continue
                    rel = src_file.relative_to(src_dir).as_posix()
                    staged_file = target_dir / rel
                    self.assertTrue(staged_file.is_file(), f"missing staged file: {rel}")
                    src_hash = hashlib.sha256(src_file.read_bytes()).hexdigest()
                    dst_hash = hashlib.sha256(staged_file.read_bytes()).hexdigest()
                    self.assertEqual(src_hash, dst_hash, f"digest mismatch for {rel}")

                    found = False
                    for line in manifest_text.splitlines():
                        tokens = line.split()
                        if len(tokens) >= 2 and tokens[-1] == rel:
                            self.assertEqual(tokens[0], dst_hash, f"manifest digest mismatch for {rel}")
                            found = True
                            break
                    self.assertTrue(found, f"missing manifest entry for {rel}")
            finally:
                if use_subst:
                    subprocess.run(
                        (["cmd.exe", "/c", "subst", f"{drive_letter}:", "/D"]
                         if os.name == "nt"
                         else ["/mnt/c/Windows/System32/cmd.exe", "/c", "subst", f"{drive_letter}:", "/D"]),
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )

    def test_sandboxed_stage_usb_bootmenu_app_dir_and_clean_target(self) -> None:
        ps_exe, is_windows_ps = _find_powershell()
        with _ps_accessible_tempdir(is_windows_ps) as sandbox:
            src_dir = sandbox / "src"
            src_dir.mkdir()
            (src_dir / "zImage-sp16-dtb").write_bytes(b"\x00" * 64)
            (src_dir / "payload.bin").write_bytes(b"live-kernel-payload")

            app_dir = sandbox / "bootmenu_app"
            app_dir.mkdir()
            (app_dir / "app.ini").write_text(
                "name=Live Kernel\ndescription=RAM kexec\nexe=launch-kernel.sh\ndata=none\ngui=none\nrun_from=stick\n",
                encoding="utf-8",
            )
            (app_dir / "launch-kernel.sh").write_text(
                "#!/bin/sh\necho launching\n",
                encoding="utf-8",
            )

            drive_root = sandbox / "drive"
            target_dir = drive_root / "apps" / "live-kernel"
            target_dir.mkdir(parents=True)
            stale_file = target_dir / "stale-old-artifact.bin"
            stale_file.write_bytes(b"stale-bytes-must-be-pruned")

            before_src = snapshot_tree(src_dir)
            before_app = snapshot_tree(app_dir)

            src_ps = _to_ps_path(src_dir, is_windows_ps)
            app_ps = _to_ps_path(app_dir, is_windows_ps)
            drive_root_ps = _to_ps_path(drive_root, is_windows_ps)
            stage_ps = _to_ps_path(self.STAGE_USB_PS1, is_windows_ps)

            drive_letter = "Q"
            use_subst = os.name == "nt" or is_windows_ps

            if use_subst:
                subst_proc = subprocess.run(
                    (["cmd.exe", "/c", "subst", f"{drive_letter}:", drive_root_ps]
                     if os.name == "nt"
                     else ["/mnt/c/Windows/System32/cmd.exe", "/c", "subst", f"{drive_letter}:", drive_root_ps]),
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    check=False,
                )
                if subst_proc.returncode != 0:
                    subst_exe = "subst.exe" if os.name == "nt" else "/mnt/c/Windows/System32/subst.exe"
                    subst_proc = subprocess.run(
                        [subst_exe, f"{drive_letter}:", drive_root_ps],
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )
                self.assertEqual(subst_proc.returncode, 0, msg=subst_proc.stdout + subst_proc.stderr)

            try:
                runner_ps1 = sandbox / "run_stage_usb_clean_app.ps1"
                if use_subst:
                    runner_ps1.write_text(
                        textwrap.dedent(
                            """
                            param(
                                [string]$ScriptPath,
                                [string]$SourceDirArg,
                                [string]$BootmenuAppDirArg
                            )
                            $ErrorActionPreference = 'Stop'
                            function Get-CimInstance {
                                param([string]$ClassName, [string]$Filter)
                                [PSCustomObject]@{ DriveType = 2; FileSystem = 'FAT32' }
                            }
                            function Get-Partition {
                                param([string]$DriveLetter)
                                [PSCustomObject]@{ DriveLetter = $DriveLetter }
                            }
                            function Get-Disk {
                                param([Parameter(ValueFromPipeline=$true)]$InputObject)
                                process { [PSCustomObject]@{ BusType = 'USB' } }
                            }
                            & $ScriptPath -DriveLetter '""" + drive_letter + """' -SourceDir $SourceDirArg -BootmenuAppDir $BootmenuAppDirArg -CleanTarget
                            """
                        ),
                        encoding="utf-8",
                    )
                    cmd = [ps_exe, "-NoProfile"]
                    if is_windows_ps:
                        cmd.extend(["-ExecutionPolicy", "Bypass"])
                    cmd.extend(
                        [
                            "-File",
                            _to_ps_path(runner_ps1, is_windows_ps),
                            "-ScriptPath",
                            stage_ps,
                            "-SourceDirArg",
                            src_ps,
                            "-BootmenuAppDirArg",
                            app_ps,
                        ]
                    )
                else:
                    runner_ps1.write_text(
                        textwrap.dedent(
                            """
                            param(
                                [string]$ScriptPath,
                                [string]$SourceDirArg,
                                [string]$BootmenuAppDirArg,
                                [string]$DriveRoot
                            )
                            $ErrorActionPreference = 'Stop'
                            function Get-CimInstance {
                                param([string]$ClassName, [string]$Filter)
                                [PSCustomObject]@{ DriveType = 2; FileSystem = 'FAT32' }
                            }
                            function Get-Partition {
                                param([string]$DriveLetter)
                                [PSCustomObject]@{ DriveLetter = $DriveLetter }
                            }
                            function Get-Disk {
                                param([Parameter(ValueFromPipeline=$true)]$InputObject)
                                process { [PSCustomObject]@{ BusType = 'USB' } }
                            }
                            $driveName = '""" + drive_letter + """'
                            $createdMockDrive = $false
                            if (-not (Get-PSDrive -Name $driveName -ErrorAction SilentlyContinue)) {
                                $null = New-PSDrive -Name $driveName -PSProvider FileSystem -Root $DriveRoot -Scope Script
                                $createdMockDrive = $true
                            }
                            try {
                                & $ScriptPath -DriveLetter '""" + drive_letter + """' -SourceDir $SourceDirArg -BootmenuAppDir $BootmenuAppDirArg -CleanTarget
                            } finally {
                                if ($createdMockDrive) {
                                    Remove-PSDrive -Name $driveName -Force -ErrorAction SilentlyContinue
                                }
                            }
                            """
                        ),
                        encoding="utf-8",
                    )
                    cmd = [ps_exe, "-NoProfile"]
                    if is_windows_ps:
                        cmd.extend(["-ExecutionPolicy", "Bypass"])
                    cmd.extend(
                        [
                            "-File",
                            _to_ps_path(runner_ps1, is_windows_ps),
                            "-ScriptPath",
                            stage_ps,
                            "-SourceDirArg",
                            src_ps,
                            "-BootmenuAppDirArg",
                            app_ps,
                            "-DriveRoot",
                            drive_root_ps,
                        ]
                    )

                proc = subprocess.run(
                    cmd,
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    check=False,
                )
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

                # Stale pre-existing file must have been pruned by -CleanTarget.
                self.assertFalse(stale_file.exists(), "stale file was not pruned by -CleanTarget")

                manifest_path = target_dir / "SHA256SUMS.txt"
                self.assertTrue(manifest_path.is_file(), msg=proc.stdout + proc.stderr)
                manifest_text = manifest_path.read_text(encoding="utf-8")
                manifest_entries: dict[str, str] = {}
                for line in manifest_text.splitlines():
                    if not line.strip():
                        continue
                    tokens = line.split()
                    self.assertEqual(len(tokens), 2, msg=f"unexpected manifest line: {line!r}")
                    self.assertNotEqual(tokens[1], "SHA256SUMS.txt", msg=f"self-hash entry: {line}")
                    manifest_entries[tokens[1]] = tokens[0]

                expected_sources = {
                    "zImage-sp16-dtb": src_dir / "zImage-sp16-dtb",
                    "payload.bin": src_dir / "payload.bin",
                    "app.ini": app_dir / "app.ini",
                    "launch-kernel.sh": app_dir / "launch-kernel.sh",
                }
                self.assertEqual(set(manifest_entries.keys()), set(expected_sources.keys()))
                self.assertNotIn("stale-old-artifact.bin", manifest_entries)

                for rel, orig_path in expected_sources.items():
                    staged_file = target_dir / rel
                    self.assertTrue(staged_file.is_file(), f"missing staged file: {rel}")
                    expected_hash = hashlib.sha256(orig_path.read_bytes()).hexdigest()
                    staged_hash = hashlib.sha256(staged_file.read_bytes()).hexdigest()
                    self.assertEqual(staged_hash, expected_hash, f"digest mismatch for {rel}")
                    self.assertEqual(manifest_entries[rel], staged_hash, f"manifest mismatch for {rel}")

                self.assertEqual([p for p in target_dir.rglob("*.tmp")], [])
                self.assertEqual(before_src, snapshot_tree(src_dir))
                self.assertEqual(before_app, snapshot_tree(app_dir))
            finally:
                if use_subst:
                    subprocess.run(
                        (["cmd.exe", "/c", "subst", f"{drive_letter}:", "/D"]
                         if os.name == "nt"
                         else ["/mnt/c/Windows/System32/cmd.exe", "/c", "subst", f"{drive_letter}:", "/D"]),
                        stdin=subprocess.DEVNULL,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        errors="replace",
                        check=False,
                    )
class TestWave0ExitGateIntegrity(unittest.TestCase):
    """Wave 0 inception doc completeness, placeholder scan, and AGENTS.md size budgets."""

    def test_inception_docs_exist_and_zero_placeholders(self) -> None:
        required_docs = [
            "PRD.md",
            "ADR-001-strategy-a-zero-flash-ram-kexec.md",
            "ADR-002-mainline-6-12-lts-and-zero-uart-diagnostics.md",
            "ADR-003-monorepo-pinned-refs-and-sod-boundaries.md",
            "LOADER-ABI-CONTRACT.md",
            "THREAT-MODEL.md",
            "USER-WORKFLOW-MATRIX.md",
        ]
        for filename in required_docs:
            doc_path = DOCS_INCEPTION_DIR / filename
            self.assertTrue(doc_path.is_file(), f"Missing required inception doc: {doc_path}")
            self.assertGreater(doc_path.stat().st_size, 0, f"Empty inception doc: {doc_path}")

        matrix_path = DOCS_INCEPTION_DIR / "SPEC-TO-TEST-MATRIX.md"
        if matrix_path.exists():
            self.assertTrue(matrix_path.is_file())
            self.assertGreater(matrix_path.stat().st_size, 0)

        for md_path in sorted(DOCS_INCEPTION_DIR.glob("*.md")):
            text = md_path.read_text(encoding="utf-8")
            match = PLACEHOLDER_RE.search(text)
            self.assertIsNone(
                match,
                f"Placeholder marker found in {md_path.name}: {match.group(0) if match else ''}",
            )

    def test_all_agents_md_within_byte_budget(self) -> None:
        agent_files = [
            REPO_ROOT / "AGENTS.md",
            REPO_ROOT / "loader" / "AGENTS.md",
            REPO_ROOT / "kernel" / "AGENTS.md",
            REPO_ROOT / "tools" / "AGENTS.md",
            REPO_ROOT / "tests" / "AGENTS.md",
        ]
        for agent_path in agent_files:
            with self.subTest(path=agent_path.relative_to(REPO_ROOT).as_posix()):
                self.assertTrue(agent_path.is_file(), f"Missing AGENTS.md: {agent_path}")
                size = agent_path.stat().st_size
                self.assertGreater(size, 500, f"{agent_path} size {size} <= 500 bytes")
                self.assertLess(size, 6000, f"{agent_path} size {size} >= 6000 bytes")


if __name__ == "__main__":
    unittest.main()
