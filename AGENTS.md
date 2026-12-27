# Repository guidance

Driscord client is a cross-platform `C++23`, `Qt 6 / QML`, Google WebRTC, and LiveKit voice/screen/camera/chat client with a standalone Emscripten WebAssembly browser client.

## General rules

- Make only the changes needed for the task. Reuse existing code whenever possible. Follow the project's coding style. Test important business scenarios and edge cases. Avoid unnecessary copies and memory allocations.
- Never use the middle dot (U+00B7) or the em dash (U+2014) in any text, including replies, UI strings, translations, documentation, and examples. Rephrase the sentence or use a comma, parentheses, or a line break.
- After editing C++ sources or headers, run `./scripts/clang-format.sh -i <files>` (clang-format 22.1.8). Before handing off changes, run `./scripts/format.sh --check` and `git diff --check`.
- Keep documentation concise and up to date when architecture, wire contracts, or runtime invariants change.
- **README vs docs**: keep `README.md` focused on users and newcomers (product overview, features, supported platforms, capabilities/FPS, quick start, and links to `docs/`). Put deep technical specifications, configuration internals, toolchain tables, and test runbooks in `docs/`, not in `README.md`.

## Build & test

`CMakePresets.json` is authoritative. Core (Qt-free) and Qt suites are separate:

```sh
# Qt-free core unit & integration tests
cmake --preset core-tests
cmake --build --preset core-tests
DRISCORD_LIVEKIT_SERVER=/path/to/livekit-server ctest --preset core-tests

# Desktop Qt/QML client and tests (requires Qt 6.11+ in CMAKE_PREFIX_PATH)
cmake --preset client-tests
cmake --build --preset client-tests
ctest --preset client-tests
```

- `DRISCORD_LIVEKIT_SERVER` identifies LiveKit Server 1.13.8 for local media integration tests.
- `client-tests` sets offscreen QPA and builds `driscord_client_qmllint`. Any `qmllint` warning fails `client-tests`; `client_smoke` fails on any warning naming `qrc:/qt/qml/driscord/`.
- Python 3.9+ with PyYAML is used at configure/build time by `scripts/gen_api.py` to generate C++ wire types from `docs/api/` and `docs/definitions/`. Never edit or commit generated files.
- Initialize submodules (`git submodule update --init --recursive`) for `third_party/blake2`.

## Performance, lifecycle & test discipline

- **Lazy startup & thread affinity**: do not construct heavy system or device objects (`QMediaDevices`, audio/video backends, full directory scans) in startup constructors or before first use. Defer initialization on the owning thread with `QCoreApplication::closingDown()` and lifetime guards.
- **Caches, pools & indexes**: every cache, buffer pool, or lookup index must define explicit invalidation (locale, 64-bit ID / `QMetaType`, external disk changes), bounded memory, and teardown cleanup (`clear()` on `Release()`, deactivate, or session end), with a regression test in the same change.
- **Hot-path allocations**: avoid per-hit/per-frame oversized buffers (e.g. `file.read(limit + 1)`), unnecessary `QVariantMap` COW detaches on unchanged rows, and intermediate format copies when direct conversion (`GpuFrameBuffer`/NV12 -> BGRA) is available. Measure `allocs`, `bytes`, and `wall_us` with `client/tests/support/bench_harness.hpp` (`scripts/run_benchmarks.py`) when optimizing.
- **Grouped test binaries**: add small unit tests to existing grouped binaries (`test_core_utils`, `test_audio_policy`, `test_call_policies`, `test_media_support`, or multi-suite QtTest binaries via `client/tests/app/support/test_suites.h` with `--suite <name>` CTest entries) instead of creating a new `add_executable` per file.
- **Deterministic tests & independent review**: never use fixed `QTest::qWait`/`qSleep` to synchronize async state or separate filesystem `mtime` values; use bounded condition waits and explicit `QFile::setFileTime(...)` or mock clocks. Run a two-phase independent critic review on non-trivial performance, media, or lifecycle changes before merging.

## Architecture & security boundaries

