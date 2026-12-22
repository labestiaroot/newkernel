"""Wave 6 forensic QA certification suite for release, supply-chain pinning, and security.

Verifies SHA-pinned GitHub Actions workflows, SHA-256-pinned toolchain Dockerfiles,
deterministic release bundle/SBOM/attestation workflow contract, and VERSION/CHANGELOG
release readiness without external Python dependencies or sibling repo assumptions.
"""
from __future__ import annotations

import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import unittest
from contextlib import contextmanager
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
    if value == "{}":
        return {}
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


def assert_workflow_uses_pinned(
    case: unittest.TestCase, wf_name: str, uses_targets: list[str]
) -> None:
    """Enforce 40-hex SHA pinning for every ``uses:`` entry in one workflow.

    ``cd-automerge.yml`` intentionally declares zero third-party actions (the
    most secure case), while ``ci.yml`` and ``release.yml`` must keep at least
    one pinned action so the gate cannot silently pass on an empty file.
    """
    for target in uses_targets:
        with case.subTest(workflow=wf_name, uses=target):
            case.assertRegex(
                target,
                PINNED_ACTION_RE,
                f"Unpinned action in {wf_name}: {target!r}",
            )
    if wf_name == "cd-automerge.yml":
        case.assertEqual(uses_targets, [], "cd-automerge.yml must not use third-party actions")
    elif wf_name in {"ci.yml", "release.yml"}:
        case.assertGreater(len(uses_targets), 0, f"{wf_name} must declare at least one uses: action")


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


class _PosixRunner:
    """Run POSIX commands natively, or through WSL on Windows.

    The CD auto-merge logic shells out to ``gh``. On Windows a ``gh.cmd`` shim
    is never resolved by ``CreateProcess`` (it only appends ``.exe``), so a
    native run would invoke a real ``gh.exe`` from PATH. Executing the logic in
    a POSIX environment guarantees the temp shim is the ``gh`` that runs.
    """

    def __init__(self) -> None:
        self.wsl_exe: str | None = None
        if os.name == "nt":
            self.wsl_exe = shutil.which("wsl.exe") or shutil.which("wsl")

    @property
    def available(self) -> bool:
        return os.name != "nt" or bool(self.wsl_exe)

    def to_posix(self, path: Path) -> str:
        resolved = Path(path).resolve()
        if os.name != "nt":
            return str(resolved)
        text = str(resolved)
        if self.wsl_exe:
            proc = subprocess.run(
                [self.wsl_exe, "--exec", "wslpath", "-u", text],
                capture_output=True,
                text=True,
                encoding="utf-8",
                check=False,
            )
            if proc.returncode == 0 and proc.stdout.strip():
                return proc.stdout.strip()
        return "/mnt/" + text[0].lower() + text[2:].replace("\\", "/")

    def run(self, argv: list[str]) -> subprocess.CompletedProcess[str]:
        if os.name == "nt":
            assert self.wsl_exe is not None
            argv = [self.wsl_exe, "--exec", *argv]
        return subprocess.run(
            argv,
            capture_output=True,
            text=True,
            encoding="utf-8",
            check=False,
        )


_POSIX = _PosixRunner()


class TestWave6WorkflowAndContainerPinning(unittest.TestCase):
    """Supply-chain pinning gates for GitHub Actions and toolchain Dockerfiles."""

    def test_all_workflow_actions_pinned_to_40_hex_sha(self) -> None:
        wf_paths = sorted(WORKFLOWS_DIR.glob("*.yml"))
        self.assertGreater(len(wf_paths), 0)
        for wf_path in wf_paths:
            wf_name = wf_path.name
            uses_targets = extract_yaml_uses_targets(wf_path.read_text(encoding="utf-8"))
            assert_workflow_uses_pinned(self, wf_name, uses_targets)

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

        # Top-level permissions must include contents: read and pull-requests: read
        ci_perms = ci_doc.get("permissions", {})
        self.assertIsInstance(ci_perms, dict)
        self.assertEqual(ci_perms.get("contents"), "read")
        self.assertEqual(ci_perms.get("pull-requests"), "read")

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
            if wf_name == "ci-images.yml":
                img_push = _triggers(parsed).get("push", {})
                self.assertIsInstance(img_push, dict)
                self.assertEqual(
                    img_push.get("branches"),
                    ["main"],
                    "ci-images.yml push trigger must be restricted to main to prevent feature branches overwriting :latest",
                )

        # all uses: across ALL workflows remain 40-char SHA pinned
        for wf_path in sorted(WORKFLOWS_DIR.glob("*.yml")):
            uses_targets = extract_yaml_uses_targets(wf_path.read_text(encoding="utf-8"))
            assert_workflow_uses_pinned(self, wf_path.name, uses_targets)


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


