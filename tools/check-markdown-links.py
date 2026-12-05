#!/usr/bin/env python3
"""Verify that all relative Markdown file links under --root resolve to existing files."""
import argparse
import re
import sys
from pathlib import Path
from urllib.parse import unquote

SKIP_DIRS = frozenset({
    ".git",
    "__pycache__",
    "node_modules",
    "work",
    "build",
    "out",
    "dist",
    ".gemini",
})

FENCE_RE = re.compile(r"^\s*(?:```|~~~)")
INLINE_CODE_RE = re.compile(r"`[^`]*`")
LINK_RE = re.compile(r"!?\[[^\]]*\]\(([^)]+)\)")
EXTERNAL_SCHEMES = ("http://", "https://", "mailto:", "tel:")


def normalize_target(raw_target: str) -> str:
    target = raw_target.strip()
    if target.startswith("<") and ">" in target:
        target = target[1:target.index(">")].strip()
    else:
        # Drop optional Markdown link title: path "title" or path 'title'
        target = re.split(r"\s+[\"']", target, maxsplit=1)[0].strip()
    return target


def check_file(md_path: Path, root: Path) -> list[str]:
    broken: list[str] = []
    in_fence = False
    lines = md_path.read_text(encoding="utf-8").splitlines()
    rel_md = md_path.relative_to(root).as_posix()

    for lineno, raw_line in enumerate(lines, start=1):
        if FENCE_RE.match(raw_line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue

        stripped = INLINE_CODE_RE.sub("", raw_line)
        for match in LINK_RE.finditer(stripped):
            target = normalize_target(match.group(1))
            if not target or target.startswith("#"):
                continue
            if target.lower().startswith(EXTERNAL_SCHEMES):
                continue

            path_part = target.split("#", 1)[0].split("?", 1)[0]
            if not path_part:
                continue
            path_part = unquote(path_part)

            if path_part.startswith("/"):
                resolved = (root / path_part.lstrip("/")).resolve()
            else:
                resolved = (md_path.parent / path_part).resolve()

            try:
                resolved.relative_to(root)
            except ValueError:
                broken.append(f"{rel_md}:{lineno}: out-of-root link '{target}'")
                continue

            if not resolved.exists():
                broken.append(f"{rel_md}:{lineno}: broken link '{target}'")

    return broken


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify relative Markdown links resolve to existing files on disk."
    )
    parser.add_argument(
        "--root",
        type=Path,
        default=Path("."),
        help="Root directory to scan (default: current directory).",
    )
    args = parser.parse_args()

    root = args.root.resolve()
    if not root.is_dir():
        print(f"Root directory not found: {args.root}", file=sys.stderr)
        return 1

    md_files: list[Path] = []
    for path in sorted(root.rglob("*.md")):
        rel_parts = path.relative_to(root).parts
        if any(part in SKIP_DIRS for part in rel_parts):
            continue
        md_files.append(path)

    broken: list[str] = []
    for md_path in md_files:
        broken.extend(check_file(md_path, root))

    if broken:
        for item in broken:
            print(item)
        return 1

    print(f"markdown-links OK ({len(md_files)} files)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
