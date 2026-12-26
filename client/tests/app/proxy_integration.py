#!/usr/bin/env python3
"""Exercise the Qt proxy paths against local Hysteria 2 and VLESS REALITY servers on Linux and Windows."""

import argparse
import errno
import json
import os
import secrets
import socket
import subprocess
import tempfile
import threading
import time
import uuid
from contextlib import contextmanager
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

LOOPBACK = "127.0.0.1"
EGRESS = "127.0.0.2"
SNI = "proxy.test"
TESTS = ("proxyLinkReachesOrigin", "proxyLinkRoutesApplication")


def interface_ip():
    # Qt bypasses the proxy for loopback destinations. Select a local adapter address.
    if os.name == "nt":
        for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
            if not ip.startswith("127."):
                return ip
        raise RuntimeError("The Qt proxy test requires a non-loopback local IPv4 address")
    import fcntl
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        for _, name in socket.if_nameindex():
            if name == "lo":
                continue
            try:
                info = fcntl.ioctl(sock, 0x8915, name.encode().ljust(40, b"\0"))  # Linux SIOCGIFADDR
            except OSError:
                continue
            return socket.inet_ntoa(info[20:24])
    raise RuntimeError("The Qt proxy test requires a non-loopback local IPv4 address")


class Origin(ThreadingHTTPServer):
    def verify_request(self, request, addr):
        # Only the proxy server binds this source IP. Direct requests cannot satisfy the test.
        if addr[0] == self.server_address[0]:
            self.bypassed.set()
        return addr[0] == EGRESS


class Handler(BaseHTTPRequestHandler):
    def do_HEAD(self):
        self.server.arrived.set()
        self.send_response(204)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *args):
        pass


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as sock:
        sock.bind((LOOPBACK, 0))
        return sock.getsockname()[1]


@contextmanager
def listener(command, kind, port, config=None):
    # A bind probe can temporarily occupy the port while the TCP server starts.
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL) as process:
        try:
            if config:
                process.stdin.write(json.dumps(config).encode())
            process.stdin.close()
            for _ in range(250):
                if process.poll() is not None:
                    raise RuntimeError(f"{command[0]} exited during startup")
                with socket.socket(socket.AF_INET, kind) as probe:
                    if kind == socket.SOCK_STREAM:
                        probe.settimeout(0.02)
                        if probe.connect_ex((LOOPBACK, port)) == 0:
                            break
                    else:
                        try:
                            probe.bind((LOOPBACK, port))
                        except OSError as error:
                            if error.errno != errno.EADDRINUSE:
                                raise
                            break
                time.sleep(0.02)
            else:
                raise TimeoutError(f"{command[0]} did not start")
            yield process
        finally:
            process.terminate()
            try:
                process.wait(3)
            except subprocess.TimeoutExpired:
                process.kill()


@contextmanager
def tunnel(binary, targets, cert, key, handshake_port):
    kind = socket.SOCK_STREAM if handshake_port else socket.SOCK_DGRAM
    port = free_port(kind)
    tls = {"enabled": True, "server_name": SNI}
    inbound = {"listen": LOOPBACK, "listen_port": port, "tls": tls}
    if handshake_port:
        pair = subprocess.check_output([binary, "generate", "reality-keypair"], text=True)
        keys = dict(line.split(": ", 1) for line in pair.splitlines())
        sid, user = secrets.token_hex(8), str(uuid.uuid4())
        inbound.update(type="vless", users=[{"uuid": user, "flow": "xtls-rprx-vision"}])
        tls["reality"] = {
            "enabled": True, "private_key": keys["PrivateKey"], "short_id": [sid],
            "handshake": {"server": LOOPBACK, "server_port": handshake_port},
        }
        link = (f"vless://{user}@{LOOPBACK}:{port}?security=reality&type=tcp&encryption=none&fp=chrome"
                f"&flow=xtls-rprx-vision&sni={SNI}&pbk={keys['PublicKey']}&sid={sid}&spx=%2F")
    else:
        password = secrets.token_urlsafe(24)
        inbound.update(type="hysteria2", users=[{"name": "local", "password": password}])
        tls.update(certificate_path=str(cert), key_path=str(key))
        link = f"hy2://{password}@{LOOPBACK}:{port}/?sni={SNI}"
    with serve_proxy(binary, targets, inbound, kind) as process:
        yield link, process


@contextmanager
def serve_proxy(binary, targets, inbound, kind):
    config = {
        "log": {"disabled": True},
        "inbounds": [inbound],
        "outbounds": [{"type": "direct", "tag": "origin", "inet4_bind_address": EGRESS}],
        "route": {"rules": [
            *({"network": network, "ip_cidr": [ip + "/32"], "port": target,
               "action": "route", "outbound": "origin",
               **({"override_address": LOOPBACK} if os.name == "nt" and not ip.startswith("127.") else {})}
              for network, ip, target in targets),
            {"action": "reject"},
        ]},
    }
    with listener([binary, "run", "-c", "stdin"], kind, inbound["listen_port"], config) as process:
        yield process


@contextmanager
def proxy_server(binary, protocol, targets, temp):
    cert, key = Path(temp) / "cert.pem", Path(temp) / "key.pem"
    subprocess.run([
        "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
        "-nodes", "-days", "1", "-keyout", key, "-out", cert, "-subj", "/CN=" + SNI,
        "-addext", "subjectAltName=DNS:" + SNI, "-addext", "extendedKeyUsage=serverAuth",
    ], check=True)
    if protocol == "vless":
        # REALITY uses this disposable TLS endpoint instead of connecting to a public site.
        handshake = free_port(socket.SOCK_STREAM)
        command = ["openssl", "s_server", "-accept", f"{LOOPBACK}:{handshake}", "-key", key, "-cert", cert,
                   "-tls1_3", "-groups", "X25519", "-alpn", "h2,http/1.1", "-quiet", "-www"]
        with listener(command, socket.SOCK_STREAM, handshake):
            with tunnel(binary, targets, cert, key, handshake) as server:
                yield server
    else:
        with tunnel(binary, targets, cert, key, None) as server:
            yield server


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sing_box", type=Path)
    parser.add_argument("qt_test", type=Path)
    args = parser.parse_args()
    ip = interface_ip()
    with tempfile.TemporaryDirectory() as temp, Origin((LOOPBACK if os.name == "nt" else ip, 0), Handler) as origin:
        port = origin.server_port
        env = dict(os.environ, SSL_CERT_FILE=str(Path(temp) / "cert.pem"), DRISCORD_TEST_ORIGIN=f"http://{ip}:{port}")
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
        origin.arrived = threading.Event()
        origin.bypassed = threading.Event()
        thread = threading.Thread(target=origin.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        thread.start()
        try:
            for protocol in ("hysteria2", "vless"):
                with proxy_server(args.sing_box, protocol, [("tcp", ip, port)], temp) as (link, _):
                    for test in TESTS:
                        print(f"Testing {protocol} via {test}", flush=True)
                        origin.arrived.clear()
                        subprocess.run([args.qt_test, test], env=dict(env, DRISCORD_TEST_LINK=link),
                                       check=True, timeout=20)
                        if origin.bypassed.is_set():
                            raise RuntimeError(f"Direct origin connection during {protocol} for {test}")
                        if not origin.arrived.is_set():
                            raise RuntimeError(f"No HTTP HEAD through {protocol} for {test}")
        finally:
            origin.shutdown()
            thread.join()


if __name__ == "__main__":
    main()
