#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export CCACHE_BASEDIR="$ROOT"
export CCACHE_NOHASHDIR=1

cache="${DRISCORD_ANDROID_CACHE:-$ROOT/.cache/android}"
if [ -z "${DRISCORD_QT_ANDROID_ROOT:-}" ]; then
    if [ ! -f "$cache/env.sh" ]; then
        echo 'Prepare the Android tools first: python3 scripts/prepare_android.py' >&2
        exit 1
    fi
    source "$cache/env.sh"
fi
export PATH="$JAVA_HOME/bin:$PATH"

case "${DRISCORD_CLIENT_ENVIRONMENT:-production}" in
    production) preset=client-android ;;
    testing) preset=client-android-testing ;;
    *) echo 'DRISCORD_CLIENT_ENVIRONMENT must be production or testing' >&2; exit 1 ;;
esac
build_dir="${DRISCORD_ANDROID_BUILD_DIR:-$ROOT/.builds/${DRISCORD_BUILD_TAG:-}$preset}"
cmake --preset "$preset" -B "$build_dir" \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache "$@"
# androiddeployqt leaves removed dependencies in its staging directory.
cmake -E rm -rf "$build_dir/client/android-build"
cmake --build "$build_dir" --target apk

apk="$build_dir/client/android-build/driscord_client.apk"
if [ ! -f "$apk" ]; then
    echo "The Qt APK target did not produce $apk" >&2
    exit 1
fi
python3 - "$apk" <<'PY'
from pathlib import PurePosixPath
import sys
import zipfile

PRUNED_STYLES = ("Fusion", "FluentWinUI3", "Imagine", "Material", "Universal")
FORBIDDEN_PREFIXES = (
    "libQt6Test_",
    "libQt6QuickTest_",
    "libqml_QtTest_",
    "libplugins_qmltooling_",
    *(f"libQt6QuickControls2{style}" for style in PRUNED_STYLES),
    *(f"libqml_QtQuick_Controls_{style}" for style in PRUNED_STYLES),
)

with zipfile.ZipFile(sys.argv[1]) as package:
    forbidden = [name for name in package.namelist()
                 if PurePosixPath(name).name.startswith(FORBIDDEN_PREFIXES)
                 or "/QtTest/" in name
                 or any(f"/QtQuick/Controls/{style}/" in name for style in PRUNED_STYLES)]
if forbidden:
    raise SystemExit("Forbidden tooling or pruned QQC2 style in release APK: " + ", ".join(forbidden))
PY
mkdir -p outputs/android
signer="$ANDROID_SDK_ROOT/build-tools/36.0.0/apksigner"
aligner="$ANDROID_SDK_ROOT/build-tools/36.0.0/zipalign"
output="$ROOT/outputs/android/driscord-android-arm64.apk"
if [ -z "${DRISCORD_ANDROID_KEYSTORE:-}" ] && "$signer" verify "$apk" >/dev/null 2>&1; then
    cp "$apk" "$output"
else
    keystore="${DRISCORD_ANDROID_KEYSTORE:-$cache/debug.keystore}"
    export DRISCORD_ANDROID_KEYSTORE_PASSWORD="${DRISCORD_ANDROID_KEYSTORE_PASSWORD:-android}"
    if [ -n "${DRISCORD_ANDROID_KEYSTORE:-}" ] && [ ! -f "$keystore" ]; then
        echo "The release keystore $keystore does not exist" >&2
        exit 1
    fi
    if [ ! -f "$keystore" ]; then
        "$JAVA_HOME/bin/keytool" -genkeypair -noprompt -keystore "$keystore" \
            -storepass android -keypass android -alias androiddebugkey \
            -dname 'CN=Android Debug,O=Android,C=US' -keyalg RSA -keysize 2048 -validity 10000
    fi
    "$aligner" -f -P 16 4 "$apk" "$build_dir/aligned.apk"
    "$signer" sign --ks "$keystore" --ks-pass env:DRISCORD_ANDROID_KEYSTORE_PASSWORD \
        --out "$output" "$build_dir/aligned.apk"
fi
"$signer" verify --verbose "$output"
"$aligner" -c -P 16 4 "$output"
echo "APK: $ROOT/outputs/android/driscord-android-arm64.apk"
