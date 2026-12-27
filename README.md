# Driscord Client

Fast, native cross-platform voice, high-FPS screen-sharing, camera, and chat client built with C++23, Qt 6 / QML, Google WebRTC, and LiveKit, plus a standalone Emscripten WebAssembly browser client.

## Features

- **High-FPS Screen Sharing**: streams up to **4K at 120 fps** (automatically capped to your monitor's refresh rate, up to 30 Mbps single-codec or 32 Mbps dual-codec), with stereo system and application audio.
- **Hardware Zero-Copy Video Pipeline**: direct GPU capture and encoding via NVENC, VA-API (`PipeWire DMA-BUF -> VA-API PRIME`), Media Foundation, and VideoToolbox; supports AV1, H.264, and native 4:4:4 `HYBRIDTILE1` (lossless text rendering with H.264 simulcast backup).
- **Voice & Audio**: Opus (with DRED), SIMD-accelerated RNNoise noise suppression, echo cancellation, per-user volume controls, and server soundboards.
- **Camera & Local AI Effects**: on-device background blur and replacement (`dseg` INT8/SIMD + GPU Guided Filter) with zero cloud processing.
- **Chat, Spaces & Activities**: servers, channels, threads, direct messages, file attachments, GIF search, custom themes and profile frames/effects, collaborative 2D Spaces, and embedded Activities.
- **Built-in Proxy Profiles**: per-server SOCKS5, HTTP CONNECT, VLESS + REALITY, and Hysteria 2 routing (Calls-only or All-of-Driscord) without system VPN drivers.
- **Security & Low Footprint**: sandboxed WASM image decoding (`wasm-image-decoder`), crash-isolated GPU codec probe (`driscord_codec_probe`) with disk cache, native OS keychain storage, minisign-verified self-updates, ~150-200 MiB RAM footprint, and 0% idle CPU.

## Supported Platforms

| Platform | Screen Capture | Hardware Encode / Decode | System Audio | Camera & AI Effects | Proxy Profiles | Self-Update |
| --- | --- | --- | --- | --- | --- | --- |
| **Linux (x86_64)** | Wayland (Portal + PipeWire DMA-BUF) & X11 (XShm) | VA-API (AMD/Intel) & NVENC / NVDEC | PulseAudio / PipeWire | Yes | Yes | AppImage |
| **Windows (x86_64)** | WGC / DXGI / GDI (hybrid GPU) | NVENC / Media Foundation / D3D11VA | WASAPI loopback | Yes | Yes | Yes |
| **macOS (arm64)** | ScreenCaptureKit (Screen & Window) | VideoToolbox | CoreAudio | Yes | Yes | Yes |
| **Android (arm64)** | Receive only | Software | Playback | Camera | System | Manual APK |
| **Web (WASM)** | Browser capture | Browser WebRTC | Browser | Camera | Browser | Always latest |

## Quick Start

```sh
git submodule update --init --recursive
cmake --preset core-tests && cmake --build --preset core-tests && ctest --preset core-tests
cmake --preset client-tests && cmake --build --preset client-tests && ctest --preset client-tests
```

Full build prerequisites, presets, Qt/WebRTC SDK setup, and reproducible build instructions live in [docs/building.md](docs/building.md).

## Repository Layout

- `client/core/`: Qt-free C++23 call engine, LiveKit signaling, WebRTC media, hardware codecs, and signed self-update.
- `client/api/`: Qt-free REST/Gateway client, session management, caches, presence, messaging, and Spaces core.
- `client/app/` & `client/qml/`: Qt 6 / QML desktop and mobile UI bridge, themes, windows, and platform integrations.
- `client/web/`: Standalone Emscripten WASM browser client.
- `shared/`: Common C++23 config, utilities, and generated API wire layer.
- `docs/`: Architecture specs, media pipeline documentation, API schemas, and build/proxy guides.

## Documentation

- [Documentation Index](docs/README.md)
- [Building, Testing & Reproducible Builds](docs/building.md)
- [Proxy Settings & Proxy Call Tests](docs/proxy.md)
- [Client Architecture](docs/architecture.md)
- [Stream Encode & Decode Pipeline](docs/stream-encode-decode.md)
- [Voice Bitrate & Opus](docs/voice-bitrate-opus.md)
- [Web Client & QML Parity](docs/web-client.md)

## License

The Driscord Client source code is licensed under the MIT License (see [LICENSE](LICENSE)).

Bundled third-party assets are distributed under their respective licenses:

- **Noto Sans** fonts: SIL Open Font License 1.1 ([client/resources/fonts/OFL-NotoSans.txt](client/resources/fonts/OFL-NotoSans.txt))
- **Twemoji** graphics: CC BY 4.0 ([client/resources/emoji/LICENSE-TWEMOJI-GRAPHICS.txt](client/resources/emoji/LICENSE-TWEMOJI-GRAPHICS.txt))
- **Unicode** emoji data (`emoji.tsv`): Unicode License v3 ([client/resources/emoji/LICENSE-UNICODE.txt](client/resources/emoji/LICENSE-UNICODE.txt))
- **Lucide** icons (with Feather Icons derivatives): ISC License and MIT License ([client/resources/icons/LICENSE-LUCIDE.txt](client/resources/icons/LICENSE-LUCIDE.txt))
