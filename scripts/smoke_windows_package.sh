#!/usr/bin/env bash
set -Eeuo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <staged-package-directory>" >&2
    exit 2
fi

staging=$(cd "$1" && pwd)
isolatedWineprefix="${WINEPREFIX:-$HOME/.wine-driscord-${DRISCORD_BUILD_TAG:-}windows-tests}"
xdgRuntime=$(mktemp -d "${TMPDIR:-/tmp}/driscord-wine-runtime.XXXXXX")
chmod 700 "$xdgRuntime"

export WINEPREFIX="$isolatedWineprefix"
export WINEDLLOVERRIDES=winealsa.drv=d
export WINEDEBUG=-all
export XDG_RUNTIME_DIR="$xdgRuntime"

report_failure() {
    local status=$?
    local found=0
    trap - EXIT

    if ((status != 0)); then
        echo "Packaged Windows client smoke failed with status $status" >&2
        if [[ -d "$isolatedWineprefix" ]]; then
            while IFS= read -r -d '' logfile; do
                found=1
                echo "--- tail: $logfile ---" >&2
                tail -n 100 -- "$logfile" >&2 || true
            done < <(find "$isolatedWineprefix" -type f \
                \( -name cef-activities.log -o -name driscord.stderr.log -o -name driscord.log \) \
                -print0)
        fi
        if ((found == 0)); then
            echo "No matching client logs found under the isolated Wine prefix" >&2
        fi
    fi

    rm -rf -- "$xdgRuntime" || true
    exit "$status"
}
trap report_failure EXIT

mkdir -p "$isolatedWineprefix"
test -d "$isolatedWineprefix/drive_c"

output=$(cd "$staging" && timeout 180 wine driscord_client.exe --version)
printf '%s\n' "$output"
[[ "$output" == "Driscord "* ]]

# Wine's icacls is a stub; native Windows must validate CEF's LPAC sandbox.
(cd "$staging" && timeout 300 env DRISCORD_CEF_TEST_NO_GPU=1 WINEDEBUG=-all,+seh wine driscord_client.exe --smoke-test)
