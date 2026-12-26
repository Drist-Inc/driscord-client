#!/usr/bin/env bash
set -euo pipefail

readonly REQUIRED_VERSION="22.1.8"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

version_of() {
    "$1" --version 2>/dev/null | sed -nE 's/.*clang-format version ([0-9.]+).*/\1/p'
}

from_wheel() {
    local git_dir target binary
    git_dir="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir)"
    target="$git_dir/driscord-clang-format-$REQUIRED_VERSION"
    binary="$target/clang_format/data/bin/clang-format"
    if [[ ! -x "$binary" ]]; then
        command -v python3 >/dev/null || return 1
        echo "Installing clang-format $REQUIRED_VERSION into $target..." >&2
        python3 -m pip install --quiet --disable-pip-version-check --no-deps \
            --target "$target" "clang-format==$REQUIRED_VERSION" >&2 || return 1
    fi
    [[ "$(version_of "$binary")" == "$REQUIRED_VERSION" ]] || return 1
    echo "$binary"
}

resolve() {
    if [[ -n "${DRISCORD_CLANG_FORMAT:-}" ]]; then
        echo "$DRISCORD_CLANG_FORMAT"
        return
    fi
    local on_path
    on_path="$(command -v clang-format || true)"
    if [[ -n "$on_path" && "$(version_of "$on_path")" == "$REQUIRED_VERSION" ]]; then
        echo "$on_path"
        return
    fi
    from_wheel
}

if ! binary="$(resolve)" || [[ "$(version_of "$binary")" != "$REQUIRED_VERSION" ]]; then
    cat >&2 <<MESSAGE
clang-format $REQUIRED_VERSION is required: CI formats with it.
Found: ${binary:-none}${binary:+ ($(version_of "$binary"))}
Install it with:
  pip install clang-format==$REQUIRED_VERSION
or set DRISCORD_CLANG_FORMAT to that binary.
MESSAGE
    exit 1
fi

if [[ "${1:-}" == "--print-path" ]]; then
    echo "$binary"
    exit 0
fi
exec "$binary" "$@"
