#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$SCRIPT_DIR/.." && pwd)
cd "$REPO_ROOT" || exit 1

resolve_python() {
  for cand in python3 python; do
    if command -v "$cand" >/dev/null 2>&1; then
      if "$cand" -V >/dev/null 2>&1; then
        ver=$("$cand" -V 2>&1)
        case "$ver" in
          "Python 3."*)
            command -v "$cand"
            return 0
            ;;
        esac
      fi
    fi
  done
  return 1
}

PY=$(resolve_python) || {
  echo "error: Python 3 interpreter not found" >&2
  exit 1
}

exec "$PY" -m unittest discover -s tests -v
