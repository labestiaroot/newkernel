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


def _parse_scalar(value: str):
    value = value.strip()
    if not value:
        return None
    if (value.startswith('"') and value.endswith('"')) or (
        value.startswith("'") and value.endswith("'")
    ):
        return value[1:-1]
    low = value.lower()
    if low in ("true", "yes", "on"):
        return True
    if low in ("false", "no", "off"):
        return False
    if low in ("null", "~"):
        return None
    if value.startswith("[") and value.endswith("]"):
        inner = value[1:-1].strip()
        if not inner:
            return []
        return [_parse_scalar(x.strip()) for x in inner.split(",")]
    try:
        return int(value)
    except ValueError:
        pass
    try:
        return float(value)
    except ValueError:
        pass
    return value


def _first_nonblank(lines, i):
    n = len(lines)
    while i < n and lines[i].strip() == "":
        i += 1
    return i


def _indent(line: str) -> int:
    return len(line) - len(line.lstrip(" "))


_BLOCK_SCALARS = {"|", ">", "|-", ">-", "|+", ">+", "|2", ">2"}


def _parse_map(lines, i, indent):
    result = {}
    n = len(lines)
    while True:
        i = _first_nonblank(lines, i)
        if i >= n:
            break
        ind = _indent(lines[i])
        if ind < indent or ind > indent:
            break
        if lines[i].lstrip().startswith("- "):
            break
        stripped = lines[i].strip()
        if stripped.startswith("#"):
            i += 1
            continue
        if ":" not in stripped:
            break
        key, _sep, val = stripped.partition(":")
        key = key.strip()
        val = val.strip()
        i += 1
        if val == "":
            child, i = _parse_node(lines, i, indent + 1)
            result[key] = child if child is not None else {}
        elif val in _BLOCK_SCALARS or val.startswith("|") or val.startswith(">"):
            block_lines = []
            block_indent = None
            while i < n:
                if lines[i].strip() == "":
                    block_lines.append("")
                    i += 1
                    continue
                ind2 = _indent(lines[i])
                if ind2 <= indent:
                    break
                if block_indent is None:
                    block_indent = ind2
                if ind2 < block_indent:
                    break
                block_lines.append(lines[i][block_indent:])
                i += 1
            if val.startswith(">"):
                result[key] = " ".join(x for x in block_lines).strip()
            else:
                result[key] = "\n".join(block_lines).rstrip("\n")
        else:
            result[key] = _parse_scalar(val)
    return result, i


def _parse_seq(lines, i, indent):
    result = []
    n = len(lines)
    while True:
        i = _first_nonblank(lines, i)
        if i >= n:
            break
        ind = _indent(lines[i])
        if ind < indent or ind > indent:
            break
        if not lines[i].lstrip().startswith("- "):
            break
        content_indent = indent + 2
        rest = lines[i].strip()[1:].strip()
        if ":" not in rest:
            result.append(_parse_scalar(rest))
            i += 1
            continue
        collected = [" " * content_indent + rest]
        i += 1
        while i < n:
            if lines[i].strip() == "":
                collected.append(lines[i])
                i += 1
                continue
            if _indent(lines[i]) <= indent:
                break
            collected.append(lines[i])
            i += 1
        obj, _ = _parse_map(collected, 0, content_indent)
        result.append(obj)
    return result, i


def _parse_node(lines, i, min_indent=0):
    i = _first_nonblank(lines, i)
    if i >= len(lines):
        return None, i
    ind = _indent(lines[i])
    if ind < min_indent:
        return None, i
    if lines[i].lstrip().startswith("- "):
        return _parse_seq(lines, i, ind)
    return _parse_map(lines, i, ind)


def _parse_yaml_stdlib(text: str):
    lines = text.split("\n")
    # Drop a trailing empty from final newline without affecting content.
    if lines and lines[-1] == "":
        lines = lines[:-1]
    obj, _ = _parse_node(lines, 0, 0)
    return obj if obj is not None else {}


def _load_workflow(path: Path):
    text = path.read_text(encoding="utf-8")
    try:
        import yaml  # type: ignore

        return yaml.safe_load(text)
    except Exception:
        return _parse_yaml_stdlib(text)


