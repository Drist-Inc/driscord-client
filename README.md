# Driscord Client

Cross-platform voice, screen-sharing, camera, and chat client built with C++23, Qt 6 / QML, Google WebRTC, and LiveKit, plus a standalone Emscripten WebAssembly browser client.

## Repository Layout

- `client/core/`: Qt-free C++23 call, signaling, media (WebRTC, Opus/RNNoise, screen/camera capture, hardware encode/decode), and signed self-update (`driscord_update`).
- `client/api/`: Qt-free REST/Gateway client, token session, directory/user cache, presence, and messaging.
- `client/app/`: Thin Qt/QML bridge, models, windows, settings, and platform integrations (Linux, Windows, macOS, Android).
- `client/qml/`: QML UI components, themes, and screens.
- `client/web/`: Standalone browser client (WASM + JS).
- `shared/`: Common C++23 configuration, utilities, and generated API wire layer (`driscord_shared`, `driscord_api_wire`, `driscord_api_gen`).
- `docs/api/` and `docs/definitions/`: API and client data schemas (`scripts/gen_api.py` generates C++ wire types at build time).
- `cmake/` and `third_party/`: Build presets, packaging verifiers, and pinned SDK manifests (`webrtc.json`, `qt.json`, `cef.json`).

## Prerequisites

- CMake 3.25+, Ninja, Clang (`clang` / `clang++`, `clang-cl` on Windows), `lld` (Linux), optional `ccache`
- Python 3.9+ with PyYAML (for `scripts/gen_api.py` wire code generation)
- Linux system dev packages: `pkg-config`, `gbm`, `libdrm`, OpenGL/EGL headers
- Qt 6.11+ kit (`CMAKE_PREFIX_PATH` pointing to an installed Qt 6 kit, or fetch the pinned kit via `cmake -DDRISCORD_QT_TARGET=linux -P cmake/deps/QtFetch.cmake`)

## Building & Testing

Initialize git submodules (required for `third_party/blake2`) before configuring:

```sh
git submodule update --init --recursive
```

`CMakePresets.json` is authoritative. Core (Qt-free) and desktop Qt suites are separate:

```sh
# Core unit & integration tests (Qt-free)
cmake --preset core-tests
cmake --build --preset core-tests
# Pass DRISCORD_LIVEKIT_SERVER=/path/to/livekit-server (1.13.8) to run LiveKit integration tests
ctest --preset core-tests

# Desktop Qt/QML client and tests (requires Qt 6 in CMAKE_PREFIX_PATH)
cmake --preset client-tests
cmake --build --preset client-tests
ctest --preset client-tests
```

Prebuilt WebRTC SDKs (`third_party/webrtc.json`) are resolved and SHA-256 verified automatically from `Drist-Inc/webrtc` releases. To use a custom local WebRTC build, set `DRISCORD_WEBRTC_SDK_ROOT` and `-DDRISCORD_WEBRTC_ALLOW_CUSTOM_SDK=ON`.

## Reproducible Builds

Deterministic build flags are enabled by default (`-DDRISCORD_REPRODUCIBLE_BUILD=ON`, see `cmake/ReproducibleBuild.cmake`). Compiler path prefix maps normalize source and build directories to `/src` and `/build`, ELF linkers emit deterministic SHA-1 build IDs, static archives zero member metadata, Windows builds enable `/Brepro` and `/PDBALTPATH:%_PDB%`, macOS builds pass `-Wl,-reproducible`, and packaging scripts honor `SOURCE_DATE_EPOCH` (defaulting to the `HEAD` commit timestamp when unset).

Official release builds use the following pinned toolchain versions:

| Component | Version | Scope |
| --- | --- | --- |
| Base OS | Debian 12 (Bookworm), Python 3.12.11 | All release builders |
| LLVM / Clang | 19 (`clang`, `clang++`, `clang-cl`) | Linux, Windows, macOS |
| Linker | lld 19 (`ld.lld`, `lld-link`, `ld64.lld`) | Linux, Windows, macOS |
| CMake | 3.31.6 | All targets |
| Ninja | Debian 12 `ninja-build` | All targets |
| Protobuf (`protoc`) | 3.21.12 (protobuf v21.12) | All targets |
| Qt | 6.11.3 (`Drist-Inc/qt` `v6.11.3-driscord.1`) | Linux, Windows, macOS, Android |
| WebRTC | M160 (`Drist-Inc/webrtc` `v160-driscord.10`) | Linux, Windows, macOS, Android |
| macOS SDK | MacOSX 15.5 SDK (`arm64-apple-macos13`) | macOS cross-build |
| Android NDK / SDK | NDK 27.2.12479018, API 36, Build-Tools 36.0.0, OpenJDK 21.0.2 | Android |
| Emscripten | 4.0.7 | Web client (WASM) |
| Node.js | Debian 12 `nodejs` (`esbuild` 0.25.12, `typescript` 5.9.3) | Web client |
| Go | 1.26.9 | Auxiliary build/test tooling |

To verify bit-for-bit identical output across two different build directories of different path lengths using the same commit, preset, and toolchain:

```sh
export SOURCE_DATE_EPOCH="$(git log -1 --format=%ct)"
cmake --preset core-tests -B /tmp/repro-a
cmake --build /tmp/repro-a --target driscord_core test_minisign test_gif_search

cmake --preset core-tests -B /tmp/repro-directory-b
cmake --build /tmp/repro-directory-b --target driscord_core test_minisign test_gif_search

sha256sum /tmp/repro-a/client/core/libdriscord_core.a /tmp/repro-directory-b/client/core/libdriscord_core.a
sha256sum /tmp/repro-a/client/tests/core/test_minisign /tmp/repro-directory-b/client/tests/core/test_minisign
```

## Formatting

Format modified C++ files with `./scripts/clang-format.sh -i <file1> <file2> ...` and verify the full tree with `./scripts/format.sh --check`.

## License

The Driscord Client source code is licensed under the MIT License (see [LICENSE](LICENSE)).

Bundled third-party assets are distributed under their respective licenses:

- **Noto Sans** fonts: SIL Open Font License 1.1 ([client/resources/fonts/OFL-NotoSans.txt](client/resources/fonts/OFL-NotoSans.txt))
- **Twemoji** graphics: CC BY 4.0 ([client/resources/emoji/LICENSE-TWEMOJI-GRAPHICS.txt](client/resources/emoji/LICENSE-TWEMOJI-GRAPHICS.txt))
- **Unicode** emoji data (`emoji.tsv`): Unicode License v3 ([client/resources/emoji/LICENSE-UNICODE.txt](client/resources/emoji/LICENSE-UNICODE.txt))
- **Lucide** icons (with Feather Icons derivatives): ISC License and MIT License ([client/resources/icons/LICENSE-LUCIDE.txt](client/resources/icons/LICENSE-LUCIDE.txt))
