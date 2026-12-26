# Standalone browser client

The standalone browser client is the only web client. It is built with the
`web` preset and served from `.builds/web/runtime` by the Go proxy. The proxy
uses `driscord_web.html` at `/`, checks the complete standalone runtime, and
never selects a Qt/WebAssembly shell.

## Build

The web release job attaches
`driscord-client-<version>-web-wasm.tar.gz` to the release. The asset
name and `runtime/` plus `web-preview` archive layout remain stable for the
signed release channel and VPS rollout. The runtime contains the standalone
HTML/JavaScript/WebAssembly client, LiveKit, RNNoise and camera-effect assets,
their licenses, and verified gzip and Brotli variants for loadable assets.

For Linux builds, use Emscripten 4.0.7, Node.js 24, TypeScript 5.9.3, CMake
3.25+, Ninja, ccache, Go 1.26 and Python 3.12 with PyYAML. No Qt kit or host Qt
tools are needed. From the checkout root:

```sh
eval "$(python3 scripts/ensure_web_toolchain.py)"
npm install --prefix .cache/web-typescript --no-save --no-package-lock --ignore-scripts --no-audit --no-fund typescript@5.9.3
python3 client/web-preview/fetch_livekit.py
export CCACHE_BASEDIR="$PWD" CCACHE_NOHASHDIR=1
cmake --preset web \
  -DWEB_TSC="$PWD/.cache/web-typescript/node_modules/typescript/bin/tsc" \
  -DDRISCORD_BROTLI_EXECUTABLE="$DRISCORD_BROTLI" \
  -DCMAKE_C_COMPILER_LAUNCHER=ccache \
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
cmake --build --preset web -j4
bash scripts/package_web_client.sh .builds/web/runtime .builds/web/driscord-client-1.2.3-web-wasm.tar.gz
```

`stage.mjs` emits and verifies gzip and Brotli variants for HTML, CSS,
JavaScript, WebAssembly and camera-model files. The package script enforces an
asset allowlist and rechecks every compressed representation before packaging.
It builds the Linux proxy with `CGO_ENABLED=0`.

## Run locally

Use the isolated local API and LiveKit setup. On Windows, build the local proxy
and launch Edge with the standalone runtime:

```powershell
go build -o .builds/edge-localproxy.exe client/web-preview/localproxy/main.go
python -B client/web-preview/fetch_livekit.py
client\web-preview\run-edge.cmd
```

The launcher uses `.builds/web/runtime`, copies the pinned LiveKit SDK into the
runtime, and opens a dedicated Edge profile at `http://127.0.0.1:14688/`.
`run-edge.cmd --serve-only` starts the prepared loopback API and prints the URL
without opening Edge. It provisions the existing local test account and private
server for that API. The proxy's API URL defaults to `http://127.0.0.1:14681`;
its runtime and listening port can be overridden with the launcher's arguments.

The local proxy accepts only loopback binds and numeric loopback API origins,
validates the matching local `Origin`, and forwards REST and WebSocket traffic
to the local API. Static responses retain their MIME types, compression
negotiation, `Vary: Accept-Encoding` and cross-origin isolation headers
required by the camera runtime.

The LiveKit fetcher verifies its pinned SDK archive and caches the patched
bundle in `.cache/browser-livekit`. Camera background segmentation and
compositing are compiled from C++23 into standalone `driscord_camera_effects.wasm`
(`-msimd128`) alongside the SHA-256 verified `portrait_pp_humansegv2_lite.dseg`
model (zero ONNX Runtime download). RNNoise is built as a standalone WebAssembly
AudioWorklet module.

See the [web client guide](../web/README.md) for user features and local
development details.
