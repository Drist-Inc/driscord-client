#!/usr/bin/env bash
set -euo pipefail

runtime=${1:?expected the standalone web runtime directory}
archive=${2:?expected the release archive path}
brotli=${DRISCORD_BROTLI:-brotli}
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git log -1 --format=%ct 2>/dev/null || echo 0)
fi
export SOURCE_DATE_EPOCH

assets=(
    driscord_web.html driscord_web.js driscord_web.wasm driscord.svg
    app.js account.js extras.js voice.js admin.js settings.js english.js rooms.js space.js keybinds.js emoji.js conversation.js mentions.js mobile.js playback.js media-worker.js
    app.css account.css extras.css conversation.css mentions.css mobile.css playback.css media-settings.css rooms.css space.css keybinds.css browser-session.js livekit-media.js
    livekit-client.umd.js livekit-client.LICENSE LICENSE-LUCIDE.txt LICENSE-TWEMOJI-GRAPHICS.txt
    driscord_rnnoise.wasm rnnoise-worklet.js audio-sensitivity-worklet.js rnnoise.LICENSE
    camera-effects-worker.mjs driscord_camera_effects.wasm portrait_pp_humansegv2_lite.dseg
    camera-model.LICENSE camera-model.README.md
    sounds.js invite.js invite.html sources.json
    call_ringing.wav call_calling.wav user_join.wav user_leave.wav stream_user_joined.wav stream_user_left.wav
    stream_started.wav stream_ended.wav mute.wav unmute.wav deafen.wav undeafen.wav message.wav
)
compressible=(
    driscord_web.html driscord_web.js driscord_web.wasm
    app.js account.js extras.js voice.js admin.js settings.js english.js rooms.js space.js keybinds.js emoji.js conversation.js mentions.js mobile.js playback.js media-worker.js
    app.css account.css extras.css conversation.css mentions.css mobile.css playback.css media-settings.css rooms.css space.css keybinds.css browser-session.js livekit-media.js
    livekit-client.umd.js driscord_rnnoise.wasm rnnoise-worklet.js audio-sensitivity-worklet.js
    camera-effects-worker.mjs driscord_camera_effects.wasm portrait_pp_humansegv2_lite.dseg
    sounds.js invite.js invite.html
)
for index in {0..31}; do
    assets+=("emoji-$index.svg")
    compressible+=("emoji-$index.svg")
done

declare -A allowed=()
for asset in "${assets[@]}"; do
    allowed["$asset"]=1
done
for asset in "${compressible[@]}"; do
    allowed["$asset.br"]=1
    allowed["$asset.gz"]=1
done

for asset in "${assets[@]}"; do
    if [ ! -s "$runtime/$asset" ]; then
        echo "Missing standalone web asset: $runtime/$asset" >&2
        exit 1
    fi
done
if [ ! -x "$brotli" ] && ! command -v "$brotli" >/dev/null 2>&1; then
    echo "Missing Brotli decoder: $brotli" >&2
    exit 1
fi
for asset in "${compressible[@]}"; do
    for suffix in .br .gz; do
        packed="$runtime/$asset$suffix"
        if [ ! -s "$packed" ]; then
            echo "Missing precompressed web asset: $packed" >&2
            exit 1
        fi
    done
done
for path in "$runtime"/* "$runtime"/.[!.]*; do
    [ -e "$path" ] || continue
    name=${path##*/}
    if [ ! "${allowed[$name]+yes}" ]; then
        echo "Unexpected runtime asset (legacy or unreviewed): $name" >&2
        exit 1
    fi
done

livekit=.cache/browser-livekit
if [ ! -s "$livekit/livekit-client.umd.js" ] || [ ! -s "$livekit/livekit-client.LICENSE" ]; then
    echo "Missing pinned LiveKit SDK or license in $livekit" >&2
    exit 1
fi

mkdir -p "$(dirname "$archive")"
temporary=$(mktemp "${archive}.XXXXXX")
staging=$(mktemp -d "${archive}.stage.XXXXXX")
trap 'rm -f -- "$temporary"; rm -rf -- "$staging"' EXIT
mkdir "$staging/runtime"
for asset in "${assets[@]}"; do
    install -m 0644 -p "$runtime/$asset" "$staging/runtime/$asset"
done
for asset in "${compressible[@]}"; do
    source_file="$staging/runtime/$asset"
    install -m 0644 "$runtime/$asset.br" "$source_file.br"
    install -m 0644 "$runtime/$asset.gz" "$source_file.gz"
    gzip -dc "$source_file.gz" | cmp "$source_file"
    "$brotli" -dc "$source_file.br" | cmp "$source_file"
    # The proxy rejects encodings older than their source. A clock adjustment
    # during staging must not invalidate byte-verified copies in the archive.
    touch -r "$source_file" "$source_file.br" "$source_file.gz"
done
# The stage target emits both encodings and verifies them against their source.
# Bundle the standalone local preview proxy alongside the runtime.
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -trimpath -buildvcs=false -ldflags='-s -w -buildid=' \
    -o "$staging/web-preview" client/web-preview/localproxy/main.go
# Create a deterministic tar.gz with Python stdlib so Linux, macOS, and Windows
# (where system bsdtar rejects GNU --sort=name) produce identical archives.
python3 - "$staging" "$temporary" "$SOURCE_DATE_EPOCH" <<'PY'
import gzip
import os
import sys
import tarfile
from pathlib import Path

staging = Path(sys.argv[1])
out_path = Path(sys.argv[2])
mtime = int(sys.argv[3])

entries = []
for root_name in ("runtime", "web-preview"):
    root = staging / root_name
    entries.append((root_name, root))
    if root.is_dir():
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames.sort()
            filenames.sort()
            rel_dir = Path(dirpath).relative_to(staging)
            for name in dirnames:
                p = Path(dirpath) / name
                entries.append(((rel_dir / name).as_posix(), p))
            for name in filenames:
                p = Path(dirpath) / name
                entries.append(((rel_dir / name).as_posix(), p))

entries.sort(key=lambda item: item[0])

with out_path.open("wb") as raw:
    with gzip.GzipFile(filename="", mode="wb", mtime=0, fileobj=raw) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tf:
            for arcname, path in entries:
                info = tf.gettarinfo(str(path), arcname=arcname)
                info.uid = 0
                info.gid = 0
                info.uname = ""
                info.gname = ""
                info.mtime = mtime
                info.mode = 0o755 if (info.isdir() or arcname == "web-preview") else 0o644
                if info.isreg():
                    with path.open("rb") as src:
                        tf.addfile(info, src)
                else:
                    tf.addfile(info)
PY
mv -f -- "$temporary" "$archive"
du -h "$staging/runtime/"*.wasm.{gz,br} "$archive"