def _triggers(doc: dict):
    if not isinstance(doc, dict):
        return {}
    if "on" in doc:
        return doc.get("on") or {}
    # PyYAML 1.1 parses unquoted 'on' as boolean True.
    if True in doc:
        return doc.get(True) or {}
    return {}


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
        wf_paths = sorted(WORKFLOWS_DIR.glob("*.yml"))
        self.assertGreater(len(wf_paths), 0)
        for wf_path in wf_paths:
            wf_name = wf_path.name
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
        # --- release.yml structured assertions ---
        rel_path = WORKFLOWS_DIR / "release.yml"
        self.assertTrue(rel_path.is_file(), f"Missing {rel_path}")
        release_doc = _load_workflow(rel_path)
        self.assertIsInstance(release_doc, dict)

        triggers = _triggers(release_doc)
        self.assertIsInstance(triggers, dict)
        push_triggers = triggers.get("push", {})
        self.assertIsInstance(push_triggers, dict)
        self.assertIn("v*", push_triggers.get("tags", []))

        jobs = release_doc.get("jobs", {})
        self.assertIn("release", jobs)
        release_job = jobs["release"]
        self.assertIsInstance(release_job, dict)

        # permissions may be top-level or job-level
        perms = release_job.get("permissions")
        if not perms:
            perms = release_doc.get("permissions")
        self.assertIsInstance(perms, dict)
        self.assertEqual(perms.get("contents"), "write")
        self.assertEqual(perms.get("id-token"), "write")
        self.assertEqual(perms.get("attestations"), "write")

        steps = release_job.get("steps", [])
        self.assertIsInstance(steps, list)
        step_runs = [s.get("run", "") for s in steps if isinstance(s, dict)]
        self.assertTrue(any("check-markdown-links.py" in str(r) for r in step_runs))
        self.assertTrue(any("qemu-smoke.sh" in str(r) for r in step_runs))

        spdx_runs = [r for r in step_runs if "SPDX" in str(r)]
        self.assertTrue(spdx_runs, "release.yml must build an SPDX SBOM")
        self.assertTrue(
            any("2026-12-06T00:00:00Z" in str(r) for r in spdx_runs),
            "SPDX SBOM must use deterministic timestamp 2026-12-06T00:00:00Z",
        )

        attest_steps = [
            s for s in steps
            if isinstance(s, dict) and str(s.get("uses", "")).startswith("actions/attest-build-provenance@")
        ]
        self.assertTrue(attest_steps, "release.yml must invoke attest-build-provenance")
        self.assertTrue(
            any("github.event.repository.private == false" in str(s.get("if", "")) for s in attest_steps),
            "attest-build-provenance must be gated on repository private == false",
        )

        self.assertTrue(
            any("gh release create" in str(r) and "--draft" in str(r) for r in step_runs),
            "release.yml must create a draft GitHub release",
        )

        # --- ci.yml structured assertions ---
        ci_path = WORKFLOWS_DIR / "ci.yml"
        self.assertTrue(ci_path.is_file(), f"Missing {ci_path}")
        ci_doc = _load_workflow(ci_path)
        self.assertIsInstance(ci_doc, dict)

        concurrency = ci_doc.get("concurrency")
        self.assertIsInstance(concurrency, dict)
        self.assertTrue(concurrency.get("cancel-in-progress") is True)

        ci_jobs = ci_doc.get("jobs", {})
        self.assertIsInstance(ci_jobs, dict)
        for job_name in ("tests", "sanitizers", "stock-kbuild", "loader", "kernel-6-12"):
            self.assertIn(job_name, ci_jobs, f"ci.yml missing job {job_name}")
            needs = ci_jobs[job_name].get("needs")
            needs_list = needs if isinstance(needs, list) else ([needs] if needs is not None else [])
            self.assertIn("lint", needs_list, f"{job_name} must need lint")
            self.assertIn("cleanroom", needs_list, f"{job_name} must need cleanroom")

        sanitizers_matrix = ci_jobs["sanitizers"].get("strategy", {}).get("matrix", {})
        self.assertEqual(sanitizers_matrix.get("compiler"), ["gcc", "clang"])

        artifact_verify = ci_jobs.get("artifact-verify")
        self.assertIsInstance(artifact_verify, dict)
        av_steps = artifact_verify.get("steps", [])
        download_steps = [
            s for s in av_steps
            if isinstance(s, dict) and str(s.get("uses", "")).startswith("actions/download-artifact@")
        ]
        self.assertGreaterEqual(len(download_steps), 3, "artifact-verify must download all 3 build artifacts")
        av_runs = [s.get("run", "") for s in av_steps if isinstance(s, dict)]
        self.assertTrue(
            any("tests/run-all.sh" in str(r) for r in av_runs),
            "artifact-verify must run tests/run-all.sh",
        )

        self.assertIn("qemu-smoke", ci_jobs, "ci.yml must define qemu-smoke job")

        # --- ci-images.yml and nightly-hardening.yml ---
        for wf_name in ("ci-images.yml", "nightly-hardening.yml"):
            wf_path = WORKFLOWS_DIR / wf_name
            self.assertTrue(wf_path.is_file(), f"Missing {wf_path}")
            parsed = _load_workflow(wf_path)
            self.assertIsInstance(parsed, dict, f"{wf_name} must parse cleanly")
            text = wf_path.read_text(encoding="utf-8")
            self.assertNotIn("docker/setup-buildx-action", text, f"{wf_name} must have zero docker/setup-buildx-action references")

        # all uses: across ALL workflows remain 40-char SHA pinned
        for wf_path in sorted(WORKFLOWS_DIR.glob("*.yml")):
            uses_targets = extract_yaml_uses_targets(wf_path.read_text(encoding="utf-8"))
            self.assertGreater(len(uses_targets), 0, f"No uses: entries in {wf_path.name}")
            for target in uses_targets:
                with self.subTest(workflow=wf_path.name, uses=target):
                    self.assertRegex(target, PINNED_ACTION_RE)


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
