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

## Proxy settings

Open **Settings → General → Connection** or use **Proxy settings** on the sign-in screen. Choose **Add** to paste a link or enter a SOCKS5 or HTTP CONNECT endpoint. Give the profile a name if you use several servers. The signal icon checks a saved profile. Driscord uses at most one sing-box process. A link check starts it temporarily if needed and reuses it for the active link. While a link is active, apply a different link before testing it. This keeps checks from interrupting the active route or measuring the wrong server. Choose a row and press **Apply** to switch profiles.

- **Calls only** covers LiveKit signaling and WebRTC media. An active call keeps its route during a profile change, including when LiveKit moves it to another server. If the call still uses the previous sing-box process, the new link waits until it exits. Rejoin the call to switch immediately.
- **All of Driscord** also routes Qt network requests, including sign-in, chat, the gateway and files. Changing the application route closes old call transports before requesting a fresh connection, even if the new proxy is unreachable. The proxy does not change OS routing or other applications. Local loopback destinations are excluded by Qt.
- **Default** restores system settings for Qt requests and signaling, with ordinary WebRTC media routing. **System proxy** explicitly requires a compatible HTTP or SOCKS5 system proxy. An unavailable explicit proxy does not trigger a retry over a direct connection.
- SOCKS5 supports TCP and UDP ASSOCIATE. HTTP CONNECT carries TCP only. For desktop links, use VLESS + REALITY over TCP/raw (with optional Vision) or single-stream gRPC, or Hysteria 2 with a single port (`hysteria2://` or `hy2://`). Unsupported parameters and disabled certificate verification are rejected.
- The check connects through the proxy to the selected Driscord server address and uses the original hostname for TLS and HTTP. It waits for a successful TLS handshake or an HTTP status line for plain HTTP. Hover over the time to see the total including proxy discovery or sing-box startup. The check does not test UDP. Set the timeout from 1 to 60 seconds. Time is green through 100 ms, yellow through 250 ms, then red.
- Proxy links and credentials are stored **in plaintext** in `proxies/<origin-id>.json` under the profile's Qt application configuration directory. If the stored profile is missing or out of sync with the active selection, Driscord blocks that route until you enter the details again or choose another profile. Protect this local file when sharing configuration files. Deleting a profile removes its connection data.

When adding or editing a VLESS or Hysteria 2 link, open the **sing-box** version list to install a previous release with the download icon. Changing the version follows the same rules as switching links. With no active link, selecting a version does not start sing-box. The bundled copy stays available offline. Installed copies remain under the local application data directory in `proxy-engines/<version>/` until removed with the trash icon. The selected and bundled versions cannot be removed. The catalog pins official archives and executable hashes for each platform. New versions require a catalog update. If the selected download is missing or damaged, choose the bundled version manually or restore the same release. Restoring requires confirmation because the download from GitHub uses the system connection outside the unavailable tunnel. Driscord keeps the selected route blocked until the engine is available again.

Desktop builds stage [sing-box 1.14.11](https://github.com/SagerNet/sing-box/releases/tag/v1.14.11) and its license in `proxy/` beside the executable. CMake verifies the platform archive hash. Use `-DDRISCORD_PROXY_ENGINE_OFFLINE=ON` with the archive cached in `.cache/sing-box/` or the corresponding dependency cache. Driscord sends the configuration over stdin and uses a private, authenticated SOCKS listener on loopback. No VPN device or system service is required.

The native Linux client test preset runs `test_proxy_integration` with temporary Hysteria 2 and VLESS + REALITY servers. It requires the OpenSSL CLI and a non-loopback local IPv4 interface. No external proxy or account is required. The core suite exercises the packet transports and a LiveKit call through HTTP CONNECT.

### Proxy call tests

On native Linux, point `DRISCORD_LIVEKIT_SERVER` at a [LiveKit Server 1.13.8](https://github.com/livekit/livekit/releases/tag/v1.13.8) executable. After configuring the `client-tests` preset, run

```sh
cmake --build --preset client-tests --target proxy_call_e2e -j 3
DRISCORD_LIVEKIT_SERVER=/path/to/livekit-server bash scripts/test_proxy_calls.sh
```

For Windows x64, configure `client-windows` with `-DBUILD_TESTS=ON` and build the `proxy_call_e2e`, `test_proxy_link` and `test_qt_signaling_socket` targets. Run the resulting binaries on Windows with their Qt runtime DLLs, the staged `proxy/sing-box.exe`, OpenSSL on PATH, Python 3.11+ and the Windows LiveKit 1.13.8 binary. From the directory containing the executables, use PowerShell with `$tests` set to the absolute path of `client/tests/app`.

```powershell
$env:DRISCORD_LIVEKIT_SERVER = (Resolve-Path .\livekit-server.exe).Path
$env:DRISCORD_SING_BOX = (Resolve-Path .\proxy\sing-box.exe).Path
python "$tests\proxy_integration.py" $env:DRISCORD_SING_BOX .\test_qt_signaling_socket.exe
foreach ($protocol in 'vless', 'hysteria2', 'socks5', 'http_connect') {
    python "$tests\proxy_call_e2e.py" $env:DRISCORD_SING_BOX .\proxy_call_e2e.exe $protocol
    if ($LASTEXITCODE -ne 0) { throw "Proxy call failed for $protocol" }
}
```

The Windows test executables pass the temporary Hysteria 2 certificate to sing-box explicitly. This keeps verification enabled without installing a root certificate on the host. The normal client uses its standard trust store.

Each case starts a local LiveKit server and a disposable sing-box proxy. Two headless clients exchange synthetic audio and decode camera and screen tracks. SOCKS5 uses UDP ASSOCIATE and HTTP CONNECT uses ICE over TCP. Both require proxy credentials and run without a client-side helper. VLESS + REALITY and Hysteria 2 share one client-side sing-box process per test and use ICE over UDP.

The test stops the proxy during the call, checks that media stops while the sources keep running and tries to reconnect. WebSocket and ICE monitors reject direct connections throughout the test. For HTTP CONNECT, the test redirects the advertised ICE/TCP port to a monitor because LiveKit listens on every interface. The link tests also kill the client-side helper and verify that a new call fails.

Without `DRISCORD_LIVEKIT_SERVER`, CTest skips the cases locally. The CI script sets `DRISCORD_REQUIRE_PROXY_E2E=1` and requires all four cases to pass.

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
