import argparse
import filecmp
import hashlib
import http.client
import os
import shutil
import subprocess
import tempfile
from pathlib import Path


DEFAULT_PORT = 14688
PROXY_IDENTITY_PATH = "/.well-known/driscord-local-proxy"
SDK = {"livekit-client.umd.js", "livekit-client.LICENSE"}


def stage_sdk(source, destination):
    if source.resolve() == destination or (
        destination.is_file() and filecmp.cmp(source, destination, shallow=False)
    ):
        return
    with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as pending:
        temporary = Path(pending.name)
    try:
        shutil.copyfile(source, temporary)
        temporary.replace(destination)
    finally:
        temporary.unlink(missing_ok=True)


def probe_proxy(port, identity):
    if port == 0:
        return False
    # Windows can take about two seconds to refuse a TCP connection on loopback.
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
    try:
        connection.request("GET", PROXY_IDENTITY_PATH)
        response = connection.getresponse()
        expected = f"{identity}\n".encode("ascii")
        if response.status == 200 and response.read(len(expected) + 1) == expected:
            return True
    except ConnectionRefusedError:
        return False
    except (OSError, http.client.HTTPException):
        pass
    finally:
        connection.close()
    raise RuntimeError(f"Loopback port {port} is already in use by a different service or client build.")


def open_url(edge, profile, url):
    print(url, flush=True)
    if edge is not None:
        subprocess.Popen([
            str(edge), f"--user-data-dir={profile}",
            "--allow-loopback-in-peer-connection", "--no-first-run", url,
        ])


def main():
    root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(
        description="Run the standalone Driscord browser client in Edge on loopback.",
        epilog="Paths default to this checkout. run-edge.cmd also starts the prepared local API.",
    )
    parser.add_argument("build", nargs="?", type=Path, default=root / ".builds/web/runtime")
    parser.add_argument("--api-port", type=int, default=14681)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="Loopback port (default: %(default)s; 0 selects one).")
    parser.add_argument("--proxy", type=Path, default=root / ".builds/edge-localproxy.exe")
    parser.add_argument("--sdk", type=Path, default=root / ".cache/browser-livekit")
    parser.add_argument("--serve-only", action="store_true", help="Print the URL without opening Edge.")
    parser.add_argument("--start-api", action="store_true", help="Start the prepared isolated API.")
    args = parser.parse_args()

    if not 1 <= args.api_port <= 65535:
        parser.error("--api-port must be between 1 and 65535")
    if not 0 <= args.port <= 65535 or args.port == args.api_port:
        parser.error("--port must be 0 or a valid TCP port distinct from --api-port")

    directory = args.build.resolve()
    app = "driscord_web"
    required = {f"{app}.html", f"{app}.js", f"{app}.wasm", "driscord.svg",
                "app.js", "account.js", "extras.js", "voice.js", "app.css", "account.css", "extras.css",
                "browser-session.js", "livekit-media.js"}
    missing = sorted(
        name for name in required
        if not (directory / name).is_file() or (directory / name).stat().st_size == 0
    )
    if missing:
        parser.error(f"Build {app} first. Missing or empty in {directory}: {', '.join(missing)}")
    if not args.proxy.is_file():
        parser.error(f"Build the loopback proxy first. Missing: {args.proxy}")
    if args.start_api:
        launcher = root / ".builds/edge-wasm-api/start-server.cmd"
        if args.api_port != 14681 or not launcher.is_file():
            parser.error(f"The prepared API launcher must serve port 14681: {launcher}")
    for name in sorted(SDK):
        source = args.sdk / name
        if not source.is_file():
            parser.error(f"Run fetch_livekit.py first. Missing: {source}")
        stage_sdk(source, directory / name)

    edge = None
    if not args.serve_only:
        candidates = (
            Path(os.environ[var]) / "Microsoft/Edge/Application/msedge.exe"
            for var in ("ProgramFiles(x86)", "ProgramFiles", "LocalAppData")
            if var in os.environ
        )
        edge = next((path for path in candidates if path.is_file()), None)
        if edge is None:
            parser.error("Microsoft Edge was not found. Use --serve-only to open the URL manually.")

    profile = root / ".cache/edge-web/profile"
    page = f"{app}.html"
    api = f"http://127.0.0.1:{args.api_port}"
    origin = f"127.0.0.1:{args.port}"
    existing_url = f"http://{origin}/"
    identity = hashlib.sha256("\0".join((str(directory), api, page)).encode("utf-8")).hexdigest()

    try:
        proxy_running = probe_proxy(args.port, identity)
        if args.start_api:
            started = subprocess.run(["cmd.exe", "/d", "/c", launcher.name], cwd=launcher.parent, check=False)
            if started.returncode:
                return started.returncode
            proxy_running = probe_proxy(args.port, identity)
        if proxy_running:
            open_url(edge, profile, existing_url)
            return 0

        with subprocess.Popen([
            str(args.proxy.resolve()), "-runtime", str(directory),
            "-api", api, "-listen", origin,
        ], stdout=subprocess.PIPE, text=True) as server:
            try:
                url = server.stdout.readline().strip()
                if not url.startswith("http://127.0.0.1:"):
                    # A second launcher can bind the same port after the first probe.
                    if probe_proxy(args.port, identity):
                        open_url(edge, profile, existing_url)
                        return 0
                    parser.error("The loopback proxy did not report a listening URL.")
                open_url(edge, profile, url)
                return server.wait()
            finally:
                if server.poll() is None:
                    server.terminate()
    except KeyboardInterrupt:
        return 0
    except RuntimeError as error:
        parser.error(str(error))


if __name__ == "__main__":
    raise SystemExit(main())
