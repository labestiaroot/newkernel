#!/usr/bin/env python3
"""INV-FW-03 clean-room and secret-hygiene scanner for newkernel.

Checks text files under --root for:
  - Private RFC 1918 IPv4 literals (excluding loopback, unspecified, and RFC 5737 doc ranges)
  - Non-placeholder MAC addresses (excluding all-zeros, broadcast, and XX placeholders)
  - Host user home paths (Windows drive Users, WSL/MSYS /mnt/<drive>/Users/<user>, POSIX /home/<user>, macOS /Users/<user>)
  - Forbidden dm-crypt key filenames, PEM private keys, and literal unit key hex digests
"""
import argparse
import re
import sys
from pathlib import Path

SKIP_DIRS = frozenset({
    ".git",
    "__pycache__",
    "work",
    "build",
    "out",
    "dist",
    ".gemini",
})

BINARY_EXTENSIONS = frozenset({
    ".png", ".jpg", ".jpeg", ".gif", ".ico", ".bmp", ".ppm",
    ".zip", ".tar", ".gz", ".xz", ".bz2", ".zst", ".lzop",
    ".bin", ".ko", ".o", ".a", ".so", ".dtb", ".dtbo", ".elf", ".pyc",
})

OCTET = r"(?:25[0-5]|2[0-4]\d|1?\d?\d)"
RFC1918_RE = re.compile(
    rf"(?<![\d.])(?:192\.168\.{OCTET}\.{OCTET}"
    rf"|10\.{OCTET}\.{OCTET}\.{OCTET}"
    rf"|172\.(?:1[6-9]|2\d|3[01])\.{OCTET}\.{OCTET})(?![\d.])"
)
ALLOWED_IP_PREFIXES = ("127.0.0.", "0.0.0.", "192.0.2.", "198.51.100.", "203.0.113.")

MAC_RE = re.compile(
    r"(?<![0-9A-Fa-f:-])(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f:-])"
)
ALLOWED_MACS = frozenset({
    "00:00:00:00:00:00",
    "ff:ff:ff:ff:ff:ff",
    "00-00-00-00-00-00",
    "ff-ff-ff-ff-ff-ff",
})

HOST_PATH_RE = re.compile(
    r"(?:[A-Za-z]:[\\/]+Users[\\/]+[A-Za-z0-9._-]+"
    r"|(?<![A-Za-z0-9_])(?:/mnt)?/[A-Za-z]/Users/[A-Za-z0-9._-]+"
    r"|(?<![A-Za-z0-9_])/(?:home|Users)/[A-Za-z0-9._-]+)"
)

PEM_RE = re.compile(r"-----BEGIN\s+(?:[A-Z0-9]+\s+)?[P]RIVATE\s+KEY-----", re.I)
KEYFILE_RE = re.compile(
    r"(?:^|[\\/\s\"'=:])(?:aes[2]56|dm[-_]?crypt|luks|pdj[-_]?key)[-_a-z0-9]*\.key(?:$|[\\/\s\"',;:])",
    re.I,
)
KEY_HEX_RE = re.compile(
    r"\b(?:aes[2]56|dm[-_]?crypt|pioneer|pdj|unit[-_]?key)[a-z0-9_\s-]{0,24}(?:key|digest|hex)\s*[:=]\s*[\"']?[0-9a-fA-F]{32,64}[\"']?",
    re.I,
)


def is_binary_file(path: Path) -> bool:
    if path.suffix.lower() in BINARY_EXTENSIONS:
        return True
    try:
        with path.open("rb") as handle:
            chunk = handle.read(8192)
        return b"\x00" in chunk
    except OSError:
        return True


def scan_line(line: str) -> list[str]:
    rules: list[str] = []

    for match in RFC1918_RE.finditer(line):
        ip = match.group(0)
        if not ip.startswith(ALLOWED_IP_PREFIXES):
            rules.append("rfc1918-ipv4")
            break

    for match in MAC_RE.finditer(line):
        mac = match.group(0).lower()
        if mac not in ALLOWED_MACS:
            rules.append("mac-address")
            break

    if HOST_PATH_RE.search(line):
        rules.append("host-user-path")

    if PEM_RE.search(line) or KEYFILE_RE.search(line) or KEY_HEX_RE.search(line):
        rules.append("dmcrypt-key-material")

    return rules


def scan_tree(root: Path, exclude_tests: bool) -> list[str]:
    violations: list[str] = []
    root_resolved = root.resolve()

    for path in sorted(root_resolved.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(root_resolved)
        parts = rel.parts
        if any(part in SKIP_DIRS for part in parts):
            continue
        if exclude_tests and parts and parts[0] == "tests":
            continue
        if is_binary_file(path):
            continue

        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue

        rel_posix = rel.as_posix()
        for lineno, line in enumerate(text.splitlines(), start=1):
            for rule in scan_line(line):
                violations.append(f"{rel_posix}:{lineno}: {rule}")

    return violations


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Scan repository text files for INV-FW-03 clean-room violations."
    )
    parser.add_argument(
        "--root",
        type=Path,
        default=Path("."),
        help="Root directory to scan (default: current directory).",
    )
    parser.add_argument(
        "--exclude-tests",
        action="store_true",
        help="Skip files under tests/ when scanning.",
    )
    args = parser.parse_args()

    if not args.root.is_dir():
        print(f"Root directory not found: {args.root}", file=sys.stderr)
        return 1

    violations = scan_tree(args.root, args.exclude_tests)
    if violations:
        for item in violations:
            print(item)
        return 1

    print(f"clean-room OK ({args.root})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