- **Untrusted client**: authorization, quotas, and server policy limits are enforced by the backend and SFU. Client-side checks are UX only. Never log access or refresh tokens.
- **Qt-free core boundary**: `shared/`, `client/api/`, `client/core/` (`driscord_call_model`, `driscord_core`, `driscord_webrtc_backend`, `driscord_update`), and `core-tests` are strictly Qt-free (pure C++23). QML enum meta-objects live in `client/app/app/QmlEnums.{h,cpp}`.
- **Service authority**: stateful call, signaling, media, update, and REST/Gateway authority lives in `client/core/` and `client/api/`. The Qt layer (`client/app/`, `client/qml/`) owns view projection, selection, viewport/canvas interaction, platform I/O, and embedded-host security policy. Do not duplicate service state machines in Qt.
- **C++23 conventions**:
  - Return `std::expected` for fallible calls (avoid monadic `and_then`/`transform`/`or_else` for libstdc++ 12 compatibility).
  - Prefer one `enum class` for object state over boolean flag combinations. Name every enum value in `switch` without `default:`.
  - Keep implementations in `.cpp`; `.hpp` files contain declarations, templates, and constexpr helpers.
  - No state lock spans I/O, WebRTC, or callbacks. Workers post back to owners with request/generation guards.

## Desktop Qt/QML & Web UI

- **Desktop QML is the source of truth for Web UI** (`client/web/` and `client/web-preview/`): match layout, controls, colors, spacing, typography, icons, sounds, and animations exactly, and keep [docs/web-qml-screens.md](docs/web-qml-screens.md) current.
- **QML hygiene**:
  - Every QML file uses `import driscord` (no relative directory imports). Pass dependencies via typed `required property`; no context properties or object singletons.
  - Files with delegates or inline components use `pragma ComponentBehavior: Bound`.
  - Account-controlled text (`displayName`, `username`, server/channel names) must set `textFormat: Text.PlainText`, and dynamic tooltips must use `PlainToolTip` (or explicit `Text.PlainText` `contentItem`).
  - Colors and font sizes come from `Theme.qml`; keep `docs/ui-contract.json` in sync when changing theme tokens, breakpoints, or panel geometry.
  - Update `.ts` and compiled `.qm` catalogs per `client/translations/README.md` when changing translatable strings.
- **UI thread**: never block the UI thread on core work. Opening animations must show available content on the first visible frame without timer/callback reveal delays.
- **Spaces & Activities**: keep Spaces scene/editor/render logic in `client/api/spaces/`. Activities are generic hosts rendering server-provided metadata without app-ID branches.
- **Storage & transport**: `SecretStore` uses `Drist-Inc/native-keychain` on desktop (`DPAPI` on Windows, `0600 basic_text` on Android). Gateway/signaling preserve system proxies (`ServerRoute::webSocketProxy`) including `socks5h` remote DNS without direct fallback on proxy failure.

## Media, LiveKit & dependencies

- **Dependencies**:
  - Prebuilt WebRTC SDK (`third_party/webrtc.json`, `Drist-Inc/webrtc`) and Qt 6 kits (`third_party/qt.json`, `Drist-Inc/qt`) are verified by SHA-256.
  - C++ libraries pinned in `cmake/deps/` resolve from `Drist-Inc/*`: `dcapture`, `hwvideo`, `sysaudio`, `rnnoise`, `dseg`, `native-keychain`, `wasm-image-decoder`.
  - Google WebRTC uses the platform C++ ABI (`use_custom_libcxx=false`, no RTTI). Derive `WEBRTC_USE_PIPEWIRE` from SDK `args.gn`; never set it manually.
  - Protobuf 21.12 lite is linked by the client; full `protoc` 21.12 is a host build tool only.
  - Self-update verifies minisign (Ed25519 + BLAKE2b-512 via `third_party/blake2`) before parsing and rejects HTTP redirects.
- **Media pipeline**:
  - LiveKit `/rtc` uses binary protobuf (protocol 17, `auto_subscribe=0`) with two PeerConnections (publisher/subscriber).
  - Voice is Opus; system audio is stereo Opus via `Drist-Inc/sysaudio`. Screen share sends full-resolution AV1 (with optional H.264 simulcast backup) or H.264; camera is VP8 via Qt Multimedia (`QCamera`).
  - Screen capture uses `Drist-Inc/dcapture` (WGC/DXGI/GDI on Windows, Portal/PipeWire DMA-BUF and X11 XShm on Linux, ScreenCaptureKit on macOS).
  - Hardware decode uses FFmpeg loaded at runtime from the Qt kit (D3D11VA, VA-API/NVDEC, VideoToolbox) into `QHwVideoBuffer` (`Qt6::MultimediaPrivate`).
  - Bitrate caps (`kMaxScreenBitrateBps`, `kMaxDualCodecScreenBitrateBps`) and media constants live in `shared/config.hpp` and `client/core/media/media_config.hpp`.
  - Make-before-break LiveKit migration keeps signaling and primary playout alive until standby tracks are negotiated and fresh, then swaps tiles without pixel copies.
