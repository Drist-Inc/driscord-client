#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"

usage() {
    echo "Usage: $0 [--check]" >&2
    exit 2
}

case "${1:-}" in
    "") MODE="format" ;;
    --check) MODE="check" ;;
    *) usage ;;
esac
(( $# <= 1 )) || usage

# The exact version CI checks with; see scripts/clang-format.sh.
CLANG_FORMAT="$("$ROOT/scripts/clang-format.sh" --print-path)"

cd "$ROOT"

mapfile -d '' -t FILES < <(
    git ls-files -z --cached --others --exclude-standard -- \
        'shared/*.cpp' 'shared/*.hpp' 'shared/*.h' \
        'client/*.cpp' 'client/*.hpp' 'client/*.h' \
        | LC_ALL=C sort -zu
)

if (( ${#FILES[@]} == 0 )); then
    echo "No files to format."
    exit 0
fi

if [[ "$MODE" == "check" ]]; then
    "$CLANG_FORMAT" --dry-run --Werror "${FILES[@]}"
    echo "All ${#FILES[@]} files match $("$CLANG_FORMAT" --version)."
else
    "$CLANG_FORMAT" -i "${FILES[@]}"
    echo "Formatted ${#FILES[@]} files."
fi
