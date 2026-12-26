#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION=3.5.9
SOURCE_SHA256=603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
SOURCE_URL="https://github.com/openssl/openssl/releases/download/openssl-$VERSION/openssl-$VERSION.tar.gz"
[ -z "${CI_FETCH_URL:-}" ] || SOURCE_URL="${CI_FETCH_URL%/}/${SOURCE_URL#https://}"
API=28
NDK_VERSION=27.2.12479018

die() {
    echo "ERROR: $*" >&2
    exit 1
}

for command in curl perl make patchelf python3 sha256sum tar ccache; do
    command -v "$command" >/dev/null || die "Android OpenSSL build needs $command"
done
[[ "$(uname -s)" == Linux ]] || die "Run the Android OpenSSL build on Linux or WSL"
ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:?set ANDROID_NDK_ROOT to Android NDK $NDK_VERSION}"
ANDROID_NDK_ROOT="$(cd "$ANDROID_NDK_ROOT" && pwd)"
actual_ndk="$(sed -n 's/^Pkg.Revision[[:space:]]*=[[:space:]]*//p' \
    "$ANDROID_NDK_ROOT/source.properties" | tr -d '\r[:space:]')"
[[ "$actual_ndk" == "$NDK_VERSION" ]] || die "NDK $NDK_VERSION is required; found $actual_ndk"
toolchain="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64"
[[ -x "$toolchain/bin/clang" ]] || die "The NDK Linux x86_64 toolchain is unavailable"
export ANDROID_NDK_ROOT
export PATH="$toolchain/bin:$PATH"
export CCACHE_BASEDIR="$ROOT" CCACHE_NOHASHDIR=1

out="${DRISCORD_ANDROID_OPENSSL_ROOT:-$ROOT/.cache/android/openssl/arm64-v8a}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
cache="${DRISCORD_ANDROID_OPENSSL_BUILD_ROOT:-$ROOT/.cache/android/openssl-build}"
mkdir -p "$cache"
cache="$(cd "$cache" && pwd)"
script_sha="$(sha256sum "$0" | cut -d' ' -f1)"
key="$(printf '%s\n' "$SOURCE_SHA256" "$NDK_VERSION" "$API" "$script_sha" | sha256sum | cut -d' ' -f1)"
manifest="openssl=$VERSION source=$SOURCE_SHA256 ndk=$NDK_VERSION api=$API abi=arm64-v8a key=$key"

verify() {
    python3 - "$1/libcrypto_3.so" "$1/libssl_3.so" <<'PY'
import struct
import sys

for path in sys.argv[1:]:
    with open(path, "rb") as file:
        header = file.read(64)
        if len(header) != 64 or header[:6] != b"\x7fELF\x02\x01":
            raise SystemExit(f"Android OpenSSL is not a little-endian ELF64 library: {path}")
        if struct.unpack_from("<HH", header, 16) != (3, 183):
            raise SystemExit(f"Android OpenSSL is not an AArch64 shared library: {path}")
        phoff = struct.unpack_from("<Q", header, 32)[0]
        phsize, phcount = struct.unpack_from("<HH", header, 54)
        loads = 0
        for index in range(phcount):
            file.seek(phoff + index * phsize)
            segment = file.read(phsize)
            if struct.unpack_from("<I", segment)[0] != 1:
                continue
            loads += 1
            alignment = struct.unpack_from("<Q", segment, 48)[0]
            if alignment < 16384:
                raise SystemExit(f"Android OpenSSL does not support 16 KB pages: {path}")
            offset, address = struct.unpack_from("<QQ", segment, 8)
            file_size = struct.unpack_from("<Q", segment, 32)[0]
            if file_size and offset % alignment != address % alignment:
                raise SystemExit(f"Android OpenSSL has a misaligned file-backed load segment: {path}")
        if not loads:
            raise SystemExit(f"Android OpenSSL has no ELF load segments: {path}")
PY
    [[ "$(patchelf --print-soname "$1/libcrypto_3.so")" == libcrypto_3.so ]] \
        || die "Invalid Android libcrypto SONAME"
    [[ "$(patchelf --print-soname "$1/libssl_3.so")" == libssl_3.so ]] \
        || die "Invalid Android libssl SONAME"
    patchelf --print-needed "$1/libssl_3.so" | grep -Fx libcrypto_3.so >/dev/null \
        || die "Android libssl does not use the packaged libcrypto_3.so"
}

