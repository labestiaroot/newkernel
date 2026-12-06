"""Wave 0 forensic black-box and adversarial boundary gate tests for newkernel.

All tests execute real CLI tools or parse declarative data/lock artifacts inside
isolated tempfile sandboxes, verifying both exit codes and SHA-256 disk
immutability on rejection paths. Adversarial clean-room vectors are synthesized
dynamically at runtime so this test file itself stays INV-FW-03 clean-room safe.
"""
import configparser
import hashlib
import json
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
DOCS_INCEPTION_DIR = REPO_ROOT / "docs" / "00-inception"

PLACEHOLDER_RE = re.compile(r"\b(?:TODO|TBD|FIXME)\b")
SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+$")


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
        with tempfile.TemporaryDirectory() as tmpdir:
            missing = Path(tmpdir) / "nonexistent-dir"
            proc = run_tool("check-cleanroom.py", "--root", str(missing))
            self.assertEqual(proc.returncode, 1)
            self.assertIn("Root directory not found", proc.stderr)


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


class TestGovernanceAndLockfiles(unittest.TestCase):
    """Schema and contract checks for craftsman.config.json and upstream lockfiles."""

    def test_craftsman_config_contract(self) -> None:
        cfg = json.loads((REPO_ROOT / "craftsman.config.json").read_text(encoding="utf-8"))
        self.assertEqual(cfg.get("version"), "0.4.1")
        self.assertEqual(cfg.get("orchestration", {}).get("quotaProfile"), "balanced")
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
        self.assertIs(lock.get("preemptRt"), True)
        self.assertEqual(lock.get("gpuStack"), "etnaviv")
        self.assertEqual(lock.get("configFragment"), "kernel/configs/sp16.config")
        self.assertEqual(lock.get("dts"), "kernel/dts/imx6q-toraiz-sp16.dts")


class TestBootmenuAppDescriptor(unittest.TestCase):
    """Contract validation for bootmenu-app/app.ini."""

    def test_bootmenu_app_ini_zero_flash_contract(self) -> None:
        ini_path = REPO_ROOT / "bootmenu-app" / "app.ini"
        raw_text = ini_path.read_text(encoding="utf-8")

        parser = configparser.ConfigParser(interpolation=None)
        parser.read_string("[bootmenu]\n" + raw_text)
        section = parser["bootmenu"]

        self.assertEqual(section.get("data"), "none")
        self.assertEqual(section.get("gui"), "none")
        self.assertEqual(section.get("exe"), "launch-kernel.sh")
        self.assertEqual(section.get("run_from"), "stick")
        self.assertTrue(section.get("name", "").strip())
        self.assertTrue(section.get("description", "").strip())

        for key, value in section.items():
            combined = f"{key}={value}"
            self.assertNotIn("/dev/mtd", combined)
            self.assertNotIn("/dev/ubi", combined)
            self.assertNotIn("/dev/mmcblk0", combined)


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