class TestWave6CdAutoMergeWorkflow(unittest.TestCase):
    """Executable forensic QA for cd-automerge.yml: YAML contract + live decision execution."""

    WORKFLOW = WORKFLOWS_DIR / "cd-automerge.yml"

    FAKE_GH_SHIM = '''#!/usr/bin/env python3
import json
import os
import sys

log = os.environ.get("FAKE_GH_LOG")
fixture_path = os.environ.get("FAKE_GH_FIXTURE")
argv = sys.argv[1:]
if log:
    with open(log, "a", encoding="utf-8") as fh:
        fh.write(json.dumps(argv))
        fh.write(chr(10))
fixture = {}
if fixture_path:
    with open(fixture_path, "r", encoding="utf-8") as fh:
        fixture = json.load(fh)

if argv[:1] == ["api"]:
    joined = " ".join(str(x) for x in argv)
    if "pulls" in joined:
        # REST pulls endpoint under --paginate --slurp returns an array of pages.
        print(json.dumps([fixture.get("prs", [])]))
        raise SystemExit(0)
    print(json.dumps(fixture.get("check_runs", {"total_count": 0, "check_runs": []})))
    raise SystemExit(0)
if argv[:2] == ["pr", "merge"]:
    merge = fixture.get("merge", {"stdout": "merged", "stderr": "", "rc": 0})
    sys.stdout.write(merge.get("stdout", ""))
    sys.stderr.write(merge.get("stderr", ""))
    raise SystemExit(int(merge.get("rc", 0)))

sys.stderr.write("unexpected gh invocation: " + repr(argv))
raise SystemExit(2)
'''

    # Runs inside the POSIX environment (native Linux or WSL): puts the temp
    # shim first on PATH, proves it wins over any real gh, then executes the
    # decision script taken verbatim from the workflow.
    DRIVER_SH = '''#!/bin/sh
set -eu
SANDBOX="$1"
FIXTURE="$2"
LOG="$3"
REPO_ARG="$4"
HEAD_SHA_ARG="$5"
cd "$SANDBOX"
chmod +x bin/gh
PATH="$SANDBOX/bin:$PATH"
export PATH
FAKE_GH_FIXTURE="$FIXTURE"
FAKE_GH_LOG="$LOG"
REPO="$REPO_ARG"
HEAD_SHA="$HEAD_SHA_ARG"
ALLOWED_AUTHORS="${6:-}"
export FAKE_GH_FIXTURE FAKE_GH_LOG REPO HEAD_SHA ALLOWED_AUTHORS
resolved=$(command -v gh)
if [ "$resolved" != "$SANDBOX/bin/gh" ]; then
    echo "fake gh is not first on PATH: $resolved" >&2
    exit 99
fi
if command -v python3 >/dev/null 2>&1; then
    PYTHON=python3
else
    PYTHON=python
fi
exec "$PYTHON" decision.py
'''

    @staticmethod
    def _robust_rmtree(path: Path) -> None:
        for attempt in range(10):
            try:
                shutil.rmtree(path)
                return
            except OSError:
                if attempt == 9:
                    shutil.rmtree(path, ignore_errors=True)
                    return
                time.sleep(0.05)

    def _load(self) -> dict:
        self.assertTrue(self.WORKFLOW.is_file(), f"Missing {self.WORKFLOW}")
        doc = _load_workflow(self.WORKFLOW)
        self.assertIsInstance(doc, dict)
        return doc

    def _extract_inline_python(self, doc: dict) -> str:
        jobs = doc.get("jobs", {})
        self.assertIn("auto-merge", jobs)
        steps = jobs["auto-merge"].get("steps", [])
        self.assertIsInstance(steps, list)
        run_blocks = [s.get("run", "") for s in steps if isinstance(s, dict) and "run" in s]
        self.assertTrue(run_blocks, "auto-merge job must contain a run step")
        run_block = run_blocks[0]
        self.assertIn("set -euo pipefail", run_block)
        marker = "python3 - <<'PY'"
        self.assertIn(marker, run_block)
        after = run_block.split(marker, 1)[1]
        # The heredoc body ends at a line that is exactly "PY" (possibly indented).
        lines = after.splitlines()
        body_lines = []
        found_end = False
        for line in lines:
            if line.strip() == "PY":
                found_end = True
                break
            body_lines.append(line)
        self.assertTrue(found_end, "Inline python heredoc terminator PY not found")
        non_empty = [l for l in body_lines if l.strip()]
        self.assertTrue(non_empty, "Inline python heredoc body is empty")
        min_indent = min(len(l) - len(l.lstrip(" ")) for l in non_empty)
        stripped = [l[min_indent:] if len(l) >= min_indent else l for l in body_lines]
        script = "\n".join(stripped).rstrip() + "\n"
        # Sanity: must be the real decision script, not a placeholder.
        compile(script, "<cd-automerge-inline>", "exec")
        return script

    def _run_decision(self, script: str, *, fixture: dict, repo: str, head_sha: str, allowed_authors: str = "") -> tuple[subprocess.CompletedProcess[str], list[list[str]]]:
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to execute the auto-merge logic")
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_cdmerge_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "gh").write_text(self.FAKE_GH_SHIM, encoding="utf-8", newline="\n")
            fixture_path = sandbox / "fixture.json"
            fixture_path.write_text(json.dumps(fixture), encoding="utf-8", newline="\n")
            log_path = sandbox / "gh_calls.jsonl"
            script_path = sandbox / "decision.py"
            script_path.write_text(script, encoding="utf-8", newline="\n")
            driver_path = sandbox / "driver.sh"
            driver_path.write_text(self.DRIVER_SH, encoding="utf-8", newline="\n")

            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(driver_path),
                    _POSIX.to_posix(sandbox),
                    _POSIX.to_posix(fixture_path),
                    _POSIX.to_posix(log_path),
                    repo,
                    head_sha,
                    allowed_authors,
                ]
            )
            calls: list[list[str]] = []
            if log_path.is_file():
                for line in log_path.read_text(encoding="utf-8").splitlines():
                    if line.strip():
                        calls.append(json.loads(line))
            return proc, calls
        finally:
            self._robust_rmtree(sandbox)

    def _pr(self, *, number: int = 42, head_sha: str = "a" * 40, draft: bool = False,
            labels: list[str] | None = None, association: str = "OWNER",
            head_owner: str = "octo", head_full_name: str | None = None,
            author_login: str = "octo") -> dict:
        head_repo: dict = {"owner": {"login": head_owner}}
        if head_full_name is not None:
            head_repo["full_name"] = head_full_name
        return {
            "number": number,
            "draft": draft,
            "user": {"login": author_login},
            "labels": [{"name": name} for name in (labels or [])],
            "author_association": association,
            "head": {"sha": head_sha, "repo": head_repo},
        }

    def _check_runs(self, runs: list[dict]) -> dict:
        return {"total_count": len(runs), "check_runs": runs}

    def test_yaml_contract_triggers_permissions_and_injection_guards(self) -> None:
        doc = self._load()
        text = self.WORKFLOW.read_text(encoding="utf-8")

        # Triggers on workflow_run for CI completed.
        triggers = _triggers(doc)
        self.assertIsInstance(triggers, dict)
        wf_run = triggers.get("workflow_run")
        self.assertIsInstance(wf_run, dict)
        self.assertEqual(wf_run.get("workflows"), ["CI"])
        self.assertEqual(wf_run.get("types"), ["completed"])

        # Job-level least-privilege permissions.
        job = doc.get("jobs", {}).get("auto-merge")
        self.assertIsInstance(job, dict)
        self.assertEqual(
            job.get("permissions"),
            {"actions": "write", "contents": "write", "pull-requests": "write", "checks": "read"},
        )
        # Top-level permissions must stay empty (least privilege).
        self.assertEqual(doc.get("permissions"), {})

        # Zero unpinned third-party actions.
        uses_targets = extract_yaml_uses_targets(text)
        for target in uses_targets:
            self.assertRegex(target, PINNED_ACTION_RE, f"Unpinned action: {target!r}")
        self.assertEqual(uses_targets, [], "cd-automerge.yml should not use third-party actions")

        # Zero ${{ ... }} interpolation inside any run: block (CWE-78 guard).
        run_blocks = [
            step["run"]
            for step in job.get("steps", [])
            if isinstance(step, dict) and isinstance(step.get("run"), str)
        ]
        self.assertTrue(run_blocks, "auto-merge job must contain a run step")
        for run_block in run_blocks:
            self.assertNotIn("${{", run_block, "run: blocks must never interpolate GitHub Actions expressions (CWE-78)")
            self.assertNotIn("}}", run_block)

        # Untrusted context reaches the script through env: only.
        step = job["steps"][0]
        self.assertEqual(step.get("env", {}).get("REPO"), "${{ github.repository }}")
        self.assertEqual(step.get("env", {}).get("HEAD_SHA"), "${{ github.event.workflow_run.head_sha }}")
        self.assertIn(
            "github.event.workflow_run.head_repository.full_name == github.repository",
            str(job.get("if", "")),
            "auto-merge job if: must short-circuit fork PRs before starting a runner",
        )
        allowed_authors_raw = str(step.get("env", {}).get("ALLOWED_AUTHORS", ""))
        allowed_authors = {u.strip().lower() for u in allowed_authors_raw.split(",") if u.strip()}
        self.assertEqual(
            allowed_authors,
            {"labestiaroot", "hdslave", "tristantinus", "jpanneton"},
            f"ALLOWED_AUTHORS must pin the core devteam allowlist: {allowed_authors_raw!r}",
        )

    def test_happy_path_merges_trusted_pr(self) -> None:
        doc = self._load()
        script = self._extract_inline_python(doc)
        head_sha = "b" * 40
        for association in ("OWNER", "COLLABORATOR"):
            with self.subTest(author_association=association):
                fixture = {
                    "prs": [self._pr(number=77, head_sha=head_sha, association=association)],
                    "check_runs": self._check_runs([
                        {"name": "lint", "status": "completed", "conclusion": "success"},
                        {"name": "tests", "status": "completed", "conclusion": "success"},
                        # This workflow's own check is excluded from the merge gate.
                        {"name": "CD Auto-Merge / Auto-merge qualifying PR", "status": "in_progress", "conclusion": None},
                    ]),
                    "merge": {"stdout": "merged", "stderr": "", "rc": 0},
                }
                proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                self.assertEqual(
                    [c for c in calls if c[:2] == ["pr", "merge"]],
                    [["pr", "merge", "77", "--repo", "octo/demo", "--squash", "--delete-branch"]],
                    f"Unexpected gh calls: {calls}",
                )
                api_calls = [c for c in calls if c[:1] == ["api"]]
                pulls_call = next(c for c in api_calls if any("pulls" in str(arg) for arg in c))
                self.assertIn("--paginate", pulls_call, pulls_call)
                self.assertIn("--slurp", pulls_call, pulls_call)
                self.assertTrue(any("state=open" in str(arg) for arg in pulls_call), pulls_call)
                self.assertTrue(any("base=main" in str(arg) for arg in pulls_call), pulls_call)
                self.assertTrue(any("per_page=100" in str(arg) for arg in pulls_call), pulls_call)
                check_call = next(c for c in api_calls if any("check-runs" in str(arg) for arg in c))
                self.assertTrue(any(head_sha in str(arg) for arg in check_call), check_call)
                self.assertIn("merged successfully", proc.stdout.lower())
                # The workflow must never use the broken gh pr list --json authorAssociation path.
                bad_calls = [
                    c for c in calls
                    if c[:2] == ["pr", "list"] and any("authorAssociation" in str(x) for x in c)
                ]
                self.assertEqual(bad_calls, [], f"Unexpected gh pr list --json authorAssociation calls: {calls}")

    def test_draft_pr_skips_without_merge(self) -> None:
        doc = self._load()
        script = self._extract_inline_python(doc)
        head_sha = "c" * 40
        fixture = {
            "prs": [self._pr(number=12, head_sha=head_sha, draft=True)],
            "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
        }
        proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
        self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
        self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Draft PR must not merge: {calls}")
        self.assertIn("draft", proc.stdout.lower())

    def test_blocking_label_skips_without_merge(self) -> None:
        doc = self._load()
        script = self._extract_inline_python(doc)
        head_sha = "d" * 40
        # All blocking labels must match case-insensitively.
        for label in ("do-not-merge", "hold", "wip", "Do-Not-Merge", "HOLD", "WIP"):
            with self.subTest(label=label):
                fixture = {
                    "prs": [self._pr(number=13, head_sha=head_sha, labels=[label])],
                    "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
                }
                proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Blocking label {label} must not merge: {calls}")
                self.assertIn("blocking label", proc.stdout.lower())

    def test_untrusted_author_or_fork_owner_skips_without_merge(self) -> None:
        doc = self._load()
        script = self._extract_inline_python(doc)
        head_sha = "e" * 40

        for association in ("CONTRIBUTOR", "NONE", "FIRST_TIME_CONTRIBUTOR"):
            with self.subTest(author_association=association):
                fixture = {
                    "prs": [self._pr(number=14, head_sha=head_sha, association=association)],
                    "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
                }
                proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
                self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
                self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Untrusted author must not merge: {calls}")
                self.assertIn("not allowed", proc.stdout.lower())

        with self.subTest(head_repository_owner="someone-else"):
            fixture = {
                "prs": [self._pr(number=15, head_sha=head_sha, head_owner="someone-else")],
                "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
            }
            proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Fork owner mismatch must not merge: {calls}")
            self.assertIn("does not match", proc.stdout.lower())

        with self.subTest(head_full_name="octo/other-repo"):
            fixture = {
                "prs": [self._pr(number=17, head_sha=head_sha, head_owner="octo", head_full_name="octo/other-repo")],
                "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
            }
            proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Repo full_name mismatch must not merge: {calls}")
            self.assertIn("does not match", proc.stdout.lower())

        with self.subTest(unlisted_collaborator="triage-helper"):
            fixture = {
                "prs": [self._pr(number=18, head_sha=head_sha, association="COLLABORATOR", author_login="triage-helper", head_full_name="octo/demo")],
                "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
            }
            proc, calls = self._run_decision(
                script, fixture=fixture, repo="octo/demo", head_sha=head_sha,
                allowed_authors="octo,dev2",
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Author outside ALLOWED_AUTHORS must not merge: {calls}")
            self.assertIn("not in allowed_authors", proc.stdout.lower())

        with self.subTest(listed_collaborator="dev2"):
            fixture = {
                "prs": [self._pr(number=19, head_sha=head_sha, association="COLLABORATOR", author_login="Dev2", head_full_name="octo/demo")],
                "check_runs": self._check_runs([{"name": "lint", "status": "completed", "conclusion": "success"}]),
                "merge": {"stdout": "merged", "stderr": "", "rc": 0},
            }
            proc, calls = self._run_decision(
                script, fixture=fixture, repo="octo/demo", head_sha=head_sha,
                allowed_authors="octo,dev2",
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)
            self.assertEqual(
                [c for c in calls if c[:2] == ["pr", "merge"]],
                [["pr", "merge", "19", "--repo", "octo/demo", "--squash", "--delete-branch"]],
            )

    def test_failed_or_in_progress_check_run_refuses_merge(self) -> None:
        doc = self._load()
        script = self._extract_inline_python(doc)
        head_sha = "f" * 40
        for status, conclusion in (("completed", "failure"), ("in_progress", None), ("queued", None)):
            with self.subTest(status=status, conclusion=conclusion):
                fixture = {
                    "prs": [self._pr(number=16, head_sha=head_sha)],
                    "check_runs": self._check_runs([
                        {"name": "lint", "status": "completed", "conclusion": "success"},
                        {"name": "tests", "status": status, "conclusion": conclusion},
                    ]),
                }
                proc, calls = self._run_decision(script, fixture=fixture, repo="octo/demo", head_sha=head_sha)
                # The workflow is fail-closed: it refuses to merge and exits 1.
                self.assertEqual(proc.returncode, 1, msg=proc.stdout + proc.stderr)
                self.assertEqual([c for c in calls if c[:2] == ["pr", "merge"]], [], f"Unsuccessful check must not merge: {calls}")
                self.assertIn("refusing to merge", (proc.stdout + proc.stderr).lower())


def _remove_tree(path: Path) -> None:
    """Remove a sandbox tree, retrying while Windows holds transient locks."""
    for attempt in range(10):
        try:
            shutil.rmtree(path)
            return
        except OSError:
            if attempt == 9:
                shutil.rmtree(path, ignore_errors=True)
                return
            time.sleep(0.05)


class TestWave6CiPathFiltering(unittest.TestCase):
    """Executable QA for ci.yml path gates: interpolation guard, job wiring, live decisions.

    The real ``path-gates`` inline script is extracted from the workflow and run
    in a temp sandbox with a fake ``gh`` shim, so the assertions exercise the
    shipped logic instead of matching source strings.
    """

    WORKFLOW = WORKFLOWS_DIR / "ci.yml"

    FAKE_GH_SHIM = '''#!/bin/sh
if [ -n "${FAKE_GH_LOG:-}" ]; then
    printf '%s\\n' "$*" >> "$FAKE_GH_LOG"
fi
if [ "${FAKE_GH_FAIL:-0}" = "1" ]; then
    echo "gh: simulated API failure" >&2
    exit 1
fi
cat "$FAKE_GH_FIXTURE"
'''

    # Puts the temp shim first on PATH, proves it wins over any real gh, then
    # executes the path-gates script taken verbatim from the workflow.
    DRIVER_SH = '''#!/bin/sh
set -eu
SANDBOX="$1"
EVENT_NAME_ARG="$2"
REPO_ARG="$3"
PR_NUMBER_ARG="$4"
GH_FAIL_ARG="$5"
cd "$SANDBOX"
chmod +x bin/gh
PATH="$SANDBOX/bin:$PATH"
export PATH
EVENT_NAME="$EVENT_NAME_ARG"
GH_TOKEN="fake-token"
REPO="$REPO_ARG"
PR_NUMBER="$PR_NUMBER_ARG"
GITHUB_OUTPUT="$SANDBOX/github_output"
GITHUB_STEP_SUMMARY="$SANDBOX/github_step_summary"
FAKE_GH_FIXTURE="$SANDBOX/gh_fixture.json"
FAKE_GH_LOG="$SANDBOX/gh_calls.log"
FAKE_GH_FAIL="$GH_FAIL_ARG"
export EVENT_NAME GH_TOKEN REPO PR_NUMBER GITHUB_OUTPUT GITHUB_STEP_SUMMARY
export FAKE_GH_FIXTURE FAKE_GH_LOG FAKE_GH_FAIL
: > "$GITHUB_OUTPUT"
: > "$GITHUB_STEP_SUMMARY"
resolved=$(command -v gh)
if [ "$resolved" != "$SANDBOX/bin/gh" ]; then
    echo "fake gh is not first on PATH: $resolved" >&2
    exit 99
fi
exec sh path_gates.sh
'''

    def _path_gates_step(self) -> dict:
        self.assertTrue(self.WORKFLOW.is_file(), f"Missing {self.WORKFLOW}")
        doc = _load_workflow(self.WORKFLOW)
        self.assertIsInstance(doc, dict)
        steps = doc.get("jobs", {}).get("lint", {}).get("steps", [])
        self.assertIsInstance(steps, list)
        for step in steps:
            if isinstance(step, dict) and step.get("id") == "path-gates":
                return step
        self.fail("ci.yml lint job must define an id: path-gates step")

    def _path_gates_run_block(self) -> str:
        run_block = self._path_gates_step().get("run")
        self.assertIsInstance(run_block, str)
        self.assertIn("python3 - <<'PY'", run_block)
        return run_block

    def _run_path_gates(
        self, *, event: str, pages: list[list[str]], gh_fail: bool = False
    ) -> tuple[dict[str, str], str, list[str]]:
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to execute the path-gates logic")
        run_block = self._path_gates_run_block()
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_path_gates_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "gh").write_text(self.FAKE_GH_SHIM, encoding="utf-8", newline="\n")
            fixture = [[{"filename": name} for name in page] for page in pages]
            (sandbox / "gh_fixture.json").write_text(json.dumps(fixture), encoding="utf-8", newline="\n")
            (sandbox / "path_gates.sh").write_text(run_block + "\n", encoding="utf-8", newline="\n")
            driver = sandbox / "driver.sh"
            driver.write_text(self.DRIVER_SH, encoding="utf-8", newline="\n")

            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(driver),
                    _POSIX.to_posix(sandbox),
                    event,
                    "octo/demo",
                    "42",
                    "1" if gh_fail else "0",
                ]
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            out_file = sandbox / "github_output"
            out_lines = [
                line for line in out_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if out_file.is_file() else []
            self.assertEqual(len(out_lines), 3, f"expected exactly 3 GITHUB_OUTPUT lines: {out_lines}")
            outputs: dict[str, str] = {}
            for line in out_lines:
                key, _sep, value = line.partition("=")
                outputs[key] = value

            summary_file = sandbox / "github_step_summary"
            summary = summary_file.read_text(encoding="utf-8") if summary_file.is_file() else ""

            log_file = sandbox / "gh_calls.log"
            calls = [
                line for line in log_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if log_file.is_file() else []
            return outputs, summary, calls
        finally:
            _remove_tree(sandbox)

    def _assert_outputs(
        self, outputs: dict[str, str], *, stock: bool, kernel: bool, sanitizers: bool
    ) -> None:
        self.assertEqual(
            outputs,
            {
                "run_stock_and_loader": "true" if stock else "false",
                "run_kernel_6_12": "true" if kernel else "false",
                "run_sanitizers": "true" if sanitizers else "false",
            },
        )

    def test_path_gates_script_has_zero_expression_interpolation(self) -> None:
        run_block = self._path_gates_run_block()
        self.assertNotIn("${{", run_block, "path-gates run: must never interpolate GitHub expressions (CWE-78)")
        self.assertNotIn("}}", run_block)

    def test_heavy_jobs_gate_on_path_filter_outputs(self) -> None:
        doc = _load_workflow(self.WORKFLOW)
        jobs = doc.get("jobs", {})
        self.assertIn(
            "needs.lint.outputs.run_sanitizers == 'true'",
            str(jobs["sanitizers"].get("if", "")),
            "sanitizers must gate on run_sanitizers",
        )
        self.assertIn(
            "needs.lint.outputs.run_stock_and_loader == 'true'",
            str(jobs["stock-kbuild"].get("if", "")),
            "stock-kbuild must gate on run_stock_and_loader",
        )
        self.assertIn(
            "needs.lint.outputs.run_kernel_6_12 == 'true'",
            str(jobs["kernel-6-12"].get("if", "")),
            "kernel-6-12 must gate on run_kernel_6_12",
        )

    def test_kernel_job_enables_ccache_compression(self) -> None:
        doc = _load_workflow(self.WORKFLOW)
        env = doc.get("jobs", {}).get("kernel-6-12", {}).get("env", {})
        self.assertEqual(str(env.get("CCACHE_COMPRESS")), "1")
        self.assertEqual(str(env.get("CCACHE_COMPRESSLEVEL")), "6")

    def test_kernel_job_env_sets_ccache_sloppiness_and_build_timestamp(self) -> None:
        doc = _load_workflow(self.WORKFLOW)
        jobs = doc.get("jobs", {})
        self.assertIsInstance(jobs, dict)
        kernel_job = jobs.get("kernel-6-12")
        self.assertIsInstance(kernel_job, dict, "ci.yml must define a kernel-6-12 job")
        env = kernel_job.get("env", {}) or {}
        self.assertIsInstance(env, dict)

        sloppiness_raw = str(env.get("CCACHE_SLOPPINESS", ""))
        sloppiness_tokens = [
            token.strip()
            for token in re.split(r"[,\s]+", sloppiness_raw)
            if token.strip()
        ]
        self.assertIn(
            "time_macros",
            sloppiness_tokens,
            f"kernel-6-12 CCACHE_SLOPPINESS must enable time_macros: {sloppiness_raw!r}",
        )
        self.assertIn(
            "file_macro",
            sloppiness_tokens,
            f"kernel-6-12 CCACHE_SLOPPINESS must enable file_macro: {sloppiness_raw!r}",
        )
        self.assertEqual(
            str(env.get("KBUILD_BUILD_TIMESTAMP", "")),
            "1970-01-01 00:00:00 UTC",
            "kernel-6-12 must pin KBUILD_BUILD_TIMESTAMP for reproducible builds",
        )

    KERNEL_BUILD_DRIVER_SH = r'''#!/bin/sh
set -eu
SANDBOX="$1"
WITH_CCACHE="$2"
write_wrapper() {
    name="$1"
    real="$2"
    printf '#!/bin/sh\nexec "%s" "$@"\n' "$real" > "$SANDBOX/bin/$name"
    chmod +x "$SANDBOX/bin/$name"
}
for tool in python3 sed awk mkdir cp rm cat grep sha256sum dirname tar xz patch; do
    real=$(command -v "$tool")
    write_wrapper "$tool" "$real"
done
chmod +x "$SANDBOX/bin/arm-linux-gnueabihf-gcc"
chmod +x "$SANDBOX/bin/make"
if [ "$WITH_CCACHE" = "1" ]; then
    chmod +x "$SANDBOX/bin/ccache"
else
    rm -f "$SANDBOX/bin/ccache"
fi
unset KBUILD_BUILD_TIMESTAMP KBUILD_BUILD_USER KBUILD_BUILD_HOST || true
export PATH="$SANDBOX/bin"
export FAKE_MAKE_LOG="$SANDBOX/make.log"
export WORK_DIR="$SANDBOX/work"
export CACHE_DIR="$SANDBOX/work/cache"
export OUT_DIR="$SANDBOX/out"
export SKIP_INITRAMFS=1
export SP16_SDMA_FW=none
exec /bin/sh "$SANDBOX/kernel/build.sh" --dtb-only
'''

    FAKE_MAKE_SH = r'''#!/bin/sh
{
    printf 'CALL_BEGIN\n'
    for arg in "$@"; do
        printf 'ARG:%s\n' "$arg"
    done
    printf 'ENV_TS:%s\n' "${KBUILD_BUILD_TIMESTAMP-__UNSET__}"
    printf 'CALL_END\n'
} >> "${FAKE_MAKE_LOG:?}"
out_dir=""
make_dtb=0
for arg in "$@"; do
    case "$arg" in
        O=*) out_dir=${arg#O=} ;;
        nxp/imx/imx6q-toraiz-sp16.dtb) make_dtb=1 ;;
    esac
done
if [ "$make_dtb" = "1" ]; then
    mkdir -p "$out_dir/arch/arm/boot/dts/nxp/imx"
    python3 - "$out_dir/arch/arm/boot/dts/nxp/imx/imx6q-toraiz-sp16.dtb" <<'PY'
import struct
import sys
with open(sys.argv[1], "wb") as handle:
    handle.write(struct.pack(">II", 0xD00DFEED, 40) + b"\x00" * 32)
PY
fi
exit 0
'''

    @classmethod
    def _parse_fake_make_log(cls, text: str) -> list[dict]:
        calls: list[dict] = []
        current: dict | None = None
        for line in text.splitlines():
            if line == "CALL_BEGIN":
                current = {"args": [], "timestamp": None}
            elif line == "CALL_END":
                if current is not None:
                    calls.append(current)
                    current = None
            elif line.startswith("ARG:") and current is not None:
                current["args"].append(line[4:])
            elif line.startswith("ENV_TS:") and current is not None:
                current["timestamp"] = line[7:]
        return calls

    ARCHIVE_MTIME = 946684800  # 2000-01-01
    OBJECT_MTIME = 1262304000  # 2010-01-01

    @contextmanager
    def _kernel_build_fixture(self):
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to execute kernel/build.sh")
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_kernel_build_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "make").write_text(self.FAKE_MAKE_SH, encoding="utf-8", newline="\n")
            (bin_dir / "ccache").write_text("#!/bin/sh\nexit 0\n", encoding="utf-8", newline="\n")
            (bin_dir / "arm-linux-gnueabihf-gcc").write_text(
                "#!/bin/sh\nexit 0\n", encoding="utf-8", newline="\n"
            )

            kernel_dir = sandbox / "kernel"
            (kernel_dir / "configs").mkdir(parents=True, exist_ok=True)
            (kernel_dir / "dts").mkdir(parents=True, exist_ok=True)
            (kernel_dir / "patches").mkdir(parents=True, exist_ok=True)
            shutil.copy2(
                REPO_ROOT / "kernel" / "build.sh",
                kernel_dir / "build.sh",
            )
            (kernel_dir / "configs" / "sp16.config").write_text(
                "", encoding="utf-8", newline="\n"
            )
            (kernel_dir / "dts" / "imx6q-toraiz-sp16.dts").write_text(
                "/dts-v1/;\n", encoding="utf-8", newline="\n"
            )
            (kernel_dir / "patches" / "series").write_text(
                "", encoding="utf-8", newline="\n"
            )

            tarball = sandbox / "work" / "cache" / "linux-6.12.120.tar.xz"
            tarball.parent.mkdir(parents=True, exist_ok=True)
            # Exercise the wrapper's real extraction and stamp handling.
            with tarfile.open(tarball, "w:xz") as archive:
                for name, data in (
                    ("arch/arm/boot/dts/nxp/imx/Makefile", b""),
                    ("arch/arm/configs/imx_v7_defconfig", b""),
                    ("scripts/kconfig/merge_config.sh", b"#!/bin/sh\nexit 0\n"),
                    ("arch/arm/kernel/init.in", b"original\n"),
                ):
                    entry = tarfile.TarInfo("linux-6.12.120/" + name)
                    entry.size = len(data)
                    entry.mode = 0o755 if name.endswith(".sh") else 0o644
                    entry.mtime = self.ARCHIVE_MTIME
                    archive.addfile(entry, io.BytesIO(data))
            lock = {
                "version": "6.12.120",
                "tarballUrl": "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.120.tar.xz",
                "tarballSha256": hashlib.sha256(tarball.read_bytes()).hexdigest(),
                "arch": "arm",
                "defconfig": "imx_v7_defconfig",
            }
            (kernel_dir / "upstream-ref.lock.json").write_text(
                json.dumps(lock), encoding="utf-8", newline="\n"
            )

            driver = sandbox / "driver.sh"
            driver.write_text(self.KERNEL_BUILD_DRIVER_SH, encoding="utf-8", newline="\n")
            yield sandbox
        finally:
            _remove_tree(sandbox)

    def _run_kernel_build_fixture(self, sandbox: Path, *, with_ccache: bool) -> list[dict]:
        proc = _POSIX.run(
            [
                "sh",
                _POSIX.to_posix(sandbox / "driver.sh"),
                _POSIX.to_posix(sandbox),
                "1" if with_ccache else "0",
            ]
        )
        self.assertEqual(
            proc.returncode,
            0,
            msg=f"kernel/build.sh fixture failed (ccache={with_ccache}): {proc.stdout}{proc.stderr}",
        )
        log_file = sandbox / "make.log"
        self.assertTrue(log_file.is_file(), "kernel/build.sh never invoked make")
        return self._parse_fake_make_log(log_file.read_text(encoding="utf-8"))

    def test_kernel_build_rebuilds_object_after_patch_removal(self) -> None:
        with self._kernel_build_fixture() as sandbox:
            patches = sandbox / "kernel/patches"
            series = patches / "series"
            series.write_bytes(b"change.patch\n")
            (patches / "change.patch").write_bytes(
                b"--- a/arch/arm/kernel/init.in\n+++ b/arch/arm/kernel/init.in\n"
                b"@@ -1 +1 @@\n-original\n+patched\n"
            )
            source = sandbox / "work/src/linux-6.12.120/arch/arm/kernel/init.in"
            obj = sandbox / "work/build-kernel-6.12/init.o"
            # Use real make for one out-of-tree dependency, without a kernel build.
            makefile = sandbox / "object.mk"
            makefile.write_bytes(b'init.o: ../src/linux-6.12.120/arch/arm/kernel/init.in\n\tcp "$<" "$@"\n')

            def build() -> bytes:
                self._run_kernel_build_fixture(sandbox, with_ccache=True)
                make = _POSIX.run(["make", "-C", _POSIX.to_posix(obj.parent),
                                   "-f", _POSIX.to_posix(makefile), "init.o"])
                self.assertEqual(make.returncode, 0, msg=make.stdout + make.stderr)
                return obj.read_bytes()

            self.assertEqual(build(), b"patched\n")
            # Emulate a previous object newer than the archive but older than
            # a fresh extraction, without relying on sub-second timestamps.
            os.utime(obj, (self.OBJECT_MTIME,) * 2)
            series.write_bytes(b"")
            self.assertEqual(build(), b"original\n")

            # A pre-fix cache can already have the current, empty series and
            # still contain the stale object. It must be invalidated once.
            stamp = sandbox / "work/src/linux-6.12.120/.sp16-patches.ok"
            stamp.write_bytes(hashlib.sha256(series.read_bytes()).hexdigest().encode() + b"\n")
            os.utime(source, (self.ARCHIVE_MTIME,) * 2)
            obj.write_bytes(b"patched\n")
            os.utime(obj, (self.OBJECT_MTIME,) * 2)
            self.assertEqual(build(), b"original\n")

            # Use distinct old timestamps so a needless extraction cannot
            # hide behind the resolution of the sandbox filesystem.
            os.utime(source, (self.ARCHIVE_MTIME,) * 2)
            os.utime(obj, (self.OBJECT_MTIME,) * 2)
            before = (source.stat().st_mtime_ns, obj.stat().st_mtime_ns)
            self.assertEqual(build(), b"original\n")
            self.assertEqual((source.stat().st_mtime_ns, obj.stat().st_mtime_ns), before)

    def test_kernel_build_script_hostcc_ccache_and_reproducible_timestamp(self) -> None:
        cases = (
            (False, "arm-linux-gnueabihf-gcc", "gcc"),
            (True, "ccache arm-linux-gnueabihf-gcc", "ccache gcc"),
        )
        for with_ccache, expected_cc, expected_hostcc in cases:
            with self.subTest(ccache=with_ccache), self._kernel_build_fixture() as sandbox:
                calls = self._run_kernel_build_fixture(sandbox, with_ccache=with_ccache)
                self.assertEqual(
                    len(calls),
                    3,
                    f"expected defconfig, olddefconfig, and dtb make calls: {calls}",
                )
                for index, call in enumerate(calls):
                    args = call["args"]
                    cc_args = [arg[len("CC="):] for arg in args if arg.startswith("CC=")]
                    hostcc_args = [
                        arg[len("HOSTCC="):] for arg in args if arg.startswith("HOSTCC=")
                    ]
                    self.assertEqual(
                        len(cc_args),
                        1,
                        f"make call #{index} must receive CC=: {args}",
                    )
                    self.assertEqual(
                        len(hostcc_args),
                        1,
                        f"make call #{index} must receive HOSTCC= alongside CC=: {args}",
                    )
                    self.assertEqual(cc_args[0], expected_cc, f"unexpected CC in make call #{index}")
                    self.assertEqual(
                        hostcc_args[0],
                        expected_hostcc,
                        f"unexpected HOSTCC in make call #{index}",
                    )
                    self.assertEqual(
                        call["timestamp"],
                        "1970-01-01 00:00:00 UTC",
                        f"kernel/build.sh must export default KBUILD_BUILD_TIMESTAMP to make call #{index}",
                    )

    @staticmethod
    def _dockerfile_apt_packages(dockerfile_text: str) -> set[str]:
        logical_lines: list[str] = []
        current = ""
        for raw_line in dockerfile_text.splitlines():
            stripped = raw_line.strip()
            if not stripped or stripped.startswith("#"):
                continue
            if stripped.endswith("\\"):
                current += stripped[:-1].strip() + " "
                continue
            current += stripped
            logical_lines.append(current)
            current = ""
        if current.strip():
            logical_lines.append(current)

        packages: set[str] = set()
        for line in logical_lines:
            if not re.match(r"^RUN\b", line, re.IGNORECASE):
                continue
            for segment in re.split(r"&&|\|\||;", line):
                tokens = segment.split()
                if "apt-get" not in tokens or "install" not in tokens:
                    continue
                install_index = tokens.index("install")
                for token in tokens[install_index + 1:]:
                    if token.startswith("-"):
                        continue
                    packages.add(token)
        return packages

    def test_toolchain_dockerfiles_install_required_build_packages(self) -> None:
        expectations = {
            "stock-3.0.101": {"curl", "git", "patch"},
            "mainline-6.12": {"clang", "curl", "git", "patch"},
        }
        for tc_name, required in expectations.items():
            with self.subTest(toolchain=tc_name):
                df_path = TOOLCHAIN_DIR / tc_name / "Dockerfile"
                self.assertTrue(df_path.is_file(), f"Missing Dockerfile: {df_path}")
                installed = self._dockerfile_apt_packages(
                    df_path.read_text(encoding="utf-8")
                )
                missing = sorted(required - installed)
                self.assertEqual(
                    missing,
                    [],
                    f"{tc_name}/Dockerfile missing required apt packages: {missing}",
                )

    def test_path_gates_env_passes_push_before_and_push_after(self) -> None:
        step = self._path_gates_step()
        env = step.get("env", {}) or {}
        self.assertEqual(env.get("PUSH_BEFORE"), "${{ github.event.before }}")
        self.assertEqual(env.get("PUSH_AFTER"), "${{ github.sha }}")

    def test_docs_only_pr_disables_all_heavy_jobs(self) -> None:
        outputs, summary, calls = self._run_path_gates(
            event="pull_request", pages=[["README.md", "docs/ROADMAP.md"]]
        )
        self._assert_outputs(outputs, stock=False, kernel=False, sanitizers=False)
        self.assertEqual(calls, ["api --paginate --slurp repos/octo/demo/pulls/42/files"])
        self.assertIn("### CI path gates", summary)
        self.assertIn("run_stock_and_loader: **false**", summary)
        self.assertIn("run_kernel_6_12: **false**", summary)
        self.assertIn("run_sanitizers: **false**", summary)

    def test_kernel_only_pr_runs_kernel_job_only(self) -> None:
        outputs, summary, _calls = self._run_path_gates(
            event="pull_request", pages=[["kernel/dts/imx6q-toraiz-sp16.dts"]]
        )
        self._assert_outputs(outputs, stock=False, kernel=True, sanitizers=False)
        self.assertIn("run_kernel_6_12: **true**", summary)

    def test_loader_c_pr_runs_stock_and_sanitizers_only(self) -> None:
        outputs, summary, _calls = self._run_path_gates(
            event="pull_request", pages=[["loader/kexec_ram.c"]]
        )
        self._assert_outputs(outputs, stock=True, kernel=False, sanitizers=True)
        self.assertIn("run_stock_and_loader: **true**", summary)
        self.assertIn("run_sanitizers: **true**", summary)

    def test_non_pr_event_and_gh_api_failure_fail_safe(self) -> None:
        # workflow_dispatch runs full certification (all 3 true); push is now
        # filtered via git diff (see push sandbox tests), not blindly fail-safe.
        with self.subTest(event="workflow_dispatch"):
            outputs, summary, calls = self._run_path_gates(
                event="workflow_dispatch", pages=[["README.md"]]
            )
            self._assert_outputs(outputs, stock=True, kernel=True, sanitizers=True)
            self.assertEqual(calls, [], "workflow_dispatch must not call gh")
            self.assertIn("Reason:", summary)

        with self.subTest(event="pull_request", gh="failure"):
            outputs, summary, calls = self._run_path_gates(
                event="pull_request", pages=[["README.md"]], gh_fail=True
            )
            self._assert_outputs(outputs, stock=True, kernel=True, sanitizers=True)
            self.assertEqual(len(calls), 1, f"expected one gh api call: {calls}")
            self.assertIn("gh api and git diff error", summary)

    def _setup_git_repo(self, sandbox: Path, base_name: str, head_name: str, 
                         base_files: list[str] | None, head_files: list[str] | None) -> tuple[str, str]:
        """Initialize a git repo in sandbox with base and head commits.
        
        Returns (base_sha, head_sha) such that `git diff --name-only base_sha head_sha`
        produces the changed files described by head_files - base_files.
        """
        import subprocess
        # Init git repo
        subprocess.run(["git", "init"], cwd=sandbox, capture_output=True, text=True, check=False)
        subprocess.run(["git", "config", "user.email", "test@test.com"], 
                      cwd=sandbox, capture_output=True, text=True, check=False)
        subprocess.run(["git", "config", "user.name", "Test"], 
                      cwd=sandbox, capture_output=True, text=True, check=False)
        
        # Write base files
        if base_files:
            for f in base_files:
                parts = f.split("/")
                target = sandbox
                for p in parts[:-1]:
                    target = target / p
                    target.mkdir(parents=True, exist_ok=True)
                target = target / parts[-1]
                target.write_text(f"\n", encoding="utf-8")
        
        # Write head files
        if head_files:
            for f in head_files:
                parts = f.split("/")
                target = sandbox
                for p in parts[:-1]:
                    target = target / p
                    target.mkdir(parents=True, exist_ok=True)
                target = target / parts[-1]
                target.write_text(f"\n", encoding="utf-8")
        
        # Commit base state
        if base_files:
            subprocess.run(["git", "add", "."], cwd=sandbox, capture_output=True, text=True, check=False)
            subprocess.run(["git", "commit", "-m", "base"], cwd=sandbox, 
                          capture_output=True, text=True, check=False)
        else:
            subprocess.run(["git", "commit", "--allow-empty", "-m", "base"], 
                          cwd=sandbox, capture_output=True, text=True, check=False)
        base_sha = subprocess.run(["git", "rev-parse", "HEAD"], 
                                 cwd=sandbox, capture_output=True, text=True, check=True).stdout.strip()
        
        # Set head state (reset or add new files)
        if head_files:
            # Remove base files, add head files
            subprocess.run(["git", "rm", "-r", "."], cwd=sandbox, 
                          capture_output=True, text=True, check=False)
            if base_files:
                subprocess.run(["git", "clean", "-fd"], cwd=sandbox, 
                              capture_output=True, text=True, check=False)
            for f in head_files:
                parts = f.split("/")
                target = sandbox
                for p in parts[:-1]:
                    target = target / p
                    target.mkdir(parents=True, exist_ok=True)
                target = target / parts[-1]
                target.write_text(f"\n", encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=sandbox, capture_output=True, text=True, check=False)
            subprocess.run(["git", "commit", "-m", "head"], cwd=sandbox, 
                          capture_output=True, text=True, check=False)
        head_sha = subprocess.run(["git", "rev-parse", "HEAD"], 
                                 cwd=sandbox, capture_output=True, text=True, check=True).stdout.strip()
        
        return base_sha, head_sha

    def test_gh_api_failure_git_diff_success_audiomd(self) -> None:
        """When gh api fails AND git diff succeeds returning docs/AUDIO.md, all heavy jobs are disabled.

        This exercises the git diff fallback path: the fake gh shim exits with 1,
        path-gates falls back to `git diff --name-only`, and if that succeeds with
        docs/AUDIO.md the outputs are all false (no heavy jobs triggered).
        """
        import subprocess
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_path_gates_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "gh").write_text(self.FAKE_GH_SHIM, encoding="utf-8", newline="\n")
            fixture = [[{"filename": name} for name in page] for page in [["docs/AUDIO.md"]]]
            (sandbox / "gh_fixture.json").write_text(json.dumps(fixture), encoding="utf-8", newline="\n")
            
            # Setup git repo: base commit (no docs/AUDIO.md), head commit (has docs/AUDIO.md)
            base_sha, head_sha = self._setup_git_repo(
                sandbox,
                base_name="",
                head_name="docs/AUDIO.md",
                base_files=[],
                head_files=["docs/AUDIO.md"],
            )
            
            # Write the path_gates.sh script with BASE_SHA/HEAD_SHA exports
            # so the path-gates Python script can read them from os.environ
            run_block = self._path_gates_run_block()
            enhanced_driver = (
                "export BASE_SHA=\"" + base_sha + "\"\n"
                "export HEAD_SHA=\"" + head_sha + "\"\n"
                + run_block
            )
            (sandbox / "path_gates.sh").write_text(enhanced_driver, encoding="utf-8", newline="\n")
            driver = sandbox / "driver.sh"
            # Enhanced DRIVER_SH that also passes through BASE_SHA/HEAD_SHA exports
            enhanced_driver_sh = (
                "#!/bin/sh\n"
                "set -eu\n"
                "SANDBOX=\"$1\"\n"
                "EVENT_NAME_ARG=\"$2\"\n"
                "REPO_ARG=\"$3\"\n"
                "PR_NUMBER_ARG=\"$4\"\n"
                "GH_FAIL_ARG=\"$5\"\n"
                "cd \"$SANDBOX\"\n"
                "chmod +x bin/gh\n"
                "PATH=\"$SANDBOX/bin:$PATH\"\n"
                "export PATH\n"
                "EVENT_NAME=\"$EVENT_NAME_ARG\"\n"
                "GH_TOKEN=\"fake-token\"\n"
                "REPO=\"$REPO_ARG\"\n"
                "PR_NUMBER=\"$PR_NUMBER_ARG\"\n"
                "GITHUB_OUTPUT=\"$SANDBOX/github_output\"\n"
                "GITHUB_STEP_SUMMARY=\"$SANDBOX/github_step_summary\"\n"
                "FAKE_GH_FIXTURE=\"$SANDBOX/gh_fixture.json\"\n"
                "FAKE_GH_LOG=\"$SANDBOX/gh_calls.log\"\n"
                "FAKE_GH_FAIL=\"$GH_FAIL_ARG\"\n"
                "export EVENT_NAME GH_TOKEN REPO PR_NUMBER GITHUB_OUTPUT GITHUB_STEP_SUMMARY\n"
                "export FAKE_GH_FIXTURE FAKE_GH_LOG FAKE_GH_FAIL\n"
                ": > \"$GITHUB_OUTPUT\"\n"
                ": > \"$GITHUB_STEP_SUMMARY\"\n"
                "resolved=$(command -v gh)\n"
                "if [ \"$resolved\" != \"$SANDBOX/bin/gh\" ]; then\n"
                "    echo \"fake gh is not first on PATH: $resolved\" >&2\n"
                "    exit 99\n"
                "fi\n"
                "exec sh path_gates.sh\n"
            )
            driver.write_text(enhanced_driver_sh, encoding="utf-8", newline="\n")
            
            # Run path-gates with gh_fail
            FAKE_GH_FAIL = "1"
            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(driver),
                    _POSIX.to_posix(sandbox),
                    "pull_request",
                    "octo/demo",
                    "42",
                    FAKE_GH_FAIL,
                ]
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            out_file = sandbox / "github_output"
            out_lines = [
                line for line in out_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if out_file.is_file() else []
            self.assertEqual(len(out_lines), 3, f"expected exactly 3 GITHUB_OUTPUT lines: {out_lines}")
            outputs: dict[str, str] = {}
            for line in out_lines:
                key, _sep, value = line.partition("=")
                outputs[key] = value

            summary_file = sandbox / "github_step_summary"
            summary = summary_file.read_text(encoding="utf-8") if summary_file.is_file() else ""

            log_file = sandbox / "gh_calls.log"
            calls = [
                line for line in log_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if log_file.is_file() else []

            self.assertEqual(len(calls), 1, f"expected one gh api call then fallback: {calls}")
            self._assert_outputs(outputs, stock=False, kernel=False, sanitizers=False)
            # Success case: summary shows changed files and outputs but no Reason (no error)
            self.assertIn("### CI path gates", summary)
            self.assertIn("Changed files: **3**", summary)
            self.assertIn("run_stock_and_loader: **false**", summary)
            self.assertIn("run_kernel_6_12: **false**", summary)
            self.assertIn("run_sanitizers: **false**", summary)
        finally:
            _remove_tree(sandbox)

    def test_gh_and_git_diff_both_fail_fail_safe(self) -> None:
        """When BOTH gh api AND git diff fail, path-gates fail-safes all 3 outputs to true.

        This is the double-fail scenario: the fake gh shim exits 1, the git diff
        fallback also fails (e.g. missing BASE_SHA/HEAD_SHA or git error), and
        set_all(True, "gh api and git diff error; fail-safe run all heavy jobs") runs.
        """
        import subprocess
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_path_gates_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "gh").write_text(self.FAKE_GH_SHIM, encoding="utf-8", newline="\n")
            
            # Write the path_gates.sh script
            run_block = self._path_gates_run_block()
            (sandbox / "path_gates.sh").write_text(run_block + "\n", encoding="utf-8", newline="\n")
            driver = sandbox / "driver.sh"
            driver.write_text(self.DRIVER_SH, encoding="utf-8", newline="\n")
            
            # Setup git repo with same SHA for base and head so git diff fails
            subprocess.run(["git", "init"], cwd=sandbox, capture_output=True, text=True, check=False)
            subprocess.run(["git", "config", "user.email", "test@test.com"], 
                          cwd=sandbox, capture_output=True, text=True, check=False)
            subprocess.run(["git", "config", "user.name", "Test"], 
                          cwd=sandbox, capture_output=True, text=True, check=False)
            subprocess.run(["git", "commit", "--allow-empty", "-m", "only"], 
                          cwd=sandbox, capture_output=True, text=True, check=False)
            same_sha = subprocess.run(["git", "rev-parse", "HEAD"], 
                                     cwd=sandbox, capture_output=True, text=True, check=True).stdout.strip()
            
            # Run path-gates with gh_fail and same BASE_SHA/HEAD_SHA so git diff fails
            FAKE_GH_FAIL = "1"
            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(driver),
                    _POSIX.to_posix(sandbox),
                    "pull_request",
                    "octo/demo",
                    "42",
                    FAKE_GH_FAIL,
                ]
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            out_file = sandbox / "github_output"
            out_lines = [
                line for line in out_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if out_file.is_file() else []
            self.assertEqual(len(out_lines), 3, f"expected exactly 3 GITHUB_OUTPUT lines: {out_lines}")
            outputs: dict[str, str] = {}
            for line in out_lines:
                key, _sep, value = line.partition("=")
                outputs[key] = value

            summary_file = sandbox / "github_step_summary"
            summary = summary_file.read_text(encoding="utf-8") if summary_file.is_file() else ""

            log_file = sandbox / "gh_calls.log"
            calls = [
                line for line in log_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if log_file.is_file() else []

            self._assert_outputs(outputs, stock=True, kernel=True, sanitizers=True)
            self.assertIn("gh api and git diff error", summary)
        finally:
            _remove_tree(sandbox)

    DRIVER_PUSH_SH = '''#!/bin/sh
set -eu
SANDBOX="$1"
EVENT_NAME_ARG="$2"
PUSH_BEFORE_ARG="$3"
PUSH_AFTER_ARG="$4"
cd "$SANDBOX"
chmod +x bin/gh
PATH="$SANDBOX/bin:$PATH"
export PATH
EVENT_NAME="$EVENT_NAME_ARG"
GH_TOKEN="fake-token"
REPO="octo/demo"
PR_NUMBER="42"
GITHUB_OUTPUT="$SANDBOX/github_output"
GITHUB_STEP_SUMMARY="$SANDBOX/github_step_summary"
FAKE_GH_FIXTURE="$SANDBOX/gh_fixture.json"
FAKE_GH_LOG="$SANDBOX/gh_calls.log"
FAKE_GH_FAIL="0"
PUSH_BEFORE="$PUSH_BEFORE_ARG"
PUSH_AFTER="$PUSH_AFTER_ARG"
export EVENT_NAME GH_TOKEN REPO PR_NUMBER GITHUB_OUTPUT GITHUB_STEP_SUMMARY
export FAKE_GH_FIXTURE FAKE_GH_LOG FAKE_GH_FAIL PUSH_BEFORE PUSH_AFTER
: > "$GITHUB_OUTPUT"
: > "$GITHUB_STEP_SUMMARY"
resolved=$(command -v gh)
if [ "$resolved" != "$SANDBOX/bin/gh" ]; then
    echo "fake gh is not first on PATH: $resolved" >&2
    exit 99
fi
exec sh path_gates.sh
'''

    def _run_push_path_gates(self, *, base_files=None, head_files=None,
                             push_before=None, push_after=None, broken=False):
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to execute the path-gates logic")
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_path_gates_push_"))
        try:
            bin_dir = sandbox / "bin"
            bin_dir.mkdir(parents=True, exist_ok=True)
            (bin_dir / "gh").write_text(self.FAKE_GH_SHIM, encoding="utf-8", newline="\n")
            (sandbox / "gh_fixture.json").write_text("[]", encoding="utf-8", newline="\n")

            if broken:
                before = "" if push_before is None else push_before
                after = "not-a-valid-sha" if push_after is None else push_after
            else:
                if base_files is None:
                    base_files = []
                if head_files is None:
                    head_files = []
                b_sha, a_sha = self._setup_git_repo(
                    sandbox, "", "", base_files, head_files
                )
                before = b_sha if push_before is None else push_before
                after = a_sha if push_after is None else push_after

            run_block = self._path_gates_run_block()
            (sandbox / "path_gates.sh").write_text(run_block + "\n", encoding="utf-8", newline="\n")
            driver = sandbox / "driver.sh"
            driver.write_text(self.DRIVER_PUSH_SH, encoding="utf-8", newline="\n")

            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(driver),
                    _POSIX.to_posix(sandbox),
                    "push",
                    before,
                    after,
                ]
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stdout + proc.stderr)

            out_file = sandbox / "github_output"
            out_lines = [
                line for line in out_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if out_file.is_file() else []
            self.assertEqual(len(out_lines), 3, f"expected exactly 3 GITHUB_OUTPUT lines: {out_lines}")
            outputs: dict[str, str] = {}
            for line in out_lines:
                key, _sep, value = line.partition("=")
                outputs[key] = value

            summary_file = sandbox / "github_step_summary"
            summary = summary_file.read_text(encoding="utf-8") if summary_file.is_file() else ""

            log_file = sandbox / "gh_calls.log"
            calls = [
                line for line in log_file.read_text(encoding="utf-8").splitlines() if line.strip()
            ] if log_file.is_file() else []
            return outputs, summary, calls
        finally:
            _remove_tree(sandbox)

    def test_push_docs_only_commit_disables_all_heavy_jobs(self) -> None:
        outputs, summary, calls = self._run_push_path_gates(
            base_files=[], head_files=["docs/AUDIO.md"]
        )
        self._assert_outputs(outputs, stock=False, kernel=False, sanitizers=False)
        self.assertEqual(calls, [], "push must not call gh")
        self.assertIn("run_stock_and_loader: **false**", summary)
        self.assertIn("run_kernel_6_12: **false**", summary)
        self.assertIn("run_sanitizers: **false**", summary)

    def test_push_kernel_commit_runs_kernel_job_only(self) -> None:
        outputs, summary, calls = self._run_push_path_gates(
            base_files=[], head_files=["kernel/configs/sp16.config"]
        )
        self._assert_outputs(outputs, stock=False, kernel=True, sanitizers=False)
        self.assertEqual(calls, [], "push must not call gh")
        self.assertIn("run_kernel_6_12: **true**", summary)

    def test_push_git_failure_fail_safe_all_true(self) -> None:
        outputs, summary, calls = self._run_push_path_gates(broken=True)
        self._assert_outputs(outputs, stock=True, kernel=True, sanitizers=True)
        self.assertIn("push git diff error", summary)

    def test_workflow_dispatch_event_runs_full_certification(self) -> None:
        outputs, summary, calls = self._run_path_gates(
            event="workflow_dispatch", pages=[["README.md"]]
        )
        self._assert_outputs(outputs, stock=True, kernel=True, sanitizers=True)
        self.assertEqual(calls, [], "workflow_dispatch must not call gh")
        self.assertIn("Reason:", summary)

    # --- CI Phase 1: weekly hardening schedule, tests-job dedup, ci-gate ---

    CI_GATE_JOBS: tuple[str, ...] = (
        "lint",
        "cleanroom",
        "tests",
        "sanitizers",
        "stock-kbuild",
        "loader",
        "kernel-6-12",
        "qemu-smoke",
        "artifact-verify",
    )

    # Positional args are the 9 job results in CI_GATE_JOBS order. The driver
    # maps them onto the RES_* env vars the shipped ci-gate job declares, then
    # executes the extracted run script verbatim under bash.
    CI_GATE_DRIVER_SH = '''#!/bin/sh
set -eu
SANDBOX="$1"
RES_LINT="$2"
RES_CLEANROOM="$3"
RES_TESTS="$4"
RES_SANITIZERS="$5"
RES_STOCK_KBUILD="$6"
RES_LOADER="$7"
RES_KERNEL_6_12="$8"
RES_QEMU_SMOKE="$9"
RES_ARTIFACT_VERIFY="${10}"
cd "$SANDBOX"
GITHUB_STEP_SUMMARY="$SANDBOX/github_step_summary"
export RES_LINT RES_CLEANROOM RES_TESTS RES_SANITIZERS RES_STOCK_KBUILD
export RES_LOADER RES_KERNEL_6_12 RES_QEMU_SMOKE RES_ARTIFACT_VERIFY
export GITHUB_STEP_SUMMARY
exec bash ci_gate.sh
'''

    def test_nightly_hardening_schedule_is_weekly_and_keeps_workflow_dispatch(self) -> None:
        nightly_path = WORKFLOWS_DIR / "nightly-hardening.yml"
        self.assertTrue(nightly_path.is_file(), f"Missing {nightly_path}")
        doc = _load_workflow(nightly_path)
        self.assertIsInstance(doc, dict)
        triggers = _triggers(doc)
        self.assertIsInstance(triggers, dict)
        self.assertIn(
            "workflow_dispatch",
            triggers,
            "nightly-hardening.yml must keep manual workflow_dispatch",
        )
        schedule = triggers.get("schedule")
        self.assertIsInstance(schedule, list, "nightly-hardening schedule must be a list")
        self.assertEqual(len(schedule), 1, f"nightly-hardening must have exactly one cron entry: {schedule}")
        entry = schedule[0]
        self.assertIsInstance(entry, dict, f"nightly-hardening schedule entry must be a map: {entry!r}")
        self.assertEqual(
            entry.get("cron"),
            "0 5 * * 0",
            "nightly-hardening cron must be weekly (Sunday 05:00), not daily",
        )

    def test_tests_job_skipped_only_when_both_heavy_outputs_true(self) -> None:
        doc = _load_workflow(self.WORKFLOW)
        jobs = doc.get("jobs", {})
        self.assertIsInstance(jobs, dict)
        tests_job = jobs.get("tests")
        self.assertIsInstance(tests_job, dict, "ci.yml must define a tests job")

        raw_condition = tests_job.get("if")
        self.assertIsInstance(raw_condition, str, "tests job must declare an if: dedup condition")
        condition = " ".join(str(raw_condition).split())
        self.assertEqual(
            condition,
            "needs.lint.outputs.run_stock_and_loader != 'true' || "
            "needs.lint.outputs.run_kernel_6_12 != 'true'",
            "tests job must run unless both heavy outputs are 'true'",
        )

        # Semantic truth table: evaluate the shipped condition for all four
        # output combinations. The job is skipped (condition false) ONLY when
        # run_stock_and_loader and run_kernel_6_12 are both 'true'.
        evaluable = (
            condition.replace(
                "needs.lint.outputs.run_stock_and_loader", "STOCK"
            )
            .replace("needs.lint.outputs.run_kernel_6_12", "KERNEL")
            .replace("&&", " and ")
            .replace("||", " or ")
        )
        expected_runs = {
            (True, True): False,
            (True, False): True,
            (False, True): True,
            (False, False): True,
        }
        for (stock, kernel), should_run in expected_runs.items():
            with self.subTest(run_stock_and_loader=stock, run_kernel_6_12=kernel):
                result = eval(
                    evaluable,
                    {"__builtins__": {}},
                    {
                        "STOCK": "true" if stock else "false",
                        "KERNEL": "true" if kernel else "false",
                    },
                )
                self.assertIs(
                    bool(result),
                    should_run,
                    f"tests if: {should_run=} for stock={stock} kernel={kernel}",
                )

    def _ci_gate_job(self) -> dict:
        doc = _load_workflow(self.WORKFLOW)
        self.assertIsInstance(doc, dict)
        jobs = doc.get("jobs", {})
        self.assertIsInstance(jobs, dict)
        for job_name in self.CI_GATE_JOBS:
            self.assertIn(job_name, jobs, f"ci.yml missing upstream job {job_name}")
        gate = jobs.get("ci-gate")
        self.assertIsInstance(gate, dict, "ci.yml must define a ci-gate job")
        return gate

    def _ci_gate_run_block(self) -> str:
        gate = self._ci_gate_job()
        steps = gate.get("steps", [])
        self.assertIsInstance(steps, list)
        run_blocks = [
            step["run"]
            for step in steps
            if isinstance(step, dict) and isinstance(step.get("run"), str) and step["run"].strip()
        ]
        self.assertTrue(run_blocks, "ci-gate job must contain a run step")
        return run_blocks[0]

    def test_ci_gate_contract_always_needs_all_upstream_and_no_run_interpolation(self) -> None:
        gate = self._ci_gate_job()

        condition = " ".join(str(gate.get("if", "")).split())
        self.assertEqual(condition, "always()", "ci-gate must run with if: always()")

        needs = gate.get("needs")
        needs_list = needs if isinstance(needs, list) else ([needs] if needs is not None else [])
        needs_list = [str(item) for item in needs_list]
        self.assertEqual(len(needs_list), len(self.CI_GATE_JOBS), f"ci-gate needs must have no duplicates: {needs_list}")
        self.assertEqual(
            set(needs_list),
            set(self.CI_GATE_JOBS),
            f"ci-gate needs must cover all 9 upstream jobs: {needs_list}",
        )

        # Synthetic RES_* names used by the executable test must match the
        # shipped env mapping job-for-job, otherwise the sandbox run would
        # exercise variables the real job never sets.
        env = gate.get("env", {}) or {}
        self.assertIsInstance(env, dict)
        expected_env = {
            "RES_LINT": "lint",
            "RES_CLEANROOM": "cleanroom",
            "RES_TESTS": "tests",
            "RES_SANITIZERS": "sanitizers",
            "RES_STOCK_KBUILD": "stock-kbuild",
            "RES_LOADER": "loader",
            "RES_KERNEL_6_12": "kernel-6-12",
            "RES_QEMU_SMOKE": "qemu-smoke",
            "RES_ARTIFACT_VERIFY": "artifact-verify",
        }
        for var, job_name in expected_env.items():
            with self.subTest(env_var=var, job=job_name):
                self.assertEqual(env.get(var), "${{ needs.%s.result }}" % job_name)

        run_block = self._ci_gate_run_block()
        self.assertNotIn(
            "${{",
            run_block,
            "ci-gate run: must never interpolate GitHub expressions (CWE-78)",
        )
        self.assertNotIn("}}", run_block)

    @staticmethod
    def _sandbox_snapshot(sandbox: Path) -> dict[str, str]:
        snapshot: dict[str, str] = {}
        for path in sorted(sandbox.rglob("*")):
            if path.is_file():
                rel = path.relative_to(sandbox).as_posix()
                snapshot[rel] = hashlib.sha256(path.read_bytes()).hexdigest()
        return snapshot

    def _run_ci_gate(self, results: dict[str, str]) -> tuple[int, str, str]:
        """Execute the shipped ci-gate run script under bash in a sandbox.

        Returns (exit_code, combined output, step summary). Asserts sandbox
        immutability apart from the intended GITHUB_STEP_SUMMARY append:
        no other file may appear, disappear, or change, and no .tmp residue.
        """
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to execute the ci-gate logic")
        self.assertEqual(set(results), set(self.CI_GATE_JOBS))

        run_block = self._ci_gate_run_block()
        sandbox = Path(tempfile.mkdtemp(prefix="sp16_ci_gate_"))
        try:
            (sandbox / "ci_gate.sh").write_text(run_block + "\n", encoding="utf-8", newline="\n")
            (sandbox / "driver.sh").write_text(self.CI_GATE_DRIVER_SH, encoding="utf-8", newline="\n")
            (sandbox / "github_step_summary").write_text("", encoding="utf-8", newline="\n")
            before = self._sandbox_snapshot(sandbox)

            proc = _POSIX.run(
                [
                    "sh",
                    _POSIX.to_posix(sandbox / "driver.sh"),
                    _POSIX.to_posix(sandbox),
                    *[results[job] for job in self.CI_GATE_JOBS],
                ]
            )

            after = self._sandbox_snapshot(sandbox)
            self.assertEqual(set(after), set(before), "ci-gate sandbox file listing must not change")
            self.assertFalse(
                [name for name in after if name.endswith(".tmp")],
                f"ci-gate must leave no .tmp residue: {sorted(after)}",
            )
            for rel, digest in before.items():
                if rel == "github_step_summary":
                    continue
                self.assertEqual(after[rel], digest, f"ci-gate must not mutate sandbox file {rel}")

            summary_file = sandbox / "github_step_summary"
            summary = summary_file.read_text(encoding="utf-8") if summary_file.is_file() else ""
            return proc.returncode, proc.stdout + proc.stderr, summary
        finally:
            _remove_tree(sandbox)

    def test_ci_gate_run_script_decision_matrix(self) -> None:
        # (a) Docs-only: tests succeeded, every heavy job skipped -> pass.
        docs_only = {
            "lint": "success",
            "cleanroom": "success",
            "tests": "success",
            "sanitizers": "skipped",
            "stock-kbuild": "skipped",
            "loader": "skipped",
            "kernel-6-12": "skipped",
            "qemu-smoke": "skipped",
            "artifact-verify": "skipped",
        }
        # (b) Full build: duplicate tests job skipped, artifact-verify
        # succeeded (it re-runs the whole suite over staged artifacts).
        full_build = {
            "lint": "success",
            "cleanroom": "success",
            "tests": "skipped",
            "sanitizers": "success",
            "stock-kbuild": "success",
            "loader": "success",
            "kernel-6-12": "success",
            "qemu-smoke": "success",
            "artifact-verify": "success",
        }
        # (c) Any upstream failure fails the gate even when both the tests
        # job and artifact-verify succeeded.
        kernel_failure = dict(full_build, tests="success", **{"kernel-6-12": "failure"})
        # (d) Neither tests nor artifact-verify succeeding fails the gate:
        # nothing proved the suite passed.
        neither_succeeded = dict(full_build, **{"artifact-verify": "skipped"})

        cases = (
            ("docs_only_tests_success_heavy_skipped", docs_only, 0),
            ("full_build_tests_skipped_artifact_success", full_build, 0),
            ("kernel_failure_fails_gate", kernel_failure, 1),
            ("neither_tests_nor_artifact_success", neither_succeeded, 1),
        )
        for name, results, expected_rc in cases:
            with self.subTest(case=name, results=results):
                returncode, output, summary = self._run_ci_gate(results)
                self.assertIsInstance(returncode, int)
                self.assertEqual(
                    returncode,
                    expected_rc,
                    msg=f"ci-gate case {name}: output={output!r} summary={summary!r}",
                )
                self.assertIn("### CI Gate", summary)
                for job_name in self.CI_GATE_JOBS:
                    self.assertIn(f"| {job_name} | {results[job_name]} |", summary)

    # --- CI Phase 2B: GHCR container images, pull credentials, least privilege ---

    STOCK_CONTAINER_JOBS: tuple[str, ...] = ("stock-kbuild", "loader")
    MAINLINE_CONTAINER_JOBS: tuple[str, ...] = ("kernel-6-12", "qemu-smoke")
    RUNNER_NATIVE_JOBS: tuple[str, ...] = (
        "lint",
        "cleanroom",
        "tests",
        "sanitizers",
        "artifact-verify",
        "ci-gate",
    )
    STOCK_IMAGE = "ghcr.io/labestiaroot/newkernel-stock-3-0-101:latest"
    MAINLINE_IMAGE = "ghcr.io/labestiaroot/newkernel-mainline-6-12:latest"

    def test_ci_phase2b_container_images_credentials_and_apt_free_jobs(self) -> None:
        """Phase 2B contract: pinned GHCR images + credentials, zero in-job apt-get.

        ci.yml is loaded through the structured workflow loader (never raw text
        matching), so every assertion validates the parsed job graph that the
        GitHub runner actually executes.
        """
        doc = _load_workflow(self.WORKFLOW)
        self.assertIsInstance(doc, dict)

        # (1) Pulling GHCR images with GITHUB_TOKEN requires packages: read at
        # the workflow level, otherwise every container job fails with 403.
        permissions = doc.get("permissions")
        self.assertIsInstance(permissions, dict, "ci.yml must declare top-level permissions")
        self.assertEqual(
            permissions.get("packages"),
            "read",
            "ci.yml top-level permissions must include packages: read (GHCR pull)",
        )

        jobs = doc.get("jobs", {})
        self.assertIsInstance(jobs, dict)

        expected_images: dict[str, str] = dict.fromkeys(
            self.STOCK_CONTAINER_JOBS, self.STOCK_IMAGE
        )
        expected_images.update(
            dict.fromkeys(self.MAINLINE_CONTAINER_JOBS, self.MAINLINE_IMAGE)
        )

        # (2)+(3) Each containerized job pins its image and authenticates to GHCR.
        for job_name, image in expected_images.items():
            with self.subTest(job=job_name, guard="container-image"):
                job = jobs.get(job_name)
                self.assertIsInstance(job, dict, f"ci.yml missing job {job_name}")
                container = job.get("container")
                self.assertIsInstance(
                    container, dict, f"{job_name} must declare a container: mapping"
                )
                self.assertEqual(
                    container.get("image"),
                    image,
                    f"{job_name} must run inside {image}",
                )
                credentials = container.get("credentials")
                self.assertIsInstance(
                    credentials, dict, f"{job_name} must pass GHCR pull credentials"
                )
                self.assertTrue(
                    str(credentials.get("username", "")).strip(),
                    f"{job_name} container credentials.username must be non-empty",
                )
                self.assertTrue(
                    str(credentials.get("password", "")).strip(),
                    f"{job_name} container credentials.password must be non-empty",
                )

        # (4) Toolchains are baked into the images: no step of a containerized
        # job may mutate it with apt-get (that would defeat image pinning and
        # make the job depend on live Debian mirrors).
        for job_name in expected_images:
            with self.subTest(job=job_name, guard="no-apt-get"):
                steps = jobs[job_name].get("steps")
                self.assertIsInstance(steps, list, f"{job_name} must declare steps")
                self.assertGreater(len(steps), 0, f"{job_name} must declare steps")
                for index, step in enumerate(steps):
                    if not isinstance(step, dict):
                        continue
                    run_block = step.get("run")
                    if run_block is None:
                        continue
                    self.assertNotIn(
                        "apt-get",
                        str(run_block),
                        f"{job_name} step #{index} ({step.get('name', 'unnamed')}) must not "
                        "run apt-get inside its pinned container image",
                    )

        # (5) lint, cleanroom, tests, sanitizers, artifact-verify, and ci-gate
        # stay on the hosted runner (they must not declare container:).
        # (sanitizers' and tests'/artifact-verify's apt-get is runner-side
        # and therefore intentionally outside the containerized job set).
        for job_name in self.RUNNER_NATIVE_JOBS:
            with self.subTest(job=job_name, guard="no-container"):
                job = jobs.get(job_name)
                self.assertIsInstance(job, dict, f"ci.yml missing job {job_name}")
                self.assertNotIn(
                    "container",
                    job,
                    f"{job_name} must not declare container: (runs on the hosted runner)",
                )

        # The container and runner-native job sets must exactly partition
        # the workflow jobs: every job declares container: or none at all.
        container_job_names = set(self.STOCK_CONTAINER_JOBS) | set(
            self.MAINLINE_CONTAINER_JOBS
        )
        runner_native_names = set(self.RUNNER_NATIVE_JOBS)
        self.assertEqual(
            set(jobs),
            container_job_names | runner_native_names,
            "ci.yml job set must be exactly the container jobs plus the runner-native jobs",
        )
        self.assertTrue(
            container_job_names.isdisjoint(runner_native_names),
            "container and runner-native job sets must not overlap",
        )
