#!/usr/bin/env python3
"""Run two Driscord peers through a real proxy and stop it during an active call."""

import argparse
import asyncio
import json
import os
import secrets
import signal
import socket
import subprocess
import tempfile
from contextlib import AsyncExitStack, suppress
from pathlib import Path

from proxy_integration import EGRESS, LOOPBACK, free_port, interface_ip, listener, proxy_server

# LiveKit binds UDP on .1 but advertises .3. Only the proxy exits through .2.
ICE = "127.0.0.3"


class Monitor:
    def __init__(self, http, udp):
        self.http = http
        self.udp = udp
        self.direct = []
        self.signals = 0
        self.datagrams = 0
        self.peers = {}

    def allowed(self, network, peer):
        if peer[0] == EGRESS:
            return True
        self.direct.append((network, peer))
        return False

    async def signal(self, reader, writer):
        async def copy(source, destination):
            try:
                while data := await source.read(65536):
                    destination.write(data)
                    await destination.drain()
            except ConnectionError:
                pass
            finally:
                destination.close()

        if not self.allowed("WebSocket", writer.get_extra_info("peername")):
            writer.close()
            return
        self.signals += 1
        upstream, server = await asyncio.open_connection(LOOPBACK, self.http)
        await asyncio.gather(copy(reader, server), copy(upstream, writer))

    def media(self, front):
        try:
            packet, peer = front.recvfrom(65536)
        except ConnectionResetError:
            # Winsock reports ICMP port unreachable after the proxy has exited.
            return
        if not self.allowed("ICE/UDP", peer):
            return
        self.datagrams += 1
        # A separate source port per client socket preserves LiveKit's UDP multiplexing.
        if peer not in self.peers:
            upstream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            upstream.connect((LOOPBACK, self.udp))
            upstream.setblocking(False)
            self.peers[peer] = upstream
            asyncio.get_running_loop().add_reader(
                upstream, lambda: front.sendto(upstream.recv(65536), peer))
        self.peers[peer].send(packet)

    def close(self):
        for sock in self.peers.values():
            asyncio.get_running_loop().remove_reader(sock)
            sock.close()


async def exercise(args, temp, livekit):
    secret = secrets.token_hex(32)
    http = free_port(socket.SOCK_STREAM)
    udp = free_port(socket.SOCK_DGRAM)
    config = {
        "port": http, "bind_addresses": [LOOPBACK], "keys": {"local": secret},
        "rtc": {"tcp_port": 0, "udp_port": udp, "use_external_ip": False, "node_ip": ICE,
                "ips": {"includes": [LOOPBACK + "/32"]}, "enable_loopback_candidate": True},
        "logging": {"level": "error"},
    }
    ip = interface_ip()
    monitor = Monitor(http, udp)
    server = await asyncio.start_server(monitor.signal, ip, 0)
    port = server.sockets[0].getsockname()[1]
    targets = [("tcp", ip, port), ("udp", ICE, udp)]
    config_path = temp / "livekit.yaml"
    config_path.write_text(json.dumps(config))
    async with server, AsyncExitStack() as stack:
        # Windows cannot dial an adapter IP from a loopback source. Only the test
        # proxy rewrites this destination. The advertised IP still catches bypasses.
        if os.name == "nt":
            await stack.enter_async_context(await asyncio.start_server(monitor.signal, LOOPBACK, port))
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as front, \
                listener([livekit, "--config", config_path], socket.SOCK_STREAM, http) as sfu, \
                proxy_server(args.sing_box, args.protocol, targets, temp) as (link, proxy):
            front.bind((ICE, udp))
            front.setblocking(False)
            loop = asyncio.get_running_loop()
            env = dict(os.environ, XDG_CONFIG_HOME=str(temp), XDG_DATA_HOME=str(temp),
                       SSL_CERT_FILE=str(temp / "cert.pem"), DRISCORD_TEST_ORIGIN=f"ws://{ip}:{port}",
                       DRISCORD_TEST_SECRET=secret, DRISCORD_TEST_LINK=link)
            # A Windows GUI-subsystem QtTest binary has no console for its default logger.
            result = temp / "qt-test.log"
            command = [args.client.resolve(), "-o", "qt-test.log,txt"]
            client = subprocess.Popen(command, cwd=temp, env=env,
                                      start_new_session=os.name != "nt")

            async def interrupt_call():
                loop.add_reader(front, monitor.media, front)
                while not (temp / "media-ready").exists():
                    if client.poll() is not None or proxy.poll() is not None:
                        raise RuntimeError("Client or proxy exited before media was decoded")
                    await asyncio.sleep(.01)
                if monitor.signals < 2 or not monitor.datagrams:
                    raise AssertionError("Missing proxied signaling or media")
                proxy.kill()
                proxy.wait(timeout=2)
                (temp / "proxy-down").touch()
                while client.poll() is None:
                    await asyncio.sleep(.01)
                if client.returncode or sfu.poll() is not None:
                    raise RuntimeError("Call test failed or LiveKit unexpectedly exited")

            try:
                await asyncio.wait_for(interrupt_call(), timeout=22)
            finally:
                if client.returncode != 0:
                    # Terminate this test's local sing-box too if Qt crashed or timed out.
                    if os.name == "nt":
                        if client.poll() is None:
                            subprocess.run(["taskkill", "/F", "/T", "/PID", str(client.pid)], timeout=3)
                            client.kill()
                    else:
                        with suppress(ProcessLookupError):
                            os.killpg(client.pid, signal.SIGKILL)
                    client.wait(timeout=2)
                # No graceful drain is needed for an ephemeral SFU after both clients have exited.
                sfu.kill()
                loop.remove_reader(front)
                monitor.close()
                print(f"{args.protocol}: proxied WebSockets={monitor.signals}, UDP packets={monitor.datagrams}, "
                      f"direct attempts={len(monitor.direct)}", flush=True)
                if result.exists():
                    print(result.read_text(encoding="utf-8", errors="replace"))
                if monitor.direct:
                    raise AssertionError(f"Direct LiveKit traffic: {monitor.direct[:3]}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sing_box", type=Path)
    parser.add_argument("client", type=Path)
    parser.add_argument("protocol", choices=["vless", "hysteria2"])
    args = parser.parse_args()
    binary = os.getenv("DRISCORD_LIVEKIT_SERVER")
    if not binary:
        print("Set DRISCORD_LIVEKIT_SERVER to livekit-server v1.13.8")
        return 1 if os.getenv("DRISCORD_REQUIRE_PROXY_E2E") else 77
    version = subprocess.check_output([binary, "--version"], text=True, timeout=3)
    if "1.13.8" not in version.split():
        raise RuntimeError("Expected LiveKit Server 1.13.8")
    with tempfile.TemporaryDirectory() as work:
        # add_reader for UDP monitoring needs a selector on Windows.
        if os.name == "nt":
            with asyncio.Runner(loop_factory=asyncio.SelectorEventLoop) as runner:
                runner.run(exercise(args, Path(work), binary))
        else:
            asyncio.run(exercise(args, Path(work), binary))


if __name__ == "__main__":
    raise SystemExit(main())
