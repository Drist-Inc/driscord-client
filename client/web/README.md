# Driscord browser client

See the [web feature matrix](../../docs/web-client.md) for user-facing capabilities and browser limitations.

All web screens must match desktop QML exactly. Follow the [web UI rules](../CLAUDE.md#web-ui) for implementation and visual verification.

The TypeScript DOM interface follows the [desktop QML screens](../../docs/web-qml-screens.md). The single-threaded Emscripten module runs the shared client core. The build reads theme values and icons from the desktop sources without a Qt runtime. The login form is localized before WASM starts and stays hidden until the client needs credentials. LiveKit and the media adapter load on the first call. Noise suppression and camera processing load on demand. The picker, reactions and inline emoji use the native catalog in `client/resources/emoji/emoji.tsv`. The client loads `emoji.js` on demand. The build groups Twemoji artwork into 32 SVG sheets. Only visible symbols trigger sheet requests. The first page, category tabs and quick reactions share a sheet. The release includes the Twemoji graphics license.

In a voice channel, **Камера** and **Показать экран** start independent broadcasts. The browser prompts for a tab, window or display on supported devices. Remote cameras appear automatically. The participant controls include camera visibility, screen viewing, separate voice and screen mute and volume, stream statistics, and browser-supported PiP. On browsers with Document Picture-in-Picture, a remote broadcast opens with the desktop controls for returning to the call, changing stream volume and stopping playback. Browsers with video PiP only use their own controls. The chat icon toggles the voice channel conversation. The corner control opens a video in fullscreen. Audio device selection and processing are in call settings.

The interface contains account and profile forms, channel and private conversations, saved messages, attachments, GIF selection, soundboard controls, invitations, server administration and call settings. `rooms.ts` provides the activity picker and host shell. The voice status area above the profile opens the picker. Space channels load the room view and editor on demand. See the [feature matrix](../../docs/web-client.md) for current scope and browser limits.

## Build

Use an activated Emscripten 4.0.7 toolchain, Node.js 24, CMake 3.25+, Ninja, ccache and Python with PyYAML. Run from the checkout root. The environment variable `EMSCRIPTEN_ROOT` must point to the directory containing `emcc` and the CMake toolchain. The following example uses the standard emsdk layout.

```sh
export EMSCRIPTEN_ROOT="$EMSDK/upstream/emscripten"
export CCACHE_BASEDIR="$PWD" CCACHE_NOHASHDIR=1
npm install --prefix .cache/web-typescript --no-save --no-package-lock --ignore-scripts --no-audit --no-fund typescript@5.9.3 esbuild@0.25.12
python3 client/web-preview/fetch_livekit.py
cmake --preset web \
  -DWEB_TSC="$PWD/.cache/web-typescript/node_modules/typescript/bin/tsc" \
  -DWEB_ESBUILD="$PWD/.cache/web-typescript/node_modules/esbuild/lib/main.js" \
  -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
cmake --build --preset web -j4
```

To use existing installations set `-DWEB_TSC=/path/to/typescript/bin/tsc` and `-DWEB_ESBUILD=/path/to/esbuild/lib/main.js` during configuration. The build runs strict TypeScript checks and writes the application with gzip and Brotli variants to `.builds/web/runtime`. If you set `DRISCORD_BUILD_TAG`, prefix the build directory name with that value.

The first page shows `#session-restore` until the session check finishes.
The build minifies the application modules while preserving imports and
`import.meta.url`. Edit the media entry in `../web-preview/livekit-media.js`
and its individual modules under `../web-preview/media/`. The staging step
bundles these into a single script that loads on the first call. The LiveKit
SDK, noise suppression model and camera effects assets remain separate.

## Run locally

Use an isolated Driscord API and LiveKit installation. The example uses an API on port 14681. Adjust the port to match the local API. Use Go 1.26 to build the same-origin proxy.

```sh
go build -o .builds/web/web-preview client/web-preview/localproxy/main.go
.builds/web/web-preview -runtime .builds/web/runtime -api http://127.0.0.1:14681 -listen 127.0.0.1:14878
```

Open [the local client](http://127.0.0.1:14878/). On Windows, build the proxy as `web-preview.exe` and use the launcher for a separate Edge profile.

```cmd
python -B client/web-preview/serve_edge.py .builds/web/runtime --proxy .builds/web/web-preview.exe --api-port 14681 --port 14878
```

## Checks

Automated checks verify the staged web runtime, TypeScript modules and local
proxy. CI packages and tests the standalone archive before release.

```sh
node --test client/web/client.test.mjs client/web/settings.test.mjs client/web-preview/livekit-media.test.mjs client/web-preview/pip.test.mjs client/web-preview/browser-session.test.mjs
go test client/web-preview/localproxy/main.go client/web-preview/localproxy/main_test.go
```

The module tests use a fake transport and media adapter. Set `DRISCORD_WEB_RUNTIME` to point them at another build directory. Live-browser results are tracked separately from these automated checks.

## Code boundaries

- `bridge.cpp` exposes commands and forwards view updates to `app.ts`. `account.ts` owns account forms. `conversation.ts`, `mentions.ts` and `playback.ts` handle chat, composition and media controls. `extras.ts` connects these views to the session. `mobile.ts` provides narrow-screen navigation. `admin.ts` contains server administration forms. Views insert user strings as text.
- `session.cpp` implements HTTP and storage for the existing generated API and TokenSession. Browser persistence and multi-tab refresh use `browser-session.js`.
- `chat.cpp` projects Directory, UserCache and Messages. GatewayClient owns subscriptions and reconnection through the WebSocket port in `socket.cpp`.
- `voice.cpp` uses the call reconnect policy and obtains room grants from the generated API. `voice.ts` controls browser media elements through `livekit-media.js`. The `calls/` modules implement CallStage geometry, MediaTile visuals and the detached window. Staging bundles them into the lazy `voice.js` module. `settings.ts` builds account, appearance, audio, video, notification and keyboard preference screens.
- `rooms.cpp` connects activity and Space services. `rooms.ts` handles the picker, activity chips and iframe lifecycle. `space_render.cpp` adapts browser images and the shared Spaces renderer to WebAssembly. `space.ts` applies the scene to the DOM and handles input and the editor.
