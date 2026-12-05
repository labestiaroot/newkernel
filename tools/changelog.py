#!/usr/bin/env python3
"""Print the CHANGELOG.md section of a version (release notes), or check that it exists.

    tools/changelog.py 0.0.1            # print the "## [0.0.1]" section body
    tools/changelog.py --check 0.0.1    # exit 1 if missing or empty body
"""
import argparse
import re
import sys
from pathlib import Path

DEFAULT_CHANGELOG = Path(__file__).resolve().parent.parent / "CHANGELOG.md"


def section(version: str, changelog_path: Path = DEFAULT_CHANGELOG):
    text = changelog_path.read_text(encoding="utf-8")
    pattern = rf"^## \[{re.escape(version)}\][^\n]*\n(.*?)(?=^## \[|\Z)"
    match = re.search(pattern, text, re.S | re.M)
    return match.group(1).strip() if match else None


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Verify or extract a version section from CHANGELOG.md."
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Exit 0 only if the version heading exists with a non-empty body.",
    )
    parser.add_argument(
        "--changelog",
        type=Path,
        default=DEFAULT_CHANGELOG,
        help="Path to CHANGELOG.md (defaults to repo root).",
    )
    parser.add_argument("version", help="Semantic version to query (e.g. 0.0.1).")
    args = parser.parse_args()

    if not args.changelog.is_file():
        print(f"Missing changelog file: {args.changelog}", file=sys.stderr)
        return 1

    body = section(args.version, args.changelog)
    if not body:
        print(
            f"{args.changelog.name} has no non-empty '## [{args.version}]' section",
            file=sys.stderr,
        )
        return 1

    if not args.check:
        print(body)
    return 0


if __name__ == "__main__":
    sys.exit(main())
