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

    Every ``uses:`` target across all remaining active workflows must match
    ``PINNED_ACTION_RE``. ``ci.yml`` and ``release.yml`` must each declare at
    least one pinned ``uses:`` target so the gate cannot silently pass on an
    empty file.
    """
    for target in uses_targets:
        with case.subTest(workflow=wf_name, uses=target):
            case.assertRegex(
                target,
                PINNED_ACTION_RE,
                f"Unpinned action in {wf_name}: {target!r}",
            )
    if wf_name in {"ci.yml", "release.yml"}:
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

    BUNDLE_DRIVER_SH = r'''#!/bin/sh
set -eu
cd "$1"
export PATH="$1/bin:$PATH" GITHUB_WORKSPACE="$1" GITHUB_REPOSITORY=octo/demo LISTING="$1/listing"
exec bash -eo pipefail step.sh
'''

    def test_release_bundle_holds_only_the_sp16_image(self) -> None:
        if not _POSIX.available:
            self.skipTest("POSIX shell (or WSL on Windows) is required to run the bundle step")
        steps = _load_workflow(WORKFLOWS_DIR / "release.yml")["jobs"]["release"]["steps"]
        [step] = [s["run"] for s in steps if "bundle=" in str(s.get("run", ""))]
        step = step.replace("${{ steps.meta.outputs.version }}", "9.9.9")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sources = ["LICENSE", "VERSION", "CHANGELOG.md", "bootmenu-app/app.ini",
                       "bootmenu-app/launch-kernel.sh", "stock-kbuild/upstream-ref.lock.json",
                       "kernel/upstream-ref.lock.json"]
            # Everything the build leaves in out/, the DJS files included.
            built = ["hello_probe.ko", "kexec_ram.ko", "zImage-sp16-dtb", "imx6q-toraiz-sp16.dtb",
                     "zImage-djs1000-dtb", "imx6q-djs1000.dtb"]
            for name in sources + [f"out/{n}" for n in built]:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(f"{name}\n".encode())
            (root / "bin").mkdir()
            # Stand-ins for the two tools a host may lack. zip records its file list.
            for name, body in (("zip", 'cat >"$LISTING"\nfor a in "$@"; do\n'
                                       '    case "$a" in *.zip) cp "$LISTING" "$a" ;; esac\ndone\n'),
                               ("jq", "echo '{}'\n")):
                (root / "bin" / name).write_bytes(("#!/bin/sh\n" + body).encode())
                (root / "bin" / name).chmod(0o755)
            (root / "step.sh").write_bytes(step.encode())
            (root / "driver.sh").write_bytes(self.BUNDLE_DRIVER_SH.encode())
            proc = _POSIX.run(["sh", _POSIX.to_posix(root / "driver.sh"), _POSIX.to_posix(root)])
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            listed = {line.removeprefix("./apps/live-kernel/")
                      for line in (root / "listing").read_text().splitlines()}
        self.assertEqual(listed, {
            "LICENSE", "VERSION", "CHANGELOG.md", "app.ini", "launch-kernel.sh", "SHA256SUMS.txt",
            "locks/stock-kbuild.upstream-ref.lock.json", "locks/kernel.upstream-ref.lock.json",
            "hello_probe.ko", "kexec_ram.ko", "zImage-sp16-dtb", "imx6q-toraiz-sp16.dtb",
        })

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


class TestWave6NativeAutoMergeAndWorkflowHygiene(unittest.TestCase):
    """Native GitHub auto-merge hygiene after retiring cd-automerge.yml.

    The repository is now public and relies on GitHub Native Auto-Merge plus
    Repository Rulesets (main-protection, release-tags-protection) instead of
    a custom privileged ``workflow_run`` workflow. These tests pin that
    retirement, forbid reintroducing a privileged ``workflow_run`` attack
    surface, and keep every remaining active workflow parseable and
    SHA-pinned.
    """

    EXPECTED_WORKFLOWS = frozenset(
        {
            "ci.yml",
            "ci-images.yml",
            "hil.yml",
            "nightly-hardening.yml",
            "release.yml",
        }
    )
    PRIVILEGED_WORKFLOW_RUN_PERMISSIONS = ("contents", "pull-requests", "actions")

    def test_custom_cd_automerge_workflow_is_retired(self) -> None:
        retired = WORKFLOWS_DIR / "cd-automerge.yml"
        self.assertFalse(
            retired.exists(),
            "cd-automerge.yml must stay retired; auto-merge is handled by "
            "GitHub Native Auto-Merge + Repository Rulesets, not a custom "
            "privileged workflow_run workflow",
        )

    @staticmethod
    def _workflow_run_trigger_names(doc: dict) -> set[str]:
        triggers = _triggers(doc)
        if isinstance(triggers, dict):
            return {str(name) for name in triggers}
        if isinstance(triggers, (list, tuple, set, frozenset)):
            return {str(name) for name in triggers}
        if isinstance(triggers, str):
            return {triggers}
        return set()

    @classmethod
    def _privileged_permissions(cls, permissions) -> list[str]:
        if isinstance(permissions, dict):
            return [
                name
                for name in cls.PRIVILEGED_WORKFLOW_RUN_PERMISSIONS
                if str(permissions.get(name, "")).lower() == "write"
            ]
        if isinstance(permissions, str) and permissions == "write-all":
            return list(cls.PRIVILEGED_WORKFLOW_RUN_PERMISSIONS)
        return []

    def test_zero_write_privileged_workflow_run_triggers(self) -> None:
        wf_paths = sorted(WORKFLOWS_DIR.glob("*.yml"))
        self.assertGreater(len(wf_paths), 0, "no active workflows found")
        for wf_path in wf_paths:
            with self.subTest(workflow=wf_path.name):
                doc = _load_workflow(wf_path)
                self.assertIsInstance(
                    doc, dict, f"{wf_path.name} must parse into a mapping"
                )
                if "workflow_run" not in self._workflow_run_trigger_names(doc):
                    continue
                offenders: list[str] = self._privileged_permissions(
                    doc.get("permissions")
                )
                jobs = doc.get("jobs", {})
                if isinstance(jobs, dict):
                    for job_name, job in jobs.items():
                        if isinstance(job, dict):
                            for name in self._privileged_permissions(
                                job.get("permissions")
                            ):
                                offenders.append(f"job {job_name!s}: {name}")
                self.assertEqual(
                    offenders,
                    [],
                    f"{wf_path.name} uses a workflow_run trigger with write "
                    f"permissions {offenders}; native auto-merge must not be "
                    "replaced by a privileged workflow_run workflow",
                )

    def test_all_active_workflows_parse_and_stay_sha_pinned(self) -> None:
        wf_paths = sorted(WORKFLOWS_DIR.glob("*.yml"))
        active = {wf_path.name for wf_path in wf_paths}
        self.assertEqual(
            active,
            set(self.EXPECTED_WORKFLOWS),
            "active workflow set must be exactly the native-auto-merge set "
            "(cd-automerge.yml retired)",
        )
        for wf_path in wf_paths:
            with self.subTest(workflow=wf_path.name):
                doc = _load_workflow(wf_path)
                self.assertIsInstance(
                    doc,
                    dict,
                    f"{wf_path.name} must parse cleanly into a mapping",
                )
                jobs = doc.get("jobs")
                self.assertIsInstance(
                    jobs, dict, f"{wf_path.name} must declare a jobs mapping"
                )
                self.assertGreater(
                    len(jobs),
                    0,
                    f"{wf_path.name} must declare at least one job",
                )
                uses_targets = extract_yaml_uses_targets(
                    wf_path.read_text(encoding="utf-8")
                )
                assert_workflow_uses_pinned(self, wf_path.name, uses_targets)

        ci_images_doc = _load_workflow(WORKFLOWS_DIR / "ci-images.yml")
        self.assertIsInstance(ci_images_doc, dict)
        triggers = _triggers(ci_images_doc)
        self.assertIsInstance(
            triggers, dict, "ci-images.yml triggers must be a mapping"
        )
        push = triggers.get("push")
        self.assertIsInstance(
            push, dict, "ci-images.yml must declare a push trigger mapping"
        )
        self.assertEqual(
            push.get("branches"),
            ["main"],
            "ci-images.yml push trigger must be restricted to main",
        )

    def test_craftsman_config_reflects_public_visibility(self) -> None:
        config_path = REPO_ROOT / "craftsman.config.json"
        self.assertTrue(config_path.is_file(), f"Missing {config_path}")
        config = json.loads(config_path.read_text(encoding="utf-8"))
        self.assertIsInstance(config, dict)
        github = config.get("github")
        self.assertIsInstance(
            github, dict, "craftsman.config.json must declare a github mapping"
        )
        self.assertEqual(github.get("visibility"), "public")
        self.assertEqual(github.get("repo"), "labestiaroot/newkernel")

    def test_codeowners_is_absent_to_avoid_review_noise(self) -> None:
        codeowners = REPO_ROOT / ".github" / "CODEOWNERS"
        self.assertFalse(
            codeowners.exists(),
            f"{codeowners} must stay retired: .github/CODEOWNERS is "
            "intentionally removed so internal core-devteam Draft-to-Ready "
            "PRs do not receive automatic review-request noise, while "
            "main-protection and write permissions govern access",
        )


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
if [ "${3:-}" = "full" ]; then
    exec /bin/sh "$SANDBOX/kernel/build.sh"
fi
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
for arg in "$@"; do
    case "$arg" in
        O=*) out_dir=${arg#O=} ;;
    esac
done
python3 - "$out_dir" "$@" <<'PY'
from pathlib import Path
import struct
import sys
boards = {"imx6q-toraiz-sp16.dtb": "pioneer,toraiz-sp16", "imx6q-djs1000.dtb": "pioneer,djs1000",
          "imx6q-djs1000-peripherals.dtb": "pioneer,djs1000"}
for target in sys.argv[2:]:
    if target.startswith("nxp/imx/") and target.endswith(".dtb"):
        path = Path(sys.argv[1]) / "arch/arm/boot/dts" / target
        path.parent.mkdir(parents=True, exist_ok=True)
        # A root node whose only property is the board's compatible.
        value = boards[path.name].encode() + b"\0"
        body = struct.pack(">I4xIII", 1, 3, len(value), 0) + value + bytes(-len(value) % 4)
        body += struct.pack(">II", 2, 9)
        # The file name in the strings block tells the two DJS trees apart.
        strings = b"compatible\0" + path.name.encode() + b"\0"
        header = struct.pack(">10I", 0xD00DFEED, 56 + len(body) + len(strings), 56, 56 + len(body),
                             40, 17, 16, 0, len(strings), len(body))
        path.write_bytes(header + bytes(16) + body + strings)
    elif target == "zImage":
        path = Path(sys.argv[1]) / "arch/arm/boot/zImage"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(bytes(36) + struct.pack("<III", 0x016F2818, 0, 112) + bytes(64))
PY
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
            shutil.copytree(REPO_ROOT / "kernel/dts", kernel_dir / "dts", dirs_exist_ok=True)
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

            (sandbox / "tools").mkdir()
            shutil.copy2(TOOLS_DIR / "check-board-image.py", sandbox / "tools")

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

    def test_kernel_build_compiles_and_exports_every_tree(self) -> None:
        with self._kernel_build_fixture() as sandbox:
            calls = self._run_kernel_build_fixture(sandbox, with_ccache=False)
            targets = {arg for call in calls for arg in call["args"] if arg.endswith(".dtb")}
            self.assertEqual(targets, {"nxp/imx/imx6q-toraiz-sp16.dtb", "nxp/imx/imx6q-djs1000.dtb",
                                       "nxp/imx/imx6q-djs1000-peripherals.dtb"})
            staged = sandbox / "work/src/linux-6.12.120/arch/arm/boot/dts/nxp/imx"
            for source in (sandbox / "kernel/dts").glob("*.dts*"):
                self.assertEqual((staged / source.name).read_bytes(), source.read_bytes())
            exported = {file.name for file in (sandbox / "out").glob("*.dtb")}
            self.assertEqual(exported, {"imx6q-toraiz-sp16.dtb", "imx6q-djs1000.dtb",
                                        "imx6q-djs1000-peripherals.dtb"})
            self.assertEqual(list((sandbox / "out").glob("zImage*")), [])

    def test_kernel_build_appends_each_boards_tree_to_one_zimage(self) -> None:
        with self._kernel_build_fixture() as sandbox:
            proc = _POSIX.run(["sh", _POSIX.to_posix(sandbox / "driver.sh"),
                               _POSIX.to_posix(sandbox), "0", "full"])
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            out = sandbox / "out"
            kernel = (sandbox / "work/build-kernel-6.12/arch/arm/boot/zImage").read_bytes()
            for image, dtb in (("zImage-sp16-dtb", "imx6q-toraiz-sp16.dtb"),
                               ("zImage-djs1000-dtb", "imx6q-djs1000.dtb"),
                               ("zImage-djs1000-peripherals-dtb", "imx6q-djs1000-peripherals.dtb")):
                self.assertEqual((out / image).read_bytes(), kernel + (out / dtb).read_bytes(), image)
            built = sandbox / "work/build-kernel-6.12/arch/arm/boot/dts/nxp/imx"
            # Each DJS image takes its own tree.
            diagnostic = (built / "imx6q-djs1000.dtb").read_bytes()
            peripherals = (built / "imx6q-djs1000-peripherals.dtb").read_bytes()
            self.assertNotEqual(diagnostic, peripherals)
            self.assertEqual((out / "imx6q-djs1000.dtb").read_bytes(), diagnostic)
            self.assertEqual((out / "imx6q-djs1000-peripherals.dtb").read_bytes(), peripherals)

    def test_kernel_build_fails_when_the_image_check_refuses(self) -> None:
        with self._kernel_build_fixture() as sandbox:
            tool = sandbox / "tools/check-board-image.py"
            tool.write_bytes(b"raise SystemExit(1)\n")
            proc = _POSIX.run(["sh", _POSIX.to_posix(sandbox / "driver.sh"),
                               _POSIX.to_posix(sandbox), "0", "full"])
            self.assertNotEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_kernel_build_refuses_a_missing_device_tree_source(self) -> None:
        for name in sorted(path.name for path in (REPO_ROOT / "kernel/dts").glob("*.dts*")):
            with self.subTest(missing=name), self._kernel_build_fixture() as sandbox:
                (sandbox / "kernel/dts" / name).unlink()
                before = {p.relative_to(sandbox).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in sandbox.rglob("*") if p.is_file()}
                proc = _POSIX.run(["sh", _POSIX.to_posix(sandbox / "driver.sh"),
                                   _POSIX.to_posix(sandbox), "0"])
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn(name, proc.stdout + proc.stderr)
                after = {p.relative_to(sandbox).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                         for p in sandbox.rglob("*") if p.is_file()}
                # The driver only adds its tool wrappers. The build writes nothing.
                self.assertEqual({k: v for k, v in after.items() if not k.startswith("bin/")},
                                 {k: v for k, v in before.items() if not k.startswith("bin/")})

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

    def test_board_image_checker_pr_runs_the_kernel_job(self) -> None:
        outputs, _summary, _calls = self._run_path_gates(
            event="pull_request", pages=[["tools/check-board-image.py"]]
        )
        self._assert_outputs(outputs, stock=False, kernel=True, sanitizers=False)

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
