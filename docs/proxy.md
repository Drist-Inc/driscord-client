# Proxy Settings & Proxy Call Tests

## User configuration

Open **Settings -> General -> Connection** or use **Proxy settings** on the sign-in screen. Choose **Add** to paste a link or enter a SOCKS5 or HTTP CONNECT endpoint. Give the profile a name if you use several servers. The signal icon checks a saved profile. Driscord uses at most one `sing-box` process. A link check starts it temporarily if needed and reuses it for the active link. While a link is active, apply a different link before testing it. This keeps checks from interrupting the active route or measuring the wrong server. Choose a row and press **Apply** to switch profiles.

- **Calls only** covers LiveKit signaling and WebRTC media. An active call keeps its route during a profile change, including when LiveKit moves it to another server. If the call still uses the previous `sing-box` process, the new link waits until it exits. Rejoin the call to switch immediately.
- **All of Driscord** also routes Qt network requests, including sign-in, chat, the gateway, and files. Changing the application route closes old call transports before requesting a fresh connection, even if the new proxy is unreachable. The proxy does not change OS routing or other applications. Local loopback destinations are excluded by Qt.
- **Default** restores system settings for Qt requests and signaling, with ordinary WebRTC media routing. **System proxy** explicitly requires a compatible HTTP or SOCKS5 system proxy. An unavailable explicit proxy does not trigger a retry over a direct connection.
- SOCKS5 supports TCP and UDP ASSOCIATE. HTTP CONNECT carries TCP only. For desktop links, use VLESS + REALITY over TCP/raw (with optional Vision) or single-stream gRPC, or Hysteria 2 with a single port (`hysteria2://` or `hy2://`). Unsupported parameters and disabled certificate verification are rejected.
- The check connects through the proxy to the selected Driscord server address and uses the original hostname for TLS and HTTP. It waits for a successful TLS handshake or an HTTP status line for plain HTTP. Hover over the time to see the total including proxy discovery or `sing-box` startup. The check does not test UDP. Set the timeout from 1 to 60 seconds. Time is green through 100 ms, yellow through 250 ms, then red.
- Proxy links and credentials are stored **in plaintext** in `proxies/<origin-id>.json` under the profile's Qt application configuration directory. If the stored profile is missing or out of sync with the active selection, Driscord blocks that route until you enter the details again or choose another profile. Protect this local file when sharing configuration files. Deleting a profile removes its connection data.

## Managing `sing-box` versions

When adding or editing a VLESS or Hysteria 2 link, open the **sing-box** version list to install a previous release with the download icon. Changing the version follows the same rules as switching links. With no active link, selecting a version does not start `sing-box`. The bundled copy stays available offline. Installed copies remain under the local application data directory in `proxy-engines/<version>/` until removed with the trash icon. The selected and bundled versions cannot be removed. The catalog pins official archives and executable hashes for each platform. New versions require a catalog update. If the selected download is missing or damaged, choose the bundled version manually or restore the same release. Restoring requires confirmation because the download from GitHub uses the system connection outside the unavailable tunnel. Driscord keeps the selected route blocked until the engine is available again.

Desktop builds stage [sing-box 1.14.11](https://github.com/SagerNet/sing-box/releases/tag/v1.14.11) and its license in `proxy/` beside the executable. CMake verifies the platform archive hash. Use `-DDRISCORD_PROXY_ENGINE_OFFLINE=ON` with the archive cached in `.cache/sing-box/` or the corresponding dependency cache. Driscord sends the configuration over stdin and uses a private, authenticated SOCKS listener on loopback. No VPN device or system service is required.

## Proxy call tests

The native Linux client test preset runs `test_proxy_integration` with temporary Hysteria 2 and VLESS + REALITY servers. It requires the OpenSSL CLI and a non-loopback local IPv4 interface. No external proxy or account is required. The core suite exercises the packet transports and a LiveKit call through HTTP CONNECT.

On native Linux, point `DRISCORD_LIVEKIT_SERVER` at a [LiveKit Server 1.13.8](https://github.com/livekit/livekit/releases/tag/v1.13.8) executable. After configuring the `client-tests` preset, run:

```sh
cmake --build --preset client-tests --target proxy_call_e2e -j 3
DRISCORD_LIVEKIT_SERVER=/path/to/livekit-server bash scripts/test_proxy_calls.sh
```

For Windows x64, configure `client-windows` with `-DBUILD_TESTS=ON` and build the `proxy_call_e2e`, `test_proxy_link`, and `test_qt_signaling_socket` targets. Run the resulting binaries on Windows with their Qt runtime DLLs, the staged `proxy/sing-box.exe`, OpenSSL on PATH, Python 3.11+, and the Windows LiveKit 1.13.8 binary. From the directory containing the executables, use PowerShell with `$tests` set to the absolute path of `client/tests/app`:

```powershell
$env:DRISCORD_LIVEKIT_SERVER = (Resolve-Path .\livekit-server.exe).Path
$env:DRISCORD_SING_BOX = (Resolve-Path .\proxy\sing-box.exe).Path
python "$tests\proxy_integration.py" $env:DRISCORD_SING_BOX .\test_qt_signaling_socket.exe
foreach ($protocol in 'vless', 'hysteria2', 'socks5', 'http_connect') {
    python "$tests\proxy_call_e2e.py" $env:DRISCORD_SING_BOX .\proxy_call_e2e.exe $protocol
    if ($LASTEXITCODE -ne 0) { throw "Proxy call failed for $protocol" }
}
```

The Windows test executables pass the temporary Hysteria 2 certificate to `sing-box` explicitly. This keeps verification enabled without installing a root certificate on the host. The normal client uses its standard trust store.

Each case starts a local LiveKit server and a disposable `sing-box` proxy. Two headless clients exchange synthetic audio and decode camera and screen tracks. SOCKS5 uses UDP ASSOCIATE and HTTP CONNECT uses ICE over TCP. Both require proxy credentials and run without a client-side helper. VLESS + REALITY and Hysteria 2 share one client-side `sing-box` process per test and use ICE over UDP.

The test stops the proxy during the call, checks that media stops while the sources keep running, and tries to reconnect. WebSocket and ICE monitors reject direct connections throughout the test. For HTTP CONNECT, the test redirects the advertised ICE/TCP port to a monitor because LiveKit listens on every interface. The link tests also kill the client-side helper and verify that a new call fails.

Without `DRISCORD_LIVEKIT_SERVER`, CTest skips the cases locally. The CI script sets `DRISCORD_REQUIRE_PROXY_E2E=1` and requires all four cases to pass.
