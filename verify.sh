#!/usr/bin/env bash
# MemoryKSU post-build sanity check (AGENTS.md §7).
#
#   ./verify.sh [dist/memoryksu-<version>.zip]
#
# Checks the finished zip rather than the sources: KernelSU module contract, LF-only
# text, arm64 ELF daemon, the AGENTS.md §1 allowlist and forbidden operations, and that
# the repository tree matches REPO_LAYOUT.md (§6.1). One FAIL line per violation,
# exit status 1 when there was any. The checks live in tools/module_zip.py.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

die() { printf 'verify.sh: %s\n' "$*" >&2; exit 1; }

native_path() {
  if command -v cygpath >/dev/null 2>&1; then cygpath -m "$1"; else printf '%s\n' "$1"; fi
}

find_python() {
  local candidate
  for candidate in python3 python py; do
    if "$candidate" -c 'import sys; sys.exit(0 if sys.version_info >= (3, 8) else 1)' >/dev/null 2>&1; then
      command -v "$candidate"
      return 0
    fi
  done
  return 1
}

PYTHON="$(find_python)" || die "Python 3.8 or newer is required"
ZIP="${1:-$ROOT/dist/memoryksu-$(sed -n 's/^version=//p' module.prop).zip}"
[ -f "$ZIP" ] || die "$ZIP not found (run ./build.sh first)"

exec "$PYTHON" "$(native_path "$ROOT/tools/module_zip.py")" verify "$(native_path "$ROOT")" "$(native_path "$ZIP")"