if [[ -f "$out/build-manifest.txt" && "$(cat "$out/build-manifest.txt")" == "$manifest" \
    && -f "$out/libcrypto_3.so" && -f "$out/libssl_3.so" \
    && -f "$out/include/openssl/ssl.h" && -f "$out/include/openssl/configuration.h" \
    && -f "$out/include/openssl/opensslv.h" && -f "$out/include/openssl/opensslconf.h" ]]; then
    verify "$out"
    printf '%s\n' "$out"
    exit 0
fi

archive="${DRISCORD_ANDROID_OPENSSL_SOURCE_ARCHIVE:-$cache/openssl-$VERSION.tar.gz}"
if [[ ! -f "$archive" ]]; then
    echo "Downloading OpenSSL $VERSION for Android" >&2
    part="$archive.part.$$"
    curl --fail --silent --show-error --location --retry 3 --connect-timeout 30 --output "$part" "$SOURCE_URL" >&2
    printf '%s  %s\n' "$SOURCE_SHA256" "$part" | sha256sum --check --status \
        || die "OpenSSL $VERSION source checksum mismatch"
    mv "$part" "$archive"
fi
printf '%s  %s\n' "$SOURCE_SHA256" "$archive" | sha256sum --check --status \
    || die "OpenSSL $VERSION source checksum mismatch"

source="$cache/source-$VERSION-$SOURCE_SHA256"
if [[ ! -f "$source/.driscord-source" ]]; then
    mkdir -p "$source"
    tar -xzf "$archive" --strip-components=1 -C "$source"
    printf '%s\n' "$SOURCE_SHA256" >"$source/.driscord-source"
fi
build="$cache/build-$key"
mkdir -p "$build"
jobs="${DRISCORD_BUILD_JOBS:-8}"
[[ "$jobs" =~ ^[1-9][0-9]*$ ]] || die "DRISCORD_BUILD_JOBS must be a positive integer"
(
    cd "$build"
    if [[ ! -f Makefile ]]; then
        # OpenSSL reads this documented define to select the API. NDK clang
        # also predefines it from its target, with the same value.
        perl "$source/Configure" shared android-arm64 no-tests \
            "-D__ANDROID_API__=$API" -Wno-macro-redefined \
            -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384 >&2
    fi
    # Android Configure rewrites CC, so the compiler wrapper belongs on make's command line.
    make -s -j"$jobs" CC="$(command -v ccache) $toolchain/bin/aarch64-linux-android${API}-clang" \
        SHLIB_VERSION_NUMBER= build_libs >&2
)

staging="$(mktemp -d "$out/.staging-XXXXXXXX")"
cleanup() {
    rm -f "$staging/libcrypto_3.so" "$staging/libssl_3.so" "$staging/LICENSE.txt" "$staging/build-manifest.txt"
    rm -rf "$staging/include"
    rmdir "$staging" 2>/dev/null || true
}
trap cleanup EXIT
install -m 755 "$build/libcrypto.so" "$staging/libcrypto_3.so"
install -m 755 "$build/libssl.so" "$staging/libssl_3.so"
# Stripping after patchelf can move its added load segments out of alignment.
"$toolchain/bin/llvm-strip" --strip-unneeded "$staging/libcrypto_3.so" "$staging/libssl_3.so"
# Qt resolves this suffix at runtime. The Android loader must resolve the
# same name in libssl's dependency list, without a system OpenSSL dependency.
patchelf --page-size 16384 --set-soname libcrypto_3.so "$staging/libcrypto_3.so"
# patchelf 0.14 in the CI image corrupts SONAME when these operations are combined.
patchelf --page-size 16384 --set-soname libssl_3.so "$staging/libssl_3.so"
patchelf --page-size 16384 --replace-needed libcrypto.so libcrypto_3.so "$staging/libssl_3.so"
verify "$staging"
cp "$source/LICENSE.txt" "$staging/LICENSE.txt"
mkdir -p "$staging/include/openssl"
cp "$source"/include/openssl/*.h "$staging/include/openssl/"
cp "$build"/include/openssl/*.h "$staging/include/openssl/"
cp -R "$staging/include" "$out/"
printf '%s\n' "$manifest" >"$staging/build-manifest.txt"
for file in libcrypto_3.so libssl_3.so LICENSE.txt build-manifest.txt; do
    mv "$staging/$file" "$out/$file"
done
printf '%s\n' "$out"
