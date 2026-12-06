"""Wave 6 forensic QA certification suite for release, supply-chain pinning, and security.

Verifies SHA-pinned GitHub Actions workflows, SHA-256-pinned toolchain Dockerfiles,
deterministic release bundle/SBOM/attestation workflow contract, and VERSION/CHANGELOG
release readiness without external Python dependencies or sibling repo assumptions.
"""
from __future__ import annotations

import re
import subprocess
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
WORKFLOWS_DIR = REPO_ROOT / ".github" / "workflows"
TOOLCHAIN_DIR = REPO_ROOT / "toolchain"
TOOLS_DIR = REPO_ROOT / "tools"

PINNED_ACTION_RE = re.compile(
    r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_./-]+@[0-9a-f]{40}(?:\s+#.*)?$"
)
PINNED_FROM_RE = re.compile(r"^FROM\s+\S+@sha256:[0-9a-f]{64}$")
SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+$")


def extract_yaml_uses_targets(yml_text: str) -> list[str]:
    """Extract all step ``uses:`` targets from a GitHub Actions workflow file."""
    targets: list[str] = []
    for raw_line in yml_text.splitlines():
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        match = re.match(r"^(?:-\s*)?uses:\s*(.+)$", stripped)
        if match:
            targets.append(match.group(1).strip())
    return targets


def extract_dockerfile_from_lines(dockerfile_text: str) -> list[str]:
    """Extract all ``FROM ...`` directives from a Dockerfile."""
    from_lines: list[str] = []
    for raw_line in dockerfile_text.splitlines():
        stripped = raw_line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        if stripped.upper().startswith("FROM "):
            from_lines.append(stripped)
    return from_lines


class TestWave6WorkflowAndContainerPinning(unittest.TestCase):
    """Supply-chain pinning gates for GitHub Actions and toolchain Dockerfiles."""

    def test_all_workflow_actions_pinned_to_40_hex_sha(self) -> None:
        for wf_name in ("ci.yml", "hil.yml", "release.yml"):
            wf_path = WORKFLOWS_DIR / wf_name
            self.assertTrue(wf_path.is_file(), f"Missing workflow: {wf_path}")
            uses_targets = extract_yaml_uses_targets(wf_path.read_text(encoding="utf-8"))
            self.assertGreater(len(uses_targets), 0, f"No uses: entries in {wf_name}")
            for target in uses_targets:
                with self.subTest(workflow=wf_name, uses=target):
                    self.assertRegex(
                        target,
                        PINNED_ACTION_RE,
                        f"Unpinned action in {wf_name}: {target!r}",
                    )

    def test_all_toolchain_dockerfiles_pinned_by_sha256_digest(self) -> None:
        for tc_name in ("stock-3.0.101", "mainline-6.12"):
            df_path = TOOLCHAIN_DIR / tc_name / "Dockerfile"
            self.assertTrue(df_path.is_file(), f"Missing Dockerfile: {df_path}")
            from_lines = extract_dockerfile_from_lines(df_path.read_text(encoding="utf-8"))
            self.assertGreater(len(from_lines), 0, f"No FROM in {tc_name}/Dockerfile")
            for from_line in from_lines:
                with self.subTest(toolchain=tc_name, directive=from_line):
                    self.assertRegex(
                        from_line,
                        PINNED_FROM_RE,
                        f"Unpinned FROM in {tc_name}/Dockerfile: {from_line!r}",
                    )


class TestWave6ReleaseWorkflowContract(unittest.TestCase):
    """Verify deterministic release bundle, SPDX 2.3 SBOM, attestation, and draft gate."""

    def test_release_workflow_stages_bundle_sbom_provenance_and_draft(self) -> None:
        rel_path = WORKFLOWS_DIR / "release.yml"
        self.assertTrue(rel_path.is_file(), f"Missing {rel_path}")
        text = rel_path.read_text(encoding="utf-8")

        uses_targets = extract_yaml_uses_targets(text)
        self.assertTrue(
            any(
                t.startswith("actions/attest-build-provenance@") and PINNED_ACTION_RE.match(t)
                for t in uses_targets
            ),
            "release.yml must pin actions/attest-build-provenance to a 40-hex commit SHA",
        )

        required_fragments = (
            "- 'v*'",
            "contents: write",
            "id-token: write",
            "attestations: write",
            "stock-kbuild/build-symvers.sh",
            "loader/build-loader.sh",
            "kernel/build.sh",
            "bootmenu-app/launch-kernel.sh",
            "apps/live-kernel/launch-kernel.sh",
            "bootmenu-app/app.ini",
            "SHA256SUMS.txt",
            "SPDX-2.3",
            "gh release create",
            "--draft",
            "--verify-tag",
        )
        for fragment in required_fragments:
            with self.subTest(fragment=fragment):
                self.assertIn(fragment, text)


class TestWave6VersionAndChangelogCertification(unittest.TestCase):
    """Verify VERSION 1.0.0 matches CHANGELOG.md via tools/changelog.py."""

    def test_version_1_0_0_changelog_gate_and_notes(self) -> None:
        version_path = REPO_ROOT / "VERSION"
        self.assertTrue(version_path.is_file(), f"Missing {version_path}")
        version = version_path.read_text(encoding="utf-8").strip()
        self.assertRegex(version, SEMVER_RE)
        self.assertEqual(version, "1.0.0")

        check_proc = subprocess.run(
            [sys.executable, str(TOOLS_DIR / "changelog.py"), "--check", version],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        self.assertEqual(check_proc.returncode, 0, msg=check_proc.stdout + check_proc.stderr)

        notes_proc = subprocess.run(
            [sys.executable, str(TOOLS_DIR / "changelog.py"), version],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )
        self.assertEqual(notes_proc.returncode, 0, msg=notes_proc.stdout + notes_proc.stderr)
        self.assertTrue(notes_proc.stdout.strip())


if __name__ == "__main__":
    unittest.main()
